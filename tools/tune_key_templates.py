"""Evaluate key templates against a Q Stem Compare-folder CSV that has chroma columns.

Usage: python3 tools/tune_key_templates.py "Q Stem compare - ... .csv"
(needs numpy; the report must come from v0.1.2 or later, which exports chroma)
Prints exact / MIREX scores for Krumhansl, Temperley, minor-bias variants and
templates learned from the library itself (5-fold cross-validated).
"""
import csv, sys, random
import numpy as np

NAMES = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B']
KK_MAJ = np.array([6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88])
KK_MIN = np.array([6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17])
TE_MAJ = np.array([0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400])
TE_MIN = np.array([0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.133, 0.330])
# Q Stem's library templates (v0.1.3), used with chroma ** 0.5 and minor bias 0.15
LIB_MAJ = np.array([0.1275, 0.0646, 0.0863, 0.0626, 0.0949, 0.0863, 0.0661, 0.1076, 0.0694, 0.0951, 0.0622, 0.0773])
LIB_MIN = np.array([0.1119, 0.0729, 0.0849, 0.0952, 0.0731, 0.0873, 0.0713, 0.1005, 0.0789, 0.0687, 0.0827, 0.0727])


def parse_key(text):
    parts = text.split()
    if len(parts) != 2:
        return None
    return NAMES.index(parts[0]), parts[1] == 'minor'


def load(path):
    rows = []
    for r in csv.DictReader(open(path, encoding='utf-8-sig', errors='replace')):
        if not r.get('Chroma C') or not r['Tag key']:
            continue
        chroma = np.array([float(r['Chroma ' + n]) for n in NAMES])
        key = parse_key(r['Tag key'])
        if key and chroma.sum() > 0:
            rows.append((chroma, key, r))
    return rows


def classify(chroma, maj, mino, minor_bias=0.0, power=1.0):
    best, best_score = None, -9
    chroma = (chroma / chroma.max()) ** power
    for tonic in range(12):
        rotated = np.roll(chroma, -tonic)
        for is_minor, prof in ((False, maj), (True, mino)):
            score = np.corrcoef(rotated, prof)[0, 1] + (minor_bias if is_minor else 0.0)
            if score > best_score:
                best, best_score = (tonic, is_minor), score
    return best


def relation(est, ref):
    if est == ref:
        return 'same'
    interval = (est[0] - ref[0]) % 12
    if est[1] == ref[1] and interval in (5, 7):
        return 'fifth'
    rel = ((ref[0] + 3) % 12, False) if ref[1] else ((ref[0] - 3) % 12, True)
    if est == rel:
        return 'relative'
    if est[0] == ref[0]:
        return 'parallel'
    return 'other'


def score(rows, fn):
    weights = {'same': 1, 'fifth': .5, 'relative': .3, 'parallel': .2, 'other': 0}
    rels = [relation(fn(c), k) for c, k, _ in rows]
    return sum(r == 'same' for r in rels) / len(rels), sum(weights[r] for r in rels) / len(rels)


def learn(rows, power=0.5):
    maj, mino = np.zeros(12), np.zeros(12)
    for chroma, (tonic, is_minor), _ in rows:
        v = np.roll((chroma / chroma.max()) ** power, -tonic)
        if is_minor:
            mino += v
        else:
            maj += v
    return (maj if maj.sum() > 0 else KK_MAJ), (mino if mino.sum() > 0 else KK_MIN)


if __name__ == '__main__':
    rows = load(sys.argv[1])
    print(f'{len(rows)} tracks with chroma and a key tag')
    for name, fn in [('Q Stem library templates (current)', lambda c: classify(c, LIB_MAJ, LIB_MIN, 0.15, 0.5)),
                     ('Krumhansl (v0.1.1-v0.1.2)', lambda c: classify(c, KK_MAJ, KK_MIN)),
                     ('Temperley', lambda c: classify(c, TE_MAJ, TE_MIN))]:
        print(f'{name:40} exact {score(rows, fn)[0]:.1%}  MIREX {score(rows, fn)[1]:.3f}')
    for bias in (0.02, 0.05, 0.08, 0.12):
        fn = lambda c, b=bias: classify(c, KK_MAJ, KK_MIN, b)
        e, m = score(rows, fn)
        print(f'{"Krumhansl + minor bias " + str(bias):40} exact {e:.1%}  MIREX {m:.3f}')

    # Learned templates, 5-fold cross-validation
    random.seed(1)
    idx = list(range(len(rows)))
    random.shuffle(idx)
    folds = [idx[i::5] for i in range(5)]
    for bias in (0.0, 0.1, 0.15, 0.2):
        exact = mirex = 0.0
        for f in folds:
            test = [rows[i] for i in f]
            train = [rows[i] for i in idx if i not in set(f)]
            maj, mino = learn(train)
            e, m = score(test, lambda c: classify(c, maj, mino, bias, 0.5))
            exact += e * len(test)
            mirex += m * len(test)
        print(f'{"Re-learned (5-fold, chroma^0.5), bias " + str(bias):40} exact {exact / len(rows):.1%}  MIREX {mirex / len(rows):.3f}')
