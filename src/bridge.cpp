#include "bridge.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <tuple>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

constexpr auto default_socket = "/run/mpc-ext.sock";
constexpr size_t max_notes = 2048;
constexpr size_t batch_size = 512;
constexpr int32_t max_clip_ticks = 983040;

[[noreturn]] void system_error(const std::string &operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

int spawn(std::vector<std::string> args, const std::string &socket, int output = -1) {
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (auto &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0)
        system_error("fork");
    if (pid == 0) {
        if (output >= 0 && (dup2(output, STDOUT_FILENO) < 0 || dup2(output, STDERR_FILENO) < 0))
            _exit(126);
        if (output > STDERR_FILENO)
            close(output);
        if (!socket.empty() && setenv("MPC_EXT_SOCK", socket.c_str(), 1) != 0)
            _exit(126);
        execvp(argv[0], argv.data());
        perror(argv[0]);
        _exit(127);
    }
    return pid;
}

bool poll_child(int child, int &status) {
    pid_t result;
    do {
        result = waitpid(child, &status, WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (result < 0)
        system_error("waitpid");
    return result != 0;
}

void stop_child(int child) noexcept {
    kill(child, SIGKILL);
    while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
    }
}

class Socket {
public:
    int fd = -1;
    ~Socket() { if (fd >= 0) close(fd); }
};

using Fields = std::map<std::string, std::string>;

Fields fields(const std::string &line, const std::string &prefix) {
    if (line.compare(0, prefix.size(), prefix) != 0)
        throw std::runtime_error("unexpected bridge reply: " + line);
    Fields result;
    size_t start = prefix.size();
    while (start < line.size()) {
        auto equal = line.find('=', start);
        if (equal == std::string::npos || equal == start || equal + 1 == line.size())
            throw std::runtime_error("malformed bridge reply: " + line);
        size_t first = equal + 1;
        bool quoted = line[first] == '"';
        if (quoted)
            ++first;
        size_t end = line.find(quoted ? '"' : ' ', first);
        if (quoted && end == std::string::npos)
            throw std::runtime_error("malformed bridge reply: " + line);
        if (end == std::string::npos)
            end = line.size();
        if (!result.emplace(line.substr(start, equal - start), line.substr(first, end - first)).second)
            throw std::runtime_error("duplicate bridge field: " + line);
        start = end + (quoted ? 2 : 1);
    }
    return result;
}

int64_t number(const Fields &data, const char *key, int64_t low, int64_t high) {
    auto found = data.find(key);
    if (found == data.end())
        throw std::runtime_error(std::string("missing bridge field ") + key);
    const auto &str = found->second;
    int64_t n;
    auto parsed = std::from_chars(str.data(), str.data() + str.size(), n);
    if (parsed.ec != std::errc{} || parsed.ptr != str.data() + str.size() || n < low || n > high)
        throw std::runtime_error(std::string("invalid bridge field ") + key + "=" + str);
    return n;
}

std::vector<Fields> records(const std::string &reply, const std::string &prefix, size_t limit) {
    std::istringstream lines(reply);
    std::vector<Fields> result;
    std::string line;
    while (std::getline(lines, line)) {
        if (line.compare(0, 4, "END ") == 0) {
            if (number(fields(line, "END "), "count", 0, limit) != static_cast<int64_t>(result.size()) ||
                lines.peek() != EOF)
                throw std::runtime_error("invalid record count in bridge reply");
            return result;
        }
        if (result.size() == limit)
            throw std::runtime_error("bridge returned too many records");
        result.push_back(fields(line, prefix));
    }
    throw std::runtime_error("incomplete bridge reply");
}

auto note_key(const GrooveNote &note) {
    return std::tie(note.tick, note.pitch, note.velocity, note.length, note.probability);
}

} // namespace

bool note_less(const GrooveNote &left, const GrooveNote &right) {
    return note_key(left) < note_key(right);
}

bool same_notes(const Notes &left, const Notes &right) {
    return std::equal(left.begin(), left.end(), right.begin(), right.end(),
                      [](const GrooveNote &a, const GrooveNote &b) { return note_key(a) == note_key(b); });
}

Bridge::Bridge(std::string ctl) : client_(std::move(ctl)) {}

Bridge::~Bridge() {
    if (tunnel_ >= 0)
        stop_child(tunnel_);
    if (!temp_.empty()) {
        std::error_code ignored;
        fs::remove_all(temp_, ignored);
    }
}

fs::path Bridge::temp_dir() {
    if (temp_.empty()) {
        char name[] = "/tmp/mpc-groove.XXXXXX";
        if (!mkdtemp(name))
            system_error("create Groove temporary directory");
        temp_ = name;
    }
    return temp_;
}

void Bridge::open(const std::string &remote) {
    remote_ = remote;
    if (remote_.empty()) {
        const char *local = std::getenv("MPC_EXT_SOCK");
        socket_ = local && *local ? fs::absolute(local).lexically_normal().string() : default_socket;
        return;
    }

    socket_ = (temp_dir() / "bridge.sock").string();
    const std::string forward = socket_ + ":" + default_socket;
    tunnel_ = spawn({"ssh", "-NT", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
                     "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=2",
                     "-o", "ControlMaster=no", "-o", "ControlPath=none",
                     "-o", "ForkAfterAuthentication=no", "-o", "ExitOnForwardFailure=yes",
                     "-L", forward, "--", remote_}, "");
    auto deadline = std::chrono::steady_clock::now() + 12s;
    while (std::chrono::steady_clock::now() < deadline) {
        int status;
        if (poll_child(tunnel_, status)) {
            tunnel_ = -1;
            throw std::runtime_error("SSH tunnel to " + remote_ + " exited before it was ready");
        }
        if (fs::is_socket(socket_))
            return;
        std::this_thread::sleep_for(25ms);
    }
    throw std::runtime_error("timed out opening the SSH tunnel to " + remote_);
}

void Bridge::open_socket(const std::atomic<bool> &stop) {
    open("");
    stop_ = &stop;
}

std::string Bridge::endpoint() const {
    return remote_.empty() ? "local:" + socket_ : "ssh:" + remote_;
}

std::string Bridge::ctl(std::vector<std::string> args) const {
    const auto command = args.front();
    args.insert(args.begin(), client_);
    // A function-pointer deleter picks up fclose's attributes and fails -Werror on GCC 13.
    struct CloseFile {
        void operator()(FILE *file) const { if (file) std::fclose(file); }
    };
    std::unique_ptr<FILE, CloseFile> output(tmpfile());
    if (!output)
        system_error("open mpc-clip-ctl output file");
    int child = spawn(std::move(args), socket_, fileno(output.get()));
    auto deadline = std::chrono::steady_clock::now() + 30s;
    int status;
    while (!poll_child(child, status)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            stop_child(child);
            throw std::runtime_error("mpc-clip-ctl " + command + " timed out");
        }
        std::this_thread::sleep_for(5ms);
    }
    rewind(output.get());
    std::string reply;
    char buffer[4096];
    for (size_t got; (got = fread(buffer, 1, sizeof buffer, output.get())) != 0;) {
        reply.append(buffer, got);
        if (reply.size() > 1024 * 1024)
            throw std::runtime_error("mpc-clip-ctl output exceeds 1 MiB");
    }
    if (ferror(output.get()))
        system_error("read mpc-clip-ctl reply");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        while (!reply.empty() && reply.back() == '\n')
            reply.pop_back();
        throw std::runtime_error("mpc-clip-ctl " + command + " failed: " +
                                 (reply.empty() ? "no reply" : reply));
    }
    return reply;
}

