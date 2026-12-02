/* snd_ps2.c: the sound driver (snd_sys.c's snddrv_ps2). uHexen2's mixer
   (snd_dma.c, snd_mix.c) paints at 22050 Hz 16-bit stereo into a ring here,
   and from it into maxsdk's PCM stream (mx/snd.h: mxsnd, which plays it
   at 48 kHz). Submit sends what the mixer has painted since the last call
   (up to paintedtime), as far as the stream has room; GetDMAPos reports
   what has been sent as played. The sound plays the stream's ring later
   (about 100 ms).

   With ps2snd.bin (tools/ps2conv: the sounds made for the SPU2), or with
   -ps2spu: no mixer (below). The sounds are SPU ADPCM in SPU RAM, at their
   own rate, played by the SPU2's voices. -ps2mixer: the mixer always. */

#include <mx/cpu.h>
#include <mx/mx.h>
#include <mx/snd.h>
#include <mx/thread.h>
#include <mx/vm.h>

#include "quakedef.h"
#include "snd_sys.h"

#define RATE 22050
#define FRAMES 8192 /* the ring: 0.37 s, a power of two */

static s16 ring[FRAMES * 2] __attribute__((aligned(64)));
static int sent; /* frames sent to the stream, as paintedtime counts them */

int ps2_sndhw;

static void hw_reset(void);
static void hw_free_all(void);
static void hw_job_start(void);
static void hw_job_wait(void);
static int psnd_open(void);
static void psnd_close(void);

static qboolean S_PS2_Init(dma_t *dma)
{
	if (mx_snd_init() < 0 || mx_snd_stream_format(RATE, 16, 2) < 0) {
		Con_Printf("S_PS2_Init: no sound module\n");
		return false;
	}
	memset(dma, 0, sizeof(dma_t));
	shm = dma;
	shm->channels = 2;
	shm->samplebits = 16;
	shm->speed = RATE;
	shm->samples = FRAMES * 2;
	shm->samplepos = 0;
	shm->submission_chunk = 1;
	shm->buffer = (unsigned char *)ring;
	sent = 0;
	/* the SPU2's voices when the sounds were made for them (ps2snd.bin), else
	   the mixer (encoding them as a level loads takes about 60 ms a second
	   of sound); -ps2spu: the SPU2's always, -ps2mixer: the mixer always */
	int hw = !COM_CheckParm("-ps2mixer");
	if (hw && !psnd_open() && !COM_CheckParm("-ps2spu")) {
		Con_Printf("Sound: no ps2snd.bin (tools/ps2conv): the mixer\n");
		hw = 0;
	}
	ps2_sndhw = hw;
	if (ps2_sndhw) {
		hw_reset();
		hw_job_start();
		Con_Printf("Sound: the SPU2's voices\n");
	} else
		Con_Printf("Sound: %d Hz 16-bit stereo through mxsnd\n", RATE);
	return true;
}

static int S_PS2_GetDMAPos(void)
{
	shm->samplepos = (sent * 2) & (FRAMES * 2 - 1);
	return shm->samplepos;
}

static void S_PS2_Submit(void)
{
	if (paintedtime < sent) /* snd_dma.c chopped its counters */
		sent = paintedtime;
	int n = paintedtime - sent;
	int room = (int)(mx_snd_stream_room() / 4);
	if (n > room)
		n = room;
	while (n > 0) {
		int at = sent & (FRAMES - 1);
		int k = FRAMES - at < n ? FRAMES - at : n;
		int took = (int)(mx_snd_stream_queue(ring + at * 2, (u32)k * 4) / 4);
		sent += took;
		n -= took;
		if (took < k)
			break;
	}
}

static void S_PS2_Shutdown(void)
{
	if (ps2_sndhw) {
		S_PS2_StopAll();
		hw_job_wait();
		hw_free_all();
		psnd_close();
	}
	mx_snd_stream_stop();
}

