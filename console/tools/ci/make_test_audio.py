"""Writes a deterministic 30 s stereo 44.1 kHz test mix (drums, bass, chords, a voice-like
lead) for checking the C++ stem separation against PyTorch demucs. It doesn't need to sound
good: both implementations get exactly the same input."""
import sys
import numpy as np
import soundfile as sf

sr, secs = 44100, 30.0
n = int(sr * secs)
t = np.arange(n) / sr
rng = np.random.default_rng(1234)
beat = 60.0 / 120.0

def env(times, decay):
    e = np.zeros(n)
    for start in times:
        i = int(start * sr)
        if i >= n:
            continue
        k = np.arange(n - i) / sr
        e[i:] += np.exp(-k / decay)
    return e

kick_times = np.arange(0, secs, beat)
kick = np.sin(2 * np.pi * (50 + 80 * np.exp(-((t % beat) / 0.03))) * (t % beat)) * env(kick_times, 0.12)
hat = rng.standard_normal(n) * env(np.arange(beat / 2, secs, beat), 0.03) * 0.3
snare = rng.standard_normal(n) * env(np.arange(beat, secs, 2 * beat), 0.08) * 0.5

bass_notes = [55.0, 55.0, 73.4, 65.4]
f_bass = np.array([bass_notes[int(x / (2 * beat)) % 4] for x in t])
bass = 0.5 * np.sign(np.sin(2 * np.pi * np.cumsum(f_bass) / sr)) * 0.6

chord = sum(np.sin(2 * np.pi * f * t) for f in (220.0, 277.2, 329.6)) * 0.12
vib = 1 + 0.01 * np.sin(2 * np.pi * 5.5 * t)
f_voice = np.array([[392.0, 440.0, 349.2, 329.6][int(x / (4 * beat)) % 4] for x in t]) * vib
phase = 2 * np.pi * np.cumsum(f_voice) / sr
voice = sum(np.sin(k * phase) / k for k in range(1, 8)) * 0.15 * (0.6 + 0.4 * np.sin(2 * np.pi * 0.25 * t) ** 2)

left = kick + 0.8 * hat + snare + bass + 1.2 * chord + voice
right = kick + 1.2 * hat + snare + bass + 0.8 * chord + voice
mix = np.stack([left, right], axis=1)
mix = 0.8 * mix / np.max(np.abs(mix))
sf.write(sys.argv[1], mix.astype(np.float32), sr, subtype="FLOAT")
print(f"wrote {sys.argv[1]}: {secs} s")
