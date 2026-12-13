#include "gfx.h"
#include "font8x8_basic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define SCREEN_W 960
#define SCREEN_H 544
#define VIEW_W 960
#define VIEW_H 540
#define VIEW_Y 2

static GLuint white_tex = 0;
static GLuint font_tex = 0;
static GLuint orb_tex = 0;
static GLuint glow_tex = 0;

/* Stage-2 light map: URP 2D combines the player's point light with the 86
authored 0.33-unit map lights, clamps the sum, then multiplies every stage and
actor sprite by that light.  The light map is rendered into this half-size
FBO, then drawn over the world with dst *= light. */
static int lightmap_init(void);
#define LIGHTMAP_W 480
#define LIGHTMAP_H 270
static GLuint light_fbo = 0;
static GLuint light_tex = 0;
static GLuint light_dot_tex = 0;
static int light_ready = 0;
static int light_tried = 0;
static int ready = 0;

static GLuint fade_mask_tex = 0;
static GLuint fade_prog = 0;
static GLuint fade_vbo = 0;
static GLint fade_mask_loc = -1, fade_threshold_loc = -1, fade_color_loc = -1;
static int fade_ok = 0;

/* PlayStation circle button, drawn as an 8x8 glyph in the built-in font's
 * pixel style.  It lives in the unused DEL cell so control hints can put it
 * inline with the same text colour, scale and spacing as the words.  The ring
 * is one pixel thick, matching the square button's 0x7E/0x42 border; the old
 * glyph used a two-pixel ring and read noticeably heavier beside the words. */
static const unsigned char glyph_circle[8] = {
    0x3C, 0x42, 0x81, 0x81, 0x81, 0x81, 0x42, 0x3C
};

/* PlayStation triangle button.  It replaces the otherwise unused '~' cell so
 * control hints can put the real shape inline without a second text pass.
 * A one-pixel base with slightly thicker alternating slope pixels.  At the
 * Play All triangle's integer 2x scale the base is two screen pixels; a
 * one-pixel 45-degree slope is only ~1.4 px wide and disappeared on the Vita
 * panel. */
static const unsigned char glyph_triangle[8] = {
    0x08, 0x1C, 0x14, 0x36, 0x22, 0x63, 0x7F, 0x00
};

/* PlayStation square button.  It occupies the otherwise unused SOH cell so
 * the Stage Select legend can show Square in the same built-in pixel style. */
static const unsigned char glyph_square[8] = {
    0x7E, 0x42, 0x42, 0x42, 0x42, 0x42, 0x7E, 0x00
};

/* vitaGL's default boot animation is a rotating 3D logo.  Keep the library
 * enabled, but replace that animation with a blank frame that ends as soon as
 * the first game frame is swapped. */
static GLboolean skip_vitagl_splash(const vglSplashDetails *details)
{
    ((vglSplashDetails *)details)->must_stop = GL_TRUE;
    return GL_TRUE;
}