static void S_PS2_Nothing(void)
{
}

snd_driver_t snddrv_ps2 = {
	S_PS2_Init,
	S_PS2_Shutdown,
	S_PS2_GetDMAPos,
	S_PS2_Nothing, /* LockBuffer */
	S_PS2_Submit,
	S_PS2_Nothing, /* BlockSound */
	S_PS2_Nothing, /* UnblockSound */
	"PS2 mxsnd",
	SNDDRV_ID_PS2,
	false,
	NULL
};

/* ---- the SPU2's voices ---------------------------------------------------------

   snd_dma.c keeps its channels (who plays what, how loud on each side; the
   ambient sounds' levels by the leaf the listener is in, the static sounds
   of one sound merged) and S_PS2_Update takes them to mxsnd's channels
   once a frame, in place of S_PaintChannels: a dynamic channel started
   since the last frame (S_StartSound: a new end) is played, the others get
   their volumes; the ambient and static sounds, which loop, are played as
   a loop a sound with the volumes of all its channels, stopped when none
   is heard. The channels' clock (paintedtime) is real time in shm->speed's
   samples.

   A sound is SPU ADPCM at its own rate: ps2snd.bin's (tools/ps2conv, made
   from the paks before: mapped, its pages read from the file when first
   touched and given up without a write), else encoded from the wav as it
   loads (about 60 ms a second of sound) into pageable memory. It is copied
   into SPU RAM when it first plays, a second time with the loop's flags
   when it first loops. When SPU RAM is full the sounds used longest ago
   leave it. The short ones go into SPU RAM while the level loads. (Quake's
   ps2/snd_ps2.c, Quake 2's ps2/snddma_ps2.c and Quake III's
   code/ps2/snd_ps2.c do the same.) */

#define SAMPLE(sfx, loop) ((struct mx_snd_sample *)(sfx)->ps2Sample[loop])
_Static_assert(sizeof(struct mx_snd_sample) == sizeof(((sfx_t *)0)->ps2Sample[0]), "sfx_t's ps2Sample");

#define HW_SFX 1024
#define HW_PRELOAD (1664u << 10) /* of SPU RAM's 1.8 MiB: all but room for a long sound or two */
#define HW_PRELOAD_ONE (48 << 10)
static sfx_t *hw_all[HW_SFX];    /* the sounds with their ADPCM here */
static sfx_t *hw_loaded[HW_SFX]; /* those with a sample in SPU RAM */
static int hw_nall, hw_nloaded;
static unsigned hw_bytes, hw_all_bytes, hw_encode_ms, hw_evicted, hw_spu_ms, hw_ups;

static struct {
	sfx_t *sfx;      /* what it plays */
	int end;         /* the channel's end when it was started: another end is another start */
	int chan;        /* mxsnd's channel, 0: none */
	int left, right; /* its volumes */
	int wait;        /* since when (ms) its sound waits for its copy into SPU RAM, 0: not */
} hw_ch[MAX_CHANNELS];
#define HW_LOOPS 32
static struct {
	sfx_t *sfx;
	int chan, left, right, seen;
} hw_loop[HW_LOOPS];

static int ms(void) { return (int)(Sys_DoubleTime() * 1000.0); }

static void hw_reset(void)
{
	memset(hw_ch, 0, sizeof hw_ch);
	memset(hw_loop, 0, sizeof hw_loop);
}

/* the sound used longest ago leaves SPU RAM (its ADPCM stays here); false:
   none is left but keep */
static qboolean hw_evict(const sfx_t *keep)
{
	int best = -1;
	for (int i = 0; i < hw_nloaded; i++)
		if (hw_loaded[i] != keep && (best < 0 || hw_loaded[i]->ps2LastUsed < hw_loaded[best]->ps2LastUsed))
			best = i;
	if (best < 0)
		return false;
	sfx_t *sfx = hw_loaded[best];
	for (int k = 0; k < 2; k++)
		if (SAMPLE(sfx, k)->spu) {
			hw_bytes -= SAMPLE(sfx, k)->size;
			mx_snd_free(SAMPLE(sfx, k));
			memset(SAMPLE(sfx, k), 0, sizeof(struct mx_snd_sample));
		}
	hw_evicted++;
	hw_loaded[best] = hw_loaded[--hw_nloaded];
	return true;
}

