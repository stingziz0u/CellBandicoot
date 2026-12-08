#!/bin/bash
# build.sh x86|ppu -- host test binaries (see run.sh).
#
#   x86: the reference, 32-bit little-endian like the PSX and the upstream PC build.
#   ppu: the console's own objects (ppu-gcc, big-endian, LP64 with 32-bit
#        struct pointers) linked with Linux libc, run under qemu-ppc64.
#
# Needs: gcc-i686-linux-gnu, gcc-powerpc64-linux-gnu, qemu-user and the PS3
# toolchain in $PS3DEV (default /usr/local/ps3dev).
set -e
A=$1
[ "$A" = x86 ] || [ "$A" = ppu ] || { echo "usage: $0 x86|ppu"; exit 2; }
HT=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HT/../.." && pwd)
PS3DEV=${PS3DEV:-/usr/local/ps3dev}
export PATH=$PS3DEV/bin:$PS3DEV/ppu/bin:$PATH
O=$HT/build/$A
rm -rf "$O"; mkdir -p "$O"
if [ "$A" = ppu ]; then
  CC="ppu-gcc -mcpu=cell -mminimal-toc"; HOSTCC=powerpc64-linux-gnu-gcc
else
  CC="i686-linux-gnu-gcc -msse2 -mfpmath=sse -fno-stack-protector -fno-pic -U_FORTIFY_SOURCE"; HOSTCC=i686-linux-gnu-gcc
fi
# same code generation flags as the console build (ps3/Makefile)
F="-std=gnu11 -fplan9-extensions -fsigned-char -fwrapv -ffp-contract=off -fno-strict-aliasing -g -O1 -w"
F="$F -DC1_HOSTTEST -DCFLAGS_EXTENSIONS -DC1_PSX_EXACT -I$ROOT/src -I$ROOT/ps3/source/game"
cd "$ROOT/src"
for f in *.c pc/math.c pc/gfx/soft.c pc/gfx/c1_vtx.c pc/gfx/tex.c pc/sound/util.c; do
  n=$(echo $f | tr / _); D=; [ $f = main.c ] && D=-Dmain=c1_main
  $CC $F $D -c $f -o "$O/${n%.c}.o"
done
$CC $F -c "$ROOT/ps3/source/game/c1_glue.c" -o "$O/c1_glue.o"
$CC $F -c "$ROOT/ps3/source/game/c1_play.c" -o "$O/c1_play.o"
$CC $F -c "$ROOT/ps3/source/game/c1_menu.c" -o "$O/c1_menu.o"
$CC $F -c "$ROOT/ps3/source/game/c1_qol.c" -o "$O/c1_qol.o"
$CC $F -c "$ROOT/ps3/source/game/c1_testlv.c" -o "$O/c1_testlv.o"
$CC $F -c "$HT/unit.c" -o "$O/unit.o"
$CC $F -c "$ROOT/ps3/source/game/c1_ext.c" -o "$O/c1_ext.o"
$CC $F -c "$ROOT/ps3/source/game/c1_sound.c" -o "$O/c1_sound.o"
$CC $F -c "$ROOT/ps3/source/game/c1_spu_audio.c" -o "$O/c1_spu_audio.o"
# the synthesizer without -I src (its math.h shadows the C library's)
$CC -std=gnu11 -O2 -g -w -ffp-contract=off -c "$ROOT/ps3/source/game/c1_synth.c" -o "$O/c1_synth.o"
# plain C helpers and the host platform: Linux libc headers
$HOSTCC -O1 -g -I"$ROOT/ps3/source/game" -c "$ROOT/ps3/source/game/c1_support.c" -o "$O/c1_support.o"
$HOSTCC -O1 -g -I"$ROOT/ps3/source/game" -c "$HT/host_main.c" -o "$O/host_main.o"
$HOSTCC -O1 -g -c "$HT/shim.c" -o "$O/shim.o"
$HOSTCC -O2 -g -I"$ROOT/ps3/source/game" -c "$HT/raster.c" -o "$O/raster.o"
$HOSTCC -static -no-pie -Wl,--wrap=NSInit "$O"/*.o -o "$HT/c1_$A" -lm
echo "built $HT/c1_$A"
