#include "groove.h"

static int valid_template(const GrooveTemplate *pattern) {
    if (!pattern || (pattern->bars != 1 && pattern->bars != 2 && pattern->bars != 4))
        return 0;
    if (pattern->resolution != 8 && pattern->resolution != 16 && pattern->resolution != 32)
        return 0;
    for (unsigned i = 0; i < pattern->bars * pattern->resolution; ++i) {
        if (pattern->slots[i].velocity_pct > GROOVE_MAX_FACTOR ||
            pattern->slots[i].length_pct > GROOVE_MAX_FACTOR)
            return 0;
    }
    return 1;
}

static int32_t clamp(int64_t value, int32_t low, int32_t high) {
    if (value < low)
        return low;
    if (value > high)
        return high;
    return (int32_t)value;
}

static int64_t round_percent(int64_t value) {
    return (value + (value < 0 ? -50 : 50)) / 100;
}

static int64_t scale(int32_t value, uint16_t factor, unsigned amount) {
    int64_t adjusted_factor = 10000 + ((int)factor - 100) * (int)amount;
    return (value * adjusted_factor + 5000) / 10000;
}

static GrooveResult validate_notes(const GrooveNote *notes, size_t count,
                                   int32_t clip_ticks, int separate) {
    int32_t next_start[128] = {0};
    int32_t earliest = 0;
    int32_t last_tick = 0;
    for (size_t i = 0; i < count; ++i) {
        const GrooveNote *note = &notes[i];
        if (note->tick < last_tick || note->tick >= clip_ticks || note->length < 1 ||
            note->pitch > 127 || note->velocity < 1 || note->velocity > 127 ||
            note->probability > 100)
            return GROOVE_BAD_NOTES;
        last_tick = note->tick;
        if (separate) {
            if (earliest < next_start[note->pitch])
                earliest = next_start[note->pitch];
            if (earliest >= clip_ticks)
                return GROOVE_NO_ROOM;
            next_start[note->pitch] = earliest + 1;
        }
    }
    return GROOVE_OK;
}

static unsigned base_steps_per_bar(GrooveBase base, unsigned native_resolution) {
    switch (base) {
        case GROOVE_BASE_4:   return 4;
        case GROOVE_BASE_8:   return 8;
        case GROOVE_BASE_8T:  return 12;
        case GROOVE_BASE_16:  return 16;
        case GROOVE_BASE_16T: return 24;
        case GROOVE_BASE_32:  return 32;
        case GROOVE_BASE_AUTO:
        default:              return native_resolution;
    }
}

static GrooveSlot sample_template_at(const GrooveTemplate *pattern, int64_t step,
                                     unsigned base_res) {
    const unsigned native_slots = pattern->bars * pattern->resolution;
    if (base_res == pattern->resolution) {
        const unsigned idx = (unsigned)(((step % native_slots) + native_slots) % native_slots);
        return pattern->slots[idx];
    }
    const unsigned base_slots = pattern->bars * base_res;
    const int64_t wrapped = ((step % base_slots) + base_slots) % base_slots;
    /* Exact rational position in native slot space: wrapped * native_res / base_res */
    const int64_t num = wrapped * (int64_t)pattern->resolution;
    const int64_t den = (int64_t)base_res;
    const unsigned i0 = (unsigned)((num / den) % native_slots);
    const int64_t rem = num % den;
    if (rem == 0)
        return pattern->slots[i0];
    const unsigned i1 = (i0 + 1) % native_slots;
    const GrooveSlot a = pattern->slots[i0];
    const GrooveSlot b = pattern->slots[i1];
    GrooveSlot out;
    int64_t off_num = (int64_t)a.offset_ticks * (den - rem) + (int64_t)b.offset_ticks * rem;
    out.offset_ticks = (int32_t)((off_num + (off_num < 0 ? -(den / 2) : (den / 2))) / den);
    out.velocity_pct = (uint16_t)(((int64_t)a.velocity_pct * (den - rem) +
                                   (int64_t)b.velocity_pct * rem + den / 2) / den);
    out.length_pct = (uint16_t)(((int64_t)a.length_pct * (den - rem) +
                                 (int64_t)b.length_pct * rem + den / 2) / den);
    return out;
}

