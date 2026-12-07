# Hexen II (uHexen2, Hammer of Thyrion) on maxsdk: the PS2 port.
#
#   make [OUT=<dir>] [FRAMES=n] [ARGS="+map demo1"]   $(OUT)/hexen2.elf
#   make run             hexen2.elf in PCSX2 with the game data in
#                        build/pcsx2-test/data1 (H2DATA: a data1 directory,
#                        the demo's or the retail one patched to 1.11,
#                        copied there once)
#
# uHexen2's GL renderer (engine/hexen2, engine/h2shared) draws through
# libs/libgl (an OpenGL 1.1 subset on the GS); ps2/ has the system, video,
# input, sound and network layers (sound: maxsdk's mx/snd.h stream). CD
# audio and MIDI music are uHexen2's null drivers, the network loopback only.

HERE     := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PS2MAX   ?= $(abspath $(HERE)/../..)
MAXSDK   ?= $(PS2MAX)/libs/maxsdk
MXGL     ?= $(PS2MAX)/libs/libgl
OUT      ?= $(PS2MAX)/build/games/hexen2
all: $(OUT)/hexen2.elf
include $(MXGL)/mk/mxgl.mk
# an MXOS program: in VM (ld/maxsdk-vm.ld), started by the kernel (apps/mxos)
include $(MAXSDK)/mk/maxsdk.mk
# in VM: Hexen II in VM, libgl in core
MX_FAST_OBJS = $(MXGL_OBJS)

PICOLIBC ?= $(PS2MAX)/build/libs/picolibc/install
LIBC_LIBS = $(MAXSDK_OUT)/libc/glue.c.o $(MAXSDK_OUT)/libmxc.a $(PICOLIBC)/lib/libc.a \
            $(MX_LIB) $(MAXSDK_OUT)/librt.a

E        := $(HERE)/engine
P        := $(HERE)/ps2
# unsuffixed literals and the math.h functions are float (ps2/ps2_math.h):
# the FPU has no doubles
H2CFLAGS  = $(filter-out -fno-common -ffreestanding -Wall -Wextra -Wno-unused-parameter -std=gnu11,$(CFLAGS)) \
            -std=gnu99 -w -MMD -fno-strict-aliasing -ffast-math -fapprox-func \
            -cl-single-precision-constant -nostdlibinc -isystem $(PICOLIBC)/include \
            -DGLQUAKE -D__PS2__ -DNDEBUG -DGL_GLEXT_PROTOTYPES -D_NO_CDAUDIO -D_NO_MIDIDRV \
            -I$(E)/hexen2 -I$(E)/h2shared -I$(HERE)/common -I$(P) -I$(OUT)/ps2 -I$(MXGL_INC) $(MXGL_DEFS) \
            -include $(P)/ps2_stdio.h -include $(P)/ps2_math.h

# uHexen2's Makefile (engine/hexen2/Makefile): GLOBJS and COMMONOBJS without
# the platform drivers, sound without codecs
ENGINE   := gl_refrag gl_rlight gl_rmain gl_rmisc r_part gl_rsurf gl_screen gl_warp \
            gl_draw gl_mesh gl_model \
            snd_sys snd_dma snd_mix snd_mem bgmusic snd_codec cd_null midi_nul \
            net_loop net_main chase cl_demo cl_effect cl_inlude cl_input cl_main \
            cl_parse cl_string cl_tent cl_cmd console keys menu sbar view wad cmd q_endian \
            link_ops sizebuf strlcat strlcpy qsnprint msg_io common debuglog quakefs crc \
            cvar cfgfile host host_cmd host_string mathlib pr_cmds pr_edict pr_exec \
            sv_effect sv_main sv_move sv_phys sv_user world zone hashindex
PS2SRC   := sys_ps2 gl_vidps2 in_ps2 snd_ps2 net_ps2 ps2_file

OBJS     := $(patsubst %,$(OUT)/h2/%.o,$(ENGINE)) $(patsubst %,$(OUT)/ps2/%.o,$(PS2SRC))

