#----------------------------------------------------------------------------
# CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3
# homebrew (PSL1GHT)
#
#   make                  -> cellbandicoot-<version>.pkg
#   make clean
#   make check-toolchain
#   make getlog PS3IP=<ip>   (log and test results by FTP)
#
# Stage 2: picture (RSX, straight at 720p) and pad, 30 fps, no sound yet.
# Test mode (USRDIR/logs.txt + USRDIR/autotest.txt): the game runs headless
# and checks itself against the PC build of the same code (hosttest/).
#
# The shaders are precompiled in source/ps3_shader_data.h (shaders/
# build_shaders.sh rebuilds it; only needed when a shader changes).
#
# The packaging (.elf -> .self -> .pkg) is done by ppu_rules with its own
# pattern rules. Do NOT do it by hand: that skips the strip + sprxlinker
# before signing and package_finalize after pkg.py, and the result installs
# but does not run.
#----------------------------------------------------------------------------

ifeq ($(strip $(PS3DEV)),)
$(error PS3DEV is not set. Run: export PS3DEV=/usr/local/ps3dev)
endif

include $(PS3DEV)/ppu_rules

#----------------------------------------------------------------------------
# Package identity
#
# APPID: EXACTLY 9 characters. With 8 the PS3 pads it to 9 with "_" and every
# path built from it stops matching.
#
# ':=' and not '?=': ppu_rules defines TITLE and APPID with '?=' BEFORE these
# lines, so with '?=' its defaults would win.
#----------------------------------------------------------------------------
TARGET    := cellbandicoot
TITLE     := CellBandicoot
APPID     := CRASH1PS3
CONTENTID := UP0001-$(APPID)_00-0000000000000000

PKGFILES  := $(CURDIR)/pkgfiles
ICON0     := $(CURDIR)/ICON0.PNG

# Folders the PKG creates, empty: the user copies the S00000NN.NSD/.NSF files
# of their own disc into streams/.
PKG_DIRS  := USRDIR/streams USRDIR/saves

CC := ppu-gcc
LD := ppu-gcc

# Goes up by one with every patch; first line of the log, VERSION.TXT and
# the header of autotest_result.txt.
PATCHLEVEL := 70
VERSION    := 0.2
OUT_PKG    := cellbandicoot-$(VERSION).pkg

ROOT := ..
OBJ  := build/obj

#----------------------------------------------------------------------------
# Platform side (source/*.c): PSL1GHT headers, never the game's.
#----------------------------------------------------------------------------
PLAT_CFLAGS := -O2 -Wall -std=gnu11 -MMD -MP
PLAT_CFLAGS += -D__PS3__ -DPS3_APPID=\"$(APPID)\" -DPS3_PATCHLEVEL=$(PATCHLEVEL)
PLAT_CFLAGS += -Isource $(LIBPSL1GHT_INC)

# ps3_video.c goes at -O1 -fno-inline on purpose: PSL1GHT's syscall stubs are
# data indirection symbols, not normal functions, and aggressive inlining
# breaks their resolution at link time.
PLAT_CFLAGS_VIDEO := $(filter-out -O2,$(PLAT_CFLAGS)) -O1 -fno-inline

PLAT_SRCS := main.c ps3_log.c ps3_pad.c ps3_video.c ps3_rsx.c ps3_audio.c ps3_test.c ps3_spu.c game/c1_support.c
PLAT_OBJS := $(PLAT_SRCS:%.c=$(OBJ)/plat/%.o) $(OBJ)/plat/ps3_stack.o $(OBJ)/plat/c1_spu_elf.o

#----------------------------------------------------------------------------
# Game side: the decompiled game (../src) and its platform functions
# (source/game/c1_glue.c), with the game's headers.
#
# -fsigned-char         the PSX compiler's char is signed; PowerPC's is not.
# -fwrapv               signed overflow wraps, as the game expects.
# -ffp-contract=off     no fused multiply-add: same float results as the PC.
# -fno-strict-aliasing  decompiled code reads the same memory as many types.
# -fplan9-extensions    the decompilation uses anonymous struct members.
# -O1                   what hosttest/ checks against the PC; the same flags
#                       are in hosttest/build.sh and must stay equal.
# -DCFLAGS_EXTENSIONS   upstream's PC build has them: the 60 fps support
#                       (source/game/c1_ext.c stands in for src/ext).
# -DC1_PSX_EXACT        with the extensions, 30 fps exactly as without them
#                       (as on the PSX): whole ticks (with doubles the
#                       objects' steps round otherwise and the demos drift)
#                       and the PSX's polygon list sizes (hosttest/).
#----------------------------------------------------------------------------
GAME_CFLAGS := -O1 -std=gnu11 -mcpu=cell -mminimal-toc -fplan9-extensions -fsigned-char -fwrapv
GAME_CFLAGS += -ffp-contract=off -fno-strict-aliasing -MMD -MP
GAME_CFLAGS += -D__PS3__ -DCFLAGS_EXTENSIONS -DC1_PSX_EXACT -I$(ROOT)/src -Isource/game

