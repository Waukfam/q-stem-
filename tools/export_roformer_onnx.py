"""Export the Mel-Band RoFormer vocal model (Kimberley Jensen) to ONNX for Q Stem's "Best" quality.

    python3 tools/export_roformer_onnx.py --kim-dir Mel-Band-Roformer-Vocal-Model \
        --ckpt MelBandRoformer.ckpt --out model/melband_roformer_vocals.onnx
    python3 tools/export_roformer_onnx.py --kim-dir ... --tiny --out Tests/data/roformer_tiny_random.onnx \
        --reference Tests/data/roformer_tiny_reference_every50.f32      # small random model for the C++ tests

Model code: github.com/KimberleyJensen/Mel-Band-Roformer-Vocal-Model (cloned by CI at a
fixed commit). Weights: huggingface.co/KimberleyJSN/melbandroformer (MelBandRoformer.ckpt).

Like the Demucs export, the STFT / inverse STFT stay outside the network and Q Stem's C++
(Source/Separation/RoformerSeparator.cpp) does them. The exported "core" is the part in between, written as 14 small ONNX files ("pieces":
band split, each layer's two transformers, mask estimator; see Piece) that Q Stem runs one
after another with rests in between, so the graphics card never works long without a break:

    bands [1, T, D]   the chunk's STFT values picked out for the 60 overlapping mel bands,
                      (re, im) interleaved; D = 2 * len(freq_indices)
 -> masks [1, T, D]   the estimated complex mask for each of those values

T = 801 frames for the 8 s chunk (352800 samples, hop 441). The C++ then averages the
masks where bands overlap, multiplies the STFT and runs the inverse STFT, exactly as
MelBandRoformer.forward does. freq_indices and the STFT settings go in the model's
metadata.

Both transformers run a group of sequences at a time (--groups), so the 801 x 801
attention maps of all 60 bands, and the 48,000-row tensors of the frequency transformer,
aren't in (video) memory at once. Same numbers, a fraction of the memory.

By default weights are stored as float16 and turned back into float32 when the model
loads (half the download). The shipped model uses --fp32: with the real weights,
float16 storage was only ~52 dB below the vocals, so Q Stem keeps full precision.
(The tiny test model keeps float16, which also tests that path.)

The script checks that ONNX + a NumPy STFT/iSTFT (mirroring the C++) reproduces the
PyTorch model, and with --reference also runs Kim's own chunking (demix_track) on a
deterministic 20 s signal and saves every 50th sample of the vocals for the C++ test.
"""
import argparse
import gc
import math
import os
import resource
import sys

import numpy as np
import torch

CHUNK = 352800
NFFT, HOP = 2048, 441

KIM_CONFIG = dict(dim=384, depth=6, stereo=True, num_stems=1, time_transformer_depth=1, freq_transformer_depth=1,
                  num_bands=60, dim_head=64, heads=8, attn_dropout=0.0, ff_dropout=0.0, flash_attn=False,
                  dim_freqs_in=1025, sample_rate=44100, stft_n_fft=NFFT, stft_hop_length=HOP, stft_win_length=NFFT,
                  stft_normalized=False, mask_estimator_depth=2)
TINY_CONFIG = dict(KIM_CONFIG, dim=16, depth=1, dim_head=8, heads=2)


# --------------------------------------------------------------------------
# NumPy STFT / iSTFT, identical in behaviour to torch.stft/istft as the model
# uses them (center=True, reflect padding, periodic Hann, not normalised), and
# to Q Stem's C++.
# --------------------------------------------------------------------------
def hann(n):
    return 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)


