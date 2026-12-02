/* Hexen II's images as the GS's paletted textures, made before: every image
   of the paks the game gives GL_LoadTexture (engine/h2shared/gl_draw.c) that
   libgl keeps as the game's palette's indices, into one file the game maps
   (gl_draw.c's GL_LoadTexture takes a texture from it before it uploads
   one): nothing is converted, scaled or mipmapped when a level loads, and
   the pages are read from the file when first touched and given up without
   a write when memory is short. Built as Quake's tex.c, with Hexen II's ways
   of making a texture and libgl's of keeping it.

   Found by its contents: the game names the pictures "" and the maps' walls
   alike in every map, so a texture's key is a hash (FNV-1a, 64 bits) of
   what GL_LoadTexture is given: its width and height (16 bits each), its
   flags that change the texels (TEX_MIPMAP, TEX_ALPHA, TEX_HOLEY: 8 bits
   each), whether its caller draws a part of a larger texture (gl_draw.c's
   ps2_pic_pad, 8 bits) and its w x h indices. The images are the ones the
   game loads so:
     - a map's walls (the maps' .bsp, the textures lump; not the sky,
       R_InitSky): TEX_MIPMAP;
     - a model's skins (models/, .mdl, versions 6 and 50), after
       Mod_FloodFillSkin of its first skin (done before each skin's load,
       to the first one: so here too): TEX_MIPMAP, TEX_HOLEY with the
       model's EF_HOLEY (EF_TRANSPARENT and EF_SPECIAL_TRANS: left out, the
       game makes those);
     - a sprite's frames (models/, .spr): TEX_MIPMAP | TEX_ALPHA;
     - the pictures of gfx/ (Draw_CachePic) and gfx.wad (Draw_PicFromWad):
       TEX_ALPHA, drawn as a part; gfx/menu/conchars.lmp (the charset) and
       gfx.wad's tinyfont, 0 made 255: TEX_ALPHA; gfx/menu/bigfont2.lmp, 0
       made 255: TEX_ALPHA, a part; gfx/menu/conback.lmp: opaque, a part.

   Each texture is made as the game and libgl make it, so that it is the
   same texture:
     - GL_Upload8: the indices as RGBA (d_8to24table: 255 has alpha 0); with
       TEX_ALPHA or TEX_HOLEY a transparent texel (255) takes the colour of a
       neighbour (above, below, left, right; else 0), alpha 0; TEX_HOLEY's 0
       has alpha 0; TEX_ALPHA without a transparent texel is dropped (and
       TEX_HOLEY sets it);
     - GL_Upload32 (the PS2's): the sides the next powers of two; a part
       (above) at the top left of that, its last column and row repeated; a
       2D texture of powers of two up to 256 as it is; else at most 256
       (gl_max_size) by GL_ResampleTexture (the mean of four texels), a
       sprite's frame by its nearest texels;
     - libgl (src/gl/teximage.c): kept as the shared palette's indices when
       every texel that is not transparent has a colour of the palette and
       every alpha is 0 or 255 (else it makes it 16 or 32 bits: left out
       here, the game makes it as before); a texel with alpha under 128 is
       entry 255 (the transparent one), another the first entry of its
       colour (but 255); its levels down to 8 texels a side (all textures:
       mx_tex_max_levels), each the rounded mean of 2 x 2 RGBA of the one
       above, the entry of that colour or the nearest of its 15 bits (the
       weights 3, 4, 2; not 255).
   Left out (the game loads them as before): the textures with a side under
   8 (libgl scales those up).

   ps2tex.bin (little-endian): Quake's tex.c's format (version 1):

     head (32 bytes): char magic[4] "PTEX"; u32 version 1; u32 count;
         u32 off_index; u32 size (of the file); u32 pad[3]
     each texture: its levels, 64-byte aligned, from offset 64
     index (at off_index): count entries of 128 bytes, sorted by key:
         char name[64]                  where it is from, for its log
         u32  off_clut                  0 (the game's palette)
         u32  off_level[7]              the levels, each as long as
                                        maxsdk's mx_tex_level_bytes says
         u16  w, h                      level 0's texels (powers of two, 8 or
                                        more)
         u16  pic_w, pic_h              the image's own size
         u8   levels                    w x h down, at most 7
         u8   flags                     1: alpha (libgl's: some texel's alpha
                                        is 0); 2: the game's palette (always);
                                        16: a part at the top left of a larger
                                        texture; 32: TEX_ALPHA after
                                        GL_Upload8 (the game's flags)
         u8   type                      0 wall, 1 skin, 2 sprite, 3 picture
         u8   pad
         u16  colours                   256
         u16  pad
         u64  key                       the hash of what the game gives
         u64  pad */
