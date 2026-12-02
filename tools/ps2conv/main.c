/* ps2conv on the PC: what the game's `make pak` runs (as Quake's and Quake 2's).

     ps2conv snd OUT.bin GAMEDIR   the sounds of GAMEDIR's paks as SPU ADPCM (snd.c)
     ps2conv tex OUT.bin GAMEDIR   its images as paletted textures (tex.c) */
#include "conv.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
  if (argc == 4 && !strcmp(argv[1], "snd"))
    return cv_snd(argv[2], argv[3]) ? 1 : 0;
  if (argc == 4 && !strcmp(argv[1], "tex"))
    return cv_tex(argv[2], argv[3]) ? 1 : 0;
  fprintf(stderr, "usage: ps2conv snd|tex OUT.bin GAMEDIR\n");
  return 64;
}