/* a sample no more in SPU RAM: another program in front wrote it (the
   kernel gives SPU RAM to the process in front); copied again as one that
   was never there */
static void hw_drop_lost(struct mx_snd_sample *s)
{
	hw_bytes -= s->size;
	mx_snd_free(s);
	memset(s, 0, sizeof *s);
}

/* the sound into SPU RAM: as it is, or looping (from its loop block to the
   end: the flags of those two blocks set in a copy, as ps2snd.bin's ADPCM
   is read only) */
static int hw_load(struct mx_snd_sample *s, sfx_t *sfx, int loop)
{
	if (!loop)
		return mx_snd_load(s, sfx->ps2Adpcm, (u32)sfx->ps2Bytes, (u32)sfx->ps2Rate);
	byte *a = malloc((size_t)sfx->ps2Bytes);
	if (!a)
		return -1;
	memcpy(a, sfx->ps2Adpcm, (size_t)sfx->ps2Bytes);
	int first = 16 * sfx->ps2LoopBlock + 1, last = sfx->ps2Bytes - 15;
	a[first] |= 4, a[last] = (a[last] & ~3) | 3;
	int r = mx_snd_load(s, a, (u32)sfx->ps2Bytes, (u32)sfx->ps2Rate);
	free(a);
	return r;
}

/* A copy into SPU RAM while the game plays is made by a thread of its own:
   the IOP takes about 3 ms for each 4 KB of it, and the game would sleep
   through that. One copy at a time; the sound starts when its copy is
   there, the frames go on meanwhile. The thread only copies (mx_snd_load):
   what else touches maxsdk's sounds (freeing one, the voices) is the game
   thread's, which waits while a copy is made where it would change SPU
   RAM's map (hw_job_wait). */
enum { JOB_IDLE, JOB_ASKED, JOB_OK, JOB_FAILED };
static struct {
	sfx_t *sfx; /* the sound being copied, NULL: none */
	int loop, tries;
	volatile int state;
	struct mx_snd_sample sample;
	int sema, thread;
	int t0;
	sfx_t *failed; /* the last one that found no room: the channels that wait for it give up */
} hw_job;
/* a thread's stack is core memory (mx_thread_start) */
static unsigned char hw_stack[8192] MX_FAST_BSS MX_ALIGNED(16);
static unsigned hw_async_ups, hw_async_ms, hw_async_late;

static void hw_thread(void *arg)
{
	(void)arg;
	for (;;) {
		mx_sema_wait(hw_job.sema);
		int ok = hw_load(&hw_job.sample, hw_job.sfx, hw_job.loop) == 0;
		hw_job.state = ok ? JOB_OK : JOB_FAILED;
	}
}

static void hw_job_start(void)
{
	if (hw_job.thread > 0)
		return;
	hw_job.sema = mx_sema_create(0, 1);
	hw_job.thread = mx_thread_start(hw_thread, NULL, hw_stack, sizeof hw_stack, mx_thread_prio(mx_thread_self()) - 1);
}

static void hw_loaded_add(sfx_t *sfx, int bytes)
{
	hw_ups++;
	hw_bytes += (unsigned)bytes;
	int in = 0;
	for (int i = 0; i < hw_nloaded; i++)
		in |= hw_loaded[i] == sfx;
	if (!in && hw_nloaded < HW_SFX)
		hw_loaded[hw_nloaded++] = sfx;
}

/* the thread's copy that is done: the sound has its sample; one that found
   no room: the sound used longest ago leaves SPU RAM and the copy is tried
   again */
