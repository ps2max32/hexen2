# Hexen II on maxsdk (PS2)

uHexen2 (Hammer of Thyrion, GPL) built for the PS2 with `libs/maxsdk` (clang, R5900) by
`Makefile`: its GL client (`engine/hexen2`, `engine/h2shared`, `common`). The port is in
`ps2/`; the engine changes are under `PLATFORM_PS2` (`common/arch_def.h`, defined for
`__PS2__`): `common/net_sys.h` (no sockets), `snd_sys.[ch]` (the PS2 sound driver),
`snd_dma.c`, `snd_mem.c`, `q_sound.h` (the SPU2's sound), `gl_draw.c` (textures and
pictures), `gl_rsurf.c`, `gl_rmain.c`, `gl_warp.c`, `r_part.c` (the renderer's fast
paths), `zone.c` (temp memory), `menu.c` (the menus' size), `cmd.c`, `debuglog.c`. The
tools for the game's data are in `tools/ps2conv` (as Quake's).

```
make [FRAMES=n] [ARGS="+map demo1"]    $(OUT)/hexen2.elf (build/games/hexen2)
make run                               copies a data1 directory (H2DATA, by default
                                       build/data/hexen2demo/data1) to
                                       build/pcsx2-test/data1 and runs it in PCSX2
make pak                               build/pcsx2-test/data1/ps2snd.bin: the sounds as
                                       SPU ADPCM, ps2tex.bin: the images as paletted
                                       textures (tools/ps2conv, C, on the PC)
make convert                           CONVERT.ELF: the same converter on the PS2 (the
                                       game.ini's setup=: the user's data made there
                                       after its download or when Play finds it not made,
                                       without a screen: the shell shows the progress;
                                       ps2/<game>/ beside the game)
make package                           hexen2-ps2max.zip: the store's package (the
                                       program, CONVERT.ELF, ps2/game.ini; no game data)
make -C pc [FRAMES=n] [ARGS=...] run   the same engine on the PC's OpenGL (below)
```

`FRAMES=n` ends the program after n drawn frames with a picture (`host:hexen2.tga`) and
the test end marker; `ARGS` is added to the command line, then the program's own arguments
(the shell's `args=` of game.ini). It starts at the main menu (the demo's `hexen.rc` has
`startdemos` commented out); `ARGS="+map demo1"` goes to a level. `FIXEDFPS=50` makes the
game's time 1/50 s a frame instead of the clock's. `ARGS="+timedemo <demo>"` ends the
program when the timedemo is done, its result the last console line (`PROF=1`: with a
profile of the timedemo), then `ps2:` lines: the time and paging before it, its time and
TLB refills a frame, swap, the textures (from ps2tex.bin, made) and the texture cache, and
with beam racing its passes; `SHOT=n` takes the picture at the timedemo's frame n and ends
(the same picture in every run: to compare two builds); `VMHIST=1` writes each 32 KiB
page's TLB refills of the timedemo to `host:hexen2.hist` (`libs/maxsdk/tools/vmhist.py`).
The demo's paks have no demos: record one (`record <name> <map>`, then `stop`).

