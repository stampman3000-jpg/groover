#ifndef MPC_GROOVE_BRIDGE_HPP
#define MPC_GROOVE_BRIDGE_HPP

#include "groove.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

struct Project {
    uint32_t epoch;
    uint32_t revision;
    int columns;
    int rows;
    int selected_column;
    int selected_row;
};

struct Track {
    std::string type;
    std::string name;
    std::string plugin;
};

struct Clip {
    int column;
    int row;
    int32_t length;
    int32_t loop_length;
    size_t count;
};

using Notes = std::vector<GrooveNote>;
using ClipKey = std::pair<int, int>;
inline constexpr size_t bridge_clip_list_limit = 512;

bool note_less(const GrooveNote &left, const GrooveNote &right);
bool same_notes(const Notes &left, const Notes &right);

class Bridge {
public:
    explicit Bridge(std::string ctl = {});
    ~Bridge();
    Bridge(const Bridge &) = delete;
    Bridge &operator=(const Bridge &) = delete;

    void open(const std::string &remote);
    void open_socket(const std::atomic<bool> &stop);
    std::string endpoint() const;
    Project hello() const;
    std::map<int, Track> tracks() const;
    std::map<ClipKey, Clip> clips() const;
    Notes read(const Clip &clip) const;
    void write(const Clip &clip, const Notes &notes, uint32_t epoch);

private:
    std::filesystem::path temp_dir();
    std::string ctl(std::vector<std::string> args) const;
    std::string query(std::vector<std::string> args, const std::string &wire, bool multiline = false) const;
    std::string request(const std::string &payload, bool multiline = false) const;

    std::string client_;
    std::string socket_;
    std::string remote_;
    std::filesystem::path temp_;
    int tunnel_ = -1;
    const std::atomic<bool> *stop_ = nullptr;
};

#endif
