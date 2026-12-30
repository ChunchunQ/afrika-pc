# Afrika for PC

Afrika, the 2008 photo safari for PlayStation 3, running natively on Windows. The game's own code is statically recompiled with
[ps3recomp](https://github.com/sp00nznet/ps3recomp) and drawn with Direct3D 12. No emulator runs beside it.

![On the savanna](docs/img/savanna.jpg)

## Play it

**Download the ready build under [Releases](https://github.com/ChunchunQ/afrika-pc/releases)** (Windows 10 / 11), the same
file as on [the game's page](https://nobkonline.com/afrika/how-to-play/). It is the complete port, with
everything from [NOBK Online](https://nobkonline.com/): sign-in, the World Gallery in place of the one Sony closed, friends, achievements,
the settings panel (F1), Turkish texts and automatic updates.

**You need your own Afrika disc for PlayStation 3, US version (BLUS-30399)**, as an image with the key file your dump tool wrote beside it.
This project contains no game files and no console keys. Please do not ask for them here.

1. Unpack the zip on a drive with about 19 GB free and start `Afrika.exe`.
2. Choose your image (`.iso`) and its key (`.dkey`).
3. Press Set up. It takes 5 to 15 minutes, once, and needs the internet: RPCS3 is fetched to read the game's program, and removed again.

An 8-core processor is recommended for 60 frames per second in the savanna; 3x and 4x resolution want a graphics card with 8 GB or more.

The source here leaves out the code that signs in and talks to NOBK Online's servers, for the safety of the players' accounts. What you build
from it yourself plays offline; for the online features use the build under Releases.

## What it does

- Up to 4x the original resolution, with sharper shadow maps, and 30 to 240 frames per second. The game keeps its speed at every rate.
- Ultrawide: more of the savanna at the sides, and a wider field of view if you like.
- NVIDIA DLSS, AMD FSR 1 and FSR 3 with frame generation, MSAA, anisotropic filtering, HDR output.
- Light, shadows, glow and depth of field can be set while you play.
- Every photograph you take is also saved in your Pictures folder, as large as the game draws it.
- Keyboard and mouse: the mouse turns the view by itself, on foot, in the jeep, through the camera and the binoculars, with its own speed.
- Xbox, PlayStation or keyboard buttons in the game's own menus and in what people tell you. Controllers go through SDL 3, DualSense and DualShock 4 included.

| | |
|---|---|
| ![Main menu](docs/img/menu.jpg) | ![Base camp](docs/img/camp.jpg) |
| ![Through the binoculars](docs/img/binoculars.jpg) | ![Through the camera](docs/img/camera.jpg) |

1280 x 720 as the console drew it, and 3x with sharper shadows:

![1x and 3x](docs/img/compare.jpg)

## Build it

See [BUILDING.md](BUILDING.md).

| Path | What |
|---|---|
| `port/afrika/` | what is made for this game |
| `port/offline/` | settings file, start, crash reports |
| `ps3recomp/` | the recompiler and the console's system, with the changes the port needs |
| `tools/` | from your disc to the exe |

## Credits and licences

- This port: MIT ([LICENSE](LICENSE)).
- [ps3recomp](https://github.com/sp00nznet/ps3recomp) by Ned Heller (sp00nznet), MIT, in the version of
  [soyjxck](https://github.com/soyjxck/ps3recomp). Everyone who worked on it: [CONTRIBUTORS.md](ps3recomp/CONTRIBUTORS.md).
- [RPCS3](https://rpcs3.net/) reads the game's program once at set-up, and its research made much of ps3recomp possible.
- FFmpeg, AMD FidelityFX, SMAA, at3_standalone and others: their licences are beside them in `ps3recomp/third_party`.

Afrika is a trademark and copyright of Sony Interactive Entertainment and its licensors. This project is not affiliated with or endorsed by them.