#include "conv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { IT_WALL, IT_SKIN, IT_SPRITE, IT_PIC };
#define MAX_LEVELS 7
#define MAX_SIZE 256 /* gl_max_size */
#define F_ALPHA 1
#define F_SHARED 2
#define F_PADDED 16
#define F_TEXALPHA 32

/* the game's flags (engine/h2shared/glquake.h) */
#define TEX_MIPMAP (1 << 1)
#define TEX_ALPHA (1 << 2)
#define TEX_HOLEY (1 << 14)
/* mdl flags (model.h) */
#define EF_TRANSPARENT (1 << 12)
#define EF_HOLEY (1 << 14)
#define EF_SPECIAL_TRANS (1 << 15)

static u32 d8to24[256];     /* d_8to24table: R | G << 8 | B << 16 | A << 24, 255 has alpha 0 */
static u32 pal_key[1024];   /* exact RGB -> entry, as libgl's (open addressing, key RGB + 1) */
static u8 pal_idx[1024];
static u8 pal_near[32768];  /* libgl's pal_nearest table */

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void put16(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8); }
static void put32(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }

/* the key: as gl_draw.c's PS2_TexKey */
static u64 tex_key(int w, int h, int flags, int pad, const u8 *d) {
  u64 k = 0xcbf29ce484222325ull;
  u8 head[8] = {(u8)w, (u8)(w >> 8), (u8)h, (u8)(h >> 8), (u8)!!(flags & TEX_MIPMAP), (u8)!!(flags & TEX_ALPHA),
                (u8)!!(flags & TEX_HOLEY), (u8)!!pad};
  for (int i = 0; i < 8; i++)
    k = (k ^ head[i]) * 0x100000001b3ull;
  for (u32 i = 0, n = (u32)w * (u32)h; i < n; i++)
    k = (k ^ d[i]) * 0x100000001b3ull;
  return k;
}

/* ---- libgl's palette (vram.c: pal_find, pal_nearest) ---- */

/* the first entry of an RGB colour, but the transparent one (255); -1: none */
static int pal_find(u32 rgb) {
  u32 h = (rgb * 2654435761u) >> 22;
  for (u32 i = 0; i < 1024; i++, h = (h + 1) & 1023) {
    if (pal_key[h] == rgb + 1)
      return pal_idx[h];
    if (!pal_key[h])
      return -1;
  }
  return -1;
}

/* mxgl_Palette's table: each colour's first entry, 255 left out */
static void pal_find_make(void) {
  memset(pal_key, 0, sizeof pal_key);
  for (int i = 0; i < 255; i++) {
    u32 key = d8to24[i] & 0xffffff;
    if (pal_find(key) >= 0)
      continue;
    u32 h = (key * 2654435761u) >> 22;
    while (pal_key[h])
      h = (h + 1) & 1023;
    pal_key[h] = key + 1;
    pal_idx[h] = (u8)i;
  }
}

static void pal_near_make(void) {
  for (u32 k = 0; k < 32768; k++) {
    int r = (int)((k & 31) << 3 | 4), g = (int)((k >> 5 & 31) << 3 | 4), b = (int)((k >> 10) << 3 | 4);
    u32 best = ~0u;
    u8 bi = 0;
    for (int i = 0; i < 256; i++) {
      if (i == 255)
        continue;
      int dr = r - (int)(d8to24[i] & 255), dg = g - (int)(d8to24[i] >> 8 & 255), db = b - (int)(d8to24[i] >> 16 & 255);
      u32 d = (u32)(dr * dr * 3 + dg * dg * 4 + db * db * 2);
      if (d < best)
        best = d, bi = (u8)i;
    }
    pal_near[k] = bi;
  }
}

