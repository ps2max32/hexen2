# ps2conv for the PC (the PS2's is linked into CONVERT.ELF, ps2.c, on
# maxsdk: the game's `make convert`). OUT is where it goes.
HERE := $(dir $(lastword $(MAKEFILE_LIST)))
OUT  ?= $(HERE)../../../../build/games/hexen2/ps2conv
SRCS := main io pak snd tex
CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter
$(OUT)/ps2conv: $(SRCS:%=$(HERE)%.c) $(HERE)conv.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(SRCS:%=$(HERE)%.c)
