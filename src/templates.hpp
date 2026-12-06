#pragma once

#include "groove.h"

#include <filesystem>
#include <string>
#include <vector>

struct UserGroove {
    std::filesystem::path file;
    std::string name;
    std::string category; /* one of the six library categories, or "other" */
    GrooveTemplate pattern;
    std::string source;
    std::string credit;
    GrooveBase default_base = GROOVE_BASE_AUTO;
    int default_quantize = -1; /* -1 = unspecified, 0..100 */
};

UserGroove read_groove(const std::filesystem::path &file);
std::vector<std::filesystem::path> groove_files(const std::filesystem::path &directory);