static void hw_job_take(void)
{
	if (!hw_job.sfx || hw_job.state == JOB_ASKED)
		return;
	sfx_t *sfx = hw_job.sfx;
	if (hw_job.state == JOB_OK) {
		*SAMPLE(sfx, hw_job.loop) = hw_job.sample;
		hw_loaded_add(sfx, sfx->ps2Bytes);
		hw_async_ups++, hw_async_ms += (unsigned)(ms() - hw_job.t0);
	} else if (hw_job.tries++ < 16 && hw_evict(sfx)) {
		hw_job.state = JOB_ASKED;
		mx_sema_signal(hw_job.sema);
		return;
	} else
		hw_job.failed = sfx;
	hw_job.sfx = NULL, hw_job.state = JOB_IDLE;
}

/* until no copy is being made (before SPU RAM's map is changed here) */
static void hw_job_wait(void)
{
	while (hw_job.sfx) {
		if (hw_job.state == JOB_ASKED)
			mx_sleep_us(500);
		hw_job_take();
	}
}

/* sfx's sample in SPU RAM, played once or looping, copied there now if it
   must be, or NULL */
static struct mx_snd_sample *hw_sample(sfx_t *sfx, int loop)
{
	struct mx_snd_sample *s = SAMPLE(sfx, loop);
	hw_job_wait();
	if (s->spu && !mx_snd_lost(s))
		return s;
	if (s->spu)
		hw_drop_lost(s);
	if (!sfx->ps2Adpcm || sfx->ps2Bytes < 16)
		return NULL;
	int t0 = ms();
	qboolean ok;
	while (!(ok = hw_load(s, sfx, loop) == 0) && hw_evict(sfx))
		;
	hw_spu_ms += (unsigned)(ms() - t0);
	if (!ok) {
		memset(s, 0, sizeof *s);
		return NULL;
	}
	hw_loaded_add(sfx, sfx->ps2Bytes);
	return s;
}

/* The same while the game plays: a sample not in SPU RAM is copied there
   by the thread, and until it is there this gives NULL with *pending 1 (the
   caller asks again the next frame). */
static struct mx_snd_sample *hw_sample_play(sfx_t *sfx, int loop, int *pending)
{
	struct mx_snd_sample *s = SAMPLE(sfx, loop);
	*pending = 0;
	sfx->ps2LastUsed = ms();
	if (hw_job.thread <= 0)
		return hw_sample(sfx, loop);
	if (s->spu && !mx_snd_lost(s))
		return s;
	if (s->spu) {
		if (hw_job.sfx) {
			*pending = 1;
			return NULL;
		}
		hw_drop_lost(s);
	}
	if (!sfx->ps2Adpcm || sfx->ps2Bytes < 16)
		return NULL;
	if (hw_job.failed == sfx) {
		hw_job.failed = NULL;
		return NULL;
	}
	if (!hw_job.sfx) {
		hw_job.sfx = sfx, hw_job.loop = loop, hw_job.tries = 0, hw_job.t0 = ms();
		hw_job.state = JOB_ASKED;
		mx_sema_signal(hw_job.sema);
	}
	*pending = 1;
	return NULL;
}

/* ---- ps2snd.bin (tools/ps2conv/snd.c): the sounds made before ---- */

struct psnd_entry {
	char name[64];
	u32 off, size, rate, samples;
	s32 loopstart;
	u32 pad[3];
};
struct psnd_head {
	u32 magic, version, count, off_index, size, pad[3];
};
/* the mod's (-game, portals: fs_gamedir_nopath) and data1's */
static struct psnd {
	const u8 *base;
	u32 size, count;
	const struct psnd_entry *index;
} psnd[2];
static int psnd_found, psnd_missed;

/* ps2/<game>/ps2snd.bin next to the game (CONVERT.ELF, the game's setup
   on the PS2), else <basedir>/<game>/ps2snd.bin beside the paks (ps2conv
   on the PC, the Makefile's pak); a path without "./" (maxsdk's files take
   it as it is) */
