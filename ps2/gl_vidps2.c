/* gl_vidps2.c: the video of Hexen II on maxsdk: the screen is libgl's
   (libs/libgl): the mode of vid_ps2mode ("auto": the system's, MXOS's
   video.mode; or one MXOS allows on this TV, by name: "480p", "1080i",
   ...), drawn as the system draws (beam racing, colour depth: libgl's
   MXGL_SYSTEM); the Display menu's video page sets it. Made from uHexen2's
   gl_viddos.c (the palette tables, GL_Init) and apps/quake1's vid_ps2.c
   (the modes). */

#define __GL_FUNC_EXTERN

#include <mx/mx.h>
#include <mxgl.h>

#include "quakedef.h"

#ifndef GL_SHARED_TEXTURE_PALETTE_EXT
#define GL_SHARED_TEXTURE_PALETTE_EXT 0x81FB
#endif
void APIENTRY glColorTableEXT(GLenum target, GLenum ifmt, GLsizei width, GLenum format, GLenum type,
                              const GLvoid *table);

#define WARP_WIDTH 320
#define WARP_HEIGHT 200

viddef_t vid;
modestate_t modestate = MS_UNINIT;
qboolean in_mode_set = false;

byte globalcolormap[VID_GRADES * 256];
float RTint[256], GTint[256], BTint[256];
unsigned short d_8to16table[256];
unsigned int d_8to24table[256];
unsigned int d_8to24TranslucentTable[256];
unsigned char *inverse_pal;

qboolean is_3dfx = false;
GLint gl_max_size = 256;
qboolean gl_tex_NPOT = false;
GLfloat gl_max_anisotropy = 1;
float gldepthmin, gldepthmax;
qboolean is8bit = false;
qboolean gl_mtexable = false;
qboolean have_stencil = false;
cvar_t _enable_mouse = {"_enable_mouse", "0", CVAR_ARCHIVE};

static const char *gl_extensions;
static qboolean vid_initialized = false;

/* the mode: "auto" or a mode MXOS allows by name (one it does not allow,
   on another TV, is the system's: kept, it shows a picture at the next
   start) */
static cvar_t vid_ps2mode = {"vid_ps2mode", "auto", CVAR_ARCHIVE};
/* the textures' top levels left out: -1 only while GS memory overflows or
   the swap file is read (MXGL_TEX_AUTO, the default); 0, 1, 2 always */
static cvar_t gl_ps2texquality = {"gl_ps2texquality", "-1", CVAR_ARCHIVE};
/* its limits (mxgl_texture_limits): GS memory high and low (% of the
   room), swap-ins a second */
static cvar_t gl_ps2texlimits = {"gl_ps2texlimits", "120 80 30", CVAR_ARCHIVE};

static void VID_MenuDraw(void);
static void VID_MenuKey(int key);

void VID_LockBuffer(void) {}
void VID_UnlockBuffer(void) {}
void VID_HandlePause(qboolean paused) {}
void VID_ChangeConsize(int dir) {}
float VID_ReportConsize(void) { return 1; }
void VID_ToggleFullscreen(void) {}
void VID_Shutdown(void) {}
/* no gamma ramps */
void VID_ShiftPalette(const unsigned char *palette) {}
void VID_SetPalette(const unsigned char *palette) {}

/* ---- the palette tables (gl_viddos.c) ---------------------------------------- */

const int ColorIndex[16] = {0, 31, 47, 63, 79, 95, 111, 127, 143, 159, 175, 191, 199, 207, 223, 231};
const unsigned int ColorPercent[16] = {25, 51, 76, 102, 114, 127, 140, 153,
                                       165, 178, 191, 204, 216, 229, 237, 247};

