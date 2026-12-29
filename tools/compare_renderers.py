#!/usr/bin/env python3
"""Replays recordings of the game (.dff, F11 in the game) with two renderers and measures how much the pictures differ.

  tools/compare_renderers.py --replay <FifoReplay> [options] <recording.dff>...

  --a opengl --b metal-native   the two renderers (opengl, metal = through ANGLE, metal-native)
  --env-b NAME=VALUE            set for the second one only (for example NJ_DRAWSTOP=200, to see the tool catch an error)
  --env NAME=VALUE              set for both
  --frames N                    pictures per recording (default 5)
  --out DIR                     pictures of the differences, amplified (default: comparison)

For each picture: share of pixels whose largest channel difference is above 2, above 16, the largest and the mean one,
out of 255, and the mean of the worst 16x16 tile with its place. A picture passes when no limit is exceeded (--max-over2,
--max-over16, --max-mean, --max-tile); exit code 1 if any fails.
Only the standard library is used. Recordings hold data of the game: keep them on your computer.
"""
import argparse, os, struct, subprocess, sys, zlib
from collections import Counter


def read_ppm(path):
    with open(path, 'rb') as f:
        data = f.read()
    magic, size, depth, pixels = data.split(b'\n', 3)
    if magic != b'P6' or depth != b'255':
        raise ValueError(f'{path}: not a P6 picture')
    w, h = map(int, size.split())
    if len(pixels) != w * h * 3:
        raise ValueError(f'{path}: truncated')
    return w, h, pixels


def write_png(path, w, h, rgb):
    rows = b''.join(b'\0' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


TILE = 16   # pixels; a small object that is missing hardly moves the figures of a whole picture, but fills a tile


def worst_tile(worst, w, h):
    """Largest mean difference of a tile, and where it is."""
    best = (0.0, 0, 0)
    for y in range(0, h - TILE + 1, TILE):
        rows = [worst[r * w:(r + 1) * w] for r in range(y, y + TILE)]
        for x in range(0, w - TILE + 1, TILE):
            best = max(best, (sum(sum(r[x:x + TILE]) for r in rows) / (TILE * TILE), x, y))
    return best


def compare(a, b):
    """Largest channel difference of every pixel, and the figures. The two pictures have the same size."""
    d = [abs(x - y) for x, y in zip(a, b)]
    worst = list(map(max, d[0::3], d[1::3], d[2::3]))
    n, hist = len(worst), Counter(worst)
    return worst, {'over2': 100 * sum(c for v, c in hist.items() if v > 2) / n,
                   'over16': 100 * sum(c for v, c in hist.items() if v > 16) / n,
                   'max': max(hist), 'mean': sum(v * c for v, c in hist.items()) / n}


def start(replay, dff, prefix, frames, env):
    log = open(prefix + '.log', 'wb')
    return subprocess.Popen([replay, dff, prefix, '0', str(frames)], stdout=log, stderr=subprocess.STDOUT,
                            env={**os.environ, **env}, cwd=os.path.dirname(prefix)), log


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('recordings', nargs='+')
    p.add_argument('--replay', required=True)
    p.add_argument('--a', default='opengl')
    p.add_argument('--b', default='metal-native')
    p.add_argument('--env', action='append', default=[])
    p.add_argument('--env-b', action='append', default=[])
    p.add_argument('--frames', type=int, default=5)
    p.add_argument('--out', default='comparison')
    p.add_argument('--max-over2', type=float, default=0.5)
    p.add_argument('--max-over16', type=float, default=0.05)
    p.add_argument('--max-mean', type=float, default=0.3)
    p.add_argument('--max-tile', type=float, default=2.0)
    o = p.parse_args()
    out, replay = os.path.abspath(o.out), os.path.abspath(o.replay)
    os.makedirs(out, exist_ok=True)
    both = dict(e.split('=', 1) for e in o.env)
    only_b = dict(e.split('=', 1) for e in o.env_b)
    failed = False
    print(f'{"recording":<16}{"picture":>8}{">2 %":>9}{">16 %":>9}{"max":>6}{"mean":>9}{"tile":>8}  at')
    for dff in o.recordings:
        name = os.path.splitext(os.path.basename(dff))[0]
        pre = [os.path.join(out, f'{name}_{side}') for side in 'ab']
        for x in pre:   # a picture left by an earlier run must never be compared
            for i in range(o.frames):
                if os.path.exists(f'{x}_{i:03d}.ppm'):
                    os.remove(f'{x}_{i:03d}.ppm')
        runs = [start(replay, os.path.abspath(dff), pre[0], o.frames, {'NJ_GRAPHICS': o.a, **both}),
                start(replay, os.path.abspath(dff), pre[1], o.frames, {'NJ_GRAPHICS': o.b, **both, **only_b})]
        for (proc, log), x in zip(runs, pre):
            try:
                proc.wait(timeout=180)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            log.close()
            if proc.returncode:
                print(f'{name:<16} replay ended with {proc.returncode}, see {x}.log')
                failed = True
        for i in range(o.frames):
            files = [f'{x}_{i:03d}.ppm' for x in pre]
            if not all(map(os.path.exists, files)):
                print(f'{name:<16}{i:>8}  picture missing')
                failed = True
                continue
            (w, h, a), (w2, h2, b) = map(read_ppm, files)
            if (w, h) != (w2, h2):
                print(f'{name:<16}{i:>8}  sizes differ')
                failed = True
                continue
            worst, r = compare(a, b)
            tile, tx, ty = worst_tile(worst, w, h)
            bad = tile > o.max_tile or r['over2'] > o.max_over2 or r['over16'] > o.max_over16 or r['mean'] > o.max_mean
            failed |= bad
            print(f'{name:<16}{i:>8}{r["over2"]:>9.3f}{r["over16"]:>9.3f}{r["max"]:>6}{r["mean"]:>9.4f}{tile:>8.2f}  {f"{tx},{ty}":<8}'
                  f'{"  DIFFERENT" if bad else "  ok"}')
            if i == o.frames - 1:   # one picture per recording: A, B, difference x8
                diff = bytes(v for d in worst for v in (min(255, d * 8),) * 3)
                strip = b''.join(p[y * w * 3:(y + 1) * w * 3] for y in range(h) for p in (a, b, diff))
                write_png(os.path.join(out, f'{name}_diff.png'), w * 3, h, strip)
    print('DIFFERENT' if failed else 'SAME within the limits')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