static void psnd_map(struct psnd *p, const char *basedir, const char *game)
{
	char path[MAX_OSPATH];
	if (basedir[0] == '.' && basedir[1] == '/')
		basedir += 2;
	else if (basedir[0] == '.' && !basedir[1])
		basedir = "";
	for (int k = 0; k < 2 && !p->base; k++) {
		if (k == 0)
			snprintf(path, sizeof path, "ps2/%s/ps2snd.bin", game);
		else
			snprintf(path, sizeof path, "%s%s%s/ps2snd.bin", basedir, basedir[0] ? "/" : "", game);
		u32 size = 0;
		const struct psnd_head *h = mx_vm_map_file(path, &size);
		if (!h)
			continue;
		if (size < sizeof *h || h->magic != 0x444e5350u /* "PSND" */ || h->version != 1 || h->size > size ||
		    h->off_index + h->count * sizeof(struct psnd_entry) > size) {
			Con_Printf("%s: not a sound file of this version (make it again)\n", path);
			mx_vm_unmap_file(h);
			continue;
		}
		p->base = (const u8 *)h, p->size = size, p->count = h->count;
		p->index = (const struct psnd_entry *)(p->base + h->off_index);
		Con_Printf("Sound: %u sounds made for the SPU2 in %s\n", p->count, path);
	}
}

/* whether one was found */
static int psnd_open(void)
{
	const char *basedir = FS_GetBasedir();
	if (q_strcasecmp(fs_gamedir_nopath, "data1"))
		psnd_map(&psnd[0], basedir, fs_gamedir_nopath);
	psnd_map(&psnd[1], basedir, "data1");
	return psnd[0].base || psnd[1].base;
}

static void psnd_close(void)
{
	for (int k = 0; k < 2; k++) {
		if (psnd[k].base)
			mx_vm_unmap_file(psnd[k].base);
		memset(&psnd[k], 0, sizeof psnd[k]);
	}
}

static const struct psnd_entry *psnd_find(const char *name, int *in)
{
	for (int k = 0; k < 2; k++) {
		u32 lo = 0, hi = psnd[k].count;
		while (lo < hi) {
			u32 mid = (lo + hi) / 2;
			int c = strcmp(psnd[k].index[mid].name, name);
			if (!c) {
				const struct psnd_entry *e = &psnd[k].index[mid];
				*in = k;
				return e->off + e->size <= psnd[k].size && e->size >= 16 && e->rate ? e : NULL;
			}
			if (c < 0)
				lo = mid + 1;
			else
				hi = mid;
		}
	}
	return NULL;
}

/* sfx's sfxcache_t, its own (ps2Cache: no samples, its length in
   shm->speed's samples, the channels' clock, and its loop), from its ADPCM
   (ps2Adpcm, ps2Bytes, ps2Rate, ps2Samples, ps2LoopStart, ps2LoopBlock);
   the sound kept here, and a short one into SPU RAM. Not in Quake's cache:
   with blocks this small, its Cache_Move (moving them for the hunk) found
   the block's owner 0 after the copy and took a TLB miss at quake.rc's load
   (Cache_Move copies the data first and reads c->user after it; Quake's,
   which Hexen II's zone.c is) */