static GrooveResult apply_internal(GrooveNote *notes, size_t count, int32_t clip_ticks,
                                   const GrooveTemplate *pattern, GrooveOptions options,
                                   unsigned velocity_pct, GrooveBase base, unsigned quantize_pct,
                                   int use_explicit_quantize) {
    if (!valid_template(pattern))
        return GROOVE_BAD_TEMPLATE;
    if (clip_ticks <= 0 || options.amount_pct > 200 || quantize_pct > 100 ||
        base < GROOVE_BASE_AUTO || base > GROOVE_BASE_32 || (!notes && count))
        return GROOVE_BAD_OPTIONS;

    unsigned amount = options.amount_pct;
    int timing_active = (amount > 0) || (use_explicit_quantize && quantize_pct > 0);
    int separate = options.separate_drums && timing_active;
    GrooveResult result = validate_notes(notes, count, clip_ticks, separate);
    if (result != GROOVE_OK || (!timing_active && velocity_pct == 0))
        return result;

    unsigned base_res = base_steps_per_bar(base, pattern->resolution);
    int step_ticks = GROOVE_TICKS_PER_BAR / (int)base_res;
    unsigned snap = use_explicit_quantize
        ? quantize_pct
        : (options.keep_feel ? 0u : (amount < 100 ? amount : 100u));
    int32_t next_start[128] = {0};
    int32_t previous_tick = 0;
    for (size_t i = 0; i < count; ++i) {
        GrooveNote *note = &notes[i];
        int64_t step = ((int64_t)note->tick + step_ticks / 2) / step_ticks;
        GrooveSlot slot = sample_template_at(pattern, step, base_res);
        note->velocity = (uint8_t)clamp(scale(note->velocity, slot.velocity_pct, velocity_pct), 1, 127);
        if (!timing_active)
            continue;
        int64_t shift = (int64_t)slot.offset_ticks * amount;
        if (snap > 0)
            shift += (step * step_ticks - note->tick) * (int64_t)snap;

        int32_t earliest = previous_tick;
        if (separate && next_start[note->pitch] > earliest)
            earliest = next_start[note->pitch];
        if (earliest >= clip_ticks)
            earliest = clip_ticks - 1;
        note->tick = clamp(note->tick + round_percent(shift), earliest, clip_ticks - 1);
        if (amount > 0)
            note->length = clamp(scale(note->length, slot.length_pct, amount), 1, clip_ticks);
        previous_tick = note->tick;
        if (separate)
            next_start[note->pitch] = note->tick + 1;
    }

    if (!timing_active)
        return GROOVE_OK;

    /* Make room at the clip end for drum hits that landed on the same tick.
     * The earliest-start test above guarantees there is room to move back. */
    for (unsigned pitch = 0; pitch < 128; ++pitch)
        next_start[pitch] = clip_ticks;
    int32_t latest = clip_ticks - 1;
    for (size_t i = count; i > 0; --i) {
        GrooveNote *note = &notes[i - 1];
        int32_t end = separate ? next_start[note->pitch] : clip_ticks;
        if (note->tick > latest)
            note->tick = latest;
        if (note->tick >= end)
            note->tick = end - 1;
        if (note->length > end - note->tick)
            note->length = end - note->tick;
        latest = note->tick;
        next_start[note->pitch] = note->tick;
    }
    return GROOVE_OK;
}

GrooveResult groove_apply(GrooveNote *notes, size_t count, int32_t clip_ticks,
                          const GrooveTemplate *pattern, GrooveOptions options) {
    return apply_internal(notes, count, clip_ticks, pattern, options, options.amount_pct,
                          GROOVE_BASE_AUTO, 0, 0);
}

GrooveResult groove_apply_with_velocity(GrooveNote *notes, size_t count, int32_t clip_ticks,
                                        const GrooveTemplate *pattern, GrooveOptions options,
                                        unsigned velocity_pct) {
    if (velocity_pct > 100)
        return GROOVE_BAD_OPTIONS;
    return apply_internal(notes, count, clip_ticks, pattern, options, velocity_pct,
                          GROOVE_BASE_AUTO, 0, 0);
}

