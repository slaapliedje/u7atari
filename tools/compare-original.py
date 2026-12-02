#!/usr/bin/env python3
"""The engine against the original, spot by spot: the same places drawn by u7host (the original
game's code, which matched DOS in the lockstep tests) and by the engine's PC build (u7engine),
side by side, with a count of the pixels that differ.

  tools/compare-original.py <bg-start> <engine-data> <out> [--spots file | --npcs n] [--hour h]

<bg-start> is a Black Gate game folder for u7host (STATIC, GAMEDAT and GAME00.U7; the save
bg-newgame.scr leaves, as tests/lockstep/run-all.sh makes it); it is copied, never written.
<engine-data> is the engine's folder (STATIC, GAMEDAT, ENGINE), as u7engine takes it.
Spots: lines "name x y [z]" in a file, or --npcs n: n NPCs' homes from the engine's NPC.DAT,
spread out (at level 0, each 48 cells or more from the others).

Both at the hour h (12): u7host sets it by its debug menu (F2, S: the NPCs put where their
schedules have them then) before each spot, and writes its NPCs then (the script step "npcs");
u7engine starts from the same game: the save's files and those NPCs, imported, at its clock. u7host teleports by
its debug menu (F2, T, D, x, y, z) and saves a shot, a run from the save for each spot (what
happens at one, a fight, is not carried to the next);
u7engine draws each with --avatar --from x,y,z, standing for --frames frames (140, about
9.5 seconds, as long as u7host plays from writing its NPCs to its shot), the last kept. Out: <name>.png (u7host left, engine right,
doubled) and report.txt, the spots by how many pixels differ. People may still differ (u7host
walks them a few seconds more, and teleports the party with the avatar), so read the pictures;
the count only says where to look first.
"""
import argparse
import glob
import os
import shutil
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.path.join(HERE, "build-host", "u7host")
ENGINE = os.path.join(HERE, "build-host", "u7engine")


def npc_spots(data, count):
    """count NPCs' places from the engine's NPC.DAT, level 0, spread out."""
    path = None
    for sub in ("ENGINE", "GAMEDAT"):
        p = os.path.join(data, sub, "NPC.DAT")
        if os.path.exists(p):
            path = p
            break
    if path is None:
        sys.exit("no NPC.DAT in " + data)
    b = open(path, "rb").read()
    n = struct.unpack_from("<hh", b, 0)
    total, at, places = n[0] + n[1], 4, []
    for i in range(total):
        rec = b[at:at + 117]
        at += 117
        if len(rec) < 117:
            break
        tf, ref = struct.unpack_from("<H", rec, 2)[0], struct.unpack_from("<H", rec, 14)[0]
        if ref != 0 and tf & 0x3ff and struct.unpack_from("<H", rec, 4)[0] != 0:
            depth = 0  # its contents: levels of 6, 12 or 18-byte items, each ended by 0 or 1
            while True:
                l = b[at]
                at += 1
                if l in (0, 1):
                    if depth == 0:
                        break
                    depth -= 1
                    continue
                item = b[at:at + l]
                at += l
                if l >= 12 and struct.unpack_from("<H", item, 4)[0] != 0:
                    depth += 1
        status = struct.unpack_from("<H", rec, 16)[0]
        if ref == 0 or tf & 0x3ff == 0 or status & 0x8000:
            continue
        x, y, z = rec[6] % 12 * 256 + rec[0], rec[6] // 12 * 256 + rec[1], rec[9] >> 4
        if z == 0:
            places.append(("npc%03d" % i, x, y, 0))
    chosen = []
    for p in places:
        if all(max(abs(p[1] - c[1]), abs(p[2] - c[2])) >= 48 for c in chosen):
            chosen.append(p)
        if len(chosen) == count:
            break
    return chosen


