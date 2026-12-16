# CellBandicoot

Crash Bandicoot (1996) for PS3 homebrew, built from the
[wurlyfox/c1](https://github.com/wurlyfox/c1) decompilation with PSL1GHT.

Picture (RSX, 720p output), sound with music, pad, saves and CellBandicoot's
own Options, at 30 or 60 fps.

## Build

```
cd ps3 && make
```

The result is `cellbandicoot-<version>.pkg` (APPID `CRASH1PS3`).

## Game data

No game data comes with the PKG. Copy every `S00000NN.NSD` and
`S00000NN.NSF` file from your own Crash Bandicoot (USA, SCUS-94900) disc,
taken from all of its `S0`..`S3` folders, into:

```
/dev_hdd0/game/CRASH1PS3/USRDIR/streams/
```

Upper or lower case file names both work.

## Test mode

To start the test, put `logs.txt` and `autotest.txt` (they can be empty) in
`USRDIR`. Each run starts the game again from zero. Every 100 frames a
checkpoint is written to `USRDIR/autotest_result.txt`, and the log goes to
`USRDIR/cellbandicoot_log.txt`.

- **Default list:** the title screen with the menu, then every level with
  scripted walking, then every playback demo.
- **Custom list:** write lines like `<lid in hex> <frames>
  idle|walk|tapN|demo` in `autotest.txt` (for example `09 3000 walk`).

## Level test and unlocked map

Both need `logs.txt` in `USRDIR` too (the files can be empty).

- `unlocked.txt`: every level open on the island map (a new game, a game
  over, a loaded slot). Saving keeps it in the slot.
- `testlevels.txt`: from boot, every level in the game's order, then the
  bonus rounds, the intro and the endings, 60 seconds each (a number in the
  file changes it; `0`: no limit), with 99 lives. Untouched for 5 seconds,
  Crash walks forward, jumps and spins by himself. **Select+Right** next,
  **Select+Left** previous, **Select+Down** the same one again. Each start
  and end is in the log (`[testlevels]` lines); after a crash the next boot
  logs that level as `CRASHED` and goes on with the next one
  (`USRDIR/testlevels_state.txt`). After the last one the game goes back to
  the XMB. Remove `testlevels.txt` to play normally.

With `logs.txt`, **Select+R1** writes the frame's details to the log (the
16:9 fill's counts, the 2D and HUD objects on screen) and the picture as
`USRDIR/shot_NNN.bmp` (1280x720).

## Saves and Options

The decompilation has no memory card, so CellBandicoot has its own saves:
15 slots in `USRDIR/saves/` (`slot01.sav` ... `slot15.sav`).

- **LOAD GAME** on the title lists the 15 slots; a slot goes to the island
  map with its progress.
- **OPTIONS** on the title, or **R1** while paused in a level or on the map:
  - Display / Performance: 30 or 60 fps; resolution 240p (the PSX's
    512x240), 480p or 720p, scaled to the screen; 4:3 or 16:9 (a wider view,
    not stretched; **experimental**: harmless graphical glitches may show,
    mostly at the sides); the 16:9 view's narrowing, 7 by default (below 7
    the sides show holes: the levels were never modelled there, the game was
    made for a 4:3 picture under 240 lines); smooth textures; frame rate on
    screen;
  - Audio: music and effects volume, stereo or mono;
  - Controls: Rebind buttons (jump, spin, a second spin, show HUD, pause;
    X on one and press the new button), Stick settings (the left stick
    moves Crash, invert X/Y, deadzone, sensitivity), Vibration, Restore
    defaults;
  - QoL changes, all off by default: gems after death (the broken boxes
    stay broken and counted after dying: the gem is still there), boxes
    through checkpoints (they stay broken, the count as the game's: alone
    the gem is lost), an It's About Time style ring around
    Crash's shadow (dark, or one of eight colours), better buffer jump, better coyote time (the original
    already allows some of each, not always), a box counter (top middle,
    after a box breaks and with the HUD button: broken / total, in the
    game's own counter digits);
  - Save game (in a level or on the map): the progress into a slot.

Crash's shadow falls on boxes and platforms too (before patch 41 it fell
through them to the ground below), and on enemies and boxes it is drawn over
their top (patch 45), as is the QoL ring.

Frames are shown at the screen's retrace only (a frame that misses one
waits for the next). Textures are written only once the RSX has drawn
everything before (a texture page loaded while a level scrolls no longer
changes under the frame being drawn); a texture new in its place is
written at once, and the RSX's texture caches are emptied again at the
start of the next three frames (patch 72: a frame in flight could leave
in them what was in that spot before, strips over the wumpas).
`texsync.txt` in USRDIR makes every texture write wait for the RSX, as
before patch 63 (a test).

