#ifndef MPC_GROOVE_H
#define MPC_GROOVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GROOVE_PPQ = 960,
    GROOVE_TICKS_PER_BAR = 4 * GROOVE_PPQ,
    GROOVE_MAX_SLOTS = 4 * 32,
    GROOVE_MAX_FACTOR = 400
};

typedef struct {
    int32_t offset_ticks;
    uint16_t velocity_pct;
    uint16_t length_pct;
} GrooveSlot;

typedef struct {
    unsigned bars;        /* 1, 2 or 4 bars of 4/4 */
    unsigned resolution;  /* 8, 16 or 32 slots per bar */
    GrooveSlot slots[GROOVE_MAX_SLOTS];
} GrooveTemplate;

typedef struct {
    int32_t tick;
    int32_t length;
    uint8_t pitch;
    uint8_t velocity;
    uint8_t probability;
} GrooveNote;

typedef struct {
    uint16_t amount_pct;       /* 0 to 200 */
    uint8_t keep_feel;         /* layer offset on the original start */
    uint8_t separate_drums;    /* no overlapping notes of the same pitch */
} GrooveOptions;

typedef enum {
    GROOVE_OK = 0,
    GROOVE_BAD_TEMPLATE,
    GROOVE_BAD_OPTIONS,
    GROOVE_BAD_NOTES,
    GROOVE_NO_ROOM
} GrooveResult;

typedef struct {
    const char *id;
    const char *name;
    const char *category; /* swing, shuffle, jazz, hiphop, african, funk, or other */
    GrooveTemplate pattern;
} GroovePreset;

typedef enum {
    GROOVE_BASE_AUTO = 0,  /* use template's native resolution */
    GROOVE_BASE_4    = 1,  /* 1/4   (960 ticks/step) */
    GROOVE_BASE_8    = 2,  /* 1/8   (480 ticks/step) */
    GROOVE_BASE_8T   = 3,  /* 1/8T  (320 ticks/step) */
    GROOVE_BASE_16   = 4,  /* 1/16  (240 ticks/step) */
    GROOVE_BASE_16T  = 5,  /* 1/16T (160 ticks/step) */
    GROOVE_BASE_32   = 6   /* 1/32  (120 ticks/step) */
} GrooveBase;

typedef struct {
    uint16_t timing_ticks;     /* 0 to 60 ticks std dev */
    uint16_t velocity_pct;     /* 0 to 100 % */
    uint32_t seed;             /* deterministic seed */
    uint8_t tight_downbeats;   /* 1 = less jitter on beat 1 and backbeats */
    uint8_t separate_drums;    /* 1 = no overlapping notes of the same pitch */
} GrooveHumaniseOptions;

/* Provided by the compiled preset table. groove.c also builds on its own. */
extern const GroovePreset groove_presets[];
extern const size_t groove_preset_count;

/* Edit notes in place, in nondecreasing tick order. Ties stay in input order.
 * The note count, pitches and probabilities are preserved. At 0% there are
 * no edits. Positive amounts keep note ends inside the clip. A non-OK result
 * leaves all notes unchanged. No heap allocation. */
GrooveResult groove_apply(GrooveNote *notes, size_t count, int32_t clip_ticks,
                          const GrooveTemplate *pattern, GrooveOptions options);

/* Separate accent control for the plugin. With amount_pct == 0 this edits
 * only velocity. The legacy groove_apply scales velocity with amount_pct. */
GrooveResult groove_apply_with_velocity(GrooveNote *notes, size_t count, int32_t clip_ticks,
                                        const GrooveTemplate *pattern, GrooveOptions options,
                                        unsigned velocity_pct);

/* Full groove-pool apply: quantizes notes toward the chosen Base grid by
 * quantize_pct (0..100%) before adding the scaled template timing/gate offsets
 * and velocity accents. When Base differs from the template's native grid,
 * template steps are linearly resampled onto the chosen grid. */
GrooveResult groove_apply_pool(GrooveNote *notes, size_t count, int32_t clip_ticks,
                               const GrooveTemplate *pattern, GrooveOptions options,
                               unsigned velocity_pct, GrooveBase base, unsigned quantize_pct);

/* Apply deterministic Gaussian timing and velocity humanisation in place.
 * Preserves note count, pitches, probabilities, nondecreasing tick order,
 * clip bounds [0, clip_ticks - 1], and same-pitch drum separation when set. */
GrooveResult groove_humanise(GrooveNote *notes, size_t count, int32_t clip_ticks,
                             GrooveHumaniseOptions options);

#ifdef __cplusplus
}
#endif

#endif
