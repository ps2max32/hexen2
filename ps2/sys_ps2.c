/* sys_ps2.c: the system layer of Hexen II (uHexen2's GL client) on
   maxsdk: main, time, the Sys_ file calls (on the IOP file server, host:,
   as stdio is through ps2_file.c), errors. The video and input are in
   gl_vidps2.c and in_ps2.c, the sound driver in snd_ps2.c, the network
   (loopback only) in net_ps2.c. */

#include <fnmatch.h>

#include <mx/mx.h>
#include <mx/frame.h>
#include <mx/hires.h>
#include <mx/prof.h>
#include <mx/sif.h>
#include <mx/vcache.h>
#include <mx/vm.h>
#include <mxgl.h>

#include "quakedef.h"
#include "debuglog.h"

void mx_exit(int status) __attribute__((noreturn));
void IN_PS2_Binds(void); /* in_ps2.c */

/* frames to run before the program ends by itself (0: never) with a
   picture, and more of the command line; set by the Makefile */
#include "runcfg.h"

cvar_t sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
cvar_t sys_throttle = {"sys_throttle", "0", CVAR_ARCHIVE};
qboolean isDedicated;

static quakeparms_t parms;

/* ---- files ------------------------------------------------------------------ */

/* The engine's paths are basedir "host:" + "/data1/...": for the IOP file
   server a path in the directory of the ELF */
static const char *host_path(const char *path, char *buf, size_t room) {
	const char *p = !strncmp(path, "host:", 5) ? path + 5 : path;
	while (*p == '/')
		p++;
	q_snprintf(buf, room, "%s", p);
	return buf;
}

int Sys_mkdir(const char *path, qboolean crash) {
	char hp[MAX_OSPATH];
	host_path(path, hp, sizeof hp);
	if (Sys_FileType(path) == FS_ENT_DIRECTORY)
		return 0;
	int rc = mx_fio_mkdir(hp, 0777) < 0 ? -1 : 0;
	if (rc != 0 && crash)
		Sys_Error("Unable to create directory %s", path);
	return rc;
}

int Sys_rmdir(const char *path) {
	char hp[MAX_OSPATH];
	return mx_fio_rmdir(host_path(path, hp, sizeof hp)) < 0 ? -1 : 0;
}

int Sys_unlink(const char *path) {
	char hp[MAX_OSPATH];
	return mx_fio_remove(host_path(path, hp, sizeof hp)) < 0 ? -1 : 0;
}

/* the file server has no rename: a copy, then the old one removed */
int Sys_rename(const char *oldp, const char *newp) {
	if (Sys_CopyFile(oldp, newp) != 0)
		return -1;
	return Sys_unlink(oldp);
}

long Sys_filesize(const char *path) {
	char hp[MAX_OSPATH];
	int fd = mx_fio_open(host_path(path, hp, sizeof hp), MX_FIO_RDONLY);
	if (fd < 0)
		return -1;
	long size = mx_fio_lseek(fd, 0, MX_FIO_SEEK_END);
	mx_fio_close(fd);
	return size;
}

int Sys_FileType(const char *path) {
	char hp[MAX_OSPATH];
	host_path(path, hp, sizeof hp);
	int fd = mx_fio_open(hp, MX_FIO_RDONLY);
	if (fd >= 0) {
		mx_fio_close(fd);
		return FS_ENT_FILE;
	}
	fd = mx_fio_dopen(hp);
	if (fd >= 0) {
		mx_fio_dclose(fd);
		return FS_ENT_DIRECTORY;
	}
	return FS_ENT_NONE;
}

