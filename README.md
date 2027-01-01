# Recomp Launcher

Turns your own, decrypted PlayStation 5 program into a Windows program, tuned for your processor and graphics card, and
starts it. The processor code runs natively; the graphics part translates the console's shaders and commands to Vulkan.

Built upon the work of AnyKyty, a fork of AnyPS5. Specific enhancements were implemented here for this specific game.

**No game data is included, and none may be added to this repository.** You need your own files.

# Testing Data [Version 0.5.0]

Tested and played on a 7800X3D, RTX 3080 10GB, 32GB DDR5 RAM, at 1080p. Average FPS in a full stadium, without a frame rate limit
(the last two rows with a limit of 120):

| Scene | 0.4.0 | 0.5.0 |
|---|---|---|
| At bat | 56 FPS | 73 FPS |
| From first base to the stands | 52 FPS | 65 FPS |
| From third base to the stands | 44 FPS | 57 FPS |
| From second base to the stands, the heaviest view | 35 FPS | 50 FPS |
| From the outfield to home plate | 48 FPS | 67 FPS |
| From high behind home plate | 51 FPS | 72 FPS |
| A bunt and the play after it | 49 FPS | 67 FPS |
| Scene change after a strikeout | 58 FPS | 64 FPS |

Batting and pitching hold 60 FPS. In fielding and baserunning expect about 50 to 70. Frames over 50 ms during a play went
from 14 to 2 per minute. Close-ups of players after a play still run at about 30 to 45 FPS: there the graphics card is the
limit, mostly through hair and cloth. Single longer frames at scene changes remain. A match loads in about 20 seconds.

