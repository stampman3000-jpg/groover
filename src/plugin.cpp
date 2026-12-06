extern "C" {
#include "engine.h"
}

#include "edits.hpp"
#include "templates.hpp"
#include "user_import.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <pthread.h>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

constexpr int user_limit = 128;
constexpr int last_fallback_target = 10;
constexpr int category_count = 7;
constexpr int state_version = 3;
constexpr auto confirm_delay = 450ms;
constexpr auto confirm_window = 15s;
constexpr auto default_preset = "straight-humanised";
constexpr const char *no_bridge_msg = "Groover needs Clip Bridge 1.4+ to edit clips - see README";

fs::path detect_drive_groover_dir(const fs::path &plugin_dir) {
    if (const char *env = std::getenv("GROOVER_USER_DIR")) {
        if (*env)
            return fs::path(env);
    }
    fs::path cur = plugin_dir;
    while (!cur.empty() && cur != cur.parent_path()) {
        const auto name = cur.filename().string();
        if (name == "VST2 Plugins" || name == "Synths")
            return cur.parent_path() / "Groover";
        cur = cur.parent_path();
    }
    const std::string s = plugin_dir.string();
    if (s.rfind("/media/", 0) == 0) {
        const size_t slash = s.find('/', 7);
        if (slash != std::string::npos)
            return fs::path(s.substr(0, slash)) / "Groover";
    }
    std::error_code ec;
    if (fs::is_directory("/media/EOS_DIGITAL", ec))
        return fs::path("/media/EOS_DIGITAL/Groover");
    return {};
}

void ensure_drive_readme(const fs::path &dir) {
    if (dir.empty())
        return;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec)
        return;
    const fs::path readme = dir / "README.txt";
    if (!fs::exists(readme, ec)) {
        std::ofstream out(readme);
        if (out) {
            out << "Groover User Grooves\n"
                << "====================\n\n"
                << "Drop any of these files into this folder, then tap RESCAN in Groover\n"
                << "(or reopen the plugin). Your grooves appear under Other/User.\n\n"
                << "  .wav   1-, 2-, or 4-bar drum loops, breaks, or Recorder takes\n"
                << "         (Groover caches a .json next to each .wav for fast reloads.\n"
                << "          Add a <name>.bpm file like '92' or '92 2' to override BPM.)\n"
                << "  .mid   Standard MIDI drum loops\n"
                << "  .agr   Ableton groove files you own\n"
                << "  .json  Groover JSON templates\n";
        }
    }
}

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
    std::string warning;
};

struct LiveTrack {
    int col = 0;
    std::string type;
    std::string name;
};

struct Preset {
    uint32_t id;
    const char *name;
    int category;
    const GrooveTemplate *pattern;
    const char *warning;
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
        : plugin_dir_(data_dir && *data_dir ? data_dir : "."),
          drive_directory_(detect_drive_groover_dir(plugin_dir_)),
          directory_(plugin_dir_ / "Groover"),
          legacy_directory_(plugin_dir_ / "Groove"),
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
    static constexpr uint32_t changed_target_bit = 4u;
    static constexpr uint32_t changed_wav_file_bit = 8u;

    void changed();
    void press(Action action);
    void work();
    void status(const char *text, const char *preview = "");
    void wav_status_set(const char *text, const char *detail = "");
    std::string scan(bool explicit_rescan);
    void scan_wav_folder();
    void run_wav_extract();
    bool refresh_tracks(Bridge &bridge, bool initial);
    Preparation prepare(Bridge &bridge, Action action, uint32_t revision);
    void finish(Bridge &bridge, Preparation &ready);
    Preset preset_locked(int index) const;
    int index_of_locked(uint32_t id) const;
    int preset_count_locked() const;
    int category_count_for_locked(int cat) const;
    int category_nth_locked(int cat, int nth) const;
    int category_pos_of_locked(int cat, uint32_t id) const;
    static int default_category();

