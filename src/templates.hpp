#pragma once

#include "groove.h"

#include <filesystem>
#include <string>
#include <vector>

struct UserGroove {
    std::filesystem::path file;
    std::string name;
    std::string category;
    GrooveTemplate pattern;
};

UserGroove read_groove(const std::filesystem::path &file);
std::vector<std::filesystem::path> groove_files(const std::filesystem::path &directory);
