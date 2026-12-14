#include "pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef UDONGE_PREVIEW
#include <stdarg.h>
int g_pack_diag = 0;
void pack_set_diag(int on) { g_pack_diag = on; }
static void pack_diag(const char *fmt, ...)
{
    FILE *f = fopen("ux0:data/Interspecies Cave/npc.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
#else
#define pack_diag(...) ((void)0)
#define g_pack_diag 0
void pack_set_diag(int on) { (void)on; }
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
/* The Vita's Cortex-A9 has NEON and the toolchain targets armv7-a+simd.  The
 * NEON PNG filter loops decode the same pixels faster; no format or filtering
 * change. */
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define STBI_NEON
#endif
#include "stb_image.h"

static unsigned int rd_u32(const unsigned char **p, const unsigned char *end, int *ok)
{
    if (*p + 4 > end) { *ok = 0; return 0; }
    unsigned int v = (unsigned int)(*p)[0] | ((unsigned int)(*p)[1] << 8) |
                     ((unsigned int)(*p)[2] << 16) | ((unsigned int)(*p)[3] << 24);
    *p += 4;
    return v;
}

static float rd_f32(const unsigned char **p, const unsigned char *end, int *ok)
{
    unsigned int v = rd_u32(p, end, ok);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static int upload_texture(PackTexture *t, int w, int h, const unsigned char *pixels)
{
    /* An out-of-VRAM glTexImage2D must not be reported as a successful load:
     * the old silent success left 0x0/invalid HUD and CG textures behind.
     * Drain with a bound: an unbounded `while (glGetError() != GL_NO_ERROR)`
     * spins forever if the driver keeps reporting the same error, which froze
     * the game on the first texture after a screen released its art. */
    int drained = 0;
    while (drained < 32) {
        GLenum err = glGetError();
        if (err == GL_NO_ERROR) break;
        pack_diag("upload %dx%d: pre err 0x%x", w, h, (unsigned)err);
        drained++;
    }
    glGenTextures(1, &t->tex);
    glBindTexture(GL_TEXTURE_2D, t->tex);
    /* The source art is native-resolution pixel art.  Linear filtering was
     * the source of the soft/muddy look on Vita; nearest preserves the exact
     * PC texels at both 1:1 and PPU-scaled sizes. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (g_pack_diag)
        pack_diag("upload %dx%d: ok VRAM=%.2f RAM=%.2f PHY=%.2f BUDGET=%.2f",
                  w, h,
                  (double)vglMemFree(VGL_MEM_VRAM) / 1048576.0,
                  (double)vglMemFree(VGL_MEM_RAM) / 1048576.0,
                  (double)vglMemFree(VGL_MEM_PHYCONT) / 1048576.0,
                  (double)vglMemFree(VGL_MEM_BUDGET) / 1048576.0);
    if (glGetError() != GL_NO_ERROR) {
        pack_diag("upload %dx%d: FAILED", w, h);
        if (t->tex) glDeleteTextures(1, &t->tex);
        memset(t, 0, sizeof(*t));
        return 0;
    }
    t->w = w;
    t->h = h;
    return 1;
}

int pack_load_texture_file(const char *path, PackTexture *t)
{
    memset(t, 0, sizeof(*t));
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz <= 8 || sz > 16 * 1024 * 1024) { fclose(f); return 0; }
    rewind(f);
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(buf); return 0;
    }
    fclose(f);
    int iw = 0, ih = 0, comp = 0;
    unsigned char *pix = stbi_load_from_memory(buf, (int)sz, &iw, &ih, &comp, 4);
    free(buf);
    if (!pix || iw <= 0 || ih <= 0 || iw > 4096 || ih > 4096) {
        if (pix) stbi_image_free(pix);
        return 0;
    }
    int ok = upload_texture(t, iw, ih, pix);
    stbi_image_free(pix);
    return ok;
}

int pack_load_rgb_file(const char *path, PackTexture *t)
{
    memset(t, 0, sizeof(*t));
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char hdr[12];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        memcmp(hdr, "RGB1", 4) != 0) {
        fclose(f);
        return 0;
    }
    int w = hdr[4] | (hdr[5] << 8);
    int h = hdr[6] | (hdr[7] << 8);
    unsigned int reserved = (unsigned int)hdr[8] | ((unsigned int)hdr[9] << 8) |
                            ((unsigned int)hdr[10] << 16) |
                            ((unsigned int)hdr[11] << 24);
    if (reserved != 0 || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        fclose(f);
        return 0;
    }
    size_t npix = (size_t)w * (size_t)h;
    size_t src = npix * 3u;
    unsigned char *rgb = (unsigned char *)malloc(src);
    if (!rgb) { fclose(f); return 0; }
    if (fread(rgb, 1, src, f) != src) { free(rgb); fclose(f); return 0; }
    fclose(f);
    unsigned char *rgba = (unsigned char *)malloc(npix * 4u);
    if (!rgba) { free(rgb); return 0; }
    for (size_t i = 0; i < npix; i++) {
        rgba[i * 4 + 0] = rgb[i * 3 + 0];
        rgba[i * 4 + 1] = rgb[i * 3 + 1];
        rgba[i * 4 + 2] = rgb[i * 3 + 2];
        rgba[i * 4 + 3] = 255;
    }
    free(rgb);
    int ok = upload_texture(t, w, h, rgba);
    free(rgba);
    return ok;
}

static void pack_dec_start(void);
static void pack_dec_detach(const PackStream *s);

int pack_stream_open(PackStream *s, const char *path)
{
    memset(s, 0, sizeof(*s));
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz <= 16 || sz > 64 * 1024 * 1024) { fclose(f); return 0; }
    rewind(f);
    s->data = (unsigned char *)malloc((size_t)sz);
    if (!s->data) { fclose(f); return 0; }
    if (fread(s->data, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(s->data); s->data = NULL; return 0;
    }
    fclose(f);
    s->size = (unsigned int)sz;
    pack_dec_start();
    const unsigned char *p = s->data;
    const unsigned char *end = s->data + sz;
    int ok = 1;
    if (memcmp(p, "UDPK", 4) != 0) goto fail;
    p += 4;
    unsigned int version = rd_u32(&p, end, &ok);
    if (!ok || version < 1 || version > 4) goto fail;
    unsigned int ntex = rd_u32(&p, end, &ok);
    if (!ok || ntex > 2048) goto fail;
    s->tex = (PackStreamTex *)calloc(ntex ? ntex : 1, sizeof(PackStreamTex));
    if (!s->tex) goto fail;
    s->ntex = (int)ntex;
    for (unsigned int i = 0; i < ntex; i++) {
        if (p >= end) goto fail;
        unsigned int nl = *p++;
        if ((size_t)(end - p) < nl) goto fail;
        p += nl;
        unsigned int w = rd_u32(&p, end, &ok);
        unsigned int h = rd_u32(&p, end, &ok);
        unsigned int blen = rd_u32(&p, end, &ok);
        if (!ok || (size_t)(end - p) < blen || w == 0 || h == 0 ||
            w > 4096 || h > 4096) goto fail;
        s->tex[i].off = (unsigned int)(p - s->data);
        s->tex[i].len = blen;
        s->tex[i].w = (int)w;
        s->tex[i].h = (int)h;
        p += blen;
    }
    /* chars are not used by the gallery/H scene viewer */
    unsigned int nch = rd_u32(&p, end, &ok);
    if (!ok || nch > 512) goto fail;
    if ((size_t)(end - p) < (size_t)nch * 18) goto fail;
    p += (size_t)nch * 18;
    if (version >= 2) {
        unsigned int nclips = rd_u32(&p, end, &ok);
        if (!ok || nclips > 512) goto fail;
        s->clips = (AnimClip *)calloc(nclips ? nclips : 1, sizeof(AnimClip));
        if (!s->clips) goto fail;
        s->nclips = (int)nclips;
        for (unsigned int ci = 0; ci < nclips; ci++) {
            if (p >= end) goto fail;
            unsigned int nl = *p++;
            if (nl >= sizeof(s->clips[ci].name) || (size_t)(end - p) < nl) goto fail;
            memcpy(s->clips[ci].name, p, nl);
            s->clips[ci].name[nl] = '\0';
            p += nl;
            s->clips[ci].fps = rd_f32(&p, end, &ok);
            s->clips[ci].loop = (int)rd_u32(&p, end, &ok);
            unsigned int nf = rd_u32(&p, end, &ok);
            if (!ok || nf > 2048 || s->naframes + (int)nf > 8192) goto fail;
            int new_total = s->naframes + (int)nf;
            AnimFrame *grown = (AnimFrame *)realloc(s->aframes,
                                                    (size_t)new_total * sizeof(AnimFrame));
            if (!grown) goto fail;
            s->aframes = grown;
            s->clips[ci].first = s->naframes;
            s->clips[ci].count = (int)nf;
            for (unsigned int fi = 0; fi < nf; fi++) {
                int ftex = (int)rd_u32(&p, end, &ok);
                float fw = rd_f32(&p, end, &ok);
                float fh = rd_f32(&p, end, &ok);
                if (!ok || ftex < 0 || ftex >= (int)ntex) goto fail;
                s->aframes[s->naframes].tex = ftex;
                s->aframes[s->naframes].w = fw;
                s->aframes[s->naframes].h = fh;
                s->naframes++;
            }
        }
    }
    return 1;

fail:
    pack_stream_close(s);
    return 0;
}

void pack_stream_close(PackStream *s)
{
    if (!s) return;
    pack_dec_detach(s);
    /* A queued reload belongs to a Stage (the engulf's player art), not to a
     * stream, so closing a stream leaves it alone. */
    for (int i = 0; i < PACK_STREAM_CACHE; i++) {
        if (s->cache[i].gl) glDeleteTextures(1, &s->cache[i].gl);
    }
    free(s->tex);
    free(s->aframes);
    free(s->clips);
    free(s->data);
    memset(s, 0, sizeof(*s));
}

int pack_stream_anim(const PackStream *s, const char *name, int *first,
                     int *count, float *fps, int *loop)
{
    if (!s || !name) return 0;
    for (int i = 0; i < s->nclips; i++) {
        if (strcmp(s->clips[i].name, name) == 0 && s->clips[i].count > 0) {
            *first = s->clips[i].first;
            *count = s->clips[i].count;
            *fps = s->clips[i].fps > 0.01f ? s->clips[i].fps : 12.0f;
            *loop = s->clips[i].loop;
            return 1;
        }
    }
    return 0;
}

/* ---- decode-ahead worker ------------------------------------------------
 * A 644x533 sheet costs ~40 ms to decode on the Vita and the CG clips show a
 * new frame every ~83 ms (12 fps).  Decoding inside the render frame cost
 * 52 ms on every new frame, so the long loss scenes (WhiteMon 10: 74 frames,
 * red slime 9: 84) played as a slideshow even with a cache big enough for the
 * six-frame spider loop.  One worker decodes the *next* sheet into RAM while
 * the current one is on screen; the render thread only uploads it (~8 ms).
 * The worker never touches GL and the stream cannot be freed under it. */

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#endif

typedef struct {
    const PackStream *s;   /* stream being served, NULL when detached */
    int req;               /* texture index wanted, -1 = none */
    unsigned char *pix;    /* RGBA of req once decoded */
    int w, h;
    int ready;             /* pix holds req's pixels */
    int busy;              /* worker is inside a decode */
} PackDecoder;

static PackDecoder g_dec;
static SceUID g_dec_thread = -1;
static SceUID g_dec_lock = -1;

static int pack_dec_main(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    for (;;) {
        int want = -1;
        const PackStream *s = NULL;
        if (g_dec_lock >= 0) {
            sceKernelLockMutex(g_dec_lock, 1, NULL);
            if (g_dec.s && g_dec.req >= 0 && !g_dec.ready) {
                s = g_dec.s;
                want = g_dec.req;
                g_dec.busy = 1;
            }
            sceKernelUnlockMutex(g_dec_lock, 1);
        }
        if (!s || want < 0) {
            sceKernelDelayThread(2000);
            continue;
        }
        if (want >= s->ntex) {
            sceKernelDelayThread(2000);
            continue;
        }
        int iw = 0, ih = 0, comp = 0;
        unsigned char *pix = stbi_load_from_memory(
            s->data + s->tex[want].off, (int)s->tex[want].len, &iw, &ih,
            &comp, 4);
        int decoded = (pix != NULL);
        if (g_dec_lock >= 0) {
            sceKernelLockMutex(g_dec_lock, 1, NULL);
            if (pix && g_dec.req == want) {
                free(g_dec.pix);
                g_dec.pix = pix;
                g_dec.w = iw;
                g_dec.h = ih;
                g_dec.ready = 1;
                pix = NULL;
            }
            if (!g_dec.ready) g_dec.req = -1;  /* drop a failing request */
            g_dec.busy = 0;
            sceKernelUnlockMutex(g_dec_lock, 1);
        }
        pack_diag("worker stream tex %d decoded=%d", want, decoded);
        if (pix) stbi_image_free(pix);
    }
    return 0;
}

/* Ask the worker for a sheet.  A newer request replaces a pending frame; a
 * decode already in flight finishes and is discarded when it is stale. */
static void pack_dec_want(const PackStream *s, int tex)
{
    if (g_dec_lock < 0) return;
    sceKernelLockMutex(g_dec_lock, 1, NULL);
    g_dec.s = s;
    if (g_dec.req != tex) {
        g_dec.req = tex;
        g_dec.ready = 0;
        free(g_dec.pix);
        g_dec.pix = NULL;
    }
    sceKernelUnlockMutex(g_dec_lock, 1);
}

/* Take the decoded pixels of tex, if the worker has them for this stream.  The
 * owner matters: two streams must never upload each other's sheet. */
static int pack_dec_take(const PackStream *s, int tex, unsigned char **pix,
                         int *w, int *h)
{
    int got = 0;
    if (g_dec_lock < 0) return 0;
    sceKernelLockMutex(g_dec_lock, 1, NULL);
    if (g_dec.s == s && g_dec.ready && g_dec.req == tex && g_dec.pix) {
        *pix = g_dec.pix;
        *w = g_dec.w;
        *h = g_dec.h;
        g_dec.pix = NULL;
        g_dec.ready = 0;
        g_dec.req = -1;
        got = 1;
    }
    sceKernelUnlockMutex(g_dec_lock, 1);
    return got;
}

/* Called before a stream is freed: stop serving it and wait out any decode. */
static void pack_dec_detach(const PackStream *s)
{
    if (g_dec_lock < 0) return;
    for (;;) {
        int busy;
        sceKernelLockMutex(g_dec_lock, 1, NULL);
        busy = g_dec.busy;
        if (!busy) {
            if (g_dec.s == s) g_dec.s = NULL;
            if (s) {
                g_dec.req = -1;
                g_dec.ready = 0;
                free(g_dec.pix);
                g_dec.pix = NULL;
            }
            sceKernelUnlockMutex(g_dec_lock, 1);
            return;
        }
        sceKernelUnlockMutex(g_dec_lock, 1);
        sceKernelDelayThread(1000);
    }
}

static void pack_dec_start(void)
{
    if (g_dec_thread >= 0) return;
    memset(&g_dec, 0, sizeof(g_dec));
    g_dec.req = -1;
    g_dec_lock = sceKernelCreateMutex("udonge_pack_dec", 0, 0, NULL);
    if (g_dec_lock < 0) return;
    g_dec_thread = sceKernelCreateThread("udonge_pack_dec", pack_dec_main,
                                         0x10000100, 0x8000, 0,
                                         SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (g_dec_thread < 0) {
        sceKernelDeleteMutex(g_dec_lock);
        g_dec_lock = -1;
        return;
    }
    sceKernelStartThread(g_dec_thread, 0, NULL);
}

int pack_stream_frame(PackStream *s, int index, PackTexture *out)
{
    if (!s || !out || index < 0 || index >= s->naframes) return 0;
    int ti = s->aframes[index].tex;
    if (ti < 0 || ti >= s->ntex) return 0;
    int slot = -1;
    for (int i = 0; i < PACK_STREAM_CACHE; i++) {
        if (s->cache[i].gl && s->cache[i].tex == ti) { slot = i; break; }
    }
    if (slot < 0) {
        unsigned char *pix = NULL;
        int iw = 0, ih = 0;
        int have = pack_dec_take(s, ti, &pix, &iw, &ih);
        if (!have) {
            /* Nothing cached at all: the scene is opening, decode inline so the
             * first frame is not blank; otherwise keep the current drawing on
             * screen while the worker finishes the next sheet. */
            int any = 0;
            for (int i = 0; i < PACK_STREAM_CACHE; i++)
                if (s->cache[i].gl) { any = 1; break; }
            if (any) {
                pack_dec_want(s, ti);
                unsigned long bt = 0;
                int best = -1;
                for (int i = 0; i < PACK_STREAM_CACHE; i++) {
                    if (s->cache[i].gl && s->cache[i].tick >= bt) {
                        bt = s->cache[i].tick;
                        best = i;
                    }
                }
                if (best >= 0) {
                    s->cache[best].tick = ++s->tick;
                    out->tex = s->cache[best].gl;
                    out->w = s->cache[best].w;
                    out->h = s->cache[best].h;
                    return 1;
                }
            }
            int comp = 0;
            pix = stbi_load_from_memory(s->data + s->tex[ti].off,
                                        (int)s->tex[ti].len, &iw, &ih, &comp, 4);
            if (!pix) return 0;
        }
        for (int i = 0; i < PACK_STREAM_CACHE; i++) {
            if (!s->cache[i].gl) { slot = i; break; }
        }
        if (slot < 0) {
            unsigned long best = ~0UL;
            for (int i = 0; i < PACK_STREAM_CACHE; i++) {
                if (s->cache[i].tick < best) { best = s->cache[i].tick; slot = i; }
            }
        }
        PackTexture t;
        memset(&t, 0, sizeof(t));
#ifdef UDONGE_PREVIEW
        unsigned long long t0 = sceKernelGetProcessTimeWide();
#endif
        int uploaded = upload_texture(&t, iw, ih, pix);
#ifdef UDONGE_PREVIEW
        pack_diag("stream frame %d tex %d: %s %dx%d upload=%lluus", index,
                  ti, have ? "worker" : "inline", iw, ih,
                  sceKernelGetProcessTimeWide() - t0);
#endif
        stbi_image_free(pix);
        /* Keep the last good cached frame if this upload failed; otherwise a
         * temporary allocation failure becomes a black H/game-over frame. */
        if (!uploaded) return 0;
        if (s->cache[slot].gl) glDeleteTextures(1, &s->cache[slot].gl);
        s->cache[slot].gl = t.tex;
        s->cache[slot].tex = ti;
        s->cache[slot].w = t.w;
        s->cache[slot].h = t.h;
    }
    s->cache[slot].tick = ++s->tick;
    out->tex = s->cache[slot].gl;
    out->w = s->cache[slot].w;
    out->h = s->cache[slot].h;
    /* The next frame is due in one clip frame (~83 ms at 12 fps): give the
     * worker that whole window to decode it. */
    if (g_dec_thread >= 0) {
        int nt = s->aframes[(index + 1) % s->naframes].tex;
        if (nt >= 0 && nt < s->ntex) pack_dec_want(s, nt);
    }
    return 1;
}

unsigned long long pack_texture_bytes_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz <= 16) { fclose(f); return 0; }
    rewind(f);
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(buf); return 0;
    }
    fclose(f);
    const unsigned char *p = buf, *end = buf + sz;
    unsigned long long total = 0;
    int ok = 1;
    if ((size_t)(end - p) < 12 || memcmp(p, "UDPK", 4) != 0) { free(buf); return 0; }
    p += 4;
    (void)rd_u32(&p, end, &ok);
    unsigned int ntex = rd_u32(&p, end, &ok);
    if (!ok || ntex > 2048) { free(buf); return 0; }
    for (unsigned int i = 0; i < ntex; i++) {
        if (p >= end) { free(buf); return 0; }
        unsigned int nl = *p++;
        if ((size_t)(end - p) < nl + 12) { free(buf); return 0; }
        p += nl;
        unsigned int w = rd_u32(&p, end, &ok);
        unsigned int h = rd_u32(&p, end, &ok);
        unsigned int blen = rd_u32(&p, end, &ok);
        if (!ok || (size_t)(end - p) < blen || w > 4096 || h > 4096) {
            free(buf); return 0;
        }
        total += (unsigned long long)w * h * 4ull;
        p += blen;
    }
    free(buf);
    return total;
}

/* Largest single sheet in a pack file, in bytes (w*h*4), by walking only the
 * header.  The stage loader uses it to decide whether the resident effect
 * sheets have to be released for the upload; it never loads the pack body. */
unsigned int pack_largest_sheet_bytes(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char b[4];
    if (fread(b, 1, 4, f) != 4 || memcmp(b, "UDPK", 4) != 0) {
        fclose(f);
        return 0;
    }
    unsigned int max = 0;
    if (fread(b, 1, 4, f) != 4) { fclose(f); return 0; }    /* version */
    if (fread(b, 1, 4, f) != 4) { fclose(f); return 0; }
    unsigned int ntex = (unsigned)b[0] | ((unsigned)b[1] << 8) |
                        ((unsigned)b[2] << 16) | ((unsigned)b[3] << 24);
    if (ntex > 2048) { fclose(f); return 0; }
    for (unsigned int i = 0; i < ntex; i++) {
        int nl = fgetc(f);
        if (nl < 0 || fseek(f, nl, SEEK_CUR) != 0) { fclose(f); return 0; }
        unsigned char hdr[12];
        if (fread(hdr, 1, 12, f) != 12) { fclose(f); return 0; }
        unsigned int w = (unsigned)hdr[0] | ((unsigned)hdr[1] << 8) |
                         ((unsigned)hdr[2] << 16) | ((unsigned)hdr[3] << 24);
        unsigned int h = (unsigned)hdr[4] | ((unsigned)hdr[5] << 8) |
                         ((unsigned)hdr[6] << 16) | ((unsigned)hdr[7] << 24);
        unsigned int blen = (unsigned)hdr[8] | ((unsigned)hdr[9] << 8) |
                            ((unsigned)hdr[10] << 16) | ((unsigned)hdr[11] << 24);
        if (w == 0 || h == 0 || w > 4096 || h > 4096) { fclose(f); return 0; }
        if (w * h * 4u > max) max = w * h * 4u;
        if (fseek(f, (long)blen, SEEK_CUR) != 0) { fclose(f); return 0; }
    }
    fclose(f);
    return max;
}

/* One sheet's location inside the pack, used to upload the largest sheets
 * first (see upload_sheets). */
typedef struct {
    unsigned int off, len, area;
} TexSheet;

/* ---- stage sheet decode pool -------------------------------------------
 * A stage pack is 5-11 MiB of PNG that decodes to 68 MiB of RGBA, and the
 * decode is the longest part of a stage load on the physical Vita.  Two
 * workers decode the next sheets into RAM while the render thread uploads the
 * current one.  The pixels, texture indices and largest-first upload order are
 * unchanged.  The in-flight decoded sheets are capped at 24 MiB, so the two
 * largest Stage 2 sheets (10.34 and 9.71 MiB) decode together and a third
 * waits until the render thread frees one.  If the threads cannot start,
 * upload_sheets() falls back to its serial loop. */
#define STAGE_DEC_WORKERS 2
#define STAGE_DEC_BUDGET (24ull * 1024ull * 1024ull)

typedef struct {
    const unsigned char *data;
    const TexSheet *sheet;
    const unsigned int *torder;
    unsigned int ntex;
    unsigned int next;
    unsigned long long inflight;
    unsigned long long budget;
    int stop;
    SceUID lock;
    int job[STAGE_DEC_WORKERS];
    unsigned char *pix[STAGE_DEC_WORKERS];
    int w[STAGE_DEC_WORKERS];
    int h[STAGE_DEC_WORKERS];
    int done[STAGE_DEC_WORKERS];
    int ok[STAGE_DEC_WORKERS];
} StageDecode;

static StageDecode g_stage_dec;

static int stage_dec_main(SceSize args, void *argp)
{
    StageDecode *d = &g_stage_dec;
    (void)args;
    (void)argp;
    for (;;) {
        int slot = -1;
        unsigned int k = 0;
        sceKernelLockMutex(d->lock, 1, NULL);
        if (d->stop) {
            sceKernelUnlockMutex(d->lock, 1);
            break;
        }
        for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
            if (d->job[i] < 0) { slot = i; break; }
        }
        if (slot >= 0 && d->next < d->ntex) {
            unsigned int ti = d->torder[d->next];
            unsigned long long bytes =
                (unsigned long long)d->sheet[ti].area * 4ull;
            if (d->inflight == 0 || d->inflight + bytes <= d->budget) {
                k = d->next++;
                d->inflight += bytes;
                d->job[slot] = (int)k;
                d->done[slot] = 0;
                d->ok[slot] = 0;
            } else {
                slot = -1;
            }
        } else {
            slot = -1;
        }
        sceKernelUnlockMutex(d->lock, 1);
        if (slot < 0) {
            sceKernelDelayThread(1000);
            continue;
        }
        unsigned int ti = d->torder[k];
        int iw = 0, ih = 0, comp = 0;
        unsigned char *pix = stbi_load_from_memory(
            d->data + d->sheet[ti].off, (int)d->sheet[ti].len,
            &iw, &ih, &comp, 4);
        sceKernelLockMutex(d->lock, 1, NULL);
        d->pix[slot] = pix;
        d->w[slot] = iw;
        d->h[slot] = ih;
        d->ok[slot] = pix != NULL && iw > 0 && ih > 0;
        d->done[slot] = 1;
        sceKernelUnlockMutex(d->lock, 1);
    }
    return 0;
}

