#include "groove.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static GrooveTemplate neutral(unsigned bars, unsigned resolution) {
    GrooveTemplate pattern = {.bars = bars, .resolution = resolution};
    for (unsigned slot = 0; slot < bars * resolution; ++slot) {
        pattern.slots[slot].velocity_pct = 100;
        pattern.slots[slot].length_pct = 100;
    }
    return pattern;
}

static void test_amount(void) {
    GrooveTemplate pattern = neutral(1, 16);
    pattern.slots[1] = (GrooveSlot){30, 120, 75};
    GrooveNote original = {260, 100, 42, 80, 67};
    const int amounts[] = {0, 50, 75, 100, 200};
    const int snapped[] = {260, 265, 268, 270, 300};
    const int layered[] = {260, 275, 283, 290, 320};
    const int velocities[] = {80, 88, 92, 96, 112};
    const int lengths[] = {100, 88, 81, 75, 50};
    for (size_t i = 0; i < sizeof amounts / sizeof *amounts; ++i) {
        for (int keep = 0; keep <= 1; ++keep) {
            GrooveNote note = original;
            GrooveOptions options = {(uint16_t)amounts[i], (uint8_t)keep, 0};
            assert(groove_apply(&note, 1, 3840, &pattern, options) == GROOVE_OK);
            assert(note.tick == (keep ? layered[i] : snapped[i]));
            assert(note.velocity == velocities[i]);
            assert(note.length == lengths[i]);
            assert(note.pitch == 42 && note.probability == 67);
        }
    }
}

static void test_grid_and_wrap(void) {
    GrooveTemplate pattern = neutral(2, 8);
    pattern.slots[0].offset_ticks = -17;
    pattern.slots[8].offset_ticks = 23;
    GrooveNote notes[] = {{0, 100, 36, 90, 100}, {240, 10, 42, 70, 100},
                          {3835, 15, 38, 90, 100}, {7675, 100, 38, 100, 100},
                          {11520, 100, 38, 100, 100}};
    assert(groove_apply(notes, 5, 15360, &pattern, (GrooveOptions){100, 0, 0}) == GROOVE_OK);
    assert(notes[0].tick == 0);
    assert(notes[1].tick == 480); /* midpoint rounds to the later grid step */
    assert(notes[2].tick == 3863);
    assert(notes[3].tick == 7663);
    assert(notes[4].tick == 11543);

    pattern = neutral(4, 32);
    pattern.slots[97].offset_ticks = -9;
    GrooveNote trip = {11635, 100, 42, 110, 100};
    assert(groove_apply(&trip, 1, 15360, &pattern, (GrooveOptions){100, 0, 0}) == GROOVE_OK);
    assert(trip.tick == 11631);
}

static void test_independent_accents(void) {
    GrooveTemplate pattern = neutral(1, 16);
    pattern.slots[1] = (GrooveSlot){30, 60, 50};
    const GrooveNote original = {260, 160, 42, 90, 60};
    GrooveNote note = original;
    assert(groove_apply_with_velocity(&note, 1, 3840, &pattern, (GrooveOptions){0, 0, 1}, 100) == GROOVE_OK);
    assert(note.tick == 260 && note.velocity == 54 && note.length == 160 && note.probability == 60);
    note = original;
    assert(groove_apply_with_velocity(&note, 1, 3840, &pattern, (GrooveOptions){100, 0, 1}, 0) == GROOVE_OK);
    assert(note.tick == 270 && note.velocity == 90 && note.length == 80 && note.probability == 60);
}

