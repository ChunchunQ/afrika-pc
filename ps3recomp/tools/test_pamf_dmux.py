#!/usr/bin/env python3
"""Builds and runs libs/codec/tests/test_pamf_dmux.c (POSIX hosts)."""
import os, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
if not cc or os.name == "nt": print("skip test_pamf_dmux: no POSIX compiler"); sys.exit(0)
with tempfile.TemporaryDirectory() as td:
    exe = os.path.join(td, "t")
    r = subprocess.run([cc, "-std=gnu17", "-O1", "-w", "-I" + os.path.join(ROOT, "include"), "-include", "stdatomic.h", "-o", exe,
                        os.path.join(ROOT, "libs/codec/tests/test_pamf_dmux.c"), "-lpthread"])
    sys.exit(r.returncode or subprocess.run([exe] + sys.argv[1:]).returncode)
