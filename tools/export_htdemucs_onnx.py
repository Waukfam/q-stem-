"""Export Demucs HTDemucs to ONNX for Q Stem.

    python3 tools/export_htdemucs_onnx.py --out htdemucs.onnx            # real pretrained weights
    python3 tools/export_htdemucs_onnx.py --out tiny.onnx --tiny         # small random model (tests)
    python3 tools/export_htdemucs_onnx.py --out htdemucs_ft_vocals.onnx --name htdemucs_ft --source vocals
        # one of the four fine-tuned specialists (each is trusted for one source only)

The STFT and inverse STFT are taken out of the network: ONNX can't express
them portably, and Q Stem's C++ (Source/Separation/DemucsSpectrogram.cpp)
does them instead, exactly as Demucs does. The exported "core" takes

    mix  [1, 2, T]          stereo segment, T = segment samples (343980 at 44.1 kHz)
    mag  [1, 4, 2048, F]    STFT of mix as (L re, L im, R re, R im), F = ceil(T / 1024)

and returns

    spec_out [1, S, 4, 2048, F]   per-source spectrogram (same channel layout)
    time_out [1, S, 2, T]         per-source time-branch waveform

A source = time_out + istft(spec_out). The script verifies that the ONNX model
plus a NumPy STFT/iSTFT (mirroring the C++) reproduces the PyTorch model, and
writes metadata the app reads (sources, sample rate, segment length).

Requires: torch, demucs (pip), onnx, onnxruntime, numpy.
"""
import argparse
import math
import sys

import numpy as np
import torch

NFFT, HOP = 4096, 1024
SOURCES = ['drums', 'bass', 'other', 'vocals']


# --------------------------------------------------------------------------
# NumPy STFT / iSTFT, identical in behaviour to Demucs (and Q Stem's C++)
# --------------------------------------------------------------------------
def hann(n):
    return 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)   # periodic, like torch.hann_window


def reflect_pad(x, left, right):
    return np.pad(x, (left, right), mode='reflect')


