#include "user_import.hpp"
#include "json_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include <zlib.h>

namespace fs = std::filesystem;

namespace {

[[noreturn]] void fail(const std::string &msg) {
    throw std::runtime_error(msg);
}

std::string lower_ext(const fs::path &p) {
    std::string ext = p.extension().string();
    for (char &c : ext) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return ext;
}

std::string clean_stem(const fs::path &p) {
    std::string s = p.stem().string();
    for (char &c : s) {
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';
    }
    if (s.empty())
        s = "User Groove";
    return s;
}

double median_val(std::vector<double> values) {
    if (values.empty())
        return 1.0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return (n % 2 == 1) ? values[n / 2] : 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

std::vector<uint8_t> read_bytes(const fs::path &file, size_t max_bytes) {
    if (!fs::is_regular_file(file))
        fail("file not found: " + file.string());
    const auto sz = fs::file_size(file);
    if (sz == 0 || sz > max_bytes)
        fail("file size out of range: " + file.string());
    std::ifstream in(file, std::ios::binary);
    if (!in)
        fail("could not open " + file.string());
    std::vector<uint8_t> buf(sz);
    in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(sz));
    if (static_cast<size_t>(in.gcount()) != sz)
        fail("short read on " + file.string());
    return buf;
}

struct Hit {
    double tick;      // in 960 PPQ
    double velocity;  // > 0
};

GrooveTemplate build_template_from_hits(const std::vector<Hit> &hits, unsigned bars,
                                        unsigned resolution, double timing_scale = 1.0,
                                        double velocity_scale = 1.0) {
    if (hits.empty())
        fail("no note hits found");
    if (bars != 1 && bars != 2 && bars != 4)
        bars = 1;
    if (resolution != 8 && resolution != 16 && resolution != 32)
        resolution = 16;

    const double grid_ticks = static_cast<double>(GROOVE_TICKS_PER_BAR) / resolution;
    const unsigned slot_count = bars * resolution;
    std::vector<std::vector<std::pair<double, double>>> bins(slot_count);
    std::vector<double> vels;
    vels.reserve(hits.size());
    for (const auto &h : hits)
        vels.push_back(std::max(1.0, h.velocity));
    const double ref_vel = std::max(1.0, median_val(vels));

    for (const auto &h : hits) {
        const long long nearest = static_cast<long long>(std::floor(h.tick / grid_ticks + 0.5));
        const unsigned slot = static_cast<unsigned>(((nearest % slot_count) + slot_count) % slot_count);
        const double offset = h.tick - nearest * grid_ticks;
        bins[slot].push_back({offset, std::max(1.0, h.velocity)});
    }

    GrooveTemplate tpl{};
    tpl.bars = bars;
    tpl.resolution = resolution;
    const int max_offset = static_cast<int>(grid_ticks / 2.0) - 1;
    for (unsigned i = 0; i < slot_count; ++i) {
        int32_t offset = 0;
        uint16_t vel_pct = 100;
        if (!bins[i].empty()) {
            double wsum = 0.0, vsum = 0.0, lsum = 0.0;
            for (const auto &[off, vel] : bins[i]) {
                const double w = vel / ref_vel;
                vsum += off * w;
                wsum += w;
                lsum += vel;
            }
            const double avg_off = (wsum > 0.0 ? vsum / wsum : 0.0) * timing_scale;
            offset = static_cast<int32_t>(std::lround(avg_off));
            offset = std::clamp(offset, -max_offset, max_offset);

            const double avg_vel = lsum / static_cast<double>(bins[i].size());
            const double raw_pct = 100.0 * (avg_vel / ref_vel);
            const double scaled_pct = 100.0 + (raw_pct - 100.0) * velocity_scale;
            vel_pct = static_cast<uint16_t>(std::clamp<long>(std::lround(scaled_pct), 50, 150));
        }
        tpl.slots[i] = {offset, vel_pct, 100};
    }
    return tpl;
}

unsigned infer_bars_from_ticks(double max_tick) {
    if (max_tick <= GROOVE_TICKS_PER_BAR + 240.0)
        return 1;
    if (max_tick <= 2.0 * GROOVE_TICKS_PER_BAR + 240.0)
        return 2;
    return 4;
}

// --- Standard MIDI File (.mid) parser ---

uint32_t read_be32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint16_t read_be16(const uint8_t *p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

bool read_vlq(const uint8_t *data, size_t end, size_t &pos, uint32_t &out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= end)
            return false;
        const uint8_t b = data[pos++];
        out = (out << 7) | (b & 0x7fu);
        if ((b & 0x80u) == 0)
            return true;
    }
    return false;
}

// --- Ableton .agr (gzip or plain XML) parser ---

std::string maybe_gunzip(const std::vector<uint8_t> &raw) {
    if (raw.size() >= 2 && raw[0] == 0x1fu && raw[1] == 0x8bu) {
        z_stream zs{};
        if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK)
            fail("zlib init failed");
        zs.next_in = const_cast<Bytef *>(raw.data());
        zs.avail_in = static_cast<uInt>(raw.size());
        std::string out;
        std::array<char, 8192> chunk{};
        int ret = Z_OK;
        constexpr size_t max_out = 16 * 1024 * 1024;
        while (ret == Z_OK) {
            zs.next_out = reinterpret_cast<Bytef *>(chunk.data());
            zs.avail_out = static_cast<uInt>(chunk.size());
            ret = inflate(&zs, Z_NO_FLUSH);
            const size_t have = chunk.size() - zs.avail_out;
            if (out.size() + have > max_out) {
                inflateEnd(&zs);
                fail("decompressed .agr exceeds size limit");
            }
            out.append(chunk.data(), have);
        }
        inflateEnd(&zs);
        if (ret != Z_STREAM_END)
            fail("corrupt gzip stream in .agr");
        return out;
    }
    return std::string(reinterpret_cast<const char *>(raw.data()), raw.size());
}

