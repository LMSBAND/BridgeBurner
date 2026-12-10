#!/usr/bin/env python3
"""Learn what faces.cpp knows of a face (src/faces_model.h).

    learn_faces.py learn  labels.json photos.txt model.pkl [avoid.json]
    learn_faces.py test   model.pkl labels.json photos.txt
    learn_faces.py write  model.pkl heard enough agreeing "a note" faces_model.h

photos.txt: the photos to learn from (or to test on), one a line, each as the
finder sees it (bb-cleancheck --sight dir file.arw...). labels.json: for those
with faces in them, {photo: [[x, y, size], ...]}: each face's square, brow to
chin and cheek to cheek. avoid.json: squares that may be faces though nobody
said so, in the same form: nothing there is taken for a not-face.

The readings here are faces.cpp's own, to the letter: change one and change
the other. Needs numpy and Pillow.
"""
import json, pickle, sys, time
import numpy as np
from PIL import Image

N = 12                      # a face is N x N places
LONG = 360                  # the photo's longer side, where the smallest face looked for is N places
STEP = 2 ** 0.25
CATS = (5, 9, 3)            # light, tilt, spot: how many things each column can read at a place
OFF = np.cumsum([0] + [N * N * c for c in CATS])


def sight(path):
    return Image.fromarray(np.asarray(Image.open(path)).astype(np.float32) / 65535.0, mode='F')


def box(a, r):
    """the mean of the (2r+1) x (2r+1) about each place; a: (..., H, W)"""
    pad = [(0, 0)] * (a.ndim - 2) + [(r + 1, r), (r + 1, r)]
    c = np.pad(a, pad, mode='reflect').astype(np.float64).cumsum(-2).cumsum(-1)
    n = 2 * r + 1
    return ((c[..., n:, n:] - c[..., :-n, n:] - c[..., n:, :-n] + c[..., :-n, :-n]) / (n * n)).astype(np.float32)