The [release notes](https://github.com/NicholasBly/ShowNative/releases/tag/0.5.0) have all measurements, with hitches and camera cuts.

The performance overlay (F3) can show what each frame is spent on. This picture is from version 0.1.0:

<img width=40% alt="image" src="https://github.com/user-attachments/assets/b78bd5b4-6c86-4e7b-ab90-050553535a9d" />


## Use it

1. Download `recomp-launcher.zip` from the releases page and unpack it.
2. Start `recomp-launcher.exe`, choose the folder that holds your `eboot.bin`, press Build, then Play.

Nothing else has to be installed. [launcher/README.txt](launcher/README.txt) has the details.

**Updates:** the launcher shows its version, asks GitHub for a newer one when it starts, and offers it. OK downloads it,
compares its checksum and replaces the launcher's files; your saves, settings and the finished build stay. Press Build
afterwards to use what is new. "Check for updates" asks again at any time. Versions 0.1.0 and 0.2.0 cannot do this yet:
download 0.3.0 by hand once.

| | Needed | Notes |
|---|---|---|
| System | Windows 10 or 11, 64 bit | |
| Processor | AVX2 (Intel 4th generation, AMD Zen, or newer) | the graphics part is compiled for the exact model |
| Graphics card | a driver with Vulkan 1.3, 8 GB or more recommended | developed and measured on NVIDIA only |
| Space | 1 GB for the launcher, 5 GB for a build | |

**AMD cards:** the code does not depend on NVIDIA, and the project it is based on reports titles running on AMD under
Linux. This version has not been tested on an AMD card under Windows. NVIDIA Reflex and DLSS are switched off there.
Reports are welcome.

## The F10 menu

F10 opens it while the game runs. Arrow keys or D-pad move and change, Enter or Cross chooses, L1 and R1 or the tabs
change the page, and the mouse works too. Square puts a row back to its default. Every choice is saved.

### Display

| Setting | Choices | What it does |
|---|---|---|
| Resolution | 1080P, 4K | What the game itself draws. 4K costs a lot of speed. From the next launch. |
| Window | as launched, window, borderless, full screen | Changes at once. |
| Window size | as launched, 1280x720 to 3840x2160 | For the plain window. |
| Anti-aliasing | off, edges, edges + detail | Smooths jagged edges; the last choice also calms single bright pixels. |
| Sharpening | off, low, medium, high | Brings out detail when the picture is scaled to the window. |
| Hair shadows | on, off | Off is faster in close-ups and group scenes. |
| Frame rate limit | game's own 60, 30, 40, 50, 60, 90, 120, 144, 240, none | See below. |
| Show frames at once | off, on | Some 8 ms less delay from button to picture, a little less even. Always on with a limit above 60. |
| NVIDIA Reflex | off, on, on + boost | Shortens the delay from button to picture. NVIDIA cards only. |
| Late input read | off, on | Reads the controller as late as the frame allows. |
| Performance overlay | off, FPS, FPS + times, graph + details | Also on F3. |
| Overlap frames | auto, off | Prepares the next frame while the card draws the last one, but only in scenes that stay clearly under 60 FPS (or under a lower limit), because it makes the frames a little less even. |

**More than 60 FPS:** the game waits for a 60th of a second in each frame. With a limit above 60 it goes on by the time
that really passed instead, so it draws faster and still runs at its normal speed. How much you get depends on the PC: on a
Ryzen 7 7800X3D with an RTX 3080 the menus run at several hundred FPS and a match mostly at 50 to 75, so 120 in a match
needs a faster PC. This is new and has not been tested in a match much above 70 FPS. If something moves wrongly, go back
to "game's own 60".

### Sound

| Setting | What it does |
|---|---|
| Volume | 0 to 100 %. Also on F5 and F6. |
| Mute | Also on the `\` key. |
| Mute in the background | Silent while another window is in front. |

### Controls

On the PAD page. One row for each button of the game: choose it, then press the button you want there. The two trade places. "Reset every
button" brings back the controller's own layout.

### Keys

Mouse and keyboard play the whole game, without a controller. What a key does follows what you are doing: batting,
pitching, fielding, running the bases, or in a menu. Every key and mouse button can be changed here, and each action can
have two. A key or a click takes over from the controller, and touching the controller gives it back.

During play the mouse is held in the game and not seen, also between pitches. In the game's menus there is a pointer: the
highlight follows it and a click selects. In full screen it stays on the game's display; Alt and Tab, or the controller,
set it free. When a long break of a match brings a menu, move the mouse to get the pointer.

| Setting | What it does |
|---|---|
| PC controls | On or off. Off is the plain layout, where each key is one controller button. |
| Mouse aim speed | For the bat and the pitch. |
| Mouse move speed | For the fielder. |
| Mouse up and down | Normal or turned around. |
| Mouse in the game's menus | Points: the highlight follows the mouse. Only clicks: a click selects what is highlighted. |
| Button pictures | The button pictures in the game: as in use, PlayStation, Xbox, keyboard. "As in use" shows your keys while you play with them, and Xbox buttons with an Xbox controller. |

| | Default keys |
|---|---|
| **Batting** | The mouse moves the PCI, and it stays where you leave it. Left click normal swing, right click power swing, mouse button 5 contact swing, B or mouse button 4 bunt. With directional hitting: W A S D and Q E Z C for the eight directions. Shift guess pitch, V set the PCI's place. F runners go, R runners back, Ctrl one runner steals. |
| **Pitching** | W A S D choose the pitch as it lies on the screen, E the fifth. The mouse aims and the aim stays. Left click throws and stops the meter. For pinpoint and the other stick ways, hold the right button and draw with the mouse. Ctrl and a base: pickoff. |
| **Fielding** | The mouse or the arrow keys move the fielder. W second base, A third, S home, D first. Left click jumps or dives; with one-button jump and dive switched off in the game it only dives and right click jumps. E cutoff man, Q switch fielder. |
| **Running** | W A S D send a runner to a base, Q or left click all go, E or right click all back. Space and I J K L slide. In Road to the Show, where you are the runner, W goes on and S goes back. |
| **Menus** | Point and click, or W A S D or arrows and Enter. Mouse wheel up and down, Backspace or right click, Q and E for L1 and R1, R square, F triangle, P pause, Tab touchpad. |

The swing keys work with every swing setting of the game, buttons or stick. The keys, the mouse aim and the pictures need
to find their places in the game's code, like the mods; in a version where they do not, the plain layout stays.
The pointer goes only where the game's own directions lead, so a few items may still need the keys.

### Career (Road to the Show, offline)

| Setting | What it does |
|---|---|
| Max out tokens | Fills up the tokens that buy upgrades for your player. |
| Keep tokens maxed | Refills them as they are spent. |
| Restore previous tokens | What you had before. |
| Set every rating to | One number for all ratings: Left and Right pick it, Cross sets it. |
| Restore every rating | Your player's own ratings. |
| Single ratings | 28 rows, from contact and power to pitch break and pop time. The game counts contact and power up to 125 and speed, fielding and velocity up to 99. Square restores your own. |

Load your player first, and keep a copy of your saves before you change anything here.

### Game

| Setting | What it does |
|---|---|
| Camera | Off, fly, stay there. Sticks and L2/R2 fly, the D-pad zooms, Cross stays there and gives the controller back, Circle ends it. |
| Flying speed | Also L1 and R1 while flying. |
| Sky | Game's own, clear, cloudy, overcast, rain. From the next stadium that loads. |
| Wind speed, wind direction | Game's own, calm, or 5 to 100 mph in eight directions. Changes at once; the row below shows the wind now. |
| Unlock all equipment | Road to the Show: all gear, from the next time you load your player. |
| Metal bats anywhere | The game otherwise keeps them to amateur games. |
| Metal bat sounds | With a metal bat, always, never. For all batters. |
| Your player's bat | Any bat of the game, from the next at-bat, until you choose "player's own". |

### Dev

Two switches the makers left in: **No warm-up** goes straight to the first batter, **Empty stands** removes the spectators
from the next launch on, which is faster.

### System

| Setting | What it does |
|---|---|
| Skip intro videos | From the next launch. |
| Block the game's internet | On by default: nothing the game sends leaves the PC. From the next launch. |
| Close this menu, exit the game | Also F10 and ESC. ESC asks first. |

Keys: F2 borderless window, F3 overlay, F5 and F6 volume, `\` mute, F10 menu, F11 full screen, F12 screenshot.

## Game versions

The launcher and the runtime are not tied to one version of a program. The mods in the F10 menu, and the speed work that
changes the game itself, were made with content version 01.018.000 of one title. Since 0.3.0 they no longer depend on its
addresses: they find what they need by signatures, short pieces of code told by checksums that leave out everything that
usually differs between versions. In 01.018.000 that needs no search; in any other version all of the game's code is
searched once at the start, in about 30 ms.

What a signature finds counts only if several of them agree, and code is changed only where all of it is as expected.
Otherwise that mod stays off ("not in this game") and the rest goes on working. **Only 01.018.000 could be tested with the
real game.** The search was also tested with altered copies of its code, moved and partly changed: it found nearly all
places and none wrongly. If you use another version, please report which rows say "not in this game". The more a version differs,
the more mods will stay off. A version may also keep its data in another order, which a signature cannot see: try the
career mods with a copy of your saves first.

The source holds those checksums and addresses, but no code, shader or data files of any program. Do not add any,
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
git tag v0.3.0
git push origin v0.3.0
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