/* libgl's convert for a texture of the palette: a texel's entry */
static u8 to_index(const u8 *s) {
  if (s[3] < 128)
    return 255;
  int e = pal_find((u32)s[0] | (u32)s[1] << 8 | (u32)s[2] << 16);
  return e >= 0 ? (u8)e : pal_near[s[0] >> 3 | (s[1] >> 3) << 5 | (s[2] >> 3) << 10];
}

/* ---- the game's steps ---- */

/* Mod_FloodFillSkin: the background (the first texel's colour, from the
   corner) filled with its neighbours' colours; the opaque black it looks
   for is d_8to24table's entry equal to 255 (none: colour 0) */
static void flood_fill_skin(u8 *skin, int w, int h) {
  enum { FIFO = 0x1000 };
  u8 fill = skin[0];
  int filled = 0;
  for (int i = 0; i < 256; i++)
    if (d8to24[i] == 255) {
      filled = i;
      break;
    }
  if (fill == filled || fill == 255)
    return;
  static short fx[FIFO], fy[FIFO];
  int in = 0, out = 0;
  fx[in] = 0, fy[in] = 0, in = (in + 1) & (FIFO - 1);
  while (out != in) {
    int x = fx[out], y = fy[out], fdc = filled;
    u8 *pos = &skin[x + w * y];
    out = (out + 1) & (FIFO - 1);
#define STEP(off, dx, dy)                                                                                              \
  do {                                                                                                                 \
    if (pos[off] == fill) {                                                                                            \
      pos[off] = 255;                                                                                                  \
      fx[in] = (short)(x + (dx)), fy[in] = (short)(y + (dy));                                                          \
      in = (in + 1) & (FIFO - 1);                                                                                      \
    } else if (pos[off] != 255)                                                                                        \
      fdc = pos[off];                                                                                                  \
  } while (0)
    if (x > 0)
      STEP(-1, -1, 0);
    if (x < w - 1)
      STEP(1, 1, 0);
    if (y > 0)
      STEP(-w, 0, -1);
    if (y < h - 1)
      STEP(w, 0, 1);
#undef STEP
    skin[x + w * y] = (u8)fdc;
  }
}

/* GL_Upload8: the indices as RGBA (u32: R | G << 8 | B << 16 | A << 24);
   the flags after it (TEX_ALPHA dropped or set) */
static int upload8(const u8 *data, int w, int h, int flags, u32 *trans) {
  int s = w * h;
  if (flags & (TEX_ALPHA | TEX_HOLEY)) {
    int noalpha = !(flags & TEX_HOLEY);
    for (int i = 0; i < s; i++) {
      int p = data[i];
      trans[i] = d8to24[p];
      if (p == 255) {
        noalpha = 0;
        if (i > w && data[i - w] != 255)
          p = data[i - w];
        else if (i < s - w && data[i + w] != 255)
          p = data[i + w];
        else if (i > 0 && data[i - 1] != 255)
          p = data[i - 1];
        else if (i < s - 1 && data[i + 1] != 255)
          p = data[i + 1];
        else
          p = 0;
        trans[i] = (trans[i] & 0xff000000u) | (d8to24[p] & 0xffffff);
      }
      if ((flags & TEX_HOLEY) && data[i] == 0)
        trans[i] &= 0xffffff;
    }
    if (noalpha)
      flags &= ~TEX_ALPHA;
    if (flags & TEX_HOLEY)
      flags |= TEX_ALPHA;
  } else
    for (int i = 0; i < s; i++)
      trans[i] = d8to24[data[i]];
  return flags;
}

/* GL_ResampleTexture: each texel the mean of four (rows at a quarter and
   three quarters, the same columns), each channel's sum >> 2 */