/* The pack stores these tables as raw float runs straight after the PNG
 * blobs, so their address inside s->data is aligned only by luck: Stage 1
 * happens to land on a 4-byte boundary, Stage 2 lands three bytes off and its
 * first floor query aborts on an unaligned float load.  Copy them into
 * aligned storage and own that copy instead of pointing into the pack. */
static float *rd_f32_block(const unsigned char **p, const unsigned char *end,
                           unsigned int count, int *ok)
{
    if (!ok || !*ok) return NULL;
    if ((size_t)(end - *p) < (size_t)count * sizeof(float)) { *ok = 0; return NULL; }
    float *out = (float *)malloc(((size_t)count ? (size_t)count : 1) * sizeof(float));
    if (!out) { *ok = 0; return NULL; }
    memcpy(out, *p, (size_t)count * sizeof(float));
    *p += (size_t)count * sizeof(float);
    return out;
}

/* Upload a pack's sheets into the GL pool, largest first.  The pool is shared
 * with the resident UI and actor art, so taking the big sheets while the
 * largest blocks are still whole (a stage layer can reach 1666x1627) keeps a
 * later one from failing after a dozen small sheets have split the space.
 * Texture indices, draw order and the pixels are unchanged; only the upload
 * order is.  The table is walked twice: once to record each sheet's offset and
 * area, once to upload it.  On success *pp is advanced past the last blob.
 * Shared by pack_load() and pack_stage_gl_reload() so both paths obey it. */