GrooveResult groove_apply_pool(GrooveNote *notes, size_t count, int32_t clip_ticks,
                               const GrooveTemplate *pattern, GrooveOptions options,
                               unsigned velocity_pct, GrooveBase base, unsigned quantize_pct) {
    if (velocity_pct > 100)
        return GROOVE_BAD_OPTIONS;
    return apply_internal(notes, count, clip_ticks, pattern, options, velocity_pct,
                          base, quantize_pct, 1);
}

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static double gaussian_draw(uint64_t *state) {
    double sum = 0.0;
    for (int k = 0; k < 12; ++k) {
        uint64_t r = splitmix64(state);
        sum += (double)(r >> 11) * (1.0 / 9007199254740992.0);
    }
    return sum - 6.0;
}

static int32_t round_double(double value) {
    return (int32_t)(value + (value < 0.0 ? -0.5 : 0.5));
}

GrooveResult groove_humanise(GrooveNote *notes, size_t count, int32_t clip_ticks,
                             GrooveHumaniseOptions options) {
    if (clip_ticks <= 0 || options.timing_ticks > 240 || options.velocity_pct > 100 ||
        (!notes && count))
        return GROOVE_BAD_OPTIONS;

    int separate = options.separate_drums && options.timing_ticks > 0;
    GrooveResult result = validate_notes(notes, count, clip_ticks, separate);
    if (result != GROOVE_OK || (options.timing_ticks == 0 && options.velocity_pct == 0))
        return result;

    uint64_t rng = (uint64_t)options.seed ^ UINT64_C(0x517cc1b727220a95);
    int32_t next_start[128] = {0};
    int32_t previous_tick = 0;
    size_t next_later = 0;

    for (size_t i = 0; i < count; ++i) {
        GrooveNote *note = &notes[i];
        int32_t orig_tick = note->tick;
        double z_t = gaussian_draw(&rng);
        double z_v = gaussian_draw(&rng);

        double timing_scale = 1.0;
        double vel_scale = 1.0;
        if (options.tight_downbeats) {
            int32_t bar_tick = orig_tick % GROOVE_TICKS_PER_BAR;
            int32_t dist_b1 = bar_tick < GROOVE_TICKS_PER_BAR / 2
                ? bar_tick : GROOVE_TICKS_PER_BAR - bar_tick;
            int32_t d2 = bar_tick > GROOVE_PPQ ? bar_tick - GROOVE_PPQ : GROOVE_PPQ - bar_tick;
            int32_t d4 = bar_tick > 3 * GROOVE_PPQ ? bar_tick - 3 * GROOVE_PPQ : 3 * GROOVE_PPQ - bar_tick;
            int32_t dist_bb = d2 < d4 ? d2 : d4;
            if (dist_b1 <= 120) {
                timing_scale = 0.25;
                vel_scale = 0.50;
            } else if (dist_bb <= 120) {
                timing_scale = 0.40;
                vel_scale = 0.60;
            }
        }

        if (options.velocity_pct > 0) {
            int32_t dv = round_double(z_v * (options.velocity_pct * 0.25) * vel_scale);
            note->velocity = (uint8_t)clamp((int64_t)note->velocity + dv, 1, 127);
        }

        if (options.timing_ticks == 0)
            continue;

        while (next_later < count && notes[next_later].tick <= orig_tick)
            ++next_later;

        int32_t earliest = previous_tick;
        if (separate && next_start[note->pitch] > earliest)
            earliest = next_start[note->pitch];
        if (earliest >= clip_ticks)
            earliest = clip_ticks - 1;

        int32_t latest_neighbour = (next_later < count) ? notes[next_later].tick : (clip_ticks - 1);
        if (latest_neighbour < earliest)
            latest_neighbour = earliest;

        int32_t dt = round_double(z_t * options.timing_ticks * timing_scale);
        note->tick = clamp((int64_t)orig_tick + dt, earliest, latest_neighbour);
        previous_tick = note->tick;
        if (separate)
            next_start[note->pitch] = note->tick + 1;
    }

    if (options.timing_ticks == 0)
        return GROOVE_OK;

    for (unsigned pitch = 0; pitch < 128; ++pitch)
        next_start[pitch] = clip_ticks;
    int32_t latest = clip_ticks - 1;
    for (size_t i = count; i > 0; --i) {
        GrooveNote *note = &notes[i - 1];
        int32_t end = separate ? next_start[note->pitch] : clip_ticks;
        if (note->tick > latest)
            note->tick = latest;
        if (note->tick >= end)
            note->tick = end - 1;
        if (note->length > end - note->tick)
            note->length = end - note->tick;
        latest = note->tick;
        next_start[note->pitch] = note->tick;
    }
    return GROOVE_OK;
}
