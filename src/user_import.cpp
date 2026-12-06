#include "user_import.hpp"
#include "json_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>

#include <zlib.h>

namespace fs = std::filesystem;

namespace {

[[noreturn]] void fail(const std::string &msg) {
    throw std::runtime_error(msg);
}

std::string to_lower(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string lower_ext(const fs::path &p) {
    return to_lower(p.extension().string());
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
    return {{file, clean_stem(file), "other", tpl, "MIDI", ""}, "", file.filename().string()};
}

ImportedGroove read_agr_groove(const fs::path &file) {
    const auto raw = read_bytes(file, 4 * 1024 * 1024);
    const std::string xml = maybe_gunzip(raw);
    if (xml.find("<Ableton") == std::string::npos && xml.find("<MidiNoteEvent") == std::string::npos)
        fail("not an Ableton .agr groove file");

    double timing_amt = 100.0;
    double velocity_amt = 100.0;
    double quant_amt = -1.0;
    double base_enum = -1.0;
    double loop_end_beats = 0.0;
    find_tag_value(xml, "TimingAmount", timing_amt);
    find_tag_value(xml, "VelocityAmount", velocity_amt);
    find_tag_value(xml, "QuantizationAmount", quant_amt);
    find_tag_value(xml, "Base", base_enum);
    find_tag_value(xml, "LoopEnd", loop_end_beats);
    if (timing_amt > 2.0) timing_amt /= 100.0;
    if (velocity_amt > 2.0) velocity_amt /= 100.0;
    timing_amt = std::clamp(timing_amt, 0.0, 2.0);
    velocity_amt = std::clamp(velocity_amt, 0.0, 2.0);
    GrooveBase def_base = GROOVE_BASE_AUTO;
    const int bi = static_cast<int>(std::lround(base_enum));
    if (bi == 0) def_base = GROOVE_BASE_4;
    else if (bi == 1) def_base = GROOVE_BASE_8;
    else if (bi == 2) def_base = GROOVE_BASE_8T;
    else if (bi == 3) def_base = GROOVE_BASE_16;
    else if (bi == 4) def_base = GROOVE_BASE_16T;
    else if (bi == 5) def_base = GROOVE_BASE_32;
    int def_quant = (quant_amt >= 0.0) ? static_cast<int>(std::clamp(std::lround(quant_amt), 0l, 100l)) : -1;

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
    return {{file, clean_stem(file), "other", tpl, "Ableton AGR", "", def_base, def_quant},
            "", file.filename().string()};
}

UserScanResult scan_user_directory(const fs::path &directory, size_t max_count) {
    UserScanResult result;
    std::error_code ec;
    if (directory.empty() || !fs::is_directory(directory, ec))
        return result;

    struct FoundFile {
        fs::path path;
        std::string folder;
        std::string rel_id;
    };
    std::vector<FoundFile> entries;

    auto collect = [&](auto &&self, const fs::path &dir, const std::string &folder, int depth) -> void {
        if (depth > 2)
            return;
        std::error_code it_ec;
        for (const auto &entry : fs::directory_iterator(dir, it_ec)) {
            if (it_ec)
                break;
            std::error_code st_ec;
            const auto st = entry.symlink_status(st_ec);
            if (st_ec)
                continue;
            const std::string fname = entry.path().filename().string();
            if (fname.empty() || fname[0] == '.')
                continue;
            if (fs::is_regular_file(st)) {
                const std::string ext = lower_ext(entry.path());
                if (ext == ".json" || ext == ".mid" || ext == ".midi" || ext == ".agr") {
                    std::string rel = folder.empty() ? fname : (folder + "/" + fname);
                    entries.push_back({entry.path(), folder, std::move(rel)});
                }
            } else if (fs::is_directory(st) && depth < 2) {
                std::string next_folder = folder.empty() ? fname : (folder + "/" + fname);
                self(self, entry.path(), next_folder, depth + 1);
            }
        }
    };
    collect(collect, directory, "", 0);

    for (const auto &f : entries) {
        if (result.grooves.size() >= max_count)
            break;
        const std::string ext = lower_ext(f.path);
        try {
            ImportedGroove item;
            if (ext == ".json") {
                item.groove = read_groove(f.path);
            } else if (ext == ".mid" || ext == ".midi") {
                item = read_midi_groove(f.path);
            } else if (ext == ".agr") {
                item = read_agr_groove(f.path);
            } else {
                continue;
            }
            item.folder = f.folder;
            item.rel_id = f.rel_id;
            result.grooves.push_back(std::move(item));
        } catch (const std::exception &) {
            ++result.skipped;
        }
    }

    std::sort(result.grooves.begin(), result.grooves.end(), [](const ImportedGroove &a, const ImportedGroove &b) {
        const auto fa = to_lower(a.folder);
        const auto fb = to_lower(b.folder);
        if (fa != fb)
            return fa < fb;
        const auto na = to_lower(a.groove.name);
        const auto nb = to_lower(b.groove.name);
        if (na != nb)
            return na < nb;
        return a.rel_id < b.rel_id;
    });
    return result;
}