int Sys_CopyFile(const char *frompath, const char *topath) {
	FILE *in = fopen(frompath, "rb");
	if (!in) {
		Con_Printf("%s: unable to open %s\n", __thisfunc__, frompath);
		return 1;
	}
	FILE *out = fopen(topath, "wb");
	if (!out) {
		Con_Printf("%s: unable to create %s\n", __thisfunc__, topath);
		fclose(in);
		return 1;
	}
	static char buf[8192];
	size_t n;
	int err = 0;
	while ((n = fread(buf, 1, sizeof buf, in)) > 0)
		if (fwrite(buf, 1, n, out) != n) {
			err = 1;
			break;
		}
	fclose(in);
	fclose(out);
	return err;
}

/* the names in a directory that match a pattern (fnmatch) */
static int find_fd = -1;
static char find_pattern[MAX_OSPATH];
static char find_name[MAX_OSPATH];

const char *Sys_FindFirstFile(const char *path, const char *pattern) {
	char hp[MAX_OSPATH];
	if (find_fd >= 0)
		Sys_Error("Sys_FindFirst without FindClose");
	find_fd = mx_fio_dopen(host_path(path, hp, sizeof hp));
	if (find_fd < 0)
		return NULL;
	q_strlcpy(find_pattern, pattern, sizeof find_pattern);
	return Sys_FindNextFile();
}

const char *Sys_FindNextFile(void) {
	u32 size;
	if (find_fd < 0)
		return NULL;
	while (mx_fio_dread(find_fd, find_name, sizeof find_name, &size) > 0)
		if (!fnmatch(find_pattern, find_name, FNM_PATHNAME))
			return find_name;
	return NULL;
}

void Sys_FindClose(void) {
	if (find_fd >= 0)
		mx_fio_dclose(find_fd);
	find_fd = -1;
}

/* ---- the system -------------------------------------------------------------- */

void Sys_MakeCodeWriteable(unsigned long startaddr, unsigned long length) {}

void Sys_PrintTerm(const char *msgtxt) {
	if (sys_nostdout.integer)
		return;
	/* Hexen II's high-bit characters (coloured text) as plain ones */
	char text[1024];
	size_t i = 0;
	for (const unsigned char *p = (const unsigned char *)msgtxt; *p; p++) {
		text[i++] = *p & 0x7f;
		if (i == sizeof text - 1) {
			text[i] = 0;
			mx_printf("%s", text);
			i = 0;
		}
	}
	text[i] = 0;
	mx_printf("%s", text);
}

void Sys_Error(const char *error, ...) {
	va_list ap;
	char text[MAX_PRINTMSG];
	va_start(ap, error);
	q_vsnprintf(text, sizeof text, error, ap);
	va_end(ap);
	mx_printf("\nFATAL ERROR: %s\n\n", text);
	/* the shutdown once: it can fail into here again */
	if (host_parms && host_parms->errstate++ == 0)
		Host_Shutdown();
	mx_exit(1);
}

void Sys_Quit(void) {
	Host_Shutdown();
	mx_printf("Sys_Quit\n");
	mx_exit(0);
}

static u64 cycles(void) {
	static u32 last, high;
	u32 c = mx_count();
	if (c < last)
		high++;
	last = c;
	return (u64)high << 32 | c;
}

#if PS2_FIXED_FPS
/* FIXEDFPS: each frame 1/PS2_FIXED_FPS of a second, not the clock's; within
   a frame each call 10 us more (net_main.c's NET_Connect polls until time
   has passed: the same calls in every run) */
static int frames_run, calls;
double Sys_DoubleTime(void) { return (double)frames_run / PS2_FIXED_FPS + calls++ * 0.00001; }
#else
double Sys_DoubleTime(void) {
	static u64 base;
	u64 c = cycles();
	if (!base)
		base = c;
	return (double)(c - base) / MX_EE_HZ;
}
#endif

/* no clock: save games show this date */
char *Sys_DateTimeString(char *buf) {
	strcpy(buf, "01/01/2026 00:00:00");
	return buf;
}

/* debuglog.c's log (-condebug) only: no POSIX files here */
int open(const char *path, int flags, ...) { return -1; }
int close(int fd) { return -1; }

