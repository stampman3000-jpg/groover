#!/usr/bin/env python3
"""Extract a repeating timing and accent template from a drum-loop WAV."""

import argparse
from array import array
from collections import defaultdict
import json
import math
from pathlib import Path
from statistics import median
import sys
import wave


PPQ = 960


def pcm_samples(raw, width):
    if width == 1:
        return (value - 128 for value in raw)
    if width == 3:
        return (int.from_bytes(raw[i:i + 3], "little", signed=True) for i in range(0, len(raw), 3))
    values = array("h" if width == 2 else "i", raw)
    if sys.byteorder != "little":
        values.byteswap()
    return values


def analyse_wav(path):
    """Measure low, mid and high RMS in about half-millisecond hops."""
    with wave.open(str(path), "rb") as audio:
        rate, frames = audio.getframerate(), audio.getnframes()
        channels, width = audio.getnchannels(), audio.getsampwidth()
        if channels not in (1, 2) or width not in (1, 2, 3, 4) or rate < 8000:
            raise ValueError("use a mono or stereo PCM WAV at 8 kHz or higher")
        if not 0 < frames <= 180 * rate:
            raise ValueError("WAV must contain audio and be at most 180 seconds long")

        hop = max(1, round(rate * 0.0005))
        low_alpha = -math.expm1(-2 * math.pi * 220 / rate)
        upper_alpha = -math.expm1(-2 * math.pi * 2400 / rate)
        low, upper = [0.0] * channels, [0.0] * channels
        low_energy = mid_energy = high_energy = 0.0
        scale = 1 / (1 << (width * 8 - 1))
        energy = []
        hop_frames = seen = 0
        for raw in iter(lambda: audio.readframes(8192), b""):
            if len(raw) % (channels * width):
                raise ValueError("incomplete PCM frame")
            samples = iter(pcm_samples(raw, width))
            for frame in zip(*[samples] * channels):
                for channel, sample in enumerate(frame):
                    value = sample * scale
                    low[channel] += low_alpha * (value - low[channel])
                    upper[channel] += upper_alpha * (value - upper[channel])
                    lo = low[channel]
                    mid = upper[channel] - lo
                    hi = value - upper[channel]
                    low_energy += lo * lo
                    mid_energy += mid * mid
                    high_energy += hi * hi
                hop_frames += 1
                seen += 1
                if hop_frames == hop:
                    divisor = hop_frames * channels
                    energy.append((math.sqrt(low_energy / divisor), math.sqrt(mid_energy / divisor),
                                   math.sqrt(high_energy / divisor)))
                    low_energy = mid_energy = high_energy = 0.0
                    hop_frames = 0
        if seen != frames:
            raise ValueError("WAV data is shorter than its header declares")
        if hop_frames:
            divisor = hop_frames * channels
            energy.append((math.sqrt(low_energy / divisor), math.sqrt(mid_energy / divisor),
                           math.sqrt(high_energy / divisor)))
        return rate, frames, hop, energy