static void resample(const u32 *in, int iw, int ih, u32 *out, int ow, int oh) {
  u32 fracstep = (u32)iw * 0x10000 / (u32)ow, frac;
  static u32 p1[1024], p2[1024];
  frac = fracstep >> 2;
  for (int i = 0; i < ow; i++)
    p1[i] = frac >> 16, frac += fracstep;
  frac = 3 * (fracstep >> 2);
  for (int i = 0; i < ow; i++)
    p2[i] = frac >> 16, frac += fracstep;
  for (int i = 0; i < oh; i++, out += ow) {
    /* (int)((i+0.25)*inheight/outheight): exact in float and double */
    const u32 *r1 = in + iw * (int)((i + 0.25) * ih / oh), *r2 = in + iw * (int)((i + 0.75) * ih / oh);
    for (int j = 0; j < ow; j++) {
      const u8 *a = (const u8 *)&r1[p1[j]], *b = (const u8 *)&r1[p2[j]], *c = (const u8 *)&r2[p1[j]],
               *d = (const u8 *)&r2[p2[j]];
      u8 *o = (u8 *)&out[j];
      for (int k = 0; k < 4; k++)
        o[k] = (u8)((a[k] + b[k] + c[k] + d[k]) >> 2);
    }
  }
}

/* ---- one texture ---- */

struct made {
  u8 levels, flags, type;
  u16 w, h, pic_w, pic_h;
  u8 *level[MAX_LEVELS];
  u32 level_bytes[MAX_LEVELS];
};

static void made_free(struct made *m) {
  for (int l = 0; l < MAX_LEVELS; l++)
    free(m->level[l]), m->level[l] = 0;
}

/* mx_tex_max_levels(lw, lh, 8) */
static int max_levels(int lw, int lh) {
  int s = lw < lh ? lw : lh, n = s > 3 ? s - 3 + 1 : 1;
  return n > MAX_LEVELS ? MAX_LEVELS : n;
}

static int ilog2(int v) {
  int l = 0;
  while ((1 << l) < v)
    l++;
  return l;
}

/* the texture GL_LoadTexture makes of w x h indices with flags (pad: its
   caller draws a part); 0, or -1 when libgl would not keep it as the
   palette's indices or it is not made here */
static int make(struct made *m, int type, const u8 *idx, int w, int h, int flags, int pad) {
  memset(m, 0, sizeof *m);
  m->type = (u8)type, m->pic_w = (u16)w, m->pic_h = (u16)h;
  u32 *trans = malloc((size_t)w * h * 4);
  if (!trans)
    return -1;
  flags = upload8(idx, w, h, flags, trans);
  /* GL_Upload32's size */
  int sw = 1, sh = 1;
  while (sw < w)
    sw <<= 1;
  while (sh < h)
    sh <<= 1;
  int padded = pad && !(flags & TEX_MIPMAP) && (sw != w || sh != h) && sw <= 1024 && sh <= 512;
  if (!padded && !(!(flags & TEX_MIPMAP) && sw == w && sh == h && sw <= 256 && sh <= 256))
    sw = sw > MAX_SIZE ? MAX_SIZE : sw, sh = sh > MAX_SIZE ? MAX_SIZE : sh;
  if (sw < 8 || sh < 8) {
    free(trans);
    return -1;
  }
  u32 n0 = (u32)sw * sh;
  u32 *rgba = malloc((size_t)n0 * 4);
  if (!rgba) {
    free(trans);
    return -1;
  }
  if (padded) {
    for (int y = 0; y < sh; y++)
      for (int x = 0; x < sw; x++)
        rgba[y * sw + x] = trans[(y < h ? y : h - 1) * w + (x < w ? x : w - 1)];
  } else if (sw == w && sh == h) {
    memcpy(rgba, trans, (size_t)n0 * 4);
  } else if ((flags & (TEX_MIPMAP | TEX_ALPHA | TEX_HOLEY)) == (TEX_MIPMAP | TEX_ALPHA)) {
    /* a sprite's frame: its nearest texels (the PS2's) */
    for (int y = 0; y < sh; y++)
      for (int x = 0; x < sw; x++)
        rgba[y * sw + x] = trans[w * ((y * h) / sh) + (x * w) / sw];
  } else
    resample(trans, w, h, rgba, sw, sh);
  free(trans);
  /* libgl: the samples' format (3 when TEX_ALPHA is not set: its alpha is
     not looked at), the palette's indices or not */
  int alpha = 0, alpha8 = 0;
  if (flags & TEX_ALPHA)
    for (u32 i = 0; i < n0; i++) {
      u32 a = rgba[i] >> 24;
      if (a != 255) {
        alpha = 1;
        if (a)
          alpha8 = 1;
      }
    }
  int ok = !alpha8;
  for (u32 i = 0; i < n0 && ok; i++)
    if ((rgba[i] >> 24) && pal_find(rgba[i] & 0xffffff) < 0)
      ok = 0;
  if (!ok) {
    free(rgba);
    return -1;
  }
  m->flags = (u8)(F_SHARED | (alpha ? F_ALPHA : 0) | (padded ? F_PADDED : 0) | (flags & TEX_ALPHA ? F_TEXALPHA : 0));
  m->w = (u16)sw, m->h = (u16)sh;
  int nlev = max_levels(ilog2(sw), ilog2(sh));
  m->levels = (u8)nlev;
  /* level 0, then each level the rounded mean of 2 x 2 RGBA of the one above */
  u8 *up = (u8 *)rgba, *dn = 0;
  int lw = sw, lh = sh;
  for (int l = 0; l < nlev; l++) {
    if (l) {
      int nw = lw >> 1, nh = lh >> 1;
      dn = malloc((size_t)nw * nh * 4);
      for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++)
          for (int k = 0; k < 4; k++) {
            const u8 *p = up + ((2 * y) * lw + 2 * x) * 4 + k;
            dn[(y * nw + x) * 4 + k] = (u8)((p[0] + p[4] + p[lw * 4] + p[lw * 4 + 4] + 2) >> 2);
          }
      if (up != (u8 *)rgba)
        free(up);
      up = dn, lw = nw, lh = nh;
    }
    /* as long as maxsdk's mx_tex_level_bytes (64-byte multiples) */
    u32 k = (u32)lw * lh, bytes = (k + 63) & ~63u;
    u8 *o = calloc(1, bytes);
    for (u32 i = 0; i < k; i++)
      o[i] = to_index(up + 4 * i);
    m->level[l] = o, m->level_bytes[l] = bytes;
  }
  if (up != (u8 *)rgba)
    free(up);
  free(rgba);
  return 0;
}