Project Bridge::hello() const {
    auto reply = query({"hello"}, "HELLO\n");
    const auto data = fields(reply.substr(0, reply.find('\n')), "OK ");
    number(data, "proto", 2, 2);
    if (!number(data, "ready", 0, 1))
        throw std::runtime_error("bridge is waiting for an open MPC project");
    return {static_cast<uint32_t>(number(data, "epoch", 1, UINT32_MAX)),
            static_cast<uint32_t>(number(data, "rev", 0, UINT32_MAX)),
            static_cast<int>(number(data, "cols", 0, 128)),
            static_cast<int>(number(data, "rows", 1, 128)),
            static_cast<int>(number(data, "sel_col", -1, 127)),
            static_cast<int>(number(data, "sel_row", -1, 127))};
}

std::map<int, Track> Bridge::tracks() const {
    std::map<int, Track> tracks;
    for (const auto &data : records(query({"tracks"}, "TRACKS\n", true), "TRACK ", 128)) {
        auto col = static_cast<int>(number(data, "col", 0, 127));
        if (!tracks.emplace(col, Track{data.at("type"), data.at("name"), data.at("plugin")}).second)
            throw std::runtime_error("bridge returned a duplicate track");
    }
    return tracks;
}

std::map<ClipKey, Clip> Bridge::clips() const {
    std::map<ClipKey, Clip> clips;
    for (const auto &data : records(query({"list"}, "LIST\n", true), "CLIP ", bridge_clip_list_limit)) {
        int col = static_cast<int>(number(data, "col", 0, 127));
        int row = static_cast<int>(number(data, "row", 0, 127));
        int32_t len = static_cast<int32_t>(number(data, "len", 0, INT32_MAX));
        int32_t loop = row == 0 ? static_cast<int32_t>(number(data, "loop_len", 0, INT32_MAX)) : 0;
        size_t count = static_cast<size_t>(number(data, "notes", 0, 8192));
        if (!clips.emplace(ClipKey{col, row}, Clip{col, row, len, loop, count}).second)
            throw std::runtime_error("bridge returned a duplicate clip");
    }
    return clips;
}