static void test_bounds_and_overlaps(void) {
    GrooveTemplate pattern = neutral(1, 16);
    for (unsigned i = 0; i < 16; ++i)
        pattern.slots[i] = (GrooveSlot){INT32_MAX, 400, 400};

    GrooveNote notes[] = {{0, 80, 36, 80, 100}, {200, 80, 36, 80, 100},
                          {270, 80, 42, 80, 100}, {420, 80, 36, 80, 100},
                          {470, 80, 42, 80, 100}};
    assert(groove_apply(notes, 5, 480, &pattern, (GrooveOptions){200, 0, 1}) == GROOVE_OK);
    assert(notes[0].tick == 477 && notes[1].tick == 478 && notes[2].tick == 478);
    assert(notes[3].tick == 479 && notes[4].tick == 479);
    for (size_t i = 0; i < 5; ++i)
        assert(notes[i].length == 1 && notes[i].velocity == 127);

    pattern.slots[0] = (GrooveSlot){INT32_MIN, 0, 0};
    GrooveNote early = {20, INT32_MAX, 42, 127, 100};
    assert(groove_apply(&early, 1, INT32_MAX, &pattern, (GrooveOptions){200, 0, 1}) == GROOVE_OK);
    assert(early.tick == 0 && early.length == 1 && early.velocity == 1);

    pattern = neutral(1, 16);
    GrooveNote pair[] = {{220, 300, 60, 90, 100}, {450, 300, 60, 90, 100}};
    assert(groove_apply(pair, 2, 750, &pattern, (GrooveOptions){100, 0, 0}) == GROOVE_OK);
    assert(pair[0].tick == 240 && pair[0].length == 300);
    assert(pair[1].tick == 480 && pair[1].length == 270);
    assert(groove_apply(pair, 2, 750, &pattern, (GrooveOptions){100, 0, 1}) == GROOVE_OK);
    assert(pair[0].length == 240);
}

static void test_zero_and_invalid(void) {
    GrooveTemplate pattern = neutral(1, 16);
    GrooveNote notes[] = {{0, 400, 36, 1, 0}, {0, 200, 36, 127, 100},
                          {1, 50, 42, 10, 25}, {1, 50, 42, 10, 25}};
    GrooveNote before[4];
    memcpy(before, notes, sizeof notes);
    assert(groove_apply(notes, 4, 2, &pattern, (GrooveOptions){0, 0, 1}) == GROOVE_OK);
    assert(groove_apply(notes, 4, 2, &pattern, (GrooveOptions){1, 0, 1}) == GROOVE_NO_ROOM);
    assert(groove_apply(notes, 4, 2, &pattern, (GrooveOptions){201, 0, 1}) == GROOVE_BAD_OPTIONS);
    assert(groove_apply(notes, 4, 1, &pattern, (GrooveOptions){100, 0, 0}) == GROOVE_BAD_NOTES);
    pattern.slots[0].length_pct = 401;
    assert(groove_apply(notes, 4, 2, &pattern, (GrooveOptions){100, 0, 1}) == GROOVE_BAD_TEMPLATE);
    assert(memcmp(before, notes, sizeof notes) == 0);
}

static int category_rank(const char *category) {
    const char *order[] = {"swing", "shuffle", "jazz", "hiphop", "african", "funk", "other"};
    for (int i = 0; i < 7; ++i) {
        if (strcmp(category, order[i]) == 0)
            return i;
    }
    return -1;
}

static void test_presets(void) {
    const char *original[] = {
        "drunk", "half-time-pocket", "laid-back-hip-hop", "lazy-backbeat", "pushed-hats",
        "shuffle-8ths", "straight-humanised", "swing-54", "swing-58", "swing-62", "swing-66"
    };
    int seen[11] = {0};
    int previous = -1;
    assert(groove_preset_count >= 47);
    for (size_t i = 0; i < groove_preset_count; ++i) {
        const GroovePreset *preset = &groove_presets[i];
        const int rank = category_rank(preset->category);
        const int step = (int)(3840 / preset->pattern.resolution);
        assert(preset->id[0] && preset->name[0] && preset->category[0] && rank >= previous);
        previous = rank;
        assert(groove_apply(NULL, 0, 3840, &preset->pattern, (GrooveOptions){100, 0, 1}) == GROOVE_OK);
        for (unsigned slot = 0; slot < preset->pattern.bars * preset->pattern.resolution; ++slot) {
            const int offset = preset->pattern.slots[slot].offset_ticks;
            assert(offset > -step / 2 && offset < step / 2);
            assert(preset->pattern.slots[slot].velocity_pct <= 150);
        }
        for (int id = 0; id < 11; ++id) {
            if (strcmp(preset->id, original[id]) == 0)
                seen[id] = 1;
        }
        if (strcmp(preset->id, "swing-62") == 0)
            assert(preset->pattern.slots[1].offset_ticks == 58);
    }
    for (int id = 0; id < 11; ++id)
        assert(seen[id]);
}