/* ---- the file being written ---- */

static struct {
  cv_file *o;
  u8 *index;    /* made entries */
  u32 n, room;  /* entries made, room */
  u64 *seen;    /* the keys made, an open table (0: free) */
  u32 seen_mask;
  u32 at;       /* where the next texture goes */
  u32 kinds[4], left_out, src;
  int r;
} w;

static int seen_add(u64 key) {
  if (!key)
    key = 1;
  u32 h = (u32)(key ^ key >> 32) & w.seen_mask;
  while (w.seen[h]) {
    if (w.seen[h] == key)
      return 0;
    h = (h + 1) & w.seen_mask;
  }
  w.seen[h] = key;
  return 1;
}

/* one image the game loads so: made and written, unless made before */
static void add(const char *from, const char *name, int type, const u8 *idx, int iw, int ih, int flags, int pad) {
  if (w.r || iw <= 0 || ih <= 0 || iw > 1024 || ih > 1024)
    return;
  u64 key = tex_key(iw, ih, flags, pad, idx);
  if (!seen_add(key))
    return;
  static struct made m;
  if (make(&m, type, idx, iw, ih, flags, pad)) {
    w.left_out++;
    return;
  }
  if (w.n == w.room) {
    u32 room = w.room ? 2 * w.room : 1024;
    u8 *x = realloc(w.index, (size_t)room * 128);
    if (!x) {
      w.r = -1;
      made_free(&m);
      return;
    }
    memset(x + (size_t)w.room * 128, 0, (size_t)(room - w.room) * 128);
    w.index = x, w.room = room;
  }
  u8 *x = w.index + 128 * w.n++;
  snprintf((char *)x, 64, "%s%s%s", from, name[0] ? " " : "", name);
  for (int l = 0; l < m.levels && !w.r; l++) {
    put32(x + 68 + 4 * l, w.at);
    w.r = cv_write(w.o, m.level[l], m.level_bytes[l]);
    w.at += m.level_bytes[l];
  }
  put16(x + 96, m.w), put16(x + 98, m.h), put16(x + 100, m.pic_w), put16(x + 102, m.pic_h);
  x[104] = m.levels, x[105] = m.flags, x[106] = m.type;
  put16(x + 108, 256);
  put32(x + 112, (u32)key), put32(x + 116, (u32)(key >> 32));
  w.kinds[m.type]++;
  made_free(&m);
}

