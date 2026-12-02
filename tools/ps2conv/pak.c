/* Quake's paks (as Quake 2's, qcommon/files.c: pak0.pak .. pak9.pak of a game
   directory, "PACK", the directory's offset and length, entries of 64
   bytes: a name of 56, the file's offset and length; little-endian). */
#include "conv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PAKS 10

struct entry {
  char name[56];
  int pak;
  u32 off, len;
};
struct pak_set {
  cv_file *f[MAX_PAKS];
  char name[MAX_PAKS][16];
  u32 size[MAX_PAKS];
  int npaks;
  struct entry *e;
  int n;
};

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int by_name(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  int c = strcmp(x->name, y->name);
  return c ? c : x->pak - y->pak;
}

pak_set *pak_open(const char *dir) {
  pak_set *s = calloc(1, sizeof *s);
  if (!s)
    return 0;
  u32 cap = 0;
  for (int p = 0; p < MAX_PAKS; p++) {
    char path[256];
    snprintf(path, sizeof path, "%s/pak%d.pak", dir, p);
    cv_file *f = cv_open(path, 0);
    if (!f)
      continue;
    u8 h[12];
    if (cv_read(f, h, 12) != 12 || memcmp(h, "PACK", 4)) {
      cv_close(f);
      continue;
    }
    u32 dirofs = rd32(h + 4), dirlen = rd32(h + 8), count = dirlen / 64;
    u8 *d = malloc(dirlen ? dirlen : 1);
    if (!d || cv_seek(f, dirofs) || cv_read(f, d, dirlen) != (int)dirlen) {
      free(d);
      cv_close(f);
      continue;
    }
    int k = s->npaks++;
    s->f[k] = f;
    snprintf(s->name[k], sizeof s->name[k], "pak%d.pak", p);
    s->size[k] = cv_size(f);
    if (s->n + count > cap) {
      cap = (s->n + count) * 2;
      struct entry *m = realloc(s->e, cap * sizeof *m);
      if (!m) {
        free(d);
        pak_close(s);
        return 0;
      }
      s->e = m;
    }
    for (u32 i = 0; i < count; i++) {
      struct entry *e = &s->e[s->n++];
      memcpy(e->name, d + 64 * i, 56);
      e->name[55] = 0;
      for (char *c = e->name; *c; c++)
        if (*c >= 'A' && *c <= 'Z')
          *c += 'a' - 'A';
      e->pak = k, e->off = rd32(d + 64 * i + 56), e->len = rd32(d + 64 * i + 60);
    }
    free(d);
  }
  if (!s->npaks) {
    cv_log("no pak0.pak .. pak9.pak in %s", dir);
    pak_close(s);
    return 0;
  }
  /* sorted, a name once: the last pak's (as the file system, which looks
     at the paks from the last one) */
  qsort(s->e, (size_t)s->n, sizeof *s->e, by_name);
  int w = 0;
  for (int i = 0; i < s->n; i++) {
    if (w && !strcmp(s->e[w - 1].name, s->e[i].name))
      s->e[w - 1] = s->e[i];
    else
      s->e[w++] = s->e[i];
  }
  s->n = w;
  return s;
}

void pak_close(pak_set *s) {
  if (!s)
    return;
  for (int k = 0; k < s->npaks; k++)
    cv_close(s->f[k]);
  free(s->e);
  free(s);
}

int pak_count(const pak_set *s) { return s->n; }
const char *pak_name(const pak_set *s, int i) { return s->e[i].name; }

u8 *pak_read(pak_set *s, int i, u32 *n) {
  const struct entry *e = &s->e[i];
  u8 *b = malloc(e->len + 1);
  if (!b)
    return 0;
  if (cv_seek(s->f[e->pak], e->off) || cv_read(s->f[e->pak], b, e->len) != (int)e->len) {
    free(b);
    return 0;
  }
  b[e->len] = 0;
  *n = e->len;
  return b;
}

int pak_list(const pak_set *s, char *out, u32 room) {
  u32 at = 0;
  for (int k = 0; k < s->npaks; k++) {
    int l = snprintf(out + at, room - at, "%s %u\n", s->name[k], s->size[k]);
    if (l < 0 || (u32)l >= room - at)
      return -1;
    at += (u32)l;
  }
  return 0;
}

u32 pak_bytes(const pak_set *s) {
  u32 n = 0;
  for (int k = 0; k < s->npaks; k++)
    n += s->size[k];
  return n;
}
