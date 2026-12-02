# The PC build of the same engine (uHexen2's GL client, its non-PS2 paths)
# on the host's OpenGL, off screen: the reference picture for libgl, as
# games/quake1's pc/.
#
#   make -C pc [FRAMES=n] [ARGS="+map demo1"]  $(OUT)/hexen2-pc
#   make -C pc run                              runs it in build/pcsx2-test
#                                               (the game data there) on
#                                               Mesa's llvmpipe: hexen2-pc.tga
#
# FRAMES, ARGS: as the PS2 build's (../Makefile), the same command line.
# Compare with the PS2 build made with FIXEDFPS=50 and the same FRAMES and
# ARGS (time here is 1/50 s a frame).

HERE    := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PS2MAX  ?= $(abspath $(HERE)/../../..)
OUT     ?= $(PS2MAX)/build/games/hexen2-pc
E       := $(HERE)/../engine

CC      ?= cc
# no sound drivers (uHexen2's null one), no CD audio or MIDI
CFLAGS  := -O2 -g -fno-pie -std=gnu99 -w -MMD -fno-strict-aliasing -DGLQUAKE -DNDEBUG \
           -D_NO_CDAUDIO -D_NO_MIDIDRV -DNO_OSS_AUDIO -DNO_ALSA_AUDIO -DNO_SUN_AUDIO -DNO_SDL_AUDIO \
           -I$(E)/hexen2 -I$(E)/h2shared -I$(HERE)/../common -I$(OUT)
LDLIBS  := -lEGL -lOpenGL -lm

# the PS2 build's engine list (../Makefile)
ENGINE  := gl_refrag gl_rlight gl_rmain gl_rmisc r_part gl_rsurf gl_screen gl_warp \
           gl_draw gl_mesh gl_model \
           snd_sys snd_dma snd_mix snd_mem bgmusic snd_codec cd_null midi_nul \
           net_loop net_main chase cl_demo cl_effect cl_inlude cl_input cl_main \
           cl_parse cl_string cl_tent cl_cmd console keys menu sbar view wad cmd q_endian \
           link_ops sizebuf strlcat strlcpy qsnprint msg_io common debuglog quakefs crc \
           cvar cfgfile host host_cmd host_string mathlib pr_cmds pr_edict pr_exec \
           sv_effect sv_main sv_move sv_phys sv_user world zone hashindex
OBJS    := $(ENGINE:%=$(OUT)/h2/%.o) $(OUT)/pc/sys_pc.o $(OUT)/pc/vid_pc.o $(OUT)/pc/net_ps2.o

all: $(OUT)/hexen2-pc

vpath %.c $(E)/hexen2 $(E)/h2shared $(HERE)/../common
$(OUT)/h2/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/pc/%.o: $(HERE)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
# the loopback-only network drivers: the PS2's
$(OUT)/pc/net_ps2.o: $(HERE)/../ps2/net_ps2.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

RUNCFG := $(OUT)/runcfg.h
$(shell mkdir -p $(OUT); printf '#define PS2_FRAMES %s\n#define PS2_ARGS "%s"\n' \
  '$(or $(FRAMES),0)' '$(ARGS)' > $(RUNCFG).new; \
  cmp -s $(RUNCFG).new $(RUNCFG) || mv $(RUNCFG).new $(RUNCFG); rm -f $(RUNCFG).new)

$(OUT)/hexen2-pc: $(OBJS)
	$(CC) -no-pie -o $@ $(OBJS) $(LDLIBS)

RUNDIR := $(PS2MAX)/build/pcsx2-test
run: $(OUT)/hexen2-pc
	cd $(RUNDIR) && LIBGL_ALWAYS_SOFTWARE=1 $(OUT)/hexen2-pc && mv hexen2.tga hexen2-pc.tga

-include $(OBJS:.o=.d)
.PHONY: all run