At 16:9 the world past the original's 4:3 picture is drawn by the game
(the "fill"): at the sides, and in a band along the 4:3 picture's own
edges, by depth against the original's picture (patch 60: before, a far
wall of the original's that reached the edge stood in front of a nearer
tree of the fill's, blocks of wall through the trunks in the side-on levels
and bonus rounds). Inside the rest of the 4:3 picture the fill only shows
where the original drew nothing (patch 61: patch 60 drew it by depth there
too: a plant over the planks, the drum under them lit otherwise, planks
coming and going). See-through ones (plants, leaves) are never drawn over
by the fill, nor are the fill's own see-through ones drawn over the
original's solid ones at the sides; glows and shades (adding and
subtracting ones) no longer keep the fill out (patch 61: under the bonus
rounds' planks the shade showed the sky instead of the drum at the sides).

4:3 keeps its own rules (patch 61): at 60 fps the fill only covers the
band along the picture's edges, as at the 16:9 sides; none of 16:9's own
(every zone in memory, the sides), and no sky of the fill's (blue blocks
at the top corners of the bonus rounds, where the original has none).
**Select+Triangle** (logs.txt) cycles the fill's tests; its last one,
every mark cleared, is the old test.

At 16:9 the wumpa and lives counters sit at the screen's sides; the rest of
the HUD that waits past the 4:3 view's sides (the bonus tokens' row) stays
out of sight. The 16:9 /
60 fps fill draws the world past the 4:3 view's sides; with `logs.txt`,
inside the 4:3 view it draws only the polygons in the game's lists of the
camera's nearby path points (4 each way: what the 60 fps camera and the
view's edges show that the current list leaves out). With `logs.txt`,
**Select+L2** cycles: the sides only, everything inside the 4:3 view too
(patches 39 to 48: two thirds of its polygons, the frame drops), the game's
lists of 8 or 16 points, back to the default.

Test toggles with `logs.txt` (a notice says the mode, the log too):
**Select+Up** the 60 fps models' in-between frames (between the frames
shown, the default; toward the next frame, as patches up to 53; off), **Select+Down** each frame finished by the
RSX before the next, **Select+Triangle** the fill, **Select+R2** its depth
test, **Select+L3** the SPUs, **Select+R3** the render thread, **L3** the
renderer (GPU / PSX).