#define INVERSE_PALNAME "gfx/invpal.lmp"
static int ConvertTrueColorToPal(const unsigned char *true_color, const unsigned char *palette) {
	long min_dist = 256 * 256 + 256 * 256 + 256 * 256;
	int min_index = -1;
	for (int i = 0; i < 256; i++) {
		long dr = palette[3 * i] - true_color[0];
		long dg = palette[3 * i + 1] - true_color[1];
		long db = palette[3 * i + 2] - true_color[2];
		long dist = dr * dr + dg * dg + db * db;
		if (dist < min_dist) {
			min_dist = dist;
			min_index = i;
		}
	}
	return min_index;
}

/* the nearest palette index of each 15-bit colour, made once and kept in
   host:data1/gfx/invpal.lmp */
static void VID_CreateInversePalette(const unsigned char *palette) {
	long idx = 0;
	unsigned char true_color[3];
	Con_SafePrintf("Creating inverse palette\n");
	for (long r = 0; r < (1 << INVERSE_PAL_R_BITS); r++)
		for (long g = 0; g < (1 << INVERSE_PAL_G_BITS); g++)
			for (long b = 0; b < (1 << INVERSE_PAL_B_BITS); b++) {
				true_color[0] = (unsigned char)(r << (8 - INVERSE_PAL_R_BITS));
				true_color[1] = (unsigned char)(g << (8 - INVERSE_PAL_G_BITS));
				true_color[2] = (unsigned char)(b << (8 - INVERSE_PAL_B_BITS));
				inverse_pal[idx++] = ConvertTrueColorToPal(true_color, palette);
			}
	FS_CreatePath(FS_MakePath(FS_USERDIR, NULL, INVERSE_PALNAME));
	FS_WriteFile(INVERSE_PALNAME, inverse_pal, INVERSE_PAL_SIZE);
}

static void VID_InitPalette(const unsigned char *palette) {
	const unsigned char *pal = palette;
	unsigned int *table = d_8to24table;
	for (int i = 0; i < 256; i++, pal += 3)
		*table++ = (255u << 24) + (pal[0] << 0) + (pal[1] << 8) + (pal[2] << 16);
	d_8to24table[255] &= 0xffffff; /* 255 is transparent */

	table = d_8to24TranslucentTable;
	for (int i = 0; i < 16; i++) {
		int c = ColorIndex[i] * 3;
		unsigned r = palette[c], g = palette[c + 1], b = palette[c + 2];
		for (int p = 0; p < 16; p++) {
			*table++ = (ColorPercent[15 - p] << 24) + (r << 0) + (g << 8) + (b << 16);
			RTint[i * 16 + p] = (float)r / (float)ColorPercent[15 - p];
			GTint[i * 16 + p] = (float)g / (float)ColorPercent[15 - p];
			BTint[i * 16 + p] = (float)b / (float)ColorPercent[15 - p];
		}
	}

	int mark = Hunk_LowMark();
	inverse_pal = (unsigned char *)FS_LoadHunkFile(INVERSE_PALNAME, NULL);
	if (inverse_pal != NULL && fs_filesize != INVERSE_PAL_SIZE) {
		Hunk_FreeToLowMark(mark);
		inverse_pal = NULL;
	}
	if (inverse_pal == NULL) {
		inverse_pal = (unsigned char *)Hunk_AllocName(INVERSE_PAL_SIZE + 1, INVERSE_PALNAME);
		VID_CreateInversePalette(palette);
	}
}

/* ---- GL ------------------------------------------------------------------------ */

static void GL_Init(void) {
	Con_SafePrintf("GL_VENDOR: %s\n", (const char *)glGetString(GL_VENDOR));
	Con_SafePrintf("GL_RENDERER: %s\n", (const char *)glGetString(GL_RENDERER));
	Con_SafePrintf("GL_VERSION: %s\n", (const char *)glGetString(GL_VERSION));
	gl_extensions = (const char *)glGetString(GL_EXTENSIONS);
	/* 128 (MXGL_MAX_TEXTURE): the world's and the models' textures and
	   the 2D's pictures at most 128 a side; the console's font whole
	   (gl_draw.c's GL_Upload32) */
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &gl_max_size);

	/* one texture unit (libgl's second is a second pass); the stencil's one bit
	   is enough for the shadows (each pixel darkened once), -nostencil: without */
	gl_mtexable = false;
	{
		GLint bits = 0;
		glGetIntegerv(GL_STENCIL_BITS, &bits);
		have_stencil = bits > 0 && !COM_CheckParm("-nostencil");
	}

	glCullFace(GL_FRONT);
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_ALPHA_TEST);
	glAlphaFunc(GL_GREATER, 0.632); /* 1 - e^-1, as gl_viddos.c */
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	glShadeModel(GL_FLAT);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
}