def stft(x):
    """x [N] -> complex [1025, 1 + N // HOP]."""
    x = np.pad(x.astype(np.float64), (NFFT // 2, NFFT // 2), mode='reflect')
    win = hann(NFFT)
    frames = 1 + (len(x) - NFFT) // HOP
    out = np.empty((NFFT // 2 + 1, frames), dtype=np.complex128)
    for f in range(frames):
        out[:, f] = np.fft.rfft(x[f * HOP: f * HOP + NFFT] * win)
    return out


def istft(z):
    """complex [1025, F] -> [HOP * (F - 1)] (torch.istft with length=None)."""
    frames = z.shape[1]
    win = hann(NFFT)
    full = HOP * (frames - 1) + NFFT
    y = np.zeros(full)
    wsum = np.zeros(full)
    for f in range(frames):
        y[f * HOP: f * HOP + NFFT] += np.fft.irfft(z[:, f], NFFT) * win
        wsum[f * HOP: f * HOP + NFFT] += win * win
    y = y[NFFT // 2: NFFT // 2 + HOP * (frames - 1)]
    wsum = wsum[NFFT // 2: NFFT // 2 + HOP * (frames - 1)]
    return y / np.where(wsum > 1e-11, wsum, 1.0)


def bands_from_chunk(chunk, freq_indices):
    """chunk [2, CHUNK] -> (bands [1, T, D] float32, stft [2050, T] complex), stft rows = f * 2 + channel."""
    spec = np.stack([stft(chunk[0]), stft(chunk[1])], axis=1).reshape(-1, CHUNK // HOP + 1)   # (f s) t
    picked = spec[freq_indices]                      # [n, T]
    bands = np.stack([picked.real, picked.imag], axis=-1)   # [n, T, 2]
    bands = bands.transpose(1, 0, 2).reshape(1, picked.shape[1], -1)
    return bands.astype(np.float32), spec


def vocals_from_masks(masks, spec, freq_indices):
    """masks [1, T, D] -> vocals [2, CHUNK]: average overlapping band masks, apply, inverse STFT."""
    T = spec.shape[1]
    m = masks[0].reshape(T, -1, 2).astype(np.float64)
    m = (m[..., 0] + 1j * m[..., 1]).T              # [n, T]
    summed = np.zeros_like(spec)
    counts = np.zeros(spec.shape[0])
    np.add.at(summed, freq_indices, m)
    np.add.at(counts, freq_indices, 1)
    out = spec * summed / np.maximum(counts, 1)[:, None]
    out = out.reshape(-1, 2, T)
    return np.stack([istft(out[:, 0]), istft(out[:, 1])])


# --------------------------------------------------------------------------
def lean_attend(self, q, k, v):
    """Attend.forward without flash: scale q first (same maths), so each attention map
    needs two buffers instead of three."""
    q = q * (q.shape[-1] ** -0.5)
    return torch.matmul(torch.matmul(q, k.transpose(-1, -2)).softmax(dim=-1), v)


def grouped(transformer, x, groups):
    """transformer over the sequences of x (dim 0) a group at a time, groups chained."""
    zero = torch.zeros(1)
    outs = []
    for part in torch.chunk(x, groups, dim=0):
        if outs:
            previous = outs[-1][:1, :1, :1]
            part = part + torch.where(previous == previous, zero, zero)   # always 0, even for NaN
        outs.append(transformer(part))
    return torch.cat(outs, dim=0)


class Core(torch.nn.Module):
    """MelBandRoformer between its STFT and iSTFT: band split, axial transformers, mask estimator.

    Memory: both transformers run on groups of their sequences (bands for the one over time,
    frames for the one over bands), and each group waits for the previous one (a data
    dependency that adds zero), because ONNX Runtime would otherwise run the groups side by
    side and hold all their large intermediate tensors at once."""

    def __init__(self, model, groups):
        super().__init__()
        import types
        self.model = model
        self.groups = groups
        for module in model.modules():
            if type(module).__name__ == 'Attend':
                module.forward = types.MethodType(lean_attend, module)

    def grouped(self, transformer, x):
        return grouped(transformer, x, self.groups)

    def forward(self, bands):
        from einops import rearrange
        x = self.model.band_split(bands)                         # [1, T, 60, dim]
        for time_transformer, freq_transformer in self.model.layers:
            x = rearrange(x, 'b t f d -> (b f) t d')             # one sequence over time per band
            x = self.grouped(time_transformer, x)
            x = rearrange(x, '(b f) t d -> b t f d', b=1)
            t = x.shape[1]
            x = rearrange(x, 'b t f d -> (b t) f d')             # one sequence over bands per frame
            x = self.grouped(freq_transformer, x)
            x = rearrange(x, '(b t) f d -> b t f d', t=t)
        return self.model.mask_estimators[0](x)                 # [1, T, D]


class Piece(torch.nn.Module):
    """One short GPU job of the core, so the graphics card works in short bursts with rests
    between them (Darel's PC loses power when the whole 8 s chunk runs in one go, even with
    the card's power limit lowered):

        'split'  bands [1, T, D] -> x [1, T, 60, dim]     (band split)
        'time'   x -> x   layer k's transformer over time (one sequence per band)
        'freq'   x -> x   layer k's transformer over the bands (one sequence per frame)
        'mask'   x -> masks [1, T, D]                       (mask estimator)

    Chained, the pieces are exactly Core."""

    def __init__(self, core, kind, layer=0):
        super().__init__()
        self.kind, self.groups = kind, core.groups
        m = core.model
        if kind == 'split':
            self.f = m.band_split
        elif kind == 'mask':
            self.f = m.mask_estimators[0]
        else:
            self.f = m.layers[layer][0 if kind == 'time' else 1]

    def forward(self, x):
        from einops import rearrange
        if self.kind in ('split', 'mask'):
            return self.f(x)
        if self.kind == 'time':
            y = rearrange(x, 'b t f d -> (b f) t d')
            y = grouped(self.f, y, self.groups)
            return rearrange(y, '(b f) t d -> b t f d', b=1)
        t = x.shape[1]
        y = rearrange(x, 'b t f d -> (b t) f d')
        y = grouped(self.f, y, self.groups)
        return rearrange(y, '(b t) f d -> b t f d', t=t)


def make_pieces(core):
    pieces = [Piece(core, 'split')]
    for k in range(len(core.model.layers)):
        pieces += [Piece(core, 'time', k), Piece(core, 'freq', k)]
    return pieces + [Piece(core, 'mask')]


def piece_path(out, k):
    """Piece 0 is the named file (it carries the description); the rest sit next to it."""
    return out if k == 0 else out[:-len('.onnx')] + f'.p{k:02d}.onnx'


def load_model(kim_dir, ckpt, tiny):
    sys.path.insert(0, os.path.abspath(kim_dir))
    from models.mel_band_roformer import MelBandRoformer
    torch.manual_seed(7)
    model = MelBandRoformer(**(TINY_CONFIG if tiny else KIM_CONFIG))
    if not tiny:
        state = torch.load(ckpt, map_location='cpu', weights_only=True)
        if isinstance(state, dict) and 'state_dict' in state:
            state = state['state_dict']
        missing, unexpected = model.load_state_dict(state, strict=False)
        # Rotary-embedding buffers (freqs, caches) are rebuilt by the constructor and depend on the
        # rotary_embedding_torch version; any other missing or extra weight is a real problem.
        missing = [k for k in missing if 'rotary_embed' not in k]
        unexpected = [k for k in unexpected if 'rotary_embed' not in k]
        if missing or unexpected:
            raise SystemExit(f'checkpoint mismatch: missing {missing[:5]}, unexpected {unexpected[:5]}')
    return model.eval()


def store_weights_as_fp16(path):
    """Large float32 weights -> float16 + a Cast node back to float32 (half the file size)."""
    import onnx
    from onnx import helper, numpy_helper, TensorProto
    proto = onnx.load(path)
    graph = proto.graph
    gc.collect()
    casts = []
    converted = 0
    for init in list(graph.initializer):
        if init.data_type != TensorProto.FLOAT or np.prod(init.dims) < 4096:
            continue
        array = numpy_helper.to_array(init).astype(np.float16)
        name = init.name
        graph.initializer.remove(init)
        graph.initializer.append(numpy_helper.from_array(array, name + '__fp16'))
        casts.append(helper.make_node('Cast', [name + '__fp16'], [name], to=TensorProto.FLOAT, name='cast_' + name))
        converted += 1
    for node in reversed(casts):
        graph.node.insert(0, node)
    onnx.save(proto, path)
    print(f'{converted} weight tensors stored as float16')


def lcg_noise(n, seed):
    """Uniform noise in [-1, 1): x = (1103515245 x + 12345) mod 2^31 (same in the C++ test)."""
    out = np.empty(n)
    x = seed
    for i in range(n):
        x = (1103515245 * x + 12345) % 2147483648
        out[i] = x / 1073741824.0 - 1.0
    return out


def demix(model_fn, mix):
    """Kim's demix_track (utils.py): 8 s chunks, half overlap, linear fades, reflect padding."""
    C, N = CHUNK, 2
    step = C // N
    fade = C // 10
    border = C - step
    padded = mix.shape[1] > 2 * border
    if padded:
        mix = np.pad(mix, ((0, 0), (border, border)), mode='reflect')
    window = np.ones(C)
    window[:fade] *= np.linspace(0, 1, fade)
    window[-fade:] *= np.linspace(1, 0, fade)
    total = mix.shape[1]
    result = np.zeros((2, total))
    counter = np.zeros((2, total))
    i = 0
    while i < total:
        part = mix[:, i:i + C]
        length = part.shape[-1]
        if length < C:
            if length > C // 2 + 1:
                part = np.pad(part, ((0, 0), (0, C - length)), mode='reflect')
            else:
                part = np.pad(part, ((0, 0), (0, C - length)))
        x = model_fn(part)
        w = window.copy()
        if i == 0:
            w[:fade] = 1
        elif i + C >= total:
            w[-fade:] = 1
        result[:, i:i + length] += x[:, :length] * w[:length]
        counter[:, i:i + length] += w[:length]
        i += step
    out = np.nan_to_num(result / counter)
    return out[:, border:-border] if padded else out


def peak(label):
    """Largest memory use so far (the full model is big; GitHub's runners have 16 GB)."""
    print(f'  [{label}: peak memory {resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1e6:.1f} GB]')


def make_test_reference(model):
    """Kim's chunking + the PyTorch model on a deterministic 20 s signal: every 50th sample of the vocals."""
    L = 882000
    tt = np.arange(L) / 44100
    gate = ((tt % 0.5) < 0.1).astype(np.float64)
    mix = np.stack([0.4 * np.sin(2 * np.pi * 110 * tt) + 0.2 * np.sin(2 * np.pi * 523.25 * tt) + 0.1 * np.sin(2 * np.pi * 3000 * tt) * gate,
                    0.4 * np.sin(2 * np.pi * 110 * tt + 0.5) + 0.2 * np.sin(2 * np.pi * 659.25 * tt) + 0.1 * np.sin(2 * np.pi * 3000 * tt + 1.0) * gate])
    # Plus a quiet noise floor so every band holds real content: with pure tones most bands
    # are only rounding noise, which the model normalises up and then sees differently in
    # float32 / float64. Simple LCG so the C++ test makes exactly the same noise.
    mix = (mix + 0.05 * np.stack([lcg_noise(L, 1), lcg_noise(L, 2)])).astype(np.float32)

    def run_torch(part):
        with torch.no_grad():
            return model(torch.from_numpy(part.astype(np.float32))[None]).numpy()[0]

    return demix(run_torch, mix)[:, ::50].astype(np.float32)


def torch_stage(args):
    """PyTorch: reference outputs, the ONNX export and (with --reference) the C++ test reference.
    Runs in its own process so its memory is gone before the ONNX checks."""
    model = load_model(args.kim_dir, args.ckpt, args.tiny)
    freq_indices = model.freq_indices.numpy().astype(np.int64)
    print(f'{sum(p.numel() for p in model.parameters()) / 1e6:.1f} M parameters, '
          f'{len(freq_indices)} band entries, {model.num_bands_per_freq.max().item()} bands at most per bin')

    rng = np.random.default_rng(1)
    t = np.arange(CHUNK) / 44100
    chunk = np.stack([0.3 * np.sin(2 * np.pi * 220 * t) + 0.1 * rng.standard_normal(CHUNK),
                      0.3 * np.sin(2 * np.pi * 330 * t) + 0.1 * rng.standard_normal(CHUNK)]).astype(np.float32)
    bands, _ = bands_from_chunk(chunk, freq_indices)

    with torch.inference_mode():
        reference = model(torch.from_numpy(chunk)[None]).numpy()[0]   # Kim's own forward, unchanged
    gc.collect()
    test_vocals = make_test_reference(model) if args.reference else None   # also with Kim's own code

    core = Core(model, args.groups).eval()   # from here on, attention uses lean_attend
    with torch.inference_mode():
        masks_t = core(torch.from_numpy(bands)).numpy()
    gc.collect()
    peak('PyTorch runs')

    kwargs = dict(input_names=['x'], output_names=['y'], opset_version=17)
    pieces = make_pieces(core)
    x = torch.from_numpy(bands)
    with torch.no_grad():
        for k, piece in enumerate(pieces):
            piece.eval()
            try:
                torch.onnx.export(piece, (x,), piece_path(args.out, k), dynamo=False, **kwargs)
            except TypeError:
                torch.onnx.export(piece, (x,), piece_path(args.out, k), **kwargs)
            x = piece(x)
            gc.collect()
    peak('export')
    print(f'{len(pieces)} pieces; chained in PyTorch vs Core: '
          f'{float((x - torch.from_numpy(masks_t)).abs().max() / (np.abs(masks_t).max() + 1e-12)):.2e}')

    extra = {} if test_vocals is None else {'test_vocals': test_vocals}
    np.savez(args.out + '.check.npz', chunk=chunk, bands=bands, reference=reference, masks_t=masks_t,
             freq_indices=freq_indices, pieces=len(pieces), **extra)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--kim-dir', required=True)
    parser.add_argument('--ckpt')
    parser.add_argument('--out', required=True)
    parser.add_argument('--tiny', action='store_true')
    parser.add_argument('--fp32', action='store_true', help='keep float32 weights')
    parser.add_argument('--groups', type=int, default=8)
    parser.add_argument('--reference', help='with --tiny: save the C++ test reference here')
    parser.add_argument('--torch-stage', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if not args.tiny and not args.ckpt:
        parser.error('--ckpt is needed for the real model')

    if args.torch_stage:
        torch_stage(args)
        return

    import subprocess
    if subprocess.run([sys.executable, os.path.abspath(__file__), '--torch-stage'] + sys.argv[1:]).returncode != 0:
        raise SystemExit('PyTorch stage failed')

    data = np.load(args.out + '.check.npz')
    chunk, bands, reference, masks_t = data['chunk'], data['bands'], data['reference'], data['masks_t']
    freq_indices = data['freq_indices']
    _, spec = bands_from_chunk(chunk, freq_indices)

    import onnx
    count = int(data['pieces'])
    paths = [piece_path(args.out, k) for k in range(count)]
    meta = {'qstem.kind': 'roformer', 'qstem.sources': 'vocals', 'qstem.only_source': 'vocals',
            'qstem.samplerate': '44100', 'qstem.segment_samples': str(CHUNK),
            'qstem.model': 'melband-roformer-tiny-random' if args.tiny else 'melband-roformer-kim-vocals',
            'qstem.n_fft': str(NFFT), 'qstem.hop': str(HOP), 'qstem.num_overlap': '2',
            'qstem.pieces': str(count)}
    for k, path in enumerate(paths):
        proto = onnx.load(path)
        entries = dict(meta, **{'qstem.piece': str(k)})
        if k == 0:
            entries['qstem.freq_indices'] = ','.join(str(i) for i in freq_indices)
        for key, value in entries.items():
            entry = proto.metadata_props.add()
            entry.key, entry.value = key, value
        onnx.save(proto, path)
        del proto
        gc.collect()

    import onnxruntime as ort

    def rel_err(a, b):
        return float(np.abs(a - b).max() / (np.abs(b).max() + 1e-12))

    def run_chain():
        """The pieces one after another in ONNX Runtime, as Q Stem runs them."""
        x = bands
        for path in paths:
            session = ort.InferenceSession(path, providers=['CPUExecutionProvider'])
            x = session.run(None, {'x': x})[0]
            del session
            gc.collect()
        return x

    masks = run_chain()
    peak('ONNX Runtime')
    print(f'core (torch) vs ONNX masks, max rel err: {rel_err(masks, masks_t):.2e}')
    rebuilt = vocals_from_masks(masks, spec, freq_indices)
    err = rel_err(rebuilt, reference)
    print(f'ONNX + NumPy STFT vs full PyTorch model, max rel err: {err:.2e}')
    if err > 1e-3:
        print('MISMATCH', file=sys.stderr)
        sys.exit(1)

    if not args.fp32:
        for path in paths:
            store_weights_as_fp16(path)
        half = vocals_from_masks(run_chain(), spec, freq_indices)
        peak('float16 check')
        err16 = rel_err(half, reference)
        noise = 20 * math.log10(np.sqrt(np.mean((half - reference) ** 2)) / (np.sqrt(np.mean(reference ** 2)) + 1e-12) + 1e-12)
        print(f'float16 weights vs PyTorch: max rel err {err16:.2e}, difference {noise:.1f} dB below the vocals')
        if noise > -50.0:
            print('float16 weights change the result too much; use --fp32', file=sys.stderr)
            sys.exit(1)

    if args.reference:
        data['test_vocals'].tofile(args.reference)
        print('reference', args.reference, data['test_vocals'].shape)
    os.remove(args.out + '.check.npz')

    print('OK', args.out, f'+ {count - 1} more pieces, {sum(os.path.getsize(p) for p in paths) / 1e6:.1f} MB in all')


if __name__ == '__main__':
    main()
