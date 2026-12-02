/* sys_pc.c: the system layer of the PC build (pc/): the same engine
   (uHexen2's GL client, its non-PS2 paths) on the host's OpenGL, as the
   reference for libgl: sys_ps2.c's command line, FRAMES and ARGS the same
   way, the picture of the last frame as hexen2.tga. Sound, CD audio and
   MIDI are uHexen2's null drivers, the network loopback only. Time is the
   frames': each frame 1/PC_FPS of a second, so a run gives the same picture
   each time (the PS2 build's FIXEDFPS=50). As games/quake1's pc/sys_pc.c. */

#include <dirent.h>
#include <fnmatch.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include "quakedef.h"
#include "debuglog.h"

#include "runcfg.h"

#ifndef PC_FPS
#define PC_FPS 50 /* PAL with beam racing: a frame a field */
#endif

int pc_screenshot(const char *path);

cvar_t sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
cvar_t sys_throttle = {"sys_throttle", "0", CVAR_ARCHIVE};
qboolean isDedicated;

static quakeparms_t parms;

/* ---- files ------------------------------------------------------------------ */

int Sys_mkdir(const char *path, qboolean crash) {
	if (Sys_FileType(path) == FS_ENT_DIRECTORY)
		return 0;
	int rc = mkdir(path, 0777);
	if (rc != 0 && crash)
		Sys_Error("Unable to create directory %s", path);
	return rc;
}

int Sys_rmdir(const char *path) { return rmdir(path); }
int Sys_unlink(const char *path) { return unlink(path); }
int Sys_rename(const char *oldp, const char *newp) { return rename(oldp, newp); }

long Sys_filesize(const char *path) {
	struct stat st;
	return stat(path, &st) ? -1 : (long)st.st_size;
}

int Sys_FileType(const char *path) {
	struct stat st;
	if (stat(path, &st))
		return FS_ENT_NONE;
	return S_ISDIR(st.st_mode) ? FS_ENT_DIRECTORY : FS_ENT_FILE;
}

int Sys_CopyFile(const char *frompath, const char *topath) {
	FILE *in = fopen(frompath, "rb"), *out;
	if (!in)
		return 1;
	if (!(out = fopen(topath, "wb"))) {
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
static DIR *find_dir;
static char find_pattern[MAX_OSPATH];

const char *Sys_FindFirstFile(const char *path, const char *pattern) {
	if (find_dir)
		Sys_Error("Sys_FindFirst without FindClose");
	find_dir = opendir(path);
	if (!find_dir)
		return NULL;
	q_strlcpy(find_pattern, pattern, sizeof find_pattern);
	return Sys_FindNextFile();
}

const char *Sys_FindNextFile(void) {
	struct dirent *e;
	if (!find_dir)
		return NULL;
	while ((e = readdir(find_dir)) != NULL)
		if (!fnmatch(find_pattern, e->d_name, FNM_PATHNAME))
			return e->d_name;
	return NULL;
}

void Sys_FindClose(void) {
	if (find_dir)
		closedir(find_dir);
	find_dir = NULL;
}

/* ---- the system -------------------------------------------------------------- */

void Sys_MakeCodeWriteable(unsigned long startaddr, unsigned long length) {}

void Sys_PrintTerm(const char *msgtxt) {
	if (sys_nostdout.integer)
		return;
	/* Hexen II's high-bit characters (coloured text) as plain ones */
	for (const unsigned char *p = (const unsigned char *)msgtxt; *p; p++)
		putchar(*p & 0x7f);
}

void Sys_Error(const char *error, ...) {
	va_list ap;
	char text[MAX_PRINTMSG];
	va_start(ap, error);
	q_vsnprintf(text, sizeof text, error, ap);
	va_end(ap);
	printf("\nFATAL ERROR: %s\n\n", text);
	exit(1);
}

void Sys_Quit(void) {
	printf("Sys_Quit\n");
	exit(0);
}

/* Each frame 1/PC_FPS of a second; within a frame each call 10 us more
   (net_main.c's NET_Connect polls until time has passed: the same calls in
   every run) */
static int frames_run, calls;
double Sys_DoubleTime(void) { return (double)frames_run / PC_FPS + calls++ * 0.00001; }

/* as sys_ps2.c: save games show this date */
char *Sys_DateTimeString(char *buf) {
	strcpy(buf, "01/01/2026 00:00:00");
	return buf;
}

const char *Sys_ConsoleInput(void) { return NULL; }
void Sys_Sleep(unsigned long msecs) {}
char *Sys_GetClipboardData(void) { return NULL; }

/* ---- main --------------------------------------------------------------------- */

int main(int argc, char **argv) {
	/* sys_ps2.c's command line (but the PS2's pad) */
	static char line[512] = "hexen2 -lm_1 +gl_texturemode GL_LINEAR_MIPMAP_LINEAR " PS2_ARGS;
	static char *args[64];
	int n = 0;
	for (char *p = strtok(line, " "); p && n < 63; p = strtok(NULL, " "))
		args[n++] = p;

	memset(&parms, 0, sizeof parms);
	parms.basedir = ".";
	parms.userdir = ".";
	parms.argc = n;
	parms.argv = args;
	host_parms = &parms;

	LOG_Init(&parms);
	COM_ValidateByteorder();

	parms.memsize = 32 * 1024 * 1024;
	for (int i = 1; i + 1 < n; i++)
		if (!strcmp(args[i], "-heapsize"))
			parms.memsize = atoi(args[i + 1]) * 1024;
	/* QuakeC's strings are 32-bit offsets from pr_strings (in the hunk) to
	   strings anywhere in the engine's memory: the hunk from the brk heap,
	   right after .bss (the program linked without PIE), not from an mmap
	   far away; then all of them are within 2 GiB of each other */
	mallopt(M_MMAP_THRESHOLD, 512 * 1024 * 1024);
	parms.membase = malloc(parms.memsize);
	if (!parms.membase)
		Sys_Error("no memory for the hunk");
	printf("Hexen II (uHexen2) on the PC: hunk %d MiB\n", parms.memsize >> 20);

	Host_Init();

	int last = -1;
	for (;;) {
		frames_run++, calls = 0;
		Host_Frame(1.0f / PC_FPS);
		if (host_framecount == last)
			continue;
		last = host_framecount;
		if (last % 60 == 0)
			printf("pc: frame %d\n", last);
		if (PS2_FRAMES && last + 1 >= PS2_FRAMES) {
			int r = pc_screenshot("hexen2.tga");
			printf("pc: %d frames, picture hexen2.tga: %d\n", last + 1, r);
			exit(0);
		}
	}
	return 0;
}
