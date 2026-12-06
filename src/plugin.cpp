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
constexpr int category_count = 7;
constexpr int state_version = 2;
constexpr auto confirm_delay = 450ms;
constexpr auto confirm_window = 15s;
constexpr auto default_preset = "straight-humanised";

constexpr const char *category_names[category_count] = {
    "Swing", "Shuffle", "Jazz", "Hip Hop", "African", "Funk", "Other/User"
};

bool iequals(const char *a, const char *b) {
    if (!a || !b)
        return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb)
            return false;
    }
    return *a == *b;
}

int category_index(const char *raw) {
    if (!raw || !*raw)
        return 6;
    if (iequals(raw, "Swing")) return 0;
    if (iequals(raw, "Shuffle")) return 1;
    if (iequals(raw, "Jazz")) return 2;
    if (iequals(raw, "Hip Hop") || iequals(raw, "Hip-Hop") || iequals(raw, "HipHop")) return 3;
    if (iequals(raw, "African")) return 4;
    if (iequals(raw, "Funk")) return 5;
    return 6;
}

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
    int category;
    const GrooveTemplate *pattern;
};

struct Preparation {
    Action action = none;
    unsigned revision = 0;
    Clock::time_point earliest{};
    Clock::time_point expires{};
    Project project{};
    Changes changes;
    std::array<char, 120> preview{};
};

class Plugin {
public:
    explicit Plugin(const char *data_dir)
        : directory_(fs::path(data_dir && *data_dir ? data_dir : ".") / "Groover"),
          legacy_directory_(fs::path(data_dir && *data_dir ? data_dir : ".") / "Groove"),
          thread_(&Plugin::work, this) {}

    ~Plugin() {
        stop_ = true;
        wake_.notify_one();
        thread_.join();
    }

    void set(const char *key, const char *value);
    int get(const char *key, char *out, int size);
    int poll_changed(char *key, int size);

private:
    static constexpr uint32_t revision_mask = 0x1fffffffu;
    static constexpr uint32_t confirm_bit = 4u;
    static constexpr uint32_t changed_seed_bit = 1u;
    static constexpr uint32_t changed_groove_bit = 2u;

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
    int category_count_for(int cat) const;
    int category_nth(int cat, int nth) const;
    int category_pos_of(int cat, uint32_t id) const;
    static int default_category();

    const fs::path directory_;
    const fs::path legacy_directory_;
    std::vector<UserPreset> users_;
    std::atomic<bool> library_ready_{false};
    std::atomic<uint32_t> selection_{default_id};
    std::atomic<int> category_{default_category()};
    std::atomic<int> amount_{100};
    std::atomic<int> velocity_{100};
    std::atomic<int> target_{0};
    std::atomic<int> hum_timing_{0};
    std::atomic<int> hum_velocity_{0};
    std::atomic<int> hum_seed_{1};
    std::atomic<int> hum_tight_{0};
    std::atomic<double> bpm_{120.0};
    std::atomic<uint32_t> seed_rng_{0x12345678u};
    std::atomic<uint32_t> engine_changed_mask_{0};
    std::atomic<uint32_t> revision_{0};
    std::atomic<uint32_t> mailbox_{0};
    std::atomic<uint32_t> can_confirm_{0};
    std::atomic<bool> stop_{false};
    std::atomic<bool> writing_{false};
    std::mutex wake_lock_;
    std::condition_variable wake_;
    std::mutex status_lock_;
    char status_[120] = "Loading grooves";
    char preview_[120] = "";
    std::thread thread_;
};

int Plugin::default_category() {
    for (size_t i = 0; i < groove_preset_count; ++i) {
        if (preset_id(groove_presets[i].id) == default_id)
            return category_index(groove_presets[i].category);
    }
    return 6;
}

int Plugin::preset_count() const {
    return static_cast<int>(groove_preset_count) +
           (library_ready_.load(std::memory_order_acquire) ? static_cast<int>(users_.size()) : 0);
}

