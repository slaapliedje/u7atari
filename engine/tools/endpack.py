#!/usr/bin/env python3
"""Packs the ending's speech into the engine's ENGINE/ENDING.FLX (engine/core/ending.c).

    endpack.py <STATIC dir> <out ENDING.FLX> [<thunder.wav>]

STATIC/ENDGAME.DAT (an IFF form, ENDG) holds the Guardian's three lines as Creative Voice files
(VOCF chunks voc1, voc2, voc3: 8-bit unsigned at the rate their time constant gives, 9615 Hz):
entries 0-2. STATIC/U7SPEECH.SPC's 21 ("The End", the butterfly's) and 30 (the credits' last):
entries 3 and 4. Each resampled to 15980 Hz by straight lines, mono, 16-bit big-endian signed at
full scale (as eb_sound takes them). Their blocks start at byte 26 (as the original's player
reads them: SPC 21's header gives another). Entry 5: the main menu's thunder (its ZapSound, the
bolt after the quotes) as u7musdro records it and adlconvert renders it (isfx9.wav: 16-bit at
15980 Hz), mono, at the game's effects' gain (4) as intropack.py's, cut after its last sample above
1/256 of its loudest.
"""
import struct
import sys

RATE = 15980
TITLE = b"U7 engine ending 1, 16-bit big-endian at 15980 Hz"


def chunks(d):
    if d[:4] != b"FORM" or d[8:12] != b"ENDG":
        sys.exit("not ENDGAME.DAT")
    p = 12
    while p + 8 <= len(d):
        cid, size = d[p:p + 4], struct.unpack(">I", d[p + 4:p + 8])[0]
        yield cid, d[p + 8:p + 8 + size]
        p += 8 + size + (size & 1)


def voc(v):
    if not v.startswith(b"Creative Voice File\x1a"):
        sys.exit("not a Creative Voice file")
    at = 26
    src, rate = bytearray(), None
    while at < len(v) and v[at] != 0:
        kind, size = v[at], v[at + 1] | v[at + 2] << 8 | v[at + 3] << 16
        if kind == 1:
            if v[at + 5] != 0:
                sys.exit("packed sound")
            rate = 1000000 / (256 - v[at + 4])
            src += v[at + 6:at + 4 + size]
        elif kind == 2:
            src += v[at + 4:at + 4 + size]
        at += 4 + size
    n = int(len(src) * RATE / rate)
    out = []
    for i in range(n):
        p = i * rate / RATE
        k = int(p)
        f = p - k
        a = src[k] - 128
        b = (src[k + 1] if k + 1 < len(src) else 128) - 128
        out.append(max(-32768, min(32767, int(round((a + (b - a) * f) * 256)))))
    return struct.pack(f">{len(out)}h", *out), rate


def main():
    static, out = sys.argv[1:3]
    d = open(f"{static}/ENDGAME.DAT", "rb").read()
    lines = {}
    for cid, body in chunks(d):
        if cid == b"VOCF":
            lines[body[:8].rstrip(b"\0").decode()] = body[8:]
    entries = []
    for name in ("voc1", "voc2", "voc3"):
        pcm, rate = voc(lines[name])
        entries.append(pcm)
    spc = open(f"{static}/U7SPEECH.SPC", "rb").read()
    for n in (21, 30):
        at, size = struct.unpack_from("<II", spc, 0x80 + 8 * n)
        pcm, rate = voc(spc[at:at + size])
        entries.append(pcm)
    if len(sys.argv) > 3:
        import wave
        w = wave.open(sys.argv[3])
        if w.getframerate() != RATE or w.getsampwidth() != 2:
            sys.exit(f"{sys.argv[3]}: not 16-bit at {RATE} Hz")
        raw, c = w.readframes(w.getnframes()), w.getnchannels()
        a = struct.unpack(f"<{len(raw) // 2}h", raw)
        m = [max(-32768, min(32767, sum(a[i:i + c]) // c * 4)) for i in range(0, len(a), c)]
        loudest = max((abs(x) for x in m), default=0)
        end = len(m)
        while end > 0 and abs(m[end - 1]) * 256 <= loudest:
            end -= 1
        entries.append(struct.pack(f">{end}h", *m[:end]))
    head = bytearray(0x80)
    head[:len(TITLE)] = TITLE
    struct.pack_into("<III", head, 0x50, 0xFFFF1A00, len(entries), 0xCC)
    at = 0x80 + 8 * len(entries)
    table, data = bytearray(), bytearray()
    for e in entries:
        pad = (-(at + len(data))) % 8
        data += bytes(pad)
        table += struct.pack("<II", at + len(data), len(e))
        data += e
    with open(out, "wb") as f:
        f.write(head + table + data)
    print(f"{out}: {len(entries)} entries, {sum(len(e) for e in entries) // 2} samples from {rate:.1f} Hz, "
          f"{len(head) + len(table) + len(data)} bytes")


main()
