/* The sounds as SPU ADPCM: every .wav under sound/ of the game's paks, at
   its own rate, into one file the game maps (ps2/snddma_ps2.c, s_ps2hw 1):
   the SPU2's voices play it as it is, so nothing is encoded when a level
   loads, and its pages are read from the file when first touched and given
   up without a write when memory is short. (Quake 2's tools/ps2conv/snd.c
   is the same.)

   ps2snd.bin (little-endian):

     head (32 bytes): char magic[4] "PSND"; u32 version 1; u32 count;
         u32 off_index; u32 size (of the file); u32 pad[3]
     index: count entries of 96 bytes, sorted by name (bytes, lower case,
         as the game loads it: "sound/world/amb10.wav"):
         char name[64]                  "sound/weapons/rocket1i.wav"
         u32  off, size                 the ADPCM (64-byte aligned): blocks of
                                        16 bytes for 28 samples each, the last
                                        one flagged as the end, as maxsdk's
                                        mx_snd_encode makes them
         u32  rate                      Hz, the wav's own
         u32  samples                   as the game counts them (a cue's loop
                                        length may end it early)
         s32  loopstart                 the cue's first sample, -1: none
         u32  pad[3]

   The wav is read as the game's GetWavinfo reads it (snd_mem.c): PCM
   8 or 16 bits, mono (a stereo one is left out, as the game does), the
   "cue " chunk's loop start and a "LIST" chunk's "mark" length. The
   encoder is Quake III's tools/ps2conv/snd.c's. */
#include "conv.h"

#include <stdlib.h>
#include <string.h>

static const int FILT[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};

/* the block's 14 data bytes for filter f and shift sh: its squared error,
   and the decoder's last two samples */
static int64_t try_block(const int *x, int f, int sh, int h1, int h2, u8 *b, int *o1, int *o2) {
  int f0 = FILT[f][0], f1 = FILT[f][1];
  int step = 1 << (12 - sh), half = step >> 1;
  int s1 = h1, s2 = h2;
  int64_t err = 0;
  memset(b, 0, 14);
  for (int i = 0; i < 28; i++) {
    int pred = (s1 * f0 + s2 * f1 + 32) >> 6;
    int r = x[i] - pred;
    int q = r >= 0 ? (r + half) / step : -((half - r) / step);
    q = q < -8 ? -8 : q > 7 ? 7 : q;
    int d = q * step + pred;
    d = d < -32768 ? -32768 : d > 32767 ? 32767 : d;
    int e = x[i] - d;
    err += (int64_t)e * e;
    s2 = s1, s1 = d;
    b[i >> 1] |= (u8)((q & 15) << (i & 1 ? 4 : 0));
  }
  *o1 = s1, *o2 = s2;
  return err;
}

/* 16-bit mono samples as SPU ADPCM, played once: ((n + 27) / 28) * 16 bytes */
static void encode(const int *pcm, u32 n, u8 *out) {
  u32 blocks = (n + 27) / 28;
  int h1 = 0, h2 = 0;
  for (u32 k = 0; k < blocks; k++) {
    int x[28];
    for (int i = 0; i < 28; i++)
      x[i] = k * 28 + i < n ? pcm[k * 28 + i] : 0;
    int64_t best = -1;
    u8 head = 0, bb[14];
    int b1 = 0, b2 = 0;
    for (int f = 0; f < 5; f++) {
      int f0 = FILT[f][0], f1 = FILT[f][1];
      /* the shift for the largest residual, predicted from the source */
      int p1 = h1, p2 = h2, m = 0;
      for (int i = 0; i < 28; i++) {
        int r = x[i] - ((p1 * f0 + p2 * f1 + 32) >> 6);
        if (r < 0)
          r = -r;
        if (r > m)
          m = r;
        p2 = p1, p1 = x[i];
      }
      int sh = 12;
      while (sh > 0 && (7 << (12 - sh)) < m)
        sh--;
      for (int s = sh; s >= sh - 1 && s >= 0; s--) {
        u8 b[14];
        int t1, t2;
        int64_t err = try_block(x, f, s, h1, h2, b, &t1, &t2);
        if (best < 0 || err < best) {
          best = err, head = (u8)(f << 4 | s), b1 = t1, b2 = t2;
          memcpy(bb, b, 14);
        }
      }
    }
    h1 = b1, h2 = b2;
    out[k * 16] = head;
    out[k * 16 + 1] = 0;
    memcpy(out + k * 16 + 2, bb, 14);
  }
  out[(blocks - 1) * 16 + 1] |= 1; /* the end: the voice is released */
}

static u32 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void put32(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }

/* GetWavinfo's chunk search: the first chunk named name from p on (the
   next one, after a chunk of that name, for "LIST") */
static const u8 *find_chunk(const u8 *p, const u8 *end, const char *name) {
  while (p + 8 <= end) {
    u32 len = rd32(p + 4);
    if (!memcmp(p, name, 4))
      return p;
    if (len > (u32)(end - p))
      return 0;
    p += 8 + ((len + 1) & ~1u);
  }
  return 0;
}