static int cmp_key(const void *a, const void *b) {
  const u8 *p = a, *q = b;
  u64 x = rd32(p + 112) | (u64)rd32(p + 116) << 32, y = rd32(q + 112) | (u64)rd32(q + 116) << 32;
  return x < y ? -1 : x > y;
}

/* ---- the game's files ---- */

/* Mod_LoadTextures: the walls of the textures lump (BSP version 29) */
static void from_bsp(const char *nm, const u8 *d, u32 n) {
  if (n < 4 + 15 * 8 || rd32(d) != 29)
    return;
  u32 lo = rd32(d + 4 + 2 * 8), ll = rd32(d + 4 + 2 * 8 + 4);
  if (!ll || lo > n || ll > n - lo || ll < 4)
    return;
  const u8 *m = d + lo;
  u32 count = rd32(m);
  if (count > (ll - 4) / 4)
    return;
  for (u32 i = 0; i < count; i++) {
    u32 ofs = rd32(m + 4 + 4 * i);
    if (ofs == 0xffffffffu || ofs > ll || ll - ofs < 40)
      continue;
    const u8 *mt = m + ofs;
    char name[17];
    memcpy(name, mt, 16), name[16] = 0;
    u32 tw = rd32(mt + 16), th = rd32(mt + 20);
    if (!strncmp(name, "sky", 3) || !tw || !th || (tw & 15) || (th & 15) || tw > 1024 || th > 1024 ||
        (u64)tw * th / 64 * 85 > ll - ofs - 40)
      continue;
    add(nm, name, IT_WALL, mt + 40, (int)tw, (int)th, TEX_MIPMAP, 0);
  }
}

/* Mod_LoadAllSkins (the buffer is the game's: its flood fill changes it) */
static void from_mdl(const char *nm, u8 *d, u32 n) {
  u32 head;
  if (n >= 84 && !memcmp(d, "IDPO", 4) && rd32(d + 4) == 6)
    head = 84;
  else if (n >= 88 && (!memcmp(d, "RAPO", 4) || !memcmp(d, "IDPO", 4)) && rd32(d + 4) == 50)
    head = 88;
  else
    return;
  int numskins = (int)rd32(d + 48), sw = (int)rd32(d + 52), sh = (int)rd32(d + 56);
  u32 mflags = rd32(d + 76);
  if (numskins < 1 || numskins > 32 || sw <= 0 || sh <= 0 || sh > 1024 || sw > 1024)
    return;
  if (mflags & (EF_TRANSPARENT | EF_SPECIAL_TRANS)) /* not kept as indices */
    return;
  int flags = TEX_MIPMAP | (mflags & EF_HOLEY ? TEX_HOLEY : 0);
  u32 s = (u32)sw * (u32)sh;
  u8 *skin = d + head + 4, *end = d + n, *p = d + head;
  if (skin + s > end)
    return;
  for (int i = 0; i < numskins; i++) {
    if (p + 4 > end)
      return;
    if (rd32(p) == 0) { /* ALIAS_SKIN_SINGLE */
      if (p + 4 + s > end)
        return;
      flood_fill_skin(skin, sw, sh);
      add(nm, "", IT_SKIN, p + 4, sw, sh, flags, 0);
      p += 4 + s;
    } else {
      if (p + 8 > end)
        return;
      u32 g = rd32(p + 4);
      if (g < 1 || g > 64)
        return;
      p += 8 + 4 * g;
      for (u32 j = 0; j < g; j++) {
        if (p + s > end)
          return;
        flood_fill_skin(skin, sw, sh);
        add(nm, "", IT_SKIN, p, sw, sh, flags, 0);
        p += s;
      }
    }
  }
}

