#pragma once

#include "bridge.hpp"

#include <functional>
#include <optional>
#include <set>

struct EditOptions {
    std::set<int> tracks; // zero-based bridge columns
    int row = 0;
    uint16_t amount = 100;
    std::optional<unsigned> velocity;
    GrooveBase base = GROOVE_BASE_AUTO;
    std::optional<unsigned> quantize;
    bool all = false;
    bool keep_feel = false;
    bool skip_missing = false;
    uint16_t humanise_timing = 0;
    uint16_t humanise_velocity = 0;
    uint32_t humanise_seed = 1;
    bool humanise_tight_downbeats = false;
};

struct ClipEdit {
    Clip clip;
    std::string track_id;
    Notes before;
    Notes after;
};

using Changes = std::vector<ClipEdit>;
using Preview = std::function<void(const Clip &, const Notes &, const Notes &)>;

Changes plan_edits(const Bridge &bridge, const Project &project, const EditOptions &options,
                   const GrooveTemplate &groove, const Preview &preview = {});
void apply_edits(Bridge &bridge, const std::filesystem::path &state_dir, const Project &project,
                 Changes changes);
Changes undo_edits(Bridge &bridge, const std::filesystem::path &state_dir, const Project &project);
std::string clip_label(const Clip &clip);