static int upload_sheets(Stage *s, const unsigned char **pp,
                         const unsigned char *end, unsigned int ntex)
{
    TexSheet *sheet = NULL;
    unsigned int *torder = NULL;
    const unsigned char *p = *pp;
    int ok = 1, rc = 0;
    if (ntex) {
        sheet = (TexSheet *)malloc((size_t)ntex * sizeof(TexSheet));
        torder = (unsigned int *)malloc((size_t)ntex * sizeof(unsigned int));
        if (!sheet || !torder) goto done;
    }
    for (unsigned int i = 0; i < ntex; i++) {
        if (p >= end) goto done;
        unsigned int nl = *p++;
        if ((size_t)(end - p) < nl) goto done;
        p += nl;
        unsigned int w = rd_u32(&p, end, &ok);
        unsigned int h = rd_u32(&p, end, &ok);
        unsigned int blen = rd_u32(&p, end, &ok);
        if (!ok || (size_t)(end - p) < blen || w == 0 || h == 0 || w > 4096 ||
            h > 4096)
            goto done;
        sheet[i].off = (unsigned int)(p - s->data);
        sheet[i].len = blen;
        sheet[i].area = w * h;
        torder[i] = i;
        p += blen;
    }
    for (unsigned int i = 1; i < ntex; i++) {
        unsigned int key = torder[i];
        unsigned int j = i;
        while (j > 0 && sheet[torder[j - 1]].area < sheet[key].area) {
            torder[j] = torder[j - 1];
            j--;
        }
        torder[j] = key;
    }
    /* Decode on two workers while the render thread uploads.  The serial loop
     * below stays as the fallback when the threads cannot start. */
    if (ntex > 1) {
        StageDecode *d = &g_stage_dec;
        memset(d, 0, sizeof(*d));
        d->data = s->data;
        d->sheet = sheet;
        d->torder = torder;
        d->ntex = ntex;
        d->budget = STAGE_DEC_BUDGET;
        d->lock = sceKernelCreateMutex("udonge_stage_dec", 0, 0, NULL);
        if (d->lock >= 0) {
            SceUID th[STAGE_DEC_WORKERS];
            int started = 0;
            for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
                d->job[i] = -1;
                th[i] = -1;
            }
            for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
                th[i] = sceKernelCreateThread("udonge_stage_dec",
                                              stage_dec_main, 0x10000100,
                                              0x8000, 0,
                                              SCE_KERNEL_CPU_MASK_USER_ALL,
                                              NULL);
                if (th[i] < 0) break;
                if (sceKernelStartThread(th[i], 0, NULL) < 0) {
                    sceKernelDeleteThread(th[i]);
                    th[i] = -1;
                    break;
                }
                started++;
            }
            if (started == STAGE_DEC_WORKERS) {
                int all = 1;
                for (unsigned int k = 0; k < ntex && all; k++) {
                    int slot = -1;
                    for (;;) {
                        sceKernelLockMutex(d->lock, 1, NULL);
                        for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
                            if (d->job[i] == (int)k && d->done[i]) {
                                slot = i;
                                break;
                            }
                        }
                        sceKernelUnlockMutex(d->lock, 1);
                        if (slot >= 0) break;
                        sceKernelDelayThread(1000);
                    }
                    sceKernelLockMutex(d->lock, 1, NULL);
                    unsigned char *pix = d->pix[slot];
                    int iw = d->w[slot], ih = d->h[slot];
                    int good = d->ok[slot];
                    d->pix[slot] = NULL;
                    sceKernelUnlockMutex(d->lock, 1);
                    unsigned int i = torder[k];
                    unsigned long long bytes =
                        (unsigned long long)sheet[i].area * 4ull;
                    if (g_pack_diag)
                        pack_diag("sheet %u/%u: tex %u blob=%u area=%u",
                                  k, ntex, i, sheet[i].len, sheet[i].area);
                    int uploaded = 0;
                    if (good) {
                        if (g_pack_diag)
                            pack_diag("tex %u: decoded %dx%d", i, iw, ih);
                        uploaded = upload_texture(&s->tex[i], iw, ih, pix);
                    }
                    if (pix) stbi_image_free(pix);
                    /* Hold the slot until the upload is done, so the budget
                     * counts the render thread's sheet too. */
                    sceKernelLockMutex(d->lock, 1, NULL);
                    d->inflight -= bytes;
                    d->job[slot] = -1;
                    sceKernelUnlockMutex(d->lock, 1);
                    if (!uploaded) {
                        all = 0;
                        break;
                    }
                }
                sceKernelLockMutex(d->lock, 1, NULL);
                d->stop = 1;
                sceKernelUnlockMutex(d->lock, 1);
                for (int i = 0; i < started; i++) {
                    sceKernelWaitThreadEnd(th[i], NULL, NULL);
                    sceKernelDeleteThread(th[i]);
                }
                for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
                    if (d->pix[i]) {
                        stbi_image_free(d->pix[i]);
                        d->pix[i] = NULL;
                    }
                }
                sceKernelDeleteMutex(d->lock);
                d->lock = -1;
                if (all) {
                    *pp = p;
                    rc = 1;
                }
                goto done;
            }
            /* Thread creation failed: stop any worker that did start and use
             * the serial loop. */
            sceKernelLockMutex(d->lock, 1, NULL);
            d->stop = 1;
            sceKernelUnlockMutex(d->lock, 1);
            for (int i = 0; i < started; i++) {
                sceKernelWaitThreadEnd(th[i], NULL, NULL);
                sceKernelDeleteThread(th[i]);
            }
            for (int i = 0; i < STAGE_DEC_WORKERS; i++) {
                if (d->pix[i]) {
                    stbi_image_free(d->pix[i]);
                    d->pix[i] = NULL;
                }
            }
            sceKernelDeleteMutex(d->lock);
            d->lock = -1;
        }
    }
    for (unsigned int k = 0; k < ntex; k++) {
        unsigned int i = torder[k];
        int iw = 0, ih = 0, comp = 0;
        if (g_pack_diag)
            pack_diag("sheet %u/%u: tex %u blob=%u area=%u", k, ntex, i,
                      sheet[i].len, sheet[i].area);
        unsigned char *pix = stbi_load_from_memory(s->data + sheet[i].off,
                                                   (int)sheet[i].len, &iw, &ih,
                                                   &comp, 4);
        if (!pix) goto done;
        if (g_pack_diag) pack_diag("tex %u: decoded %dx%d", i, iw, ih);
        if (!upload_texture(&s->tex[i], iw, ih, pix)) {
            stbi_image_free(pix);
            goto done;
        }
        stbi_image_free(pix);
    }
    *pp = p;
    rc = 1;