static void test_humaniser(void) {
    GrooveNote orig[8];
    for (int i = 0; i < 8; ++i)
        orig[i] = (GrooveNote){i * 240, 120, 42, 90, 100};

    /* 0 timing and 0 velocity is an exact no-op */
    GrooveNote zero[8];
    memcpy(zero, orig, sizeof orig);
    assert(groove_humanise(zero, 8, 1920, (GrooveHumaniseOptions){0, 0, 42, 0, 1}) == GROOVE_OK);
    assert(memcmp(zero, orig, sizeof orig) == 0);

    /* Determinism per seed */
    GrooveNote run1[8], run2[8], diff[8];
    memcpy(run1, orig, sizeof orig);
    memcpy(run2, orig, sizeof orig);
    memcpy(diff, orig, sizeof orig);
    assert(groove_humanise(run1, 8, 1920, (GrooveHumaniseOptions){15, 25, 77, 0, 1}) == GROOVE_OK);
    assert(groove_humanise(run2, 8, 1920, (GrooveHumaniseOptions){15, 25, 77, 0, 1}) == GROOVE_OK);
    assert(groove_humanise(diff, 8, 1920, (GrooveHumaniseOptions){15, 25, 78, 0, 1}) == GROOVE_OK);
    assert(memcmp(run1, run2, sizeof orig) == 0);
    assert(memcmp(run1, diff, sizeof orig) != 0);

    /* Bounds: nondecreasing ticks, inside [0, clip_ticks - 1], velocity [1, 127], no same-pitch overlap */
    for (int i = 0; i < 8; ++i) {
        assert(run1[i].tick >= 0 && run1[i].tick < 1920);
        assert(run1[i].velocity >= 1 && run1[i].velocity <= 127);
        assert(run1[i].length >= 1 && run1[i].tick + run1[i].length <= 1920);
        if (i > 0)
            assert(run1[i].tick > run1[i - 1].tick);
    }

    /* Extreme timing never pushes notes past neighbours */
    GrooveNote tight_pair[3] = {{100, 50, 36, 100, 100}, {102, 50, 36, 100, 100}, {104, 50, 36, 100, 100}};
    assert(groove_humanise(tight_pair, 3, 200, (GrooveHumaniseOptions){200, 100, 12, 0, 1}) == GROOVE_OK);
    assert(tight_pair[0].tick < tight_pair[1].tick && tight_pair[1].tick < tight_pair[2].tick);
    assert(tight_pair[0].tick >= 0 && tight_pair[2].tick < 200);

    /* Tight downbeats reduces jitter on beat 1 (tick 0) & backbeat (tick 960) */
    long b1_loose = 0, b1_tight = 0, off_loose = 0, off_tight = 0;
    for (uint32_t s = 1; s <= 40; ++s) {
        GrooveNote loose[3] = {{0, 100, 36, 100, 100}, {240, 100, 42, 100, 100}, {960, 100, 38, 100, 100}};
        GrooveNote tight[3] = {{0, 100, 36, 100, 100}, {240, 100, 42, 100, 100}, {960, 100, 38, 100, 100}};
        assert(groove_humanise(loose, 3, 3840, (GrooveHumaniseOptions){20, 0, s, 0, 1}) == GROOVE_OK);
        assert(groove_humanise(tight, 3, 3840, (GrooveHumaniseOptions){20, 0, s, 1, 1}) == GROOVE_OK);
        b1_loose += loose[0].tick;
        b1_tight += tight[0].tick;
        long d_l = loose[1].tick - 240;
        long d_t = tight[1].tick - 240;
        off_loose += d_l < 0 ? -d_l : d_l;
        off_tight += d_t < 0 ? -d_t : d_t;
    }
    assert(b1_tight <= b1_loose);
    assert(off_tight == off_loose); /* offbeat is unaffected */

    /* Invalid options leave notes untouched */
    GrooveNote untouched[2] = {{10, 50, 36, 80, 100}, {20, 50, 42, 80, 100}};
    GrooveNote check[2];
    memcpy(check, untouched, sizeof untouched);
    assert(groove_humanise(check, 2, 100, (GrooveHumaniseOptions){241, 0, 1, 0, 1}) == GROOVE_BAD_OPTIONS);
    assert(memcmp(check, untouched, sizeof untouched) == 0);
}

