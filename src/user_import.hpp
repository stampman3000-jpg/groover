#pragma once

#include "templates.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct ImportedGroove {
    UserGroove groove;
    std::string folder;  // empty for top-level, or subfolder name (e.g. "MPC")
    std::string rel_id;  // relative path within scan root for stable IDs
};

struct UserScanResult {
    std::vector<ImportedGroove> grooves;
    unsigned skipped = 0;
};

// Parse a single Standard MIDI File (.mid/.midi) into a groove template.
ImportedGroove read_midi_groove(const std::filesystem::path &file);

// Parse a single Ableton Groove file (.agr, plain XML or gzip-compressed).
ImportedGroove read_agr_groove(const std::filesystem::path &file);

// Scan a directory (and its subfolders) for .json, .mid/.midi, and .agr user grooves,
// prefixing subfolder grooves as "<Folder>: <Name>" and sorting by folder then name.
UserScanResult scan_user_directory(const std::filesystem::path &directory, size_t max_count = 512);