# the SPU2's sound (ps2/snd_ps2.c) is new code: C11 (loop variables, _Static_assert)
$(OUT)/ps2/snd_ps2.o: H2CFLAGS += -std=gnu11

vpath %.c $(E)/hexen2 $(E)/h2shared $(HERE)/common
$(OUT)/h2/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(H2CFLAGS) -c $< -o $@
$(OUT)/ps2/%.o: $(P)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(H2CFLAGS) -c $< -o $@

# FRAMES: end after that many frames with a picture (host:hexen2.tga);
# FIXEDFPS=n: the game's time 1/n s a frame, not the clock's (the same
# picture at the same frame, whatever the speed);
# VMHIST=1: a timedemo's TLB refills by page in host:hexen2.hist (maxsdk's tools/vmhist.py);
# SHOT=n: with a timedemo, its frame n's picture (host:hexen2.tga), then the
# end: the same picture in every run (a timedemo plays a frame of the demo
# a frame), to compare two builds;
# PROF=1: the profile of the second half of FRAMES, or of the timedemo;
# ARGS: more of the command line. In $(OUT)/ps2/runcfg.h, rewritten only
# when they change.
RUNCFG := $(OUT)/ps2/runcfg.h
$(shell mkdir -p $(OUT)/ps2; printf '#define PS2_FRAMES %s\n#define PS2_ARGS "%s"\n#define PS2_PROF %s\n#define PS2_FIXED_FPS %s\n#define PS2_VMHIST %s\n#define PS2_SHOT %s\n' \
  '$(or $(FRAMES),0)' '$(ARGS)' '$(or $(PROF),0)' '$(or $(FIXEDFPS),0)' '$(or $(VMHIST),0)' '$(or $(SHOT),0)' > $(RUNCFG).new; \
  cmp -s $(RUNCFG).new $(RUNCFG) || mv $(RUNCFG).new $(RUNCFG); rm -f $(RUNCFG).new)

$(OUT)/hexen2.elf: $(OBJS) $(MXGL_OBJS) $(HLSL_OBJS) $(MX_LIB) $(MX_CRT0) $(MX_LD) $(LIBC_LIBS)
	$(call link,$@,--defsym=__mx_stack_size=0x100000 $(MX_CRT0) $(OBJS) $(MXGL_OBJS) $(HLSL_OBJS) $(LIBC_LIBS))

# The store's package (ps2max32/store docs/index-format.md, "The package"):
# hexen2/ with the program, CONVERT.ELF (its setup=: the sounds made for the
# SPU2 and the textures made for the GS at the first start) and its game.ini (ps2/game.ini: where its data
# is), no game data. The CI releases it on a tag v*
package: $(OUT)/hexen2-ps2max.zip
$(OUT)/hexen2-ps2max.zip: $(OUT)/hexen2.elf $(OUT)/CONVERT.ELF $(HERE)/ps2/game.ini
	rm -rf $(OUT)/pkg && mkdir -p $(OUT)/pkg/hexen2
	$(LLVM)/llvm-strip -o $(OUT)/pkg/hexen2/hexen2.elf $<
	cp $(OUT)/CONVERT.ELF $(HERE)/ps2/game.ini $(OUT)/pkg/hexen2/
	cd $(OUT)/pkg && python3 -c 'import sys, os, zipfile; z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED); [z.write(os.path.join(d, f)) for d, _, fs in sorted(os.walk(sys.argv[2])) for f in sorted(fs)]; z.close()' $@ hexen2

# ---- running --------------------------------------------------------------------
# the demo (hexen2demo_nov1997's data1: pak0.pak, progs.dat, default.cfg ...)
H2DATA   ?= $(PS2MAX)/build/data/hexen2demo/data1
RUNDIR   := $(PS2MAX)/build/pcsx2-test
run: $(OUT)/hexen2.elf
	@[ -f $(RUNDIR)/data1/pak0.pak ] || { mkdir -p $(RUNDIR)/data1 && cp -rv "$(H2DATA)"/. $(RUNDIR)/data1/; }
	cp $(OUT)/hexen2.elf $(RUNDIR)/hexen2.elf
	MXLOAD="host:hexen2.elf" PCSX2_EE=interp $(PCSX2_RUN) $(MX_LOADER) $(or $(TIMEOUT),1800)

