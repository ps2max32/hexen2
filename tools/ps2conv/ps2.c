/* CONVERT.ELF: the game's data made for the PS2 on the PS2 itself, the
   game's setup= (MXSHELL starts it before the game, each time; mx-os.md,
   "Packaging"). Its screen is the store's install screen, as Quake III's
   CONVERT.ELF (tools/ps2conv/ps2.c there): the game's cover as a slab, the
   light filling it, the steps and a bar on the floor; Square stops it. The
   same file in Quake's, Quake 2's and Hexen II's tools/ps2conv: CV_BASE
   (the game's directory: id1, baseq2, data1) and CV_TEX (the textures' step: the game has
   tex.c) come from the Makefile.

     CONVERT.ELF <data dir>

   The data directory is game.ini's data= ({data}). What it makes goes next
   to the game (a game writes only there; the data directory is the user's):

     ps2/<dir>/ps2snd.bin       the sounds as SPU ADPCM (snd.c), which the
                                game maps
     ps2/<dir>/ps2tex.bin       with CV_TEX: the images as paletted textures
                                (tex.c), which the game maps
     ps2/<dir>/stamp            what it was made of: this converter's version
                                (a hash of its sources that decide what it
                                makes: any change to them makes it again) and
                                each pak's name and size

   for <dir> the game's (CV_BASE) and each directory beside it in the data
   directory with paks of its own (a mod: rogue, xatrix, ctf, ...).

   When each directory's stamp says the same as its paks there now and what
   it made is there, it ends at once (status 0) without a screen; else it
   makes those directories again. Status 0: done; 2: stopped by the user
   (nothing half made is used: the stamp is written last); 1: failed (the
   screen says why until a button is pressed). */
#include <GL/gl.h>
#include <GL/glext.h>
#include <mx/debug.h>
#include <mx/dev.h>
#include <mx/loader.h>
#include <mx/mx.h>
#include <mx/pad.h>
#include <mx/sif.h>
#include <mx/thread.h>
#include <stdlib.h>
#include <string.h>

#include "conv.h"
#include "mxgl.h"
#include "pn.h"

#ifndef CV_BASE
#error CV_BASE: the game's directory (the Makefile's convert target)
#endif


MX_CORE_HEAP(512 << 10);

u32 pad_pressed, pad_held;
int screen;
int pad_on; /* pn.h */

/* its version: a hash of the sources that decide what it makes (the
   Makefile's CONV_HASH, made at each build), in the stamp */
extern const char cv_hash[];

/* the title: game.ini's title=, else the game's by its directory */
static char gamedir[128], game[24], outdir[64], title[48];
static char stamp_now[1024];
#define MAX_UNITS 9
static struct unit {
  char dir[24];     /* below the data directory */
  u32 weight;       /* its paks' bytes: its share of the bar */
  int todo;         /* its stamp is not the same */
  char stamp[1024]; /* what its stamp is to say */
} units[MAX_UNITS];
static int nunits;
static volatile int unit_at; /* the one being made */
static const char *data = ".";
static void unit_use(int i) {
  mx_snprintf(game, sizeof game, "%s", units[i].dir);
  mx_snprintf(gamedir, sizeof gamedir, "%s/%s", data, game);
  mx_snprintf(outdir, sizeof outdir, "ps2/%s", game);
}

/* the steps, in Quake III's order (the textures first): what each makes,
   and its share of the time (measured on the PS2) */
static const struct step {
  const char *name, *file;
  int (*make)(const char *out, const char *gamedir);
  float share;
} steps[] = {
#ifdef CV_TEX
    {"Textures", "ps2tex.bin", cv_tex, 0.7f},
#endif
    {"Sounds", "ps2snd.bin", cv_snd, 0.3f},
};
#define NSTEPS ((int)(sizeof steps / sizeof steps[0]))