int gfx_init(unsigned int extra_ram_bytes)
{
    /* Stage background layers are large; keep generous RAM/CDRAM texture pools.
     * vitaGL returns GL_FALSE on a normal successful init (its return value only
     * reports a resolution fallback), so it must not be treated as failure. */
    /* vitaGL always draws its commit hash over the splash, even when a custom
     * splash callback is installed.  Make that hash fully transparent so only
     * the blank splash frame remains, then the game's own splash/title shows. */
    vglSetCustomSplashscreenHashColor(0.0f, 0.0f, 0.0f, 0.0f);
    vglSetupCustomSplashscreen(NULL, NULL, skip_vitagl_splash, GL_TRUE);
    /* DMR (optional) grants a few extra MiB of main-budget headroom.  Spend
     * it on the general texture pool, capped so the total budget still fits
     * even on an install that is not in the +109 MiB memory mode. */
    /* DMR is the gate: with it the app budget is 381 MiB, split here as a
     * 96 MiB newlib heap plus a 224 MiB texture pool (4+224+32+16+8 = 284,
     * plus the 96 heap = 380, inside the 381 cap).  The heap only needs the
     * 24 MiB BGM track and stage/UI decode buffers; the pool needs Stage 1's
     * 68 MiB fit, Stage 2's 101.6 MiB fit, and Stage 3's 87.8 MiB native
     * stage plus its 4.5 MiB lean e13 and 10.8 MiB fake-boss banks.  At
     * 192 MiB the Stage 3 upload left too little for e13.  Without DMR the
     * proven 96 MiB pool is unchanged. */
    size_t ram_pool = 96u * 1024u * 1024u;
#ifndef UDONGE_POOL_MIB
#define UDONGE_POOL_MIB 224
#endif
    if (extra_ram_bytes > 0)
        ram_pool = (size_t)UDONGE_POOL_MIB * 1024u * 1024u;
    vglInitWithCustomSizes(4 * 1024 * 1024, SCREEN_W, SCREEN_H,
                           (int)ram_pool, 32 * 1024 * 1024,
                           16 * 1024 * 1024, 8 * 1024 * 1024,
                           SCE_GXM_MULTISAMPLE_NONE);
#ifdef UDONGE_PREVIEW
    {
        FILE *lf = fopen("ux0:data/Interspecies Cave/gfx.log", "w");
        if (lf) {
            fprintf(lf, "requested=%u MiB extra=%u free_ram=%.2f\n",
                    (unsigned)(ram_pool >> 20), extra_ram_bytes,
                    (double)vglMemFree(VGL_MEM_RAM) / 1048576.0);
            fclose(lf);
        }
    }
#endif
    /* Swap on vblank.  Without this the title/menu loop can present far
     * faster than the panel refresh on Vita3K, which shows up as rapid
     * bright/dark flashing and makes the intro impossible to read. */
    vglWaitVblankStart(GL_TRUE);
    if (vglMemFree(VGL_MEM_RAM) == 0) {
        return 0;
    }
    /* The PC canvas is 960x540.  The Vita panel is 960x544, so centre the
     * canvas and leave two black scanlines above and below instead of
     * stretching every sprite vertically. */
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, SCREEN_W, SCREEN_H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(0, VIEW_Y, VIEW_W, VIEW_H);
    glScissor(0, VIEW_Y, VIEW_W, VIEW_H);
    glEnable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_TEXTURE_2D);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, VIEW_W, VIEW_H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    unsigned char px[4] = {255, 255, 255, 255};
    glGenTextures(1, &white_tex);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);

    /* 128 chars, 8x8 each -> 1024x8 atlas (alpha only, white RGB) */
    unsigned char *atlas = (unsigned char *)calloc(1024 * 8 * 4, 1);
    if (!atlas) return 0;
    for (int c = 0; c < 128; c++) {
        for (int row = 0; row < 8; row++) {
            unsigned char bits = c == GFX_SQUARE_CELL
                ? glyph_square[row]
                : c == 126
                ? glyph_triangle[row]
                : c == 127
                ? glyph_circle[row]
                : (unsigned char)font8x8_basic[c][row];
            for (int col = 0; col < 8; col++) {
                if (bits & (1u << col)) {
                    int x = c * 8 + col;
                    int y = row;
                    unsigned char *p = atlas + (y * 1024 + x) * 4;
                    p[0] = p[1] = p[2] = 255;
                    p[3] = 255;
                }
            }
        }
    }
    glGenTextures(1, &font_tex);
    glBindTexture(GL_TEXTURE_2D, font_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1024, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas);
    free(atlas);
    /* Create the Enemy7 orb with the other textures, never inside a draw pass. */
    gfx_orb_texture();
    ready = 1;
    /* Build the shot glow now, not on the first muzzle flash frame. */
    (void)gfx_glow_texture();
    /* Allocate the Stage-2 light target at startup, before any stage pack or
     * NPC bank can fill the texture pools. */
    (void)lightmap_init();
    return 1;
}

void gfx_shutdown(void)
{
    if (light_fbo) glDeleteFramebuffers(1, &light_fbo);
    if (light_tex) glDeleteTextures(1, &light_tex);
    if (light_dot_tex) glDeleteTextures(1, &light_dot_tex);
    light_fbo = light_tex = light_dot_tex = 0;
    light_ready = 0;
    light_tried = 0;
    if (white_tex) glDeleteTextures(1, &white_tex);
    if (font_tex) glDeleteTextures(1, &font_tex);
    if (orb_tex) glDeleteTextures(1, &orb_tex);
    if (glow_tex) glDeleteTextures(1, &glow_tex);
    orb_tex = glow_tex = 0;
    ready = 0;
}