def detect_onsets(energy, rate, hop):
    """Find short rises by band and backtrack towards their attack."""
    band_peaks = [max(band) for band in zip(*energy)]
    if max(band_peaks) < 0.0003:
        return []

    release = math.exp(-hop / (rate * 0.025))
    lookback = max(1, round(0.003 * rate / hop))
    backtrack = max(1, round(0.012 * rate / hop))
    refractory = max(1, round(0.021 * rate / hop))
    loudness_window = max(1, round(0.018 * rate / hop))
    floor = [max(peak * 0.055, 0.0003) for peak in band_peaks]
    envelope = [(0.0, 0.0, 0.0)] * lookback
    novelty = []

    for i, levels in enumerate(energy):
        previous, baseline = envelope[-1], envelope[i]
        current = tuple(max(level, last * release) for level, last in zip(levels, previous))
        envelope.append(current)
        scores = [(now - old) / (noise + old) for now, old, noise in zip(current, baseline, floor)]
        band = max(range(3), key=scores.__getitem__)
        novelty.append((scores[band], band))

    # A single hit often peaks in several bands within a few milliseconds.
    # Keep the strongest candidate in each such group.
    peaks = []
    for i, (score, band) in enumerate(novelty):
        previous = novelty[i - 1][0] if i else 0.0
        following = novelty[i + 1][0] if i + 1 < len(novelty) else 0.0
        if score < 0.65 or score < previous or score <= following:
            continue
        if peaks and i - peaks[-1][0] < refractory:
            if score > peaks[-1][1]:
                peaks[-1] = (i, score, band)
        else:
            peaks.append((i, score, band))

    onsets = []
    for i, _, band in peaks:
        end = i + lookback
        start = max(0, end - backtrack)
        baseline = min(level[band] for level in envelope[start:end + 1])
        threshold = baseline + (envelope[end][band] - baseline) * 0.08
        onset = end
        while onset > start and envelope[onset - 1][band] > threshold:
            onset -= 1
        onset = max(0, onset - lookback)
        local_peak = max(math.hypot(*level) for level in energy[onset:onset + loudness_window])
        onsets.append((onset * hop, local_peak))
    return onsets


def mean_weighted(pairs):
    return sum(value * weight for value, weight in pairs) / sum(weight for _, weight in pairs)


def grid_score(onsets, rate, bpm, bars, resolution):
    # A grid with one very strong hit still needs enough occupied steps.
    scale = bpm * resolution / (240 * rate)
    strength = median(gain for _, gain in onsets)
    slots, fit = set(), []
    for frame, gain in onsets:
        phase = frame * scale
        slot = math.floor(phase + 0.5)
        slots.add(slot % (bars * resolution))
        fit.append((1 - 2 * abs(phase - slot), min(2, gain / strength)))
    return mean_weighted(fit) * min(1.0, len(slots) / (4 * bars))


def tempo_guess(frames, rate, bars, resolution, onsets, ambiguity_margin):
    bpm = 240 * bars * rate / frames
    confidence = grid_score(onsets, rate, bpm, bars, resolution)
    alternatives = []
    for other, other_bars in ((bpm / 2, max(1, bars / 2)), (bpm * 2, bars * 2)):
        if 30 <= other <= 300:
            other_score = grid_score(onsets, rate, other, other_bars, resolution)
            if other_score >= max(0.5, confidence - ambiguity_margin):
                alternatives.append(other)
    return bpm, confidence, alternatives


def fit_tempo_drift(onsets, rate, bpm, duration, grid_ticks):
    """Fit a linear BPM ramp with a fixed average BPM over the loop."""
    ticks_per_frame = PPQ * bpm / (60 * rate)
    total_ticks = duration * ticks_per_frame
    points, quarters = [], []
    reference = median(gain for _, gain in onsets)
    for frame, gain in onsets:
        phase = frame / duration
        if not 0 <= phase <= 1:
            continue
        nominal = frame * ticks_per_frame
        grid = math.floor(nominal / grid_ticks + 0.5) * grid_ticks
        point = (phase, grid - nominal, min(gain / reference, 2))
        points.append(point)
        if grid % PPQ == 0:
            quarters.append(point)
    if len(quarters) >= 6 and quarters[-1][0] - quarters[0][0] >= 0.65:
        points = quarters
    if len(points) < 6 or points[-1][0] - points[0][0] < 0.65:
        return 0.0

    # Integral of the BPM ramp gives a quadratic phase correction. Anchor the
    # correction at both ends, so held swing offsets do not change the loop length.
    samples = [(phase * (phase - 1), away, weight) for phase, away, weight in points]
    power = sum(weight * shape * shape for shape, _, weight in samples)
    bend = sum(weight * shape * away for shape, away, weight in samples) / power
    original = sum(weight * away**2 for _, away, weight in samples)
    residual = sum(weight * (away - bend * shape)**2 for shape, away, weight in samples)
    # Require a coherent improvement, so a few pushed/late accents do not get
    # mistaken for a BPM ramp.
    drift = 200 * bend / total_ticks
    if residual >= original * 0.60 or abs(bend) < 12:
        return 0.0
    return drift


