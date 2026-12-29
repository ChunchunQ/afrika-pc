#!/usr/bin/env python3
"""PS3 disc image reader (Afrika, BLUS-30399).

    python ps3disc.py info    game.iso [--key disc.dkey]
    python ps3disc.py extract game.iso --key disc.dkey --out game\\disc [--all]

A full disc dump keeps the disc's own encryption: the region table in sector 0 lists the plain areas, everything between
them is AES-128-CBC per 2048-byte sector, IV = the sector number. The key belongs to the disc; the player's dump tool
writes it as a .dkey file (32 hex digits, or 16 raw bytes). This file holds no key and looks for none.
A dump that is already decrypted needs no --key. PS3_UPDATE (console firmware) is left out unless --all.
"""
import argparse
import os
import re
import struct
import sys

SEC = 2048
CHUNK = 512                                     # sectors per read


def load_key(path):
    raw = open(path, "rb").read()
    if len(raw) == 16:
        return raw
    text = raw.decode("ascii", "ignore").strip()
    if not re.fullmatch(r"[0-9a-fA-F]{32}", text):
        sys.exit(f"{path}: not a disc key (want 32 hex digits or 16 bytes)")
    return bytes.fromhex(text)


class Disc:
    def __init__(self, path, key=None):
        self.f = open(path, "rb")
        self.sectors = os.path.getsize(path) // SEC
        head = self.f.read(SEC)
        n = struct.unpack(">I", head[:4])[0]
        if not 1 <= n <= 64:
            sys.exit("no PS3 region table in sector 0: not a PS3 disc image")
        v = struct.unpack(f">{2 * n}I", head[8:8 + 8 * n])
        self.plain = [(v[2 * i], v[2 * i + 1]) for i in range(n)]       # inclusive
        self.key = key
        self.files = {}
        self._walk_root()

    def is_plain(self, s):
        return any(a <= s <= b for a, b in self.plain)

    def raw(self, sector, count):
        self.f.seek(sector * SEC)
        return self.f.read(count * SEC)

    def read(self, sector, count):
        data = self.raw(sector, count)
        if self.key is None:
            return data
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        out = bytearray(data)
        for i in range(len(data) // SEC):
            if self.is_plain(sector + i):
                continue
            iv = struct.pack(">QQ", 0, sector + i)
            d = Cipher(algorithms.AES(self.key), modes.CBC(iv)).decryptor()
            out[i * SEC:(i + 1) * SEC] = d.update(data[i * SEC:(i + 1) * SEC]) + d.finalize()
        return bytes(out)

    def _walk_root(self):
        pvd = self.raw(16, 1)
        if pvd[1:6] != b"CD001":
            sys.exit("no ISO 9660 volume")
        self._walk(struct.unpack("<I", pvd[158:162])[0], struct.unpack("<I", pvd[166:170])[0], "")

    def _walk(self, lba, size, path):
        d = self.raw(lba, (size + SEC - 1) // SEC)[:size]
        o = 0
        while o < size:
            ln = d[o]
            if ln == 0:
                o = (o // SEC + 1) * SEC
                continue
            e = d[o:o + ln]
            name = e[33:33 + e[32]]
            if name not in (b"\0", b"\1"):
                child = path + "/" + name.decode("latin1").split(";")[0]
                el, es = struct.unpack("<I", e[2:6])[0], struct.unpack("<I", e[10:14])[0]
                if e[25] & 2:
                    self._walk(el, es, child)
                else:                                    # a file over 4 GB has several records
                    self.files.setdefault(child, []).append((el, es))
            o += ln

    def head(self, name, n=16):
        return self.read(self.files[name][0][0], 1)[:n]

    def state(self):
        """plain / encrypted / wrong key, judged by the SELF magic of EBOOT.BIN."""
        eb = next((n for n in self.files if n.upper().endswith("/USRDIR/EBOOT.BIN")), None)
        if not eb:
            return "no EBOOT.BIN"
        if self.head(eb, 4) == b"SCE\0":
            return "readable"
        return "wrong key" if self.key else "encrypted: needs the disc key"

    def extract(self, out, everything=False):
        for name, parts in self.files.items():
            if name.startswith("/PS3_UPDATE/") and not everything:
                continue
            dst = os.path.join(out, *name.strip("/").split("/"))
            if any(p in ("", ".", "..") or re.search(r'[\\:*?"<>|]', p) for p in name.strip("/").split("/")):
                sys.exit(f"odd file name on the disc: {name!r}")
            total = sum(s for _, s in parts)
            if os.path.exists(dst) and os.path.getsize(dst) == total:
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst + ".part", "wb") as f:
                for lba, size in parts:
                    left, s = size, lba
                    while left:
                        n = min(CHUNK, (left + SEC - 1) // SEC)
                        b = self.read(s, n)[:left]
                        if not b:
                            sys.exit(f"{name}: the image ends too early")
                        f.write(b)
                        left -= len(b)
                        s += n
            os.replace(dst + ".part", dst)
            print(f"{total:>12} {name}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["info", "extract"])
    ap.add_argument("iso")
    ap.add_argument("--key")
    ap.add_argument("--out")
    ap.add_argument("--all", action="store_true")
    a = ap.parse_args()
    d = Disc(a.iso, load_key(a.key) if a.key else None)
    st = d.state()
    print(f"files {len(d.files)}, plain areas {d.plain}, sectors {d.sectors}, state: {st}")
    if a.cmd == "extract":
        if st != "readable":
            sys.exit("not extracted: " + st)
        if not a.out:
            sys.exit("--out is missing")
        d.extract(a.out, a.all)
    return 0 if st == "readable" else 2


if __name__ == "__main__":
    sys.exit(main())
