CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS ?= -Isrc
LDFLAGS ?=

# This workstation's macOS 27 SDK uses a .tbd architecture unknown to its
# installed linker. Prefer its compatible 26.5 SDK when both are present.
ifeq ($(shell uname -s),Darwin)
ifneq ($(wildcard /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk),)
CPPFLAGS += -isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
LDFLAGS += -isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
endif
endif

ARCADE_TOOLS := ../../../F030Arcade/third_party
VASM := $(ARCADE_TOOLS)/vasm/vasmm68k_mot
VLINK := $(ARCADE_TOOLS)/vlink/vlink
HATARI := ../../../F030Arcade/third_party/hatari/build/src/hatari
ifeq ($(OS),Windows_NT)
HATARI := ../../../F030Arcade/third_party/hatari/build/src/hatari.exe
endif
# This Windows workstation's patched Hatari is the MSYS2 ucrt64 build (scripts/make_win.sh).
ifneq ($(wildcard ../../../F030Arcade/third_party/hatari/build-ucrt64/src/hatari.exe),)
HATARI := ../../../F030Arcade/third_party/hatari/build-ucrt64/src/hatari.exe
endif
CROSS_CC ?= ../../../cross-mint/bin/m68k-atari-mintelf-gcc
GAME_SOURCE := third_party/none
# The ROM as the user supplied it: .sfc, .smc or a ZIP holding one.
ROM ?= $(subst ?,$(space),$(firstword $(subst $(space),?,$(wildcard assets/Axelay\ (USA).sfc assets/Axelay\ (USA).smc assets/Axelay\ (USA).zip))))
empty :=
space := $(empty) $(empty)
escape_space = $(subst $(space),\$(space),$(1))
ROM_PREREQUISITE := $(call escape_space,$(ROM))

.PHONY: all axlx-source axlx run-axlx test-emit check-tc test-tc test-m7 check-snap check-snaps check-dsp-model test-ppu test-palette test-spc clean FORCE
all: axlx-source

build:
	mkdir -p build