Preset Plugin::preset(int index) const {
    const int builtins = static_cast<int>(groove_preset_count);
    if (index < builtins) {
        const auto &factory = groove_presets[index];
        return {preset_id(factory.id), factory.name, category_index(factory.category), &factory.pattern};
    }
    const auto &user = users_[index - builtins];
    return {user.id, user.groove.name.c_str(), category_index(user.groove.category.c_str()), &user.groove.pattern};
}

int Plugin::index_of(uint32_t id) const {
    const int count = preset_count();
    for (int i = 0; i < count; ++i) {
        if (preset(i).id == id)
            return i;
    }
    return -1;
}

int Plugin::category_count_for(int cat) const {
    const int count = preset_count();
    int total = 0;
    for (int i = 0; i < count; ++i) {
        if (preset(i).category == cat)
            ++total;
    }
    return total;
}

int Plugin::category_nth(int cat, int nth) const {
    const int count = preset_count();
    int seen = 0;
    for (int i = 0; i < count; ++i) {
        if (preset(i).category == cat) {
            if (seen == nth)
                return i;
            ++seen;
        }
    }
    return -1;
}

int Plugin::category_pos_of(int cat, uint32_t id) const {
    const int count = preset_count();
    int pos = 0;
    for (int i = 0; i < count; ++i) {
        const auto p = preset(i);
        if (p.category == cat) {
            if (p.id == id)
                return pos;
            ++pos;
        }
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
        int cat = default_category();
        int h_timing = 0, h_vel = 0, h_seed = 1, h_tight = 0;
        unsigned id;
        int fields = sscanf(value, "Groove %d %x %d %d %d %d %d %d %d %d",
                            &version, &id, &amount, &velocity, &target,
                            &cat, &h_timing, &h_vel, &h_seed, &h_tight);
        if ((fields == 10 && version == 2) || (fields == 5 && version == 1)) {
            if (amount >= 0 && amount <= 200 && velocity >= 0 && velocity <= 100 &&
                target >= 0 && target <= last_target &&
                cat >= 0 && cat < category_count &&
                h_timing >= 0 && h_timing <= 60 && h_vel >= 0 && h_vel <= 100 &&
                h_seed >= 1 && h_seed <= 999 && h_tight >= 0 && h_tight <= 1) {
                if (version == 1) {
                    const int found = index_of(id);
                    cat = found >= 0 ? preset(found).category : 6;
                }
                selection_ = id;
                category_ = cat;
                amount_ = amount;
                velocity_ = velocity;
                target_ = target;
                hum_timing_ = h_timing;
                hum_velocity_ = h_vel;
                hum_seed_ = h_seed;
                hum_tight_ = h_tight;
            }
        }
        return;
    }

    if (!strcmp(key, "lfo_bpm")) {
        const double bpm = std::strtod(value, nullptr);
        if (bpm > 0.0)
            bpm_.store(bpm, std::memory_order_relaxed);
        return;
    }

    const int n = atoi(value);
    if (!strcmp(key, "apply") || !strcmp(key, "undo")) {
        if (n == 1)
            press(!strcmp(key, "apply") ? apply : undo);
        return;
    }
    if (!strcmp(key, "hum_new_seed")) {
        if (n == 1) {
            uint32_t s = seed_rng_.load(std::memory_order_relaxed);
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            if (s == 0)
                s = 0x12345678u;
            seed_rng_.store(s, std::memory_order_relaxed);
            int next_seed = static_cast<int>(s % 999u) + 1;
            if (next_seed == hum_seed_.load(std::memory_order_relaxed))
                next_seed = (next_seed % 999) + 1;
            hum_seed_.store(next_seed, std::memory_order_relaxed);
            engine_changed_mask_.fetch_or(changed_seed_bit, std::memory_order_relaxed);
            changed();
        }
        return;
    }
    if (!strcmp(key, "category")) {
        const int cat = std::clamp(n, 0, category_count - 1);
        if (category_.exchange(cat) != cat) {
            if (category_pos_of(cat, selection_.load()) < 0) {
                const int first = category_nth(cat, 0);
                selection_.store(first >= 0 ? preset(first).id : 0u);
                engine_changed_mask_.fetch_or(changed_groove_bit, std::memory_order_relaxed);
            }
            changed();
        }
        return;
    }
    if (!strcmp(key, "groove")) {
        const int cat = category_.load();
        const int total = category_count_for(cat);
        if (total > 0) {
            const int idx = category_nth(cat, std::clamp(n, 0, total - 1));
            const uint32_t id = preset(idx).id;
            if (selection_.exchange(id) != id)
                changed();
        }
        return;
    }
    auto update = [&](std::atomic<int> &param, int low, int high) {
        const int setting = std::clamp(n, low, high);
        if (param.exchange(setting) != setting)
            changed();
    };
    if (!strcmp(key, "amount"))
        update(amount_, 0, 200);
    else if (!strcmp(key, "velocity"))
        update(velocity_, 0, 100);
    else if (!strcmp(key, "target"))
        update(target_, 0, last_target);
    else if (!strcmp(key, "hum_timing"))
        update(hum_timing_, 0, 60);
    else if (!strcmp(key, "hum_velocity"))
        update(hum_velocity_, 0, 100);
    else if (!strcmp(key, "hum_seed"))
        update(hum_seed_, 1, 999);
    else if (!strcmp(key, "hum_tight"))
        update(hum_tight_, 0, 1);
}

