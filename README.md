# GigaEngine

GigaEngine is an open-source engine reimplementation of the 2006 Hasbro Plug 'n' Play game "GigaPets Explorer", built to make the game moddable as easily as possible. It reads the game's own data from a ROM dump you provide; no game data is included here.

## Playing

1. Put your ROM (`rom.u7`) in the `rom` folder next to `GigaEngine.exe`.
2. Start `GigaEngine.exe`. Saves and settings go in `data`, mods in `mods`.

Default keys (all rebindable in the options): arrow keys move, **Z** selects, **X** cancels, **Enter** opens the menu bar and **C** plugs the mini-pet in or out (controller: the Y button). To use a mini-pet, copy one file from the `minipets` folder into `minipet_slot`.

## Modding

- **GigaEditr+**, the mod editor: run `GigaEngine.exe --editor` (or `GigaEditr.bat` in the download). It reads your ROM from the `rom` folder, opens in your browser with the base game already loaded, and saves straight into your `mods` folder. The base data is made on the first run and kept in `editor_cache` (made again if the ROM or the exe changes). Close the console window to stop it.
- **The modding catalog** (`GigaEngine-Modding.html` in the download, `modding/GigaEngine-Modding.html` in the source): the guide, the Lua API, hooks, systems and every data record in one page. It is made by `python tools/gen_modding_docs.py`.
- The guide's chapters are in `modding/guide/`, and examples in `modding/examples/`.
- `gigaengine rom.u7 --validate-mods` checks the mods in your `mods` folder without starting the game.

### Music and sound

The command-line options below are for the development build (`build/gigaengine.exe`, see Building); the release exe has no console window.

- `gigaengine rom.u7 --export-music <folder>` writes the ROM's songs as MIDI files (plus `songs.txt`), which you can edit and use as a mod's `music` record.
- `gigaengine rom.u7 --export-instruments <folder>` writes a WAV of each of the ROM's 14 instruments and 12 drums, with `instruments.txt` listing their numbers and the General MIDI names they are closest to.
- In your DAW, name a channel after the instrument ("Trumpet") or write its number as `[iN]` ("Lead [i3]") to choose its ROM instrument.

## Building

Needs a MinGW-w64 toolchain with `make` (w64devkit works), SDL2 (the paths are at the top of the `Makefile`), and Python 3 for the generated files.

- `make -j8` builds the development exe, `build/gigaengine.exe`. `make -j8 NATIVE=1` adds what native mods need; `RELEASE=1 NATIVE=1` is the release build.
- `package.bat` builds the release and lays out `dist\GigaEngine\` and `dist\GigaEngine-v<version>.zip`. The version number is at the top of the script.
- Tests: `build.bat <name>` builds and runs `tests/<name>.cpp` (for example `build.bat player_test`). The editor has its own tests in `tests/*.js`.
- `src/LAYOUT.md` describes how the source is organised.
