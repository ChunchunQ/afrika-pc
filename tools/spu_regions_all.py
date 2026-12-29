#!/usr/bin/env python3
"""The SPU programs of a game compiled a second time as whole functions (tools/spu_regions.py), with their hooks in the lifted code.

    spu_regions_all.py <spujobs_c> <EBOOT.ELF> [--entries file.json] [--skip name,name]

After tools/lift_spurs_jobs.py and tools/lift_jobmods.py, which write <spujobs_c>/<name>/spu_recomp.c. The lifter keeps every register in memory and
computes floats step by step; a region keeps them in the processor, several times as fast. PS3_SPU_REGIONS=0 turns them off to compare.
All of it is generated from the game: never in git.
"""
import argparse, json, os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ps3recomp", "tools"))
from wrap_spu_elf import wrap
from build_spu_workloads import compile_regions
from lift_jobmods import elf_load_segments

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("dir"); ap.add_argument("elf"); ap.add_argument("--entries"); ap.add_argument("--skip", default="")
a = ap.parse_args()
entries = json.load(open(a.entries)) if a.entries else {}
skip = set(a.skip.split(","))
mods = os.path.join(a.dir, "jobmods_manifest.json")
for m in json.load(open(mods)) if os.path.exists(mods) else []:            # job modules inside the ELF: their image is not kept by the lift
    for va, blob in elf_load_segments(open(a.elf, "rb").read()):
        if va <= m["ea"] < va + len(blob):
            raw = blob[m["ea"] - va:m["ea"] - va + m["size"]]
            open(os.path.join(a.dir, m["name"], "image.elf"), "wb").write(wrap(raw, base=m["base"], entry=m["entry"]))
for name in sorted(os.listdir(a.dir)):
    d = os.path.join(a.dir, name)
    elf, src = os.path.join(d, "image.elf"), os.path.join(d, "spu_recomp.c")
    if name in skip or not (os.path.exists(elf) and os.path.exists(src)):
        continue
    jumps = entries.get("jumps", {}).get(name, [])             # where its computed jumps go (runtime: SPU_IB_TARGETS)
    compile_regions(elf, d, src, name + "_", ",".join(dict.fromkeys(entries.get(name, []) + jumps)), False, ",".join(jumps))