The PC build (`pc/`, as Quake's) is the reference for libgl: the same engine sources
(uHexen2's GL paths, not the `PLATFORM_PS2` ones), gl_vidps2.c's palette tables, GL state
and command line, 640 x 512, drawn off screen through EGL (Mesa's llvmpipe), time 1/50 s a
frame. Its `hexen2-pc.tga` and the PS2 build's `hexen2.tga` (with `FIXEDFPS=50`) at the
same `FRAMES` and `ARGS` show the same view; what differs is libgl's (and the PS2 paths':
the pictures' sizes). With a fixed time each call of `Sys_DoubleTime` within a frame adds
10 us (`NET_Connect` polls until time has passed).

## Data

- Demo: the November 1997 demo (uHexen2's `hexen2demo_nov1997-linux-i586.tgz` on
  SourceForge): its `data1` (`pak0.pak`, `progs.dat`, `default.cfg`, `hexen.rc`, ...).
  Three levels (`demo1` .. `demo3`) and `ravdm1`.
- Retail: `data1` of a retail copy patched to 1.11 (uHexen2's `h2patch`); the mission pack
  (`portals`) is not tried yet.
- On the PS2: ps2/game.ini says the data is in `../DATA/hexen2` (`-basedir`); what the game
  writes (`config.cfg`, saves) goes to `data1` next to the program, which is found first
  (uHexen2's user directory).

## How

| Part | How |
|---|---|
| Textures | up to 256 a side (`gl_max_size`, as Quake's; libgl's `GL_MAX_TEXTURE_SIZE` says 128). `ps2tex.bin` (`tools/ps2conv/tex.c`, `make pak` or CONVERT.ELF): every image of the paks the game gives `GL_LoadTexture` (the maps' walls but the sky, the models' skins after `Mod_FloodFillSkin`, the sprites' frames, the pictures of `gfx.wad` and `gfx/`, the fonts) that libgl keeps as the shared palette's indices, made as `GL_Upload8`, `GL_Upload32` and libgl make it, level for level; the others (16 or 32-bit ones: skins scaled by `GL_ResampleTexture`, translucent models) the game makes as before. The game maps it and finds a texture there by a hash of what `GL_LoadTexture` is given (`gl_draw.c`'s `PS2_LoadTex`, libgl's `mxgl_TexImageMapped`): nothing is converted, scaled or mipmapped as a map loads, and a texture's upper levels are read from the file, given up without a write when memory is short. A picture whose sides are not powers of two is not scaled, with the file or without it, but drawn from the top left of a larger texture (the pictures' `glpic_t`, the console's background 320 x 200, the menu's big font 160 x 80; they were 128 x 128). `demo1` on PCSX2: 472 textures from the file, the same picture, the load 1.7 s shorter |
| Renderer | uHexen2's GL renderer on `libs/libgl` (OpenGL 1.1 subset on the GS), the GL calls direct (no `GL_DLSYM`); one texture unit; lightmaps a byte a texel (`-lm_1`: `GL_LUMINANCE`, which libgl draws as `Cd * As`); as Quake's: the world's polygons in one buffer object drawn with `glDrawArrays`, an alias model's strips and fans in one `glMultiModeDrawArraysIBM` (its tint and alpha kept), the BSP walk with the frustum's clip flags in single precision, water and particles in single precision; stencil shadows on the GS's one stencil bit. `timedemo` on PCSX2: 65.7 -> 78.5 fps with these |
| Video | `ps2/gl_vidps2.c`: the mode of `vid_ps2mode` (below); the 2D in 640 x the mode's lines, in the 720 and 1080 line modes 640 x 360; the menus in 640 x 480, 854 x 480 on a 16:9 picture; trilinear; the textures' top levels left out only while GS memory overflows or the swap file is read (`gl_ps2texquality -1`, libgl's `MXGL_TEX_AUTO`; `gl_ps2texlimits 120,80,30`) |
| Files | stdio on the IOP file server, `ps2/ps2_file.c` (games/quake1's, with `fscanf` for demos and saves); the `Sys_` file calls (find, mkdir, file size, copy; rename is a copy) on `mx_fio_*` in `ps2/sys_ps2.c`; paths relative to the program |
| Input | pad 0 (`ps2/in_ps2.c`): in the menus and the console the d-pad is the arrows, cross Enter, circle Escape, square Backspace; in the game R1 attack, cross jump, circle crouch, square use item, triangle next weapon, L1 / L2 inventory left / right, R2 run, L3 centre view (AUX keys, bound after the configs only where unbound: config.cfg keeps the player's own); left stick moves, right stick turns and looks (as a PS4 or PS5 game: a round dead zone, `joy_deadzone` 0.22; on the right stick the curve `joy_curve` 2; `joy_yawspeed` 215 and `joy_pitchspeed` 145 degrees a second at full turn; the move goes where the stick points); START menu, SELECT `+showinfo`, R3 the counters on/off |
| Memory | maxsdk's virtual memory (`mx_vm_config` in `ps2/sys_ps2.c`): `malloc` in up to 128 MiB, paged to the system's swap file; the hunk 32 MiB as uHexen2's default (`-heapsize <KiB>`); `Hunk_TempAlloc` (the files a load reads) from a heap of pages of its own, whose freed pages go back without a write to the swap file, and the hunk's freed memory not cleared when freed (it is when handed out); built into VM (an MXOS program, started by the kernel), only maxsdk, libc and libgl in physical memory; stack 1 MiB. In PCSX2 only on the EE interpreter (`PCSX2_EE=interp`) |
| Sound | the SPU2's voices (`ps2/snd_ps2.c`, as Quake's): `snd_dma.c` keeps its channels and they go to maxsdk's sound channels (`mx/snd.h`, mxsnd on the IOP) once a frame, in place of the mixer; a sound is SPU ADPCM at its own rate, `ps2snd.bin`'s (mapped), copied into SPU RAM when it first plays (the short ones while the level loads, the others by a thread beside the game), those used longest ago leaving it when it is full. `make pak` or CONVERT.ELF makes `ps2snd.bin`; the game takes `ps2/<game>/ps2snd.bin` next to it, else `<basedir>/<game>/ps2snd.bin`. Without it uHexen2's mixer at 22050 Hz 16-bit stereo into mxsnd's PCM stream; `-ps2spu`: the SPU2's voices all the same (each sound encoded as the level loads), `-ps2mixer`: the mixer |
| Network | loopback only (`ps2/net_ps2.c`; `net_dgrm.c` left out) |
| Math | float literals (`-cl-single-precision-constant`) and float math.h (`ps2/ps2_math.h`): the FPU has no doubles |

Not done: CD audio and MIDI music (uHexen2's null drivers), network play.

## Video mode

Options, Video Modes chooses the mode and Apply sets it (`vid_ps2mode`, kept in the
config): `auto` (the default) is the system's, MXOS's `video.mode`; the others are the
modes MXOS allows on this TV (`480i`, `480p`, `720p`, `1080i`, ...), by name. Every mode is
drawn as the system draws (libgl's `MXGL_SYSTEM`: the shell's beam racing, colour depth and
deflicker), as Quake's.

## Status

On PCSX2 (EE interpreter, VM): the menus, the console, `demo1` and a timedemo of it, with
beam racing in 16 and 24-bit colour (24-bit needs maxsdk's hires with the last strip's Z
room, 6737fd2: without it the textures below the first strip drew with wrong colours). CONVERT.ELF makes the same
ps2snd.bin and ps2tex.bin on PCSX2 as `make pak` on the PC. Not tried on the PS2 since
these changes.
