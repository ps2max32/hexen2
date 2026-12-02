/* vid_pc.c: the video of the PC build (pc/): gl_vidps2.c's palette tables
   and GL state on the host's OpenGL, drawn off screen (EGL pbuffer: no
   window, no display; LIBGL_ALWAYS_SOFTWARE=1 for Mesa's llvmpipe) in the
   PS2's PAL screen, 640 x 512, its 2D in 640 x 512 as the PS2's TV mode. No
   input (the in_ps2.c calls as stubs), no video menu. As games/quake1's
   pc/vid_pc.c. */

#define __GL_FUNC_EXTERN

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "quakedef.h"

#define WARP_WIDTH 320
#define WARP_HEIGHT 200
#define PC_W 640
#define PC_H 512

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
	/* the textures at full size, up to 256 a side, as Quake's (libgl
	   leaves their top levels out while GS memory refills, MXGL_TEX_AUTO);
	   GL_MAX_TEXTURE_SIZE says 128 */
	gl_max_size = 256;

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


void GL_BeginRendering(int *x, int *y, int *width, int *height) {
	*x = *y = 0;
	*width = PC_W, *height = PC_H;
	/* libgl clears colour and Z at each frame's start */
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GL_EndRendering(void) {
	if (scr_skipupdate)
		return;
	glFlush();
}

void D_ShowLoadingSize(void) {}

static void egl_init(void) {
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_display =
	    (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay d = get_display ? get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL)
	                           : EGL_NO_DISPLAY;
	if (d == EGL_NO_DISPLAY || !eglInitialize(d, NULL, NULL))
		Sys_Error("EGL: no display");
	static const EGLint cattr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8,
	                               EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
	                               EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
	                               EGL_NONE};
	EGLConfig cfg;
	EGLint n;
	if (!eglChooseConfig(d, cattr, &cfg, 1, &n) || n < 1)
		Sys_Error("EGL: no config");
	static const EGLint sattr[] = {EGL_WIDTH, PC_W, EGL_HEIGHT, PC_H, EGL_NONE};
	EGLSurface s = eglCreatePbufferSurface(d, cfg, sattr);
	eglBindAPI(EGL_OPENGL_API);
	EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, NULL);
	if (s == EGL_NO_SURFACE || c == EGL_NO_CONTEXT || !eglMakeCurrent(d, s, s, c))
		Sys_Error("EGL: no context");
}

void VID_Init(const unsigned char *palette) {
	Cvar_RegisterVariable(&_enable_mouse);
	Cvar_RegisterVariable(&gl_lightmapfmt);

	VID_InitPalette(palette);

	vid.numpages = 2;
	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong(*((int *)vid.colormap + 2048));
	vid.conwidth = vid.width = PC_W;
	vid.conheight = vid.height = PC_H;
	vid.recalc_refdef = 1;
	modestate = MS_FULLDIB;

	egl_init();
	GL_SetupLightmapFmt();
	GL_Init();

	vid_initialized = true;
	Con_SafePrintf("Video mode %dx%d (PC, off screen).\n", PC_W, PC_H);
}

/* the last frame as a TGA (24-bit, bottom-up, as libgl's mxgl_screenshot) */
int pc_screenshot(const char *path) {
	static byte px[PC_W * PC_H * 3];
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, PC_W, PC_H, GL_BGR, GL_UNSIGNED_BYTE, px);
	FILE *f = fopen(path, "wb");
	if (!f)
		return -1;
	byte h[18] = {0};
	h[2] = 2;
	h[12] = PC_W & 255, h[13] = PC_W >> 8, h[14] = PC_H & 255, h[15] = PC_H >> 8, h[16] = 24;
	fwrite(h, 1, 18, f);
	fwrite(px, 1, sizeof px, f);
	fclose(f);
	return 0;
}

/* ---- input: none (in_ps2.c's calls) ---------------------------------------- */

void IN_Init(void) {}
void IN_ReInit(void) {}
void IN_Shutdown(void) {}
void IN_Commands(void) {}
void IN_SendKeyEvents(void) {}
void IN_ActivateMouse(void) {}
void IN_DeactivateMouse(void) {}
void IN_ShowMouse(void) {}
void IN_HideMouse(void) {}
void IN_ClearStates(void) {}
void IN_Move(usercmd_t *cmd) {}
void Sys_SendKeyEvents(void) {}