/* A 32x32 pixel magic orb: dark violet rim, magenta body, white-hot core and
 * a small upper-left highlight.  Nearest sampling keeps it crisp at any PPU. */
GLuint gfx_orb_texture(void)
{
    if (orb_tex) return orb_tex;
    enum { N = 32 };
    unsigned char px[N * N * 4];
    for (int y = 0; y < N; y++) {
        for (int x = 0; x < N; x++) {
            float dx = ((float)x + 0.5f) / N * 2.0f - 1.0f;
            float dy = ((float)y + 0.5f) / N * 2.0f - 1.0f;
            float d = sqrtf(dx * dx + dy * dy);
            float hl = sqrtf((dx + 0.30f) * (dx + 0.30f) +
                             (dy + 0.30f) * (dy + 0.30f));
            unsigned char *p = &px[(y * N + x) * 4];
            if (d > 1.0f) {
                p[0] = p[1] = p[2] = p[3] = 0;
                continue;
            }
            unsigned char r, g, b, a;
            if (d > 0.82f) {
                r = 70; g = 26; b = 100; a = 150;
            } else if (d > 0.58f) {
                r = 140; g = 40; b = 190; a = 235;
            } else if (d > 0.34f) {
                r = 230; g = 82; b = 238; a = 255;
            } else {
                r = 255; g = 225; b = 255; a = 255;
            }
            if (hl < 0.22f) { r = 255; g = 255; b = 255; a = 255; }
            p[0] = r; p[1] = g; p[2] = b; p[3] = a;
        }
    }
    glGenTextures(1, &orb_tex);
    glBindTexture(GL_TEXTURE_2D, orb_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, N, N, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, px);
    return orb_tex;
}

void gfx_frame_begin(void)
{
    /* Clear the whole Vita panel first so the letterbox bars are true black,
     * then restrict all rendering to the 960x540 PC canvas. */
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, SCREEN_W, SCREEN_H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(0, VIEW_Y, VIEW_W, VIEW_H);
    glScissor(0, VIEW_Y, VIEW_W, VIEW_H);
    glEnable(GL_SCISSOR_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, VIEW_W, VIEW_H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    /* Effects set additive blending while they draw.  Restore the normal UI
     * blend at the start of every frame so a leftover additive state cannot
     * make the next screen (notably the title logo) glow or double-expose. */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void gfx_frame_end(void)
{
    vglSwapBuffers(GL_FALSE);
}

void gfx_quad(GLuint tex, float cx, float cy, float w, float h, float angle,
              float u0, float v0, float u1, float v1,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    if (!ready) return;
    glBindTexture(GL_TEXTURE_2D, tex);
    glColor4ub(r, g, b, a);
    float hw = w * 0.5f;
    float hh = h * 0.5f;
    float ca = cosf(angle);
    float sa = sinf(angle);
    float xs[4] = {-hw, hw, hw, -hw};
    float ys[4] = {-hh, -hh, hh, hh};
    float us[4] = {u0, u1, u1, u0};
    float vs[4] = {v0, v0, v1, v1};
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; i++) {
        glTexCoord2f(us[i], vs[i]);
        glVertex2f(cx + xs[i] * ca - ys[i] * sa, cy + xs[i] * sa + ys[i] * ca);
    }
    glEnd();
}

void gfx_quad_alpha_ramp(GLuint tex, float cx, float cy, float w, float h,
                         float angle, float u0, float v0, float u1, float v1,
                         unsigned char r, unsigned char g, unsigned char b,
                         float y0, float y1,
                         unsigned char a0, unsigned char a1)
{
    if (!ready) return;
    glBindTexture(GL_TEXTURE_2D, tex);
    float hw = w * 0.5f;
    float hh = h * 0.5f;
    float ca = cosf(angle);
    float sa = sinf(angle);
    float xs[4] = {-hw, hw, hw, -hw};
    float ys[4] = {-hh, -hh, hh, hh};
    float us[4] = {u0, u1, u1, u0};
    float vs[4] = {v0, v0, v1, v1};
    float span = y1 - y0;
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; i++) {
        float vy = cy + xs[i] * sa + ys[i] * ca;
        float t = span > 0.0001f ? (vy - y0) / span : (vy >= y1 ? 1.0f : 0.0f);
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        unsigned char a = (unsigned char)((float)a0 +
                          ((float)a1 - (float)a0) * t + 0.5f);
        glColor4ub(r, g, b, a);
        glTexCoord2f(us[i], vs[i]);
        glVertex2f(cx + xs[i] * ca - ys[i] * sa, vy);
    }
    glEnd();
}

