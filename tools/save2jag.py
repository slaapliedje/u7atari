#!/usr/bin/env python3
"""The engine's saved games between the PC and the Jaguar.

  tools/save2jag.py <SAVEn.DAT of the PC build> <out SAVEn.DAT for the Jaguar>
  tools/save2jag.py --to-pc <the Jaguar's> <out for the PC build>
  tools/save2jag.py --check <a Jaguar or PC build with debug info (ELF, or .o files)>

A save is the engine's records as they are in memory, in the machine's byte order (core/save.c).
The records are laid out the same by both compilers (checked: --check asks gdb for each one's
layout and compares it with the fields here), so a save crosses by turning each field's bytes
about. With the result as U7/ENGINE/SAVEn.DAT on the card (n 1-6) the Jaguar's menu loads it;
ENGINE/LAST.DAT (one byte, n) makes it Journey Onward's.
"""
import struct
import subprocess
import sys

# each section's record: struct's format, a field a letter (s: bytes as they are, x: padding)
RECORDS = {
    "CLOK": "i", "NPCS": "HhhBBBBHBBBBBBBB16sH", "FLAG": "B", "PRTY": "h", "TIMR": "h", "OSTA": "B",
    "HELD": "HBBh", "KEPT": "hhHhhHBBBBhhBB", "EXPR": "I", "FOOD": "B", "BOOK": "9sb2sI",
    "WTHR": "10Bhhhh", "MARK": "hhBB", "SHIP": "HhhBx", "HOKY": "B", "DEAD": "h", "MUSC": "3h",
    "BARG": "hhhhBBBB", "EGGO": "I",
}
# (--check) where gdb finds each record's type
TYPES = {
    "CLOK": "saved_minutes", "NPCS": "struct ENpc", "PRTY": "party[0]", "TIMR": "timers[0]",
    "HELD": "held[0]", "KEPT": "doors[0]", "EXPR": "e_npc_more[0]", "BOOK": "books[0]",
    "WTHR": "wx_kept", "MARK": "marks_saved[0]", "SHIP": "ship_saved[0]", "DEAD": "dead_party[0]",
    "MUSC": "music_kept", "BARG": "barges_kept[0]", "EGGO": "eggs_gone[0]",
}


def convert(data, src, dst):
    if data[:3] != b"U7E":
        sys.exit("not a saved game of the engine")
    out, at = bytearray(data[:4]), 4
    while at < len(data):
        tag = data[at:at + 4].decode("ascii")
        size, count = struct.unpack_from(src + "II", data, at + 4)
        at += 12
        fmt = RECORDS.get(tag)
        if fmt is None or struct.calcsize("=" + fmt) != size:
            sys.exit("section %s (records of %d bytes): not as this tool has it; see --check" % (tag, size))
        out += tag.encode() + struct.pack(dst + "II", size, count)
        for k in range(count):
            out += struct.pack(dst + fmt, *struct.unpack_from(src + fmt, data, at + k * size))
        at += size * count
    return bytes(out)


def check(builds):
    bad = 0
    for tag, what in TYPES.items():
        r = subprocess.run(["gdb", "-q", "-batch", "-ex", "print sizeof(%s)" % what] + builds[:1],
                           capture_output=True, text=True, stdin=subprocess.DEVNULL)
        words = [l for l in r.stdout.splitlines() if l.startswith("$1 = ")]
        size = int(words[0].split("=")[1]) if words else -1
        mine = struct.calcsize("=" + RECORDS[tag])
        print("%s %-16s %3d %s" % (tag, what, size, "ok" if size == mine else "NOT %d as here" % mine))
        bad += size != mine
    sys.exit(1 if bad else 0)


def main():
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == "--check":
        check(a[1:])
    to_pc = a[:1] == ["--to-pc"]
    a = a[1:] if to_pc else a
    if len(a) != 2:
        sys.exit(__doc__.strip().split("\n\n")[1])
    data = open(a[0], "rb").read()
    open(a[1], "wb").write(convert(data, ">" if to_pc else "<", "<" if to_pc else ">"))


if __name__ == "__main__":
    main()
