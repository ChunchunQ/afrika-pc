#!/usr/bin/env python3
"""Afrika: from the decrypted game program to a built exe, one step after the other. Run by build.bat.

    python prepare.py [--only-report]

Wants game\\EBOOT.ELF (the decrypted program of the player's own disc). Writes everything under build\\ (never in git):
out\\ (functions, imports), report.txt (which console services the game calls and which of them the base answers),
recompiled\\ (lifted C++), then configures and builds the exe with the base's project template.
"""
import json
import os
import re
import shutil
import struct
import subprocess
import sys

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.join(TOP, "ps3recomp")
ELF = os.path.join(TOP, "game", "EBOOT.ELF")
B = os.path.join(TOP, "build", "afrika")
if "--elf" in sys.argv:                 # another program through the same steps, e.g. --elf game\\x.elf (build\\x)
    ELF = os.path.abspath(sys.argv[sys.argv.index("--elf") + 1])
    B = os.path.join(TOP, "build", os.path.splitext(os.path.basename(ELF))[0])
NAME = os.path.splitext(os.path.basename(ELF))[0]
OUT, REC = os.path.join(B, "out"), os.path.join(B, "recompiled")


def code_end(path):
    """End of the last executable section. PS3 programs keep constants and SPU programs in the same loaded segment as the
    code; without this limit the lifter takes that data for code (sgx_preview: 232 MB of C++ instead of a few)."""
    d = open(path, "rb").read()
    off = struct.unpack(">Q", d[0x28:0x30])[0]
    size, n = struct.unpack(">2H", d[0x3A:0x3E])
    end = 0
    for i in range(n):
        s = d[off + i * size:off + i * size + 64]
        if len(s) == 64 and struct.unpack(">Q", s[8:16])[0] & 4:
            a, _, z = struct.unpack(">3Q", s[16:40])
            end = max(end, a + z)
    return end


def run(*cmd):
    print(">", " ".join(map(str, cmd)), flush=True)
    r = subprocess.run(list(map(str, cmd)))
    if r.returncode:
        sys.exit(f"stopped: exit code {r.returncode}")


def report(nids_cpp):
    imports = json.load(open(os.path.join(OUT, NAME + ".imports.json")))
    known = {int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{8})", open(nids_cpp, encoding="utf-8", errors="replace").read())}
    pp = os.path.join(BASE, "runtime", "ppu")            # the boot layer answers some calls itself, outside the table
    for n in os.listdir(pp):
        if n.endswith((".cpp", ".c", ".h")):
            known |= {int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{8})", open(os.path.join(pp, n), encoding="utf-8", errors="replace").read())}
    libs = {}
    for i in imports:
        a = libs.setdefault(i["library"], [0, []])
        a[0] += 1
        if int(i["nid"], 16) not in known:
            a[1].append(i["nid"])
    miss = sum(len(m) for _, m in libs.values())
    lines = [f"{len(imports)} imports in {len(libs)} libraries, {miss} with no handler in the base", ""]
    for lib, (n, m) in sorted(libs.items()):
        lines.append(f"{lib:<26}{n:>4}" + (f"   no handler: {' '.join(m)}" if m else ""))
    text = "\n".join(lines)
    open(os.path.join(B, "report.txt"), "w").write(text + "\n")
    print(text, flush=True)