With `logs.txt` and `trace.txt`, on the title's level (the title screens,
the main menu, the island map, the first frame of the level entered) each step of the frame goes to `USRDIR/cellbandicoot_trace0.txt`
(the game's thread: the loop's steps, each object's update and drawing,
the models' jobs, the pages opened) and `cellbandicoot_trace1.txt` (the
render thread's commands and the list it draws): 64-byte lines in a ring of
16384 (about 7 seconds), the first number orders them. Written by lv2's own
calls one at a time, they survive a crash back to the XMB: the last lines
say where it stopped. The game's own exits (title.c, midi.c) leave a line
too.

Options are kept in `USRDIR/options.cfg`.

## Host tests

`hosttest/` also checks the Options without a console:
`C1FLAGS="testlevels.txt unlocked.txt" C1USRDIR=<dir> ./c1_x86 <data> unit`
(`<dir>/testlevels.txt` holding `10`)
(the bindings, options.cfg and its old forms, the unlocked map, the level
test's sequence and keys), `./padtest.sh` (main.c's buttons, stick and
vibration), and `QOL=gbrjcn QOLTEST=1 ./c1_x86 <data> run <n>` with
`QOLTP`/`QOLCPBOX` (a checkpoint, boxes broken before and after it, a
death: what stays), `COYTEST`/`BUFTEST` (the jump help), `QOLSHAD` (Crash
held over a box: where his shadow falls) or `HUDBREAK`/`HUDDBG` (boxes
opened, the HUD's objects). `WIDE=1 GPU=1 FPS60=1 FILLDIAG=1` prints the
16:9 fill's counts each frame; `RESOLVEALL=1` (with `QOLTEST=1`) puts the
whole level in memory, `NOWORLDOUT=1` turns off the fill's whole-world cut.
`PLAYERHIGH=<bytes>` allocates the player after the objects' pool, as the
console did entering a level from the map (patch 56's trace; with the PPU
build the in-between frames wrote outside their array before patch 57).
`RASTER=<dir>` (hosttest) draws the GPU renderer's frames as the RSX would
(depth, stencil, textures) into PPM pictures (`RASTERFROM`, `RASTERTO`,
`RASTEREVERY`; `DIAGVIEW`, `FILLMODE` as the Select toggles); `POLYLOG=1`
every world polygon drawn and why one was left out. `RASTEROVER=1` also
writes `o*.ppm`, where the fill covered the original's own depth, coloured
by how much nearer it was; `FILLBANDCLR=0`, `OLDFX=1`, `INOPQ=1`, `SKY43=1`
bring back patch 60's fill (the band, the glows' mark, the 4:3 picture's
outer parts, 4:3's sky); `CAMLOG=1` prints the camera's zone and place
each frame (as Select+R1's `[dump]`); `FILLBIAS=<f>` the raster's fill depth
margin (0.02, as c1_vp3.vcg's).
`TEXCHECK=1` (with `RASTER`) checks each frame every texture in the cache
against its page converted again, in the atlas and in the RSX's copy;
`TEXNEWLOG=1` prints each texture as it is first used (a `TEXOVER` line: one past
its atlas), `CLUTDBG=1` two palettes on the same texels of a page.
`POSLOG=1` prints every object's position each 30 Hz frame (the 30/60 fps
scan: the same object's way per frame at 30 and at 60; `NO30=1` turns off
gool.c's list of objects run at 30 Hz).

## Flying test

With `USRDIR/flyingtest.txt` (it can be empty; `logs.txt` not needed), Crash
flies as in ROTT's fly mode, to go through every level fast: **R1** up,
**L1** down, neither keeps the height (from the first R1 or L1 of the
level or after a restart: until then he falls as ever, so the levels that
start with him coming down end their start) (walking and spinning as ever, the
floor still holds him). Nothing hurts or kills him (hits, falls, water,
explosions, squashes...). Not on the island map, the level's end (the boxes left fall on him) or the
intro. Remove the file to play
normally. hosttest:
`FLYTEST=1` (`FLYSIM=1` up and down by itself, `FLYHIT=1` hurts him,
`FLYDBG=1` the heights).

## Audio recording

With `USRDIR/audiodump.txt` (it can be empty), **R3** starts recording what
the console plays ("Audio recording" shows in the top bar, with the time) and
**R3** again stops it ("Finished this audio record"). Each recording is
`USRDIR/audiodump_NNN.wav` (48 kHz stereo, up to 2 minutes) plus
`audiodump_NNN.txt`, the time, pitch and length of every sound effect.

To compare the console's results with the PC, use `hosttest/`:

```
./build.sh x86 && ./run.sh <dir with streams/> check autotest_result.txt
```

## Version 0.1: known limitations

- **Graphical glitches can show**, mostly at the screen's sides and
  **especially in 16:9, which is experimental**: the original only built
  what its 4:3 camera sees, so past the 4:3 picture the port draws the rest
  of the level itself (the fill, above), and some levels show unfinished
  or missing scenery there, or a polygon in the wrong place for a moment.
  The 16:9 "narrower view" (Display / Performance, 7 by default) hides
  most of it. 4:3 is the original's picture.
- **60 fps is experimental too.** The game's scripts were made for 30.
  Objects found moving twice as fast at 60 run their logic at 30 and are
  drawn smoothly in between; one not found yet may still move too fast or
  act wrong. The frame rate can also drop now and then in busy places. 30
  fps is always the original's timing.
- Small, far polygons can come and go for a frame, as on the PSX (the
  levels' own lists of what is drawn).
- Your own Crash Bandicoot (USA, SCUS-94900) game data is needed; other
  regions are untested.

## Reporting problems

If you find a problem we haven't listed here, please open an issue in this
repository with:

- the level and what you were doing (a video or a screenshot helps:
  **Select+R1** with `logs.txt` saves one to `USRDIR`),
- your Options (Display / Performance: 30 or 60 fps, 4:3 or 16:9, the
  narrower view),
- `USRDIR/cellbandicoot_log.txt`, written when an empty `USRDIR/logs.txt`
  is there.

## Credits

- **wurlyfox**, for the [c1](https://github.com/wurlyfox/c1) decompilation
  this port is built on, and its contributors (among them **ManDude**).
- **Mayo1970**, for the XMB icon.
- **Bernhard Schelling**, for TinySoundFont and TinyMidiLoader (MIT), which
  play the music.
- The [ps3dev](https://github.com/ps3dev) and PSL1GHT developers, for the
  toolchain and SDK this port is built with.
- Naughty Dog, for Crash Bandicoot. Crash Bandicoot © Sony Interactive
  Entertainment. This is an unofficial fan project. No game data is included: you need your own disc.