# 65816 -> 68030 translation of the ROM's program (tools/smkx, from the
# F030SMK port, by way of F030CT). Everything under build/axlx is derived from the ROM and
# stays untracked.
AXLX := build/axlx
AXLX_FRAMES ?= 0
AXLX_RENDER_EVERY ?= 1
AXLX_SNAP_EVERY ?= 0
AXLX_SNAP_FROM ?= 0
AXLX_PARTIAL ?= 2                  # partial rendering: 0 off, 1 changed rows only, 2 also skips unchanged pictures
AXLX_PARTIAL_CHECK ?= 0            # 1: every DSP picture is compared with the CPU's (slow)
AXLX_M7_DSP ?= 1
AXLX_PROFILE ?= 0
ifeq ($(AXLX_PROFILE),1)
AXLX_PROF_DEF := -DSMKX_PROFILE -DPPU_PROFILE
endif
AXLX_PROFILE_FROM ?= 0
# 0: release build, without the call-site notes of the generic memory helpers
# (the status line's "from" and the profile's attribution need them).
AXLX_DIAG ?= 1
# 1: the SPC700 gets 1/60 s per frame (music tempo); 0: only when polled
# (default while sound is deferred: the driver costs ~370 ms per frame).
AXLX_APU_FRAME ?= 0
# Chrono Trigger's Gfx_DecompressEntry natively (falcon/ct_lz.s, F030CT's;
# off: FF6 has no such routine, see ROADMAP.md). AXLX_LZ_CHECK=1 also runs
# the translation after it and compares WRAM at every call.
AXLX_LZ ?= 0
AXLX_LZ_CHECK ?= 0
# 1: the screen in true colour (RGB565), drawn by the true-colour DSP
# renderer (falcon/dsp/tc.asm, src/smkx_tc.c), the CPU's ppu_render_565 for
# frames it cannot take; 0: the planar renderer and the palette paths.
AXLX_TC ?= 0
# CPU-planned list compositor is experimental: stage-1 planning stalls the
# CPU. Use the whole-frame DSP path until dirty planning moves to the DSP.
AXLX_LC ?= 0
AXLX_LC_BLIT_MIN ?= 24
AXLX_LC_SYNC ?= 0
AXLX_LC_DIAG ?= 0
AXLX_LC_CHECK ?= 0
AXLX_LC_CHECK_FROM ?= 0
AXLX_LC_ALLPAGES ?= 0
AXLX_LC_MATH ?= 1
AXLX_LC_FIXED ?= 1                 # 1: Mode 7 rows, colour math and HDMA layout splits take the compositor's fixed screen plan (this port's); 0: the exact renderer draws them (F030CT)
AXLX_LC_SPLIT ?= 0
LC_ACTIVE := $(if $(filter 1,$(AXLX_TC)),0,$(AXLX_LC))
# 1: no SPC700 once the game's driver would start; port writes are echoed
# (src/smkx_apu.c). FF6's driver costs the 68030 minutes for the title theme.
AXLX_APU_ECHO ?= 0
# 1: stage 2's logic on its own, timed (falcon/s2_rt.s): S2_TICKS game ticks
# from each captured state next to the program.
AXLX_S2 ?= 0
AXLX_S2_TICKS ?= 60
AXLX_S2_PROF ?= 0               # 1: PC samples (tools/s2_prof.py)
AXLX_S2_LIVE ?= 0               # 1 (with S2_DRAW=2): pictures and ticks as the game is played (falcon/s2_live.s)
AXLX_S2_PACE ?= 100             # ticks per 100 V-blanks at the most
# 1: the game from its start, stage AXLX_S2_STAGE first, stage 2 by its own pictures (falcon/s2_play.s);
# AXLX_S2_TICKS=0: no end
AXLX_S2_PLAY ?= 0
AXLX_S2_STAGE ?= 2
AXLX_S2_SAFE ?= 0               # 1: the ship is never lost (tests)
AXLX_S2_FROM ?= 0               # 1: stage 2 starts from the state S2ST00.BIN next to the program (tests)
AXLX_S2_LAYER ?= 1              # 0: stage 2 without the moving background behind and the stars (tests)
AXLX_S2_DRAW ?= 0               # 2: stage 2's pictures too (src/s2_pic.c), one every second tick; 0: only its logic
# Translated sources assembled at a time (only those newer than their objects).
ASM_JOBS ?= 8
# Scripted joypad input, FRAME:PAD pairs (tools/smkx/input_script.py).
AXLX_INPUT ?=
AXLX_PY := $(wildcard tools/smkx/*.py) tools/smkx/dispatch_targets.txt tools/smkx/natives.txt tools/smkx/probes.txt tools/smkx/interrupt_targets.txt \
  tools/smkx/marks.txt tools/smkx/tables.txt tools/smkx/vectors.txt tools/smkx/wide_index.txt

$(AXLX)/sources.txt: $(AXLX_PY) tools/axl_trace.py $(wildcard $(GAME_SOURCE)/src/*/*.asm $(GAME_SOURCE)/include/*.inc) $(ROM_PREREQUISITE)
	python3 -m tools.smkx "$(ROM)" $(AXLX)

axlx-source: $(AXLX)/sources.txt

# The video adapter's C code, cross-compiled freestanding for the 68030.
CROSS_CFLAGS := -m68030 -O2 -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
  -fomit-frame-pointer -nostdlib -Wall -Wextra -Isrc
ifeq ($(AXLX_TC),1)
AXLX_DSP_OBJ := $(AXLX)/smkx_tc.o $(AXLX)/ppu_rows.o
AXLX_DSP_BIN := $(AXLX)/tc.bin $(AXLX)/tc7.bin
else
AXLX_DSP_OBJ := $(AXLX)/smkx_ppu.o
AXLX_DSP_BIN :=
endif
ifeq ($(LC_ACTIVE),1)
AXLX_LC_OBJ := $(AXLX)/lc_plan.o $(AXLX)/smkx_lc.o
AXLX_LC_BIN := $(AXLX)/ppulc.bin $(AXLX)/ppulcw.bin $(AXLX)/ppulc7.bin
endif
AXLX_C_OBJ := $(AXLX_LC_OBJ) $(AXLX)/snes_ppu.o $(AXLX)/smkx_video.o $(AXLX)/palette.o $(AXLX)/smkx_m7.o \
  $(AXLX)/m7_plan.o $(AXLX)/spc700.o $(AXLX)/smkx_apu.o $(AXLX)/axl_music.o $(AXLX_DSP_OBJ) $(AXLX)/ppu_dsp_plan.o
ifeq ($(strip $(AXLX_S2_DRAW)),2)
AXLX_C_OBJ += $(AXLX)/s2_glue.o $(AXLX)/s2_pic.o
$(AXLX)/s2_glue.o $(AXLX)/s2_pic.o: src/s2_types.h src/s2_pic.h src/s2_dsp.h
$(AXLX)/s2_glue.o: AXLX_FIXED := -DS2_DRAW=$(strip $(AXLX_S2_DRAW))
ifeq ($(strip $(AXLX_S2_LAYER)),1)
$(AXLX)/s2_pic.o: AXLX_FIXED := -DS2D_WITH_LAYER
endif
AXLX_DSP_BIN += $(AXLX)/s2obj.bin
endif

# C that translated code calls (the APU glue) runs with the VBL enabled; the
# VBL runs the translated NMI on the interrupted registers, so gcc must not
# borrow a5 (WRAM) or a6 (the 65816 stack) there (F030SMK's finding).
$(AXLX)/spc700.o $(AXLX)/smkx_apu.o $(AXLX)/axl_music.o: AXLX_FIXED := -ffixed-a5 -ffixed-a6 -DSMKX_APU_FRAME=$(AXLX_APU_FRAME) -DSMKX_APU_ECHO=$(AXLX_APU_ECHO)
$(AXLX_LC_OBJ): AXLX_FIXED := -DLC_PROF -DLC_FIXED=$(AXLX_LC_FIXED) -DLC_BLIT_MIN=$(AXLX_LC_BLIT_MIN) -DLC_REFUSE_MATH=$(AXLX_LC_MATH) -DLC_SPLIT_RING=$(AXLX_LC_SPLIT) -DSMKX_LC_SYNC=$(if $(filter 1,$(AXLX_LC_CHECK)),1,$(AXLX_LC_SYNC)) -DSMKX_LC_CHECK=$(AXLX_LC_CHECK) -DSMKX_SNAP_FROM=$(AXLX_LC_CHECK_FROM) -DSMKX_LC_ALLPAGES=$(AXLX_LC_ALLPAGES) -DSMKX_LC_DIAG=$(AXLX_LC_DIAG)

$(AXLX)/%.o: src/%.c src/snes_ppu.h src/palette.h src/smkx_m7.h src/m7_plan.h src/smkx_prof.h src/spc700.h \
  src/smkx_ppu.h src/ppu_dsp.h src/ppu_tc.h src/ppu_rows.h src/lc_plan.h $(AXLX)/flags.stamp | $(AXLX)/sources.txt
	$(CROSS_CC) $(CROSS_CFLAGS) $(AXLX_FIXED) $(AXLX_PROF_DEF) -DSMKX_TC=$(AXLX_TC) -DSMKX_LC=$(LC_ACTIVE) -DSMKX_PARTIAL_CHECK=$(AXLX_PARTIAL_CHECK) -DSMKX_PARTIAL=$(AXLX_PARTIAL) -c -o $@ $<

# Build switches are inputs too: the stamp changes whenever they do.
AXLX_FLAGS := FRAMES=$(AXLX_FRAMES) RENDER_EVERY=$(AXLX_RENDER_EVERY) \
  SNAP_EVERY=$(AXLX_SNAP_EVERY) SNAP_FROM=$(AXLX_SNAP_FROM) M7_DSP=$(AXLX_M7_DSP) PROFILE=$(AXLX_PROFILE) \
  PROFILE_FROM=$(AXLX_PROFILE_FROM) PARTIAL_CHECK=$(AXLX_PARTIAL_CHECK) PARTIAL=$(AXLX_PARTIAL) APU_FRAME=$(AXLX_APU_FRAME) APU_ECHO=$(AXLX_APU_ECHO) DIAG=$(AXLX_DIAG) LZ=$(AXLX_LZ) LZ_CHECK=$(AXLX_LZ_CHECK) TC=$(AXLX_TC)
AXLX_FLAGS += LC=$(LC_ACTIVE) LC_BLIT_MIN=$(AXLX_LC_BLIT_MIN) LC_MATH=$(AXLX_LC_MATH) LC_FIXED=$(AXLX_LC_FIXED) LC_SPLIT=$(AXLX_LC_SPLIT) LC_SYNC=$(AXLX_LC_SYNC) LC_CHECK=$(AXLX_LC_CHECK) LC_CHECK_FROM=$(AXLX_LC_CHECK_FROM) LC_ALLPAGES=$(AXLX_LC_ALLPAGES) LC_DIAG=$(AXLX_LC_DIAG)
ifneq ($(AXLX_S2),0)
AXLX_FLAGS += S2=$(AXLX_S2) S2_TICKS=$(AXLX_S2_TICKS) S2_PROF=$(AXLX_S2_PROF) S2_DRAW=$(AXLX_S2_DRAW) S2_LAYER=$(AXLX_S2_LAYER) S2_LIVE=$(AXLX_S2_LIVE) S2_PACE=$(AXLX_S2_PACE) S2_PLAY=$(AXLX_S2_PLAY) S2_STAGE=$(AXLX_S2_STAGE) S2_SAFE=$(AXLX_S2_SAFE) S2_FROM=$(AXLX_S2_FROM)
endif
$(AXLX)/flags.stamp: FORCE | $(AXLX)/sources.txt
	@test "$$(cat $@ 2>/dev/null)" = "$(AXLX_FLAGS)" || { echo "$(AXLX_FLAGS)" > $@; rm -f $(AXLX)/AXLX.TOS; }

FORCE:

$(AXLX)/m7c2p.bin: falcon/dsp/m7c2p.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot $< $@

# Stage 2's pictures (src/s2_pic.c)
$(AXLX)/s2obj.bin: falcon/dsp/s2obj.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot $< $@

$(AXLX)/input.s: tools/smkx/input_script.py FORCE | $(AXLX)/sources.txt
	python3 -m tools.smkx.input_script "$(AXLX_INPUT)" $@

$(AXLX)/oklab555.bin: tools/smkx/oklab.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.oklab $@

# The info screen and the player's files, read at startup (tools/port_info.py,
# tools/games.py): run every time, rewritten only when it changes.
# INFO_WAIT=n keeps the screen n seconds (a key skips); a release uses it.
INFO_WAIT ?= 0
$(AXLX)/info.i: $(AXLX)/sources.txt ../../tools/port_info.py ../../tools/games.py FORCE
	python3 ../../tools/port_info.py axelay $@ --rom $(AXLX)/axelay.sfc --wait $(INFO_WAIT)

$(AXLX)/AXLX.TOS: $(AXLX)/sources.txt falcon/smkx_rt.s falcon/s2_rt.s falcon/s2_walk.s falcon/s2_live.s falcon/s2_play.s falcon/s2_nat.s falcon/smkx_rt.i falcon/smkx_info.s $(AXLX)/info.i \
  falcon/smkx_video.s falcon/smkx_lcput.s falcon/ssi_play.s falcon/smkx_m7dsp.s falcon/smkx_dspboot.s $(AXLX_C_OBJ) $(AXLX)/flags.stamp \
  $(AXLX)/oklab555.bin $(AXLX)/m7c2p.bin $(AXLX)/ppu.bin $(AXLX)/ppu7.bin $(AXLX)/ppuw.bin $(AXLX)/ppuret.bin $(AXLX_LC_BIN) $(AXLX_DSP_BIN) $(AXLX)/input.s
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -Ifalcon -I$(AXLX) -DSMKX_FRAMES=$(AXLX_FRAMES) \
	  -DSMKX_RENDER_EVERY=$(AXLX_RENDER_EVERY) -DSMKX_SNAP_EVERY=$(AXLX_SNAP_EVERY) -DSMKX_SNAP_FROM=$(AXLX_SNAP_FROM) -DSMKX_LC=$(LC_ACTIVE) \
	  -DSMKX_M7_DSP=$(AXLX_M7_DSP) -DSMKX_PROFILE_FROM=$(AXLX_PROFILE_FROM) -DSMKX_DIAG=$(AXLX_DIAG) -DCT_LZ=$(AXLX_LZ) -DCT_LZ_CHECK=$(AXLX_LZ_CHECK) -DSMKX_TC=$(AXLX_TC) \
	  -DSMKX_S2=$(AXLX_S2) -DS2_TICKS=$(AXLX_S2_TICKS) -DS2_PROF=$(AXLX_S2_PROF) -DS2_DRAW=$(AXLX_S2_DRAW) -DS2_LAYER=$(AXLX_S2_LAYER) -DS2_LIVE=$(AXLX_S2_LIVE) -DS2_PACE=$(AXLX_S2_PACE) -DS2_PLAY=$(AXLX_S2_PLAY) -DS2_STAGE=$(AXLX_S2_STAGE) -DS2_SAFE=$(AXLX_S2_SAFE) -DS2_FROM=$(AXLX_S2_FROM) -o $(AXLX)/rt.o falcon/smkx_rt.s
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -o $(AXLX)/tables.o $(AXLX)/smkx_tables.s
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -o $(AXLX)/input.o $(AXLX)/input.s
	sed 's/\.s$$//' $(AXLX)/sources.txt | xargs -P $(ASM_JOBS) -I{} sh -c \
	  'test $(AXLX)/{}.o -nt $(AXLX)/{}.s && test $(AXLX)/{}.o -nt falcon/smkx_rt.i || \
	   { $(VASM) -Felf -m68030 -quiet -nowarn=62 -Ifalcon -o $(AXLX)/{}.new $(AXLX)/{}.s && mv $(AXLX)/{}.new $(AXLX)/{}.o; } || exit 255'
	$(VLINK) -b ataritos -tos-flags 1 -M$(AXLX)/AXLX.map -o $@ $(AXLX)/rt.o \
	  $$(sed 's/\.s$$/.o/;s|^|$(AXLX)/|' $(AXLX)/sources.txt) $(AXLX)/tables.o $(AXLX)/input.o $(AXLX_C_OBJ)

axlx: $(AXLX)/AXLX.TOS

# The emitter's instruction sequences against a 65816 reference on a 68030
# model (needs vasm and `pip install machine68k`; tools/emit_bench.py).
test-emit:
	VASM=$(VASM) python3 -m tools.emit_tests -j $(ASM_JOBS)

run-axlx: axlx
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $(AXLX)/AXLX.TOS --fast --timeout 1800

# The DSP Mode 7 kernel against the C reference: random VRAM and lines.
$(AXLX)/t_%.o: src/%.c src/snes_ppu.h src/m7_plan.h src/ppu_dsp.h
	mkdir -p $(AXLX)
	$(CROSS_CC) $(CROSS_CFLAGS) -c -o $@ $<

M7TEST_OBJ := $(AXLX)/t_m7test.o $(AXLX)/t_m7_plan.o $(AXLX)/t_snes_ppu.o

$(AXLX)/M7TEST.TOS: falcon/m7test.s $(AXLX)/m7c2p.bin $(M7TEST_OBJ)
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -I$(AXLX) -o $(AXLX)/m7test.o falcon/m7test.s
	$(VLINK) -b ataritos -tos-flags 1 -o $@ $(AXLX)/m7test.o $(M7TEST_OBJ)

test-m7: $(AXLX)/M7TEST.TOS
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $< --tag m7test --grep M7TEST --fast --timeout 800
	@grep -a "M7TEST lines" $(AXLX)/m7test-stderr.log | tail -1 | tee /dev/stderr | grep -q 'words $$00000000'

# The DSP renderer against the host model on real frames (build/dsp_snap
# packs them from the snapshots).
PPUTEST_FRAMES ?= $(AXLX)/pputest/field1.BIN $(AXLX)/pputest/field2.BIN $(AXLX)/pputest/menu1.BIN \
  $(AXLX)/pputest/menu2.BIN $(AXLX)/pputest/title1.BIN $(AXLX)/pputest/title2.BIN \
  $(AXLX)/pputest/intro1.BIN $(AXLX)/pputest/intro2.BIN $(AXLX)/pputest/intro3.BIN \
  $(AXLX)/pputest/wipe1.BIN $(AXLX)/pputest/wipe2.BIN $(AXLX)/pputest/wipe3.BIN \
  $(AXLX)/pputest/reveal1.BIN $(AXLX)/pputest/edge1.BIN \
  $(AXLX)/pputest/palace1.BIN $(AXLX)/pputest/bird1.BIN $(AXLX)/pputest/fog1.BIN

$(AXLX)/ppu.bin: falcon/dsp/ppu.asm falcon/dsp/retained.inc tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=0 --define WIN=0 --define LCB=0 $< $@

$(AXLX)/ppulc.bin: falcon/dsp/ppu.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=0 --define WIN=0 --define LCB=1 $< $@

$(AXLX)/ppulcw.bin: falcon/dsp/ppu.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=0 --define WIN=1 --define LCB=1 $< $@

$(AXLX)/ppulc7.bin: falcon/dsp/ppu.asm tools/smkx/dsp_asm.py
	python3 -m tools.smkx.dsp_asm --boot --define M7K=1 --define WIN=0 --define LCB=1 $< $@

# The same source for frames whose visible rows are all Mode 7.
$(AXLX)/ppu7.bin: falcon/dsp/ppu.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=1 --define WIN=0 --define LCB=0 $< $@

# And for tile frames with main-screen windows.
$(AXLX)/ppuw.bin: falcon/dsp/ppu.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=0 --define WIN=1 --define LCB=0 $< $@

PPUTEST_RANDOM ?= 32

build/dsp_rand: tools/dsp_rand.c tools/dsp_model.c tools/dsp_model.h src/ppu_dsp_plan.c src/ppu_dsp.h src/m7_plan.c \
  src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(LDFLAGS) -o $@ tools/dsp_rand.c tools/dsp_model.c \
	  src/ppu_dsp_plan.c src/snes_ppu.c src/m7_plan.c

# Real frames first, then random ones (flips, 16x16 tiles, mode 0, ...).
$(AXLX)/ppu_tests.bin: build/dsp_snap build/dsp_rand $(PPUTEST_FRAMES)
	build/dsp_snap $(AXLX)/axelay.sfc $(PPUTEST_FRAMES) -pack $(AXLX)/ppu_tests_real.bin
	build/dsp_rand $(PPUTEST_RANDOM) 0x5eed $(AXLX)/ppu_tests_rand.bin > $(AXLX)/ppu_tests_rand.txt
	python3 -c "import sys,struct; a,b=(open(f,'rb').read() for f in sys.argv[1:3]); \
	  open(sys.argv[3],'wb').write(b'PPU2'+struct.pack('>I',struct.unpack('>I',a[4:8])[0]+struct.unpack('>I',b[4:8])[0])+a[8:]+b[8:])" \
	  $(AXLX)/ppu_tests_real.bin $(AXLX)/ppu_tests_rand.bin $@

$(AXLX)/t_pputest.o: src/pputest.c src/ppu_dsp.h src/snes_ppu.h src/smkx_prof.h
	mkdir -p $(AXLX)
	$(CROSS_CC) $(CROSS_CFLAGS) -c -o $@ $<

$(AXLX)/PPUTEST.TOS: falcon/pputest.s falcon/ssi_play.s falcon/smkx_dspboot.s $(AXLX)/ppu.bin $(AXLX)/ppu7.bin $(AXLX)/ppuw.bin $(AXLX)/ppu_tests.bin \
  $(AXLX)/t_pputest.o
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -I$(AXLX) -Ifalcon -o $(AXLX)/pputest.o falcon/pputest.s
	$(VLINK) -b ataritos -tos-flags 1 -o $@ $(AXLX)/pputest.o $(AXLX)/t_pputest.o

# The chunky true-colour core, timed (analysis/ct.md, "True colour").
$(AXLX)/tcbench.bin: falcon/dsp/tcbench.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot $< $@

$(AXLX)/t_tcbench.o: src/tcbench.c src/smkx_prof.h
	mkdir -p $(AXLX)
	$(CROSS_CC) $(CROSS_CFLAGS) -c -o $@ $<

$(AXLX)/TCBENCH.TOS: falcon/tcbench.s falcon/smkx_dspboot.s $(AXLX)/tcbench.bin $(AXLX)/t_tcbench.o
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -I$(AXLX) -Ifalcon -o $(AXLX)/tcbench.o falcon/tcbench.s
	$(VLINK) -b ataritos -tos-flags 1 -o $@ $(AXLX)/tcbench.o $(AXLX)/t_tcbench.o

test-tcbench: $(AXLX)/TCBENCH.TOS
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $< --tag tcbench --grep TCBENCH --fast --timeout 600

test-ppu: $(AXLX)/PPUTEST.TOS
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $< --tag pputest --grep PPUTEST --fast --timeout 800
	@grep -a "PPUTEST frames" $(AXLX)/pputest-stderr.log | tail -1 | tee /dev/stderr | grep -q 'words $$00000000'

# The true-colour renderer (src/ppu_tc.h): its host checks and TCTEST.
TC_HOST := tools/tc_model.c tools/tc_pack.c src/ppu_tc.c src/snes_ppu.c src/ppu_dsp_plan.c src/ppu_rows.c src/m7_plan.c
build/tc_snap: tools/tc_snap.c $(TC_HOST) tools/tc_model.h src/ppu_tc.h src/ppu_dsp.h src/ppu_rows.h src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(LDFLAGS) -o $@ tools/tc_snap.c $(TC_HOST)
build/tc_rand: tools/tc_rand.c $(TC_HOST) tools/tc_model.h src/ppu_tc.h src/ppu_dsp.h src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(LDFLAGS) -o $@ tools/tc_rand.c $(TC_HOST)

check-tc: build/tc_snap build/tc_rand
	build/tc_snap $(AXLX)/axelay.sfc $(AXLX)/F*.BIN | tail -1
	build/tc_rand 400 0x5eed | tail -1

$(AXLX)/tc.bin: falcon/dsp/tc.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define TC7=0 $< $@

$(AXLX)/tc7.bin: falcon/dsp/tc.asm tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define TC7=1 $< $@

TCTEST_FRAMES ?= $(PPUTEST_FRAMES)
TCTEST_RANDOM ?= 24
$(AXLX)/tc_tests.bin: build/tc_snap build/tc_rand $(TCTEST_FRAMES)
	build/tc_snap $(AXLX)/axelay.sfc $(TCTEST_FRAMES) -pack $(AXLX)/tc_tests_real.bin > /dev/null
	build/tc_rand $(TCTEST_RANDOM) 0x5eed $(AXLX)/tc_tests_rand.bin > $(AXLX)/tc_tests_rand.txt
	python3 -c "import sys,struct; a,b=(open(f,'rb').read() for f in sys.argv[1:3]); \
	  open(sys.argv[3],'wb').write(b'TCP1'+struct.pack('>I',struct.unpack('>I',a[4:8])[0]+struct.unpack('>I',b[4:8])[0])+a[8:]+b[8:])" \
	  $(AXLX)/tc_tests_real.bin $(AXLX)/tc_tests_rand.bin $@

$(AXLX)/t_tctest.o: src/tctest.c src/ppu_dsp.h src/ppu_tc.h src/snes_ppu.h src/smkx_prof.h
	$(CROSS_CC) $(CROSS_CFLAGS) -c -o $@ $<

$(AXLX)/TCTEST.TOS: falcon/tctest.s falcon/smkx_dspboot.s $(AXLX)/tc.bin $(AXLX)/tc7.bin $(AXLX)/tc_tests.bin $(AXLX)/t_tctest.o
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -I$(AXLX) -Ifalcon -o $(AXLX)/tctest.o falcon/tctest.s
	$(VLINK) -b ataritos -tos-flags 1 -o $@ $(AXLX)/tctest.o $(AXLX)/t_tctest.o

test-tc: $(AXLX)/TCTEST.TOS
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $< --tag tctest --grep TCTEST --fast --timeout 1500
	@grep -a "TCTEST frames" $(AXLX)/tctest-stderr.log | tail -1 | tee /dev/stderr | grep -q 'words $$00000000'

build/palette_test: tools/palette_test.c src/palette.c src/palette.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/palette_test.c src/palette.c

# The SPC700 interpreter on CT's own sound driver (host).
build/spc_test: tools/spc_test.c src/spc700.c src/spc700.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/spc_test.c src/spc700.c

test-spc: build/spc_test $(AXLX)/sources.txt
	build/spc_test $(AXLX)/axelay.sfc

test-palette: build/palette_test $(AXLX)/oklab555.bin
	build/palette_test $(AXLX)/oklab555.bin

# SNAP.BIN from the runtime: Falcon planes and palette against the host.
build/ppu_snap: tools/ppu_snap.c src/snes_ppu.c src/snes_ppu.h src/palette.c src/palette.h src/ppu_dsp_plan.c \
  src/ppu_dsp.h src/m7_plan.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/ppu_snap.c src/snes_ppu.c src/palette.c src/ppu_dsp_plan.c \
	  src/m7_plan.c

build/win_test: tools/win_test.c src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/win_test.c src/snes_ppu.c

# snes9x as the reference: its libretro core, from the 1.63 sources
# (fetched from GitHub, built under build/snes9x, untracked), and
# tools/s9x_ref.c, which runs it headless and pairs its frames with the
# port's snapshots by their work RAM.
S9X := build/snes9x
$(S9X)/src/libretro/snes9x_libretro.dylib:
	test -d $(S9X)/src || git clone --depth 1 --branch 1.63 https://github.com/snes9xgit/snes9x.git $(S9X)/src
	$(MAKE) -C $(S9X)/src/libretro platform=osx CXXFLAGS="$(LDFLAGS)" LDFLAGS="$(LDFLAGS)"

S9X_CORE := $(S9X)/src/libretro/snes9x_libretro.$(if $(wildcard $(S9X)/src/libretro/snes9x_libretro.dll),dll,dylib)
build/s9x_ref: tools/s9x_ref.c $(S9X_CORE) | build
	$(CC) $(CPPFLAGS) -I$(S9X)/src/libretro $(CFLAGS) $(LDFLAGS) -o $@ tools/s9x_ref.c

build/ppu_rgb: tools/ppu_rgb.c src/snes_ppu.c src/snes_ppu.h src/ppu_dsp_plan.c src/ppu_dsp.h src/m7_plan.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/ppu_rgb.c src/snes_ppu.c src/ppu_dsp_plan.c src/m7_plan.c

build/ppu_census: tools/ppu_census.c src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/ppu_census.c src/snes_ppu.c

build/win_census: tools/win_census.c src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/win_census.c src/snes_ppu.c

# The DSP renderer's design against the reference, on the snapshots.
build/plan_bench: tools/plan_bench.c tools/dsp_model.h src/ppu_dsp_plan.c src/ppu_dsp.h src/m7_plan.c src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) -g $(LDFLAGS) -o $@ tools/plan_bench.c src/ppu_dsp_plan.c src/snes_ppu.c src/m7_plan.c

build/shift_probe: tools/shift_probe.c tools/plan_bench.c tools/dsp_model.c tools/dsp_model.h src/ppu_dsp_plan.c src/ppu_dsp.h src/m7_plan.c src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) -g $(LDFLAGS) -o $@ tools/shift_probe.c tools/dsp_model.c src/ppu_dsp_plan.c src/snes_ppu.c src/m7_plan.c

build/dsp_snap: tools/dsp_snap.c tools/dsp_model.c tools/dsp_model.h src/ppu_dsp_plan.c src/ppu_dsp.h src/m7_plan.c \
  src/snes_ppu.c src/snes_ppu.h | build
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(LDFLAGS) -o $@ tools/dsp_snap.c tools/dsp_model.c \
	  src/ppu_dsp_plan.c src/snes_ppu.c src/m7_plan.c

check-dsp-model: build/dsp_snap
	build/dsp_snap $(AXLX)/axelay.sfc $(AXLX)/F*.BIN

check-snap: build/ppu_snap $(AXLX)/oklab555.bin
	build/ppu_snap $(AXLX)/SNAP.BIN $(AXLX)/axelay.sfc $(AXLX)/oklab555.bin

check-snaps: build/ppu_snap $(AXLX)/oklab555.bin
	@fail=0; for f in $(AXLX)/F*.BIN; do \
	  echo "== $$f"; \
	  build/ppu_snap $$f $(AXLX)/axelay.sfc $(AXLX)/oklab555.bin $${f%.BIN}.ppm || fail=1; \
	  magick $${f%.BIN}.ppm $${f%.BIN}.png && rm -f $${f%.BIN}.ppm; \
	done; exit $$fail

clean:
	rm -rf build

# Compositor checks use generated synthetic fixtures by default. Override
# LCD_FRAMES / LC_SNAPS with captured Axelay snapshots for scene coverage.
LC := build/lc
LC_SNAPS ?= $(AXLX)
LCD_FRAMES ?= $(LC)/synthetic-tile.BIN $(LC)/synthetic-window.BIN $(LC)/synthetic-mixed.BIN $(LC)/synthetic-subhalf.BIN
.PHONY: check-lc check-lc-put check-lcd-model test-lcd lc-fixtures

$(LC)/axl_lc_test: tools/lc/axl_lc_test.c tools/lc/lcd_model.c tools/lc/lc_model.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h src/palette.h src/ppu_dsp.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused $(LDFLAGS) -o $@ tools/lc/axl_lc_test.c src/lc_plan.c src/snes_ppu.c -lm

lc-fixtures: $(LC)/axl_lc_test
	$(LC)/axl_lc_test $(LC)

check-lc: lc-fixtures check-lc-put build/dsp_snap build/ppu_snap $(AXLX)/oklab555.bin
	build/dsp_snap $(AXLX)/axelay.sfc $(LCD_FRAMES) -packlc $(LC)/checked-lists.bin
	@for f in $(LCD_FRAMES); do build/ppu_snap $$f $(AXLX)/axelay.sfc $(AXLX)/oklab555.bin || exit 1; done

$(LC)/rigid_probe: tools/lc/rigid_probe.c tools/lc/lcd_model.c tools/lc/lc_model.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused $(LDFLAGS) -o $@ tools/lc/rigid_probe.c src/lc_plan.c src/snes_ppu.c -lm

$(LC)/lcput_test: tools/lc/lcput_test.c src/smkx_lc.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h src/smkx_ppu.h src/ppu_dsp.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused -DLC_BLIT_MIN=24 $(LDFLAGS) -o $@ tools/lc/lcput_test.c src/lc_plan.c src/snes_ppu.c -lm

$(LC)/lcput_sync: tools/lc/lcput_test.c src/smkx_lc.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h src/smkx_ppu.h src/ppu_dsp.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused -DLC_BLIT_MIN=24 -DSMKX_LC_SYNC=1 $(LDFLAGS) -o $@ tools/lc/lcput_test.c src/lc_plan.c src/snes_ppu.c -lm

check-lc-put: $(LC)/lcput_test $(LC)/lcput_sync
	$(LC)/lcput_test
	$(LC)/lcput_sync 0

$(LC)/lcd_model: tools/lc/lcd_model.c tools/lc/lc_model.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused $(LDFLAGS) -o $@ tools/lc/lcd_model.c src/lc_plan.c src/snes_ppu.c -lm

$(LC)/lc_why: tools/lc/lc_why.c tools/lc/lc_model.c src/lc_plan.c src/lc_plan.h src/snes_ppu.c src/snes_ppu.h | build
	mkdir -p $(LC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused $(LDFLAGS) -o $@ tools/lc/lc_why.c src/lc_plan.c src/snes_ppu.c -lm

check-lcd-model: $(LC)/lcd_model
	@ls $(LC_SNAPS)/F*.BIN >/dev/null 2>&1 || { echo "no Axelay snapshots in $(LC_SNAPS)"; exit 1; }
	LC_REFUSE_MATH=1 $(LC)/lcd_model $(AXLX)/axelay.sfc $(sort $(wildcard $(LC_SNAPS)/F*.BIN))

$(AXLX)/lcd.flags.stamp: FORCE | $(AXLX)/sources.txt
	@test "$$(cat $@ 2>/dev/null)" = "$(LCD_FRAMES)" || { echo "$(LCD_FRAMES)" > $@; rm -f $(AXLX)/lcd_tests.bin $(AXLX)/LCDTEST.TOS; }

$(AXLX)/lcd_tests.bin: build/dsp_snap $(LCD_FRAMES) $(AXLX)/lcd.flags.stamp
	build/dsp_snap $(AXLX)/axelay.sfc $(LCD_FRAMES) -packlc $@

$(LCD_FRAMES): | lc-fixtures
	@test -s $@

$(AXLX)/t_lcdtest.o: src/lcdtest.c src/ppu_dsp.h src/smkx_prof.h
	mkdir -p $(AXLX)
	$(CROSS_CC) $(CROSS_CFLAGS) -c -o $@ $<

$(AXLX)/LCDTEST.TOS: falcon/lcdtest.s falcon/smkx_dspboot.s $(AXLX)/ppulc.bin $(AXLX)/ppulcw.bin $(AXLX)/ppulc7.bin $(AXLX)/lcd_tests.bin $(AXLX)/t_lcdtest.o
	$(VASM) -Felf -m68030 -quiet -nowarn=62 -I$(AXLX) -Ifalcon -o $(AXLX)/lcdtest.o falcon/lcdtest.s
	$(VLINK) -b ataritos -tos-flags 1 -o $@ $(AXLX)/lcdtest.o $(AXLX)/t_lcdtest.o

test-lcd: $(AXLX)/LCDTEST.TOS
	@test -x $(HATARI) || { echo "Patched F030Arcade Hatari missing: $(HATARI)"; exit 1; }
	python3 scripts/run_smkx.py --program $< --tag lcdtest --grep LCDTEST --fast --timeout 800
	@grep -a "LCDTEST frames" $(AXLX)/lcdtest-stderr.log | tail -1 | grep -q 'words $$00000000'

# Trace-based disassembly of the ROM (no source listing exists for this game;
# see analysis/trace-disassembly.md). Writes build/axl_trace/.
.PHONY: axl-trace
axl-trace: $(ROM_PREREQUISITE) tools/axl_trace.py tools/smkx/opcodes.py
	mkdir -p build/rom
	case "$(ROM)" in *.zip) unzip -o -q "$(ROM)" -d build/rom; r="$$(ls build/rom/*.sfc | head -1)";; *) r="$(ROM)";; esac; \
	python3 -m tools.axl_trace "$$r" build/axl_trace

$(AXLX)/ppuret.bin: falcon/dsp/ppu.asm falcon/dsp/retained.inc tools/smkx/dsp_asm.py
	mkdir -p $(AXLX)
	python3 -m tools.smkx.dsp_asm --boot --define M7K=0 --define WIN=1 --define LCB=1 --define DR=1 $< $@
