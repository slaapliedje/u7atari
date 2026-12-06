#!/usr/bin/env python3
"""Checks the engine test's Jaguar program after it is linked (a POST_BUILD step).

    jagcheck.py <u7engine_jag>       (NM: the toolchain's nm)

Fails the build when its statics end past $1F0000, where its 64 K stack starts (the stack then
runs over them: the display came out as stripes), or when the end of a GPU or DSP program it
copies into those processors' RAM is not in the program (a label left in the GPU's own address
space, after its .org: the copy then ran on into Tom's registers), or when two of the things it
keeps in the GPU's 4 K of RAM share a byte: each program (engine/jaguar/*_gpu.s) from its .org
for its length, the movers' order table (ORDER, a long for each of E_MOVERS), and the parameter
blocks from the lowest of them up (the movers' order was once the shapes program's last long,
and from the 29th mover in view the blend program's first).
"""
import glob
import os
import re
import subprocess
import sys

STACK = 0x1F0000


def gpu_ram(syms):
    """What is kept in the GPU's RAM, from the sources: (first byte, past the last, what)."""
    engine = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(engine, "core", "engine.h")) as f:
        movers = int(re.search(r"^#define E_MOVERS (\d+)", f.read(), re.M).group(1))
    kept, blocks = [], []
    for path in sorted(glob.glob(os.path.join(engine, "jaguar", "*_gpu.s"))):
        with open(path) as f:
            text = f.read()
        m = re.search(r"^(gpu_\w+):.*?^\s*\.org\s+\$([0-9A-Fa-f]+)", text, re.M | re.S)
        if m and m.group(1) in syms and m.group(1) + "_end" in syms:
            at = int(m.group(2), 16)
            kept.append((at, at + syms[m.group(1) + "_end"] - syms[m.group(1)], m.group(1)))
        m = re.search(r"^ORDER\s+\.equ\s+\$([0-9A-Fa-f]+)", text, re.M)
        if m:
            at = int(m.group(1), 16)
            kept.append((at, at + 4 * movers, "the movers' order (ORDER)"))
        blocks += [int(x, 16) for x in re.findall(r"^\w+_PARAMS\s+\.equ\s+\$([0-9A-Fa-f]+)", text, re.M)]
    if blocks:
        kept.append((min(blocks), 0xF04000, "the parameter blocks"))
    return sorted(kept)


def main():
    nm = os.environ.get("NM", "nm")
    out = subprocess.run([nm, sys.argv[1]], capture_output=True, text=True, check=True).stdout
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    bad = []
    if syms.get("__bss_end", 0) > STACK:
        bad.append(f"the statics end at ${syms['__bss_end']:X}, past the stack's ${STACK:X}")
    for name, end in syms.items():
        if not name.endswith("_end") or not (name.startswith("gpu_") or name.startswith("dsp_")):
            continue
        start = syms.get(name[:-4])
        if start is None:
            continue
        room = 0x2000 if name.startswith("dsp_") else 0x1000     # (their RAM: 8K, 4K)
        if not 0x800000 <= end < 0xE00000 or end < start or end - start > room:
            bad.append(f"{name} is ${end:X} ({name[:-4]} ${start:X}): not the program's end of it")
    kept = gpu_ram(syms)
    for (a0, a1, a), (b0, b1, b) in zip(kept, kept[1:]):
        if a1 > b0:
            bad.append(f"in the GPU's RAM {a} (${a0:X} to ${a1 - 1:X}) runs into {b} (from ${b0:X})")
    if kept and (kept[0][0] < 0xF03000 or kept[-1][1] > 0xF04000):
        bad.append("something is kept outside the GPU's RAM ($F03000 to $F03FFF)")
    for b in bad:
        print(f"jagcheck: {b}", file=sys.stderr)
    sys.exit(1 if bad else 0)


main()