const char *Sys_ConsoleInput(void) { return NULL; }
void Sys_Sleep(unsigned long msecs) {}
char *Sys_GetClipboardData(void) { return NULL; }

/* ---- the timedemo's memory counters ------------------------------------------- */

/* At a timedemo's end: its TLB refills (all, of code) and swap ins a frame;
   VMHIST=1 (PS2_VMHIST): also each 32 KiB page's refills in host:hexen2.hist
   ("<address> <count>" a line, maxsdk's tools/vmhist.py names them by the map) */
static struct mx_vm_stats td_vm;
static struct mx_hires_stats td_hs;
static struct mx_frame_stats td_fs;
static struct mx_vcache_stats td_vc;
static u32 td_ms; /* the clock's ms: the cycle counter's 32 bits last 14.6 s */

static struct mx_vm_stats start_vm; /* at main's start: the load's paging */

static void ps2_timedemo_begin(void) {
	mx_vm_stats(&td_vm);
	/* from the program's start to the timedemo's (the engine, the map) */
	mx_printf("ps2: before the timedemo: %u ms; swap ins %u, outs %u, file ins %u, zero fills %u, drops %u\n",
	          (u32)(Sys_DoubleTime() * 1000.0), td_vm.swap_ins - start_vm.swap_ins, td_vm.swap_outs - start_vm.swap_outs,
	          td_vm.file_ins - start_vm.file_ins, td_vm.zero_fills - start_vm.zero_fills, td_vm.drops - start_vm.drops);
	td_hs = mx_hires_stats, td_fs = mx_frame_stats;
	mx_vcache_stats(&td_vc);
	if (PS2_VMHIST)
		mx_vm_refill_hist(NULL, 0);
	td_ms = (u32)(Sys_DoubleTime() * 1000.0);
}