void gfx_rect(float x, float y, float w, float h,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    gfx_quad(white_tex, x + w * 0.5f, y + h * 0.5f, w, h, 0.0f, 0, 0, 1, 1, r, g, b, a);
}

/* Soft radial white source for additive light glows.  The alpha is a
 * smoothstepped linear ramp: the PC 2D point light uses a linear 0.5 falloff,
 * and the smooth edge removes the visible cut-off a raw linear ramp leaves. */
GLuint gfx_glow_texture(void)
{
    if (!ready) return 0;
    if (glow_tex) return glow_tex;
    enum { GS = 128 };
    unsigned char *pix = (unsigned char *)malloc(GS * GS * 4);
    if (!pix) return 0;
    for (int y = 0; y < GS; y++) {
        for (int x = 0; x < GS; x++) {
            float dx = (float)x + 0.5f - GS * 0.5f;
            float dy = (float)y + 0.5f - GS * 0.5f;
            float d = sqrtf(dx * dx + dy * dy) / (GS * 0.5f);
            float f = d >= 1.0f ? 0.0f : 1.0f - d;
            /* Smoothstep keeps the linear light ramp but hides its hard
             * outer edge; it is still 0.5 at half radius, unlike a squared
             * falloff that made the big circle collapse to the star. */
            f = f * f * (3.0f - 2.0f * f);
            unsigned char *p = pix + ((size_t)y * GS + x) * 4;
            p[0] = p[1] = p[2] = 255;
            p[3] = (unsigned char)(f * 255.0f + 0.5f);
        }
    }
    glGenTextures(1, &glow_tex);
    glBindTexture(GL_TEXTURE_2D, glow_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GS, GS, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pix);
    free(pix);
    return glow_tex;
}

static float cave_light_one(float d, float inner, float outer)
{
    if (outer <= inner) return 0.0f;
    if (d <= inner) return 1.0f;
    if (d >= outer) return 0.0f;
    return (outer - d) / (outer - inner);
}

void gfx_cave_light(float cx, float cy, float inner, float outer, float strength)
{
    if (!ready || strength <= 0.0f) return;
    if (strength > 1.0f) strength = 1.0f;
    float rmax = outer;
    if (rmax <= inner) return;
    enum { RINGS = 20, SEGS = 64 };
    static float circle_x[SEGS + 1], circle_y[SEGS + 1];
    static int circle_ready;
    if (!circle_ready) {
        for (int k = 0; k <= SEGS; k++) {
            float t = (float)k * (2.0f * (float)M_PI) / (float)SEGS;
            circle_x[k] = cosf(t);
            circle_y[k] = sinf(t);
        }
        circle_ready = 1;
    }
    glDisable(GL_TEXTURE_2D);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    /* URP's falloff lookup at falloffIntensity 0.5 has exponent 1, so the
     * light is linear between its radii.  Draw 1 - light as black vertex
     * alpha: the sprite is multiplied by the light exactly as the lit sprite
     * shader does. */
    for (int i = 0; i < RINGS; i++) {
        float r0 = rmax * (float)i / (float)RINGS;
        float r1 = rmax * (float)(i + 1) / (float)RINGS;
        float f0 = cave_light_one(r0, inner, outer);
        float f1 = cave_light_one(r1, inner, outer);
        unsigned char a0 = (unsigned char)((1.0f - f0) * strength * 255.0f + 0.5f);
        unsigned char a1 = (unsigned char)((1.0f - f1) * strength * 255.0f + 0.5f);
        glBegin(GL_TRIANGLE_STRIP);
        for (int k = 0; k <= SEGS; k++) {
            glColor4ub(0, 0, 0, a0);
            glVertex2f(cx + circle_x[k] * r0, cy + circle_y[k] * r0);
            glColor4ub(0, 0, 0, a1);
            glVertex2f(cx + circle_x[k] * r1, cy + circle_y[k] * r1);
        }
        glEnd();
    }
    /* Beyond the outer radius the light is zero; cover the rest of the screen. */
    unsigned char a_out = (unsigned char)(strength * 255.0f + 0.5f);
    glBegin(GL_TRIANGLE_STRIP);
    for (int k = 0; k <= SEGS; k++) {
        glColor4ub(0, 0, 0, a_out);
        glVertex2f(cx + circle_x[k] * rmax, cy + circle_y[k] * rmax);
        glVertex2f(cx + circle_x[k] * 4096.0f, cy + circle_y[k] * 4096.0f);
    }
    glEnd();
    glEnable(GL_TEXTURE_2D);
    glColor4ub(255, 255, 255, 255);
}

