#!/usr/bin/env python3
"""Packs the rendered sound effects into the engine's ENGINE/SFX.FLX (engine/core/engine.h).

    sfxpack.py <index.txt> <wav dir> <out SFX.FLX>

index.txt and the WAVs come from u7sfxdro and adlconvert (engine/tools/mksfx.sh): sfxNNN.wav,
16-bit stereo at 15980 Hz. Each entry: the effect in mono, 16-bit big-endian signed, at one gain
for all of them (4: the loudest effect just fits), cut after its last sample above 1/256 of the
loudest. One that sounds until stopped is cut to go round (go_round()): its start, then a loop of
1 s or more, 2 s in all at the most (the engine's cache holds one of them). After the entries, a
table of each one's loop (the sample it goes on from at its end, 16 bits little-endian; 0 for
one played once), its place the long at 0x5C of the header.
"""
import struct
import sys
import wave

RATE = 15980
GAIN = 4
LOOP_FROMS = (3995, 7990)   # where a loop may start: a quarter and a half of a second in
LOOP_LEAST = RATE           # its length at least
LOOP_MOST = 2 * RATE        # the start and the loop together at most
MATCH = 1024                # what follows the loop's end is to be as its start, over these
MATCH_STEP = 4              # (every fourth of them compared)
FADE = 512                  # the loop's last samples faded into those before its start
TITLE = b"U7 engine sounds 1, 16-bit big-endian at 15980 Hz"


def mono(path):
    w = wave.open(path)
    if w.getframerate() != RATE or w.getsampwidth() != 2:
        sys.exit(f"{path}: not 16-bit at {RATE} Hz")
    raw = w.readframes(w.getnframes())
    c = w.getnchannels()
    a = struct.unpack(f"<{len(raw) // 2}h", raw)
    return [sum(a[i:i + c]) // c for i in range(0, len(a), c)]


def go_round(x):
    """A sound that goes on until stopped (x: 8 s of it), cut to go round: (its samples, where
    it goes on from at its end). The loop is the one whose end is followed by what is most like
    its start (the least sum of differences; of equals the first), its last samples faded into
    those before its start, so that it goes on from its start as it went on in x. All in whole
    numbers: install.cpp's does the same to the byte."""
    if len(x) < LOOP_MOST + MATCH:
        return x[:LOOP_MOST], 0
    best = None
    for start in LOOP_FROMS:
        for end in range(start + LOOP_LEAST, LOOP_MOST + 1):
            sad = 0
            for i in range(0, MATCH, MATCH_STEP):
                sad += abs(x[end + i] - x[start + i])
                if best is not None and sad >= best[0]:
                    break
            if best is None or sad < best[0]:
                best = (sad, start, end)
    _, start, end = best
    y = x[:end]
    for i in range(FADE):
        y[end - FADE + i] = (x[end - FADE + i] * (FADE - i) + x[start - FADE + i] * i) // FADE
    return y, start


def main():
    index, wavs, out = sys.argv[1:4]
    entries = []
    loops = []
    for line in open(index):
        n, ticks, looped = (int(x) for x in line.split())
        try:
            m = mono(f"{wavs}/sfx{n:03d}.wav") if ticks else []
        except FileNotFoundError:
            m = []
        start = 0
        if looped:
            m, start = go_round([max(-32768, min(32767, x * GAIN)) for x in m[:LOOP_MOST + MATCH]])
            pcm = b"".join(struct.pack(">h", x) for x in m)
        else:
            loud = [i for i, x in enumerate(m) if abs(x) * 256 > 32767 // GAIN]
            m = m[:loud[-1] + 1] if loud else []
            pcm = b"".join(struct.pack(">h", max(-32768, min(32767, x * GAIN))) for x in m)
        while len(entries) < n:
            entries.append(b"")
            loops.append(0)
        entries.append(pcm)
        loops.append(start)
    head = bytearray(0x80)
    head[:len(TITLE)] = TITLE
    struct.pack_into("<III", head, 0x50, 0xFFFF1A00, len(entries), 0xCC)
    at = 0x80 + 8 * len(entries)
    table = bytearray()
    data = bytearray()
    for e in entries:
        pad = (-(at + len(data))) % 8
        data += bytes(pad)
        table += struct.pack("<II", at + len(data) if e else 0, len(e))
        data += e
    data += bytes((-(at + len(data))) % 8)
    struct.pack_into("<I", head, 0x5C, at + len(data))
    data += b"".join(struct.pack("<H", x) for x in loops)
    with open(out, "wb") as f:
        f.write(head + table + data)
    print(f"{out}: {len(entries)} sounds, {len(head) + len(table) + len(data)} bytes")


main()