    const fs::path plugin_dir_;
    const fs::path drive_directory_;
    const fs::path directory_;
    const fs::path legacy_directory_;
    mutable std::mutex users_lock_;
    std::vector<UserPreset> users_;
    std::atomic<bool> library_ready_{false};
    std::atomic<bool> rescan_requested_{false};
    std::atomic<bool> bridge_available_{false};
    std::atomic<int> wav_folder_{0};
    std::atomic<int> wav_file_{0};
    std::atomic<int> wav_bpm_{0};
    std::atomic<int> wav_bars_{0};
    std::atomic<bool> wav_rescan_requested_{false};
    std::atomic<bool> wav_extract_requested_{false};
    mutable std::mutex wav_lock_;
    std::vector<WavFolder> wav_folders_;
    char wav_status_[120] = "Scanning MPC and SD for WAV loops";
    char wav_detail_[120] = "";
    std::atomic<uint32_t> selection_{default_id};
    std::atomic<int> category_{default_category()};
    std::atomic<int> amount_{100};
    std::atomic<int> velocity_{100};
    std::atomic<int> target_{0};
    std::atomic<int> target_max_{last_fallback_target};
    std::mutex tracks_lock_;
    std::vector<LiveTrack> live_tracks_;
    bool tracks_live_ = false;
    uint32_t tracks_epoch_ = 0;
    uint32_t tracks_rev_ = 0;
    bool target_is_named_ = false;
    int target_named_col_ = -1;
    char target_named_name_[64] = "";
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

int Plugin::preset_count_locked() const {
    return static_cast<int>(groove_preset_count) + static_cast<int>(users_.size());
}

Preset Plugin::preset_locked(int index) const {
    const int builtins = static_cast<int>(groove_preset_count);
    if (index < builtins) {
        const auto &factory = groove_presets[index];
        return {preset_id(factory.id), factory.name, category_index(factory.category), &factory.pattern, ""};
    }
    const auto &user = users_[index - builtins];
    return {user.id, user.groove.name.c_str(), category_index(user.groove.category.c_str()),
            &user.groove.pattern, user.warning.c_str()};
}

int Plugin::index_of_locked(uint32_t id) const {
    const int count = preset_count_locked();
    for (int i = 0; i < count; ++i) {
        if (preset_locked(i).id == id)
            return i;
    }
    return -1;
}

int Plugin::category_count_for_locked(int cat) const {
    const int count = preset_count_locked();
    int total = 0;
    for (int i = 0; i < count; ++i) {
        if (preset_locked(i).category == cat)
            ++total;
    }
    return total;
}

int Plugin::category_nth_locked(int cat, int nth) const {
    const int count = preset_count_locked();
    int seen = 0;
    for (int i = 0; i < count; ++i) {
        if (preset_locked(i).category == cat) {
            if (seen == nth)
                return i;
            ++seen;
        }
    }
    return -1;
}

int Plugin::category_pos_of_locked(int cat, uint32_t id) const {
    const int count = preset_count_locked();
    int pos = 0;
    for (int i = 0; i < count; ++i) {
        const auto p = preset_locked(i);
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
    if (writing_ || !library_ready_.load(std::memory_order_acquire) ||
        !bridge_available_.load(std::memory_order_acquire))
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
        int named_col = -1;
        unsigned id;
        int consumed = 0;
        int fields = sscanf(value, "Groove %d %x %d %d %d %d %d %d %d %d %d%n",
                            &version, &id, &amount, &velocity, &target,
                            &cat, &h_timing, &h_vel, &h_seed, &h_tight, &named_col, &consumed);
        const bool valid_v3 = (fields == 11 && version == 3);
        const bool valid_v2 = (fields >= 10 && version == 2);
        const bool valid_v1 = (fields >= 5 && version == 1);
        if (valid_v3 || valid_v2 || valid_v1) {
            if (amount >= 0 && amount <= 200 && velocity >= 0 && velocity <= 100 &&
                target >= 0 && target <= 65 &&
                cat >= 0 && cat < category_count &&
                h_timing >= 0 && h_timing <= 60 && h_vel >= 0 && h_vel <= 100 &&
                h_seed >= 1 && h_seed <= 999 && h_tight >= 0 && h_tight <= 1) {
                if (version == 1) {
                    std::lock_guard<std::mutex> ulock(users_lock_);
                    const int found = index_of_locked(id);
                    cat = found >= 0 ? preset_locked(found).category : 6;
                }
                selection_ = id;
                category_ = cat;
                amount_ = amount;
                velocity_ = velocity;
                target_ = std::clamp(target, 0, target_max_.load());
                hum_timing_ = h_timing;
                hum_velocity_ = h_vel;
                hum_seed_ = h_seed;
                hum_tight_ = h_tight;
                std::lock_guard<std::mutex> lock(tracks_lock_);
                if (valid_v3 && named_col >= 0 && consumed > 0 && value[consumed] == '|') {
                    target_is_named_ = true;
                    target_named_col_ = named_col;
                    snprintf(target_named_name_, sizeof target_named_name_, "%s", value + consumed + 1);
                } else {
                    target_is_named_ = false;
                    target_named_col_ = -1;
                    target_named_name_[0] = '\0';
                }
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
    if (!strcmp(key, "rescan")) {
        if (n == 1 && !writing_ && library_ready_.load(std::memory_order_acquire)) {
            rescan_requested_.store(true, std::memory_order_release);
            wav_rescan_requested_.store(true, std::memory_order_release);
            wake_.notify_one();
        }
        return;
    }
    if (!strcmp(key, "wav_extract")) {
        if (n == 1 && !writing_ && library_ready_.load(std::memory_order_acquire)) {
            wav_extract_requested_.store(true, std::memory_order_release);
            wake_.notify_one();
        }
        return;
    }
    if (!strcmp(key, "wav_folder")) {
        std::unique_lock<std::mutex> wlock(wav_lock_, std::try_to_lock);
        if (wlock && !wav_folders_.empty()) {
            const int f = std::clamp(n, 0, static_cast<int>(wav_folders_.size()) - 1);
            if (wav_folder_.exchange(f) != f) {
                wav_file_.store(0);
                engine_changed_mask_.fetch_or(changed_wav_file_bit, std::memory_order_relaxed);
            }
        } else if (wlock) {
            wav_folder_.store(0);
            wav_file_.store(0);
        }
        return;
    }
    if (!strcmp(key, "wav_file")) {
        std::unique_lock<std::mutex> wlock(wav_lock_, std::try_to_lock);
        if (wlock && !wav_folders_.empty()) {
            const int f = std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1);
            const auto &files = wav_folders_[static_cast<size_t>(f)].files;
            const int idx = files.empty() ? 0 : std::clamp(n, 0, static_cast<int>(files.size()) - 1);
            wav_file_.store(idx);
        } else if (wlock) {
            wav_file_.store(0);
        }
        return;
    }
    if (!strcmp(key, "wav_bpm")) {
        wav_bpm_.store(std::clamp(n, 0, 271));
        return;
    }
    if (!strcmp(key, "wav_bars")) {
        wav_bars_.store(std::clamp(n, 0, 3));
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
            std::unique_lock<std::mutex> ulock(users_lock_, std::try_to_lock);
            if (ulock && category_pos_of_locked(cat, selection_.load()) < 0) {
                const int first = category_nth_locked(cat, 0);
                selection_.store(first >= 0 ? preset_locked(first).id : 0u);
                engine_changed_mask_.fetch_or(changed_groove_bit, std::memory_order_relaxed);
            }
            changed();
        }
        return;
    }
    if (!strcmp(key, "groove")) {
        const int cat = category_.load();
        std::unique_lock<std::mutex> ulock(users_lock_, std::try_to_lock);
        if (ulock) {
            const int total = category_count_for_locked(cat);
            if (total > 0) {
                const int idx = category_nth_locked(cat, std::clamp(n, 0, total - 1));
                const uint32_t id = preset_locked(idx).id;
                if (selection_.exchange(id) != id)
                    changed();
            }
        }
        return;
    }
    if (!strcmp(key, "target")) {
        const int setting = std::clamp(n, 0, target_max_.load(std::memory_order_relaxed));
        if (target_.exchange(setting) != setting) {
            std::unique_lock<std::mutex> lock(tracks_lock_, std::try_to_lock);
            if (lock && tracks_live_ && setting >= 1 && setting <= static_cast<int>(live_tracks_.size())) {
                const auto &tr = live_tracks_[static_cast<size_t>(setting - 1)];
                target_is_named_ = true;
                target_named_col_ = tr.col;
                snprintf(target_named_name_, sizeof target_named_name_, "%s", tr.name.c_str());
            } else if (lock) {
                target_is_named_ = false;
                target_named_col_ = -1;
                target_named_name_[0] = '\0';
            }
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
    if (mask & changed_target_bit) {
        engine_changed_mask_.fetch_and(~changed_target_bit, std::memory_order_relaxed);
        snprintf(key, size, "target");
        return 1;
    }
    if (mask & changed_wav_file_bit) {
        engine_changed_mask_.fetch_and(~changed_wav_file_bit, std::memory_order_relaxed);
        snprintf(key, size, "wav_file");
        return 1;
    }
    return 0;
}

int Plugin::get(const char *key, char *out, int size) {
    if (size <= 0)
        return 0;
    if (!strcmp(key, "state")) {
        int named_col = -1;
        char named_copy[64] = "";
        {
            std::unique_lock<std::mutex> lock(tracks_lock_, std::try_to_lock);
            if (lock && target_is_named_) {
                named_col = target_named_col_;
                snprintf(named_copy, sizeof named_copy, "%s", target_named_name_);
            }
        }
        return snprintf(out, size, "Groove %d %08x %d %d %d %d %d %d %d %d %d|%s",
                        state_version, selection_.load(),
                        amount_.load(), velocity_.load(), target_.load(),
                        category_.load(), hum_timing_.load(), hum_velocity_.load(),
                        hum_seed_.load(), hum_tight_.load(), named_col, named_copy);
    }
    if (!strcmp(key, "category"))
        return snprintf(out, size, "%d", category_.load());
    if (!strcmp(key, "category_name_text") || !strcmp(key, "category_display"))
        return snprintf(out, size, "%s", category_names[std::clamp(category_.load(), 0, category_count - 1)]);
    if (!strcmp(key, "groove") || !strcmp(key, "groove_display") || !strcmp(key, "groove_name_text")) {
        const int cat = category_.load();
        std::unique_lock<std::mutex> ulock(users_lock_, std::try_to_lock);
        if (!ulock)
            return 0;
        const int total = category_count_for_locked(cat);
        if (!strcmp(key, "groove")) {
            const int pos = category_pos_of_locked(cat, selection_.load());
            return snprintf(out, size, "%d", pos < 0 ? 0 : pos);
        }
        if (total == 0)
            return snprintf(out, size, "Empty (0 grooves)");
        const int found = index_of_locked(selection_);
        const char *name = found < 0 ? "Missing saved groove" : preset_locked(found).name;
        return snprintf(out, size, "%s", name);
    }
    if (!strcmp(key, "amount"))
        return snprintf(out, size, "%d", amount_.load());
    if (!strcmp(key, "velocity"))
        return snprintf(out, size, "%d", velocity_.load());
    if (!strcmp(key, "target"))
        return snprintf(out, size, "%d", target_.load());
    if (!strcmp(key, "target_display")) {
        const int t = target_.load();
        std::unique_lock<std::mutex> lock(tracks_lock_, std::try_to_lock);
        if (lock && tracks_live_) {
            if (t == 0)
                return snprintf(out, size, "Selected");
            if (t >= 1 && t <= static_cast<int>(live_tracks_.size())) {
                const auto &tr = live_tracks_[static_cast<size_t>(t - 1)];
                if (!tr.name.empty())
                    return snprintf(out, size, "%d: %s", tr.col + 1, tr.name.c_str());
                return snprintf(out, size, "Track %d", tr.col + 1);
            }
            return snprintf(out, size, "All");
        }
        if (t == 0)
            return snprintf(out, size, "Selected");
        if (t >= 1 && t <= 8)
            return snprintf(out, size, "Track %d", t);
        if (t == 9)
            return snprintf(out, size, "Tracks 1–8");
        return snprintf(out, size, "All");
    }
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
    if (!strcmp(key, "wav_folder") || !strcmp(key, "wav_folder_text") || !strcmp(key, "wav_folder_display")) {
        std::unique_lock<std::mutex> wlock(wav_lock_, std::try_to_lock);
        if (!wlock)
            return 0;
        if (!strcmp(key, "wav_folder"))
            return snprintf(out, size, "%d", wav_folders_.empty() ? 0 : std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1));
        if (wav_folders_.empty())
            return snprintf(out, size, "(No WAV folders)");
        const int f = std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1);
        return snprintf(out, size, "%s", wav_folders_[static_cast<size_t>(f)].label.c_str());
    }
    if (!strcmp(key, "wav_file") || !strcmp(key, "wav_file_display") || !strcmp(key, "wav_file_text")) {
        std::unique_lock<std::mutex> wlock(wav_lock_, std::try_to_lock);
        if (!wlock)
            return 0;
        if (wav_folders_.empty()) {
            return !strcmp(key, "wav_file") ? snprintf(out, size, "0") : snprintf(out, size, "(No WAV files)");
        }
        const int f = std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1);
        const auto &files = wav_folders_[static_cast<size_t>(f)].files;
        if (!strcmp(key, "wav_file"))
            return snprintf(out, size, "%d", files.empty() ? 0 : std::clamp(wav_file_.load(), 0, static_cast<int>(files.size()) - 1));
        if (files.empty())
            return snprintf(out, size, "(No WAV files)");
        const int idx = std::clamp(wav_file_.load(), 0, static_cast<int>(files.size()) - 1);
        return snprintf(out, size, "%s", files[static_cast<size_t>(idx)].filename().c_str());
    }
    if (!strcmp(key, "wav_bpm"))
        return snprintf(out, size, "%d", wav_bpm_.load());
    if (!strcmp(key, "wav_bpm_display")) {
        const int v = wav_bpm_.load();
        if (v == 0)
            return snprintf(out, size, "Auto");
        return snprintf(out, size, "%d BPM", 29 + v);
    }
    if (!strcmp(key, "wav_bars"))
        return snprintf(out, size, "%d", wav_bars_.load());
    if (!strcmp(key, "wav_status") || !strcmp(key, "wav_detail")) {
        std::unique_lock<std::mutex> read(status_lock_, std::try_to_lock);
        if (!read)
            return 0;
        return snprintf(out, size, "%s", !strcmp(key, "wav_status") ? wav_status_ : wav_detail_) + 1;
    }
    if (!strcmp(key, "status") || !strcmp(key, "preview")) {
        std::unique_lock<std::mutex> read(status_lock_, std::try_to_lock);
        if (!read)
            return 0;
        return snprintf(out, size, "%s", !strcmp(key, "status") ? status_ : preview_) + 1;
    }
    if (!strcmp(key, "pad") || !strcmp(key, "apply") || !strcmp(key, "undo") ||
        !strcmp(key, "hum_new_seed") || !strcmp(key, "rescan") || !strcmp(key, "wav_extract"))
        return snprintf(out, size, "0");
    return 0;
}

void Plugin::status(const char *text, const char *preview) {
    std::lock_guard<std::mutex> lock(status_lock_);
    snprintf(status_, sizeof status_, "%.*s", static_cast<int>(strcspn(text, "\r\n")), text);
    snprintf(preview_, sizeof preview_, "%s", preview);
}

void Plugin::wav_status_set(const char *text, const char *detail) {
    std::lock_guard<std::mutex> lock(status_lock_);
    snprintf(wav_status_, sizeof wav_status_, "%.*s", static_cast<int>(strcspn(text, "\r\n")), text);
    snprintf(wav_detail_, sizeof wav_detail_, "%s", detail);
}

void Plugin::scan_wav_folder() {
    std::vector<std::pair<std::string, fs::path>> roots;
    if (const char *env = std::getenv("GROOVER_SCAN_ROOTS")) {
        std::string s(env);
        size_t pos = 0;
        while (pos < s.size()) {
            size_t next = s.find(':', pos);
            std::string item = s.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            if (!item.empty()) {
                fs::path p(item);
                std::string label = p.filename().string();
                if (label.empty())
                    label = "Drive";
                roots.push_back({label, p});
            }
            if (next == std::string::npos)
                break;
            pos = next + 1;
        }
    } else {
        if (!drive_directory_.empty()) {
            const fs::path drive_root = drive_directory_.parent_path();
            std::string label = drive_root.filename().string();
            if (label.empty() || label == "EOS_DIGITAL")
                label = "SD";
            roots.push_back({label, drive_root});
        }
        std::error_code ec;
        if (fs::is_directory("/media", ec)) {
            std::vector<fs::path> mounts;
            for (const auto &entry : fs::directory_iterator("/media", ec)) {
                std::error_code st_ec;
                if (!ec && fs::is_directory(entry.symlink_status(st_ec))) {
                    const auto name = entry.path().filename().string();
                    if (!name.empty() && name[0] != '.')
                        mounts.push_back(entry.path());
                }
            }
            std::sort(mounts.begin(), mounts.end());
            for (const auto &m : mounts) {
                std::string label = m.filename().string();
                if (label == "EOS_DIGITAL")
                    label = "SD";
                roots.push_back({label, m});
            }
        }
        if (fs::is_directory("/sdcard", ec))
            roots.push_back({"Internal", fs::path("/sdcard")});
        roots.push_back({"Plugin", directory_});
    }

    auto folders = discover_wav_folders(roots, 128, 128, 4);
    size_t total_files = 0;
    for (const auto &f : folders)
        total_files += f.files.size();
    const size_t folder_count = folders.size();
    {
        std::lock_guard<std::mutex> wlock(wav_lock_);
        wav_folders_.swap(folders);
        if (wav_folders_.empty()) {
            wav_folder_.store(0);
            wav_file_.store(0);
        } else {
            const int f = std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1);
            wav_folder_.store(f);
            const auto &files = wav_folders_[static_cast<size_t>(f)].files;
            if (wav_file_.load() >= static_cast<int>(files.size()))
                wav_file_.store(0);
        }
    }
    engine_changed_mask_.fetch_or(changed_wav_file_bit, std::memory_order_relaxed);
    char sbuf[112];
    if (folder_count == 0) {
        wav_status_set("No WAV loops found on MPC or SD", "Loops between 0.8s and 30s appear here automatically");
    } else {
        snprintf(sbuf, sizeof sbuf, "Found %zu WAV loop%s in %zu folder%s",
                 total_files, total_files == 1 ? "" : "s",
                 folder_count, folder_count == 1 ? "" : "s");
        wav_status_set(sbuf, "Pick a folder & loop, adjust BPM/Bars if needed, tap EXTRACT");
    }
}

