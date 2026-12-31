#!/usr/bin/env python3
"""List of the shaders that comes with the port: runtime/src/hle/gx/metal_effects.zst.

    tools/make_effects_list.py [--out FILE] metal_pipelines.bin...

Joins the lists that the native Metal renderer writes (metal_pipelines.bin in the data folder of the game). One record: how to blend,
and the text of the two shaders as tev_shader_gen.cpp writes it. No texture, model or code of the game. To make it again after a change
of the generator (the old records are then useless, never wrong):

  * recordings: NJ_METALPRE=record NJ_GRAPHICS=metal-native HOME=<empty folder> FifoReplay recording.dff out 0 6
  * every room, without a window, with a test build: NJ_HEADLESS=1 NJ_OFFSCREEN=1 NJ_TOUR_SPIN=1 and a tour.txt (dev_tour.cpp)

Needs the zstd command."""
import argparse
import pathlib
import struct
import subprocess

RECORD = struct.Struct("<3I8I4xQ")
MAGIC = 0x314C504E
DETAILED, SOLID = 2, 8


def read(path):
    data, at, texts = pathlib.Path(path).read_bytes(), 0, {}
    while at + RECORD.size <= len(data):
        magic, vs, fs, *blend, program = RECORD.unpack_from(data, at)
        if magic != MAGIC or at + RECORD.size + vs + fs > len(data):
            break
        at += RECORD.size
        if vs or fs:
            texts[program] = (data[at:at + vs], data[at + vs:at + vs + fs])
            at += vs + fs
        if program in texts:
            yield texts[program], tuple(blend)


def main():
    here = pathlib.Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=here / "runtime/src/hle/gx/metal_effects.zst")
    ap.add_argument("lists", nargs="+")
    a = ap.parse_args()
    found = {}   # program -> blends
    for path in a.lists:
        before = sum(map(len, found.values()))
        n = 0
        for text, blend in read(path):
            n += 1
            found.setdefault(text, set()).add(blend)
            if blend[0] & DETAILED:   # the same with the original characters
                found[text].add((blend[0] & ~DETAILED,) + blend[1:])
        print(f"{path}: {n}, new {sum(map(len, found.values())) - before}")
    out = bytearray()
    for k, (text, blends) in enumerate(sorted(found.items())):
        for i, blend in enumerate(sorted(blends)):
            vs, fs = text if i == 0 else (b"", b"")
            out += RECORD.pack(MAGIC, len(vs), len(fs), *blend, k + 1) + vs + fs
    packed = subprocess.run(["zstd", "-19", "--ultra", "-22", "-c", "--content-size", f"--stream-size={len(out)}"], input=bytes(out), stdout=subprocess.PIPE, check=True).stdout
    pathlib.Path(a.out).write_bytes(packed)
    print(f"{sum(map(len, found.values()))} pipelines, {len(found)} programs, {len(out)} bytes, {len(packed)} packed")


if __name__ == "__main__":
    main()