done:
    free(sheet);
    free(torder);
    return rc;
}

int pack_load(Stage *s, const char *path)
{
    if (!s) return 0;
    /* Callers normally release the stage first, but pack_load() memsets the
     * Stage: reloading onto a live one would leak its data, textures and the
     * two float tables below. */
    if (s->data || s->tex) pack_free(s);
    memset(s, 0, sizeof(*s));
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz <= 16 || sz > 64 * 1024 * 1024) { fclose(f); return 0; }
    rewind(f);
    s->data = (unsigned char *)malloc((size_t)sz);
    if (!s->data) { fclose(f); return 0; }
    if (fread(s->data, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(s->data); s->data = NULL; return 0;
    }
    fclose(f);
    s->size = (unsigned int)sz;

    const unsigned char *p = s->data;
    const unsigned char *end = s->data + sz;
    int ok = 1;
    if (memcmp(p, "UDPK", 4) != 0) goto fail;
    p += 4;
    unsigned int version = rd_u32(&p, end, &ok);
    if (!ok || version < 1 || version > 6) goto fail;

    unsigned int ntex = rd_u32(&p, end, &ok);
    if (!ok || ntex > 2048) goto fail;
    s->tex = (PackTexture *)calloc(ntex ? ntex : 1, sizeof(PackTexture));
    if (!s->tex) goto fail;
    s->ntex = (int)ntex;
    if (!upload_sheets(s, &p, end, ntex)) goto fail;

    unsigned int nch = rd_u32(&p, end, &ok);
    if (!ok || nch > 512) goto fail;
    s->chars = (CharSprite *)calloc(nch ? nch : 1, sizeof(CharSprite));
    if (!s->chars) goto fail;
    s->nchars = (int)nch;
    for (unsigned int i = 0; i < nch; i++) {
        if (p + 2 + 4 + 8 > end) goto fail;
        unsigned short cid = (unsigned short)(p[0] | (p[1] << 8));
        p += 2;
        int ctex = (int)rd_u32(&p, end, &ok);
        float cw = rd_f32(&p, end, &ok);
        float ch = rd_f32(&p, end, &ok);
        if (ctex < 0 || ctex >= (int)ntex) goto fail;
        s->chars[i].id = cid;
        s->chars[i].tex = ctex;
        s->chars[i].w = cw;
        s->chars[i].h = ch;
    }

    if (version >= 2) {
        unsigned int nclips = rd_u32(&p, end, &ok);
        if (!ok || nclips > 512) goto fail;
        s->clips = (AnimClip *)calloc(nclips ? nclips : 1, sizeof(AnimClip));
        if (!s->clips) goto fail;
        s->naframes = 0;
        for (unsigned int ci = 0; ci < nclips; ci++) {
            if (p >= end) goto fail;
            unsigned int nl = *p++;
            if (nl >= sizeof(s->clips[ci].name) || (size_t)(end - p) < nl) goto fail;
            memcpy(s->clips[ci].name, p, nl);
            s->clips[ci].name[nl] = '\0';
            p += nl;
            s->clips[ci].fps = rd_f32(&p, end, &ok);
            s->clips[ci].loop = (int)rd_u32(&p, end, &ok);
            unsigned int nf = rd_u32(&p, end, &ok);
            if (!ok || nf > 2048 || s->naframes + (int)nf > 8192) goto fail;
            int new_total = s->naframes + (int)nf;
            AnimFrame *grown = (AnimFrame *)realloc(s->aframes,
                                                    (size_t)new_total * sizeof(AnimFrame));
            if (!grown) goto fail;
            s->aframes = grown;
            s->clips[ci].first = s->naframes;
            s->clips[ci].count = (int)nf;
            for (unsigned int fi = 0; fi < nf; fi++) {
                int ftex = (int)rd_u32(&p, end, &ok);
                float fw = rd_f32(&p, end, &ok);
                float fh = rd_f32(&p, end, &ok);
                if (!ok || ftex < 0 || ftex >= (int)ntex) goto fail;
                s->aframes[s->naframes].tex = ftex;
                s->aframes[s->naframes].w = fw;
                s->aframes[s->naframes].h = fh;
                s->naframes++;
            }
        }
        s->nclips = (int)nclips;
    }

    unsigned int nq = rd_u32(&p, end, &ok);
    if (!ok || nq > 20000) goto fail;
    s->quads = (Quad *)calloc(nq ? nq : 1, sizeof(Quad));
    if (!s->quads) goto fail;
    s->nquads = (int)nq;
    for (unsigned int i = 0; i < nq; i++) {
        if (p + 4 + 4 + 9 * 4 + 4 > end) goto fail;
        Quad *q = &s->quads[i];
        q->tex = (int)rd_u32(&p, end, &ok);
        if (q->tex < 0 || q->tex >= (int)ntex) goto fail;
        q->order = (int)rd_u32(&p, end, &ok);
        q->cx = rd_f32(&p, end, &ok);
        q->cy = rd_f32(&p, end, &ok);
        q->w = rd_f32(&p, end, &ok);
        q->h = rd_f32(&p, end, &ok);
        q->angle = rd_f32(&p, end, &ok);
        q->u0 = rd_f32(&p, end, &ok);
        q->v0 = rd_f32(&p, end, &ok);
        q->u1 = rd_f32(&p, end, &ok);
        q->v1 = rd_f32(&p, end, &ok);
        q->r = *p++;
        q->g = *p++;
        q->b = *p++;
        q->a = *p++;
    }

    s->cell = rd_f32(&p, end, &ok);
    s->gw = (int)rd_u32(&p, end, &ok);
    s->gh = (int)rd_u32(&p, end, &ok);
    s->ox = rd_f32(&p, end, &ok);
    s->oy = rd_f32(&p, end, &ok);
    s->grid_bytes = rd_u32(&p, end, &ok);
    if (!ok || s->cell <= 0.0f || s->gw <= 0 || s->gh <= 0) goto fail;
    if ((size_t)(end - p) < s->grid_bytes) goto fail;
    s->grid = p;
    p += s->grid_bytes;
    s->gy_max = s->oy + (float)s->gh * s->cell;

    unsigned int nsp = rd_u32(&p, end, &ok);
    if (!ok || nsp > 4096) goto fail;
    s->spawns = (Spawn *)calloc(nsp ? nsp : 1, sizeof(Spawn));
    if (!s->spawns) goto fail;
    s->nspawns = (int)nsp;
    for (unsigned int i = 0; i < nsp; i++) {
        if (p + 1 + 2 + (version >= 3 ? 16 : 8) > end) goto fail;
        s->spawns[i].type = *p++;
        s->spawns[i].eid = (int)(p[0] | (p[1] << 8));
        p += 2;
        s->spawns[i].x = rd_f32(&p, end, &ok);
        s->spawns[i].y = rd_f32(&p, end, &ok);
        if (version >= 3) {
            s->spawns[i].w = rd_f32(&p, end, &ok);
            s->spawns[i].h = rd_f32(&p, end, &ok);
        } else {
            s->spawns[i].w = s->spawns[i].h = 0.0f;
        }
    }
    for (int i = 0; i < 4; i++) s->bounds[i] = rd_f32(&p, end, &ok);
    if (!ok) goto fail;

    if (version >= 4) {
        unsigned int nseg = rd_u32(&p, end, &ok);
        if (!ok || nseg > 4096) goto fail;
        s->noneway_seg = (int)nseg;
        s->oneway_seg = rd_f32_block(&p, end, nseg * 4, &ok);
        if (!ok) goto fail;
    }
    if (version >= 5) {
        s->fg_x0 = rd_f32(&p, end, &ok);
        s->fg_step = rd_f32(&p, end, &ok);
        unsigned int nfg = rd_u32(&p, end, &ok);
        if (!ok || nfg == 0 || nfg > 20000 || s->fg_step <= 0.0f ||
            (size_t)(end - p) < (size_t)nfg * 4)
            goto fail;
        s->nfg_floor = (int)nfg;
        s->fg_floor = rd_f32_block(&p, end, nfg, &ok);
        if (!ok) goto fail;
    }
    if (version >= 6) {
        unsigned int ncover = rd_u32(&p, end, &ok);
        if (!ok || ncover > 1024) goto fail;
        s->ncover = (int)ncover;
        s->cover_counts = (int *)calloc(ncover ? ncover : 1, sizeof(int));
        if (!s->cover_counts) goto fail;
        unsigned int total = 0;
        for (unsigned int i = 0; i < ncover; i++) {
            unsigned int nvert = rd_u32(&p, end, &ok);
            if (!ok || nvert < 3 || nvert > 16384 || total + nvert > 65536)
                goto fail;
            s->cover_counts[i] = (int)nvert;
            total += nvert;
        }
        s->cover_pts = (float *)malloc((size_t)total * 2 * sizeof(float));
        if (!s->cover_pts) goto fail;
        for (unsigned int i = 0; i < total * 2; i++) {
            s->cover_pts[i] = rd_f32(&p, end, &ok);
            if (!ok) goto fail;
        }
    }

    /* sort background quads by sorting order, stable-ish */
    for (int i = 1; i < s->nquads; i++) {
        Quad key = s->quads[i];
        int j = i - 1;
        while (j >= 0 && s->quads[j].order > key.order) {
            s->quads[j + 1] = s->quads[j];
            j--;
        }
        s->quads[j + 1] = key;
    }
    return 1;

fail:
    pack_free(s);
    return 0;
}

