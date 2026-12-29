# Building

What comes out runs offline and needs the game's files from your own disc: **Afrika for PlayStation 3, US version (BLUS-30399)**. Other
versions have another program and are refused.

## What you need

- Windows 10 or 11, a processor with AVX2, about 20 GB for the game's files and 5 GB for the build
- [Visual Studio 2022 or newer](https://visualstudio.microsoft.com/) with "Desktop development with C++" (it brings CMake and Ninja)
- [LLVM](https://github.com/llvm/llvm-project/releases) in `C:\Program Files\LLVM` (tested with 23.1.7)
- [Python 3.12](https://www.python.org/) in the PATH, with `pip install cryptography`
- A **shared** build of [FFmpeg 9](https://ffmpeg.org/download.html) for Windows, for the game's films: its `include` and `bin` folders into
  `tools\ffmpeg` (`avcodec-63.dll`, `avutil-61.dll`, `swresample-7.dll`)
- [RPCS3](https://rpcs3.net/): only its `--decrypt` is used, once, for the game's program
- An image of your disc (`.iso`), and the `.dkey` file your dump tool wrote beside it if the image is encrypted

Not needed, but without them a feature is missing:

| Put into | What | Without it |
|---|---|---|
| `_sdk\sdl3` | [SDL 3](https://github.com/libsdl-org/SDL/releases), the `SDL3-devel-...-VC.zip` | XInput controllers only |
| `_sdk\ffx` | the DLLs of [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 2.x (`amd_fidelityfx_*_dx12.dll`) | no FSR 3, no frame generation |
| `_sdk\dlss` | [NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS) | no DLSS |

## The steps

```bat
rem 1. your disc -> game\disc and game\EBOOT.ELF (10 to 20 minutes)
python tools\get_game.py Afrika.iso --key Afrika.dkey --rpcs3 C:\rpcs3\rpcs3.exe

rem 2. the game's code -> C++ -> build\afrika\exe\MyGameRecomp.exe
build.bat
```

Then start `build\afrika\exe\MyGameRecomp.exe`. The build takes a while: the game's program becomes some hundred MB of C++. `set JOBS=4` before
it uses fewer cores at once.

## Settings

`userdata\settings.txt` is written at the first start with every setting and its values. Save it while the game runs and the change counts at
once. The log is `userdata\log.txt`; a crash leaves a report in `userdata\crash`. Saves are in `build\afrika\gamedata`.

## Where things are

| Path | What |
|---|---|
| `port/afrika/` | what is made for this game: camera, light and shadow settings, kept meshes, sharp photographs, button pictures. `inserts.json` says where they are called from the game's code |
| `port/offline/` | the settings file, starting the exe, crash reports, a few of the game's maths functions by hand |
| `ps3recomp/` | the recompiler and the console's system in C and C++, with this port's changes (`[NOBK]`, mostly below `libs/video`) |
| `tools/` | from the disc to the exe |

Changed only C++? `cmake --build build\afrika\exe` is enough.