bool extract_xml_attr(const std::string &tag, const std::string &attr, std::string &val) {
    const std::string needle = attr + "=\"";
    size_t pos = tag.find(needle);
    if (pos == std::string::npos)
        return false;
    pos += needle.size();
    const size_t end = tag.find('"', pos);
    if (end == std::string::npos)
        return false;
    val = tag.substr(pos, end - pos);
    return true;
}

bool find_tag_value(const std::string &xml, const std::string &tag_name, double &out) {
    const std::string needle = "<" + tag_name + " ";
    size_t pos = xml.find(needle);
    if (pos == std::string::npos)
        return false;
    const size_t end = xml.find('>', pos);
    if (end == std::string::npos)
        return false;
    std::string val;
    if (!extract_xml_attr(xml.substr(pos, end - pos + 1), "Value", val))
        return false;
    char *ep = nullptr;
    const double d = std::strtod(val.c_str(), &ep);
    if (ep == val.c_str())
        return false;
    out = d;
    return true;
}

// --- PCM WAV extractor (port of src/groove_extract.py) ---

struct BandEnergy {
    double low;
    double mid;
    double high;
};

struct WavAnalysis {
    uint32_t rate = 0;
    size_t frames = 0;
    size_t hop = 1;
    std::vector<BandEnergy> energy;
};

uint32_t read_le32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t read_le16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

WavAnalysis analyse_wav_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("could not open WAV " + path.string());
    uint8_t riff[12];
    in.read(reinterpret_cast<char *>(riff), 12);
    if (in.gcount() != 12 || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0)
        fail("not a RIFF WAVE file");

    uint16_t fmt_tag = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    bool have_fmt = false, have_data = false;
    std::streampos data_pos = 0;
    uint32_t data_size = 0;

    while (in && !(have_fmt && have_data)) {
        uint8_t hdr[8];
        in.read(reinterpret_cast<char *>(hdr), 8);
        if (in.gcount() != 8)
            break;
        const uint32_t chunk_size = read_le32(hdr + 4);
        if (std::memcmp(hdr, "fmt ", 4) == 0 && chunk_size >= 16) {
            std::vector<uint8_t> fmt(chunk_size);
            in.read(reinterpret_cast<char *>(fmt.data()), chunk_size);
            if (static_cast<uint32_t>(in.gcount()) != chunk_size)
                fail("truncated WAV fmt chunk");
            fmt_tag = read_le16(fmt.data());
            channels = read_le16(fmt.data() + 2);
            rate = read_le32(fmt.data() + 4);
            bits = read_le16(fmt.data() + 14);
            if (fmt_tag == 0xfffe && chunk_size >= 40)
                fmt_tag = read_le16(fmt.data() + 24);
            have_fmt = true;
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            data_pos = in.tellg();
            data_size = chunk_size;
            have_data = true;
            break;
        } else {
            in.seekg(chunk_size + (chunk_size & 1u), std::ios::cur);
        }
    }

    if (!have_fmt || !have_data || fmt_tag != 1)
        fail("unsupported WAV format (use uncompressed PCM WAV)");
    const unsigned width = bits / 8;
    if ((channels != 1 && channels != 2) || (width != 1 && width != 2 && width != 3 && width != 4) || rate < 8000)
        fail("use mono or stereo 8/16/24/32-bit PCM WAV at >= 8 kHz");
    const size_t frame_bytes = channels * width;
    if (data_size == 0 || data_size % frame_bytes != 0)
        fail("invalid WAV data size");
    const size_t total_frames = data_size / frame_bytes;
    if (total_frames > static_cast<size_t>(180) * rate)
        fail("WAV exceeds 180 seconds");

    in.seekg(data_pos);
    const size_t hop = std::max<size_t>(1, static_cast<size_t>(std::llround(rate * 0.0005)));
    constexpr double pi = 3.14159265358979323846;
    const double low_alpha = -std::expm1(-2.0 * pi * 220.0 / rate);
    const double upper_alpha = -std::expm1(-2.0 * pi * 2400.0 / rate);
    double low[2] = {0.0, 0.0}, upper[2] = {0.0, 0.0};
    double low_e = 0.0, mid_e = 0.0, high_e = 0.0;
    const double scale = 1.0 / static_cast<double>(uint64_t{1} << (width * 8 - 1));

    WavAnalysis out;
    out.rate = rate;
    out.frames = total_frames;
    out.hop = hop;
    out.energy.reserve(total_frames / hop + 2);

    std::vector<uint8_t> raw(8192 * frame_bytes);
    size_t remaining = total_frames;
    size_t hop_frames = 0;
    while (remaining > 0) {
        const size_t batch = std::min<size_t>(remaining, 8192);
        const size_t need = batch * frame_bytes;
        in.read(reinterpret_cast<char *>(raw.data()), static_cast<std::streamsize>(need));
        if (static_cast<size_t>(in.gcount()) != need)
            fail("truncated WAV audio data");
        const uint8_t *p = raw.data();
        for (size_t f = 0; f < batch; ++f) {
            for (unsigned ch = 0; ch < channels; ++ch) {
                int32_t sample = 0;
                if (width == 1) {
                    sample = static_cast<int32_t>(p[0]) - 128;
                } else if (width == 2) {
                    sample = static_cast<int16_t>(read_le16(p));
                } else if (width == 3) {
                    int32_t v = static_cast<int32_t>(p[0] | (p[1] << 8) | (p[2] << 16));
                    if (v & 0x800000)
                        v |= ~0xffffff;
                    sample = v;
                } else {
                    sample = static_cast<int32_t>(read_le32(p));
                }
                p += width;
                const double val = static_cast<double>(sample) * scale;
                low[ch] += low_alpha * (val - low[ch]);
                upper[ch] += upper_alpha * (val - upper[ch]);
                const double lo = low[ch];
                const double mid = upper[ch] - lo;
                const double hi = val - upper[ch];
                low_e += lo * lo;
                mid_e += mid * mid;
                high_e += hi * hi;
            }
            ++hop_frames;
            if (hop_frames == hop) {
                const double div = static_cast<double>(hop_frames * channels);
                out.energy.push_back({std::sqrt(low_e / div), std::sqrt(mid_e / div), std::sqrt(high_e / div)});
                low_e = mid_e = high_e = 0.0;
                hop_frames = 0;
            }
        }
        remaining -= batch;
    }
    if (hop_frames > 0) {
        const double div = static_cast<double>(hop_frames * channels);
        out.energy.push_back({std::sqrt(low_e / div), std::sqrt(mid_e / div), std::sqrt(high_e / div)});
    }
    return out;
}

