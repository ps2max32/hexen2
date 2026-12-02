/* ps2conv: Hexen II's data made into what the PS2 reads (the sounds as SPU
   ADPCM, the images as paletted textures: files the game maps), from the
   pak*.pak of a game directory.
   One source for the PC (Makefile: ps2conv, the game's `make pak`) and the
   PS2 (ps2.c: CONVERT.ELF, the game's setup= program, which converts the
   user's data before the game's first start, with a progress screen and
   Stop). The same as Quake's and Quake 2's tools/ps2conv (the paks and the
   wavs are read the same way: Hexen II's are Quake's); built as Quake
   III's, whose io.c this is.

   The formats are described where they are written: snd.c (ps2snd.bin),
   tex.c (ps2tex.bin).

   Files go through the functions below (io.c: stdio on the PC, maxsdk's
   mx_fio on the PS2). */
#ifndef PS2CONV_H
#define PS2CONV_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int32_t s32;

/* ---- files (io.c) ---- */
typedef struct cv_file cv_file;
cv_file *cv_open(const char *path, int write); /* 0 when it fails */
int cv_read(cv_file *f, void *buf, u32 n);      /* bytes read, < 0 an error */
int cv_write(cv_file *f, const void *buf, u32 n); /* 0, or < 0 */
int cv_seek(cv_file *f, u32 off);
u32 cv_size(cv_file *f);
void cv_close(cv_file *f);
/* the names of a directory's files, one after the other with a 0 after each
   (malloc'd; the caller frees it), their number in *n; 0 when it fails */
char *cv_list(const char *dir, int *n);
void cv_mkdir(const char *path);
void cv_remove(const char *path);
/* progress and messages: what is being done (a part's name), done of total */
extern void (*cv_progress)(const char *what, u32 done, u32 total);
void cv_log(const char *fmt, ...);
/* the first file that could not be made or written (cv_open for writing,
   cv_write), as the failure's screen says it: "" when none */
extern char cv_fail[128];
extern volatile int cv_cancel; /* set by the caller: the work stops, < 0 */

/* ---- a game directory's paks (pak.c) ---- */
/* the files of pak0.pak .. pak9.pak of dir (Quake's and Quake 2's paks are
   alike), as the game's file system
   takes them (a later pak's file over an earlier one's), names in lower
   case, sorted */
typedef struct pak_set pak_set;
pak_set *pak_open(const char *dir);
void pak_close(pak_set *s);
int pak_count(const pak_set *s);
const char *pak_name(const pak_set *s, int i);
/* the file's bytes (malloc'd), its size in *n; 0 when it fails */
u8 *pak_read(pak_set *s, int i, u32 *n);
/* the paks found: their file names and sizes, for a stamp ("pak0.pak 183997730\n" each) */
int pak_list(const pak_set *s, char *out, u32 room);
/* the bytes of all the paks (a share of the work) */
u32 pak_bytes(const pak_set *s);

/* ---- the parts ---- */
/* the sounds of a game directory as SPU ADPCM, into out (ps2snd.bin) */
int cv_snd(const char *out, const char *gamedir);
/* the images of a game directory as the GS's paletted textures, into out (ps2tex.bin) */
int cv_tex(const char *out, const char *gamedir);

#endif