/* ---- the stamp ---- */
static u32 stamp_weight;
static void stamp_make(void) {
  stamp_weight = 0;
  u32 at = (u32)mx_snprintf(stamp_now, sizeof stamp_now, "ps2conv %s\n", cv_hash);
  pak_set *s = pak_open(gamedir);
  if (s) {
    pak_list(s, stamp_now + at, sizeof stamp_now - at);
    stamp_weight = pak_bytes(s);
    pak_close(s);
  }
}
static int stamp_same(void) {
  char p[96], buf[1024];
  mx_snprintf(p, sizeof p, "%s/stamp", outdir);
  cv_file *f = cv_open(p, 0);
  if (!f)
    return 0;
  int n = cv_read(f, buf, sizeof buf - 1);
  cv_close(f);
  buf[n > 0 ? n : 0] = 0;
  if (strcmp(buf, stamp_now))
    return 0;
  /* and what it made is there */
  for (int i = 0; i < NSTEPS; i++) {
    mx_snprintf(p, sizeof p, "%s/%s", outdir, steps[i].file);
    if (!(f = cv_open(p, 0)))
      return 0;
    cv_close(f);
  }
  return 1;
}

/* ---- the work, on a thread of its own ---- */
static volatile int finished, failed, step = -1;
static volatile u32 p_done, p_total;
static char fail_msg[200];
/* tests: shot=<frames>, the screen to host:convert.tga after that many
   frames, then stopped (status 2); here=<dir>, game.ini and coverhd.t8
   read from there (the shell starts it in the game's directory) */
static int shot_at;
static const char *here = "";

static void progress(const char *what, u32 done, u32 total) {
  (void)what;
  p_done = done, p_total = total;
}

/* the device this writes on (the game's directory, where the shell starts
   it): its entry in the kernel's list; 0 when not found */
static int dev_of_cwd(struct mx_dev_info *d) {
  char cwd[MX_FIO_CWD_MAX];
  if (mx_fio_getcwd(cwd, sizeof cwd) < 0)
    return 0;
  char *c = strchr(cwd, ':');
  if (!c)
    return 0;
  c[1] = 0;
  static struct mx_dev_info list[16];
  int n = mx_dev_list(list, 16);
  for (int i = 0; i < n && i < 16; i++)
    if (!strcmp(list[i].name, cwd)) {
      *d = list[i];
      return 1;
    }
  return 0;
}
/* about what it writes: the sounds are a small part of the paks (Quake 2:
   11 of 197 MB, Quake: 2 of 52); a third of the paks' bytes is plenty */
static u32 need_mb(void) {
  u32 mb = 0;
  for (int i = 0; i < nunits; i++)
    if (units[i].todo)
      mb += units[i].weight / 3 >> 20;
  return mb + 1;
}
/* what the device says about a failure: in d's words, "" when nothing */
static void dev_note(char *b, u32 room) {
  struct mx_dev_info d;
  b[0] = 0;
  if (!dev_of_cwd(&d))
    return;
  if (d.flags & MX_DEV_READONLY)
    mx_snprintf(b, room, "%s cannot be written", d.name);
  else if (d.kind == MX_DEV_MC)
    mx_snprintf(b, room, "%s is a memory card: too small, install it on USB", d.name);
  else if (d.free)
    mx_snprintf(b, room, "%s: %u MB free, about %u MB needed", d.name, (u32)(d.free >> 20), need_mb());
  else
    mx_snprintf(b, room, "about %u MB needed on %s: is it full?", need_mb(), d.name);
}

/* one directory: each step's file, then its stamp */
static int make_one(void) {
  char p[160];
  cv_fail[0] = 0;
  cv_mkdir("ps2");
  cv_mkdir(outdir);
  /* the old stamp first away: what follows is half made until the new one */
  mx_snprintf(p, sizeof p, "%s/stamp", outdir);
  cv_remove(p);
  int r = 0;
  for (int i = 0; i < NSTEPS && !r; i++) {
    step = i, p_done = p_total = 0;
    mx_snprintf(p, sizeof p, "%s/%s", outdir, steps[i].file);
    r = steps[i].make(p, gamedir);
  }
  if (!r) {
    mx_snprintf(p, sizeof p, "%s/stamp", outdir);
    cv_file *f = cv_open(p, 1);
    if (!f || cv_write(f, stamp_now, (u32)strlen(stamp_now)))
      r = -1;
    cv_close(f);
  }
  return r;
}

static void work(void *arg) {
  (void)arg;
  int r = 0;
  for (int i = 0; i < nunits && !r; i++) {
    if (!units[i].todo)
      continue;
    unit_at = i;
    unit_use(i);
    mx_snprintf(stamp_now, sizeof stamp_now, "%s", units[i].stamp);
    p_done = p_total = 0;
    r = make_one();
  }
  if (r && !cv_cancel) {
    char note[96];
    dev_note(note, sizeof note);
    if (cv_fail[0])
      mx_snprintf(fail_msg, sizeof fail_msg, "%s: %s%s%s%s", step >= 0 ? steps[step].name : "It", cv_fail,
                  note[0] ? " (" : "", note, note[0] ? ")" : "");
    else
      mx_snprintf(fail_msg, sizeof fail_msg, "%s could not be made%s%s%s", step >= 0 ? steps[step].name : "It",
                  note[0] ? " (" : "", note, note[0] ? ")" : "");
  }
  failed = r != 0;
  finished = 1;
}

