#include "edits.hpp"
#include "json_io.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

[[noreturn]] void error(const std::string &message) {
    throw std::runtime_error(message);
}

[[noreturn]] void system_error(const std::string &operation) {
    throw std::system_error(errno, std::generic_category(), operation);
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

} // namespace

std::string clip_label(const Clip &clip) {
    return "track " + std::to_string(clip.column + 1) + ", row " + std::to_string(clip.row);
}

namespace {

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

} // namespace

Changes plan_edits(const Bridge &bridge, const Project &project, const EditOptions &args,
                   const GrooveTemplate &groove, const Preview &preview) {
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
        if (col < 0 || col >= project.columns || track == tracks.end()) {
            if (args.skip_missing)
                continue;
            error(target + " does not exist in the current project");
        }
        if (track->second.type == "audio") {
            if (args.skip_missing)
                continue;
            error(target + " is an audio track");
        }
        if (beyond_list(col))
            error(target + " is beyond the bridge clip list limit for this row");
        if (match == clips.end()) {
            if (args.skip_missing)
                continue;
            error(target + " has no clip in row " + std::to_string(args.row));
        }
        const auto clip = match->second;
        if (!clip.count)
            continue;
        if (clip.length <= 0)
            error(clip_label(clip) + " returned an invalid clip length");
        Notes before = bridge.read(clip);
        Notes after = before;
        auto end = std::lower_bound(after.begin(), after.end(), clip.length,
            [](const GrooveNote &note, int32_t tick) { return note.tick < tick; });
        auto options = GrooveOptions{args.amount, args.keep_feel, track->second.type == "drum"};
        const auto count = static_cast<size_t>(end - after.begin());
        const auto status = args.quantize
            ? groove_apply_pool(after.data(), count, clip.length, &groove, options,
                                args.velocity.value_or(args.amount), args.base, *args.quantize)
            : (args.velocity
                ? groove_apply_with_velocity(after.data(), count, clip.length, &groove, options, *args.velocity)
                : groove_apply(after.data(), count, clip.length, &groove, options));
        if (status == GROOVE_NO_ROOM)
            error(clip_label(clip) + " has more drum hits than can fit without reordering or overlapping them");
        if (status != GROOVE_OK)
            error(clip_label(clip) + " could not be processed by the groove engine");
        if (args.humanise_timing > 0 || args.humanise_velocity > 0) {
            const auto hum = groove_humanise(after.data(), count, clip.length, {
                args.humanise_timing,
                args.humanise_velocity,
                args.humanise_seed,
                args.humanise_tight_downbeats,
                track->second.type == "drum"
            });
            if (hum == GROOVE_NO_ROOM)
                error(clip_label(clip) + " has more drum hits than can fit without reordering or overlapping them");
            if (hum != GROOVE_OK)
                error(clip_label(clip) + " could not be processed by the humaniser");
        }
        changes.push_back({clip, track_id(track->second), std::move(before), std::move(after)});
    }
    check_revision(bridge, project);

    for (auto &change : changes) {
        if (preview)
            preview(change.clip, change.before, change.after);
        std::sort(change.after.begin(), change.after.end(), note_less);
    }
    changes.erase(std::remove_if(changes.begin(), changes.end(), [](const ClipEdit &change) {
        return same_notes(change.before, change.after);
    }), changes.end());
    return changes;
}

namespace {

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

Notes read_change(const Bridge &bridge, const ClipEdit &change, const std::map<int, Track> &tracks,
                  const std::map<ClipKey, Clip> &clips) {
    auto track = tracks.find(change.clip.column);
    auto clip = clips.find({change.clip.column, change.clip.row});
    if (track == tracks.end() || track_id(track->second) != change.track_id ||
        clip == clips.end() || clip->second.length != change.clip.length ||
        clip->second.loop_length != change.clip.loop_length)
        error(clip_label(change.clip) + " changed identity or loop length");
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

void check_clip(const Bridge &bridge, const ClipEdit &change, const Notes &expected, uint32_t epoch) {
    const auto project = check_project(bridge, epoch);
    const auto actual = read_change(bridge, change, bridge.tracks(), bridge.clips());
    check_revision(bridge, project);
    if (!same_notes(actual, expected))
        error(clip_label(change.clip) + " changed before Groove could write it");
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
            error(clip_label(change.clip) + " failed readback (expected " + std::to_string(expected.size()) +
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
        error(clip_label(change.clip) + " no longer matches the Groove snapshot; review " + active.string());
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

} // namespace

void apply_edits(Bridge &bridge, const fs::path &state_dir, const Project &project, Changes changes) {
    State state(state_dir, bridge.endpoint());
    const auto pending = state.file("pending", project.epoch);
    if (fs::exists(pending))
        error("an interrupted Groove edit needs recovery for this project; run groove undo with the same transport");
    if (changes.empty())
        return;

    write_snapshot(pending, state, project.epoch, changes);
    size_t attempted = 0;
    try {
        check_revision(bridge, project);
        for (const auto &change : changes) {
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
}

Changes undo_edits(Bridge &bridge, const fs::path &state_dir, const Project &project) {
    State state(state_dir, bridge.endpoint());
    const auto pending = state.file("pending", project.epoch);
    const bool recovering = fs::exists(pending);
    const auto active = recovering ? pending : state.file("undo", project.epoch);
    if (!fs::exists(active))
        error("no Groove snapshot for project epoch " + std::to_string(project.epoch) + " on this endpoint");
    auto changes = load_snapshot(active, state, project.epoch);
    restore(bridge, changes, project, recovering, active, pending);
    return changes;
}
