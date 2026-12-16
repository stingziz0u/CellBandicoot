# CellBandicoot

A native homebrew port of **Crash Bandicoot** (Naughty Dog, 1996) for the
PS3, built on the [c1](https://github.com/wurlyfox/c1) decompilation.

> **Version 0.2.** The game can be played from start to finish, but this is
> an early release: see [Known limitations](#known-limitations) and
> please [report](#reporting-problems) anything we haven't found yet.

### What's new in 0.2

- **Saving at the SAVE POINT works**: MEMORY CARD (after a bonus round or
  a gem) opens CellBandicoot's save slots instead of finding no card and
  going back to the island
  ([issue 1](https://github.com/stingziz0u/CellBandicoot/issues/1)).
  Tawna's SAVE POINT at the end of her bonus rounds too: it is the bonus
  round's own screen, and its MEMORY CARD showed the game's empty card
  list ([issue 2](https://github.com/stingziz0u/CellBandicoot/issues/2)).
  After the slots it goes back to the SAVE POINT; X continues the level.
- **Gems are kept and saved**: a gem won in a level was lost when the game
  moved to another part of the level, so the SAVE POINT and the saves
  counted none. The saves and the slot list now count the gems and keys
  the game has
  ([issue 2](https://github.com/stingziz0u/CellBandicoot/issues/2)).
  Gems lost that way in a 0.1 save have to be won again.
- **The map shows the gems won** under each level's name (the same fix:
  they were gone before the map was reached).
- **The music is in tune**: the instruments the game tunes a little up
  (most levels and bonus rounds have some) played about a semitone low.
  Instruments that loop now hold their long notes instead of going
  silent when their sample ends. The samples are played with the PSX's
  own (Gaussian) interpolation, which takes some of the highs off: the
  music sounded brighter than on the PSX.
- Fixed the return to the XMB when a bonus round ends (CONTINUE at
  Tawna's SAVE POINT): the box counter (Options, QoL) kept the level's
  digits from before the bonus round, and the level is loaded again on
  the way back ([issue 2](https://github.com/stingziz0u/CellBandicoot/issues/2)).
- Fixed a crash on an object that has no animation yet (the PSX reads
  address 0 there and goes on; the PS3 stops).
- Fixed strips of other textures over the wumpas (and anything that
  shows up new, like the fruit out of a box): the RSX could keep in its
  texture cache what was in that spot before the new texture was written.
- The bonus round's drum (and the world's other shades and glows) no
  longer turns lit or dark as the camera moves: an original bug, fixed by
  drawing them by depth.

## Lineage

[wurlyfox](https://github.com/wurlyfox)'s c1 is a decompilation of Crash
Bandicoot in C, with a native PC port. This project keeps the game's code
as c1 has it and adds a native PS3 platform layer underneath it (video on
the RSX, audio, input, saves, system integration), with no SDL. In short:

```
Crash Bandicoot (Naughty Dog, 1996) -> c1 (decompilation) -> CellBandicoot (this project)
```

c1's original README is kept as [`README-c1.md`](README-c1.md).

## Tested games

| Release | Status |
|---|---|
| **Crash Bandicoot (USA, SCUS-94900)** | Tested on real hardware: every level and bonus round (with the port's level test), the island map, saves and loads, at 30 and 60 fps, in 4:3 and 16:9. |
| **Crash Bandicoot (Europe, SCES-00344)** | Works: tested on real hardware by Pen128. |
| Fan translations of the USA release (SCUS-94900) into other languages | Work: tested on real hardware by Pen128. |
| Crash Bandicoot (Japan) | Not tested. |

Thanks to **Pen128** on PSX-Place for testing the European release and the
fan translations on real hardware.

## Features

- **GPU renderer**: the game's world and objects are drawn by the RSX
  (the RSX transforms the game's vertices), at 1280x720. The picture can
  also be drawn at 240p (the PSX's 512x240) or 480p and scaled to the
  screen. The original's PSX (CPU) path can still be chosen in the
  Options (Renderer).
- **30 or 60 fps**: 30 is the original's timing; 60 (experimental) draws
  every frame and keeps the objects' logic at the original's speed.
- **4:3 or 16:9**: 4:3 is the original's picture. 16:9 (experimental)
  shows more of the world at the sides instead of stretching it, with a
  "narrower view" setting (7 by default) that hides the parts of the
  levels the original never modelled.
- **The Cell at work**: the models' vertices and the music's voices run on
  the SPUs, the drawing on the PPU's second thread.
- **Sound and music**: the game's sound effects and its MIDI music,
  synthesized from the game's own instruments.
- **Saves**: 15 slots in `USRDIR/saves/` (the decompilation has no memory
  card): LOAD GAME on the title, MEMORY CARD at the game's SAVE POINT
  (after a bonus round or a gem), Save game in the pause menu (in a level
  or on the island map).
- **Options** (title screen, or **R1** in the pause menu):
  - Display / Performance: 30 / 60 fps, resolution, 4:3 / 16:9 and its
    narrower view, TV overscan, smooth textures, frame rate on screen,
    renderer (GPU or PSX);
  - Audio: music and effects volume, stereo or mono;
  - Controls: every action rebindable, the left stick (on/off, invert,
    deadzone, sensitivity), vibration.
- **Quality-of-life options**, all off by default: gems after death
  (broken boxes stay counted), boxes through checkpoints, an It's About
  Time style ring around Crash's shadow, better buffer jump, better coyote
  time, a box counter in the game's own digits. Crash's shadow falls on
  boxes and platforms too.
- **Player 1 always has control**: a pad that powers off and comes back
  takes over the game again.
- Clean exit to the XMB from the PS button.

## Requirements

- A PS3 capable of running homebrew (HEN or CFW).
- Your own legally-owned copy of Crash Bandicoot (USA, SCUS-94900, or
  Europe, SCES-00344). **No game data is included in this repository or in any release build** --
  see [Installation](#installation).
- To build from source: the [ps3dev / PSL1GHT](https://github.com/ps3dev)
  toolchain (`ppu-gcc`, `spu-gcc`, PSL1GHT SDK, `make_self_npdrm`,
  `pkg.py`).

## Installation

Install `cellbandicoot-0.2.pkg` from the XMB (shows up as "CellBandicoot").
This creates `/dev_hdd0/game/CRASH1PS3/USRDIR/` with empty `streams/` and
`saves/` folders. By FTP, copy every `.NSD` and `.NSF` file from your disc's
`S0`, `S1`, `S2` and `S3` folders into `streams/`:

```
CRASH1PS3/USRDIR/streams/S0000000.NSD   <- required
CRASH1PS3/USRDIR/streams/S0000000.NSF   <- required
CRASH1PS3/USRDIR/streams/...            <- every S00000NN.NSD / .NSF of the disc
```

Upper or lower case file names both work. Your settings are kept in
`USRDIR/options.cfg` and your saves in `USRDIR/saves/`; installing a newer
package doesn't touch them.

## Building from source

1. Install the [ps3dev toolchain](https://github.com/ps3dev/ps3toolchain)
   (third-party, not part of this project -- these are its own official
   instructions):

   ```bash
   git clone https://github.com/ps3dev/ps3toolchain.git
   cd ps3toolchain
   export PS3DEV=/usr/local/ps3dev
   export PSL1GHT=$PS3DEV
   export PATH="$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin"
   ./toolchain.sh
   ```

2. Clone this repository and build:

   ```bash
   git clone https://github.com/stingziz0u/CellBandicoot.git
   cd CellBandicoot
   make -C ps3 -j$(nproc)               # -> ps3/cellbandicoot-0.2.pkg
   ```

`src/` holds c1's game code, with the changes the PS3 needs (big-endian
data, 32-bit pointers) and the GPU renderer's hooks; `ps3/` holds
everything specific to this port:

- **`ps3/Makefile`** -- builds the game, the PS3 layer and the SPU program,
  and packages them.
- **`ps3/source/`** -- the PS3 layer: `main.c` (start, the XMB, the pad's
  test toggles), `ps3_rsx.c` (the RSX), `ps3_spu.c` (the SPUs),
  `ps3_audio.c`, `ps3_pad.c`, the log; **`ps3/source/game/`** -- the glue
  to the game (`c1_glue.c`, `c1_play.c`: the frame and its drawing), the
  menus, saves and Options (`c1_menu.c`), the QoL options (`c1_qol.c`),
  the music synthesizer (`c1_synth.c`, `c1_spu_audio.c`).
- **`ps3/spu/`** -- the SPU program (the models' vertices, the music).
- **`ps3/shaders/`** -- the RSX's shaders. Their binaries are already in
  the tree (`source/ps3_shader_data.h`): `build_shaders.sh` regenerates
  them and is not part of the normal build.
- **`ps3/hosttest/`** -- the game and the PS3 layer built for a PC (x86,
  and big-endian PowerPC under qemu), to test without a console; it also
  draws the GPU renderer's frames as the RSX would.

The technical notes (test modes, debug toggles, the host tests) are in
[`ps3/README.md`](ps3/README.md).

### Logs

The release build writes nothing to the HDD but your settings and saves.
For troubleshooting, put a file named `logs.txt` (any content, even empty)
in `USRDIR`: the next start writes `cellbandicoot_log.txt` next to it, and
**Select+R1** saves the frame's details to the log and the picture as
`USRDIR/shot_NNN.bmp`. Delete `logs.txt` to turn it off again.

## Controls

| Action | Default button |
|---|---|
| Move | D-pad, left stick |
| Jump | Cross |
| Spin | Square |
| Spin (second button) | Circle |
| Show the HUD | Triangle |
| Pause | Start |
| Options (in the pause menu) | R1 |

Every action except moving is rebindable from Options -> Controls.

## Known limitations

- **Graphical glitches can show**, mostly at the screen's sides and
  **especially in 16:9, which is experimental**: the original only built
  what its 4:3 camera sees, so past the 4:3 picture the port draws the
  rest of the level itself, and some levels show unfinished or missing
  scenery there, or a polygon in the wrong place for a moment. The
  narrower view (Display / Performance, 7 by default) hides most of it.
  4:3 is the original's picture.
- **60 fps is experimental too.** The game's scripts were made for 30:
  objects found moving twice as fast at 60 run their logic at 30 and are
  drawn smoothly in between, but one not found yet may still move too fast
  or act wrong. The frame rate can also drop now and then in busy places.
  30 fps is always the original's timing.
- Small, far polygons can come and go for a frame, as on the PSX (the
  levels' own lists of what is drawn).
- The USA (SCUS-94900) and European (SCES-00344) releases work; the
  Japanese one hasn't been tested.
- DualShock 3 only: no USB keyboard or mouse.

## Reporting problems

If you find a problem we haven't listed here, please open an
[issue](https://github.com/stingziz0u/CellBandicoot/issues) with:

- the level and what you were doing (a video or a screenshot helps:
  **Select+R1** with `logs.txt` saves one to `USRDIR`);
- your Options (Display / Performance: 30 or 60 fps, 4:3 or 16:9, the
  narrower view);
- `USRDIR/cellbandicoot_log.txt`, written when an empty `USRDIR/logs.txt`
  is there.

## Credits

- [wurlyfox](https://github.com/wurlyfox), for the
  [c1](https://github.com/wurlyfox/c1) decompilation this port is built on,
  and its contributors (among them [ManDude](https://github.com/ManDude)).
- [Mayo1970](https://github.com/Mayo1970), for the XMB icon.
- **Bernhard Schelling**, for TinySoundFont and TinyMidiLoader (MIT), which
  play the music.
- The [ps3dev](https://github.com/ps3dev) and PSL1GHT developers, for the
  toolchain and SDK this port is built with.
- Naughty Dog, for Crash Bandicoot.

## License

c1 doesn't state a license; its terms are those of the
[c1 repository](https://github.com/wurlyfox/c1). TinySoundFont and
TinyMidiLoader are MIT-licensed (`ps3/source/game/tsf.h`, `tml.h`).

Crash Bandicoot is © Sony Interactive Entertainment. This is an unofficial
fan project, not affiliated with or endorsed by Sony Interactive
Entertainment or Naughty Dog. No game data files are included in this
repository: you need your own legally-owned copy of the game.

## AI disclosure

This project's code was written collaboratively with Claude (Anthropic),
working through this port with me in real time over many sessions.
Every bit of testing and debugging were made by me on real hardware.
