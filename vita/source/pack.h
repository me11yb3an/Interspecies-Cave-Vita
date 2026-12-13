#ifndef UDONGE_PACK_H
#define UDONGE_PACK_H

#include <vitaGL.h>

typedef struct {
    GLuint tex;
    int w, h;
} PackTexture;

typedef struct {
    int tex;
    int order;
    float cx, cy, w, h, angle;
    float u0, v0, u1, v1;
    unsigned char r, g, b, a;
} Quad;

typedef struct {
    int id;          /* 0 = player, otherwise enemy id */
    int tex;
    float w, h;      /* native world size */
} CharSprite;

typedef struct {
    int tex;
    float w, h;      /* native world size of this drawing */
} AnimFrame;

typedef struct {
    char name[40];
    int first;
    int count;
    float fps;
    int loop;
} AnimClip;

typedef struct {
    int type;        /* 0 player, 1 enemy, 2 goal, 3 heal, 4 breakable wall,
                        5 fake-Udonge point, 6 save, 7 red flash, 8 boss
                        camera, 9 boss trigger, 10 boss wall, 12 scene move */
    int eid;
    float x, y;
    float w, h;      /* trigger or collider extents for special spawns */
} Spawn;

typedef struct {
    unsigned char *data;
    unsigned int size;
    PackTexture *tex;
    int ntex;
    CharSprite *chars;
    int nchars;
    AnimFrame *aframes;
    int naframes;
    AnimClip *clips;
    int nclips;
    Quad *quads;
    int nquads;
    float cell;
    int gw, gh;
    float ox, oy, gy_max;
    const unsigned char *grid;
    unsigned int grid_bytes;
    /* SurinukeHit / PlatformEffector2D surfaces, stored as the authored
     * world-space line segments.  The player ignores these when moving up or
     * sideways and lands on their exact slope height when falling.
     * Owned: pack_load() copies these two float tables out of the pack into
     * aligned storage (the pack puts them straight after variable-length PNG
     * blobs, so Stage 2 landed three bytes off a 4-byte boundary and every
     * unaligned float load aborted) and pack_free() releases them.  Do not
     * point them back into s->data. */
    float *oneway_seg;
    int noneway_seg;
    /* v5: foreground-aligned floor samples.  y is the base floor (foreground
     * lip - 5 px), or -10000 where there is no foreground floor.  Used only
     * near the authored floor so platforms/stands keep their own height.
     * Owned, same as oneway_seg. */
    float *fg_floor;
    int nfg_floor;
    float fg_x0, fg_step;
    /* v6: FlashGuadObject polygon paths in world space.  Hypnosis is blocked
     * only while the player's body core is inside one of these paths. */
    float *cover_pts;
    int *cover_counts;
    int ncover;
    Spawn *spawns;
    int nspawns;
    float bounds[4];
} Stage;

/* Lazy per-frame gallery/H-scene pack.  The original drawings are large
 * (up to 960x540); decoding every frame of an 84-frame scene at once would
 * not fit Vita texture memory.  This keeps the PNG blobs in RAM and uploads
 * only the few frames currently being shown, at their native resolution. */
/* Eight slots (644x533 RGBA = 1.37 MB each, ~11 MB worst case) hold the whole
 * six-frame spider/Mon loss loop; with four, two frames were evicted and
 * re-decoded every loop at ~51 ms.  The long CGs (WhiteMon 10: 74 frames, red
 * slime 9: 84) cannot fit any cache - pack.c decodes their next sheet on a
 * worker thread instead, so a cache miss only costs an upload (~5 ms). */
#define PACK_STREAM_CACHE 8
typedef struct {
    unsigned int off, len;
    int w, h;
} PackStreamTex;

typedef struct {
    GLuint gl;
    int tex;
    int w, h;
    unsigned long tick;
} PackStreamSlot;

typedef struct {
    unsigned char *data;
    unsigned int size;
    PackStreamTex *tex;
    int ntex;
    AnimFrame *aframes;
    int naframes;
    AnimClip *clips;
    int nclips;
    PackStreamSlot cache[PACK_STREAM_CACHE];
    unsigned long tick;
} PackStream;

