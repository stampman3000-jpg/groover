#include "templates.hpp"
#include "json_io.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;

[[noreturn]] static void error(const std::string &message) {
    throw std::runtime_error(message);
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

UserGroove read_groove(const fs::path &file) {
    const Json data = read_json(file, 256 * 1024);
    json_int(data, "version", 1, 1);
    const auto name = data.at("name").get<std::string>();
    if (name.empty() || name.find_first_of("\r\n\t") != std::string::npos)
        error("invalid groove name in " + file.string());
    std::string category = "Other/User";
    if (data.contains("category") && !data["category"].is_null()) {
        if (!data["category"].is_string())
            error("invalid groove category in " + file.string());
        category = data["category"].get<std::string>();
        if (category.find_first_of("\r\n\t") != std::string::npos)
            error("invalid groove category in " + file.string());
        if (category.empty())
            category = "Other/User";
    }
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
    return {file, name, category, result};
}

std::vector<fs::path> groove_files(const fs::path &directory) {
    std::vector<fs::path> files;
    if (!fs::exists(directory))
        return files;
    for (const auto &entry : fs::directory_iterator(directory)) {
        std::error_code ignored;
        if (entry.path().extension() == ".json" && fs::is_regular_file(entry.symlink_status(ignored)))
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}