void pack_release_clip_textures(Stage *s, const char *drop_prefix_a,
                                const char *drop_prefix_b)
{
    if (!s || !s->tex || s->ntex <= 0) return;
    unsigned char *keep = (unsigned char *)calloc((size_t)s->ntex, 1);
    if (!keep) return;
    for (int i = 0; i < s->nchars; i++) {
        int t = s->chars[i].tex;
        if (t >= 0 && t < s->ntex) keep[t] = 1;
    }
    for (int i = 0; i < s->nquads; i++) {
        int t = s->quads[i].tex;
        if (t >= 0 && t < s->ntex) keep[t] = 1;
    }
    for (int ci = 0; ci < s->nclips; ci++) {
        const char *n = s->clips[ci].name;
        int drop = (drop_prefix_a && strncmp(n, drop_prefix_a,
                                             strlen(drop_prefix_a)) == 0) ||
                   (drop_prefix_b && strncmp(n, drop_prefix_b,
                                             strlen(drop_prefix_b)) == 0);
        if (drop) continue;
        int first = s->clips[ci].first;
        int count = s->clips[ci].count;
        for (int f = first; f < first + count && f < s->naframes; f++) {
            int t = s->aframes[f].tex;
            if (t >= 0 && t < s->ntex) keep[t] = 1;
        }
    }
    for (int i = 0; i < s->ntex; i++) {
        if (keep[i] || !s->tex[i].tex) continue;
        glDeleteTextures(1, &s->tex[i].tex);
        s->tex[i].tex = 0;
        s->tex[i].w = s->tex[i].h = 0;
    }
    free(keep);
}

