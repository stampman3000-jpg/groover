#include "bridge.hpp"
#include "groove.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

const char usage[] =
    "Usage: groove [--ssh user@host | --local] <command>\n"
    "  list\n"
    "  apply <preset|file.json> (--tracks 1,3 | --all) [--amount 0..200] [--row 0] [--keep-feel]\n"
    "  dry-run <preset|file.json> (--tracks 1,3 | --all) [--amount 0..200] [--row 0] [--keep-feel]\n"
    "  undo\n";

struct Arguments {
    std::string command;
    std::string remote;
    std::string groove;
    std::set<int> tracks;
    int row = 0;
    uint16_t amount = 100;
    bool all = false;
    bool keep_feel = false;
};

struct Change {
    Clip clip;
    std::string track_id;
    Notes before;
    Notes after;
};

using Changes = std::vector<Change>;

[[noreturn]] void error(const std::string &message) {
    throw std::runtime_error(message);
}

[[noreturn]] void system_error(const std::string &operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

std::string getenv_or(const char *key, const std::string &fallback = {}) {
    const auto *value = std::getenv(key);
    return value && *value ? value : fallback;
}

int integer(const std::string &value, int low, int high, const std::string &label) {
    int n;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), n);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || n < low || n > high)
        error(label + " must be between " + std::to_string(low) + " and " + std::to_string(high));
    return n;
}

Arguments parse_args(int argc, char **argv) {
    Arguments result;
    bool transport = false;
    std::set<std::string> seen;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            result.command = "help";
            return result;
        }
        if (arg == "--ssh" || arg == "--local") {
            if (transport)
                error("choose one bridge transport");
            transport = true;
            if (arg == "--ssh") {
                if (++i == argc || !*argv[i] || *argv[i] == '-')
                    error("--ssh needs a destination such as root@192.168.2.2");
                result.remote = argv[i];
            }
            continue;
        }
        if (result.command.empty()) {
            if (arg != "list" && arg != "undo" && arg != "apply" && arg != "dry-run")
                error("unknown command " + arg + " (see groove --help)");
            result.command = arg;
            continue;
        }
        if (result.command == "list" || result.command == "undo")
            error(result.command + " does not take " + arg);
        if (result.groove.empty()) {
            if (!arg.empty() && arg.front() == '-')
                error("provide a preset or JSON file after " + result.command);
            result.groove = arg;
            continue;
        }
        if (!seen.insert(arg).second)
            error("duplicate option " + arg);
        if (arg == "--all") {
            result.all = true;
        } else if (arg == "--keep-feel") {
            result.keep_feel = true;
        } else if (arg == "--amount" || arg == "--row" || arg == "--tracks") {
            if (++i == argc)
                error(arg + " needs a value");
            std::string value = argv[i];
            if (arg == "--amount") {
                result.amount = static_cast<uint16_t>(integer(value, 0, 200, arg));
            } else if (arg == "--row") {
                result.row = integer(value, 0, 127, arg);
            } else {
                size_t start = 0;
                for (;;) {
                    size_t end = value.find(',', start);
                    int track = integer(value.substr(start, end - start), 1, 128, "track number");
                    if (!result.tracks.insert(track - 1).second)
                        error("track " + std::to_string(track) + " was specified twice");
                    if (end == std::string::npos)
                        break;
                    start = end + 1;
                }
            }
        } else {
            error("unknown option " + arg);
        }
    }
    if (result.command.empty())
        result.command = "help";
    if (result.command == "apply" || result.command == "dry-run") {
        if (result.groove.empty() || result.all == !result.tracks.empty())
            error("provide a groove and choose either --tracks or --all");
    }
    return result;
}

fs::path user_dir(const char *override, const char *xdg, const char *home_suffix) {
    auto p = getenv_or(override);
    if (!p.empty())
        return p;
    p = getenv_or(xdg);
    if (!p.empty())
        return fs::path(p) / "mpc-groove";
    p = getenv_or("HOME");
    if (p.empty())
        error(std::string("set ") + override + " or HOME");
    return fs::path(p) / home_suffix / "mpc-groove";
}