struct wav {
  u32 rate, width, samples;
  int loopstart;
  const u8 *data;
};
static int wav_info(const u8 *d, u32 len, struct wav *w) {
  const u8 *end = d + len;
  if (len < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4))
    return -1;
  const u8 *body = d + 12;
  const u8 *fmt = find_chunk(body, end, "fmt ");
  if (!fmt || fmt + 24 > end || rd16(fmt + 8) != 1)
    return -1;
  u32 channels = rd16(fmt + 10);
  w->rate = rd32(fmt + 12);
  w->width = rd16(fmt + 22) / 8;
  if (channels != 1 || (w->width != 1 && w->width != 2) || !w->rate)
    return -1;
  w->samples = 0;
  w->loopstart = -1;
  const u8 *cue = find_chunk(body, end, "cue ");
  if (cue && cue + 8 + 28 <= end) {
    w->loopstart = (int)rd32(cue + 8 + 24);
    /* a LIST chunk after it with a cue length marker ("mark") */
    const u8 *list = find_chunk(cue + 8 + ((rd32(cue + 4) + 1) & ~1u), end, "LIST");
    if (list && list + 36 <= end && !memcmp(list + 28, "mark", 4))
      w->samples = (u32)w->loopstart + rd32(list + 24);
  }
  const u8 *data = find_chunk(body, end, "data");
  if (!data)
    return -1;
  u32 bytes = rd32(data + 4);
  if (bytes > (u32)(end - data - 8))
    bytes = (u32)(end - data - 8);
  u32 samples = bytes / w->width;
  if (!w->samples || w->samples > samples)
    w->samples = samples;
  w->data = data + 8;
  return w->samples ? 0 : -1;
}

struct item {
  char name[64];
  u32 off, size, rate, samples;
  s32 loopstart;
};

int cv_snd(const char *out, const char *gamedir) {
  pak_set *s = pak_open(gamedir);
  if (!s)
    return -1;
  int total = 0;
  for (int i = 0; i < pak_count(s); i++) {
    const char *nm = pak_name(s, i);
    u32 l = (u32)strlen(nm);
    total += !strncmp(nm, "sound/", 6) && l > 4 && l < 64 && !strcmp(nm + l - 4, ".wav");
  }
  struct item *it = calloc((size_t)(total ? total : 1), sizeof *it);
  cv_file *o = it ? cv_open(out, 1) : 0;
  if (!o) {
    free(it);
    pak_close(s);
    return -1;
  }
  u32 index_off = 32, at = (index_off + (u32)total * 96 + 63) & ~63u;
  u8 zero[64] = {0};
  int r = cv_seek(o, at) ? -1 : 0, done = 0, made = 0;
  u32 src = 0;
  for (int i = 0; i < pak_count(s) && !r; i++) {
    const char *nm = pak_name(s, i);
    u32 l = (u32)strlen(nm);
    if (strncmp(nm, "sound/", 6) || l <= 4 || l >= 64 || strcmp(nm + l - 4, ".wav"))
      continue;
    if (cv_cancel) {
      r = -1;
      break;
    }
    cv_progress("sounds", (u32)done++, (u32)total);
    u32 n;
    u8 *d = pak_read(s, i, &n);
    struct wav w;
    if (!d || wav_info(d, n, &w)) {
      cv_log("left out (not mono PCM): %s", nm);
      free(d);
      continue;
    }
    int *pcm = malloc(w.samples * sizeof *pcm);
    u32 blocks = (w.samples + 27) / 28, size = blocks * 16;
    u8 *a = malloc(size);
    if (!pcm || !a) {
      free(pcm), free(a), free(d);
      r = -1;
      break;
    }
    for (u32 k = 0; k < w.samples; k++)
      pcm[k] = w.width == 2 ? (int)(s16)rd16(w.data + 2 * k) : ((int)w.data[k] - 128) << 8;
    encode(pcm, w.samples, a);
    struct item *e = &it[made++];
    memcpy(e->name, nm, l + 1);
    e->off = at, e->size = size, e->rate = w.rate, e->samples = w.samples, e->loopstart = w.loopstart;
    r = cv_write(o, a, size);
    u32 pad = ((size + 63) & ~63u) - size;
    if (!r && pad)
      r = cv_write(o, zero, pad);
    at += size + pad;
    src += n;
    free(pcm), free(a), free(d);
  }
  cv_progress("sounds", (u32)total, (u32)total);
  /* the index (pak_name is sorted: so are the entries) and the head, last */
  if (!r) {
    u8 h[32] = {0};
    memcpy(h, "PSND", 4);
    put32(h + 4, 1), put32(h + 8, (u32)made), put32(h + 12, index_off), put32(h + 16, at);
    r = cv_seek(o, 0) || cv_write(o, h, 32) ? -1 : 0;
    for (int k = 0; k < made && !r; k++) {
      u8 b[96] = {0};
      memcpy(b, it[k].name, 64);
      put32(b + 64, it[k].off), put32(b + 68, it[k].size), put32(b + 72, it[k].rate);
      put32(b + 76, it[k].samples), put32(b + 80, (u32)it[k].loopstart);
      r = cv_write(o, b, 96);
    }
  }
  cv_close(o);
  pak_close(s);
  free(it);
  if (r)
    cv_remove(out);
  else
    cv_log("%d sounds: %u KB of .wav, %u KB of ADPCM", made, src / 1024, at / 1024);
  return r;
}