/* Mod_LoadSpriteModel: its frames, single or in groups */
static void from_spr(const char *nm, const u8 *d, u32 n) {
  if (n < 36 || memcmp(d, "IDSP", 4) || rd32(d + 4) != 1)
    return;
  u32 frames = rd32(d + 24);
  const u8 *p = d + 36, *end = d + n;
  for (u32 i = 0; i < frames && i < 1024; i++) {
    if (p + 4 > end)
      return;
    u32 g = 1, type = rd32(p);
    p += 4;
    if (type) {
      if (p + 4 > end)
        return;
      g = rd32(p);
      if (g < 1 || g > 1024)
        return;
      p += 4 + 4 * g;
    }
    for (u32 j = 0; j < g; j++) {
      if (p + 16 > end)
        return;
      int fw = (int)rd32(p + 8), fh = (int)rd32(p + 12);
      if (fw <= 0 || fh <= 0 || fw > 1024 || fh > 1024 || (u64)fw * fh > (u64)(end - p - 16))
        return;
      add(nm, "", IT_SPRITE, p + 16, fw, fh, TEX_MIPMAP | TEX_ALPHA, 0);
      p += 16 + (u32)fw * (u32)fh;
    }
  }
}

/* a picture (qpic_t: width, height, the indices) as GL_LoadTexture gets it;
   zero: 0 made 255 (the fonts) */
static void from_qpic(const char *nm, const char *name, const u8 *d, u32 n, int flags, int pad, int zero) {
  if (n < 8)
    return;
  u32 pw = rd32(d), ph = rd32(d + 4);
  if (!pw || !ph || pw > 1024 || ph > 1024 || 8 + pw * ph > n)
    return;
  if (!zero) {
    add(nm, name, IT_PIC, d + 8, (int)pw, (int)ph, flags, pad);
    return;
  }
  u8 *c = malloc(pw * ph);
  for (u32 k = 0; k < pw * ph; k++)
    c[k] = d[8 + k] ? d[8 + k] : 255;
  add(nm, name, IT_PIC, c, (int)pw, (int)ph, flags, pad);
  free(c);
}

/* raw indices (no qpic_t), 0 made 255: the fonts */
static void from_font(const char *nm, const char *name, const u8 *d, u32 n, int fw, int fh) {
  if (n < (u32)fw * fh)
    return;
  u8 *c = malloc((size_t)fw * fh);
  for (int k = 0; k < fw * fh; k++)
    c[k] = d[k] ? d[k] : 255;
  add(nm, name, IT_PIC, c, fw, fh, TEX_ALPHA, 0);
  free(c);
}

/* gfx.wad: its pictures (TYP_QPIC: Draw_PicFromWad) and tinyfont */
static void from_wad(const char *nm, const u8 *d, u32 n) {
  if (n < 12 || memcmp(d, "WAD2", 4))
    return;
  u32 count = rd32(d + 4), info = rd32(d + 8);
  if (info > n || count > (n - info) / 32)
    return;
  for (u32 i = 0; i < count; i++) {
    const u8 *l = d + info + 32 * i;
    u32 pos = rd32(l), size = rd32(l + 4);
    char name[17];
    for (int k = 0; k < 16; k++)
      name[k] = (char)(l[16 + k] >= 'A' && l[16 + k] <= 'Z' ? l[16 + k] + 32 : l[16 + k]);
    name[16] = 0;
    if (pos > n || size > n - pos)
      continue;
    if (!strcmp(name, "tinyfont"))
      from_font(nm, "smallcharset", d + pos, size, 128, 32);
    else if (l[12] == 0x42 && size >= 8) /* TYP_QPIC */
      from_qpic(nm, name, d + pos, size, TEX_ALPHA, 1, 0);
  }
}

static int ends(const char *s, const char *e) {
  size_t a = strlen(s), b = strlen(e);
  return a >= b && !strcmp(s + a - b, e);
}

/* the files of the paks it reads */
static int wanted(const char *n) {
  if (!strncmp(n, "maps/", 5) && ends(n, ".bsp"))
    return 1;
  if (!strncmp(n, "models/", 7) && (ends(n, ".mdl") || ends(n, ".spr")))
    return 1;
  if (!strcmp(n, "gfx.wad"))
    return 1;
  return !strncmp(n, "gfx/", 4) && ends(n, ".lmp") && strcmp(n, "gfx/palette.lmp") &&
         strcmp(n, "gfx/colormap.lmp") && strcmp(n, "gfx/invpal.lmp") && strcmp(n, "gfx/menu/fontsize.lmp");
}