fs::path saved_dir() {
    auto p = getenv_or("GROOVE_DIR");
    return p.empty() ? user_dir("GROOVE_DIR", "XDG_DATA_HOME", ".local/share") / "grooves" : fs::path(p);
}

Json read_json(const fs::path &file, size_t size_limit) {
    if (!fs::is_regular_file(file))
        error("file not found: " + file.string());
    if (fs::file_size(file) > size_limit)
        error("file is too large: " + file.string());
    std::ifstream stream(file);
    if (!stream)
        error("could not open " + file.string());
    try {
        return Json::parse(stream);
    } catch (const Json::exception &ex) {
        error(file.string() + ": " + ex.what());
    }
}

int64_t json_int(const Json &value, int64_t low, int64_t high, const std::string &key) {
    if (!value.is_number_integer() ||
        (value.is_number_unsigned() && value.get<uint64_t>() > static_cast<uint64_t>(high)))
        error("invalid JSON integer for " + key);
    int64_t n = value.get<int64_t>();
    if (n < low || n > high)
        error("JSON integer out of range for " + key);
    return n;
}

int64_t json_int(const Json &object, const char *key, int64_t low, int64_t high) {
    return json_int(object.at(key), low, high, key);
}

std::pair<std::string, GrooveTemplate> file_groove(const fs::path &file) {
    const Json data = read_json(file, 256 * 1024);
    json_int(data, "version", 1, 1);
    const auto name = data.at("name").get<std::string>();
    if (name.empty() || name.find_first_of("\r\n\t") != std::string::npos)
        error("invalid groove name in " + file.string());
    GrooveTemplate result{};
    result.bars = static_cast<unsigned>(json_int(data, "bars", 1, 4));
    result.resolution = static_cast<unsigned>(json_int(data, "resolution", 8, 32));
    const auto &slots = data.at("slots");
    if (!slots.is_array() || slots.size() != result.bars * result.resolution ||
        (result.bars != 1 && result.bars != 2 && result.bars != 4) ||
        (result.resolution != 8 && result.resolution != 16 && result.resolution != 32))
        error("invalid grid or slot count in " + file.string());
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto &slot = slots[i];
        result.slots[i] = {
            static_cast<int32_t>(json_int(slot, "offset_ticks", INT32_MIN, INT32_MAX)),
            static_cast<uint16_t>(json_int(slot, "velocity_pct", 0, GROOVE_MAX_FACTOR)),
            static_cast<uint16_t>(slot.contains("length_pct") ?
                json_int(slot, "length_pct", 0, GROOVE_MAX_FACTOR) : 100)
        };
    }
    return {name, result};
}

GrooveTemplate find_groove(const std::string &name) {
    for (size_t i = 0; i < groove_preset_count; ++i) {
        if (name == groove_presets[i].id)
            return groove_presets[i].pattern;
    }
    fs::path file(name);
    if (!fs::is_regular_file(file) && !file.has_parent_path()) {
        if (file.extension() != ".json")
            file += ".json";
        file = saved_dir() / file;
    }
    return file_groove(file).second;
}

void list_grooves() {
    for (size_t i = 0; i < groove_preset_count; ++i)
        std::cout << groove_presets[i].id << '\t' << groove_presets[i].name << '\n';
    const auto dir = saved_dir();
    if (!fs::exists(dir))
        return;
    std::vector<fs::path> files;
    for (const auto &entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto &file : files) {
        try {
            const auto name = file_groove(file).first;
            std::cout << file.stem().string() << '\t' << name << '\t' << file.string() << '\n';
        } catch (const std::exception &ex) {
            std::cerr << "Skipping " << file << " (" << ex.what() << ")\n";
        }
    }
}

std::string fingerprint(const std::string &value) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (unsigned char c : value)
        hash = (hash ^ c) * UINT64_C(1099511628211);
    std::ostringstream hex;
    hex << std::hex << hash;
    return hex.str();
}

std::string track_id(const Track &track) {
    return fingerprint(track.type + '\n' + track.name + '\n' + track.plugin);
}