/* ---- the game's cover (coverhd.t8: 256 x 361, the shell's format) ---- */
static int cover_tex;
static void cover_load(void) {
  char cp[160];
  mx_snprintf(cp, sizeof cp, "%scoverhd.t8", here);
  cv_file *f = cv_open(cp, 0);
  if (!f)
    return;
  u8 *buf = malloc(1024 + 256 * 512);
  static u8 clut[1024];
  if (!buf || cv_read(f, clut, 1024) != 1024 || cv_read(f, buf + 1024, 256 * 361) != 256 * 361) {
    free(buf), cv_close(f);
    return;
  }
  cv_close(f);
  for (int k = 0; k < 256; k++) {
    int at = (k & ~0x18) | (k & 8) << 1 | (k & 0x10) >> 1;
    buf[4 * k] = clut[4 * at], buf[4 * k + 1] = clut[4 * at + 1], buf[4 * k + 2] = clut[4 * at + 2], buf[4 * k + 3] = 255;
  }
  memset(buf + 1024 + 256 * 361, buf[1024 + 256 * 360], 256 * (512 - 361));
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_PALETTE8_RGBA8_OES, 256, 512, 0, 1024 + 256 * 512, buf);
  free(buf);
  cover_tex = (int)t;
}

/* ---- the screen (the store's install screen) ---- */
static float overall(void) {
  float in = 0;
  for (int i = 0; i < NSTEPS && i < step; i++)
    in += steps[i].share;
  if (step >= 0 && step < NSTEPS) {
    float k = p_total ? (float)p_done / p_total : 0;
    in += steps[step].share * (k > 1 ? 1 : k);
  }
  /* the directories to make, by their paks' bytes */
  u32 all = 0, before = 0;
  for (int i = 0; i < nunits; i++)
    if (units[i].todo) {
      all += units[i].weight;
      if (i < unit_at)
        before += units[i].weight;
    }
  float k = all ? ((float)before + (float)units[unit_at].weight * in) / (float)all : in;
  return finished && !failed ? 1 : k;
}