def demucs_stft(x):
    """x: [T] -> complex [2048, ceil(T/1024)], as HTDemucs._spec."""
    length = len(x)
    le = int(math.ceil(length / HOP))
    pad = HOP // 2 * 3
    x = reflect_pad(x, pad, pad + le * HOP - length)
    x = reflect_pad(x, NFFT // 2, NFFT // 2)                      # torch.stft center=True
    win = hann(NFFT)
    frames = 1 + (len(x) - NFFT) // HOP
    out = np.empty((NFFT // 2 + 1, frames), dtype=np.complex128)
    for f in range(frames):
        out[:, f] = np.fft.rfft(x[f * HOP: f * HOP + NFFT] * win) / math.sqrt(NFFT)   # normalized=True
    out = out[:-1, :]                                             # drop Nyquist bin
    assert out.shape[1] == le + 4
    return out[:, 2: 2 + le]


def demucs_istft(z, length):
    """z: complex [2048, le] -> [length], as HTDemucs._ispec."""
    z = np.concatenate([z, np.zeros((1, z.shape[1]))], 0)         # add Nyquist bin back
    z = np.pad(z, ((0, 0), (2, 2)))                               # 2 frames each side
    pad = HOP // 2 * 3
    le = HOP * int(math.ceil(length / HOP)) + 2 * pad
    frames = z.shape[1]
    win = hann(NFFT)
    total = NFFT + HOP * (frames - 1)
    y = np.zeros(total)
    env = np.zeros(total)
    for f in range(frames):
        frame = np.fft.irfft(z[:, f], NFFT) * math.sqrt(NFFT)    # normalized=True
        y[f * HOP: f * HOP + NFFT] += frame * win
        env[f * HOP: f * HOP + NFFT] += win * win
    y = y[NFFT // 2:]                                             # center=True
    env = env[NFFT // 2:]
    y = y[:le] / np.where(env[:le] > 1e-11, env[:le], 1.0)
    return y[pad: pad + length]


# --------------------------------------------------------------------------
class Core(torch.nn.Module):
    """HTDemucs.forward without _spec / _mask / _ispec (demucs 4.x)."""

    def __init__(self, model):
        super().__init__()
        self.m = model

    def forward(self, mix, mag):
        m = self.m
        x = mag
        B, C, Fq, T = x.shape
        mean = x.mean(dim=(1, 2, 3), keepdim=True)
        std = x.std(dim=(1, 2, 3), keepdim=True)
        x = (x - mean) / (1e-5 + std)

        xt = mix
        meant = xt.mean(dim=(1, 2), keepdim=True)
        stdt = xt.std(dim=(1, 2), keepdim=True)
        xt = (xt - meant) / (1e-5 + stdt)

        saved, saved_t, lengths, lengths_t = [], [], [], []
        for idx, encode in enumerate(m.encoder):
            lengths.append(x.shape[-1])
            inject = None
            if idx < len(m.tencoder):
                lengths_t.append(xt.shape[-1])
                tenc = m.tencoder[idx]
                xt = tenc(xt)
                if not tenc.empty:
                    saved_t.append(xt)
                else:
                    inject = xt
            x = encode(x, inject)
            if idx == 0 and m.freq_emb is not None:
                frs = torch.arange(x.shape[-2], device=x.device)
                emb = m.freq_emb(frs).t()[None, :, :, None].expand_as(x)
                x = x + m.freq_emb_scale * emb
            saved.append(x)

        if m.crosstransformer:
            if m.bottom_channels:
                b, c, f, t = x.shape
                x = x.reshape(b, c, f * t)
                x = m.channel_upsampler(x)
                x = x.reshape(b, -1, f, t)
                xt = m.channel_upsampler_t(xt)
            x, xt = m.crosstransformer(x, xt)
            if m.bottom_channels:
                b, c, f, t = x.shape
                x = x.reshape(b, c, f * t)
                x = m.channel_downsampler(x)
                x = x.reshape(b, -1, f, t)
                xt = m.channel_downsampler_t(xt)

        for idx, decode in enumerate(m.decoder):
            skip = saved.pop(-1)
            x, pre = decode(x, skip, lengths.pop(-1))
            offset = m.depth - len(m.tdecoder)
            if idx >= offset:
                tdec = m.tdecoder[idx - offset]
                length_t = lengths_t.pop(-1)
                if tdec.empty:
                    pre = pre[:, :, 0]
                    xt, _ = tdec(pre, None, length_t)
                else:
                    skip = saved_t.pop(-1)
                    xt, _ = tdec(xt, skip, length_t)

        S = len(m.sources)
        x = x.view(B, S, -1, Fq, T)
        x = x * std[:, None] + mean[:, None]
        xt = xt.view(B, S, -1, mix.shape[-1])
        xt = xt * stdt[:, None] + meant[:, None]
        return x, xt


def load_model(tiny, name='htdemucs', source=None):
    """Returns (model, only_source). only_source is set for a bag of specialists
    (htdemucs_ft): the bag's weights say each model is used for one source only."""
    if tiny:
        from demucs.htdemucs import HTDemucs
        from fractions import Fraction
        torch.manual_seed(0)
        model = HTDemucs(sources=SOURCES, channels=8, t_layers=1, t_heads=2, dconv_comp=4,
                         segment=Fraction(39, 5), samplerate=44100)
        # Random weights give near-silent output; scale the last layers up so
        # the test has real signal to compare.
        return model.eval(), None
    from demucs.pretrained import get_model
    bag = get_model(name)
    if len(bag.models) == 1:
        return bag.models[0].eval(), None
    if source is None:
        raise SystemExit(f'{name} is a bag of {len(bag.models)} models: pass --source')
    weights = [list(map(float, w)) for w in bag.weights]
    sources = list(bag.sources)
    print('bag weights', weights, 'sources', sources)
    target = sources.index(source)
    chosen = [i for i, w in enumerate(weights) if w[target] > 0]
    if len(chosen) != 1 or any(v != 0 for j, v in enumerate(weights[chosen[0]]) if j != target):
        raise SystemExit(f'{name}: expected exactly one specialist for {source}, weights {weights}')
    model = bag.models[chosen[0]]
    if list(model.sources) != sources:
        raise SystemExit('specialist source order differs from the bag')
    return model.eval(), source


def mag_from_mix(mix):
    """mix [2, T] -> model input [1, 4, 2048, F] (L re, L im, R re, R im)."""
    chans = []
    for ch in range(2):
        z = demucs_stft(mix[ch])
        chans += [z.real, z.imag]
    return np.stack(chans)[None].astype(np.float32)


def sources_from_outputs(spec, time_out, length):
    """spec [1,S,4,F,T], time_out [1,S,2,T] -> [S, 2, length]."""
    S = spec.shape[1]
    out = np.zeros((S, 2, length))
    for s in range(S):
        for ch in range(2):
            z = spec[0, s, 2 * ch].astype(np.float64) + 1j * spec[0, s, 2 * ch + 1].astype(np.float64)
            out[s, ch] = demucs_istft(z, length) + time_out[0, s, ch]
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', required=True)
    parser.add_argument('--tiny', action='store_true')
    parser.add_argument('--name', default='htdemucs', help='Demucs pretrained name (htdemucs, htdemucs_ft)')
    parser.add_argument('--source', help='for a bag of specialists: the source this model is used for')
    parser.add_argument('--reference', help='also save a test reference .npz (input mix + model sources)')
    args = parser.parse_args()

    model, only_source = load_model(args.tiny, args.name, args.source)
    segment = int(float(model.segment) * model.samplerate)
    frames = int(math.ceil(segment / HOP))
    print(f'segment {segment} samples, {frames} frames, sources {model.sources}')

    rng = np.random.default_rng(1)
    t = np.arange(segment) / 44100
    mix = (0.3 * np.sin(2 * np.pi * 110 * t)[None] + 0.1 * rng.standard_normal((2, segment))).astype(np.float32)
    mag = mag_from_mix(mix)

    core = Core(model).eval()
    with torch.no_grad():
        reference = model(torch.from_numpy(mix)[None]).numpy()[0]          # full PyTorch model
        spec_t, time_t = core(torch.from_numpy(mix)[None], torch.from_numpy(mag))

    export_kwargs = dict(input_names=['mix', 'mag'], output_names=['spec_out', 'time_out'], opset_version=17)
    try:
        torch.onnx.export(core, (torch.from_numpy(mix)[None], torch.from_numpy(mag)), args.out, dynamo=False, **export_kwargs)
    except TypeError:
        torch.onnx.export(core, (torch.from_numpy(mix)[None], torch.from_numpy(mag)), args.out, **export_kwargs)

    import onnx
    proto = onnx.load(args.out)
    for key, value in {'qstem.sources': ','.join(model.sources), 'qstem.samplerate': str(model.samplerate),
                       'qstem.segment_samples': str(segment),
                       'qstem.model': 'htdemucs-tiny-random' if args.tiny else args.name,
                       'qstem.only_source': only_source or ''}.items():
        entry = proto.metadata_props.add()
        entry.key, entry.value = key, value
    onnx.save(proto, args.out)

    import onnxruntime as ort
    session = ort.InferenceSession(args.out, providers=['CPUExecutionProvider'])
    spec, time_out = session.run(None, {'mix': mix[None], 'mag': mag})
    rebuilt = sources_from_outputs(spec, time_out, segment)

    def rel_err(a, b):
        return float(np.abs(a - b).max() / (np.abs(b).max() + 1e-12))

    print(f'core (torch) vs ONNX spec max rel err: {rel_err(spec, spec_t.numpy()):.2e}')
    err = rel_err(rebuilt, reference)
    print(f'ONNX + NumPy STFT vs full PyTorch model, max rel err: {err:.2e}')
    if err > 1e-3:
        print('MISMATCH', file=sys.stderr)
        sys.exit(1)

    if args.reference:
        np.savez_compressed(args.reference, mix=mix, sources=reference.astype(np.float32))
    print('OK', args.out)


if __name__ == '__main__':
    main()
