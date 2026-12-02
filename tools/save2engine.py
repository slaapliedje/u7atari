#!/usr/bin/env python3
"""A saved game of the original Black Gate, for the Jaguar engine.

  tools/save2engine.py <save> <STATIC dir> <out GAMEDAT dir>

<save> is a saved game, GAMEnn.U7 (the original's, or u7host's), or a GAMEDAT folder as the
original leaves it. Out: a GAMEDAT folder for the card's U7/ (in place of the new game's): the
save's own files, which hold the regions' items (the original writes every loaded region back
to its U7IREGxx when it saves), the flags, the party, the clocks, and NPC.DAT, which the save
does not hold: the original keeps its NPCs in U7NBUF.DAT and U7IBUF.DAT, raw buffers, so u7host
(build-host/u7host, the original's code) loads the save and writes NPC.DAT by the game's own
SaveNpcs (the script step "npcs"). The engine takes a GAMEDAT with an NPC.DAT as a played game:
its NPCs and items, and its flags, party, timers and clock (core/engine.h, e_imported).

The save and STATIC are only read.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.path.join(HERE, "build-host", "u7host")


def extract(save, to):
    """A Flex archive's files (13-byte names at their starts) into to."""
    b = open(save, "rb").read()
    count = struct.unpack_from("<I", b, 0x54)[0]
    for i in range(count):
        at, size = struct.unpack_from("<II", b, 0x80 + 8 * i)
        if size == 0:
            continue
        name = b[at:at + 13].split(b"\0")[0].decode("ascii")
        if not name or "/" in name or "\\" in name or name.startswith("."):
            sys.exit("%s: a bad name in entry %d" % (save, i))
        open(os.path.join(to, name), "wb").write(b[at + 13:at + size])


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__.strip().splitlines()[2].strip())
    save, static, out = sys.argv[1:]
    with tempfile.TemporaryDirectory() as tmp:
        files = os.path.join(tmp, "files")
        os.mkdir(files)
        if os.path.isdir(save):
            for name in os.listdir(save):
                if not name.endswith(".$$$") and os.path.isfile(os.path.join(save, name)):
                    shutil.copy(os.path.join(save, name), files)
        else:
            extract(save, files)
        if not os.path.exists(os.path.join(files, "U7NBUF.DAT")):
            sys.exit("%s: not a saved game (no U7NBUF.DAT)" % save)
        game = os.path.join(tmp, "game")
        os.mkdir(game)
        os.symlink(os.path.abspath(static), os.path.join(game, "STATIC"))
        shutil.copytree(files, os.path.join(game, "GAMEDAT"))
        open(os.path.join(game, "TEST.SCR"), "w").write("12000 npcs NPC.DAT\n13000 quit\n")
        r = subprocess.run(["timeout", "-s", "KILL", "120", HOST, "--data", game, "--lockstep", "--script",
                            "TEST.SCR", "--program", "u7", "p"], stdin=subprocess.DEVNULL, capture_output=True)
        npcs = os.path.join(game, "GAMEDAT", "NPC.DAT")
        if not os.path.exists(npcs):
            sys.stderr.write(r.stdout.decode("latin-1")[-2000:])
            sys.exit("u7host wrote no NPC.DAT")
        os.makedirs(out, exist_ok=True)
        for name in os.listdir(files):
            shutil.copy(os.path.join(files, name), out)
        shutil.copy(npcs, out)
    print("%s: %d files and NPC.DAT" % (out, len(os.listdir(out)) - 1))


if __name__ == "__main__":
    main()