std::string label(const Clip &clip) {
    return "track " + std::to_string(clip.column + 1) + ", row " + std::to_string(clip.row);
}

Project check_project(const Bridge &bridge, uint32_t epoch) {
    auto now = bridge.hello();
    if (now.epoch != epoch)
        error("the MPC project epoch changed from " + std::to_string(epoch) + " to " + std::to_string(now.epoch));
    return now;
}

void check_revision(const Bridge &bridge, const Project &reference) {
    if (check_project(bridge, reference.epoch).revision != reference.revision)
        error("the MPC project or selection changed while reading clips; leave the sequence selected and retry");
}

Changes plan(const Bridge &bridge, const Project &project, const Arguments &args,
             const GrooveTemplate &groove, bool preview) {
    if (args.row >= project.rows)
        error("row is outside the current MPC Clip Matrix");
    const auto tracks = bridge.tracks();
    const auto clips = bridge.clips();
    const auto beyond_list = [&](int col) {
        // LIST is ordered by column, then row, and can stop at 512 records.
        return clips.size() == bridge_clip_list_limit && ClipKey{col, args.row} > clips.rbegin()->first;
    };
    std::set<int> selected = args.tracks;
    if (args.all) {
        for (const auto &[column, track] : tracks) {
            if (track.type == "audio")
                continue;
            if (beyond_list(column))
                error("the bridge clip list reached its limit before all tracks in this row could be checked");
            const auto match = clips.find({column, args.row});
            if (match != clips.end() && match->second.count != 0)
                selected.insert(column);
        }
    }

    Changes changes;
    for (int col : selected) {
        auto track = tracks.find(col);
        auto match = clips.find({col, args.row});
        const auto target = "track " + std::to_string(col + 1);
        if (col >= project.columns || track == tracks.end())
            error(target + " does not exist in the current project");
        if (track->second.type == "audio")
            error(target + " is an audio track");
        if (beyond_list(col))
            error(target + " is beyond the bridge clip list limit for this row");
        if (match == clips.end())
            error(target + " has no clip in row " + std::to_string(args.row));
        const auto clip = match->second;
        if (!clip.count)
            continue;
        if (clip.length <= 0)
            error(label(clip) + " returned an invalid clip length");
        Notes before = bridge.read(clip);
        Notes after = before;
        auto end = std::lower_bound(after.begin(), after.end(), clip.length,
            [](const GrooveNote &note, int32_t tick) { return note.tick < tick; });
        auto options = GrooveOptions{args.amount, args.keep_feel, track->second.type == "drum"};
        auto status = groove_apply(after.data(), static_cast<size_t>(end - after.begin()), clip.length, &groove, options);
        if (status == GROOVE_NO_ROOM)
            error(label(clip) + " has more drum hits than can fit without reordering or overlapping them");
        if (status != GROOVE_OK)
            error(label(clip) + " could not be processed by the groove engine");
        changes.push_back({clip, track_id(track->second), std::move(before), std::move(after)});
    }
    check_revision(bridge, project);

    if (preview && !changes.empty()) {
        std::cout << "Track  Row  Note  Tick before  Tick after  Delta  Vel before  Vel after  Len before  Len after\n";
        for (const auto &change : changes) {
            for (size_t i = 0; i < change.before.size(); ++i) {
                const auto &a = change.before[i];
                const auto &b = change.after[i];
                if (a.tick >= change.clip.length)
                    break;
                std::cout << std::right << std::setw(5) << change.clip.column + 1 << std::setw(5) << change.clip.row
                          << std::setw(6) << unsigned(a.pitch) << std::setw(13) << a.tick << std::setw(12) << b.tick
                          << std::setw(7) << b.tick - a.tick << std::setw(12) << unsigned(a.velocity)
                          << std::setw(11) << unsigned(b.velocity) << std::setw(12) << a.length
                          << std::setw(11) << b.length << '\n';
            }
        }
    }
    for (auto &change : changes)
        std::sort(change.after.begin(), change.after.end(), note_less);
    changes.erase(std::remove_if(changes.begin(), changes.end(), [](const Change &change) {
        return same_notes(change.before, change.after);
    }), changes.end());
    return changes;
}