def jobs():
    """The game's programs for the SPUs that a job chain starts: cut out of the ELF (port/afrika/spu_jobs.json: name, place, size) and lifted."""
    src, out = os.path.join(B, "spujobs"), os.path.join(B, "spujobs_c")
    os.makedirs(src, exist_ok=True)
    elf = open(ELF, "rb").read()
    for name, (at, size) in json.load(open(os.path.join(TOP, "port", "afrika", "spu_jobs.json"))).items():
        with open(os.path.join(src, f"spujob_{name}_{size}.bin"), "wb") as f: f.write(elf[int(at, 16):int(at, 16) + size])
    table = os.path.join(TOP, "port", "afrika", "spu_entries.json")      # functions the lifter cannot see
    entries = ["--entries", table]
    run(sys.executable, os.path.join(BASE, "tools", "lift_spurs_jobs.py"), "--jobs", src, "--out", out, *entries)
    # job modules inside the ELF that a job manager streams to the SPUs (WWS): without them the SPU interpreter runs them, ~20x slower
    env = dict(os.environ)
    if entries:
        env["LBP_JOBMOD_EXTRA_FUNCS"] = ",".join(x for k, v in json.load(open(table)).items() if k.startswith("jobmod_") for x in v)
    subprocess.run([sys.executable, os.path.join(BASE, "tools", "lift_jobmods.py"), "--engine-elf", ELF, "--out", out], env=env)   # a game may have none
    run(sys.executable, os.path.join(TOP, "tools", "spu_regions_all.py"), out, ELF, *entries)
    return out


def main():
    if not os.path.exists(ELF):
        sys.exit(f"missing: {ELF}\nThe decrypted EBOOT.ELF goes there.")
    h = open(ELF, "rb").read(20)
    if h[:4] == b"SCE\0":
        sys.exit("game\\EBOOT.ELF is still the encrypted SELF; it has to be the decrypted ELF.")
    if h[:4] != b"\x7fELF" or h[4] != 2 or h[5] != 2 or struct.unpack(">H", h[18:20])[0] != 21:
        sys.exit("game\\EBOOT.ELF is not a PS3 (big-endian PowerPC64) ELF.")
    end = code_end(ELF)
    if not end:
        sys.exit("no section table in the ELF: the end of the code has to be found by hand first (--code-end)")
    print(f"code ends at 0x{end:08X}")
    shutil.rmtree(REC, ignore_errors=True)                # a relift may write fewer files than the last one
    os.makedirs(REC, exist_ok=True)
    py, t = sys.executable, os.path.join(BASE, "tools")
    nids = os.path.join(REC, "ppu_hle_nids.cpp")
    run(py, os.path.join(t, "ppu_loader.py"), ELF, "-o", OUT)
    run(py, os.path.join(t, "gen_hle_nids.py"), "--all", "--out", nids)
    report(nids)
    if "--only-report" in sys.argv:
        return
    run(py, os.path.join(t, "ppu_lifter.py"), ELF, "--functions", os.path.join(OUT, NAME + ".functions.json"),
        "--hle-stubs", os.path.join(OUT, NAME + ".imports.json"), "--code-end", hex(end), "-o", REC, "-j", "4", "--chunk-lines", "50000")   # small files: 600,000 lines needs several GB per compiler
    configure_and_build(jobs())


def port_extension():
    return ["-DPORT_EXTENSIONS=" + os.path.join(TOP, "port", "port.cmake").replace("\\", "/")]


def inserts():
    """The game's own calls out of the lifted code (port/afrika/inserts.json)."""
    table = os.path.join(TOP, "port", "afrika", "inserts.json")
    if os.path.exists(table):
        run(sys.executable, os.path.join(TOP, "tools", "lift_inserts.py"), REC, table)


def ffmpeg():
    """The decoder of the game's films: a "shared" build of FFmpeg 9 in tools/ffmpeg (include and bin). Without it the game stops at the first film."""
    inc = os.path.join(TOP, "tools", "ffmpeg", "include")
    need = [os.path.join(inc, "libavcodec", "avcodec.h")] + [os.path.join(TOP, "tools", "ffmpeg", "bin", f) for f in ("avutil-61.dll", "swresample-7.dll", "avcodec-63.dll")]
    if any(not os.path.exists(f) for f in need): sys.exit("missing: a shared build of FFmpeg 9 in tools\\ffmpeg (BUILDING.md):\n  " + "\n  ".join(f for f in need if not os.path.exists(f)))
    os.makedirs(os.path.join(B, "exe"), exist_ok=True)
    for name in ("avutil-61.dll", "swresample-7.dll", "avcodec-63.dll"):
        for d in ("ffmpeg/bin",):
            f, to = os.path.join(TOP, "tools", d, name), os.path.join(B, "exe", name)
            if os.path.exists(f):
                if not os.path.exists(to) or os.path.getsize(to) != os.path.getsize(f): shutil.copyfile(f, to)
                break
    return ["-DPS3RECOMP_FFMPEG_RUNTIME=ON", "-DPS3RECOMP_FFMPEG_INCLUDE_DIR=" + inc.replace("\\", "/")]


