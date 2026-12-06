extern "C" {
#include "engine.h"
}

#include "edits.hpp"
#include "templates.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <pthread.h>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

constexpr int user_limit = 32;
constexpr int last_target = 10;
constexpr int state_version = 1;
constexpr auto confirm_delay = 450ms;
constexpr auto confirm_window = 15s;
constexpr auto default_preset = "straight-humanised";

constexpr uint32_t hash_id(const char *text, uint32_t hash = 2166136261u) {
    while (*text)
        hash = (hash ^ static_cast<unsigned char>(*text++)) * 16777619u;
    return hash;
}

constexpr uint32_t preset_id(const char *name) {
    return hash_id(name, hash_id("preset:"));
}

constexpr uint32_t default_id = preset_id(default_preset);

enum Action : unsigned { none, apply, undo };

struct UserPreset {
    uint32_t id;
    UserGroove groove;
};

struct Preset {
    uint32_t id;
    const char *name;
    const GrooveTemplate *pattern;
};

struct Preparation {
    Action action = none;
    unsigned revision = 0;
    Clock::time_point earliest{};
    Clock::time_point expires{};
    Project project{};
    Changes changes;
    std::array<char, 72> preview{};
};

class Plugin {
public:
    explicit Plugin(const char *data_dir)
        : directory_(fs::path(data_dir && *data_dir ? data_dir : ".") / "Groove"),
          thread_(&Plugin::work, this) {}

    ~Plugin() {
        stop_ = true;
        wake_.notify_one();
        thread_.join();
    }

    void set(const char *key, const char *value);
    int get(const char *key, char *out, int size);

private:
    static constexpr uint32_t revision_mask = 0x1fffffffu;
    static constexpr uint32_t confirm_bit = 4u;

    void changed();
    void press(Action action);
    void work();
    void status(const char *text, const char *preview = "");
    void scan();
    Preparation prepare(Bridge &bridge, Action action, uint32_t revision);
    void finish(Bridge &bridge, Preparation &ready);
    Preset preset(int index) const;
    int index_of(uint32_t id) const;
    int preset_count() const;

    const fs::path directory_;
    std::vector<UserPreset> users_;
    std::atomic<bool> library_ready_{false};
    std::atomic<uint32_t> selection_{default_id};
    std::atomic<int> amount_{100};
    std::atomic<int> velocity_{100};
    std::atomic<int> target_{0};
    std::atomic<uint32_t> revision_{0};
    std::atomic<uint32_t> mailbox_{0};
    std::atomic<uint32_t> can_confirm_{0};
    std::atomic<bool> stop_{false};
    std::atomic<bool> writing_{false};
    std::mutex wake_lock_;
    std::condition_variable wake_;
    std::mutex status_lock_;
    char status_[72] = "Loading grooves";
    char preview_[72] = "";
    std::thread thread_;
};

int Plugin::preset_count() const {
    return static_cast<int>(groove_preset_count) +
           (library_ready_.load(std::memory_order_acquire) ? static_cast<int>(users_.size()) : 0);
}

Preset Plugin::preset(int index) const {
    const int builtins = static_cast<int>(groove_preset_count);
    if (index < builtins) {
        const auto &factory = groove_presets[index];
        return {preset_id(factory.id), factory.name, &factory.pattern};
    }
    const auto &user = users_[index - builtins];
    return {user.id, user.groove.name.c_str(), &user.groove.pattern};
}

int Plugin::index_of(uint32_t id) const {
    const int count = preset_count();
    for (int i = 0; i < count; ++i) {
        if (preset(i).id == id)
            return i;
    }
    return -1;
}

void Plugin::changed() {
    revision_.fetch_add(1);
    can_confirm_ = 0;
    mailbox_ = 0;
    wake_.notify_one();
}

void Plugin::press(Action action) {
    if (writing_ || !library_ready_.load(std::memory_order_acquire))
        return;

    const uint32_t ticket = ((revision_.load() & revision_mask) << 3) | action;
    const uint32_t event = ticket | (can_confirm_ == ticket ? confirm_bit : 0);
    uint32_t empty = 0;
    if (mailbox_.compare_exchange_strong(empty, event))
        wake_.notify_one();
}