void Plugin::run_wav_extract() {
    fs::path chosen;
    {
        std::lock_guard<std::mutex> wlock(wav_lock_);
        if (wav_folders_.empty()) {
            wav_status_set("No WAV file selected", "Tap RESCAN to search MPC and SD for drum loops");
            return;
        }
        const int f = std::clamp(wav_folder_.load(), 0, static_cast<int>(wav_folders_.size()) - 1);
        const auto &files = wav_folders_[static_cast<size_t>(f)].files;
        if (files.empty()) {
            wav_status_set("No WAV file selected", "Choose another folder or tap RESCAN");
            return;
        }
        const int idx = std::clamp(wav_file_.load(), 0, static_cast<int>(files.size()) - 1);
        chosen = files[static_cast<size_t>(idx)];
    }

    wav_status_set("Analysing WAV...", chosen.filename().c_str());
    const int bpm_param = wav_bpm_.load();
    const double override_bpm = (bpm_param > 0) ? static_cast<double>(29 + bpm_param) : 0.0;
    const int bars_param = wav_bars_.load();
    const unsigned override_bars = (bars_param == 1) ? 1u : (bars_param == 2) ? 2u : (bars_param == 3) ? 4u : 0u;
    const double host_bpm = bpm_.load(std::memory_order_relaxed);

    const fs::path dest_dir = drive_directory_.empty() ? directory_ : drive_directory_;
    const fs::path out_json = dest_dir / (chosen.stem().string() + ".json");
    try {
        const auto report = extract_wav_groove_to(chosen, out_json, host_bpm, override_bpm, override_bars);
        scan(false);
        // Select the newly extracted groove under Other/User so it's immediately ready on the Groover tab
        const uint32_t new_id = hash_id(out_json.filename().c_str(), hash_id("user:"));
        const uint32_t wav_id = hash_id(chosen.filename().c_str(), hash_id("user:"));
        {
            std::lock_guard<std::mutex> ulock(users_lock_);
            if (index_of_locked(new_id) >= 0) {
                category_.store(6);
                selection_.store(new_id);
                engine_changed_mask_.fetch_or(changed_groove_bit, std::memory_order_relaxed);
            } else if (index_of_locked(wav_id) >= 0) {
                category_.store(6);
                selection_.store(wav_id);
                engine_changed_mask_.fetch_or(changed_groove_bit, std::memory_order_relaxed);
            }
        }
        char sbuf[112], dbuf[112];
        snprintf(sbuf, sizeof sbuf, "Extracted: %s", report.imported.groove.name.c_str());
        if (!report.imported.warning.empty()) {
            snprintf(dbuf, sizeof dbuf, "%s", report.imported.warning.c_str());
        } else {
            snprintf(dbuf, sizeof dbuf, "%d BPM | %u bar%s | saved to Groover/ (Other/User)",
                     static_cast<int>(std::lround(report.bpm)), report.bars, report.bars == 1 ? "" : "s");
        }
        wav_status_set(sbuf, dbuf);
    } catch (const std::exception &ex) {
        wav_status_set("Could not extract WAV", ex.what());
    }
}