class State {
public:
    State(const fs::path &root, std::string endpoint) : endpoint(std::move(endpoint)) {
        dir = root / fingerprint(this->endpoint);
        fs::create_directories(dir);
        const fs::path file = dir / "lock";
        fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0)
            system_error("open Groove lock");
        if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
            int saved = errno;
            close(fd);
            if (saved == EWOULDBLOCK)
                error("another Groove command is editing this bridge endpoint");
            errno = saved;
            system_error("lock Groove state");
        }
    }

    ~State() { close(fd); }
    State(const State &) = delete;
    State &operator=(const State &) = delete;

    fs::path file(const std::string &kind, uint32_t epoch) const {
        return dir / (kind + "-" + std::to_string(epoch) + ".json");
    }

    const std::string endpoint;

private:
    fs::path dir;
    int fd;
};

Json pack_notes(const Notes &notes) {
    Json values = Json::array();
    for (const auto &note : notes)
        values.push_back({note.tick, note.pitch, note.velocity, note.length, note.probability});
    return values;
}

Notes unpack_notes(const Json &data) {
    if (!data.is_array() || data.size() > 2048)
        error("invalid notes in the undo snapshot");
    Notes notes;
    notes.reserve(data.size());
    for (const auto &entry : data) {
        if (!entry.is_array() || entry.size() != 5)
            error("invalid note in the undo snapshot");
        notes.push_back({static_cast<int32_t>(json_int(entry[0], 0, INT32_MAX, "tick")),
                         static_cast<int32_t>(json_int(entry[3], 1, INT32_MAX, "length")),
                         static_cast<uint8_t>(json_int(entry[1], 0, 127, "note")),
                         static_cast<uint8_t>(json_int(entry[2], 1, 127, "velocity")),
                         static_cast<uint8_t>(json_int(entry[4], 0, 100, "probability"))});
    }
    if (!std::is_sorted(notes.begin(), notes.end(), note_less))
        error("invalid note order in the undo snapshot");
    return notes;
}

void write_snapshot(const fs::path &file, const State &state, uint32_t epoch, const Changes &changes) {
    Json clips = Json::array();
    for (const auto &change : changes) {
        clips.push_back({{"track", change.clip.column + 1}, {"row", change.clip.row},
                         {"length", change.clip.length}, {"loop_length", change.clip.loop_length},
                         {"track_id", change.track_id}, {"before", pack_notes(change.before)},
                         {"after", pack_notes(change.after)}});
    }
    const auto encoded = Json{{"version", 1}, {"epoch", epoch}, {"endpoint", state.endpoint},
                              {"clips", std::move(clips)}}.dump() + '\n';
    auto temporary = file.string() + ".XXXXXX";
    int fd = mkstemp(temporary.data());
    if (fd < 0)
        system_error("create Groove snapshot");
    try {
        for (size_t i = 0; i < encoded.size();) {
            ssize_t written = ::write(fd, encoded.data() + i, encoded.size() - i);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                system_error("write Groove snapshot");
            i += static_cast<size_t>(written);
        }
        if (fsync(fd) < 0)
            system_error("flush Groove snapshot");
        int status = close(fd);
        fd = -1;
        if (status < 0)
            system_error("close Groove snapshot");
        fs::rename(temporary, file);
    } catch (...) {
        if (fd >= 0)
            close(fd);
        unlink(temporary.c_str());
        throw;
    }
}