static sfxcache_t *hw_cache(sfx_t *sfx)
{
	if (hw_nall == HW_SFX)
		return NULL;
	sfxcache_t *sc = &sfx->ps2Cache;
	sc->length = (int)((long long)sfx->ps2Samples * shm->speed / sfx->ps2Rate) + 1;
	sc->loopstart = sfx->ps2LoopStart < 0 ? -1 : (int)((long long)sfx->ps2LoopStart * shm->speed / sfx->ps2Rate);
	sc->speed = shm->speed;
	sc->width = 0; /* no samples here */
	sc->stereo = 1;
	sfx->ps2LastUsed = ms();
	memset(sfx->ps2Sample, 0, sizeof sfx->ps2Sample);
	hw_all[hw_nall++] = sfx;
	hw_all_bytes += (unsigned)sfx->ps2Bytes;
	/* into SPU RAM now, while the level loads: a copy takes the IOP about 12
	   ms, a frame's worth when it is made at a sound's first play. The short
	   ones (shots, steps, pain: played often and at once), as long as they
	   leave room for the long ones that do get played */
	if (sfx->ps2Bytes <= HW_PRELOAD_ONE && hw_bytes + (unsigned)sfx->ps2Bytes <= HW_PRELOAD)
		hw_sample(sfx, 0);
	return sc;
}

/* snd_mem.c's S_LoadSound when ps2snd.bin has the sound (path: as the game
   loads it, "sound/weapons/ric1.wav"): NULL when it has not */
sfxcache_t *S_PS2_LoadPacked(sfx_t *sfx, const char *path)
{
	char name[64];
	int l = 0, in = 0;
	for (; path[l] && l < 63; l++)
		name[l] = path[l] >= 'A' && path[l] <= 'Z' ? path[l] + 'a' - 'A' : path[l];
	name[l] = 0;
	const struct psnd_entry *e = path[l] ? NULL : psnd_find(name, &in);
	if (!e) {
		psnd_missed++;
		return NULL;
	}
	sfx->ps2Adpcm = (byte *)(psnd[in].base + e->off), sfx->ps2Bytes = (int)e->size, sfx->ps2Rate = (int)e->rate;
	sfx->ps2Mapped = 1;
	sfx->ps2Samples = (int)e->samples, sfx->ps2LoopStart = e->loopstart;
	sfx->ps2LoopBlock = e->loopstart > 0 ? e->loopstart / 28 : 0;
	if (16 * sfx->ps2LoopBlock >= sfx->ps2Bytes)
		sfx->ps2LoopBlock = 0;
	psnd_found++;
	sfxcache_t *sc = hw_cache(sfx);
	if (!sc)
		sfx->ps2Adpcm = NULL, sfx->ps2Bytes = 0, sfx->ps2Mapped = 0;
	return sc;
}

/* snd_mem.c's S_LoadSound for the SPU2 without ps2snd.bin's: the wav's
   samples (data, as info says: 8-bit unsigned or 16-bit, mono) as SPU
   ADPCM at their own rate */
sfxcache_t *S_PS2_LoadSound(sfx_t *sfx, wavinfo_t *info, byte *data)
{
	int n = info->samples, rate = info->rate;
	if (n <= 0 || rate <= 0)
		return NULL;
	int t0 = ms();
	s16 *pcm = malloc((size_t)n * sizeof *pcm);
	byte *adpcm = malloc(MX_SND_ADPCM_SIZE((size_t)n));
	if (!pcm || !adpcm) {
		free(pcm), free(adpcm);
		return NULL;
	}
	for (int i = 0; i < n; i++)
		pcm[i] = info->width == 2 ? (s16)LittleShort(((short *)data)[i]) : (s16)(((int)data[i] - 128) << 8);
	int bytes = (int)mx_snd_encode(pcm, (u32)n, adpcm, 0);
	free(pcm);
	hw_encode_ms += (unsigned)(ms() - t0);
	sfx->ps2Adpcm = adpcm, sfx->ps2Bytes = bytes, sfx->ps2Rate = rate, sfx->ps2Mapped = 0;
	sfx->ps2Samples = n, sfx->ps2LoopStart = info->loopstart;
	sfx->ps2LoopBlock = info->loopstart > 0 ? info->loopstart / 28 : 0;
	if (16 * sfx->ps2LoopBlock >= bytes)
		sfx->ps2LoopBlock = 0;
	sfxcache_t *sc = hw_cache(sfx);
	if (!sc) {
		free(adpcm);
		sfx->ps2Adpcm = NULL, sfx->ps2Bytes = 0;
	}
	return sc;
}