std::string Plugin::scan(bool explicit_rescan) {
    ensure_drive_readme(drive_directory_);
    unsigned skipped = 0;
    unsigned needs_tempo = 0;
    std::string first_warning;
    std::vector<UserPreset> fresh;
    const double host_bpm = bpm_.load(std::memory_order_relaxed);
    auto scan_dir = [&](const fs::path &dir) {
        if (dir.empty() || stop_ || fresh.size() >= user_limit)
            return;
        auto found = scan_user_directory(dir, host_bpm, user_limit - fresh.size());
        skipped += found.skipped;
        if (first_warning.empty() && !found.warning.empty())
            first_warning = found.warning;
        for (auto &item : found.grooves) {
            if (stop_ || fresh.size() >= user_limit)
                break;
            const uint32_t id = hash_id(item.groove.file.filename().c_str(), hash_id("user:"));
            const bool dup_fresh = std::any_of(fresh.begin(), fresh.end(),
                                               [&](const auto &other) { return id == other.id; });
            bool dup_builtin = false;
            for (size_t i = 0; i < groove_preset_count; ++i) {
                if (preset_id(groove_presets[i].id) == id) {
                    dup_builtin = true;
                    break;
                }
            }
            if (dup_fresh || dup_builtin) {
                ++skipped;
            } else {
                if (item.warning.rfind("Check tempo", 0) == 0)
                    ++needs_tempo;
                fresh.push_back({id, std::move(item.groove), std::move(item.warning)});
            }
        }
    };
    scan_dir(drive_directory_);
    scan_dir(directory_);
    scan_dir(legacy_directory_);

    const size_t loaded = fresh.size();
    {
        std::lock_guard<std::mutex> ulock(users_lock_);
        users_.swap(fresh);
    }

    char summary[112] = "";
    if (loaded > 0 || skipped > 0 || explicit_rescan) {
        if (needs_tempo > 0) {
            snprintf(summary, sizeof summary, "User grooves: %zu loaded, %u needs tempo check, %u skipped",
                     loaded, needs_tempo, skipped);
        } else {
            snprintf(summary, sizeof summary, "User grooves: %zu loaded, %u skipped",
                     loaded, skipped);
        }
    }
    if (explicit_rescan) {
        engine_changed_mask_.fetch_or(changed_groove_bit, std::memory_order_relaxed);
        if (!bridge_available_.load(std::memory_order_acquire))
            status(no_bridge_msg, summary);
        else
            status(summary, first_warning.c_str());
    }
    return summary[0] ? std::string(summary) : first_warning;
}

