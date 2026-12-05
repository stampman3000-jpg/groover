#!/usr/bin/env python3
"""Extract a repeating tick and velocity template from a downbeat-trimmed WAV."""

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


def bpm_from_loop(frames, rate, bars, resolution, onsets):
    bpm = 60 * bars * 4 * rate / frames
    if not 30 <= bpm <= 300:
        raise ValueError("loop duration and bar count imply a tempo outside 30–300 BPM; specify --bpm and check the trim")
    step_frames = frames / (bars * resolution)
    phase = [frame / step_frames for frame, _ in onsets]
    slots = [math.floor(value + 0.5) for value in phase]
    fit = sum(1 - 2 * abs(value - slot) for value, slot in zip(phase, slots)) / len(slots)
    coverage = min(1.0, len({slot % (bars * resolution) for slot in slots}) / (4 * bars))
    return bpm, max(0.0, fit * coverage)


def make_template(onsets, rate, bpm, bars, resolution, name):
    tick_per_frame = PPQ * bpm / (60 * rate)
    grid_ticks = PPQ * 4 // resolution
    slot_count = bars * resolution
    samples = defaultdict(list)
    reference = median(loudness for _, loudness in onsets)
    for frame, loudness in onsets:
        ticks = frame * tick_per_frame
        nearest = math.floor(ticks / grid_ticks + 0.5)
        samples[nearest % slot_count].append((ticks - nearest * grid_ticks, loudness))

    slots = []
    for i in range(slot_count):
        observed = samples[i]
        offset, velocity = 0, 100
        if observed:
            offset = round(sum(ticks for ticks, _ in observed) / len(observed))
            average = sum(loudness for _, loudness in observed) / len(observed)
            velocity = max(50, min(150, round(100 * math.sqrt(average / reference))))
        slots.append({"offset_ticks": offset, "velocity_pct": velocity})
    return {"version": 1, "name": name, "bars": bars, "resolution": resolution, "slots": slots}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path, help="PCM loop trimmed to a 4/4 downbeat")
    parser.add_argument("--bpm", type=float, help="source tempo, inferred from the loop duration if omitted")
    parser.add_argument("--bars", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--resolution", type=int, choices=(8, 16, 32), default=16)
    parser.add_argument("--name", help="template name (defaults to the WAV filename stem)")
    parser.add_argument("-o", "--output", type=Path, help="groove JSON path (defaults to stdout)")
    args = parser.parse_args()

    try:
        if args.bpm is not None and not 30 <= args.bpm <= 300:
            raise ValueError("--bpm must be between 30 and 300")
        if args.output and args.output.resolve() == args.wav.resolve():
            raise ValueError("choose an output path different from the input WAV")
        name = args.wav.stem if args.name is None else args.name
        if not name or any(char in name for char in "\r\n\t"):
            raise ValueError("use a nonempty, single-line groove name")

        rate, frames, hop, energy = analyse_wav(args.wav)
        onsets = detect_onsets(energy, rate, hop)
        if not onsets:
            raise ValueError("no percussive onsets detected")

        bpm = args.bpm
        if bpm is None:
            bpm, confidence = bpm_from_loop(frames, rate, args.bars, args.resolution, onsets)
            rating = "high" if confidence >= 0.8 else "medium" if confidence >= 0.55 else "low"
            print(f"Estimated BPM {bpm:.3f}, {rating} confidence ({confidence:.0%} grid-fit score)", file=sys.stderr)
        else:
            cycle_frames = rate * 240 * args.bars / bpm
            cycles = max(1, round(frames / cycle_frames))
            if abs(frames - cycles * cycle_frames) > cycle_frames / (2 * args.bars * args.resolution):
                raise ValueError("WAV duration does not match a whole groove cycle at this BPM; check the loop trim and --bars")

        data = make_template(onsets, rate, bpm, args.bars, args.resolution, name)
        print(f"Detected {len(onsets)} onsets at {bpm:.3f} BPM", file=sys.stderr)
        output = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
        if args.output:
            args.output.write_text(output, encoding="utf-8")
        else:
            sys.stdout.write(output)
    except (OSError, ValueError, wave.Error, EOFError) as exc:
        parser.exit(1, f"groove-extract: {exc}\n")


if __name__ == "__main__":
    main()