/* the sound system ends: the sounds' memory here and in SPU RAM */
static void hw_free_all(void)
{
	for (int i = 0; i < hw_nall; i++) {
		sfx_t *sfx = hw_all[i];
		for (int k = 0; k < 2; k++)
			if (SAMPLE(sfx, k)->spu)
				mx_snd_free(SAMPLE(sfx, k));
		memset(sfx->ps2Sample, 0, sizeof sfx->ps2Sample);
		if (!sfx->ps2Mapped)
			free(sfx->ps2Adpcm);
		sfx->ps2Adpcm = NULL, sfx->ps2Bytes = 0, sfx->ps2Mapped = 0;
	}
	hw_nall = hw_nloaded = 0;
	hw_bytes = hw_all_bytes = 0;
}

/* the channels' clock: real time in shm->speed's samples */
int S_PS2_Time(void)
{
	return (int)((long long)ms() * shm->speed / 1000);
}

/* the mixer's 0-255 (statics merged: more) at the volume cvar, in mxsnd's volumes */
static int hw_vol(int v)
{
	int r = (int)((float)v * sfxvolume.value * (float)MX_SND_VOL_MAX / 255.0f);
	return r < 0 ? 0 : r > MX_SND_VOL_MAX ? MX_SND_VOL_MAX : r;
}

/* once in a while, when more was loaded: what the sounds take and cost */
static void hw_report(void)
{
	static unsigned told, frames;
	if (++frames % 256 || hw_ups + (unsigned)hw_nall == told)
		return;
	told = hw_ups + (unsigned)hw_nall;
	mx_printf("Sound: %d sounds, %u KB of ADPCM (%d of ps2snd.bin, %d encoded in %u ms); SPU RAM: %d in %u KB, "
	          "%u copies in %u ms, %u dropped; %u copies beside the game in %u ms, %u sounds given up\n",
	          hw_nall, hw_all_bytes / 1024, psnd_found, psnd_missed, hw_encode_ms, hw_nloaded, hw_bytes / 1024, hw_ups,
	          hw_spu_ms, hw_evicted, hw_async_ups, hw_async_ms, hw_async_late);
}