int cv_tex(const char *out, const char *gamedir) {
  pak_set *s = pak_open(gamedir);
  if (!s)
    return -1;
  /* the game's palette: gfx/palette.lmp */
  int pi = -1;
  for (int i = 0; i < pak_count(s) && pi < 0; i++)
    if (!strcmp(pak_name(s, i), "gfx/palette.lmp"))
      pi = i;
  u32 n = 0;
  u8 *d = pi >= 0 ? pak_read(s, pi, &n) : 0;
  if (!d || n < 768) {
    cv_log("no gfx/palette.lmp in %s", gamedir);
    free(d);
    pak_close(s);
    return -1;
  }
  for (int i = 0; i < 256; i++)
    d8to24[i] = (255u << 24) | d[3 * i] | (u32)d[3 * i + 1] << 8 | (u32)d[3 * i + 2] << 16;
  d8to24[255] &= 0xffffff;
  free(d);
  pal_find_make();
  pal_near_make();

  int total = 0;
  for (int i = 0; i < pak_count(s); i++)
    total += wanted(pak_name(s, i));
  /* written as made, a texture at a time (the whole file does not fit the
     PS2's memory): the head as zeros, the textures, the index, the head */
  memset(&w, 0, sizeof w);
  w.seen_mask = 65535;
  w.seen = calloc(w.seen_mask + 1, sizeof *w.seen);
  w.o = w.seen ? cv_open(out, 1) : 0;
  w.r = w.o ? 0 : -1;
  static const u8 zero[64];
  if (!w.r)
    w.r = cv_write(w.o, zero, 64);
  w.at = 64;
  int done = 0;
  for (int i = 0; i < pak_count(s) && !w.r; i++) {
    const char *nm = pak_name(s, i);
    if (!wanted(nm))
      continue;
    if (cv_cancel) {
      w.r = -1;
      break;
    }
    cv_progress("textures", (u32)done++, (u32)total);
    d = pak_read(s, i, &n);
    if (!d)
      continue;
    w.src += n;
    if (!strncmp(nm, "maps/", 5))
      from_bsp(nm, d, n);
    else if (ends(nm, ".mdl"))
      from_mdl(nm, d, n);
    else if (ends(nm, ".spr"))
      from_spr(nm, d, n);
    else if (!strcmp(nm, "gfx.wad"))
      from_wad(nm, d, n);
    else if (!strcmp(nm, "gfx/menu/conchars.lmp"))
      from_font(nm, "charset", d, n, 256, 128);
    else if (!strcmp(nm, "gfx/menu/bigfont2.lmp") || !strcmp(nm, "gfx/menu/bigfont.lmp"))
      from_qpic(nm, "menufont", d, n, TEX_ALPHA, 1, 1);
    else if (!strcmp(nm, "gfx/menu/conback.lmp"))
      from_qpic(nm, "conback", d, n, 0, 1, 0);
    else
      from_qpic(nm, "", d, n, TEX_ALPHA, 1, 0);
    free(d);
    if (w.n >= 60000) /* the table of keys */
      break;
  }
  cv_progress("textures", (u32)total, (u32)total);
  pak_close(s);
  /* the index, sorted by key */
  if (!w.r && w.n)
    qsort(w.index, w.n, 128, cmp_key);
  u32 off_index = w.at;
  if (!w.r && w.n)
    w.r = cv_write(w.o, w.index, w.n * 128);
  if (!w.r) {
    u8 head[32] = {0};
    memcpy(head, "PTEX", 4);
    put32(head + 4, 1), put32(head + 8, w.n), put32(head + 12, off_index), put32(head + 16, off_index + w.n * 128);
    w.r = cv_seek(w.o, 0) || cv_write(w.o, head, 32) ? -1 : 0;
  }
  int r = w.r;
  if (w.o)
    cv_close(w.o);
  if (r)
    cv_remove(out);
  else
    cv_log("%u textures (%u walls, %u skins, %u sprites, %u pictures; %u left to the game): "
           "%u KB of files, %u KB made",
           w.n, w.kinds[IT_WALL], w.kinds[IT_SKIN], w.kinds[IT_SPRITE], w.kinds[IT_PIC], w.left_out, w.src / 1024,
           (off_index + w.n * 128) / 1024);
  free(w.index), free(w.seen);
  return r;
}