/* Build the half-resolution light map target and the shared 0.66-unit bulb
 * dot.  The dot alpha is the authored Light2D falloff: inner 0, outer 0.33,
 * falloffIntensity 0.5 (linear), so its value is 1 - d/33 at 100 ppu. */
static int lightmap_init(void)
{
    if (light_tried) return light_ready;
    light_tried = 1;

    unsigned char *dot = (unsigned char *)calloc(66 * 66 * 4, 1);
    if (!dot) return 0;
    for (int y = 0; y < 66; y++) {
        for (int x = 0; x < 66; x++) {
            float dx = (float)x + 0.5f - 33.0f;
            float dy = (float)y + 0.5f - 33.0f;
            float d = sqrtf(dx * dx + dy * dy);
            float f = d <= 33.0f ? 1.0f - d / 33.0f : 0.0f;
            if (d < 1.0f) f = 1.0f;
            unsigned char a = (unsigned char)(f * 255.0f + 0.5f);
            unsigned char *p = dot + (y * 66 + x) * 4;
            p[0] = p[1] = p[2] = 255;
            p[3] = a;
        }
    }
    glGenTextures(1, &light_dot_tex);
    glBindTexture(GL_TEXTURE_2D, light_dot_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 66, 66, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, dot);
    free(dot);

    glGenTextures(1, &light_tex);
    glBindTexture(GL_TEXTURE_2D, light_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, LIGHTMAP_W, LIGHTMAP_H, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    glGenFramebuffers(1, &light_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, light_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, light_tex, 0);
    light_ready = glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
                  GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    return light_ready;
}

int gfx_lightmap_begin(void)
{
    if (!ready || !lightmap_init()) return 0;
    glBindFramebuffer(GL_FRAMEBUFFER, light_fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, LIGHTMAP_W, LIGHTMAP_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, VIEW_W, VIEW_H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glDisable(GL_TEXTURE_2D);
    glColor4ub(255, 255, 255, 255);
    return 1;
}

void gfx_lightmap_circle(float cx, float cy, float inner, float outer,
                         float strength)
{
    if (!ready || strength <= 0.0f || outer <= inner) return;
    if (strength > 1.0f) strength = 1.0f;
    enum { RINGS = 20, SEGS = 64 };
    static float cxv[SEGS + 1], cyv[SEGS + 1];
    static int built;
    if (!built) {
        for (int k = 0; k <= SEGS; k++) {
            float t = (float)k * (2.0f * (float)M_PI) / (float)SEGS;
            cxv[k] = cosf(t);
            cyv[k] = sinf(t);
        }
        built = 1;
    }
    glDisable(GL_TEXTURE_2D);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    for (int i = 0; i < RINGS; i++) {
        float r0 = outer * (float)i / (float)RINGS;
        float r1 = outer * (float)(i + 1) / (float)RINGS;
        float f0 = cave_light_one(r0, inner, outer);
        float f1 = cave_light_one(r1, inner, outer);
        unsigned char a0 = (unsigned char)(f0 * strength * 255.0f + 0.5f);
        unsigned char a1 = (unsigned char)(f1 * strength * 255.0f + 0.5f);
        glBegin(GL_TRIANGLE_STRIP);
        for (int k = 0; k <= SEGS; k++) {
            glColor4ub(255, 255, 255, a0);
            glVertex2f(cx + cxv[k] * r0, cy + cyv[k] * r0);
            glColor4ub(255, 255, 255, a1);
            glVertex2f(cx + cxv[k] * r1, cy + cyv[k] * r1);
        }
        glEnd();
    }
    glEnable(GL_TEXTURE_2D);
}

void gfx_lightmap_dot(float cx, float cy)
{
    if (!ready || !light_ready) return;
    gfx_quad(light_dot_tex, cx, cy, 66.0f, 66.0f, 0, 0, 0, 1, 1,
             255, 255, 255, 255);
}

void gfx_lightmap_end(void)
{
    if (!ready) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, VIEW_Y, VIEW_W, VIEW_H);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, VIEW_Y, VIEW_W, VIEW_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, VIEW_W, VIEW_H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_BLEND);
    /* dst *= light.  The light map stores the clamped sum of the player
     * light and every authored bulb light, exactly like URP 2D's combined
     * light texture.  The texture's top row was rendered at view-space y=0,
     * which is v=1 in the framebuffer. */
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, light_tex);
    glColor4ub(255, 255, 255, 255);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 1); glVertex2f(0, 0);
    glTexCoord2f(1, 1); glVertex2f(VIEW_W, 0);
    glTexCoord2f(1, 0); glVertex2f(VIEW_W, VIEW_H);
    glTexCoord2f(0, 0); glVertex2f(0, VIEW_H);
    glEnd();
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
}