void S_PS2_Update(void)
{
	hw_report();
	hw_job_take();

	/* the dynamic channels */
	channel_t *ch = snd_channels + NUM_AMBIENTS;
	for (int i = NUM_AMBIENTS; i < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; i++, ch++) {
		sfx_t *sfx = ch->sfx;
		sfxcache_t *sc = sfx && sfx->ps2Adpcm ? &sfx->ps2Cache : NULL;
		if (!sc) {
			/* freed (S_StopSound, over) or not loaded */
			if (hw_ch[i].chan)
				mx_snd_ch_stop(hw_ch[i].chan);
			memset(&hw_ch[i], 0, sizeof hw_ch[i]);
			continue;
		}
		int left = hw_vol(ch->leftvol), right = hw_vol(ch->rightvol), loop = sc->loopstart >= 0;
		if (hw_ch[i].sfx != sfx || hw_ch[i].end != ch->end || hw_ch[i].wait) {
			/* started since the last frame (S_StartSound: a new end); what this
			   channel played before ends */
			if (!hw_ch[i].wait && hw_ch[i].chan)
				mx_snd_ch_stop(hw_ch[i].chan);
			hw_ch[i].chan = 0, hw_ch[i].sfx = sfx, hw_ch[i].end = ch->end;
			int pending;
			const struct mx_snd_sample *sm = hw_sample_play(sfx, loop, &pending);
			if (!sm && pending) {
				/* its copy is on its way: started when it is there, within a third
				   of a second (later the sound's moment is over) */
				int now = ms();
				if (!hw_ch[i].wait)
					hw_ch[i].wait = now ? now : 1;
				if (now - hw_ch[i].wait < 333)
					continue;
				hw_async_late++;
			}
			hw_ch[i].wait = 0;
			if (sm)
				hw_ch[i].chan = mx_snd_ch_play(sm, (u32)sfx->ps2Rate, left, right, ch->entnum == cl.viewentity ? 200 : 128);
			hw_ch[i].left = left, hw_ch[i].right = right;
			ch->end = hw_ch[i].end = paintedtime + sc->length;
			continue;
		}
		/* a looping one lasts until it is replaced or stopped (the mixer
		   moved its end on at each turn); another is over an eighth of a
		   second after its end (the voice ends by itself) */
		if (loop)
			ch->end = hw_ch[i].end = paintedtime + sc->length;
		else if (ch->end + shm->speed / 8 <= paintedtime) {
			ch->sfx = NULL;
			memset(&hw_ch[i], 0, sizeof hw_ch[i]);
			continue;
		}
		if (hw_ch[i].chan && (left != hw_ch[i].left || right != hw_ch[i].right)) {
			if (mx_snd_ch_set(hw_ch[i].chan, (u32)sfx->ps2Rate, left, right) < 0)
				hw_ch[i].chan = 0;
			hw_ch[i].left = left, hw_ch[i].right = right;
		}
	}

	/* the ambient and the static sounds, which loop: a loop a sound, with
	   the volumes of its channels together */
	for (int k = 0; k < HW_LOOPS; k++)
		hw_loop[k].seen = 0, hw_loop[k].left = hw_loop[k].right = 0;
	for (int i = 0; i < total_channels; i++) {
		if (i == NUM_AMBIENTS)
			i += MAX_DYNAMIC_CHANNELS;
		if (i >= total_channels)
			break;
		ch = &snd_channels[i];
		sfx_t *sfx = ch->sfx;
		if (!sfx || (!ch->leftvol && !ch->rightvol) || !sfx->ps2Adpcm)
			continue;
		int at = -1, room = -1;
		for (int k = 0; k < HW_LOOPS && at < 0; k++) {
			if (hw_loop[k].sfx == sfx)
				at = k;
			else if (!hw_loop[k].sfx && room < 0)
				room = k;
		}
		if (at < 0) {
			if (room < 0)
				continue;
			at = room, hw_loop[at].sfx = sfx, hw_loop[at].chan = 0;
		}
		hw_loop[at].seen = 1;
		hw_loop[at].left += ch->leftvol, hw_loop[at].right += ch->rightvol;
	}
	for (int k = 0; k < HW_LOOPS; k++) {
		sfx_t *sfx = hw_loop[k].sfx;
		if (!sfx)
			continue;
		if (!hw_loop[k].seen) {
			if (hw_loop[k].chan)
				mx_snd_ch_stop(hw_loop[k].chan);
			hw_loop[k].sfx = NULL, hw_loop[k].chan = 0;
			continue;
		}
		int left = hw_vol(hw_loop[k].left), right = hw_vol(hw_loop[k].right);
		if (hw_loop[k].chan && mx_snd_ch_playing(hw_loop[k].chan)) {
			mx_snd_ch_set(hw_loop[k].chan, (u32)sfx->ps2Rate, left, right);
			continue;
		}
		int pending;
		const struct mx_snd_sample *sm = hw_sample_play(sfx, 1, &pending);
		hw_loop[k].chan = sm ? mx_snd_ch_play(sm, (u32)sfx->ps2Rate, left, right, 64) : 0;
	}
	mx_snd_commit();
}

void S_PS2_StopAll(void)
{
	for (int i = 0; i < MAX_CHANNELS; i++)
		if (hw_ch[i].chan)
			mx_snd_ch_stop(hw_ch[i].chan);
	for (int k = 0; k < HW_LOOPS; k++)
		if (hw_loop[k].chan)
			mx_snd_ch_stop(hw_loop[k].chan);
	hw_reset();
	mx_snd_commit();
}
