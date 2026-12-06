#pragma once

#include "templates.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct ImportedGroove {
    UserGroove groove;
    std::string warning; // e.g. "Check tempo: guessed 92 BPM, 2 bars"
};

struct UserScanResult {
    std::vector<ImportedGroove> grooves;
    unsigned skipped = 0;
    std::string warning; // first non-empty extraction warning, if any
};

struct WavExtractReport {
    ImportedGroove imported;
    double bpm = 0.0;
    unsigned bars = 1;
    double confidence = 0.0;
    double drift = 0.0;
    std::filesystem::path saved_json;
};

// Parse a single Standard MIDI File (.mid/.midi) into a groove template.
ImportedGroove read_midi_groove(const std::filesystem::path &file);

// Parse a single Ableton Groove file (.agr, plain XML or gzip-compressed).
ImportedGroove read_agr_groove(const std::filesystem::path &file);

// Extract a groove template from a PCM WAV file using optional host BPM hint
// and optional <stem>.bpm sidecar override. Writes/reads cached <stem>.json.
ImportedGroove extract_wav_groove(const std::filesystem::path &wav_file, double host_bpm = 120.0);

// Extract a groove template from a PCM WAV file with explicit optional BPM/bars
// overrides and write the resulting JSON to output_json.
WavExtractReport extract_wav_groove_to(const std::filesystem::path &wav_file,
                                       const std::filesystem::path &output_json,
                                       double host_bpm = 120.0,
                                       double override_bpm = 0.0,
                                       unsigned override_bars = 0);

struct WavFolder {
    std::string label;
    std::filesystem::path directory;
    std::vector<std::filesystem::path> files;
};

// Discover folders containing loop-sized (0.8s - 30s) PCM WAV files across roots.
std::vector<WavFolder> discover_wav_folders(
    const std::vector<std::pair<std::string, std::filesystem::path>> &roots,
    size_t max_folders = 128,
    size_t max_files_per_folder = 128,
    int max_depth = 4);

// List PCM WAV files in a directory (and optionally one level of subdirectories).
std::vector<std::filesystem::path> list_wav_files(const std::filesystem::path &directory,
                                                  bool one_subdir = true,
                                                  size_t max_count = 128);

// Scan a directory for .json, .wav, .mid/.midi, and .agr user grooves.
UserScanResult scan_user_directory(const std::filesystem::path &directory, double host_bpm = 120.0,
                                   size_t max_count = 128);