def make_template(onsets, rate, bpm, bars, resolution, name, duration, drift, timing_weight):
    tick_per_frame = PPQ * bpm / (60 * rate)
    grid_ticks = PPQ * 4 // resolution
    slot_count = bars * resolution
    samples = defaultdict(list)
    reference = median(loudness for _, loudness in onsets)
    for frame, loudness in onsets:
        ticks = frame * tick_per_frame
        phase = max(0, min(1, frame / duration))
        ticks += duration * tick_per_frame * drift / 200 * phase * (phase - 1)
        nearest = math.floor(ticks / grid_ticks + 0.5)
        samples[nearest % slot_count].append((ticks - nearest * grid_ticks, loudness))

    slots = []
    for i in range(slot_count):
        observed = samples[i]
        offset, velocity = 0, 100
        if observed:
            offset = round(mean_weighted([(ticks, (strength / reference)**timing_weight)
                                          for ticks, strength in observed]))
            average = sum(loudness for _, loudness in observed) / len(observed)
            velocity = max(50, min(150, round(100 * math.sqrt(average / reference))))
        slots.append({"offset_ticks": offset, "velocity_pct": velocity})
    return {"version": 1, "name": name, "bars": bars, "resolution": resolution, "slots": slots}


def save_unique(directory, stem, output):
    directory.mkdir(parents=True, exist_ok=True)
    for i in range(1, 10000):
        suffix = "" if i == 1 else f"-{i}"
        path = directory / (stem + suffix + ".json")
        try:
            with path.open("x", encoding="utf-8") as saved:
                saved.write(output)
            return path
        except FileExistsError:
            continue
    raise ValueError("too many existing grooves with this name")