struct Onset {
    double frame;
    double strength;
};

std::vector<Onset> detect_wav_onsets(const WavAnalysis &wav) {
    if (wav.energy.empty())
        return {};
    double peaks[3] = {0.0, 0.0, 0.0};
    for (const auto &e : wav.energy) {
        peaks[0] = std::max(peaks[0], e.low);
        peaks[1] = std::max(peaks[1], e.mid);
        peaks[2] = std::max(peaks[2], e.high);
    }
    if (std::max({peaks[0], peaks[1], peaks[2]}) < 0.0003)
        return {};

    const double rate = static_cast<double>(wav.rate);
    const double hop = static_cast<double>(wav.hop);
    const double release = std::exp(-hop / (rate * 0.025));
    const size_t lookback = std::max<size_t>(1, static_cast<size_t>(std::llround(0.003 * rate / hop)));
    const size_t backtrack = std::max<size_t>(1, static_cast<size_t>(std::llround(0.012 * rate / hop)));
    const size_t refractory = std::max<size_t>(1, static_cast<size_t>(std::llround(0.021 * rate / hop)));
    const size_t loud_win = std::max<size_t>(1, static_cast<size_t>(std::llround(0.018 * rate / hop)));
    const double floor_v[3] = {
        std::max(peaks[0] * 0.055, 0.0003),
        std::max(peaks[1] * 0.055, 0.0003),
        std::max(peaks[2] * 0.055, 0.0003)
    };

    std::vector<std::array<double, 3>> env(lookback, {0.0, 0.0, 0.0});
    env.reserve(lookback + wav.energy.size());
    std::vector<std::pair<double, int>> novelty;
    novelty.reserve(wav.energy.size());

    for (size_t i = 0; i < wav.energy.size(); ++i) {
        const auto &prev = env.back();
        const auto &base = env[i];
        const double lv[3] = {wav.energy[i].low, wav.energy[i].mid, wav.energy[i].high};
        std::array<double, 3> cur{};
        int best_band = 0;
        double best_score = -1e9;
        for (int b = 0; b < 3; ++b) {
            cur[b] = std::max(lv[b], prev[b] * release);
            const double sc = (cur[b] - base[b]) / (floor_v[b] + base[b]);
            if (sc > best_score) {
                best_score = sc;
                best_band = b;
            }
        }
        env.push_back(cur);
        novelty.push_back({best_score, best_band});
    }

    struct Peak { size_t idx; double score; int band; };
    std::vector<Peak> found;
    for (size_t i = 0; i < novelty.size(); ++i) {
        const double sc = novelty[i].first;
        const double prev = i ? novelty[i - 1].first : 0.0;
        const double next = (i + 1 < novelty.size()) ? novelty[i + 1].first : 0.0;
        if (sc < 0.65 || sc < prev || sc <= next)
            continue;
        if (!found.empty() && i - found.back().idx < refractory) {
            if (sc > found.back().score)
                found.back() = {i, sc, novelty[i].second};
        } else {
            found.push_back({i, sc, novelty[i].second});
        }
    }

    std::vector<Onset> onsets;
    onsets.reserve(found.size());
    for (const auto &pk : found) {
        const size_t end = pk.idx + lookback;
        const size_t start = end > backtrack ? end - backtrack : 0;
        double base_min = env[start][pk.band];
        for (size_t j = start + 1; j <= end; ++j)
            base_min = std::min(base_min, env[j][pk.band]);
        const double thresh = base_min + (env[end][pk.band] - base_min) * 0.08;
        size_t onset = end;
        while (onset > start && env[onset - 1][pk.band] > thresh)
            --onset;
        onset = onset > lookback ? onset - lookback : 0;
        double local_pk = 0.0;
        const size_t hi = std::min(wav.energy.size(), onset + loud_win);
        for (size_t j = onset; j < hi; ++j) {
            const auto &e = wav.energy[j];
            local_pk = std::max(local_pk, std::sqrt(e.low * e.low + e.mid * e.mid + e.high * e.high));
        }
        onsets.push_back({static_cast<double>(onset * wav.hop), local_pk});
    }
    return onsets;
}