GAME_SRCS := $(notdir $(wildcard $(ROOT)/src/*.c)) pc/math.c pc/gfx/soft.c pc/gfx/c1_vtx.c pc/gfx/tex.c pc/sound/util.c
GAME_OBJS := $(GAME_SRCS:%.c=$(OBJ)/game/%.o) $(OBJ)/game/c1_glue.o $(OBJ)/game/c1_play.o $(OBJ)/game/c1_menu.o $(OBJ)/game/c1_qol.o $(OBJ)/game/c1_testlv.o $(OBJ)/game/c1_ext.o $(OBJ)/game/c1_sound.o $(OBJ)/game/c1_synth.o $(OBJ)/game/c1_spu_audio.o

OBJS := $(PLAT_OBJS) $(GAME_OBJS)

# -lrt and -llv2 are MANDATORY: without them the binary links with no errors,
# the PKG installs, and opening it gives a black screen and back to the XMB
# without ever reaching main().
LIBS := gcm_sys rsx sysutil io audio rt lv2 m

.PHONY: all clean check-toolchain getlog pkgdirs

# The PKG to install is the .gnpdrm.pkg (the one that went through
# package_finalize), not the bare .pkg.
all: $(TARGET).pkg
	@cp $(TARGET).gnpdrm.pkg $(OUT_PKG)
	@echo ""
	@echo "PKG to install: $(CURDIR)/$(OUT_PKG)"
	@ls -la $(OUT_PKG)

$(OBJ)/plat/%.o: source/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PLAT_CFLAGS) -c $< -o $@

$(OBJ)/plat/ps3_video.o: source/ps3_video.c
	@mkdir -p $(dir $@)
	$(CC) $(PLAT_CFLAGS_VIDEO) -c $< -o $@

$(OBJ)/plat/ps3_stack.o: source/ps3_stack.S
	@mkdir -p $(dir $@)
	$(CC) -c $< -o $@

# The patch level is printed by ps3_log.c and ps3_test.c: rebuild them when
# the Makefile changes.
$(OBJ)/plat/ps3_log.o $(OBJ)/plat/ps3_test.o: Makefile

# The game compiles with the warnings of decompiled code silenced, so that
# only the warnings of OUR code show (c1_glue.c keeps them).
$(OBJ)/game/main.o: $(ROOT)/src/main.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -w -Dmain=c1_main -c $< -o $@

$(OBJ)/game/%.o: $(ROOT)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -w -c $< -o $@

$(OBJ)/game/c1_glue.o: source/game/c1_glue.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_play.o: source/game/c1_play.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_menu.o: source/game/c1_menu.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_qol.o: source/game/c1_qol.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_testlv.o: source/game/c1_testlv.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_ext.o: source/game/c1_ext.c
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

$(OBJ)/game/c1_sound.o: source/game/c1_sound.c source/game/tsf.h source/game/tml.h
	@mkdir -p $(dir $@)
	$(CC) $(GAME_CFLAGS) -Wall -Wno-unused -c $< -o $@

# tsf.h and tml.h (MIT, third party): without -I src, whose math.h would
# shadow the C library's (c1_synth.c); -O2, it runs on the audio thread;
# their warnings off.
SYNTH_CFLAGS := -O2 -std=gnu11 -mcpu=cell -mminimal-toc -ffp-contract=off -MMD -MP -D__PS3__
$(OBJ)/game/c1_synth.o: source/game/c1_synth.c source/game/tsf.h source/game/tml.h
	@mkdir -p $(dir $@)
	$(CC) $(SYNTH_CFLAGS) -w -c $< -o $@

# the music voices' samples when no SPU does them (the SPUs' copy: spu/)
$(OBJ)/game/c1_spu_audio.o: source/game/c1_spu_audio.c source/game/c1_spu_audio.h source/game/c1_gauss.h
	@mkdir -p $(dir $@)
	$(CC) $(SYNTH_CFLAGS) -Wall -c $< -o $@

#----------------------------------------------------------------------------
# The SPUs' program (spu/c1_spu.c, patch 23): the frame's vertices
# (../src/pc/gfx/c1_vtx.c, the same file the PPU compiles) and the music's
# voices (source/game/c1_spu_audio.c). spu-gcc comes with ps3toolchain
# ($(PS3DEV)/spu/bin). The same exactness flags as the game: -fwrapv,
# -ffp-contract=off (no fused multiply-add: the PPU's results to the bit).
# Its ELF goes into the EBOOT as data (_binary_c1_spu_elf_start, ps3_spu.c).
#----------------------------------------------------------------------------
SPU_CC     := $(PS3DEV)/spu/bin/spu-gcc
SPU_CFLAGS := -O2 -Wall -std=gnu11 -fwrapv -ffp-contract=off -fno-strict-aliasing
SPU_SRCS   := spu/c1_spu.c $(ROOT)/src/pc/gfx/c1_vtx.c source/game/c1_spu_audio.c

$(OBJ)/spu/c1_spu.elf: $(SPU_SRCS) $(ROOT)/src/pc/gfx/c1_vtx.h source/game/c1_spu_audio.h source/game/c1_gauss.h
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -I$(ROOT)/src/pc/gfx -Isource/game $(SPU_SRCS) -o $@

$(OBJ)/plat/c1_spu_elf.o: $(OBJ)/spu/c1_spu.elf
	@mkdir -p $(dir $@)
	cd $(dir $<) && ppu-objcopy -I binary -O elf64-powerpc -B powerpc:common64 \
	  --rename-section .data=.rodata,alloc,load,readonly,data,contents c1_spu.elf $(abspath $@)

# --wrap=NSInit: demo runs enter the level as from the main menu (c1_glue.c).
$(TARGET).elf: $(OBJS)
	$(LD) $(OBJS) $(LIBPSL1GHT_LIB) -Wl,--wrap=NSInit -Wl,-Map,build/$(TARGET).map -o $(TARGET).elf $(foreach lib,$(LIBS),-l$(lib))

#----------------------------------------------------------------------------
# PKG content and icon
#
# pkgfiles/ mirrors the PKG, NOT its USRDIR: what must end up in USRDIR goes
# in pkgfiles/USRDIR/. The game data does NOT go here: the user copies their
# own files to USRDIR/streams by FTP.
#
# VERSION.TXT tells which build is installed on the console. RELOAD.SELF is
# the same program as a plain SELF: the test mode starts every run in a fresh
# process with it (EBOOT.BIN is NPDRM and sysProcessExitSpawn2 cannot start
# it).
#----------------------------------------------------------------------------
$(PKGFILES)/USRDIR/VERSION.TXT: $(OBJS)
	@mkdir -p $(PKGFILES)/USRDIR
	@echo "$(TITLE) -- $(VERSION) -- patch $(PATCHLEVEL) -- `date +%Y-%m-%d\ %H:%M`" > $@

$(PKGFILES)/USRDIR/RELOAD.SELF: $(TARGET).self
	@mkdir -p $(PKGFILES)/USRDIR
	cp $< $@

pkgdirs:
	@for d in $(PKG_DIRS); do mkdir -p "$(PKGFILES)/$$d"; done

# XMB icon (320x176 PNG) by Mayo1970. If it is missing, a plain one is
# generated so the build does not stop.
$(ICON0):
	@echo "No ICON0.PNG, generating a 320x176 placeholder..."
	@python3 -c "import zlib,struct;w,h=320,176;\
rows=b''.join(b'\x00'+bytes([200,90,20,255])*w for _ in range(h));\
png=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d));\
open('$(ICON0)','wb').write(b'\x89PNG\r\n\x1a\n'+png(b'IHDR',struct.pack('>IIBBBBB',w,h,8,6,0,0,0))+png(b'IDAT',zlib.compress(rows))+png(b'IEND',b''))"

$(TARGET).pkg: $(PKGFILES)/USRDIR/VERSION.TXT $(PKGFILES)/USRDIR/RELOAD.SELF $(ICON0) | pkgdirs

-include $(OBJS:.o=.d)

check-toolchain:
	@echo "PS3DEV   = $(PS3DEV)"
	@echo "ppu_rules: `test -f $(PS3DEV)/ppu_rules && echo OK || echo MISSING`"
	@$(CC) --version | head -1
	@echo "APPID    = $(APPID)  (length: `printf '%s' '$(APPID)' | wc -c`, MUST be 9)"
	@for l in $(LIBS); do \
	   if [ -f "$(PS3DEV)/ppu/lib/lib$$l.a" ]; then printf "  OK      lib%s.a\n" "$$l"; \
	   elif $(CC) -print-file-name=lib$$l.a | grep -q /; then printf "  OK      lib%s.a (gcc sysroot)\n" "$$l"; \
	   else printf "  MISSING lib%s.a\n" "$$l"; fi; \
	 done

# Fetch the log and the test results without leaving the terminal.
#   make getlog PS3IP=192.168.1.50
PS3USER ?= anonymous:anonymous
getlog:
	@test -n "$(PS3IP)" || (echo "Usage: make getlog PS3IP=<ip>"; exit 1)
	curl -s -u $(PS3USER) ftp://$(PS3IP)/dev_hdd0/game/$(APPID)/USRDIR/cellbandicoot_log.txt -o cellbandicoot_log.txt
	curl -s -u $(PS3USER) ftp://$(PS3IP)/dev_hdd0/game/$(APPID)/USRDIR/autotest_result.txt -o autotest_result.txt
	@tail -5 cellbandicoot_log.txt; tail -3 autotest_result.txt

clean:
	rm -f cellbandicoot-*.pkg $(TARGET)*.elf $(TARGET)*.self $(TARGET)*.pkg
	rm -rf build pkgfiles