def host_script(spots, hour):
    lines, t = [], 12000
    for name, x, y, z in spots:
        # the hour (day 0), the NPCs put where their schedules have them then; then the spot
        lines.append("%d key f2" % t)
        lines.append("%d key s" % (t + 1000))
        u = t + 1500
        for value in (hour, 0):
            for ch in str(value):
                lines.append("%d key %s" % (u, ch))
                u += 100
            lines.append("%d key enter" % u)
            u += 500
        lines.append("%d key x" % u)
        # its NPCs then, for the engine to start from (the same state)
        lines.append("%d npcs NPC.DAT" % (u + 500))
        t = u + 1000
        lines.append("%d key f2" % t)
        lines.append("%d key t" % (t + 1000))
        lines.append("%d key d" % (t + 2000))
        u = t + 2500
        for value in (x, y, z):
            for ch in str(value):
                lines.append("%d key %s" % (u, ch))
                u += 100
            lines.append("%d key enter" % u)
            u += 500
        for k in range(3):
            lines.append("%d key x" % (u + k * 500))
        lines.append("%d shot %s.PPM" % (u + 6000, name.upper()))
        t = u + 7000
    lines.append("%d quit" % (t + 1000))
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("start")
    ap.add_argument("data")
    ap.add_argument("out")
    ap.add_argument("--spots")
    ap.add_argument("--npcs", type=int, default=0)
    ap.add_argument("--hour", type=int, default=12)
    ap.add_argument("--frames", type=int, default=140)
    a = ap.parse_args()

    if a.spots:
        spots = []
        for line in open(a.spots):
            w = line.split("#")[0].split()
            if len(w) >= 3:
                spots.append((w[0], int(w[1]), int(w[2]), int(w[3]) if len(w) > 3 else 0))
    else:
        spots = npc_spots(a.data, a.npcs or 24)
    os.makedirs(a.out, exist_ok=True)
    work = os.path.join(a.out, "host")
    rows = []
    for spot in spots:
        name, x, y, z = spot
        # u7host from the save each time: what happened at one spot (a fight) left out of the next
        if os.path.isdir(work):
            shutil.rmtree(work)
        shutil.copytree(a.start, work)
        open(os.path.join(work, "TEST.SCR"), "w").write(host_script([spot], a.hour))
        with open(os.path.join(a.out, "host.log"), "a") as log:
            subprocess.run(["timeout", "-s", "KILL", "120", HOST, "--data", work, "--lockstep", "--script",
                            "TEST.SCR", "--program", "u7", "p", os.fsdecode(b"ABCD\xff")], stdout=log,
                           stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=a.out)
        # the engine's game: the save's files (a region's newer copy, .$$$, in its place) and the
        # NPCs u7host wrote at the hour, imported (core/engine.h, e_imported)
        game = os.path.join(a.out, "engine")
        if os.path.isdir(game):
            shutil.rmtree(game)
        os.makedirs(os.path.join(game, "GAMEDAT"))
        for sub in ("STATIC", "ENGINE"):
            os.symlink(os.path.abspath(os.path.join(a.data, sub)), os.path.join(game, sub))
        saved = os.path.join(a.start, "GAMEDAT")
        for f in os.listdir(saved):
            if not f.endswith(".$$$"):
                newer = os.path.join(saved, f + ".$$$")
                shutil.copy(newer if os.path.exists(newer) else os.path.join(saved, f),
                            os.path.join(game, "GAMEDAT", f))
        npcs = os.path.join(work, "GAMEDAT", "NPC.DAT")
        if os.path.exists(npcs):
            shutil.copy(npcs, os.path.join(game, "GAMEDAT"))
        shot = os.path.join(a.out, name + ".host.ppm")
        if os.path.exists(os.path.join(work, name.upper() + ".PPM")):
            shutil.move(os.path.join(work, name.upper() + ".PPM"), shot)
        prefix = os.path.join(a.out, "e-" + name)
        cmd = [ENGINE, os.path.join(game, ""), "0", "0", "--avatar", "--from", "%d,%d,%d" % (x, y, z),
               "--walk", "0", "0", str(a.frames), "--every", str(a.frames), "--out", prefix]
        subprocess.run(["timeout", "-s", "KILL", "120"] + cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       stdin=subprocess.DEVNULL, cwd=game)
        drawn = sorted(glob.glob(glob.escape(prefix) + ".[0-9]*.ppm"))
        mine = drawn[-1] if drawn else prefix + ".none"
        for other in drawn[:-1]:
            os.remove(other)
        if not os.path.exists(shot) or not os.path.exists(mine):
            rows.append((10 ** 9, name, x, y, "missing " + ("host" if not os.path.exists(shot) else "engine")))
            continue
        r = subprocess.run(["magick", "compare", "-metric", "AE", shot, mine, "null:"], capture_output=True, text=True)
        try:
            ae = int(float(r.stderr.split()[0]))
        except (ValueError, IndexError):
            ae = -1
        subprocess.run(["magick", shot, mine, "+append", "-scale", "200%", os.path.join(a.out, name + ".png")])
        os.remove(mine)
        os.remove(shot)
        rows.append((ae, name, x, y, ""))
    rows.sort(reverse=True)
    for d in (work, os.path.join(a.out, "engine")):
        if os.path.isdir(d):
            shutil.rmtree(d)
    with open(os.path.join(a.out, "report.txt"), "w") as f:
        for ae, name, x, y, note in rows:
            f.write("%-10s %5d,%-5d %6s %s\n" % (name, x, y, ae if ae < 10 ** 9 else "-", note))
    print(open(os.path.join(a.out, "report.txt")).read(), end="")


if __name__ == "__main__":
    main()
