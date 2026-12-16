"""Train Q Stem's key model from a Compare-folder report (v0.1.2+ has chroma).

Usage:  python3 tools/train_key_model.py "Q Stem compare - ... .csv"   (needs numpy)

1. Prints 5-fold cross-validated accuracy against the report's key tags.
2. Writes model.inc: C++ constants to paste over the trained-model block in
   Source/Analysis/KeyDetector.cpp. Then update the parity cases in
   Tests/KeyTemplateParity.cpp (written to parity.inc) so the tests prove the
   C++ matches this training run.

Model: for each candidate tonic the chroma is rotated to it, square-rooted and
standardised (z); score = w . [z, 0.3 * z_i * z_j for i <= j] + offset, one
weight vector each for major and minor, trained as a 24-way logistic
regression. MAJOR_SHIFT is added to the major offset so major keys are
predicted about as often as they occur in the tags.
"""
import csv, random, sys
import numpy as np

NAMES = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B']
L2, EPOCHS, LR, MAJOR_SHIFT = 1e-3, 300, 0.5, 1.0
IU = np.triu_indices(12)
WEIGHTS = {'same': 1, 'fifth': .5, 'relative': .3, 'parallel': .2, 'other': 0}


def load(path):
    chroma, labels = [], []
    for r in csv.DictReader(open(path, encoding='utf-8-sig', errors='replace')):
        if not r.get('Chroma C') or not r['Tag key']:
            continue
        c = np.array([float(r['Chroma ' + n]) for n in NAMES])
        if c.sum() <= 0:
            continue
        name, mode = r['Tag key'].split()
        chroma.append(c / c.max())
        labels.append(NAMES.index(name) + (12 if mode == 'minor' else 0))
    return np.array(chroma), np.array(labels)


def features(x):
    x = x ** 0.5
    z = (x - x.mean(1, keepdims=True)) / (x.std(1, keepdims=True) + 1e-9)
    quad = (z[:, :, None] * z[:, None, :])[:, IU[0], IU[1]]
    return np.concatenate([z, 0.3 * quad], 1)


def rotated(chroma):
    return np.stack([features(np.roll(chroma, -t, axis=1)) for t in range(12)], 1)


def train(r, y):
    n, _, d = r.shape
    w, b = np.zeros((2, d)), np.zeros(2)
    for _ in range(EPOCHS):
        s = np.concatenate([r @ w[0] + b[0], r @ w[1] + b[1]], 1)
        s -= s.max(1, keepdims=True)
        p = np.exp(s)
        p /= p.sum(1, keepdims=True)
        p[np.arange(n), y] -= 1
        for m, part in ((0, p[:, :12]), (1, p[:, 12:])):
            w[m] -= LR * (np.einsum('nt,ntd->d', part, r) / n + L2 * w[m])
            b[m] -= LR * part.sum() / n
    return w, b


def scores(r, w, b):
    return np.concatenate([r @ w[0] + b[0] + MAJOR_SHIFT, r @ w[1] + b[1]], 1)


def relation(e, t):
    if e == t:
        return 'same'
    ep, em, tp, tm = e % 12, e >= 12, t % 12, t >= 12
    iv = (ep - tp) % 12
    if em == tm and iv in (5, 7):
        return 'fifth'
    if (tm and not em and iv == 3) or (not tm and em and iv == 9):
        return 'relative'
    return 'parallel' if ep == tp else 'other'


if __name__ == '__main__':
    chroma, y = load(sys.argv[1])
    r = rotated(chroma)
    n = len(y)
    print(f'{n} tracks with chroma and a key tag ({(y < 12).mean():.1%} major)')

    random.seed(1)
    idx = list(range(n))
    random.shuffle(idx)
    predictions = np.zeros(n, int)
    for k in range(5):
        test = np.array(idx[k::5])
        w, b = train(r[np.setdiff1d(np.arange(n), test)], y[np.setdiff1d(np.arange(n), test)])
        predictions[test] = scores(r[test], w, b).argmax(1)
    rels = [relation(p, t) for p, t in zip(predictions, y)]
    print(f'5-fold CV: exact {np.mean([x == "same" for x in rels]):.1%}, '
          f'MIREX {np.mean([WEIGHTS[x] for x in rels]):.3f}, major share {(predictions < 12).mean():.1%}')

    w, b = train(r, y)
    fmt = lambda a: ', '.join(f'{x:.6f}' for x in a)
    with open('model.inc', 'w') as f:
        f.write(f'    constexpr std::array<double, 90> trainedMajorWeights {{ {fmt(w[0])} }};\n')
        f.write(f'    constexpr std::array<double, 90> trainedMinorWeights {{ {fmt(w[1])} }};\n')
        f.write(f'    constexpr double trainedMajorOffset = {b[0] + MAJOR_SHIFT:.6f};   // includes +{MAJOR_SHIFT} major calibration\n')
        f.write(f'    constexpr double trainedMinorOffset = {b[1]:.6f};\n')

    s = scores(rotated(np.round(chroma, 4)), w, b)
    best = s.argmax(1)
    ordered = np.sort(s, 1)
    lines = []
    for i in random.sample(range(n), min(n, 300)):
        if ordered[i, -1] - ordered[i, -2] >= 0.05:
            c = ', '.join(f'{x:.4f}f' for x in np.round(chroma[i], 4))
            lines.append(f'        {{ {{ {c} }}, {best[i] % 12}, {"true" if best[i] >= 12 else "false"} }},')
        if len(lines) == 30:
            break
    open('parity.inc', 'w').write('\n'.join(lines) + '\n')
    print('Wrote model.inc and parity.inc')