def bounded(text, low, high):
    value = float(text)
    if not low <= value <= high:
        raise argparse.ArgumentTypeError(f"use a number from {low} to {high}")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path, help="mono or stereo 4/4 drum-loop PCM WAV")
    parser.add_argument("--bpm", type=lambda s: bounded(s, 30, 300), help="source tempo, inferred when the beat is clear")
    parser.add_argument("--bars", type=int, choices=(1, 2, 4), help="length of the groove (default: 1)")
    parser.add_argument("--resolution", type=int, choices=(8, 16, 32), default=16)
    parser.add_argument("--name", help="template name (defaults to the WAV filename stem)")
    parser.add_argument("--downbeat-ms", type=float, help="downbeat in milliseconds from the file start (default: first strong hit)")
    parser.add_argument("--strong-onset", type=lambda s: bounded(s, 0.01, 1), default=0.40,
                        help="downbeat strength as a fraction of the loudest hit (default: 0.40)")
    parser.add_argument("--timing-weight", type=lambda s: bounded(s, 0, 4), default=1,
                        help="strength exponent for timing (default: 1; 0 weights hits equally)")
    parser.add_argument("--min-confidence", type=lambda s: bounded(s, 0, 1), default=0.60)
    parser.add_argument("--ambiguity-margin", type=lambda s: bounded(s, 0, 1), default=0.07)
    parser.add_argument("--drift-warning-pct", type=lambda s: bounded(s, 0, 12), default=1)
    parser.add_argument("--no-drift-fit", action="store_true", help="use a constant tempo across the loop")
    destination = parser.add_mutually_exclusive_group()
    destination.add_argument("-o", "--output", type=Path, help="groove JSON path (defaults to stdout)")
    destination.add_argument("--output-dir", type=Path, help="save as a new, uniquely named JSON in this folder")
    parser.add_argument("--inspect", action="store_true", help="print BPM, bars, confidence and guidance as tab-separated fields")
    args = parser.parse_args()

    try:
        if args.output and args.output.resolve() == args.wav.resolve():
            raise ValueError("choose an output path different from the input WAV")
        name = args.wav.stem if args.name is None else args.name
        if not name or any(char in name for char in "\r\n\t"):
            raise ValueError("use a nonempty, single-line groove name")

        rate, frames, hop, energy = analyse_wav(args.wav)
        onsets = detect_onsets(energy, rate, hop)
        if not onsets:
            raise ValueError("no percussive onsets detected")

        if args.downbeat_ms is None:
            strong = max(gain for _, gain in onsets) * args.strong_onset
            origin = next(frame for frame, gain in onsets if gain >= strong)
            if origin <= hop:
                origin = 0
        else:
            if not math.isfinite(args.downbeat_ms) or not 0 <= args.downbeat_ms < frames * 1000 / rate:
                raise ValueError("--downbeat-ms must be inside the WAV")
            origin = round(args.downbeat_ms * rate / 1000)
        duration = max(1, frames - origin)
        onsets = [(frame - origin, gain) for frame, gain in onsets]
        bars = args.bars or 1
        if args.bpm is None or args.inspect:
            guesses = []
            for candidate in ((1, 2, 4) if args.inspect and args.bars is None else (bars,)):
                guess, confidence, alternatives = tempo_guess(duration, rate, candidate, args.resolution, onsets,
                                                               args.ambiguity_margin)
                if 30 <= guess <= 300:
                    # Prefer a useful starting point for the dialogue when the
                    # same WAV is equally plausible at several bar counts.
                    preference = confidence - 0.16 * abs(math.log2(guess / 115))
                    guesses.append((preference, candidate, guess, confidence, alternatives))
            if not guesses:
                raise ValueError("loop duration and bar count imply a tempo outside 30–300 BPM. Enter an explicit BPM with --bpm and check the trim.")
            _, bars, guess, confidence, alternatives = max(guesses)
            rating = "high" if confidence >= 0.8 else "medium" if confidence >= args.min_confidence else "low"
            summary = f"Estimated BPM {guess:.3f}, {rating} confidence ({confidence:.0%} grid-fit score)"
            if confidence < args.min_confidence:
                guidance = f"Confidence is below {args.min_confidence:.0%}. Enter an explicit BPM (--bpm)."
            elif alternatives:
                tempos = ", ".join(f"{other:.1f}" for other in alternatives)
                guidance = f"Half/double tempo is ambiguous ({tempos} BPM also fits). Enter an explicit BPM (--bpm)."
            else:
                guidance = "Confirm the tempo and bars for this loop."
            if args.inspect:
                print(f"{guess:.3f}\t{bars}\t{confidence:.3f}\t{guidance.replace(' (--bpm)', '')}")
                return
            print(summary, file=sys.stderr)
            if confidence < args.min_confidence or alternatives:
                raise ValueError(guidance)
            bpm = guess
        else:
            bpm = args.bpm

        cycle_frames = rate * 240 * bars / bpm
        cycles = max(1, round(duration / cycle_frames))
        if args.bpm is not None:
            tolerance = max(cycle_frames / (2 * bars * args.resolution), cycle_frames * cycles * 0.02)
            if abs(duration - cycles * cycle_frames) > tolerance:
                raise ValueError("WAV duration does not match a whole groove cycle at this BPM; check the loop trim and --bars")

        fit_frames = cycles * cycle_frames
        drift = 0.0 if args.no_drift_fit else fit_tempo_drift(onsets, rate, bpm, fit_frames, 3840 // args.resolution)
        if abs(drift) > args.drift_warning_pct:
            print(f"Warning: fitted tempo drift is {drift:+.2f}% across the loop", file=sys.stderr)
        data = make_template(onsets, rate, bpm, bars, args.resolution, name, fit_frames, drift, args.timing_weight)
        print(f"Detected {len(onsets)} onsets at {bpm:.3f} BPM", file=sys.stderr)
        output = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
        if args.output:
            args.output.write_text(output, encoding="utf-8")
        elif args.output_dir:
            print(save_unique(args.output_dir, args.wav.stem, output))
        else:
            sys.stdout.write(output)
    except (OSError, ValueError, wave.Error, EOFError) as exc:
        parser.exit(1, f"groove-extract: {exc}\n")


if __name__ == "__main__":
    main()