def readings(L):
    """what the three columns read at every place of L (..., H, W): (..., 3, H, W) of small numbers"""
    m = box(L, N // 2)
    z = (L - m) / np.sqrt(np.maximum(box(L * L, N // 2) - m * m, 1e-6))
    light = (z >= -1).astype(np.uint8) + (z >= -0.33) + (z >= 0.33) + (z >= 1)
    S = box(L, 1)
    gx = np.zeros_like(S); gy = np.zeros_like(S)
    gx[..., :, 1:-1] = S[..., :, 2:] - S[..., :, :-2]
    gy[..., 1:-1, :] = S[..., 2:, :] - S[..., :-2, :]
    mag = np.hypot(gx, gy)
    way = np.round(np.arctan2(gy, gx) / (np.pi / 4)).astype(int) % 8
    tilt = np.where(mag < 0.6 * (np.sqrt(np.maximum(box(mag * mag, N // 2), 0)) + 1e-6), 8, way)
    dog = S - box(L, 3)
    r = np.sqrt(np.maximum(box(dog * dog, N // 2), 0)) + 1e-6
    spot = 1 + (dog > 0.5 * r).astype(int) - (dog < -0.5 * r).astype(int)
    return np.stack([light, tilt, spot], -3).astype(np.uint8)


def pyramid(im):
    w, h = im.size
    k = LONG / max(w, h)
    s = 1.0
    while True:
        ww, hh = int(round(w * k / s)), int(round(h * k / s))
        if min(ww, hh) < N + 2:
            return
        yield ww / w, np.asarray(im.resize((ww, hh), Image.BILINEAR))
        s *= STEP


def iou(a, b):
    x0 = max(a[0], b[0]); y0 = max(a[1], b[1]); x1 = min(a[0] + a[2], b[0] + b[2]); y1 = min(a[1] + a[2], b[1] + b[2])
    i = max(0, x1 - x0) * max(0, y1 - y0)
    return i / (a[2] * a[2] + b[2] * b[2] - i + 1e-9)


def index(C):
    """(B, 3, N*N) readings -> (B, 3*N*N): where each stands in the one long table of weights"""
    return np.concatenate([OFF[c] + np.arange(N * N)[None, :] * CATS[c] + C[:, c].astype(np.int64) for c in range(3)], 1)


def tables(w):
    return [w[OFF[c]:OFF[c + 1]].reshape(N * N, CATS[c]).astype(np.float32) for c in range(3)]


def evidence(R, T, b):
    """every square's evidence: R (3, H, W) -> (H-N+1, W-N+1)"""
    H, W = R.shape[1:]
    code = (R[0].astype(np.int64) * 9 + R[1]) * 3 + R[2]
    out = np.full((H - N + 1, W - N + 1), b, np.float32)
    for p in range(N * N):
        py, px = divmod(p, N)
        both = (T[0][p][:, None, None] + T[1][p][None, :, None] + T[2][p][None, None, :]).ravel()
        out += both[code[py:py + H - N + 1, px:px + W - N + 1]]
    return out


def faces_of(labels, every=True):
    """the labelled faces as readings, each also turned, sized, shifted and mirrored a little"""
    out = []
    for f in sorted(labels):
        im = sight(f)
        for (x, y, s) in labels[f]:
            big = []
            for rot in ((-12, -6, 0, 6, 12) if every else (0,)):
                for sc in ((0.88, 1.0, 1.13) if every else (1.0,)):
                    for dx, dy in (((0, 0), (-1, 0), (1, 0), (0, -1), (0, 1)) if every else ((0, 0),)):
                        if (dx or dy) and (rot or sc != 1.0):
                            continue
                        ss = s * sc; cx = x + s / 2 + dx * ss / N * 0.7; cy = y + s / 2 + dy * ss / N * 0.7
                        p = im.rotate(rot, resample=Image.BILINEAR, center=(cx, cy)).crop(
                            (int(cx - 1.5 * ss), int(cy - 1.5 * ss), int(cx + 1.5 * ss), int(cy + 1.5 * ss))).resize((3 * N, 3 * N), Image.BILINEAR)
                        big.append(np.asarray(p)); big.append(np.asarray(p)[:, ::-1])
            out.append(readings(np.array(big))[:, :, N:2 * N, N:2 * N].reshape(len(big), 3, N * N))
    return np.concatenate(out)


def anything(files, taken, n, seed=4):
    """squares from anywhere in the photos, at any size, that are nobody's face"""
    rng = np.random.RandomState(seed)
    out = []; per = max(1, n // len(files))
    for f in files:
        got = []
        levels = [(k, L) for k, L in pyramid(sight(f)) if min(L.shape) > 3 * N]
        if not levels:
            continue
        sizes = np.array([(L.shape[0] - 3 * N) * (L.shape[1] - 3 * N) for k, L in levels], float)
        for _ in range(per * 5):
            if len(got) >= per:
                break
            k, L = levels[rng.choice(len(levels), p=sizes / sizes.sum())]
            y = rng.randint(0, L.shape[0] - 3 * N); x = rng.randint(0, L.shape[1] - 3 * N)
            if any(iou(((x + N) / k, (y + N) / k, N / k), q) > 0.1 for q in taken.get(f, [])):
                continue
            got.append(L[y:y + 3 * N, x:x + 3 * N])
        if got:
            out.append(readings(np.array(got))[:, :, N:2 * N, N:2 * N].reshape(len(got), 3, N * N))
    return np.concatenate(out)


def weigh(pos, neg, steps=400, l2=3e-4):
    """the weights of evidence: each reading at each place, by how much it tells a face from a not-face"""
    I = np.concatenate([index(pos), index(neg)])
    y = np.concatenate([np.ones(len(pos)), np.zeros(len(neg))])
    each = np.where(y == 1, 0.5 / len(pos), 0.5 / len(neg))
    D = OFF[-1]; w = np.zeros(D); b = 0.0; m = np.zeros(D); v = np.zeros(D)
    for t in range(1, steps + 1):
        r = (1 / (1 + np.exp(-np.clip(w[I].sum(1) + b, -30, 30))) - y) * each
        g = np.bincount(I.ravel(), weights=np.repeat(r, I.shape[1]), minlength=D) + l2 * w
        m = 0.9 * m + 0.1 * g; v = 0.999 * v + 0.001 * g * g
        w -= 0.05 * (m / (1 - 0.9 ** t)) / (np.sqrt(v / (1 - 0.999 ** t)) + 1e-8)
        b -= 0.5 * float(r.sum())
    return w, b


def learn(labels, files, out, avoid):
    taken = {f: labels.get(f, []) + avoid.get(f, []) for f in set(labels) | set(avoid)}
    pos = faces_of(labels)
    neg = anything(files, taken, 150000)
    print('faces', sum(len(v) for v in labels.values()), '(%d with the turned ones)' % len(pos), '| not-faces', len(neg), flush=True)
    w, b = weigh(pos, neg)
    for again in (1, 2, 3, 4):
        T = tables(w)
        least = np.percentile(w[index(pos)].sum(1) + b, 2)
        hard = []; rng = np.random.RandomState(again)
        for f in files:
            mine = []
            for k, L in pyramid(sight(f)):
                R = readings(L); E = evidence(R, T, b)
                for y, x in zip(*np.nonzero(E > least)):
                    if all(iou((x / k, y / k, N / k), q) < 0.15 for q in taken.get(f, [])):
                        mine.append(R[:, y:y + N, x:x + N].reshape(3, N * N))
            if len(mine) > 500:
                mine = [mine[i] for i in rng.choice(len(mine), 500, replace=False)]
            hard += mine
        print('shown its mistakes, time %d: %d of them' % (again, len(hard)), flush=True)
        if len(hard) < 100:
            break
        neg = np.concatenate([neg, np.array(hard, np.uint8)])
        w, b = weigh(pos, neg)
    pickle.dump(dict(T=tables(w), b=b, N=N), open(out, 'wb'))


def find(im, T, b, heard):
    said = []
    for k, L in pyramid(im):
        E = evidence(readings(L), T, b)
        for y, x in zip(*np.nonzero(E > heard)):
            said.append((float(E[y, x]), x / k, y / k, N / k))
    said.sort(reverse=True)
    faces = []; agreeing = []
    for s in said:
        for i, g in enumerate(faces):
            if iou(s[1:], g[1:]) > 0.25:
                agreeing[i] += 1
                break
        else:
            faces.append(s); agreeing.append(1)
    return [f + (a,) for f, a in zip(faces, agreeing)]


def test(model, labels, files, heard=0.0):
    T, b = model['T'], model['b']
    res = [(f, find(sight(f), T, b, heard)) for f in files]
    for enough in (2, 3, 4, 5, 6):
        row = []
        for agreeing in (1, 4, 8, 12):
            found = faces = other = 0
            for f, hits in res:
                hits = [h for h in hits if h[0] > enough and h[4] >= agreeing]; lab = labels.get(f, []); faces += len(lab)
                found += sum(any(iou(h[1:4], q) > 0.3 for h in hits) for q in lab)
                other += sum(not any(iou(h[1:4], q) > 0.3 for q in lab) for h in hits)
            row.append('%d/%d +%d' % (found, faces, other))
        print('evidence > %d; agreeing >= 1, 4, 8, 12:  ' % enough + '   '.join(row), ' (of %d photos)' % len(files))
    return res


def write(model, heard, enough, agreeing, note, path):
    names = ('Light', 'Tilt', 'Spot')
    out = ['// What the three columns of faces.cpp have learned: for each of a face\'s 12 x 12 places (row after',
           '// row), how much each reading there tells for a face (above nothing) or against one (below).',
           '// Made by tools/learn_faces.py: ' + note, '// Not written by hand, and not to be changed by hand.', '#pragma once', '', 'namespace bb {', '',
           'const int kFacePlaces = %d;' % model['N'], 'const float kFaceBias = %.5ff;' % model['b'],
           'const float kFaceHeard = %sf;       // a square with this much evidence says "a face"' % heard,
           'const float kFaceEnough = %sf;      // ...and the best of those that say the same one must have this much' % enough,
           'const int kFaceAgreeing = %d;          // ...and they must be this many' % agreeing, '']
    for c, T in enumerate(model['T']):
        out.append('const float kFace%s[%d][%d] = {' % (names[c], T.shape[0], T.shape[1]))
        out += ['    {' + ', '.join('%.4ff' % v for v in T[p]) + '},' for p in range(T.shape[0])]
        out += ['};', '']
    out.append('}  // namespace bb')
    open(path, 'w').write('\n'.join(out) + '\n')


if __name__ == '__main__':
    a = sys.argv[1:]
    if a and a[0] == 'learn':
        learn(json.load(open(a[1])), open(a[2]).read().split(), a[3], json.load(open(a[4])) if len(a) > 4 else {})
    elif a and a[0] == 'test':
        pickle.dump(test(pickle.load(open(a[1], 'rb')), json.load(open(a[2])), open(a[3]).read().split()), open(a[1] + '.res', 'wb'))
    elif a and a[0] == 'write':
        write(pickle.load(open(a[1], 'rb')), float(a[2]), float(a[3]), int(a[4]), a[5], a[6])
    else:
        print(__doc__)
