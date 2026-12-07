/* CONVERT.ELF: the game's data made for the PS2 on the PS2 itself, without a
   screen: the game's setup= (mx-os.md, "Packaging"). MXSHELL starts it beside
   the game in front: its downloader after a download, its queue when Play
   finds the data not made (check); the shell shows the progress. The same file
   in Quake's, Quake 2's and Hexen II's tools/ps2conv: CV_BASE (the game's
   directory: id1, baseq2, data1) and CV_TEX (the textures' step: the game
   has tex.c) come from the Makefile.

     CONVERT.ELF <data dir> [bg=<job>] [check]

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

   Its progress goes to MXSHELL's downloader's port (apps/mxshell/src/dl.h:
   DL_PORT, DL_PROGRESS with <job>, 0 without bg=), each time the bar moves
   half a percent or a step begins; "what" is the step ("Textures", or
   "<mod>: Textures"). When each directory's stamp says the same as its paks
   there now and what it made is there, it ends at once. Status 0: done (or
   nothing to do); 1: failed (why: on the console). With check it
   only looks: 0 when all is made, 3 when something is to be made (the shell
   does not start the game then, it puts the converting in its queue). It may be ended at any
   time (a game started): nothing half made is used, the stamp is written
   last. */
#include <mx/debug.h>
#include <mx/dev.h>
#include <mx/msg.h>
#include <mx/mx.h>
#include <mx/sif.h>
#include <stdlib.h>
#include <string.h>

#include "conv.h"
#include "dl.h"

#ifndef CV_BASE
#error CV_BASE: the game's directory (the Makefile's convert target)
#endif

/* its version: a hash of the sources that decide what it makes (the
   Makefile's CONV_HASH, made at each build), in the stamp */
extern const char cv_hash[];

static char gamedir[128], game[24], outdir[64];
static char stamp_now[1024];
#define MAX_UNITS 9
static struct unit {
  char dir[24];     /* below the data directory */
  u32 weight;       /* its paks' bytes: its share of the bar */
  int todo;         /* its stamp is not the same */
  char stamp[1024]; /* what its stamp is to say */
} units[MAX_UNITS];
static int nunits, unit_at;
static const char *data = ".";
static void unit_use(int i) {
  mx_snprintf(game, sizeof game, "%s", units[i].dir);
  mx_snprintf(gamedir, sizeof gamedir, "%s/%s", data, game);
  mx_snprintf(outdir, sizeof outdir, "ps2/%s", game);
}

/* the steps (the textures first): what each makes, and its share of the
   time (measured on the PS2) */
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

/* ---- the progress, to the downloader ---- */
static int step = -1, port, job;
static u32 p_done, p_total;
static u32 sent_k = ~0u;
static int sent_step = -2, sent_unit = -1;

static u32 overall(void) {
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
  return (u32)(k * 1000);
}

static void report(int force) {
  if (port <= 0)
    return;
  u32 k = step >= NSTEPS ? 1000 : overall();
  if (!force && step == sent_step && unit_at == sent_unit && k < sent_k + 5)
    return;
  sent_k = k, sent_step = step, sent_unit = unit_at;
  struct dl_progress p;
  memset(&p, 0, sizeof p);
  p.op = DL_PROGRESS, p.job = job, p.done = k, p.total = 1000;
  if (step < 0)
    mx_snprintf(p.what, sizeof p.what, "Checking");
  else if (step >= NSTEPS)
    mx_snprintf(p.what, sizeof p.what, "Done");
  else if (unit_at)
    mx_snprintf(p.what, sizeof p.what, "%s: %s", units[unit_at].dir, steps[step].name);
  else
    mx_snprintf(p.what, sizeof p.what, "%s", steps[step].name);
  char r[64];
  mx_msg_send(port, &p, sizeof p, r, sizeof r);
}

static void progress(const char *what, u32 done, u32 total) {
  (void)what;
  p_done = done, p_total = total;
  report(0);
}

/* ---- the device ---- */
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

/* ---- the work ---- */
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
    report(0);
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

static int fail(const char *why) {
  mx_printf("ps2conv: not ready: %s\n", why);
  return 1;
}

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
  int npos = 0, check = 0;
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "bg=", 3))
      job = atoi(argv[i] + 3);
    else if (!strcmp(argv[i], "check"))
      check = 1;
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
    u->todo = !stamp_same();
    todo += u->todo;
    mx_printf("ps2conv: %s: %s\n", gamedir, u->todo ? "to be made" : "made already");
  }
  if (!todo)
    return 0;
  if (check)
    return 3;
  port = mx_port_find(DL_PORT);
  cv_progress = progress;
  report(1);
  /* before anything is written: the game's paks not there (a wrong
     directory, or none copied yet), a device that cannot hold it */
  char msg[200];
  struct mx_dev_info dv;
  unit_use(0);
  stamp_make();
  if (!stamp_weight) {
    /* as the user sees it: the game's directory is PS2MAX/<game>/, so
       game.ini's ../DATA/... is PS2MAX/DATA/... */
    mx_snprintf(msg, sizeof msg, "no PAK files of the game in %s%s/", strncmp(gamedir, "../", 3) ? "" : "PS2MAX/",
                strncmp(gamedir, "../", 3) ? gamedir : gamedir + 3);
    return fail(msg);
  }
  if (dev_of_cwd(&dv) &&
      ((dv.flags & MX_DEV_READONLY) || dv.kind == MX_DEV_MC || (dv.free && (u32)(dv.free >> 20) < need_mb()))) {
    dev_note(msg, sizeof msg);
    return fail(msg);
  }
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
  if (r) {
    char note[96];
    dev_note(note, sizeof note);
    const char *what = step >= 0 ? steps[step].name : "It";
    if (cv_fail[0])
      mx_snprintf(msg, sizeof msg, "%s: %s%s%s%s", what, cv_fail, note[0] ? " (" : "", note, note[0] ? ")" : "");
    else
      mx_snprintf(msg, sizeof msg, "%s could not be made%s%s%s", what, note[0] ? " (" : "", note,
                  note[0] ? ")" : "");
    return fail(msg);
  }
  step = NSTEPS;
  report(1);
  return 0;
}