Changes load_snapshot(const fs::path &file, const State &state, uint32_t epoch) {
    const auto data = read_json(file, 32 * 1024 * 1024);
    json_int(data, "version", 1, 1);
    if (json_int(data, "epoch", 1, UINT32_MAX) != epoch || data.at("endpoint") != state.endpoint)
        error("undo snapshot belongs to a different project epoch or bridge endpoint");
    const auto &clips = data.at("clips");
    if (!clips.is_array() || clips.empty() || clips.size() > 128)
        error("invalid clip list in the undo snapshot");
    std::set<ClipKey> seen;
    Changes changes;
    for (const auto &entry : clips) {
        int col = static_cast<int>(json_int(entry, "track", 1, 128)) - 1;
        int row = static_cast<int>(json_int(entry, "row", 0, 127));
        int32_t length = static_cast<int32_t>(json_int(entry, "length", 1, INT32_MAX));
        int32_t loop = static_cast<int32_t>(json_int(entry, "loop_length", 0, INT32_MAX));
        auto before = unpack_notes(entry.at("before"));
        auto after = unpack_notes(entry.at("after"));
        if (before.size() != after.size() || before.empty() || !seen.emplace(col, row).second)
            error("invalid change in the undo snapshot");
        changes.push_back({{col, row, length, loop, before.size()}, entry.at("track_id").get<std::string>(),
                           std::move(before), std::move(after)});
    }
    return changes;
}

Notes read_change(const Bridge &bridge, const Change &change, const std::map<int, Track> &tracks,
                  const std::map<ClipKey, Clip> &clips) {
    auto track = tracks.find(change.clip.column);
    auto clip = clips.find({change.clip.column, change.clip.row});
    if (track == tracks.end() || track_id(track->second) != change.track_id ||
        clip == clips.end() || clip->second.length != change.clip.length ||
        clip->second.loop_length != change.clip.loop_length)
        error(label(change.clip) + " changed identity or loop length");
    return bridge.read(clip->second);
}

std::vector<Notes> observe(const Bridge &bridge, const Changes &changes, const Project &project) {
    const auto tracks = bridge.tracks();
    const auto clips = bridge.clips();
    std::vector<Notes> result;
    result.reserve(changes.size());
    for (const auto &change : changes)
        result.push_back(read_change(bridge, change, tracks, clips));
    check_revision(bridge, project);
    return result;
}

void check_clip(const Bridge &bridge, const Change &change, const Notes &expected, uint32_t epoch) {
    const auto project = check_project(bridge, epoch);
    const auto actual = read_change(bridge, change, bridge.tracks(), bridge.clips());
    check_revision(bridge, project);
    if (!same_notes(actual, expected))
        error(label(change.clip) + " changed before Groove could write it");
}

bool partial_batch(const Clip &clip, const Notes &full, const Notes &current) {
    // REPLACE clears the in-loop region on its first successful 512-note batch.
    // Later successful batches append to that prefix, leaving the off-loop tail alone.
    auto outside = [&](const Notes &notes) {
        return std::lower_bound(notes.begin(), notes.end(), clip.length,
            [](const GrooveNote &note, int32_t tick) { return note.tick < tick; });
    };
    const auto current_end = outside(current);
    const auto full_end = outside(full);
    auto in_loop = current_end - current.begin();
    if (in_loop == 0 || in_loop % 512 != 0 || in_loop >= full_end - full.begin())
        return false;
    Notes prefix(full.begin(), full.begin() + in_loop);
    prefix.insert(prefix.end(), full_end, full.end());
    return same_notes(current, prefix);
}

void verify(const Bridge &bridge, const Changes &changes, uint32_t epoch, bool restoring) {
    const auto current = observe(bridge, changes, check_project(bridge, epoch));
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto &change = changes[i];
        const auto &expected = restoring ? change.before : change.after;
        if (!same_notes(current[i], expected))
            error(label(change.clip) + " failed readback (expected " + std::to_string(expected.size()) +
                  " notes, found " + std::to_string(current[i].size()) + ")");
    }
}

void restore(Bridge &bridge, const Changes &changes, const Project &project, bool recovering,
             const fs::path &active, const fs::path &pending) {
    const auto current = observe(bridge, changes, project);
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto &change = changes[i];
        if (same_notes(current[i], change.after))
            continue;
        if (recovering && (same_notes(current[i], change.before) ||
            partial_batch(change.clip, change.before, current[i]) ||
            partial_batch(change.clip, change.after, current[i])))
            continue;
        error(label(change.clip) + " no longer matches the Groove snapshot; review " + active.string());
    }
    if (active != pending)
        fs::rename(active, pending);
    check_revision(bridge, project);
    bool wrote = false;
    for (size_t i = changes.size(); i > 0; --i) {
        const auto &change = changes[i - 1];
        if (same_notes(current[i - 1], change.before))
            continue;
        if (wrote)
            check_clip(bridge, change, current[i - 1], project.epoch);
        bridge.write(change.clip, change.before, project.epoch);
        wrote = true;
    }
    verify(bridge, changes, project.epoch, true);
    fs::remove(pending);
}