void gfx_scissor(float x, float y, float w, float h)
{
    if (!ready) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VIEW_W) w = VIEW_W - x;
    if (y + h > VIEW_H) h = VIEW_H - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    glScissor((GLint)x, VIEW_Y + (GLint)(VIEW_H - (y + h)),
              (GLsizei)w, (GLsizei)h);
}

void gfx_scissor_reset(void)
{
    if (!ready) return;
    glScissor(0, VIEW_Y, VIEW_W, VIEW_H);
}

float gfx_text_width(const char *s, float scale)
{
    if (!s) return 0;
    float maxw = 0, w = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') { if (w > maxw) maxw = w; w = 0; }
        else w += 8.0f * scale;
    }
    return w > maxw ? w : maxw;
}

void gfx_text(float x, float y, const char *s, float scale,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    if (!s || !ready) return;
    float cx = x, cy = y;
    glBindTexture(GL_TEXTURE_2D, font_tex);
    glColor4ub(r, g, b, a);
    glBegin(GL_QUADS);
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n') { cx = x; cy += 10.0f * scale; continue; }
        /* SOH is the injected Square button cell, not a control byte. */
        if (c != GFX_SQUARE_CELL && (c < 32 || c > 127)) c = '?';
        float u0 = (float)(c * 8) / 1024.0f;
        float u1 = u0 + 8.0f / 1024.0f;
        float x0 = cx, y0 = cy;
        float x1 = cx + 8.0f * scale, y1 = cy + 8.0f * scale;
        glTexCoord2f(u0, 0.0f); glVertex2f(x0, y0);
        glTexCoord2f(u1, 0.0f); glVertex2f(x1, y0);
        glTexCoord2f(u1, 1.0f); glVertex2f(x1, y1);
        glTexCoord2f(u0, 1.0f); glVertex2f(x0, y1);
        cx += 8.0f * scale;
    }
    glEnd();
}

/* Same built-in font, but with independent horizontal/vertical scale.  The PC
 * menu uses a 12 px pixel font scaled to ~24 px: tall but narrow glyphs. */
float gfx_text_width2(const char *s, float sx, float sy)
{
    if (!s) return 0;
    (void)sy;
    float maxw = 0, w = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') { if (w > maxw) maxw = w; w = 0; }
        else w += 8.0f * sx;
    }
    return w > maxw ? w : maxw;
}

void gfx_text2(float x, float y, const char *s, float sx, float sy,
               unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    if (!s || !ready) return;
    float cx = x, cy = y;
    glBindTexture(GL_TEXTURE_2D, font_tex);
    glColor4ub(r, g, b, a);
    glBegin(GL_QUADS);
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n') { cx = x; cy += 10.0f * sy; continue; }
        /* SOH is the injected Square button cell, not a control byte. */
        if (c != GFX_SQUARE_CELL && (c < 32 || c > 127)) c = '?';
        float u0 = (float)(c * 8) / 1024.0f;
        float u1 = u0 + 8.0f / 1024.0f;
        float x0 = cx, y0 = cy;
        float x1 = cx + 8.0f * sx, y1 = cy + 8.0f * sy;
        glTexCoord2f(u0, 0.0f); glVertex2f(x0, y0);
        glTexCoord2f(u1, 0.0f); glVertex2f(x1, y0);
        glTexCoord2f(u1, 1.0f); glVertex2f(x1, y1);
        glTexCoord2f(u0, 1.0f); glVertex2f(x0, y1);
        cx += 8.0f * sx;
    }
    glEnd();
}