static void ps2_timedemo_end(int frames, const char *hist) {
	u32 ms = (u32)(Sys_DoubleTime() * 1000.0) - td_ms;
	struct mx_vm_stats s;
	mx_vm_stats(&s);
	if (frames < 1)
		frames = 1;
	u32 r = s.refills - td_vm.refills, ri = s.refills_i - td_vm.refills_i;
	mx_printf("ps2: timedemo %d frames, %u us a frame; TLB refills %u a frame (%u of code), "
	          "about %u%% of the time; swap ins %u, outs %u, file ins %u, zero fills %u, drops %u\n",
	          frames, ms * 1000 / (u32)frames, r / (u32)frames, ri / (u32)frames,
	          ms ? (u32)((unsigned long long)r * MX_VM_REFILL_CYCLES / 2949 / ms) : 0,
	          s.swap_ins - td_vm.swap_ins, s.swap_outs - td_vm.swap_outs, s.file_ins - td_vm.file_ins,
	          s.zero_fills - td_vm.zero_fills, s.drops - td_vm.drops);
	/* the pool's frames: free, pinned memory (libgl's, the heaps) */
	mx_printf("ps2: memory: %u frames, %u free, %u as pinned memory; %u VM pages pinned\n",
	          s.frames, s.free_frames, s.pinned_frames, s.pinned);
	/* the textures: from ps2tex.bin (gl_draw.c) or made here, all along; the
	   texture cache (GS memory): misses (an upload), entries evicted for
	   room, textures placed from their tail as their head was not in memory
	   (drawn coarser until the pager has it) and placed whole again since */
	{
		extern int ps2_tex_found, ps2_tex_made;
		struct mx_vcache_stats v;
		mx_vcache_stats(&v);
		mx_printf("ps2: textures: %d from ps2tex.bin, %d made; %u lookups, %u misses, %u evicted; %u drawn from "
		          "the tail (head not in memory), %u whole again\n",
		          ps2_tex_found, ps2_tex_made, v.hits + v.misses - td_vc.hits - td_vc.misses, v.misses - td_vc.misses,
		          v.evicted - td_vc.evicted, v.proxies - td_vc.proxies, v.upgrades - td_vc.upgrades);
	}
	/* beam racing's passes (mxgl_beam_tune): late (left out), overtaken by
	   the beam (shown half drawn), records shown (at a strip's pass); the
	   EE's waits for a record (the back buffer) and for ring space */
	const struct mx_hires_stats *h = &mx_hires_stats;
	if (h->fields != td_hs.fields)
		mx_printf("ps2: beam %u fields, %u passes: %u late, %u overtaken; %u records shown (%u at a strip); "
		          "waits for a record %u ms, for the ring %u ms\n",
		          h->fields - td_hs.fields, h->passes - td_hs.passes, h->late - td_hs.late, h->over - td_hs.over,
		          h->shown - td_hs.shown, h->shown_mid - td_hs.shown_mid,
		          (mx_frame_stats.wait_buffer - td_fs.wait_buffer) / (MX_EE_HZ / 1000),
		          (mx_frame_stats.wait_ring - td_fs.wait_ring) / (MX_EE_HZ / 1000));
	if (h->fields != td_hs.fields) {
		/* the passes of a field together, from each strip's mean (the
		   VU1 and GS side of a frame: a field is 16.7 ms) */
		u32 field_us = 0, longest = 0;
		for (u32 k = 0; k < mx_hires_passes(); k++) {
			u32 n = h->pass_n[k] - td_hs.pass_n[k];
			field_us += n ? (h->pass_sum_us[k] - td_hs.pass_sum_us[k]) / n : 0;
			longest = h->pass_us[k] > longest ? h->pass_us[k] : longest;
		}
		mx_printf("ps2: beam %u strips, a field's passes %u us on average, the longest pass %u us\n",
		          mx_hires_passes(), field_us, longest);
	}
	if (!PS2_VMHIST)
		return;
	static struct mx_vm_hot hot[256];
	static char text[256 * 24];
	FILE *f = fopen(hist, "w");
	u32 pages = 0;
	for (;;) {
		int k = mx_vm_refill_hist(hot, 256), len = 0;
		if (k <= 0)
			break;
		for (int i = 0; i < k; i++)
			len += sprintf(text + len, "%08x %u\n", (unsigned)hot[i].va, (unsigned)hot[i].count);
		pages += (u32)k;
		if (f)
			fwrite(text, 1, (size_t)len, f);
		if (k < 256)
			break;
	}
	if (f)
		fclose(f);
	mx_printf("ps2: %u pages had TLB refills (%s: each page's)\n", pages, hist);
}

/* ---- main --------------------------------------------------------------------- */

/* maxsdk's virtual memory (<mx/vm.h>): malloc (the hunk) in up to 128 MiB,
   paged to the system's swap file; what the GS reads by DMA
   (libgl: arenas, textures) is pinned memory, frames taken as needed */
const struct mx_vm_config mx_vm_config = {
	/* the writer thread: a level's load evicts many pages it wrote, and these
	   writes go on while the EE works on the next file */
	.clean_frames = 16,
};

/* a timedemo running, from host_framecount td_first */
static int in_timedemo, td_first;
#define in_timedemo_frames() (in_timedemo ? host_framecount - td_first : 0)

