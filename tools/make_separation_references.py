"""Builds the PyTorch reference outputs the C++ separation tests compare against.

Uses the tiny random-weight HTDemucs from export_htdemucs_onnx.py --tiny (same
seed as Tests/data/htdemucs_tiny_random.onnx) on a deterministic 20 s signal, and
saves every 50th sample of the 4 stems ([4 sources][2 ch][17640] float32) for:

  tiny_reference_every50.f32         Standard: overlap 0.25, no shifts
  tiny_reference_quick_every50.f32   Quick:    overlap 0.10
  tiny_reference_high_every50.f32    High:     overlap 0.25, 2 shifts at Q Stem's
                                               fixed offsets (Demucs uses random ones)

Run from the repo root:  python tools/make_separation_references.py
Needs: torch, demucs (4.1.0), numpy (see tools/model-requirements.txt).
"""
import os, sys
import numpy as np, torch, torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import export_htdemucs_onnx as ex
from demucs.apply import apply_model, TensorChunk

OUT = os.path.join(HERE, '..', 'Tests', 'data')
SR, L = 44100, 882000

t = np.arange(L) / SR
gate = ((t % 0.5) < 0.1).astype(np.float64)
ch0 = 0.4*np.sin(2*np.pi*110*t) + 0.2*np.sin(2*np.pi*523.25*t) + 0.1*np.sin(2*np.pi*3000*t)*gate
ch1 = 0.4*np.sin(2*np.pi*110*t+0.5) + 0.2*np.sin(2*np.pi*659.25*t) + 0.1*np.sin(2*np.pi*3000*t+1.0)*gate
wav = torch.from_numpy(np.stack([ch0, ch1]).astype(np.float32))
ref = wav.mean(0); mean = ref.mean(); std = ref.std() + 1e-8
mix = ((wav - mean) / std)[None]

model = ex.load_model(True)

def shifted(overlap, shifts):
    max_shift = int(0.5 * SR)
    padded = F.pad(mix, (max_shift, max_shift))
    total = 0
    for k in range(shifts):
        offset = max_shift * (2*k + 1) // (2*shifts)   # same as StemSeparator.cpp
        chunk = TensorChunk(padded, offset, L + max_shift - offset)
        res = apply_model(model, chunk, shifts=0, split=True, overlap=overlap, progress=False)
        total = total + res[..., max_shift - offset:]
    return total / shifts

with torch.no_grad():
    outputs = {
        '':        apply_model(model, mix, shifts=0, split=True, overlap=0.25, progress=False),
        '_quick':  apply_model(model, mix, shifts=0, split=True, overlap=0.10, progress=False),
        '_high':   shifted(0.25, 2),
    }

for suffix, out in outputs.items():
    o = (out * std + mean)[0].numpy()
    assert o.shape == (4, 2, L), o.shape
    path = os.path.join(OUT, f'tiny_reference{suffix}_every50.f32')
    o[:, :, ::50].astype(np.float32).tofile(path)
    print(path, 'rms per source', np.sqrt((o**2).mean(axis=(1, 2))))
