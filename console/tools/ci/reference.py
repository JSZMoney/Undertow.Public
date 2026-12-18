"""Separates a WAV with the official demucs package (htdemucs), the way demucs' own CLI does
but with shifts=0 so it's deterministic. Writes outdir/<source>.wav as 32-bit float."""
import os
import sys
import numpy as np
import soundfile as sf
import torch
from demucs.apply import apply_model
from demucs.pretrained import get_model

wav, sr = sf.read(sys.argv[1], dtype="float32", always_2d=True)
assert sr == 44100
wav = torch.from_numpy(wav.T.copy())
model = get_model("htdemucs")
model.eval()

ref = wav.mean(0)
mix = (wav - ref.mean()) / ref.std()
with torch.no_grad():
    sources = apply_model(model, mix[None], shifts=0, split=True, overlap=0.25)[0]
sources = sources * ref.std() + ref.mean()

os.makedirs(sys.argv[2], exist_ok=True)
for name, src in zip(model.sources, sources):
    sf.write(os.path.join(sys.argv[2], f"{name}.wav"), src.numpy().T, sr, subtype="FLOAT")
print("reference sources:", model.sources)