double grid_score_wav(const std::vector<Onset> &onsets, double rate, double bpm, unsigned bars, unsigned resolution) {
    if (onsets.empty())
        return 0.0;
    const double scale = bpm * resolution / (240.0 * rate);
    std::vector<double> gains;
    gains.reserve(onsets.size());
    for (const auto &o : onsets)
        gains.push_back(o.strength);
    const double ref = std::max(1e-9, median_val(gains));
    const unsigned slot_count = bars * resolution;
    std::vector<bool> seen(slot_count, false);
    unsigned unique_slots = 0;
    double wsum = 0.0, fsum = 0.0;
    for (const auto &o : onsets) {
        const double phase = o.frame * scale;
        const long long slot = static_cast<long long>(std::floor(phase + 0.5));
        const unsigned idx = static_cast<unsigned>(((slot % slot_count) + slot_count) % slot_count);
        if (!seen[idx]) {
            seen[idx] = true;
            ++unique_slots;
        }
        const double w = std::min(2.0, o.strength / ref);
        fsum += (1.0 - 2.0 * std::abs(phase - slot)) * w;
        wsum += w;
    }
    return (wsum > 0.0 ? fsum / wsum : 0.0) * std::min(1.0, static_cast<double>(unique_slots) / (4.0 * bars));
}

double fit_drift_wav(const std::vector<Onset> &onsets, double rate, double bpm, double duration, double grid_ticks) {
    const double tpf = GROOVE_PPQ * bpm / (60.0 * rate);
    const double total_ticks = duration * tpf;
    std::vector<double> gains;
    for (const auto &o : onsets)
        gains.push_back(o.strength);
    const double ref = std::max(1e-9, median_val(gains));

    struct Pt { double phase; double away; double w; };
    std::vector<Pt> pts, quarters;
    for (const auto &o : onsets) {
        const double phase = o.frame / duration;
        if (phase < 0.0 || phase > 1.0)
            continue;
        const double nom = o.frame * tpf;
        const double grid = std::floor(nom / grid_ticks + 0.5) * grid_ticks;
        Pt pt{phase, grid - nom, std::min(o.strength / ref, 2.0)};
        pts.push_back(pt);
        if (static_cast<long long>(std::llround(grid)) % GROOVE_PPQ == 0)
            quarters.push_back(pt);
    }
    if (quarters.size() >= 6 && quarters.back().phase - quarters.front().phase >= 0.65)
        pts = quarters;
    if (pts.size() < 6 || pts.back().phase - pts.front().phase < 0.65)
        return 0.0;

    double power = 0.0, num = 0.0, orig = 0.0;
    for (const auto &pt : pts) {
        const double shape = pt.phase * (pt.phase - 1.0);
        power += pt.w * shape * shape;
        num += pt.w * shape * pt.away;
        orig += pt.w * pt.away * pt.away;
    }
    if (power <= 1e-12)
        return 0.0;
    const double bend = num / power;
    double resid = 0.0;
    for (const auto &pt : pts) {
        const double shape = pt.phase * (pt.phase - 1.0);
        const double err = pt.away - bend * shape;
        resid += pt.w * err * err;
    }
    if (resid >= orig * 0.60 || std::abs(bend) < 12.0)
        return 0.0;
    return 200.0 * bend / total_ticks;
}

bool read_bpm_sidecar(const fs::path &wav_file, double &bpm_out, unsigned &bars_out) {
    fs::path sidecar = wav_file;
    sidecar.replace_extension(".bpm");
    if (!fs::is_regular_file(sidecar))
        return false;
    std::ifstream in(sidecar);
    if (!in)
        return false;
    double b = 0.0;
    unsigned bars = 0;
    if (!(in >> b) || b < 30.0 || b > 300.0)
        return false;
    if (in >> bars && (bars == 1 || bars == 2 || bars == 4))
        bars_out = bars;
    bpm_out = b;
    return true;
}

} // namespace

