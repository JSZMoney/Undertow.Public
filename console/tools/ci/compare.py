"""Compares the C++ stems with the PyTorch reference. Prints GitHub annotations and fails if
any stem differs by more than a numerical-noise level."""
import os
import sys
import numpy as np
import soundfile as sf

ref_dir, ours_dir = sys.argv[1], sys.argv[2]
threshold_db = float(sys.argv[3]) if len(sys.argv) > 3 else 40.0
worst = 1e9
for name in ("drums", "bass", "other", "vocals"):
    a, _ = sf.read(os.path.join(ref_dir, f"{name}.wav"), dtype="float64", always_2d=True)
    b, _ = sf.read(os.path.join(ours_dir, f"{name}.wav"), dtype="float64", always_2d=True)
    if a.shape != b.shape:
        print(f"::error::{name}: length/shape differs: reference {a.shape}, C++ {b.shape}")
        sys.exit(1)
    err = np.sum((a - b) ** 2)
    snr = 10 * np.log10(np.sum(a ** 2) / max(err, 1e-30))
    worst = min(worst, snr)
    print(f"::notice::{name}: C++ vs PyTorch SNR {snr:.1f} dB, max abs diff {np.max(np.abs(a - b)):.2e}, "
          f"reference RMS {np.sqrt(np.mean(a ** 2)):.4f}")
if worst < threshold_db:
    print(f"::error::C++ separation differs from PyTorch demucs (worst SNR {worst:.1f} dB < {threshold_db} dB)")
    sys.exit(1)
print(f"::notice::C++ separation matches PyTorch demucs (worst SNR {worst:.1f} dB)")