/* Re-uploads the sheets of clips matching the prefixes after
 * pack_release_clip_textures() freed them.  The file buffer keeps every PNG
 * blob, so the sheet table is re-walked from s->data and only the missing
 * handles are decoded.  The red-slime H is drawn from these player clips and
 * played as a black screen once the stage trim had released them. */
int pack_reload_clip_textures(Stage *s, const char *prefix_a,
                              const char *prefix_b)
{
    if (!s || !s->data || !s->tex || s->ntex <= 0) return 0;
    const unsigned char *p = s->data;
    const unsigned char *end = s->data + s->size;
    int ok = 1;
    if ((size_t)(end - p) < 12 || memcmp(p, "UDPK", 4) != 0) return 0;
    p += 4;
    (void)rd_u32(&p, end, &ok);
    unsigned int ntex = rd_u32(&p, end, &ok);
    if (!ok || ntex > 2048 || (int)ntex > s->ntex) return 0;
    unsigned char *want = (unsigned char *)calloc((size_t)ntex, 1);
    unsigned int *off = (unsigned int *)calloc((size_t)ntex, sizeof(unsigned int));
    unsigned int *len = (unsigned int *)calloc((size_t)ntex, sizeof(unsigned int));
    if (!want || !off || !len) { free(want); free(off); free(len); return 0; }
    for (unsigned int i = 0; i < ntex; i++) {
        if (p >= end) goto done;
        unsigned int nl = *p++;
        if ((size_t)(end - p) < nl) goto done;
        p += nl;
        unsigned int w = rd_u32(&p, end, &ok);
        unsigned int h = rd_u32(&p, end, &ok);
        unsigned int blen = rd_u32(&p, end, &ok);
        if (!ok || (size_t)(end - p) < blen || w == 0 || h == 0) goto done;
        off[i] = (unsigned int)(p - s->data);
        len[i] = blen;
        p += blen;
    }
    for (int ci = 0; ci < s->nclips; ci++) {
        const char *n = s->clips[ci].name;
        int match = (prefix_a && strncmp(n, prefix_a, strlen(prefix_a)) == 0) ||
                    (prefix_b && strncmp(n, prefix_b, strlen(prefix_b)) == 0);
        if (!match) continue;
        int first = s->clips[ci].first;
        int count = s->clips[ci].count;
        for (int f = first; f < first + count && f < s->naframes; f++) {
            int t = s->aframes[f].tex;
            if (t >= 0 && t < (int)ntex) want[t] = 1;
        }
    }
    int uploaded = 0;
    for (unsigned int i = 0; i < ntex; i++) {
        if (!want[i] || s->tex[i].tex) continue;
        int iw = 0, ih = 0, comp = 0;
        unsigned char *pix = stbi_load_from_memory(s->data + off[i],
                                                   (int)len[i], &iw, &ih,
                                                   &comp, 4);
        if (!pix) continue;
        if (upload_texture(&s->tex[i], iw, ih, pix)) uploaded++;
        stbi_image_free(pix);
    }
    free(want);
    free(off);
    free(len);
    return uploaded;

done:
    free(want);
    free(off);
    free(len);
    return 0;
}

/* Inverse of pack_release_clip_textures for the shared actor bank: keep only
 * the textures used by clips with keep_prefix (gameplay bullets and the
 * Stage-2 web) and free the gallery/H drawings that a stage does not need. */
void pack_keep_clip_textures(Stage *s, const char *keep_prefix_a,
                             const char *keep_prefix_b)
{
    if (!s || !s->tex || s->ntex <= 0) return;
    unsigned char *keep = (unsigned char *)calloc((size_t)s->ntex, 1);
    if (!keep) return;
    size_t plen_a = keep_prefix_a ? strlen(keep_prefix_a) : 0;
    size_t plen_b = keep_prefix_b ? strlen(keep_prefix_b) : 0;
    for (int ci = 0; ci < s->nclips; ci++) {
        const char *n = s->clips[ci].name;
        int match = (plen_a && strncmp(n, keep_prefix_a, plen_a) == 0) ||
                    (plen_b && strncmp(n, keep_prefix_b, plen_b) == 0);
        if (!match) continue;
        int first = s->clips[ci].first;
        int count = s->clips[ci].count;
        for (int f = first; f < first + count && f < s->naframes; f++) {
            int t = s->aframes[f].tex;
            if (t >= 0 && t < s->ntex) keep[t] = 1;
        }
    }
    for (int i = 0; i < s->ntex; i++) {
        if (keep[i] || !s->tex[i].tex) continue;
        glDeleteTextures(1, &s->tex[i].tex);
        s->tex[i].tex = 0;
        s->tex[i].w = s->tex[i].h = 0;
    }
    free(keep);
}

void pack_free(Stage *s)
{
    if (!s) return;
    if (s->tex) {
        for (int i = 0; i < s->ntex; i++) {
            if (s->tex[i].tex) glDeleteTextures(1, &s->tex[i].tex);
        }
    }
    free(s->oneway_seg);
    free(s->fg_floor);
    free(s->cover_pts);
    free(s->cover_counts);
    free(s->tex);
    free(s->chars);
    free(s->aframes);
    free(s->clips);
    free(s->quads);
    free(s->spawns);
    free(s->data);
    memset(s, 0, sizeof(*s));
}

void pack_stage_gl_unload(Stage *s)
{
    if (!s || !s->tex) return;
    for (int i = 0; i < s->ntex; i++) {
        if (s->tex[i].tex) {
            glDeleteTextures(1, &s->tex[i].tex);
            s->tex[i].tex = 0;
        }
    }
}

int pack_stage_gl_reload(Stage *s)
{
    #define RELOAD_FAIL() do { \
        for (int j = 0; j < s->ntex; j++) { \
            if (s->tex[j].tex) glDeleteTextures(1, &s->tex[j].tex); \
            s->tex[j].tex = 0; \
        } \
        return 0; \
    } while (0)
    if (!s || !s->data || !s->tex || s->ntex <= 0) return 0;
    const unsigned char *p = s->data;
    const unsigned char *end = s->data + s->size;
    int ok = 1;
    if ((size_t)(end - p) < 8 || memcmp(p, "UDPK", 4) != 0) return 0;
    p += 4;
    unsigned int version = rd_u32(&p, end, &ok);
    unsigned int ntex = rd_u32(&p, end, &ok);
    if (!ok || version < 1 || version > 6 || ntex != (unsigned int)s->ntex)
        return 0;
    /* Same largest-first policy as the initial load: this runs when a capture
     * or H scene gives the pool back, which is the tightest it ever gets. */
    if (!upload_sheets(s, &p, end, ntex)) RELOAD_FAIL();
    #undef RELOAD_FAIL
    return 1;
}