bool Plugin::refresh_tracks(Bridge &bridge, bool initial) {
    try {
        bridge.open_socket(stop_);
        const auto project = bridge.hello();
        {
            std::lock_guard<std::mutex> lock(tracks_lock_);
            if (!initial && tracks_live_ && project.epoch == tracks_epoch_ && project.revision == tracks_rev_) {
                bridge_available_.store(true, std::memory_order_release);
                return true;
            }
        }
        const auto raw_tracks = bridge.tracks();
        std::vector<LiveTrack> playable;
        for (const auto &[col, tr] : raw_tracks) {
            if (playable.size() >= 64)
                break;
            if (tr.type == "drum" || tr.type == "midi" || tr.type == "keygroup" || tr.type == "plugin")
                playable.push_back({col, tr.type, tr.name});
        }
        const int new_max = static_cast<int>(playable.size()) + 1;
        {
            std::lock_guard<std::mutex> lock(tracks_lock_);
            live_tracks_ = std::move(playable);
            tracks_live_ = true;
            tracks_epoch_ = project.epoch;
            tracks_rev_ = project.revision;
            target_max_.store(new_max, std::memory_order_relaxed);
            if (target_.load() > new_max)
                target_.store(0);
            engine_changed_mask_.fetch_or(changed_target_bit, std::memory_order_relaxed);
        }
        bridge_available_.store(true, std::memory_order_release);
        return true;
    } catch (const std::exception &) {
        bridge_available_.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> lock(tracks_lock_);
        const bool was_live = tracks_live_;
        tracks_live_ = false;
        target_max_.store(last_fallback_target, std::memory_order_relaxed);
        if (target_.load() > last_fallback_target)
            target_.store(0);
        if (was_live)
            engine_changed_mask_.fetch_or(changed_target_bit, std::memory_order_relaxed);
        return false;
    }
}

