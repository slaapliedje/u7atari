#!/usr/bin/env python3
"""When the avatar's steps are SHOWN, from an emulator run's video alone.

    tools/jag-steps.py <video> <from frame> [<to frame>]

A walk timed with nothing added to the ROM (the frame log's snprintf is a tenth of the 68000's
time on the Jaguar). Each video frame (one a vertical blank) is set against the one before, and
against it scrolled a cell (8 pixels) or two, along x, y or both: a frame that fits a scroll
far better than it fits standing still is a step shown, or two at once. Printed: the pictures
shown and the steps a second, the frames that showed two cells at once, and the blanks from one
step shown to the next (their mean, deviation, share at exactly a step's 8 and within one of it,
how many over 12, and all of them counted). STEPS_GAPS=n in the environment lists where each gap over
n blanks ends.

The view has to scroll with the avatar (a walk in the open or under one ceiling: a ceiling
lifted or put back changes the picture too, and that frame's step is then missed). Needs
ffmpeg, ffprobe and numpy.
"""
import os, sys, subprocess, collections
import numpy as np
f = sys.argv[1]; a = int(sys.argv[2]); b = int(sys.argv[3]) if len(sys.argv) > 3 else 10**9
p = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height', '-of', 'csv=p=0', f], capture_output=True, text=True, stdin=subprocess.DEVNULL)
w, h = [int(x) for x in p.stdout.strip().split(',')[:2]]
raw = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', f, '-vf', 'select=gte(n\\,%d)*lt(n\\,%d)' % (a, b), '-fps_mode', 'passthrough', '-pix_fmt', 'gray', '-f', 'rawvideo', '-'], capture_output=True, stdin=subprocess.DEVNULL).stdout
n = len(raw) // (w * h)
v = np.frombuffer(raw[:n * w * h], np.uint8).reshape(n, h, w).astype(np.int16)
px = w // 320 if w >= 320 else 1          # video pixels a game pixel
y0, y1 = h // 6, h * 5 // 6               # (the middle rows: no bars, no text at the edges)
m = 16 * px                              # (a margin all round, for the scrolls)
def fit(cur, old, sx, sy=0):             # mean difference with cur's picture = old's moved sx, sy pixels
    return np.abs(cur[y0 + sy:y1 + sy, m + sx:w - m + sx] - old[y0:y1, m:w - m]).mean()
shown = []; kinds = collections.Counter(); changes = 0
for i in range(1, n):
    d0 = fit(v[i], v[i - 1], 0)
    if d0 == 0: continue
    changes += 1
    best, bs = d0, 0
    for sx, sy in ((8, 0), (-8, 0), (16, 0), (-16, 0), (8, 8), (8, -8), (-8, 8), (-8, -8), (0, 8), (0, -8), (16, 8), (16, -8), (-16, 8), (-16, -8)):
        d = fit(v[i], v[i - 1], sx * px, sy * px)
        if d < best * 0.6: best, bs = d, max(abs(sx), abs(sy))
    if bs:
        shown.append((i, bs // 8)); kinds[bs // 8] += 1
gaps = [q[0] - p[0] for p, q in zip(shown, shown[1:])]
hist = collections.Counter(gaps)
steps = sum(k for _, k in shown)
m = sum(gaps) / len(gaps); sd = (sum((g - m) ** 2 for g in gaps) / len(gaps)) ** 0.5
print('%s: %d blanks, %d pictures shown (%.1f a second), %d steps (%.2f a second); shown two cells at once: %d' % (f.split('/')[-2], n, changes, changes * 60.0 / n, steps, steps * 60.0 / n, kinds[2]))
print('   blanks from one step shown to the next: mean %.2f, deviation %.2f; exactly 8: %d%%; 7-9: %d%%; over 12: %d' % (m, sd, 100 * hist[8] // len(gaps), 100 * (hist[7] + hist[8] + hist[9]) // len(gaps), sum(c for g, c in hist.items() if g > 12)))
print('   (blanks: times)', ' '.join('%d:%d' % kv for kv in sorted(hist.items())))
if os.environ.get('STEPS_GAPS'):        # (STEPS_GAPS=n: where each gap over n blanks ends, as frames of the video)
    lim = int(os.environ['STEPS_GAPS'])
    print('   gaps over %d (frame: blanks):' % lim, ' '.join('%d:%d' % (a + q[0], q[0] - p[0]) for p, q in zip(shown, shown[1:]) if q[0] - p[0] > lim))