ImportedGroove read_midi_groove(const fs::path &file) {
    const auto data = read_bytes(file, 1024 * 1024);
    if (data.size() < 14 || std::memcmp(data.data(), "MThd", 4) != 0)
        fail("not a Standard MIDI file");
    const uint32_t hdr_len = read_be32(data.data() + 4);
    if (hdr_len < 6 || 8 + hdr_len > data.size())
        fail("truncated MIDI header");
    const uint16_t format = read_be16(data.data() + 8);
    const uint16_t tracks = read_be16(data.data() + 10);
    const uint16_t div = read_be16(data.data() + 12);
    if (format > 1 || tracks == 0 || (div & 0x8000u) != 0 || div == 0)
        fail("unsupported MIDI format or time division");

    std::vector<Hit> hits;
    double max_tick = 0.0;
    size_t pos = 8 + hdr_len;
    for (uint16_t t = 0; t < tracks && pos + 8 <= data.size(); ++t) {
        if (std::memcmp(data.data() + pos, "MTrk", 4) != 0)
            fail("expected MTrk chunk");
        const uint32_t trk_len = read_be32(data.data() + pos + 4);
        pos += 8;
        const size_t trk_end = std::min(data.size(), pos + trk_len);
        uint64_t tick = 0;
        uint8_t running = 0;
        while (pos < trk_end) {
            uint32_t delta = 0;
            if (!read_vlq(data.data(), trk_end, pos, delta))
                break;
            tick += delta;
            if (pos >= trk_end)
                break;
            uint8_t status = data[pos];
            if (status & 0x80u) {
                ++pos;
                if (status < 0xf0u)
                    running = status;
            } else {
                if (!running)
                    fail("invalid running status in MIDI");
                status = running;
            }
            const uint8_t kind = status & 0xf0u;
            if (kind == 0x90u || kind == 0x80u || kind == 0xa0u || kind == 0xb0u || kind == 0xe0u) {
                if (pos + 2 > trk_end)
                    break;
                const uint8_t d1 = data[pos++];
                const uint8_t d2 = data[pos++];
                (void)d1;
                if (kind == 0x90u && d2 > 0) {
                    const double scaled = static_cast<double>(tick) * GROOVE_PPQ / div;
                    hits.push_back({scaled, static_cast<double>(d2)});
                    max_tick = std::max(max_tick, scaled);
                }
            } else if (kind == 0xc0u || kind == 0xd0u) {
                if (pos + 1 > trk_end)
                    break;
                ++pos;
            } else if (status == 0xffu) {
                if (pos >= trk_end)
                    break;
                ++pos; // meta type
                uint32_t mlen = 0;
                if (!read_vlq(data.data(), trk_end, pos, mlen) || pos + mlen > trk_end)
                    break;
                pos += mlen;
            } else if (status == 0xf0u || status == 0xf7u) {
                uint32_t slen = 0;
                if (!read_vlq(data.data(), trk_end, pos, slen) || pos + slen > trk_end)
                    break;
                pos += slen;
            } else {
                break;
            }
        }
        pos = trk_end;
    }

    if (hits.empty())
        fail("no note events in MIDI file");
    const unsigned bars = infer_bars_from_ticks(max_tick);
    GrooveTemplate tpl = build_template_from_hits(hits, bars, 16);
    return {{file, clean_stem(file), "other", tpl, "MIDI", ""}, ""};
}

ImportedGroove read_agr_groove(const fs::path &file) {
    const auto raw = read_bytes(file, 4 * 1024 * 1024);
    const std::string xml = maybe_gunzip(raw);
    if (xml.find("<Ableton") == std::string::npos && xml.find("<MidiNoteEvent") == std::string::npos)
        fail("not an Ableton .agr groove file");

    double timing_amt = 1.0;
    double velocity_amt = 1.0;
    double loop_end_beats = 0.0;
    find_tag_value(xml, "TimingAmount", timing_amt);
    find_tag_value(xml, "VelocityAmount", velocity_amt);
    find_tag_value(xml, "LoopEnd", loop_end_beats);
    timing_amt = std::clamp(timing_amt, 0.0, 2.0);
    velocity_amt = std::clamp(velocity_amt, 0.0, 2.0);

    std::vector<Hit> hits;
    double max_tick = 0.0;
    size_t pos = 0;
    while ((pos = xml.find("<MidiNoteEvent", pos)) != std::string::npos) {
        const size_t end = xml.find('>', pos);
        if (end == std::string::npos)
            break;
        const std::string tag = xml.substr(pos, end - pos + 1);
        pos = end + 1;
        std::string time_s, vel_s;
        if (!extract_xml_attr(tag, "Time", time_s))
            continue;
        const double beats = std::strtod(time_s.c_str(), nullptr);
        if (beats < -0.5)
            continue;
        double vel = 100.0;
        if (extract_xml_attr(tag, "Velocity", vel_s))
            vel = std::clamp(std::strtod(vel_s.c_str(), nullptr), 1.0, 127.0);
        const double tick = std::max(0.0, beats * GROOVE_PPQ);
        hits.push_back({tick, vel});
        max_tick = std::max(max_tick, tick);
    }

    if (hits.empty())
        fail("no MidiNoteEvent entries in .agr");

    unsigned bars = infer_bars_from_ticks(max_tick);
    if (loop_end_beats >= 14.0)
        bars = 4;
    else if (loop_end_beats >= 6.0)
        bars = 2;
    else if (loop_end_beats >= 2.0)
        bars = 1;

    GrooveTemplate tpl = build_template_from_hits(hits, bars, 16, timing_amt, velocity_amt);
    return {{file, clean_stem(file), "other", tpl, "Ableton AGR", ""}, ""};
}

