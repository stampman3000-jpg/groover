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

// Parse a single Standard MIDI File (.mid/.midi) into a groove template.
ImportedGroove read_midi_groove(const std::filesystem::path &file);

// Parse a single Ableton Groove file (.agr, plain XML or gzip-compressed).
ImportedGroove read_agr_groove(const std::filesystem::path &file);

// Extract a groove template from a PCM WAV file using optional host BPM hint
// and optional <stem>.bpm sidecar override. Writes/reads cached <stem>.json.
ImportedGroove extract_wav_groove(const std::filesystem::path &wav_file, double host_bpm = 120.0);

// Scan a directory for .json, .wav, .mid/.midi, and .agr user grooves.
UserScanResult scan_user_directory(const std::filesystem::path &directory, double host_bpm = 120.0,
                                   size_t max_count = 128);