int  pack_stream_open(PackStream *s, const char *path);
void pack_stream_close(PackStream *s);
int  pack_stream_anim(const PackStream *s, const char *name, int *first,
                      int *count, float *fps, int *loop);
int  pack_stream_frame(PackStream *s, int index, PackTexture *out);

int pack_load(Stage *s, const char *path);
/* Preview builds only: log each texture upload of the next pack load. */
void pack_set_diag(int on);
/* Free the GPU textures used only by clips whose names start with one of the
 * two prefixes.  Frame indices stay valid (the slots are zeroed), so the
 * remaining clips continue to draw without reindexing. */
/* Re-uploads the textures of clips matching the prefixes after
 * pack_release_clip_textures() freed them; the PNG blobs stay in s->data.
 * Returns the number of sheets uploaded. */
int pack_reload_clip_textures(Stage *s, const char *prefix_a,
                              const char *prefix_b);
void pack_release_clip_textures(Stage *s, const char *drop_prefix_a,
                                const char *drop_prefix_b);
/* Inverse: keep only textures used by clips with one of the two prefixes and
 * free the rest (the shared actor bank keeps bullets and the Stage-2 web). */
void pack_keep_clip_textures(Stage *s, const char *keep_prefix_a,
                             const char *keep_prefix_b);
/* Sum of the RGBA texture bytes a pack will upload, read from its headers
 * without decoding the PNG blobs.  Used to reject a native NPC bank before
 * glTexImage2D starts failing in a full pool. */
unsigned long long pack_texture_bytes_file(const char *path);
/* Largest single sheet (w*h*4) in a pack, from its headers only.  The stage
 * loader uses it to decide whether the resident UI effect sheets must be
 * released for the upload. */
unsigned int pack_largest_sheet_bytes(const char *path);
int  pack_load_texture_file(const char *path, PackTexture *t);
/* Full-quality splash art.  The Vita package installer validates PNG assets
 * and rejects truecolour ones, so the splash pool ships as raw RGB instead:
 * "RGB1", u16 width, u16 height, u32 zero, then width*height*3 bytes.  The
 * layout is fixed by tools/make_livearea.py; there is no PNG to validate. */
int  pack_load_rgb_file(const char *path, PackTexture *t);
void pack_free(Stage *s);
/* Keep the packed stage bytes, quads and collision but release/re-upload the
 * VRAM textures while a full-screen H scene needs the texture memory. */
void pack_stage_gl_unload(Stage *s);
int  pack_stage_gl_reload(Stage *s);
int  pack_solid(const Stage *s, float x, float y);
int  pack_aabb_solid(const Stage *s, float x0, float y0, float x1, float y1);
int pack_aabb_solid_oneway(const Stage *s, float x0, float y0, float x1, float y1,
                           int ignore_oneway);
int pack_point_in_cover(const Stage *s, float x, float y);
int pack_oneway_land(const Stage *s, float x0, float x1,
                     float prev_feet, float new_feet, float *top_out);
float pack_floor_top(const Stage *s, float x0, float x1, float y, float max_drop);
/* Walkway-aware floor query used by the player.  Unlike pack_floor_top, it
 * may return the foreground line even when no raw surface is in the immediate
 * query window, but only when a wider raw probe confirms authored support
 * below it, and never when the walkway sits below the raw surface.  It also
 * reports whether the result is the foreground walkway, so the player can
 * distinguish a continuous walkway rise from an overhead one-way platform. */
float pack_floor_top_ex(const Stage *s, float x0, float x1, float y,
                        float max_drop, int *is_foreground);
float pack_floor_top_raw(const Stage *s, float x0, float x1, float y, float max_drop);
float pack_foreground_floor_top(const Stage *s, float x0, float x1);
int  pack_char(const Stage *s, int id, int *tex, float *w, float *h);
int  pack_anim(const Stage *s, const char *name, int *first, int *count,
               float *fps, int *loop);
int  pack_aframe(const Stage *s, int index, int *tex, float *w, float *h);

#endif
