#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

using Json = nlohmann::json;

Json read_json(const std::filesystem::path &file, size_t size_limit);
int64_t json_int(const Json &value, int64_t low, int64_t high, const std::string &key);
int64_t json_int(const Json &object, const char *key, int64_t low, int64_t high);