/* the mode of vid_ps2mode ("auto": libgl's MXGL_SD; or one MXOS allows),
   drawn as the system draws (MXGL_SYSTEM): the 2D (console, status bar)
   in the 240-576 line modes in 640 x their lines, in the 720 and 1080 line
   modes in 640 x 360 (the size it has at 448 lines); the menus in
   VID_MenuSize's; the 3D in all of the screen (GL_BeginRendering) */
static int vid_cur = -1;
static void VID_ApplyMode(void) {
	int want = mxgl_mode_by_label(vid_ps2mode.string) | MXGL_SYSTEM;
	if (want == vid_cur)
		return;
	vid_cur = want;
	in_mode_set = true;
	if (mxgl_set_mode(want) < 0)
		Con_Printf("Beam racing: not enough memory\n");
	in_mode_set = false;
	modestate = MS_FULLDIB;
	int w, h;
	mxgl_screen(&w, &h);
	vid.conwidth = vid.width = 640;
	vid.conheight = vid.height = h > 576 ? 360 : h;
	vid.recalc_refdef = 1;
	if (vid_initialized)
		Con_CheckResize();
	int flags = mxgl_mode_flags();
	Con_SafePrintf("Video mode %dx%d (%s)%s%s.\n", w, h,
	               mxgl_mode_name(),
	               flags & MXGL_BEAM ? ", beam racing" : "", flags & MXGL_RGB24 ? ", 24-bit colour" : "");
}

void GL_BeginRendering(int *x, int *y, int *width, int *height) {
	VID_ApplyMode();
	static int q = -2;
	if (gl_ps2texquality.integer != q) {
		mxgl_texture_quality(q = gl_ps2texquality.integer);
		int hi = 120, lo = 80, sw = 30;
		sscanf(gl_ps2texlimits.string, "%d%*c%d%*c%d", &hi, &lo, &sw);
		mxgl_texture_limits(hi, lo, sw);
	}
	*x = *y = 0;
	mxgl_screen(width, height);
}

void GL_EndRendering(void) {
	if (scr_skipupdate)
		return;
	mxgl_end_frame();
	mxgl_frame_done();
}

void D_ShowLoadingSize(void) {}

/* the menus' screen (menu.c's M_Draw), as GLQuake's 2D (640 x 480 on any
   screen): 480 high and as wide as the picture's aspect gives with square
   pixels, 640 on a 4:3 picture, 854 on a 16:9 one (720p, 1080 lines, or
   the system's video.aspect 16:9; in 1080i a menu pixel 2.25 x 2.25 pixels
   of 1920 x 1080), so a 16:9 picture does not stretch the menu */
void VID_MenuSize(int *w, int *h) {
	*w = mxgl_wide() ? 854 : 640;
	*h = 480;
}

/* the 2D drawn as w x h (as GL_Set2D, which uses vid's size) */
void VID_Set2D(int w, int h) {
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(0, w, h, 0, -99999, 99999);
	glMatrixMode(GL_MODELVIEW);
}