int main(int argc, char **argv) {
	mx_vm_stats(&start_vm);
	/* the command line: the settings for the PS2, then PS2_ARGS */
	/* the textures at full size (up to 256: libgl leaves their top levels
	   out while GS memory refills, MXGL_TEX_AUTO in gl_vidps2.c), trilinear;
	   the lightmaps a byte a texel (libgl draws them as Cd * As) */
	static char line[512] = "hexen2 -lm_1 +gl_texturemode GL_LINEAR_MIPMAP_LINEAR "
	                        /* the sticks (in_ps2.c): after config.cfg */
	                        "+joy_deadzone 0.22 +joy_curve 2 +joy_yawspeed 215 +joy_pitchspeed 145 " PS2_ARGS;
	static char *args[64];
	int n = 0;
	for (char *p = strtok(line, " "); p && n < 63; p = strtok(NULL, " "))
		args[n++] = p;
	/* then the program's own: the shell's args= of game.ini, e.g.
	   "-basedir ../DATA/hexen2" (the data elsewhere, game.ini's data=; what
	   the game writes, config.cfg and saves, goes to ./data1 next to the
	   program: quakefs.c's user directory); without -basedir the game's
	   directory, "." */
	for (int i = 1; i < argc && n < 63; i++)
		args[n++] = argv[i];

	memset(&parms, 0, sizeof parms);
	parms.basedir = ".";
	parms.userdir = ".";
	parms.argc = n;
	parms.argv = args;
	host_parms = &parms;

	LOG_Init(&parms);
	COM_ValidateByteorder();

	/* the hunk: 32 MiB as uHexen2's default (STD_MEM_ALLOC), or
	   -heapsize <KiB> */
	parms.memsize = 32 * 1024 * 1024;
	for (int i = 1; i + 1 < n; i++)
		if (!strcmp(args[i], "-heapsize"))
			parms.memsize = atoi(args[i + 1]) * 1024;
	parms.membase = malloc(parms.memsize);
	if (!parms.membase)
		Sys_Error("no memory for the hunk");
	mx_printf("Hexen II (uHexen2) on maxsdk: hunk %d MiB, virtual memory %s\n", parms.memsize >> 20,
	          mx_vm_active() ? "on" : "off");

	Host_Init();
	IN_PS2_Binds();

	/* frames: those Host_Frame ran (host_framecount; it skips the calls
	   that come sooner than host_maxfps allows) */
	double oldtime = Sys_DoubleTime();
	int last = -1;
	for (;;) {
#if PS2_FIXED_FPS
		frames_run++, calls = 0;
#endif
		double newtime = Sys_DoubleTime();
		Host_Frame(newtime - oldtime);
		oldtime = newtime;
		/* a timedemo (ARGS="+timedemo <demo>") ends the program when it is
		   done: its result is the console's last line (PROF=1: and its
		   profile) */
		if (cls.timedemo && !in_timedemo) {
			in_timedemo = 1;
			td_first = host_framecount;
			ps2_timedemo_begin();
#if PS2_PROF
			mx_prof_start(2000); /* PROF=1: the profile of the timedemo */
#endif
		} else if (!cls.timedemo && in_timedemo) {
#if PS2_PROF
			mx_prof_stop();
			mx_prof_report(4000);
#endif
			ps2_timedemo_end(host_framecount - td_first, "hexen2.hist");
			mx_exit(0);
		}
		/* SHOT=n: the timedemo's frame n, then the end (a timedemo plays a
		   frame of the demo a frame: the same picture in every run) */
		if (PS2_SHOT && in_timedemo_frames() >= PS2_SHOT) {
			int r = mxgl_screenshot("hexen2.tga");
			mx_printf("ps2: the timedemo's frame %d, picture hexen2.tga: %d\n", in_timedemo_frames(), r);
			mx_exit(0);
		}
		if (host_framecount == last)
			continue;
		last = host_framecount;
		if (last % 60 == 0)
			mx_printf("ps2: frame %d at %d ms\n", last, (int)(newtime * 1000));
#if PS2_PROF
		/* the profile of the second half of the run */
		if (PS2_FRAMES && last == PS2_FRAMES / 2)
			mx_prof_start(2000);
#endif
		if (PS2_FRAMES && last + 1 >= PS2_FRAMES) {
#if PS2_PROF
			mx_prof_stop();
			mx_prof_report(4000);
#endif
			int r = mxgl_screenshot("hexen2.tga");
			mx_printf("ps2: %d frames, picture hexen2.tga: %d\n", last + 1, r);
			mx_exit(0);
		}
	}
	return 0;
}
