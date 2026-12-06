#include "bridge.hpp"
#include "edits.hpp"
#include "templates.hpp"

#include <algorithm>
#include <charconv>
#include <csignal>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <set>
#include <stdexcept>

#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

const char usage[] =
    "Usage: groove [--ssh user@host | --local] <command>\n"
    "  list\n"
    "  apply <preset|file.json> (--tracks 1,3 | --all) [--amount 0..200] [--velocity-amount 0..100] [--row 0] [--keep-feel]\n"
    "  dry-run <preset|file.json> (--tracks 1,3 | --all) [--amount 0..200] [--velocity-amount 0..100] [--row 0] [--keep-feel]\n"
    "  undo\n";

struct Arguments : EditOptions {
    std::string command;
    std::string remote;
    std::string groove;
};

[[noreturn]] void error(const std::string &message) {
    throw std::runtime_error(message);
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
        } else if (arg == "--amount" || arg == "--velocity-amount" || arg == "--row" || arg == "--tracks") {
            if (++i == argc)
                error(arg + " needs a value");
            std::string value = argv[i];
            if (arg == "--amount") {
                result.amount = static_cast<uint16_t>(integer(value, 0, 200, arg));
            } else if (arg == "--velocity-amount") {
                result.velocity = integer(value, 0, 100, arg);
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
    return read_groove(file).pattern;
}

void list_grooves() {
    for (size_t i = 0; i < groove_preset_count; ++i)
        std::cout << groove_presets[i].id << '\t' << groove_presets[i].name << '\n';
    for (const auto &file : groove_files(saved_dir())) {
        try {
            const auto name = read_groove(file).name;
            std::cout << file.stem().string() << '\t' << name << '\t' << file.string() << '\n';
        } catch (const std::exception &ex) {
            std::cerr << "Skipping " << file << " (" << ex.what() << ")\n";
        }
    }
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
            bool heading = false;
            const auto changes = plan_edits(bridge, bridge.hello(), args, groove,
                [&](const Clip &clip, const Notes &before, const Notes &after) {
                    if (!heading) {
                        std::cout << "Track  Row  Note  Tick before  Tick after  Delta  Vel before  Vel after  Len before  Len after\n";
                        heading = true;
                    }
                    for (size_t i = 0; i < before.size(); ++i) {
                        const auto &a = before[i];
                        const auto &b = after[i];
                        if (a.tick >= clip.length)
                            break;
                        std::cout << std::right << std::setw(5) << clip.column + 1 << std::setw(5) << clip.row
                                  << std::setw(6) << unsigned(a.pitch) << std::setw(13) << a.tick << std::setw(12) << b.tick
                                  << std::setw(7) << b.tick - a.tick << std::setw(12) << unsigned(a.velocity)
                                  << std::setw(11) << unsigned(b.velocity) << std::setw(12) << a.length
                                  << std::setw(11) << b.length << '\n';
                    }
                });
            std::cout << changes.size() << " clip(s) would change.\n";
            return 0;
        }

        const auto state_dir = user_dir("GROOVE_STATE_DIR", "XDG_STATE_HOME", ".local/state");
        const auto project = bridge.hello();
        if (args.command == "undo") {
            for (const auto &change : undo_edits(bridge, state_dir, project))
                std::cout << "Restored " << change.before.size() << " notes on " << clip_label(change.clip) << '\n';
        } else {
            auto changes = plan_edits(bridge, project, args, groove);
            std::vector<std::pair<Clip, size_t>> edited;
            for (const auto &change : changes)
                edited.emplace_back(change.clip, change.after.size());
            apply_edits(bridge, state_dir, project, std::move(changes));
            if (edited.empty())
                std::cout << "No notes changed.\n";
            for (const auto &[clip, count] : edited)
                std::cout << "Verified " << count << " notes on " << clip_label(clip) << '\n';
        }
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "groove: " << ex.what() << '\n';
        return 1;
    }
}
