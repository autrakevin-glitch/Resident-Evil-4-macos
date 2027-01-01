# Hey, Stranger

A fan-made port of Resident Evil 4 (GameCube) for Apple Silicon Macs. Experimental; based on Nightjar, the [Resident-Evil-4-Native-Port](https://github.com/st4rwhx/Resident-Evil-4-Native-Port) by st4rwhx. The program file and the data folder still carry the old name, so that saves and settings stay where they are.

This repository does not include the game or any code generated from your disc. You must provide your own legal copy.
Not affiliated with Capcom or Nintendo.

## Status

Tested on an M1 MacBook Pro (8 GB) from a clean clone:

- The runtime, recompiler (`njrecomp`), and generated game build successfully.
- The game runs at its original 30 fps, with an optional 60 FPS mode that looks close to native 60 without being it: the extra pictures are interpolated (see [below](#60-fps-mode)).
- Graphics: OpenGL 4.1 (default), Metal, or Metal 4 (a test, macOS 26 or later), chosen in **F10 > Display > Graphics API**. Metal is new and still being tested; it needs no extra download.
- Keyboard and mouse: every action has its own key or mouse button (see [Controls](#controls)). Mouse aiming works for guns and the knife (USA retail disc).
- Known issues: occasional short stalls, mostly when entering an area for the first time or in crowded fights; plants that pass very close to the camera can show dark patches around them (seen when Leon dodges the boulder, with OpenGL and Metal; not compared with a console).

Not tested yet: a full playthrough, the shop and the files screen with native Metal, Ashley's sections with the keyboard, the quick-time actions beyond the two boulders and the scene in the cabin with Luis, and real gamepads with this version. The island (disc 2) was only reached by jumping to its rooms in a test build, not by playing up to it.

<!-- NJ_PROGRESS -->
## Progress

`█████████████████░░░` **15 of 18 goals (83%)**

This counts goals, not the effort each one takes.

### Done
- [x] Builds on Apple Silicon (runtime, recompiler and generated game)
- [x] Boots and runs at 30 fps, the game's original frame rate
- [x] Keyboard input
- [x] Key and mouse bindings in the F10 menu
- [x] Mouse aiming with guns
- [x] Mouse control for the knife
- [x] On-screen aim cursor
- [x] Repository without game files
- [x] Symbol list generator and step-by-step build guide
- [x] Choice between OpenGL and Metal
- [x] Native Metal renderer, without OpenGL
- [x] Optional 60 FPS mode with in-between pictures (interpolated in 3D, not native 60)
- [x] Crosshair with its own camera beside the shoulder
- [x] HD texture packs made for Dolphin, installed from the F10 menu
- [x] Keyboard/mouse button icons

### To do
- [ ] Fix frame drops in crowded areas
- [ ] Test the guide on a brand-new Mac
- [ ] Test a full playthrough

## Controls

Default keys. Each action takes up to two keys, mouse buttons or wheel notches; change them in **F10 > Controls** (**Keyboard and mouse** in the Classic menu), which also has the mouse speed. They are saved in `input.ini`.

The prompts of the game show your own keys (**F10 > Controls > Button prompts**): **Automatic** follows the last device you used, **Keyboard and mouse** and **GameCube** always show the same. The keys are drawn by the port. The pages of the game's own manual still show the GameCube pad, because the pad is part of their picture.

| Action | Keys |
|---|---|
| Move | W A S D or arrows |
| Run | Left Shift |
| Quick turn | Q |
| Interact | E |
| Aim | Right mouse button |
| Fire | Left mouse button |
| Reload (while aiming) | R |
| Knife (hold) | Space or middle mouse button |
| Scope and binoculars zoom | Mouse wheel |
| Command Ashley | F or first side button |
| Inventory | Tab or I |
| Map | M |
| Options (pause) | Esc or P |
| Skip cutscene | Esc or Return |
| Quick-time: tap quickly (running from the boulder) | D |
| Quick-time: two buttons together (dodging) | A + D, or both mouse buttons, as the prompt shows |

| In the game's menus | Keys |
|---|---|
| Move | W A S D; the wheel also goes up and down |
| Accept | E, left mouse button or Return |
| Back | Right mouse button or Esc |
| Move item (X) | Space |
| Examine (Y) | F |
| Rotate or change page (L / R) | Q / R |

Fire only uses the weapon. Kicks, doors, things to take and everything else the game offers with a prompt answer to **Interact** (E), also while aiming. To have both on one key, as on the GameCube pad, give the same key to the two actions.

**F10 > Controls > Movement** has three ways of moving:

- **Original**: the camera stays behind Leon; the mouse only looks around, and the view comes back.
- **Turn Leon**: he turns with the mouse.
- **Side steps (test)**: he walks sideways and looks where the camera looks.

**F10 > Aim > Crosshair** replaces the red laser with a crosshair and brings its own camera: always beside Leon's shoulder, turned with the mouse or the right stick, walking and aiming. The shot goes where the crosshair is, and Leon's hand moves it a little (**Crosshair sway**). Cutscenes, ladders, scopes and binoculars keep the game's camera. USA retail disc only; the game code has to be translated again with this version of `recomp`.

**F10 > Display > Field of view** (100 to 150) shows more of the place while you play, and **Camera distance** (100 to 200) moves the camera back, less when there is a wall behind it. 100 is the original for both. The game still closes in when aiming; cutscenes, scopes and binoculars do not change. USA retail disc only.

Without the crosshair, **Laser color** and **Laser opacity** change the line and the dot of your own weapons.

**F10 > Display > Performance counter** has eight styles (number, pill, graph, full panel, top bar, match the menu, gauge, classic), with place, size, opacity, colour, which figures to show, and **Only when it drops**. F9 hides and shows it. 30 where the game itself runs at 30 is not marked as slow. The GPU time is not measured with OpenGL, and CPU is only the work of preparing the picture.

**F10 > Aim > Aim speed-up** (**Original** or **Fast**) is how long Leon takes to raise a gun or the knife: Fast cuts it to about half, and the first slash comes sooner. Rate of fire, damage and reloading stay the same. With either, the mouse moves the aim from the first moment and a Fire pressed while he raises the weapon goes off as soon as it is up.

Two more options are still being tested and are off by default. With Side steps, **F10 > Controls > Animations > Remaster (test)** gives Leon other standing, walking and running animations, written for this project and mixed with a free library (see [Credits](#credits)); aiming keeps the original ones. **F10 > Graphics > Leon and characters > Improved (test)**, only in native Metal, draws rounder outlines and sharper clothes and skin, made from your own disc while you play.

**F10 > Textures** (macOS) installs the *Resident Evil 4 HD Project* for GameCube, by Albert Marin and Cris Morales, converted by SpiderCop. **Download** opens its page in the browser; **Install** reads the .rar you choose, without changing it, and takes about two minutes and 10 GB. This port contains no picture of the pack. The textures are loaded in the background, in native Metal and OpenGL.

**F10** always opens the port's own menu. **Display > Menu style** changes its look and the one of the start screen: **Modern**, **Briefcase**, **Case file**, **Gothic**, **Glass** or **Classic**. **Display > Language** has twelve languages; the translations were not checked by native speakers. The fonts are the ones of macOS; none is included.

**Brightness** in F10 is the game's own option, saved with your game. It now changes the picture, as on the console; at 0 nothing changes.

## 60 FPS mode

**F10 > Display > Framerate**.

**Is it real 60 FPS?** Not native, but it looks close to it. The game's logic always runs at 30 per second, as on the GameCube, and the port adds one in-between picture between every two of the game's.

**Why it does not look like the usual interpolation.** A TV's motion smoothing works on finished, flat pictures, which can leave blur and ghosting. The port works inside the 3D scene instead: it places the characters, the objects and the camera halfway through their movement and draws the scene again. Each extra picture is a full render, as sharp as the game's own.

| | 30 FPS | This 60 FPS mode | Native 60 FPS |
|---|---|---|---|
| Pictures of the 3D scene per second | 30 | up to 60, each one rendered | 60 |
| Game logic and controls per second | 30 | 30 | 60 |
| Added delay | none | small | none |

What to expect:

- Motion looks smoother, but the game does not react faster, and showing the extra picture adds a small delay.
- When two pictures cannot be matched safely (a camera cut, a menu that changes), it shows the game's own picture instead. Fast turns of the camera keep their extra pictures.
- Flat menus and text do not get in-between movement.

**Why not native 60?** Much of the game counts pictures instead of time: chests, falling objects, quick time events. Running its logic at 60 could speed those up or break them. This way the game itself never sees anything but 30.

On the test Mac, with native Metal and V-Sync, a play session of about six and a half minutes had 99.6% of its pictures on time. Other areas, settings or Macs can give other results.

## Install the app (test version)

The easiest way: an app that makes the game on your Mac from your own discs. **It is a test version, tried on one Mac only** (M1, 8 GB, macOS 27). It does not include the game.

You need:

- a Mac with Apple silicon. The app is built for macOS 13 or later, but other versions than the one above were not tried
- your own **Resident Evil 4 (USA)** for GameCube, Disc 1 and Disc 2, as `.iso`, `.gcm` or `.rvz` (`.rvz` was not tried with the app)
- Apple's free Command Line Tools. If they are missing the app offers to install them (several hundred MB to download, around 1.5 GB on the disk)
- 1 GB free while the game is made; it takes up about 40 MB afterwards

Steps:

1. Download the `.dmg` from the [Releases](https://github.com/autrakevin-glitch/hey-stranger/releases) page, open it and drag **Hey, Stranger** to **Applications**.
2. Open it. The app is not signed with a paid Apple account, so macOS stops it the first time: go to **System Settings > Privacy & Security** and choose **Open Anyway**. Do this only if you downloaded it from this repository.
3. Choose your Disc 1. Disc 2 is found by itself when it is in the same folder; otherwise the app asks for it. macOS may ask whether the app can read that folder.
4. Wait while the game is made: one to two minutes on the test Mac. You can stop; it goes on from there the next time. Then the game opens, and from then on the app opens it at once.

Keep the disc images where they are: the game reads them while you play.

The game, your settings and your saves are in `~/Library/Application Support/Hey, Stranger`. They stay on your Mac. A new version of the app makes the game again and keeps the folder `jugar`, with the saves. To uninstall, move the app and that folder to the Trash; **the saves go with the folder**, so copy `jugar` first if you want to keep them.

The app is made by `app/make_dmg.sh` from this repository. It holds the engine and the licences of the libraries it uses, nothing from a disc.

## Building from source: requirements

- Apple Silicon Mac (macOS)
- Xcode Command Line Tools and CMake
- [Dolphin Emulator](https://dolphin-emu.org/) (to extract your Disc 1 image)
- Your own legal **Resident Evil 4 (USA)** GameCube Disc 1 (`G4BE08`, `main.dol` SHA-1 `5aa5385172d976aa1d9348553b1a3fbc2f5d9622`)
- An internet connection (to clone this repository, and for the libraries that CMake downloads; the symbol list is read from your own disc)

## Building from source: step by step

### Step 1: Extract Disc 1 with Dolphin

1. Open **Dolphin Emulator**.
2. Right-click **Resident Evil 4 (USA) (Disc 1)** (`G4BE08`) and open **Properties**.
3. Go to the **Filesystem** tab.
4. Right-click **Disc - G4BE08** and select **Extract Entire Disc...**.
5. Save the extracted files inside your `Documents` folder in a new folder named `re4_mac` (`~/Documents/re4_mac`).

When finished, `~/Documents/re4_mac` should contain exactly these two folders:

- `files`
- `sys`

### Step 2: Clone the Repository and Build the Engine

```sh
mkdir -p ~/re4-build/salida ~/re4-build/perfil
cd ~/re4-build
git clone https://github.com/autrakevin-glitch/hey-stranger.git
cd hey-stranger
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
```

### Step 3: Create the Configuration File

`njrecomp` needs the list of functions of the game. This reads it from your own copy of the disc, so that it matches the retail version:

```sh
python3 ~/re4-build/hey-stranger/tools/make_bounds.py ~/Documents/re4_mac/sys/main.dol ~/re4-build/functions_g4be08.csv
```

Then create `~/re4-build/re4_usa.toml`:

```sh
cat <<TOML > ~/re4-build/re4_usa.toml
project_name = "Nightjar"
input_game_dir = "$HOME/Documents/re4_mac"
output_dir = "$HOME/re4-build/salida"
runtime_source_dir = "$HOME/re4-build/hey-stranger/runtime"
symbols_csv = "$HOME/re4-build/functions_g4be08.csv"
TOML
```

> **Note:** the shell replaces `$HOME` with your user path when you run this command.

### Step 4: Recompile the Game Code

```sh
cd ~/re4-build/hey-stranger
./build/recomp/njrecomp ~/re4-build/re4_usa.toml
```

### Step 5: Build and Launch

```sh
cmake -S ~/re4-build/salida -B ~/re4-build/salida/build -DCMAKE_BUILD_TYPE=Release
cmake --build ~/re4-build/salida/build -j 4
HOME="$HOME/re4-build/perfil" ~/re4-build/salida/build/Nightjar
```

When the Hey, Stranger window opens, click **Select Disc 1** and pick your `.iso`, `.gcm`, or `.rvz` image of Disc 1. The game will boot right after.

To use Metal, press **F10**, go to **Display > Graphics API**, choose **Metal** and restart the game. If it cannot start, the game goes back to OpenGL.

With Metal, a loading screen prepares the known effects at launch. The list that comes with the port has only the text of shaders written by the port, nothing of the game's pictures or models. The first time a new effect appears there can still be a short freeze; the game remembers it and prepares it at the next launch. Keep V-Sync on in Metal to avoid tearing.

## Notes

- The game asks for Disc 2 when it opens, right after Disc 1. Have both ready.
- If you generated the game before December 29, 2026 (USA disc): the game code must be generated again, or the game stops with an error when it asks for disc 2. Update the repository, build the engine again (the two `cmake` commands of step 2) and repeat steps 4 and 5. Your saves are not touched.
- `config/re4_usa.example.toml` is provided as a template if you prefer to configure custom paths.

## Credits

- [st4rwhx](https://github.com/st4rwhx): Nightjar, the original port (its program names Ayano as the author).
- [adonis-singh](https://github.com/adonis-singh/re4): the decompilation it is based on.
- Albert Marin and Cris Morales: *Resident Evil 4 HD Project*; SpiderCop: its GameCube conversion (not included, see **F10 > Textures**).
- [Quaternius](https://quaternius.com): Universal Animation Library (CC0 1.0), mixed into the Remaster walk and run (`tools/animation/library.json`).

See `LICENSE` and `LEGAL.md`.

This copy removes the decompilation, screenshots, and icons from the original repository.

<!-- NJ_README_FIX -->
<!-- NJ_SYMBOLS -->
<!-- NJ_RENAME -->