def vendors():
    """DLSS (NVIDIA DLSS SDK), DLSS frame generation (Streamline) and FSR 3 (FidelityFX SDK 2.4 "signedbin"): copies of the SDKs in <port>/_sdk/dlss,
    /streamline, /ffx, never in git. Without one of them its row says so in the log and another upscaler is used."""
    sdk, args = os.path.join(TOP, "_sdk"), []
    dll = {"dlss": ["nvngx_dlss.dll"], "streamline": ["sl.interposer.dll", "sl.common.dll", "sl.dlss_g.dll", "sl.reflex.dll", "sl.pcl.dll", "nvngx_dlssg.dll"],
           "ffx": ["amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll"]}
    for name, files in dll.items():
        have = {}
        for d, _, fs in os.walk(os.path.join(sdk, name)):
            for f in fs:
                if f in files and not ("debug" in d.lower() or os.sep + "dev" in d.lower() or "development" in d.lower()): have[f] = os.path.join(d, f)
        for f in files:
            if f not in have: print(f"no _sdk/{name}: {f}"); continue
            to = os.path.join(B, "exe", f)
            os.makedirs(os.path.dirname(to), exist_ok=True)
            if not os.path.exists(to) or os.path.getsize(to) != os.path.getsize(have[f]): shutil.copyfile(have[f], to)
    for name, header, var in (("dlss", "nvsdk_ngx.h", "PS3RECOMP_DLSS_SDK"), ("streamline", "sl.h", "PS3RECOMP_STREAMLINE_SDK")):
        if os.path.exists(os.path.join(sdk, name, "include", header)): args.append(f"-D{var}=" + os.path.join(sdk, name).replace("\\", "/"))
    # SDL 3 (its own SDL3-devel-<version>-VC.zip unpacked as _sdk/sdl3): every controller, a DualSense or DualShock 4 without Steam Input too. Without it: XInput.
    sdl, f = os.path.join(sdk, "sdl3"), os.path.join(B, "exe", "SDL3.dll")
    if os.path.exists(os.path.join(sdl, "cmake", "SDL3Config.cmake")):
        shutil.copyfile(os.path.join(sdl, "lib", "x64", "SDL3.dll"), f)
        args += ["-DPS3RECOMP_PAD_SDL3=ON", "-DSDL3_DIR=" + os.path.join(sdl, "cmake").replace("\\", "/")]
    return args


def configure_and_build(spu_jobs):
    inserts()
    exe = os.path.join(B, "exe")
    run("cmake", "-S", os.path.join(BASE, "templates", "project"), "-B", exe, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl",
        f"-DPS3RECOMP_DIR={BASE}", f"-DRECOMP_DIR={REC}", f"-DPORT_SPU_INPUTS={ELF}", f"-DSPU_DIR={os.path.join(B, 'spu')}",
        f"-DPORT_SPU_JOBS={spu_jobs}", "-DPS3RECOMP_X86_LEVEL=x86-64-v3", *port_extension(), *ffmpeg(), *vendors())   # AVX2: port/offline/cpu_check.cpp says so on an older processor
    run("cmake", "--build", exe, "-j", os.environ.get("JOBS", str(max(1, (os.cpu_count() or 4) // 2))))
    print("built:", exe)


if __name__ == "__main__":
    if "--jobs-only" in sys.argv:           # new SPU jobs, same game code: no relift of the program
        run(sys.executable, os.path.join(BASE, "tools", "gen_hle_nids.py"), "--all", "--out", os.path.join(REC, "ppu_hle_nids.cpp"))   # calls the runtime gained since
        configure_and_build(jobs())
    else:
        main()