Preparation Plugin::prepare(Bridge &bridge, Action action, uint32_t revision) {
    Preparation next;
    const auto started = Clock::now();
    status(action == apply ? "Reading clips" : "Checking project");
    next.project = bridge.hello();
    if (action == apply) {
        const auto &project = next.project;
        GrooveTemplate pattern_copy{};
        bool have_groove = false;
        {
            std::lock_guard<std::mutex> ulock(users_lock_);
            const int groove = index_of_locked(selection_);
            if (groove >= 0) {
                pattern_copy = *preset_locked(groove).pattern;
                have_groove = true;
            }
        }
        const int amount = amount_.load();
        const int velocity = velocity_.load();
        const int h_timing = hum_timing_.load();
        const int h_vel = hum_velocity_.load();
        if (!have_groove && (amount > 0 || velocity > 0))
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
        const int target = target_.load();
        bool live_mode = false;
        int live_count = 0;
        int chosen_col = -1;
        bool check_named = false;
        std::string expected_name;
        {
            std::lock_guard<std::mutex> lock(tracks_lock_);
            live_mode = tracks_live_;
            live_count = static_cast<int>(live_tracks_.size());
            if (live_mode && target >= 1 && target <= live_count) {
                if (target_is_named_) {
                    chosen_col = target_named_col_;
                    expected_name = target_named_name_;
                    check_named = true;
                } else {
                    chosen_col = live_tracks_[static_cast<size_t>(target - 1)].col;
                    expected_name = live_tracks_[static_cast<size_t>(target - 1)].name;
                    check_named = true;
                }
            }
        }
        if (live_mode) {
            if (target == 0) {
                if (project.selected_column < 0)
                    throw std::runtime_error("Choose a track or a numbered target.");
                options.tracks.insert(project.selected_column);
            } else if (target <= live_count) {
                if (check_named) {
                    const auto current_tracks = bridge.tracks();
                    auto it = current_tracks.find(chosen_col);
                    if (it == current_tracks.end() || it->second.name != expected_name)
                        throw std::runtime_error("Target track changed or reordered; reselect Target.");
                }
                options.tracks.insert(chosen_col);
            } else {
                options.all = true;
            }
        } else {
            if (target == last_fallback_target) {
                options.all = true;
            } else if (target == last_fallback_target - 1) {
                options.tracks = {0, 1, 2, 3, 4, 5, 6, 7};
                options.skip_missing = true;
            } else {
                if (target == 0 && project.selected_column < 0)
                    throw std::runtime_error("Choose a track or a numbered target.");
                options.tracks.insert(target == 0 ? project.selected_column : target - 1);
            }
        }

        if (!have_groove) {
            pattern_copy.bars = 1;
            pattern_copy.resolution = 16;
            for (unsigned i = 0; i < 16; ++i) {
                pattern_copy.slots[i].velocity_pct = 100;
                pattern_copy.slots[i].length_pct = 100;
            }
        }
        const GrooveTemplate *pattern = &pattern_copy;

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
    Bridge bridge;
    std::string scan_summary;
    try {
        scan_summary = scan(false);
    } catch (const std::exception &) {
        status("Could not read Groover folder");
    }
    const bool bridge_ok = refresh_tracks(bridge, true);
    if (!bridge_ok) {
        status(no_bridge_msg, scan_summary.c_str());
    } else {
        status("Ready", scan_summary.c_str());
    }
    try {
        scan_wav_folder();
    } catch (const std::exception &) {
        wav_status_set("Could not scan WAV folder");
    }
    library_ready_.store(true, std::memory_order_release);
    Preparation staged;
    auto last_poll = Clock::now();
    uint32_t last_shown_selection = selection_.load();
    bool was_bridge_ok = bridge_ok;
    while (!stop_) {
        try {
            const uint32_t revision = revision_.load() & revision_mask;
            const auto now = Clock::now();
            if (rescan_requested_.exchange(false, std::memory_order_acq_rel)) {
                staged = {};
                can_confirm_ = 0;
                mailbox_ = 0;
                status("Rescanning user grooves");
                scan(true);
            }
            if (wav_rescan_requested_.exchange(false, std::memory_order_acq_rel)) {
                scan_wav_folder();
            }
            if (wav_extract_requested_.exchange(false, std::memory_order_acq_rel)) {
                run_wav_extract();
            }
            if (staged.action != none && (staged.revision != revision || now >= staged.expires)) {
                staged = {};
                can_confirm_ = 0;
                status(bridge_available_.load() ? "Ready" : no_bridge_msg);
            }
            if (staged.action != none && now >= staged.earliest) {
                const uint32_t ticket = (staged.revision << 3) | staged.action;
                if (can_confirm_.exchange(ticket) != ticket)
                    status(staged.action == apply ? "Tap Apply again to write" : "Tap Undo again to restore",
                           staged.preview.data());
            }

            const uint32_t cur_sel = selection_.load();
            if (staged.action == none && !writing_ && cur_sel != last_shown_selection) {
                last_shown_selection = cur_sel;
                std::string warn;
                {
                    std::lock_guard<std::mutex> ulock(users_lock_);
                    const int idx = index_of_locked(cur_sel);
                    if (idx >= 0 && preset_locked(idx).warning && preset_locked(idx).warning[0])
                        warn = preset_locked(idx).warning;
                }
                if (!warn.empty())
                    status(bridge_available_.load() ? "Ready" : no_bridge_msg, warn.c_str());
            }

            if (staged.action == none && !writing_ && mailbox_.load() == 0 && (now - last_poll) >= 500ms) {
                last_poll = now;
                const bool now_ok = refresh_tracks(bridge, false);
                if (was_bridge_ok && !now_ok)
                    status(no_bridge_msg);
                else if (!was_bridge_ok && now_ok)
                    status("Ready");
                was_bridge_ok = now_ok;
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
        wake_.wait_for(wait, staged.action == none ? 100ms : 20ms,
                       [&] {
                           return stop_ || mailbox_ != 0 || rescan_requested_.load() ||
                                  wav_rescan_requested_.load() || wav_extract_requested_.load();
                       });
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
