# Resident Evil 4 (Nightjar) on Apple Silicon macOS

Experimental branch based on [Resident-Evil-4-Native-Port](https://github.com/st4rwhx/Resident-Evil-4-Native-Port).

This repository does not include the game or any code generated from your disc. You must provide your own copy.
Not affiliated with Capcom or Nintendo.

## Status

Tested on an M1 MacBook Pro (8 GB):

- The runtime and recompiler build from this branch.
- In a local build (not from this clean clone), the game boots at 30 fps, its original frame rate.
- Keyboard input responds in that build, though it still has issues. Mouse input is not yet verified.
- Graphics: OpenGL 4.1, running over Metal on macOS.

Unverified: generating and booting the game from a clean clone.

## Limitations

- The keyboard hook currently applies only to the retail USA `main.dol`
  (SHA-1 `5aa5385172d976aa1d9348553b1a3fbc2f5d9622`), at `0x8007B9B8`.
- It was tested with code generated using symbols from the debug prototype. With accurate
  symbols, calls may be direct and the hook would no longer trigger; in that case,
  `PADRead` needs to be added to `hle_natives`.

## Building the Engine

Requires Xcode Command Line Tools and CMake.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
```

## Configuration

`config/re4_usa.example.toml` is a template. Update the paths to match your setup.
The symbol file is not included.

## Credits

- [st4rwhx](https://github.com/st4rwhx): Nightjar, the original port.
- [adonis-singh](https://github.com/adonis-singh/re4): the decompilation it is based on.

See `LICENSE` and `LEGAL.md`.

This copy removes the decompilation, screenshots, and icons from the original repository.