WavExtractReport extract_wav_groove_to(const fs::path &wav_file,
                                       const fs::path &output_json,
                                       double host_bpm,
                                       double override_bpm,
                                       unsigned override_bars) {
    const WavAnalysis wav = analyse_wav_file(wav_file);
    const auto raw_onsets = detect_wav_onsets(wav);
    if (raw_onsets.size() < 2)
        fail("too few drum transients in WAV");

    double max_strength = 0.0;
    for (const auto &o : raw_onsets)
        max_strength = std::max(max_strength, o.strength);
    double downbeat = raw_onsets.front().frame;
    for (const auto &o : raw_onsets) {
        if (o.strength >= max_strength * 0.40) {
            downbeat = o.frame;
            break;
        }
    }

    const double duration = static_cast<double>(wav.frames) - downbeat;
    if (duration <= 0.0)
        fail("invalid WAV downbeat");

    std::vector<Onset> shifted;
    shifted.reserve(raw_onsets.size());
    for (const auto &o : raw_onsets) {
        if (o.frame >= downbeat - wav.rate * 0.05)
            shifted.push_back({o.frame - downbeat, o.strength});
    }
    if (shifted.size() < 2)
        fail("too few onsets after downbeat");

    double bpm = 0.0;
    unsigned bars = (override_bars == 1 || override_bars == 2 || override_bars == 4) ? override_bars : 0;
    double confidence = 1.0;
    bool has_override = (override_bpm >= 30.0 && override_bpm <= 300.0);
    if (has_override) {
        bpm = override_bpm;
    } else {
        unsigned sidecar_bars = 0;
        has_override = read_bpm_sidecar(wav_file, bpm, sidecar_bars);
        if (bars == 0 && sidecar_bars != 0)
            bars = sidecar_bars;
    }

    if (has_override) {
        if (bars == 0) {
            const double est_bars = (duration / wav.rate) * (bpm / 240.0);
            if (est_bars >= 3.0) bars = 4;
            else if (est_bars >= 1.5) bars = 2;
            else bars = 1;
        }
        confidence = grid_score_wav(shifted, wav.rate, bpm, bars, 16);
    } else if (bars != 0) {
        bpm = 240.0 * bars * wav.rate / duration;
        if (bpm < 30.0 || bpm > 300.0)
            fail("WAV duration outside 30-300 BPM for chosen bar count");
        confidence = grid_score_wav(shifted, wav.rate, bpm, bars, 16);
    } else {
        struct Cand { unsigned bars; double bpm; double score; };
        std::vector<Cand> cands;
        for (unsigned b : {1u, 2u, 4u}) {
            const double cand_bpm = 240.0 * b * wav.rate / duration;
            if (cand_bpm >= 30.0 && cand_bpm <= 300.0) {
                const double sc = grid_score_wav(shifted, wav.rate, cand_bpm, b, 16);
                cands.push_back({b, cand_bpm, sc});
            }
        }
        if (cands.empty())
            fail("WAV duration outside 30-300 BPM for 1, 2, or 4 bars");
        double best_score = -1e9;
        for (const auto &c : cands)
            best_score = std::max(best_score, c.score);

        const double hint = (host_bpm >= 40.0 && host_bpm <= 260.0) ? host_bpm : 120.0;
        const Cand *chosen = &cands.front();
        double best_dist = 1e9;
        for (const auto &c : cands) {
            if (c.score >= best_score - 0.07) {
                const double dist = std::abs(std::log2(c.bpm / hint));
                if (dist < best_dist) {
                    best_dist = dist;
                    chosen = &c;
                }
            }
        }
        bpm = chosen->bpm;
        bars = chosen->bars;
        confidence = chosen->score;
    }

    const double grid_ticks = static_cast<double>(GROOVE_TICKS_PER_BAR) / 16.0;
    const double drift = fit_drift_wav(shifted, wav.rate, bpm, duration, grid_ticks);
    const double tpf = GROOVE_PPQ * bpm / (60.0 * wav.rate);
    const unsigned slot_count = bars * 16;

    std::vector<std::vector<std::pair<double, double>>> bins(slot_count);
    std::vector<double> louds;
    for (const auto &o : shifted)
        louds.push_back(o.strength);
    const double ref_loud = std::max(1e-9, median_val(louds));

    for (const auto &o : shifted) {
        double ticks = o.frame * tpf;
        const double phase = std::clamp(o.frame / duration, 0.0, 1.0);
        ticks += duration * tpf * drift / 200.0 * phase * (phase - 1.0);
        const long long nearest = static_cast<long long>(std::floor(ticks / grid_ticks + 0.5));
        const unsigned slot = static_cast<unsigned>(((nearest % slot_count) + slot_count) % slot_count);
        bins[slot].push_back({ticks - nearest * grid_ticks, o.strength});
    }

    GrooveTemplate tpl{};
    tpl.bars = bars;
    tpl.resolution = 16;
    const int max_offset = static_cast<int>(grid_ticks / 2.0) - 1;
    for (unsigned i = 0; i < slot_count; ++i) {
        int32_t offset = 0;
        uint16_t vel_pct = 100;
        if (!bins[i].empty()) {
            double wsum = 0.0, vsum = 0.0, lsum = 0.0;
            for (const auto &[t, str] : bins[i]) {
                const double w = str / ref_loud;
                vsum += t * w;
                wsum += w;
                lsum += str;
            }
            offset = static_cast<int32_t>(std::lround(wsum > 0.0 ? vsum / wsum : 0.0));
            offset = std::clamp(offset, -max_offset, max_offset);
            const double avg_l = lsum / static_cast<double>(bins[i].size());
            vel_pct = static_cast<uint16_t>(std::clamp<long>(std::lround(100.0 * std::sqrt(avg_l / ref_loud)), 50, 150));
        }
        tpl.slots[i] = {offset, vel_pct, 100};
    }

    std::string name = clean_stem(wav_file);
    std::string warning;
    if (!has_override && confidence < 0.60) {
        name += " ?";
        char wbuf[96];
        std::snprintf(wbuf, sizeof wbuf, "Check tempo: guessed %d BPM, %u bar%s",
                      static_cast<int>(std::lround(bpm)), bars, bars == 1 ? "" : "s");
        warning = wbuf;
    } else if (std::abs(drift) > 1.0) {
        char wbuf[96];
        std::snprintf(wbuf, sizeof wbuf, "Tempo drift %.1f%% (%d BPM, %u bar%s)",
                      drift, static_cast<int>(std::lround(bpm)), bars, bars == 1 ? "" : "s");
        warning = wbuf;
    }

    if (!output_json.empty()) {
        try {
            if (output_json.has_parent_path())
                fs::create_directories(output_json.parent_path());
            Json slots_json = Json::array();
            for (unsigned i = 0; i < slot_count; ++i) {
                slots_json.push_back({{"offset_ticks", tpl.slots[i].offset_ticks},
                                      {"velocity_pct", tpl.slots[i].velocity_pct}});
            }
            Json cached = {
                {"version", 1},
                {"name", name},
                {"category", "other"},
                {"source", "WAV extract"},
                {"bars", bars},
                {"resolution", 16},
                {"slots", std::move(slots_json)}
            };
            if (!warning.empty())
                cached["warning"] = warning;
            std::ofstream out(output_json, std::ios::trunc);
            if (out)
                out << cached.dump(2) << '\n';
        } catch (const std::exception &) {
            // Ignore cache write failure on read-only media
        }
    }

    return {{{output_json.empty() ? wav_file : output_json, name, "other", tpl, "WAV extract", ""}, warning},
            bpm, bars, confidence, drift, output_json};
}