Notes Bridge::read(const Clip &clip) const {
    const auto label = "track " + std::to_string(clip.column + 1) + ", row " + std::to_string(clip.row);
    if (clip.count > max_notes)
        throw std::runtime_error(label + " exceeds the bridge read limit of 2048 notes");
    Notes notes;
    notes.reserve(clip.count);
    const auto col = std::to_string(clip.column);
    const auto row = std::to_string(clip.row);
    for (const auto &data : records(query({"read", col, row}, "READ " + col + ' ' + row + '\n', true),
                                    "NOTE ", max_notes)) {
        notes.push_back({static_cast<int32_t>(number(data, "tick", 0, INT32_MAX)),
                         static_cast<int32_t>(number(data, "len", 1, INT32_MAX)),
                         static_cast<uint8_t>(number(data, "note", 0, 127)),
                         static_cast<uint8_t>(number(data, "vel", 1, 127)),
                         static_cast<uint8_t>(number(data, "prob", 0, 100))});
    }
    if (notes.size() != clip.count)
        throw std::runtime_error(label + " changed or returned a truncated read (LIST " +
                                 std::to_string(clip.count) + ", READ " + std::to_string(notes.size()) + ")");
    std::sort(notes.begin(), notes.end(), note_less);
    return notes;
}

std::string Bridge::query(std::vector<std::string> args, const std::string &wire, bool multiline) const {
    return client_.empty() ? request(wire, multiline) : ctl(std::move(args));
}

std::string Bridge::request(const std::string &payload, bool multiline) const {
    Socket socket;
    socket.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (socket.fd < 0)
        system_error("open bridge socket");
    if (fcntl(socket.fd, F_SETFL, O_NONBLOCK) < 0)
        system_error("set bridge socket nonblocking");
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(socket.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) < 0)
        system_error("disable SIGPIPE for bridge socket");
#endif
    constexpr int send_flags =
#ifdef MSG_NOSIGNAL
        MSG_NOSIGNAL;
#else
        0;