/* SurinukeHit is an open EdgeCollider2D.  The authored segment is the exact
 * platform surface; a bullet or a falling player should meet that line, not a
 * rasterised 6 cm strip above it. */
static int oneway_hit_point(const Stage *s, float x, float y)
{
    const float *v = s->oneway_seg;
    for (int i = 0; i < s->noneway_seg; i++, v += 4) {
        float x0 = v[0], y0 = v[1], x1 = v[2], y1 = v[3];
        float dx = x1 - x0, dy = y1 - y0;
        float L2 = dx * dx + dy * dy;
        if (L2 < 1e-8f) continue;
        float t = ((x - x0) * dx + (y - y0) * dy) / L2;
        if (t < 0.0f || t > 1.0f) continue;
        float d = fabsf(dy * (x - x0) - dx * (y - y0)) / sqrtf(L2);
        if (d <= 0.04f) return 1;
    }
    return 0;
}

static int oneway_hit_box(const Stage *s, float x0, float y0, float x1, float y1)
{
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
    const float *v = s->oneway_seg;
    for (int i = 0; i < s->noneway_seg; i++, v += 4) {
        /* Liang-Barsky segment/AABB clip. */
        float ax = v[0], ay = v[1];
        float dx = v[2] - ax, dy = v[3] - ay;
        float p[4] = { -dx, dx, -dy, dy };
        float q[4] = { ax - x0, x1 - ax, ay - y0, y1 - ay };
        float t0 = 0.0f, t1 = 1.0f;
        int ok = 1;
        for (int k = 0; k < 4; k++) {
            if (fabsf(p[k]) < 1e-8f) {
                if (q[k] < 0.0f) { ok = 0; break; }
            } else {
                float r = q[k] / p[k];
                if (p[k] < 0.0f) {
                    if (r > t1) { ok = 0; break; }
                    if (r > t0) t0 = r;
                } else {
                    if (r < t0) { ok = 0; break; }
                    if (r < t1) t1 = r;
                }
            }
        }
        if (ok && t0 <= t1) return 1;
    }
    return 0;
}

static float oneway_top_span(const Stage *s, float x0, float x1,
                             float y_min, float y_max)
{
    float best = -100000.0f;
    const float *v = s->oneway_seg;
    for (int i = 0; i < s->noneway_seg; i++, v += 4) {
        float ax = v[0], ay = v[1], bx = v[2], by = v[3];
        float lo = ax < bx ? ax : bx;
        float hi = ax < bx ? bx : ax;
        if (hi < x0 || lo > x1) continue;
        float sx = x0 > lo ? x0 : lo;
        float ex = x1 < hi ? x1 : hi;
        if (ex < sx) continue;
        float ya, yb;
        if (fabsf(bx - ax) < 1e-6f) {
            ya = ay > by ? ay : by;
            yb = ya;
        } else {
            ya = ay + (by - ay) * (sx - ax) / (bx - ax);
            yb = ay + (by - ay) * (ex - ax) / (bx - ax);
        }
        float top = ya > yb ? ya : yb;
        if (top < y_min || top > y_max + 0.06f) continue;
        if (top > best) best = top;
    }
    return best;
}

/* One-way landing test.  A falling body may only land when its previous feet
 * were on/above the surface and the new feet reached it.  This prevents a
 * jump under a ledge (head above the line, feet below) from being caught and
 * suspended in mid-air. */
int pack_oneway_land(const Stage *s, float x0, float x1,
                     float prev_feet, float new_feet, float *top_out)
{
    if (!s->oneway_seg || s->noneway_seg <= 0) return 0;
    if (new_feet > prev_feet) return 0;
    float top = oneway_top_span(s, x0, x1, new_feet - 0.03f, prev_feet + 0.011f);
    if (top < -10000.0f) return 0;
    /* The span helper allows its own 6 cm edge skirt.  A real landing must
     * start at/above the line; do not let that tolerance lift the player. */
    if (top > prev_feet + 0.011f) return 0;
    *top_out = top;
    return 1;
}

/* FlashGuadObject.OverlapPoint: Unity returns true when the point is inside
 * any path of the PolygonCollider2D.  Ray casting with the half-open rule is
 * the same fill Unity uses for these authored, non-self-intersecting paths. */
int pack_point_in_cover(const Stage *s, float x, float y)
{
    if (!s || !s->cover_pts || !s->cover_counts || s->ncover <= 0) return 0;
    const float *pts = s->cover_pts;
    for (int i = 0; i < s->ncover; i++) {
        int n = s->cover_counts[i];
        int inside = 0;
        for (int a = 0, b = n - 1; a < n; b = a++) {
            float ax = pts[a * 2], ay = pts[a * 2 + 1];
            float bx = pts[b * 2], by = pts[b * 2 + 1];
            if (((ay > y) != (by > y)) &&
                (x < (bx - ax) * (y - ay) / (by - ay) + ax))
                inside = !inside;
        }
        if (inside) return 1;
        pts += n * 2;
    }
    return 0;
}

int pack_solid(const Stage *s, float x, float y)
{
    if (!s->grid || s->gw <= 0 || s->gh <= 0) return 0;
    int gx = (int)floorf((x - s->ox) / s->cell);
    int gy = (int)floorf((s->gy_max - y) / s->cell);
    if (gx < 0 || gy < 0 || gx >= s->gw || gy >= s->gh) return 0;
    unsigned int idx = (unsigned int)(gy * s->gw + gx);
    if ((idx >> 3) >= s->grid_bytes) return 0;
    if ((s->grid[idx >> 3] >> (idx & 7)) & 1) return 1;
    /* Bullets hit the PC Ground layer, which includes the SurinukeHit
     * platform edges; only the player's one-way movement ignores them. */
    return oneway_hit_point(s, x, y);
}

int pack_aabb_solid(const Stage *s, float x0, float y0, float x1, float y1)
{
    if (!s->grid || s->gw <= 0) return 0;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
    int gx0 = (int)floorf((x0 - s->ox) / s->cell);
    int gx1 = (int)floorf((x1 - s->ox) / s->cell);
    int gy0 = (int)floorf((s->gy_max - y1) / s->cell);
    int gy1 = (int)floorf((s->gy_max - y0) / s->cell);
    if (gx0 < 0) gx0 = 0;
    if (gy0 < 0) gy0 = 0;
    if (gx1 >= s->gw) gx1 = s->gw - 1;
    if (gy1 >= s->gh) gy1 = s->gh - 1;
    for (int gy = gy0; gy <= gy1; gy++) {
        for (int gx = gx0; gx <= gx1; gx++) {
            unsigned int idx = (unsigned int)(gy * s->gw + gx);
            if ((idx >> 3) >= s->grid_bytes) continue;
            if ((s->grid[idx >> 3] >> (idx & 7)) & 1) return 1;
        }
    }
    return 0;
}

int pack_aabb_solid_oneway(const Stage *s, float x0, float y0, float x1, float y1, int ignore_oneway)
{
    if (!s || !s->grid || s->gw <= 0 || s->gh <= 0) return 0;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
    int gx0 = (int)floorf((x0 - s->ox) / s->cell);
    int gx1 = (int)floorf((x1 - s->ox) / s->cell);
    int gy0 = (int)floorf((s->gy_max - y1) / s->cell);
    int gy1 = (int)floorf((s->gy_max - y0) / s->cell);
    if (gx0 < 0) gx0 = 0;
    if (gy0 < 0) gy0 = 0;
    if (gx1 >= s->gw) gx1 = s->gw - 1;
    if (gy1 >= s->gh) gy1 = s->gh - 1;
    for (int gy = gy0; gy <= gy1; gy++) {
        for (int gx = gx0; gx <= gx1; gx++) {
            unsigned int idx = (unsigned int)(gy * s->gw + gx);
            if ((idx >> 3) >= s->grid_bytes) continue;
            if ((s->grid[idx >> 3] >> (idx & 7)) & 1) return 1;
        }
    }
    if (!ignore_oneway && oneway_hit_box(s, x0, y0, x1, y1)) return 1;
    return 0;
}

/* v5 foreground floor line.  It is authored at 0.05 world units from the
 * continuous foreground lip minus 5 px, with foreground cut-outs/overhangs
 * and tunnel gaps removed by tools/foreground_floor.py. */