ImportedGroove extract_wav_groove(const fs::path &wav_file, double host_bpm) {
    fs::path cache = wav_file;
    cache.replace_extension(".json");
    fs::path sidecar = wav_file;
    sidecar.replace_extension(".bpm");

    // Reuse cached JSON if it is newer than both the WAV and any .bpm sidecar
    std::error_code ec;
    if (fs::is_regular_file(cache, ec)) {
        const auto cache_time = fs::last_write_time(cache, ec);
        const auto wav_time = fs::last_write_time(wav_file, ec);
        bool fresh = !ec && cache_time >= wav_time;
        if (fresh && fs::is_regular_file(sidecar, ec)) {
            const auto bpm_time = fs::last_write_time(sidecar, ec);
            fresh = !ec && cache_time >= bpm_time;
        }
        if (fresh) {
            try {
                auto g = read_groove(cache);
                std::string warn;
                const Json j = read_json(cache, 256 * 1024);
                if (j.contains("warning") && j["warning"].is_string())
                    warn = j["warning"].get<std::string>();
                return {std::move(g), std::move(warn)};
            } catch (const std::exception &) {
                // Corrupt cache — fall through and re-extract
            }
        }
    }
    return extract_wav_groove_to(wav_file, cache, host_bpm, 0.0, 0).imported;
}

namespace {

bool is_skipped_dir_name(const std::string &name) {
    if (name.empty() || name[0] == '.')
        return true;
    return name == "VST2 Plugins" || name == "Synths" || name == "Expansions" ||
           name == "System Volume Information" || name == "$RECYCLE.BIN" || name == "lost+found";
}

// Fast header-only check: true if file is a 0.8s..30.0s mono/stereo PCM WAV.
bool is_loop_wav(const fs::path &path) {
    std::error_code ec;
    const auto sz = fs::file_size(path, ec);
    if (ec || sz < 12000 || sz > 48u * 1024u * 1024u)
        return false;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    uint8_t riff[12];
    in.read(reinterpret_cast<char *>(riff), 12);
    if (in.gcount() != 12 || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0)
        return false;

    uint16_t fmt_tag = 0, channels = 0, bits = 0;
    uint32_t rate = 0, data_size = 0;
    bool have_fmt = false, have_data = false;
    int chunks_seen = 0;
    while (in && !(have_fmt && have_data) && chunks_seen < 16) {
        ++chunks_seen;
        uint8_t hdr[8];
        in.read(reinterpret_cast<char *>(hdr), 8);
        if (in.gcount() != 8)
            break;
        const uint32_t csz = read_le32(hdr + 4);
        if (std::memcmp(hdr, "fmt ", 4) == 0 && csz >= 16 && csz <= 256) {
            std::vector<uint8_t> fmt(csz);
            in.read(reinterpret_cast<char *>(fmt.data()), csz);
            if (static_cast<uint32_t>(in.gcount()) != csz)
                return false;
            fmt_tag = read_le16(fmt.data());
            channels = read_le16(fmt.data() + 2);
            rate = read_le32(fmt.data() + 4);
            bits = read_le16(fmt.data() + 14);
            if (fmt_tag == 0xfffe && csz >= 40)
                fmt_tag = read_le16(fmt.data() + 24);
            have_fmt = true;
            if (csz & 1u)
                in.seekg(1, std::ios::cur);
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            data_size = csz;
            have_data = true;
            break;
        } else {
            in.seekg(static_cast<std::streamoff>(csz + (csz & 1u)), std::ios::cur);
        }
    }
    if (!have_fmt || !have_data || fmt_tag != 1)
        return false;
    const unsigned width = bits / 8;
    if ((channels != 1 && channels != 2) || (width != 1 && width != 2 && width != 3 && width != 4) || rate < 8000)
        return false;
    const double seconds = static_cast<double>(data_size) /
                           (static_cast<double>(channels) * width * rate);
    return seconds >= 0.8 && seconds <= 30.0;
}

} // namespace