#endif
    const auto deadline = std::chrono::steady_clock::now() + 4s;
    const auto ready = [&](short event) {
        for (;;) {
            if (stop_ && stop_->load(std::memory_order_relaxed))
                throw std::runtime_error("Groove worker stopped");
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (remaining <= 0ms)
                throw std::runtime_error("Clip Bridge timed out");
            pollfd wait{socket.fd, event, 0};
            int result = poll(&wait, 1, static_cast<int>(std::min(remaining, 25ms).count()));
            if (result > 0)
                return;
            if (result < 0 && errno != EINTR)
                system_error("poll bridge socket");
        }
    };

    struct sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (socket_.size() >= sizeof address.sun_path)
        throw std::runtime_error("bridge socket path is too long");
    memcpy(address.sun_path, socket_.c_str(), socket_.size() + 1);
    if (connect(socket.fd, reinterpret_cast<struct sockaddr *>(&address), sizeof address) < 0) {
        if (errno != EINPROGRESS)
            system_error("connect to bridge");
        ready(POLLOUT);
        int failure = 0;
        socklen_t size = sizeof failure;
        if (getsockopt(socket.fd, SOL_SOCKET, SO_ERROR, &failure, &size) < 0)
            system_error("check bridge connection");
        if (failure)
            throw std::system_error(failure, std::generic_category(), "connect to bridge");
    }
    for (size_t offset = 0; offset < payload.size();) {
        ready(POLLOUT);
        ssize_t sent = send(socket.fd, payload.data() + offset, payload.size() - offset, send_flags);
        if (sent < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (sent <= 0)
            system_error("send to bridge");
        offset += static_cast<size_t>(sent);
    }
    std::string reply;
    char buffer[4096];
    size_t line_start = 0;
    while (reply.size() < 1024 * 1024) {
        ready(POLLIN);
        ssize_t got = recv(socket.fd, buffer, sizeof buffer, 0);
        if (got < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (got < 0)
            system_error("receive from bridge");
        if (got == 0)
            break;
        reply.append(buffer, static_cast<size_t>(got));
        for (size_t end; (end = reply.find('\n', line_start)) != std::string::npos; line_start = end + 1) {
            if (end - line_start >= 512)
                throw std::runtime_error("oversized bridge response line");
            if (reply.compare(line_start, 4, "ERR ") == 0)
                throw std::runtime_error(reply.substr(line_start, end - line_start));
            if (!multiline)
                return reply.substr(0, end);
            if (reply.compare(line_start, 4, "END ") == 0)
                return reply.substr(0, end + 1);
        }
    }
    throw std::runtime_error("incomplete bridge reply");
}

void Bridge::write(const Clip &clip, const Notes &notes, uint32_t epoch) {
    const auto guard = "if_epoch=" + std::to_string(epoch);
    const auto first_outside = std::lower_bound(notes.begin(), notes.end(), clip.length,
        [](const GrooveNote &note, int32_t tick) { return note.tick < tick; });
    const size_t count = static_cast<size_t>(first_outside - notes.begin());

    // write-notes always issues SET_LEN and writes probability 100. Preserve
    // sequence following, off-loop notes and any fields it cannot round-trip.
    const bool use_write_notes = !client_.empty() && clip.length >= 120 && clip.length <= max_clip_ticks &&
        (clip.row != 0 || clip.loop_length == clip.length) && count == notes.size() &&
        std::all_of(notes.begin(), notes.end(), [&](const GrooveNote &note) {
            return note.probability == 100 && note.length <= clip.length - note.tick;
        });

    if (use_write_notes) {
        nlohmann::json steps = nlohmann::json::array();
        for (const auto &note : notes)
            steps.push_back({{"step", note.tick}, {"note", note.pitch},
                             {"velocity", note.velocity}, {"length_steps", note.length}});
        nlohmann::json payload = {{"ticks_per_step", 1}, {"clip_len_ticks", clip.length},
                                  {"tracks", {{{"track", clip.column + 1}, {"row", clip.row},
                                              {"notes", std::move(steps)}}}}};
        const fs::path file = temp_dir() / "write-notes.json";
        std::ofstream output(file);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << payload;
        output.close();
        (void)ctl({"write-notes", file.string(), guard});
        return;
    }

    size_t start = 0;
    do {
        size_t end = std::min(start + batch_size, count);
        std::ostringstream payload;
        payload << "REPLACE " << clip.column << ' ' << clip.row << " -1 0 "
                << (start == 0 ? clip.length : 0) << ' ' << end - start << ' ' << guard << '\n';
        for (size_t i = start; i < end; ++i) {
            const auto &note = notes[i];
            payload << unsigned(note.pitch) << ' ' << note.tick << ' ' << unsigned(note.velocity)
                    << ' ' << note.length << ' ' << unsigned(note.probability) << '\n';
        }
        const auto reply = fields(request(payload.str()), "OK ");
        if (number(reply, "added", 0, batch_size) != static_cast<int64_t>(end - start))
            throw std::runtime_error("bridge did not write the requested number of notes");
        start = end;
    } while (start < count);
}
