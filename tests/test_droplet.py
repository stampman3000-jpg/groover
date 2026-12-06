"""Run the native application's extraction path with a scratch destination."""

from array import array
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import wave


app = Path(sys.argv[1]).resolve()
binary = app / "Contents" / "MacOS" / "GrooverExtract"

with tempfile.TemporaryDirectory() as scratch:
    root = Path(scratch)
    wav = root / "Johnny's sample loop.wav"
    rate = 16000
    samples = array("h", [0]) * (2 * rate)
    for hit in (0, 2000, 4050, 6000, 8000, 10075, 12000, 13950, 16000, 18030, 20000, 22015, 24000, 26000, 27970, 29930):
        for i in range(28):
            samples[hit + i] = int(26000 * (-1)**i * (1 - i / 28))
    with wave.open(str(wav), "wb") as audio:
        audio.setparams((1, 2, rate, len(samples), "NONE", "not compressed"))
        audio.writeframes(samples.tobytes())

    target = root / "MPC Grooves"
    args = [binary, "--test", wav, "120", "1", target]
    for suffix in ("", "-2"):
        run = subprocess.run(args, text=True, capture_output=True, timeout=30)
        assert run.returncode == 0, run.stderr
        assert "Detected 16 onsets" in run.stdout, run.stdout
        assert run.stdout.splitlines()[0].split() == ["120.000", "1"], run.stdout
        data = json.loads((target / (wav.stem + suffix + ".json")).read_text())
        assert (data["bars"], data["resolution"], data["name"]) == (1, 16, wav.stem)

print("Groover Extract droplet: WAV inspection, extraction and unique JSON paths passed")