static void test_base_and_quantize(void) {
    /* 16th-note groove with +30 on slot 1 (240t) and +20 on slot 2 (480t) */
    GrooveTemplate p16 = neutral(1, 16);
    p16.slots[0] = (GrooveSlot){0, 100, 100};
    p16.slots[1] = (GrooveSlot){30, 120, 100};
    p16.slots[2] = (GrooveSlot){20, 80, 100};

    /* Quantize 0%, 50%, 100% on a note 20 ticks late of step 1 (tick 260) */
    const unsigned quants[] = {0, 50, 100};
    const int expected_ticks[] = {290, 280, 270};
    for (size_t i = 0; i < 3; ++i) {
        GrooveNote n = {260, 100, 42, 80, 100};
        assert(groove_apply_pool(&n, 1, 3840, &p16, (GrooveOptions){100, 0, 1}, 100,
                                 GROOVE_BASE_16, quants[i]) == GROOVE_OK);
        assert(n.tick == expected_ticks[i]);
        assert(n.velocity == 96);
    }

    /* Quantize 100% with Amount 0% pulls note straight to grid without groove offset */
    GrooveNote qonly = {260, 100, 42, 80, 100};
    assert(groove_apply_pool(&qonly, 1, 3840, &p16, (GrooveOptions){0, 0, 1}, 0,
                             GROOVE_BASE_16, 100) == GROOVE_OK);
    assert(qonly.tick == 240 && qonly.velocity == 80);

    /* Resampling: 16th groove applied at 1/8 uses exact 8th positions (slot 2 = +20t) */
    GrooveNote at8 = {480, 100, 42, 100, 100};
    assert(groove_apply_pool(&at8, 1, 3840, &p16, (GrooveOptions){100, 0, 1}, 100,
                             GROOVE_BASE_8, 100) == GROOVE_OK);
    assert(at8.tick == 500 && at8.velocity == 80);

    /* Resampling: 8th groove applied at 1/16 interpolates between slot 0 (0t) and slot 1 (+40t) -> +20t */
    GrooveTemplate p8 = neutral(1, 8);
    p8.slots[1] = (GrooveSlot){40, 120, 100};
    GrooveNote at16 = {240, 100, 42, 100, 100};
    assert(groove_apply_pool(&at16, 1, 3840, &p8, (GrooveOptions){100, 0, 1}, 100,
                             GROOVE_BASE_16, 100) == GROOVE_OK);
    assert(at16.tick == 260 && at16.velocity == 110);

    /* All 6 grids including triplets (1/8T = 320t, 1/16T = 160t, 1/4 = 960t, 1/32 = 120t) */
    GrooveNote t8 = {330, 80, 42, 100, 100};
    assert(groove_apply_pool(&t8, 1, 3840, &p16, (GrooveOptions){0, 0, 1}, 0,
                             GROOVE_BASE_8T, 100) == GROOVE_OK);
    assert(t8.tick == 320);

    GrooveNote t16 = {175, 80, 42, 100, 100};
    assert(groove_apply_pool(&t16, 1, 3840, &p16, (GrooveOptions){0, 0, 1}, 0,
                             GROOVE_BASE_16T, 100) == GROOVE_OK);
    assert(t16.tick == 160);

    GrooveNote q4 = {940, 80, 36, 100, 100};
    assert(groove_apply_pool(&q4, 1, 3840, &p16, (GrooveOptions){0, 0, 1}, 0,
                             GROOVE_BASE_4, 100) == GROOVE_OK);
    assert(q4.tick == 960);

    GrooveNote s32 = {135, 80, 42, 100, 100};
    assert(groove_apply_pool(&s32, 1, 3840, &p16, (GrooveOptions){0, 0, 1}, 0,
                             GROOVE_BASE_32, 100) == GROOVE_OK);
    assert(s32.tick == 120);
}

int main(void) {
    test_amount();
    test_independent_accents();
    test_grid_and_wrap();
    test_bounds_and_overlaps();
    test_zero_and_invalid();
    test_presets();
    test_humaniser();
    test_base_and_quantize();
    puts("Groove engine: 8 groups passed");
    return 0;
}