void apply(Bridge &bridge, const State &state, const Project &project, Changes changes) {
    const auto pending = state.file("pending", project.epoch);
    if (fs::exists(pending))
        error("an interrupted Groove edit needs recovery for this project; run groove undo with the same transport");
    if (changes.empty()) {
        std::cout << "No notes changed.\n";
        return;
    }

    write_snapshot(pending, state, project.epoch, changes);
    size_t attempted = 0;
    try {
        check_revision(bridge, project);
        for (const auto &change : changes) {
            if (attempted != 0)
                check_clip(bridge, change, change.before, project.epoch);
            ++attempted;
            bridge.write(change.clip, change.after, project.epoch);
        }
        verify(bridge, changes, project.epoch, false);
        fs::rename(pending, state.file("undo", project.epoch));
    } catch (const std::exception &ex) {
        if (attempted == 0) {
            fs::remove(pending);
            throw;
        }
        changes.resize(attempted);
        try {
            restore(bridge, changes, check_project(bridge, project.epoch), true, pending, pending);
        } catch (const std::exception &recovery) {
            error(std::string(ex.what()) + "\nRecovery is pending in " + pending.string() + " (" + recovery.what() + ")");
        }
        error(std::string(ex.what()) + "\nRestored the original clips and verified readback.");
    }
    for (const auto &change : changes)
        std::cout << "Verified " << change.after.size() << " notes on " << label(change.clip) << '\n';
}

void undo(Bridge &bridge, const State &state, const Project &project) {
    const auto pending = state.file("pending", project.epoch);
    const bool recovering = fs::exists(pending);
    const auto active = recovering ? pending : state.file("undo", project.epoch);
    if (!fs::exists(active))
        error("no Groove snapshot for project epoch " + std::to_string(project.epoch) + " on this endpoint");
    const auto changes = load_snapshot(active, state, project.epoch);
    restore(bridge, changes, project, recovering, active, pending);
    for (const auto &change : changes)
        std::cout << "Restored " << change.before.size() << " notes on " << label(change.clip) << '\n';
}

} // namespace

int main(int argc, char **argv) {
    // Keep snapshots private. Broken sockets report an error rather than
    // terminating before the pending snapshot can be checked.
    umask(0077);
    std::signal(SIGPIPE, SIG_IGN);
    try {
        const auto args = parse_args(argc, argv);
        if (args.command == "help") {
            std::cout << usage;
            return 0;
        }
        if (args.command == "list") {
            list_grooves();
            return 0;
        }
        GrooveTemplate groove{};
        if (!args.groove.empty())
            groove = find_groove(args.groove);

        const char *installed = "/data/mpc-addins/clip-bridge/mpc-clip-ctl";
        bool use_installed = args.remote.empty() && access(installed, X_OK) == 0;
        Bridge bridge(getenv_or("MPC_CLIP_CTL", use_installed ? installed : "mpc-clip-ctl"));
        bridge.open(args.remote);
        if (args.command == "dry-run") {
            const auto changes = plan(bridge, bridge.hello(), args, groove, true);
            std::cout << changes.size() << " clip(s) would change.\n";
            return 0;
        }

        State state(user_dir("GROOVE_STATE_DIR", "XDG_STATE_HOME", ".local/state"), bridge.endpoint());
        const auto project = bridge.hello();
        if (args.command == "undo") {
            undo(bridge, state, project);
        } else {
            apply(bridge, state, project, plan(bridge, project, args, groove, false));
        }
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "groove: " << ex.what() << '\n';
        return 1;
    }
}