# The sounds made for the SPU2 and the textures made for the GS by
# tools/ps2conv on the PC (C: the same code CONVERT.ELF runs on the PS2):
# $(RUNDIR)/data1/ps2snd.bin and ps2tex.bin beside the paks, where the game
# finds them (ps2/snd_ps2.c, engine/h2shared/gl_draw.c). Without them the
# game mixes and makes its textures as before.
PS2CONV := $(PS2MAX)/build/games/hexen2/ps2conv/ps2conv
$(PS2CONV): $(wildcard $(HERE)/tools/ps2conv/*.[ch])
	$(MAKE) -C $(HERE)/tools/ps2conv OUT=$(dir $(PS2CONV))
pak: $(RUNDIR)/data1/ps2snd.bin $(RUNDIR)/data1/ps2tex.bin
$(RUNDIR)/data1/ps2snd.bin $(RUNDIR)/data1/ps2tex.bin: $(PS2CONV)
	@[ -f $(RUNDIR)/data1/pak0.pak ] || { mkdir -p $(RUNDIR)/data1 && cp -rv "$(H2DATA)"/. $(RUNDIR)/data1/; }
	$(PS2CONV) $(if $(findstring ps2snd,$@),snd,tex) $@ $(RUNDIR)/data1

# CONVERT.ELF: the same converter on the PS2, without a screen, the game's
# setup= (game.ini): the user's data made there after its download or when
# Play finds it not made; MXSHELL shows its progress (its downloader's port: the
# message is in its src/dl.h, the only thing of the shell this uses)
MXSHELL ?= $(PS2MAX)/apps/mxshell
# Its version, in the stamp it writes: a hash of the sources that decide
# what it makes (not ps2.c and io.c: its progress and its files), so that any
# change to them makes the data again at the game's next start
CONV_MADE := $(addprefix $(HERE)/tools/ps2conv/,conv.h pak.c snd.c tex.c)
CONV_HASH := $(OUT)/ps2conv/hash.c
$(CONV_HASH): FORCE
	@mkdir -p $(dir $@)
	@line="const char cv_hash[] = \"$$(cat $(CONV_MADE) | sha256sum | cut -c1-16)\";"; \
	  [ "$$(cat $@ 2>/dev/null)" = "$$line" ] || echo "$$line" > $@
FORCE:
CONV_SRCS := $(addprefix $(HERE)/tools/ps2conv/,ps2.c io.c pak.c snd.c tex.c)
CONV_OBJS := $(patsubst %.c,$(OUT)/convert/%.o,$(notdir $(CONV_SRCS))) $(OUT)/convert/hash.o
CONV_CFLAGS = $(filter-out -ffreestanding,$(CFLAGS)) -MMD -nostdlibinc -isystem $(PICOLIBC)/include \
              -DCV_PS2 -DCV_TEX -DCV_BASE=\"data1\" -I$(HERE)/tools/ps2conv -I$(MXSHELL)/src -Wno-unused-parameter
$(OUT)/convert/%.o: $(HERE)/tools/ps2conv/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CONV_CFLAGS) -c $< -o $@
$(OUT)/convert/hash.o: $(CONV_HASH)
	@mkdir -p $(dir $@)
	$(CC) $(CONV_CFLAGS) -c $< -o $@
convert: $(OUT)/CONVERT.ELF
$(OUT)/CONVERT.ELF: $(CONV_OBJS) $(MX_LIB) $(MX_CRT0) $(MX_LD) $(LIBC_LIBS)
	$(call link,$(OUT)/convert/convert.elf,$(MX_CRT0) $(CONV_OBJS) $(LIBC_LIBS))
	$(LLVM)/llvm-strip -o $@ $(OUT)/convert/convert.elf

clean:
	rm -rf $(OUT)

.PHONY: all run clean package pak convert FORCE

-include $(shell find $(OUT) -name '*.d' 2>/dev/null)