void Plugin::set(const char *key, const char *value) {
    if (!strcmp(key, "state")) {
        // Revoke a pending preview before inspecting any recalled values.
        changed();
        int version, amount, velocity, target;
        unsigned id;
        if (sscanf(value, "Groove %d %x %d %d %d", &version, &id, &amount, &velocity, &target) == 5 &&
            version == state_version && amount >= 0 && amount <= 200 && velocity >= 0 && velocity <= 100 &&
            target >= 0 && target <= last_target) {
            selection_ = id;
            amount_ = amount;
            velocity_ = velocity;
            target_ = target;
        }
        return;
    }

    const int n = atoi(value);
    if (!strcmp(key, "apply") || !strcmp(key, "undo")) {
        if (n == 1)
            press(!strcmp(key, "apply") ? apply : undo);
        return;
    }
    if (!strcmp(key, "groove")) {
        const uint32_t id = preset(std::clamp(n, 0, preset_count() - 1)).id;
        if (selection_.exchange(id) != id)
            changed();
        return;
    }
    auto update = [&](std::atomic<int> &param, int limit) {
        const int setting = std::clamp(n, 0, limit);
        if (param.exchange(setting) != setting)
            changed();
    };
    if (!strcmp(key, "amount"))
        update(amount_, 200);
    else if (!strcmp(key, "velocity"))
        update(velocity_, 100);
    else if (!strcmp(key, "target"))
        update(target_, last_target);
}

int Plugin::get(const char *key, char *out, int size) {
    if (size <= 0)
        return 0;
    if (!strcmp(key, "state"))
        return snprintf(out, size, "Groove %d %08x %d %d %d", state_version, selection_.load(),
                        amount_.load(), velocity_.load(), target_.load());
    if (!strcmp(key, "groove") || !strcmp(key, "groove_display") || !strcmp(key, "groove_name_text")) {
        const int found = index_of(selection_);
        if (!strcmp(key, "groove"))
            return snprintf(out, size, "%d", found < 0 ? index_of(default_id) : found);
        const char *name = found < 0 ? "Missing saved groove" : preset(found).name;
        return snprintf(out, size, "%s", name);
    }
    if (!strcmp(key, "amount"))
        return snprintf(out, size, "%d", amount_.load());
    if (!strcmp(key, "velocity"))
        return snprintf(out, size, "%d", velocity_.load());
    if (!strcmp(key, "target"))
        return snprintf(out, size, "%d", target_.load());
    if (!strcmp(key, "status") || !strcmp(key, "preview")) {
        std::unique_lock<std::mutex> read(status_lock_, std::try_to_lock);
        if (!read)
            return 0;
        return snprintf(out, size, "%s", !strcmp(key, "status") ? status_ : preview_) + 1;
    }
    if (!strcmp(key, "pad") || !strcmp(key, "apply") || !strcmp(key, "undo"))
        return snprintf(out, size, "0");
    return 0;
}

void Plugin::status(const char *text, const char *preview) {
    std::lock_guard<std::mutex> lock(status_lock_);
    snprintf(status_, sizeof status_, "%.*s", static_cast<int>(strcspn(text, "\r\n")), text);
    snprintf(preview_, sizeof preview_, "%s", preview);
}

void Plugin::scan() {
    unsigned skipped = 0;
    for (const auto &file : groove_files(directory_)) {
        if (stop_ || users_.size() == user_limit)
            break;
        try {
            auto groove = read_groove(file);
            const uint32_t id = hash_id(file.filename().c_str(), hash_id("user:"));
            const bool duplicate = std::any_of(users_.begin(), users_.end(),
                                               [&](const auto &other) { return id == other.id; });
            if (duplicate || index_of(id) >= 0)
                ++skipped;
            else
                users_.push_back({id, std::move(groove)});
        } catch (const std::exception &) {
            ++skipped;
        }
    }
    char text[64];
    if (users_.empty() && !skipped)
        snprintf(text, sizeof text, "Ready");
    else
        snprintf(text, sizeof text, "Ready. %zu user grooves, %u skipped", users_.size(), skipped);
    status(text);
}

Preparation Plugin::prepare(Bridge &bridge, Action action, uint32_t revision) {
    Preparation next;
    const auto started = Clock::now();
    status(action == apply ? "Reading clips" : "Checking project");
    next.project = bridge.hello();
    if (action == apply) {
        const auto &project = next.project;
        const int groove = index_of(selection_);
        if (groove < 0)
            throw std::runtime_error("Pick a groove. The saved file is missing.");
        if (project.selected_row < 0 || project.selected_row >= project.rows)
            throw std::runtime_error("Select Main or a Clip Matrix slot.");
        EditOptions options;
        options.row = project.selected_row;
        options.amount = static_cast<uint16_t>(amount_.load());
        options.velocity = static_cast<unsigned>(velocity_.load());
        int target = target_;
        if (target == last_target) {
            options.all = true;
        } else if (target == last_target - 1) {
            options.tracks = {0, 1, 2, 3, 4, 5, 6, 7};
            options.skip_missing = true;
        } else {
            if (target == 0 && project.selected_column < 0)
                throw std::runtime_error("Choose a track or a numbered target.");
            options.tracks.insert(target == 0 ? project.selected_column : target - 1);
        }

        size_t hit_count = 0;
        int earliest = 0, latest = 0;
        auto preview = [&](const Clip &, const Notes &before, const Notes &after) {
            for (size_t i = 0; i < before.size(); ++i) {
                int shift = after[i].tick - before[i].tick;
                earliest = std::min(earliest, shift);
                latest = std::max(latest, shift);
                hit_count += shift != 0 || before[i].velocity != after[i].velocity ||
                             before[i].length != after[i].length;
            }
        };
        next.changes = plan_edits(bridge, project, options, *preset(groove).pattern, preview);
        if (next.changes.empty()) {
            status("No notes would change");
            return {};
        }
        snprintf(next.preview.data(), next.preview.size(), "Row %d | %zu clips | %zu notes | %+d to %+d ticks",
                 project.selected_row, next.changes.size(), hit_count, earliest, latest);
        status("Preview", next.preview.data());
    } else {
        status("Undo preview");
    }

    next.action = action;
    next.revision = revision;
    next.earliest = started + confirm_delay;
    next.expires = Clock::now() + confirm_window;
    return next;
}

