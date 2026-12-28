# Recomp Launcher

Turns your own, decrypted PlayStation 5 program into a Windows program, tuned for your processor and graphics card, and
starts it. The processor code runs natively; the graphics part translates the console's shaders and commands to Vulkan.

Built upon the work of AnyKyty, a fork of AnyPS5. Specific enhancements were implemented here for this specific game.

**No game data is included, and none may be added to this repository.** You need your own files.

# Testing Data [Version 0.1.0]

Tested and played on a 7800X3D, RTX 3080 10GB, 32GB DDR5 RAM.

Batting and pitching runs at a locked 60fps. Baserunning and fielding can run between 30-50 FPS. The biggest bottleneck is the crowd rendering.

<img width=40% alt="image" src="https://github.com/user-attachments/assets/b78bd5b4-6c86-4e7b-ab90-050553535a9d" />


## Use it

1. Download `recomp-launcher.zip` from the releases page and unpack it.
2. Start `recomp-launcher.exe`, choose the folder that holds your `eboot.bin`, press Build, then Play.

Nothing else has to be installed. [launcher/README.txt](launcher/README.txt) has the details.

| | Needed | Notes |
|---|---|---|
| System | Windows 10 or 11, 64 bit | |
| Processor | AVX2 (Intel 4th generation, AMD Zen, or newer) | the graphics part is compiled for the exact model |
| Graphics card | a driver with Vulkan 1.3, 8 GB or more recommended | developed and measured on NVIDIA only |
| Space | 1 GB for the launcher, 5 GB for a build | |

**AMD cards:** the code does not depend on NVIDIA, and the project it is based on reports titles running on AMD under
Linux. This version has not been tested on an AMD card under Windows. NVIDIA Reflex and DLSS are switched off there.
Reports are welcome.

## Game versions

The launcher and the runtime are not tied to one version of a program. The mods in the F10 menu are: they were made for
one title at content version 01.018.000. Before a mod touches the program's memory or code, it compares checksums
of a few short pieces of code with the ones it expects. In any other version or title they do not match, and the mod stays off ("not in
this game"). The speed work for particular shaders recognises them the same way and otherwise does nothing.

The source holds addresses and those checksums, but no code, shader or data files of any program. Do not add any,
and do not share a finished build: it contains the converted program.

## What is where

| Folder | Content |
|---|---|
| `launcher/` | the launcher (Rust), and the scripts that pack it with its toolkit |
| `core/kyty/` | the graphics part: shader translator and Vulkan renderer (Clang) |
| `core/libs/` | the console's system libraries, written anew (GCC) |
| `core/relinker/` | the converter from the console's program format to a Windows program |
| `docs/upstream/` | the readme of the project this is based on |

## Build it

GitHub builds the package on every push to `main` (Actions, "Build") and keeps it there for 14 days. A tag makes a release:

```sh
git tag v0.1.0
git push origin v0.1.0
```

On your own PC you need [WinLibs GCC 15.2](https://winlibs.com), LLVM 21.1.8, Rust, Python 3 and Git:

```sh
git submodule update --init --recursive --depth 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build --target kyty_gpu libs relinker
python launcher/package.py build <GCC folder> <LLVM folder>
```

The package is then in `launcher/package`.

## Credits and licence

Based on [AnyPS5-AnyKyty](https://github.com/klosixgaming-arch/AnyPS5-AnyKyty), which stands on
[AnyPS5](https://github.com/boykopovar/AnyPS5) and [KytyPS5](https://github.com/KytyPS5/KytyPS5). Their contributors are
named in [docs/upstream/README.md](docs/upstream/README.md). GNU General Public License, version 2, see [LICENSE](LICENSE).
Not affiliated with Sony or any game's publisher.
