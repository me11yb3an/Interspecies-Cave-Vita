#ifndef UDONGE_GFX_H
#define UDONGE_GFX_H

#include <vitaGL.h>

/* Built-in control glyph cells in gfx_text's 8x8 atlas.  The square lives in
 * the SOH cell, which gfx_text treats as a glyph rather than a control byte. */
#define GFX_SQUARE_CELL    1
#define GFX_GLYPH_CIRCLE   "\x7f"
#define GFX_GLYPH_SQUARE   "\x01"

int  gfx_init(unsigned int extra_ram_bytes);
void gfx_shutdown(void);
void gfx_frame_begin(void);
void gfx_frame_end(void);
void gfx_quad(GLuint tex, float cx, float cy, float w, float h, float angle,
              float u0, float v0, float u1, float v1,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a);
/* A textured quad whose alpha ramps vertically in screen space: a0 at and
 * above y0, a1 at and below y1.  Used to feather a foreground edge. */
void gfx_quad_alpha_ramp(GLuint tex, float cx, float cy, float w, float h,
                         float angle, float u0, float v0, float u1, float v1,
                         unsigned char r, unsigned char g, unsigned char b,
                         float y0, float y1,
                         unsigned char a0, unsigned char a1);
void gfx_rect(float x, float y, float w, float h,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a);
/* Multiply-darkening for the PC player's 2D point light: transparent inside
 * `inner`, opaque black past `outer`, linear between (URP falloff 0.5). */
void gfx_cave_light(float cx, float cy, float inner, float outer, float strength);
/* Stage-2 combined light map: begin an offscreen additive light pass, add the
 * player circle and authored bulb dots, then multiply the world by the
 * resulting light.  Returns 0 when the FBO is unavailable. */
int  gfx_lightmap_begin(void);
void gfx_lightmap_circle(float cx, float cy, float inner, float outer,
                         float strength);
void gfx_lightmap_dot(float cx, float cy);
void gfx_lightmap_end(void);
/* Restrict drawing to a UI-space rectangle, then restore the full 960x540
 * canvas.  Used for the PC GameUIView HP mask. */
void gfx_scissor(float x, float y, float w, float h);
void gfx_scissor_reset(void);
void gfx_text(float x, float y, const char *s, float scale,
              unsigned char r, unsigned char g, unsigned char b, unsigned char a);
float gfx_text_width(const char *s, float scale);
void gfx_text2(float x, float y, const char *s, float sx, float sy,
               unsigned char r, unsigned char g, unsigned char b, unsigned char a);
float gfx_text_width2(const char *s, float sx, float sy);
void gfx_triangle(float x0, float y0, float x1, float y1, float x2, float y2,
                   unsigned char r, unsigned char g, unsigned char b, unsigned char a);
/* Enemy7's BomBullet: a small pixel magic orb, generated once so the attack
 * does not reuse the spider/WhiteMon web projectile. */
GLuint gfx_orb_texture(void);
/* Generated soft radial white texture for additive light glows. */
GLuint gfx_glow_texture(void);
/* Exact PC TileFade pass: samples the 1024x512 fade mask and applies
 * alpha = mask - threshold with the PC shader's 0.001 cutout. */
int  gfx_fade_init(GLuint mask_tex);
void gfx_fade_draw(float threshold, int white);
int  gfx_fade_ready(void);
/* Draw art through a Mask: the mask sprite's alpha is used as a stencil, as
 * Unity UI Mask does for the StageClear White/BackWhite hierarchy. */
void gfx_masked_quad(GLuint mask_tex, GLuint art_tex,
                     float x, float y, float w, float h,
                     float mx, float my, float mw, float mh,
                     unsigned char r, unsigned char g, unsigned char b,
                     unsigned char a);

#endif
