#!/usr/bin/env python3
"""Your own disc image -> the files the port is made from.

    python tools\\get_game.py Afrika.iso --key Afrika.dkey --rpcs3 C:\\rpcs3\\rpcs3.exe

  game\\disc       the disc's files (about 18 GB; the console's firmware is left out)
  game\\EBOOT.ELF  the game's program, decrypted by RPCS3's own --decrypt. No key of the console is in this repository.
--key: the .dkey file your dump tool wrote beside the image; an image that is decrypted already needs none."""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

import ps3disc

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROGRAM = "25da6e266684940792a85e6df3d222e62dfe4bf988b98ae1383999bffb7e31bb"      # SHA-256 of the program this port is made from


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso"); ap.add_argument("--key"); ap.add_argument("--rpcs3", required=True)
    a = ap.parse_args()
    if not os.path.isfile(a.rpcs3): sys.exit("not there: " + a.rpcs3)
    disc = os.path.join(TOP, "game", "disc")
    d = ps3disc.Disc(a.iso, ps3disc.load_key(a.key) if a.key else None)
    if d.state() != "readable": sys.exit("the image cannot be read: " + d.state())
    if "/PS3_GAME/PARAM.SFO" not in d.files: sys.exit("not a PS3 game disc")
    d.extract(disc)
    if b"BLUS30399" not in open(os.path.join(disc, "PS3_GAME", "PARAM.SFO"), "rb").read(): sys.exit("another disc: Afrika, BLUS-30399 (US) is needed")
    # what the game would install to the console's hard disk
    a_arc, b_arc = os.path.join(disc, "PS3_GAME", "USRDIR", "A.ARC"), os.path.join(disc, "game", "BLUS30399", "USRDIR", "a.arc")
    if not os.path.exists(b_arc):
        os.makedirs(os.path.dirname(b_arc), exist_ok=True)
        try: os.link(a_arc, b_arc)
        except OSError: shutil.copyfile(a_arc, b_arc)                 # a drive without hard links
    with tempfile.TemporaryDirectory() as t:
        shutil.copyfile(os.path.join(disc, "PS3_GAME", "USRDIR", "EBOOT.BIN"), os.path.join(t, "EBOOT.BIN"))
        subprocess.run([os.path.abspath(a.rpcs3), "--headless", "--decrypt", os.path.join(t, "EBOOT.BIN")], cwd=os.path.dirname(os.path.abspath(a.rpcs3)))
        elf = next((os.path.join(t, f) for f in os.listdir(t) if f.lower() == "eboot.elf"), None)
        if not elf: sys.exit("RPCS3 did not make the program")
        if hashlib.sha256(open(elf, "rb").read()).hexdigest() != PROGRAM: sys.exit("the program on this disc is another version than the one this port is made from")
        shutil.copyfile(elf, os.path.join(TOP, "game", "EBOOT.ELF"))
    print("ready: now build.bat")


main()