void Plugin::finish(Bridge &bridge, Preparation &ready) {
    writing_ = true;
    status(ready.action == apply ? "Applying and checking notes" : "Restoring and checking notes");
    char done[72];
    if (ready.action == apply) {
        const size_t count = ready.changes.size();
        apply_edits(bridge, directory_ / ".undo", ready.project, std::move(ready.changes));
        snprintf(done, sizeof done, "Applied to %zu clips. Notes verified.", count);
    } else {
        const size_t count = undo_edits(bridge, directory_ / ".undo", ready.project).size();
        snprintf(done, sizeof done, "Restored %zu clips. Notes verified.", count);
    }
    status(done);
}

void Plugin::work() {
    sched_param schedule{};
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &schedule);
    try {
        scan();
    } catch (const std::exception &) {
        status("Could not read Groove folder");
    }
    library_ready_.store(true, std::memory_order_release);
    Preparation staged;
    Bridge bridge;
    while (!stop_) {
        try {
            const uint32_t revision = revision_.load() & revision_mask;
            const auto now = Clock::now();
            if (staged.action != none && (staged.revision != revision || now >= staged.expires)) {
                staged = {};
                can_confirm_ = 0;
                status("Ready");
            }
            if (staged.action != none && now >= staged.earliest) {
                const uint32_t ticket = (staged.revision << 3) | staged.action;
                if (can_confirm_.exchange(ticket) != ticket)
                    status(staged.action == apply ? "Tap Apply again to write" : "Tap Undo again to restore",
                           staged.preview.data());
            }

            const uint32_t event = mailbox_.exchange(0);
            const auto action = static_cast<Action>(event & 3);
            if (action != none && (event >> 3) == revision) {
                if ((event & confirm_bit) && staged.action == action && staged.revision == revision &&
                    (revision_.load() & revision_mask) == revision) {
                    can_confirm_ = 0;
                    finish(bridge, staged);
                    staged = {};
                    mailbox_ = 0;
                    writing_ = false;
                } else if (staged.action != action) {
                    can_confirm_ = 0;
                    bridge.open_socket(stop_);
                    staged = prepare(bridge, action, revision);
                }
            }
        } catch (const std::exception &error) {
            staged = {};
            can_confirm_ = 0;
            writing_ = false;
            if (!stop_) {
                const char *msg = error.what();
                if (strstr(msg, "connect to bridge"))
                    msg = "Clip Bridge unavailable";
                status(msg);
            }
        }
        std::unique_lock<std::mutex> wait(wake_lock_);
        wake_.wait_for(wait, staged.action == none ? 100ms : 20ms, [&] { return stop_ || mailbox_ != 0; });
    }
}

void *create(const char *data_dir) {
    try { return new Plugin(data_dir); }
    catch (const std::exception &) { return nullptr; }
}
void destroy(void *instance) { delete static_cast<Plugin *>(instance); }
void midi(void *, const uint8_t *, int) {}
void set(void *instance, const char *key, const char *value) {
    static_cast<Plugin *>(instance)->set(key, value);
}
int get(void *instance, const char *key, char *out, int size) {
    return static_cast<Plugin *>(instance)->get(key, out, size);
}
void render(void *, int16_t *out, int frames) {
    std::fill_n(out, frames * 2, 0);
}
void process(void *, const int16_t *in, int16_t *out, int frames) {
    std::memmove(out, in, frames * 2 * sizeof(*out));
}
const mpc_engine_t engine{create, destroy, midi, set, get, render, process, nullptr};

} // namespace

extern "C" const mpc_engine_t *mpc_engine(void) {
    return &engine;
}

// The wrapper declares this as optional. Mach-O still needs a definition for
// its weak reference when linking the same wrapper for offline host tests.
#ifdef __APPLE__
extern "C" int mpc_engine_changed(void *, char *, int) {
    return 0;
}
#endif