/* The foreground lip is raster art: adjacent 5 px samples often step up and
 * down by a few pixels even where the visual surface is a smooth slope.  A
 * tiny weighted average removes that pixel staircase without flattening the
 * authored ramps.  The line's storage resolution is 0.05 world units. */
static float fg_floor_sample_smooth(const Stage *s, int i)
{
    static const float w[7] = {1.0f, 2.0f, 3.0f, 4.0f, 3.0f, 2.0f, 1.0f};
    float sum = 0.0f, wsum = 0.0f;
    for (int k = -3; k <= 3; k++) {
        int j = i + k;
        if (j < 0 || j >= s->nfg_floor) continue;
        float v = s->fg_floor[j];
        if (v <= -10000.0f) continue;
        sum += v * w[k + 3];
        wsum += w[k + 3];
    }
    if (wsum <= 0.0f) return -100000.0f;
    return sum / wsum;
}

static float fg_floor_at(const Stage *s, float x)
{
    float t = (x - s->fg_x0) / s->fg_step;
    if (t <= 0.0f) t = 0.0f;
    if (t > (float)(s->nfg_floor - 1)) t = (float)(s->nfg_floor - 1);
    int i = (int)floorf(t);
    float f = t - (float)i;
    float a = fg_floor_sample_smooth(s, i);
    float b = (i + 1 < s->nfg_floor) ? fg_floor_sample_smooth(s, i + 1) : a;
    int va = a > -10000.0f, vb = b > -10000.0f;
    if (!va && !vb) return -100000.0f;
    if (!va) return b;
    if (!vb) return a;
    /* Linear interpolation between the smoothed samples keeps motion
     * continuous between the 0.05-unit storage points. */
    return a + (b - a) * f;
}

static float fg_floor_top_span(const Stage *s, float x0, float x1)
{
    if (!s || !s->fg_floor || s->nfg_floor <= 0 || s->fg_step <= 0.0f)
        return -100000.0f;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    float end = s->fg_x0 + s->fg_step * (float)(s->nfg_floor - 1);
    /* Never invent an endpoint floor outside the authored foreground span. */
    if (x0 < s->fg_x0 || x1 > end) return -100000.0f;
    /* The line is continuous; its maximum over the feet span is at one end. */
    float a = fg_floor_at(s, x0);
    float b = fg_floor_at(s, x1);
    float best = (a > b) ? a : b;
    return best > -10000.0f ? best : -100000.0f;
}

/* Highest top surface under a feet-width span, searched from y downwards.
 * Used to catch a fall before a fast frame steps through a thin floor and to
 * settle authored enemies onto the ledge their pivot belongs to. */
/* Raw authored floor: solid tiles and one-way walkways, without the v5
 * foreground-lip snap.  Used when callers need the authored surface rather
 * than the foreground-aligned player walkway. */
float pack_floor_top_raw(const Stage *s, float x0, float x1, float y, float max_drop)
{
    if (!s || !s->grid || s->gw <= 0 || s->gh <= 0) return -100000.0f;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (max_drop < 0.0f) max_drop = 0.0f;
    int gx0 = (int)floorf((x0 - s->ox) / s->cell);
    int gx1 = (int)floorf((x1 - s->ox) / s->cell);
    if (gx0 < 0) gx0 = 0;
    if (gx1 >= s->gw) gx1 = s->gw - 1;
    int gy0 = (int)floorf((s->gy_max - (y + 0.04f)) / s->cell);
    int gy1 = (int)floorf((s->gy_max - (y - max_drop)) / s->cell);
    if (gy0 < 0) gy0 = 0;
    if (gy1 >= s->gh) gy1 = s->gh - 1;
    float best = -100000.0f;
    for (int gx = gx0; gx <= gx1; gx++) {
        for (int gy = gy0; gy <= gy1; gy++) {
            unsigned int idx = (unsigned int)(gy * s->gw + gx);
            if ((idx >> 3) >= s->grid_bytes) continue;
            if (!((s->grid[idx >> 3] >> (idx & 7)) & 1)) continue;
            float top = s->gy_max - (float)gy * s->cell;
            if (top > y + 0.06f) continue;
            /* Only a surface with air immediately above is a floor. */
            int up = gy - 1;
            if (up < 0) continue;
            unsigned int ui = (unsigned int)(up * s->gw + gx);
            if ((ui >> 3) < s->grid_bytes &&
                ((s->grid[ui >> 3] >> (ui & 7)) & 1)) continue;
            if (top > best) best = top;
            break;
        }
    }
    float ow = oneway_top_span(s, x0, x1, y - max_drop, y);
    if (ow > best) best = ow;
    return best;
}

float pack_floor_top_ex(const Stage *s, float x0, float x1, float y,
                        float max_drop, int *is_foreground)
{
    if (max_drop < 0.0f) max_drop = 0.0f;
    float best = pack_floor_top_raw(s, x0, x1, y, max_drop);
    /* The authored base floor can sit up to a few pixels above or below the
     * foreground lip.  The walkway wins when it is at/above that floor and
     * close enough to be the same surface; a platform/stand more than 0.6
     * above the lip keeps its own height. */
    float fg = fg_floor_top_span(s, x0, x1);
    int chosen_fg = 0;
    if (fg > -10000.0f &&
        fg <= y + 0.06f && fg >= y - max_drop - 0.06f) {
        if (best > -10000.0f) {
            /* Prefer the walkway when it is at or above the authored floor.
             * Allowing the walkway to sit below a raw surface made an
             * elevator's one-way deck 6 cm higher than the sampled line, so
             * landings snapped into the deck instead of onto it. */
            if (fg >= best - 0.005f && fg <= best + 0.60f) {
                best = fg;
                chosen_fg = 1;
            }
        } else {
            /* No raw surface is inside the small support window.  The
             * walkway can still be the real floor when the base floor sits
             * below it, but only if a wider raw query confirms authored
             * support underneath.  foreground_floor.py retains a sample when
             * an authored top is within 0.85 below the lip and interpolates
             * short tunnel seams; probe that same band plus the 0.05 floor
             * offset.  The horizontal margin lets a narrow collision seam
             * (boss 1 has a ~0.55-unit gap) use one continuous walkway line
             * without accepting a wide interpolated pit. */
            float anchor = pack_floor_top_raw(s, x0 - 0.65f, x1 + 0.65f,
                                              fg + 0.20f, 1.10f);
            if (anchor > -10000.0f && anchor >= fg - 0.90f &&
                anchor <= fg + 0.20f && fg >= anchor - 0.20f) {
                best = fg;
                chosen_fg = 1;
            }
        }
    }
    if (is_foreground) *is_foreground = chosen_fg;
    return best;
}

float pack_floor_top(const Stage *s, float x0, float x1, float y, float max_drop)
{
    /* Shared by camera look-ahead, enemy grounding and save placement.  Keep
     * its historical clipped behavior unchanged; the player uses
     * pack_floor_top_ex so walkway-only support cannot alter those users. */
    float best = pack_floor_top_raw(s, x0, x1, y, max_drop);
    float fg = fg_floor_top_span(s, x0, x1);
    if (fg > -10000.0f && best > -10000.0f && fabsf(best - fg) <= 0.60f)
        best = fg;
    return best;
}

float pack_foreground_floor_top(const Stage *s, float x0, float x1)
{
    return fg_floor_top_span(s, x0, x1);
}

int pack_char(const Stage *s, int id, int *tex, float *w, float *h)
{
    for (int i = 0; i < s->nchars; i++) {
        if (s->chars[i].id == id) {
            if (s->chars[i].tex < 0 || s->chars[i].tex >= s->ntex) return 0;
            *tex = s->chars[i].tex;
            *w = s->chars[i].w;
            *h = s->chars[i].h;
            return 1;
        }
    }
    return 0;
}

int pack_anim(const Stage *s, const char *name, int *first, int *count,
              float *fps, int *loop)
{
    if (!s || !name) return 0;
    for (int i = 0; i < s->nclips; i++) {
        if (strcmp(s->clips[i].name, name) == 0 && s->clips[i].count > 0) {
            *first = s->clips[i].first;
            *count = s->clips[i].count;
            *fps = s->clips[i].fps > 0.01f ? s->clips[i].fps : 12.0f;
            *loop = s->clips[i].loop;
            return 1;
        }
    }
    return 0;
}

int pack_aframe(const Stage *s, int index, int *tex, float *w, float *h)
{
    if (!s || index < 0 || index >= s->naframes) return 0;
    AnimFrame *f = &s->aframes[index];
    if (f->tex < 0 || f->tex >= s->ntex) return 0;
    *tex = f->tex;
    *w = f->w;
    *h = f->h;
    return 1;
}