static void draw(void) {
  glClearColor((C_INK >> 16 & 255) / 255.0f, (C_INK >> 8 & 255) / 255.0f, (C_INK & 255) / 255.0f, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  room_begin(-1);
  room_light(SCR_W * 0.5f, 240, 480, 300, 0.07f);
  d_begin_2d();
  room_draw();
  d_rect(0, 0, SCR_W, SCR_H, argb(C_INK, 0.55f), argb(C_INK, 1));
  /* the slab in the middle, the light filling it from below */
  struct tile_look slab;
  memset(&slab, 0, sizeof slab);
  slab.w = 204, slab.h = 288, slab.x = SCR_W * 0.5f - 102, slab.y = 92, slab.lit = 1, slab.fade = 1;
  slab.base = 0x1B232E;
  if (cover_tex)
    slab.tex = cover_tex, slab.tex_u = 1, slab.tex_v = 361.0f / 512.0f;
  d_begin_3d();
  light_at(SCR_W * 0.5f, 0);
  d_tile(&slab);
  d_begin_2d();
  if (!slab.tex) /* without a cover: its title on the slab, as the shelf's tile */
    d_text_fit(FONT_TITLE, FONT_BODY, slab.x + 16, slab.y + slab.h - 22, slab.w - 32, title, argb(C_WHITE, 1));
  float k = overall();
  d_rect(slab.x, slab.y + slab.h * (1 - 0.62f * k), slab.x + slab.w, slab.y + slab.h, argb(C_LAMP, 0.05f),
         argb(C_LAMP, 0.22f));
  /* the game and the directory being made; what is going on */
  char t[96], where[220];
  int stopped = finished && cv_cancel;
  if (unit_at)
    mx_snprintf(t, sizeof t, "%s" DOT "%s", title, units[unit_at].dir);
  else
    mx_snprintf(t, sizeof t, "%s", title);
  float tw = d_text_w(FONT_TITLE, t);
  d_text(FONT_TITLE, SCR_W * 0.5f - tw * 0.5f, 430, t, argb(C_WHITE, 1));
  if (failed && !stopped)
    mx_snprintf(where, sizeof where, "Not ready: %s", fail_msg);
  else if (stopped)
    mx_snprintf(where, sizeof where, "Stopped" DOT "optimized again at the next start");
  else if (finished)
    mx_snprintf(where, sizeof where, "Optimized for PS2");
  else
    mx_snprintf(where, sizeof where, "Optimizing for PS2" DOT "once, before its first start");
  tw = d_text_w(FONT_BODY, where);
  d_text(FONT_BODY, SCR_W * 0.5f - tw * 0.5f, 462, where, argb(failed && !stopped ? C_WARN : C_DIM, 1));
  /* the progress: the floor lit from the left */
  float bx0 = SCR_W * 0.5f - 400, bx1 = SCR_W * 0.5f + 400;
  if (SCR_W < 1100)
    bx0 = MARGIN, bx1 = SCR_W - MARGIN;
  /* two units, but three lines of the picture at least, as in 1080i */
  float bh = 3.0f / px_y > 2 ? 3.0f / px_y : 2;
  d_bar(bx0, 500, bx1, 500 + bh, k, C_LAMP, 1);
  d_glow(bx0 + (bx1 - bx0) * k, 500 + bh * 0.5f, 240, 60, argb(C_LAMP, 0.14f));
  /* the steps */
  float cw = (bx1 - bx0) / NSTEPS;
  for (int i = 0; i < NSTEPS; i++) {
    float sx = bx0 + cw * i;
    int ph = finished && !failed ? NSTEPS : step;
    int is_done = ph > i, now = ph == i && !finished;
    u32 c = now ? C_LAMP : is_done ? C_WHITE : C_FAINT;
    if (now)
      d_glow(sx + 6, 532, 12, 12, argb(C_LAMP, 0.6f));
    d_text(FONT_BODY, sx + (now || is_done ? 20 : 0), 538, steps[i].name, argb(c, 1));
    if (is_done)
      d_ring(sx + 6, 532, 5, argb(C_WHITE, 0.9f));
    char m[64] = "";
    if (now && p_total)
      mx_snprintf(m, sizeof m, "%u of %u", p_done, p_total);
    d_text_fit(FONT_SMALL, FONT_LABEL, sx, 564, cw - 16, m, argb(C_FAINT, 1));
  }
  static const char *const h_run[] = {SYM_SQUARE, "Stop", 0};
  static const char *const h_end[] = {SYM_CROSS, "Back", 0};
  if (!finished)
    hints_draw(h_run);
  else if (failed)
    hints_draw(h_end);
  toast_draw();
  mxgl_end_frame();
  mxgl_frame_done();
}

static u8 stack[64 << 10] MX_ALIGNED(16) MX_IRQ_BSS; /* a thread stack: core */

/* a directory with paks of the game's kind (pak0.pak ..) */
static int has_paks(const char *dir) {
  int n, paks = 0;
  char *l = cv_list(dir, &n);
  for (char *e = l; l && n--; e += strlen(e) + 1) {
    u32 len = (u32)strlen(e);
    paks += len == 8 && (e[0] | 32) == 'p' && (e[1] | 32) == 'a' && (e[2] | 32) == 'k' && e[3] >= '0' && e[3] <= '9' &&
            e[4] == '.' && (e[5] | 32) == 'p' && (e[6] | 32) == 'a' && (e[7] | 32) == 'k';
  }
  free(l);
  return paks;
}

int main(int argc, char **argv) {
  int npos = 0;
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "shot=", 5))
      shot_at = atoi(argv[i] + 5);
    else if (!strncmp(argv[i], "here=", 5))
      here = argv[i] + 5;
    else if (npos++ == 0)
      data = argv[i];
  }
  /* the game's directory, then the mods beside it: directories with paks
     of their own */
  mx_snprintf(units[0].dir, sizeof units[0].dir, "%s", CV_BASE);
  nunits = 1;
  int dn;
  char *dl = cv_list(data, &dn);
  for (char *d = dl; dl && dn-- && nunits < MAX_UNITS; d += strlen(d) + 1) {
    if (d[0] == '.' || strlen(d) >= sizeof units[0].dir || !strcmp(d, CV_BASE) || !strcmp(d, "ps2"))
      continue;
    char sub[160];
    mx_snprintf(sub, sizeof sub, "%s/%s", data, d);
    if (!has_paks(sub))
      continue;
    mx_snprintf(units[nunits++].dir, sizeof units[0].dir, "%s", d);
  }
  free(dl);
  int todo = 0;
  for (int i = 0; i < nunits; i++) {
    unit_use(i);
    stamp_make();
    struct unit *u = &units[i];
    memcpy(u->stamp, stamp_now, sizeof u->stamp);
    u->weight = stamp_weight ? stamp_weight : 1;
    u->todo = shot_at || !stamp_same();
    todo += u->todo;
    mx_printf("ps2conv: %s: %s\n", gamedir, u->todo ? "to be made" : "made already");
  }
  if (!todo)
    return 0;
  /* the title from the game's own game.ini (its directory is where the
     shell starts this; a game.ini without setup=CONVERT.ELF is not this
     game's) */
  mx_snprintf(title, sizeof title, "%s", !strcmp(CV_BASE, "baseq2") ? "Quake II" : !strcmp(CV_BASE, "id1") ? "Quake" : !strcmp(CV_BASE, "data1") ? "Hexen II" : CV_BASE);
  char ip[160];
  mx_snprintf(ip, sizeof ip, "%sgame.ini", here);
  cv_file *f = cv_open(ip, 0);
  if (f) {
    static char buf[2048];
    int n = cv_read(f, buf, sizeof buf - 1);
    cv_close(f);
    buf[n > 0 ? n : 0] = 0;
    char *t = strstr(buf, "title=");
    if (strstr(buf, "setup=CONVERT.ELF") && t && (t == buf || t[-1] == '\n')) {
      t += 6;
      u32 l = 0;
      while (t[l] && t[l] != '\n' && t[l] != '\r' && l + 1 < sizeof title)
        l++;
      memcpy(title, t, l), title[l] = 0;
    }
  }
  cfg_load();
  mxgl_init();
  pad_on = mx_pad_init() >= 0;
  video_apply();
  cover_load();
  cv_progress = progress;
  /* before anything is written: the game's paks not there (a wrong
     directory, or none copied yet), a device that cannot hold it */
  struct mx_dev_info dv;
  unit_use(0);
  stamp_make();
  if (!stamp_weight) {
    /* as the user sees it: the game's directory is PS2MAX/<game>/, so
       game.ini's ../DATA/... is PS2MAX/DATA/... */
    mx_snprintf(fail_msg, sizeof fail_msg, "no PAK files of the game in %s%s/", strncmp(gamedir, "../", 3) ? "" : "PS2MAX/",
                strncmp(gamedir, "../", 3) ? gamedir : gamedir + 3);
    failed = 1, finished = 1;
  } else if (dev_of_cwd(&dv) &&
             ((dv.flags & MX_DEV_READONLY) || dv.kind == MX_DEV_MC || (dv.free && (u32)(dv.free >> 20) < need_mb()))) {
    char note[96];
    dev_note(note, sizeof note);
    mx_snprintf(fail_msg, sizeof fail_msg, "%s", note);
    failed = 1, finished = 1;
  } else
    mx_thread_start(work, 0, stack, sizeof stack, mx_thread_prio(mx_thread_self()) + 1);
  u32 end_at = 0;
  for (;;) {
    /* while it works, the screen about ten times a second (its frames take
       the EE from the converter), ticks counted as frames */
    ticks += finished ? 1 : 6;
    pad_pressed = pad_on ? mx_pad_pressed(0) | mx_pad_pressed(1) : 0;
    toast_step();
    if (!finished && (pad_pressed & MX_PAD_SQUARE))
      cv_cancel = 1;
    draw();
    if (shot_at && ticks / 6 == (u32)shot_at) {
      int r = mxgl_screenshot("host:convert.tga");
      mx_printf("ps2conv: shot %d\n", r);
      return 2; /* at once, as the shell's and the store's shot= */
    }
    if (!finished)
      mx_sleep_us(80000);
    if (finished) {
      if (cv_cancel)
        return 2;
      if (!failed) {
        /* "Ready" a moment, then the game */
        if (!end_at)
          end_at = ticks;
        if (ticks - end_at > 45)
          return 0;
      } else if (pad_pressed & (MX_PAD_CROSS | MX_PAD_CIRCLE))
        return 1;
    }
  }
}