int Plugin::poll_changed(char *key, int size) {
    if (!key || size <= 0)
        return 0;
    const uint32_t mask = engine_changed_mask_.load(std::memory_order_relaxed);
    if (!mask)
        return 0;
    if (mask & changed_seed_bit) {
        engine_changed_mask_.fetch_and(~changed_seed_bit, std::memory_order_relaxed);
        snprintf(key, size, "hum_seed");
        return 1;
    }
    if (mask & changed_groove_bit) {
        engine_changed_mask_.fetch_and(~changed_groove_bit, std::memory_order_relaxed);
        snprintf(key, size, "groove");
        return 1;
    }
    return 0;
}

int Plugin::get(const char *key, char *out, int size) {
    if (size <= 0)
        return 0;
    if (!strcmp(key, "state"))
        return snprintf(out, size, "Groove %d %08x %d %d %d %d %d %d %d %d",
                        state_version, selection_.load(),
                        amount_.load(), velocity_.load(), target_.load(),
                        category_.load(), hum_timing_.load(), hum_velocity_.load(),
                        hum_seed_.load(), hum_tight_.load());
    if (!strcmp(key, "category"))
        return snprintf(out, size, "%d", category_.load());
    if (!strcmp(key, "category_name_text") || !strcmp(key, "category_display"))
        return snprintf(out, size, "%s", category_names[std::clamp(category_.load(), 0, category_count - 1)]);
    if (!strcmp(key, "groove") || !strcmp(key, "groove_display") || !strcmp(key, "groove_name_text")) {
        const int cat = category_.load();
        const int total = category_count_for(cat);
        if (!strcmp(key, "groove")) {
            const int pos = category_pos_of(cat, selection_.load());
            return snprintf(out, size, "%d", pos < 0 ? 0 : pos);
        }
        if (total == 0)
            return snprintf(out, size, "Empty (0 grooves)");
        const int found = index_of(selection_);
        const char *name = found < 0 ? "Missing saved groove" : preset(found).name;
        return snprintf(out, size, "%s", name);
    }
    if (!strcmp(key, "amount"))
        return snprintf(out, size, "%d", amount_.load());
    if (!strcmp(key, "velocity"))
        return snprintf(out, size, "%d", velocity_.load());
    if (!strcmp(key, "target"))
        return snprintf(out, size, "%d", target_.load());
    if (!strcmp(key, "hum_timing"))
        return snprintf(out, size, "%d", hum_timing_.load());
    if (!strcmp(key, "hum_timing_display")) {
        const int ticks = hum_timing_.load();
        if (ticks == 0)
            return snprintf(out, size, "Off");
        const double bpm = std::clamp(bpm_.load(std::memory_order_relaxed), 20.0, 400.0);
        const double ms = (static_cast<double>(ticks) * 60000.0) / (bpm * GROOVE_PPQ);
        return snprintf(out, size, "%dt (%.1f ms)", ticks, ms);
    }
    if (!strcmp(key, "hum_velocity"))
        return snprintf(out, size, "%d", hum_velocity_.load());
    if (!strcmp(key, "hum_seed"))
        return snprintf(out, size, "%d", hum_seed_.load());
    if (!strcmp(key, "hum_tight"))
        return snprintf(out, size, "%d", hum_tight_.load());
    if (!strcmp(key, "status") || !strcmp(key, "preview")) {
        std::unique_lock<std::mutex> read(status_lock_, std::try_to_lock);
        if (!read)
            return 0;
        return snprintf(out, size, "%s", !strcmp(key, "status") ? status_ : preview_) + 1;
    }
    if (!strcmp(key, "pad") || !strcmp(key, "apply") || !strcmp(key, "undo") ||
        !strcmp(key, "hum_new_seed"))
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
    auto scan_dir = [&](const fs::path &dir) {
        for (const auto &file : groove_files(dir)) {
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
    };
    scan_dir(directory_);
    scan_dir(legacy_directory_);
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
        const int amount = amount_.load();
        const int velocity = velocity_.load();
        const int h_timing = hum_timing_.load();
        const int h_vel = hum_velocity_.load();
        if (groove < 0 && (amount > 0 || velocity > 0))
            throw std::runtime_error("Pick a groove. The saved file is missing.");
        if (project.selected_row < 0 || project.selected_row >= project.rows)
            throw std::runtime_error("Select Main or a Clip Matrix slot.");
        EditOptions options;
        options.row = project.selected_row;
        options.amount = static_cast<uint16_t>(amount);
        options.velocity = static_cast<unsigned>(velocity);
        options.humanise_timing = static_cast<uint16_t>(h_timing);
        options.humanise_velocity = static_cast<uint16_t>(h_vel);
        options.humanise_seed = static_cast<uint32_t>(hum_seed_.load());
        options.humanise_tight_downbeats = hum_tight_.load() != 0;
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

        GrooveTemplate neutral{};
        neutral.bars = 1;
        neutral.resolution = 16;
        for (unsigned i = 0; i < 16; ++i) {
            neutral.slots[i].velocity_pct = 100;
            neutral.slots[i].length_pct = 100;
        }
        const GrooveTemplate *pattern = groove >= 0 ? preset(groove).pattern : &neutral;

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
        next.changes = plan_edits(bridge, project, options, *pattern, preview);
        if (next.changes.empty()) {
            status("No notes would change");
            return {};
        }
        if (next.changes.size() == 1) {
            snprintf(next.preview.data(), next.preview.size(),
                     "Preview: %zu notes on Track %d (Row %d), %+d..%+dt",
                     hit_count, next.changes[0].clip.column + 1, project.selected_row, earliest, latest);
        } else {
            snprintf(next.preview.data(), next.preview.size(),
                     "Preview: %zu notes in %zu clips (Row %d), %+d..%+dt",
                     hit_count, next.changes.size(), project.selected_row, earliest, latest);
        }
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
        status("Could not read Groover folder");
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

extern "C" int mpc_engine_changed(void *instance, char *key, int len) {
    return instance ? static_cast<Plugin *>(instance)->poll_changed(key, len) : 0;
}
