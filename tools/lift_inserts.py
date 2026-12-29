#!/usr/bin/env python3
"""Calls from a game's lifted code into its own part of the exe (port/afrika/), put in after every lift.

    python lift_inserts.py <recompiled dir> <port/afrika/inserts.json>

inserts.json: [{"function": "001C7E90", "after": "func_00314688(ctx);", "call": "nobk_camera"}]. The one line of the lifted function that
contains "after" ("" = the function's first line) is followed by "nobk_camera(ctx);", with "return": true by "nobk_camera(ctx); return;"
(ours instead of the function), with "if": true by "if (nobk_camera(ctx)) return;". "function" may be a list. Anything not found exactly once stops the build:
the lifter's output changed, look at it again. Running it twice changes nothing.

{"setjmp": "00302CE0", "longjmp": "00302E04"}: the game's own two functions; every call of them takes the host's stack back too
(runtime/ppu/ppu_guest_jump.h). Without it a game that jumps out of an error (Lua, libpng) runs on in the wrong place."""
import glob
import json
import os
import re
import sys

MARK = "  /* [NOBK] */"


def apply(rec, table):
    want, jumps = {}, {}
    for i in json.load(open(table, encoding="utf-8")):
        if "setjmp" in i:
            jumps = {f" func_{i['setjmp'].upper()}(ctx);": f" NOBK_SETJMP(ctx, func_{i['setjmp'].upper()});", f" func_{i['longjmp'].upper()}(ctx);": f" NOBK_LONGJMP(ctx, func_{i['longjmp'].upper()});"}
            continue
        for f in [i["function"]] if isinstance(i["function"], str) else i["function"]:
            want.setdefault(f.upper(), []).append(i)
    seen = set()
    for path in sorted(glob.glob(os.path.join(rec, "ppu_recomp*.cpp"))):
        old = open(path, encoding="utf-8", errors="surrogateescape", newline="").read()
        nl = "\r\n" if "\r\n" in old[:2000] else "\n"
        lines = [l for l in old.split(nl) if MARK not in l]
        for a, b in jumps.items(): lines = [l.replace(a, b) if l.lstrip().startswith("ctx->lr =") else l for l in lines]
        jumped = any(" NOBK_SETJMP(" in l or " NOBK_LONGJMP(" in l for l in lines)
        out, calls, i = [], set(), 0
        while i < len(lines):
            m = re.match(r"(?:__attribute__\(\(weak\)\) )?void func_([0-9A-F]{8})\(ppu_context\* ctx\) \{$", lines[i])
            if not m or m[1] not in want:
                out.append(lines[i]); i += 1
                continue
            j = lines.index("}", i)
            body = lines[i:j + 1]
            for w in want[m[1]]:
                at = [0] if not w["after"] else [k for k, l in enumerate(body) if w["after"] in l]
                if len(at) != 1:
                    sys.exit(f"lift_inserts: func_{m[1]}: {len(at)} lines with {w['after']!r}, expected one")
                body.insert(at[0] + 1, f"    {w['call']}(ctx);{' return;' if w.get('return') else ''}{MARK}" if not w.get("if") else f"    if ({w['call']}(ctx)) return;{MARK}")
                calls.add(("int " if w.get("if") else "void ") + w["call"]); seen.add((m[1], w["call"], w["after"]))
            out += body
            i = j + 1
        if calls or jumped:
            at = max(k for k, l in enumerate(out[:200]) if l.startswith("#include")) + 1
            out[at:at] = [f'extern "C" {c}(ppu_context* ctx);{MARK}' for c in sorted(calls)] + ([f'#include "ppu_guest_jump.h"{MARK}'] if jumped else [])
        new = nl.join(out)
        if new != old:
            open(path, "w", encoding="utf-8", errors="surrogateescape", newline="").write(new)
            print("lift_inserts:", os.path.basename(path), ", ".join(sorted(calls) + ["jumps"] * jumped) or "cleaned")
    missing = [f"func_{f} {w['call']}" for f, l in want.items() for w in l if (f, w["call"], w["after"]) not in seen]
    if missing:
        sys.exit("lift_inserts: not in the lifted code: " + ", ".join(missing))


if __name__ == "__main__":
    apply(sys.argv[1], sys.argv[2])