void VID_Init(const unsigned char *palette) {
	Cvar_RegisterVariable(&vid_ps2mode);
	Cvar_RegisterVariable(&gl_ps2texquality);
	Cvar_RegisterVariable(&gl_ps2texlimits);
	Cvar_RegisterVariable(&_enable_mouse);
	Cvar_RegisterVariable(&gl_lightmapfmt);

	VID_InitPalette(palette);

	vid.numpages = 2;
	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong(*((int *)vid.colormap + 2048));

	mxgl_init();
	VID_ApplyMode();
	GL_SetupLightmapFmt();
	GL_Init();

	/* the shared palette, 255 its transparent entry: libgl keeps the textures
	   made of its colours as 8-bit indices */
	glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGBA, 256, GL_RGBA, GL_UNSIGNED_BYTE, d_8to24table);
	glEnable(GL_SHARED_TEXTURE_PALETTE_EXT);

	vid_initialized = true;
	vid.recalc_refdef = 1;
	Con_SafePrintf("Video initialized.\n");
	vid_menudrawfn = VID_MenuDraw;
	vid_menukeyfn = VID_MenuKey;
}

/* ---- the video menu: the mode, auto or one MXOS allows (libgl's
   mxgl_modes), chosen by X or left / right on its line and set by Apply,
   as a PC game's video menu. Beam racing and the colour are the system's
   (the shell's video settings) ------------------------------------------ */

static int vid_cursor, vid_open;
static char vid_pick[16]; /* the mode chosen on the menu, not set yet */
#define VID_LINES 2

/* a mode's name for the menu: "auto (1080i)" with the system's */
static const char *VID_ModeText(const char *name) {
	int list[1];
	if (mxgl_mode_by_label(name) != MXGL_SD)
		return mxgl_mode_label(mxgl_mode_by_label(name));
	return va("auto (%s)", mxgl_modes(list, 1) ? mxgl_mode_label(list[0]) : "TV");
}

static void VID_MenuDraw(void) {
	if (!vid_open) {
		vid_open = 1, vid_cursor = 0;
		q_strlcpy(vid_pick, vid_ps2mode.string, sizeof vid_pick);
	}
	ScrollTitle("gfx/menu/title7.lmp");
	int flags = mxgl_mode_flags(), w, h;
	mxgl_screen(&w, &h);
	M_Print(32, 92, "      Video mode");
	M_PrintWhite(168, 92, VID_ModeText(vid_pick));
	M_Print(32, 100, "           Apply");
	M_DrawCharacter(152, 92 + 8 * vid_cursor, 12 + ((int)(realtime * 4) & 1));
	M_Print(32, 124, va("Now: %s, %dx%d", mxgl_mode_name(), w, h));
	M_Print(32, 132, va("%s%s", flags & MXGL_BEAM ? "beam racing, " : "", flags & MXGL_RGB24 ? "24-bit" : "16-bit"));
	M_Print(32, 156, "auto: the system's video settings;");
	M_Print(32, 164, "the others: the modes this TV takes");
	M_Print(32, 172, "(the system's settings)");
}

/* the next (dir 1) or the one before (-1) of auto and the modes MXOS allows */
static void VID_MenuStep(int dir) {
	int list[16], n = mxgl_modes(list, 16), at = 0;
	int cur = mxgl_mode_by_label(vid_pick);
	for (int i = 0; i < n; i++)
		if (cur != MXGL_SD && list[i] == cur)
			at = i + 1;
	at = (at + dir + n + 1) % (n + 1);
	q_strlcpy(vid_pick, at ? mxgl_mode_label(list[at - 1]) : "auto", sizeof vid_pick);
}

static void VID_MenuKey(int key) {
	switch (key) {
	case K_ESCAPE:
		vid_open = 0; /* what was chosen and not applied is dropped */
		M_Menu_Options_f();
		break;
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound("raven/menu1.wav");
		vid_cursor = (vid_cursor + 1) % VID_LINES;
		break;
	case K_LEFTARROW:
	case K_RIGHTARROW:
		if (vid_cursor != 0)
			break;
		/* fall through */
	case K_ENTER:
		S_LocalSound("raven/menu2.wav");
		if (vid_cursor == 0)
			VID_MenuStep(key == K_LEFTARROW ? -1 : 1);
		else {
			Cvar_Set("vid_ps2mode", vid_pick);
			VID_ApplyMode();
		}
		break;
	}
}