void gfx_triangle(float x0, float y0, float x1, float y1, float x2, float y2,
                  unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    if (!ready) return;
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glColor4ub(r, g, b, a);
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0.5f, 0.5f); glVertex2f(x0, y0);
    glTexCoord2f(0.5f, 0.5f); glVertex2f(x1, y1);
    glTexCoord2f(0.5f, 0.5f); glVertex2f(x2, y2);
    glEnd();
}

/* The PC fade is a full-screen UI pass:
 *   alpha = maskAlpha - (2 * Range - 1)
 *   discard when alpha - 0.001 < 0
 * The mask is the original 1024x512 TileFade texture, repacked as the red
 * channel so it can live in the VPK as an RGB PNG.  Rendering it with a
 * shader keeps the rounded cell edges and per-pixel alpha that the old 8x8
 * square approximation could not reproduce. */
static GLuint compile_fade_shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof(log), &n, log);
        fprintf(stderr, "fade shader compile failed: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

int gfx_fade_init(GLuint mask_tex)
{
    if (!ready || !mask_tex || fade_ok) return fade_ok;
    static const char *vs =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main(){\n"
        "  v_uv = a_uv;\n"
        "  gl_Position = vec4(a_pos.x * 2.0 - 1.0, 1.0 - a_pos.y * 2.0, 0.0, 1.0);\n"
        "}\n";
    static const char *fs =
        "precision mediump float;\n"
        "uniform sampler2D u_mask;\n"
        "uniform float u_threshold;\n"
        "uniform vec3 u_color;\n"
        "varying vec2 v_uv;\n"
        "void main(){\n"
        "  float a = texture2D(u_mask, v_uv).r - u_threshold;\n"
        "  if (a - 0.001 < 0.0) discard;\n"
        "  gl_FragColor = vec4(u_color, a);\n"
        "}\n";
    GLuint v = compile_fade_shader(GL_VERTEX_SHADER, vs);
    GLuint f = compile_fade_shader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    fade_prog = glCreateProgram();
    glAttachShader(fade_prog, v);
    glAttachShader(fade_prog, f);
    glBindAttribLocation(fade_prog, 0, "a_pos");
    glBindAttribLocation(fade_prog, 1, "a_uv");
    glLinkProgram(fade_prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint linked = 0;
    glGetProgramiv(fade_prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        GLsizei n = 0;
        glGetProgramInfoLog(fade_prog, sizeof(log), &n, log);
        fprintf(stderr, "fade shader link failed: %s\n", log);
        glDeleteProgram(fade_prog);
        fade_prog = 0;
        return 0;
    }
    fade_mask_tex = mask_tex;
    glBindTexture(GL_TEXTURE_2D, fade_mask_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    fade_mask_loc = glGetUniformLocation(fade_prog, "u_mask");
    fade_threshold_loc = glGetUniformLocation(fade_prog, "u_threshold");
    fade_color_loc = glGetUniformLocation(fade_prog, "u_color");
    static const float verts[] = {
        0.0f, 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f
    };
    glGenBuffers(1, &fade_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, fade_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    fade_ok = (fade_mask_loc >= 0 && fade_threshold_loc >= 0);
    return fade_ok;
}

int gfx_fade_ready(void) { return ready && fade_ok; }

void gfx_fade_draw(float threshold, int white)
{
    if (!gfx_fade_ready()) return;
    glUseProgram(fade_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, fade_mask_tex);
    glUniform1i(fade_mask_loc, 0);
    glUniform1f(fade_threshold_loc, threshold);
    glUniform3f(fade_color_loc, white ? 1.0f : 0.0f, white ? 1.0f : 0.0f,
                white ? 1.0f : 0.0f);
    glBindBuffer(GL_ARRAY_BUFFER, fade_vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void *)(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
}

/* StageClear's White object is a UI Mask.  Its BackWhite image is a soft
 * oval, so a scissor rectangle cannot reproduce the clip: the shadow and the
 * black StageClear title must be discarded wherever the mask alpha is zero. */
static GLuint mask_prog, mask_vbo;
static GLint mask_art_loc = -1, mask_mask_loc = -1, mask_color_loc = -1;
static int mask_ok;

typedef struct {
    float x, y, u, v, mu, mv;
} MaskVertex;

static int gfx_mask_init(void)
{
    if (mask_ok) return 1;
    static const char *vs =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "attribute vec2 a_mask;\n"
        "varying vec2 v_uv;\n"
        "varying vec2 v_mask;\n"
        "void main(){\n"
        "  v_uv = a_uv;\n"
        "  v_mask = a_mask;\n"
        "  gl_Position = vec4(a_pos.x * 2.0 - 1.0, 1.0 - a_pos.y * 2.0, 0.0, 1.0);\n"
        "}\n";
    static const char *fs =
        "precision mediump float;\n"
        "uniform sampler2D u_art;\n"
        "uniform sampler2D u_mask;\n"
        "uniform vec4 u_color;\n"
        "varying vec2 v_uv;\n"
        "varying vec2 v_mask;\n"
        "void main(){\n"
        "  if (v_mask.x < 0.0 || v_mask.y < 0.0 ||\n"
        "      v_mask.x > 1.0 || v_mask.y > 1.0) discard;\n"
        "  if (texture2D(u_mask, v_mask).a < 0.003) discard;\n"
        "  vec4 c = texture2D(u_art, v_uv);\n"
        "  gl_FragColor = vec4(c.rgb * u_color.rgb, c.a * u_color.a);\n"
        "}\n";
    GLuint v = compile_fade_shader(GL_VERTEX_SHADER, vs);
    GLuint f = compile_fade_shader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    mask_prog = glCreateProgram();
    glAttachShader(mask_prog, v);
    glAttachShader(mask_prog, f);
    glBindAttribLocation(mask_prog, 0, "a_pos");
    glBindAttribLocation(mask_prog, 1, "a_uv");
    glBindAttribLocation(mask_prog, 2, "a_mask");
    glLinkProgram(mask_prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint linked = 0;
    glGetProgramiv(mask_prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        GLsizei n = 0;
        glGetProgramInfoLog(mask_prog, sizeof(log), &n, log);
        fprintf(stderr, "mask shader link failed: %s\n", log);
        glDeleteProgram(mask_prog);
        mask_prog = 0;
        return 0;
    }
    mask_art_loc = glGetUniformLocation(mask_prog, "u_art");
    mask_mask_loc = glGetUniformLocation(mask_prog, "u_mask");
    mask_color_loc = glGetUniformLocation(mask_prog, "u_color");
    glGenBuffers(1, &mask_vbo);
    mask_ok = mask_art_loc >= 0 && mask_mask_loc >= 0 && mask_color_loc >= 0;
    return mask_ok;
}

void gfx_masked_quad(GLuint mask_tex, GLuint art_tex,
                     float x, float y, float w, float h,
                     float mx, float my, float mw, float mh,
                     unsigned char r, unsigned char g, unsigned char b,
                     unsigned char a)
{
    if (!ready || !mask_tex || !art_tex || mw <= 0.0f || mh <= 0.0f) return;
    if (!gfx_mask_init()) return;
    MaskVertex verts[4] = {
        {x,     y,     0.0f, 0.0f, (x - mx) / mw,     (y - my) / mh},
        {x + w, y,     1.0f, 0.0f, (x + w - mx) / mw, (y - my) / mh},
        {x,     y + h, 0.0f, 1.0f, (x - mx) / mw,     (y + h - my) / mh},
        {x + w, y + h, 1.0f, 1.0f, (x + w - mx) / mw, (y + h - my) / mh},
    };
    for (int i = 0; i < 4; i++) {
        verts[i].x /= VIEW_W;
        verts[i].y /= VIEW_H;
    }
    glUseProgram(mask_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, art_tex);
    glUniform1i(mask_art_loc, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, mask_tex);
    glUniform1i(mask_mask_loc, 1);
    glUniform4f(mask_color_loc, r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
    glBindBuffer(GL_ARRAY_BUFFER, mask_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(MaskVertex), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(MaskVertex),
                          (void *)(2 * sizeof(float)));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(MaskVertex),
                          (void *)(4 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
    glActiveTexture(GL_TEXTURE0);
}