std::vector<WavFolder> discover_wav_folders(
    const std::vector<std::pair<std::string, fs::path>> &roots,
    size_t max_folders,
    size_t max_files_per_folder,
    int max_depth) {
    std::vector<WavFolder> result;
    std::vector<fs::path> visited_canonical;
    size_t dirs_visited = 0;
    constexpr size_t max_dirs_visited = 600;

    auto walk = [&](auto &&self, const std::string &root_label, const fs::path &root_path,
                    const fs::path &dir, int depth) -> void {
        if (result.size() >= max_folders || dirs_visited >= max_dirs_visited || depth > max_depth)
            return;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            return;
        const fs::path canon = fs::weakly_canonical(dir, ec);
        if (!ec) {
            if (std::find(visited_canonical.begin(), visited_canonical.end(), canon) != visited_canonical.end())
                return;
            visited_canonical.push_back(canon);
        }
        ++dirs_visited;

        std::vector<fs::path> wavs;
        std::vector<fs::path> subdirs;
        for (const auto &entry : fs::directory_iterator(dir, ec)) {
            if (ec)
                break;
            std::error_code st_ec;
            const auto st = entry.symlink_status(st_ec);
            if (st_ec)
                continue;
            if (fs::is_regular_file(st) && lower_ext(entry.path()) == ".wav") {
                if (wavs.size() < max_files_per_folder && is_loop_wav(entry.path()))
                    wavs.push_back(entry.path());
            } else if (fs::is_directory(st) && depth < max_depth) {
                if (!is_skipped_dir_name(entry.path().filename().string()))
                    subdirs.push_back(entry.path());
            }
        }
        if (!wavs.empty()) {
            std::sort(wavs.begin(), wavs.end());
            std::error_code rel_ec;
            const fs::path rel = fs::relative(dir, root_path, rel_ec);
            std::string label = root_label;
            if (!rel_ec && !rel.empty() && rel != ".") {
                label += ": " + rel.generic_string();
            }
            if (label.size() > 28)
                label = "..." + label.substr(label.size() - 25);
            result.push_back({label, dir, std::move(wavs)});
        }
        std::sort(subdirs.begin(), subdirs.end());
        for (const auto &sub : subdirs) {
            if (result.size() >= max_folders || dirs_visited >= max_dirs_visited)
                break;
            self(self, root_label, root_path, sub, depth + 1);
        }
    };

    for (const auto &[label, root] : roots) {
        if (result.size() >= max_folders || dirs_visited >= max_dirs_visited)
            break;
        walk(walk, label, root, root, 0);
    }
    return result;
}

std::vector<fs::path> list_wav_files(const fs::path &directory, bool one_subdir, size_t max_count) {
    std::vector<fs::path> files;
    std::error_code ec;
    if (directory.empty() || !fs::is_directory(directory, ec))
        return files;
    auto collect = [&](const fs::path &dir) {
        for (const auto &entry : fs::directory_iterator(dir, ec)) {
            if (ec || files.size() >= max_count)
                break;
            std::error_code st_ec;
            if (fs::is_regular_file(entry.symlink_status(st_ec)) && lower_ext(entry.path()) == ".wav")
                files.push_back(entry.path());
        }
    };
    collect(directory);
    if (one_subdir && files.size() < max_count) {
        std::vector<fs::path> subdirs;
        for (const auto &entry : fs::directory_iterator(directory, ec)) {
            std::error_code st_ec;
            if (!ec && fs::is_directory(entry.symlink_status(st_ec))) {
                const auto name = entry.path().filename().string();
                if (!name.empty() && name[0] != '.')
                    subdirs.push_back(entry.path());
            }
        }
        std::sort(subdirs.begin(), subdirs.end());
        for (const auto &sub : subdirs) {
            if (files.size() >= max_count)
                break;
            collect(sub);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

UserScanResult scan_user_directory(const fs::path &directory, double host_bpm, size_t max_count) {
    UserScanResult result;
    if (!fs::exists(directory))
        return result;

    std::vector<fs::path> entries;
    for (const auto &entry : fs::directory_iterator(directory)) {
        std::error_code ec;
        if (!fs::is_regular_file(entry.symlink_status(ec)))
            continue;
        const std::string ext = lower_ext(entry.path());
        if (ext == ".json" || ext == ".wav" || ext == ".mid" || ext == ".midi" || ext == ".agr")
            entries.push_back(entry.path());
    }
    std::sort(entries.begin(), entries.end());

    // Process WAV files first so their cached .json is refreshed if needed,
    // and skip any .json that is simply the cache for a co-located .wav.
    std::vector<fs::path> wav_stems;
    for (const auto &p : entries) {
        if (lower_ext(p) == ".wav")
            wav_stems.push_back(p.stem());
    }

    for (const auto &file : entries) {
        if (result.grooves.size() >= max_count)
            break;
        const std::string ext = lower_ext(file);
        if (ext == ".json" &&
            std::find(wav_stems.begin(), wav_stems.end(), file.stem()) != wav_stems.end()) {
            continue; // Handled via extract_wav_groove(stem.wav) which reads/updates this cache
        }
        try {
            ImportedGroove item;
            if (ext == ".json") {
                item.groove = read_groove(file);
            } else if (ext == ".wav") {
                item = extract_wav_groove(file, host_bpm);
            } else if (ext == ".mid" || ext == ".midi") {
                item = read_midi_groove(file);
            } else if (ext == ".agr") {
                item = read_agr_groove(file);
            } else {
                continue;
            }
            if (!item.warning.empty() && result.warning.empty())
                result.warning = item.warning;
            result.grooves.push_back(std::move(item));
        } catch (const std::exception &) {
            ++result.skipped;
        }
    }
    return result;
}
