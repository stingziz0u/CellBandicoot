#!/bin/bash
# padtest.sh -- main.c's pad side (the Options' buttons, the stick, the
# vibration) on the host, with the PS3 pad stubbed. Run: ./padtest.sh
set -e
HT=$(cd "$(dirname "$0")" && pwd)
M=$HT/../source/main.c
O=$HT/build/padtest; mkdir -p "$O"
# from the pad's comment to the game's stack: the code under test
awk '/^\/\* The DualShock.s buttons are the PSX.s/{p=1} /^\/\* ---- the game, on its own stack/{p=0} p' "$M" > "$O/pad_block.inc"
grep -q C1_PadReadGame "$O/pad_block.inc"
gcc -O1 -g -I"$HT/../source/game" -o "$O/padtest" "$HT/padtest.c" -I"$O"
"$O/padtest"
