/* sgl.h - software OpenGL ES 2.0 for the NBT emulator (internal header) */
#ifndef SGL_H
#define SGL_H
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdint.h>
#include "sgl_shader.h"

#define SGL_MAX_OBJ     4096    /* textures, buffers, framebuffers, renderbuffers */
#define SGL_MAX_PROG    512
#define SGL_MAX_SHADER  1024
#define SGL_MAX_ATTR    16
#define SGL_MAX_UNITS   16
#define SGL_MAX_VARY    16      /* sgl_v4 slots */
#define SGL_MAX_UNI     128     /* uniform locations per program */

typedef struct {               /* texture or renderbuffer storage, level 0 only */
    int w, h;
    GLenum ifmt;               /* GL_RGBA, GL_RGB, GL_ALPHA, GL_LUMINANCE, GL_LUMINANCE_ALPHA, GL_DEPTH_COMPONENT16, ... */
    uint32_t *px;              /* RGBA8 (r in low byte), row 0 = bottom (GL convention) */
    float *depth;              /* depth renderbuffers */
    uint8_t *stencil;
    unsigned ver;              /* content version (global epoch), changes on every upload/realloc/render */
    unsigned hver, chash;      /* content hash, valid while hver == ver (draw cache) */
} sgl_image;

typedef struct {
    int used; GLenum target;
    sgl_image img;
    GLenum min, mag, wraps, wrapt;
} sgl_texture;

typedef struct { int used; GLsizeiptr size; uint8_t *data; } sgl_buffer;

typedef struct { int used; GLenum type; const sgl_shader_entry *e; int deleted; } sgl_shader;

typedef struct {               /* one uniform location */
    char name[64]; int type, count;
    int voff, foff;            /* float offset in vertex / fragment uniform block, -1 if absent */
    int index;                 /* array element of this location */
} sgl_uniloc;

typedef struct {
    int used, linked;
    GLuint vs, fs;
    const sgl_shader_entry *ve, *fe;
    float *vu, *fu;            /* uniform blocks */
    sgl_uniloc loc[SGL_MAX_UNI]; int nloc;
    int attr_slot[SGL_MAX_ATTR];       /* GL attribute location -> vertex shader attribute slot (-1 unused) */
    char bound_attr[SGL_MAX_ATTR][64]; /* glBindAttribLocation names */
    int vary_map[SGL_MAX_VARY];        /* fragment varying slot -> vertex varying slot */
    int nvary;                          /* number of slots the fragment shader reads */
} sgl_program;

typedef struct { int used; GLenum attach_type[3]; GLuint attach[3]; } sgl_framebuffer;   /* 0 color 1 depth 2 stencil */
typedef struct { int used; sgl_image img; } sgl_renderbuffer;

typedef struct {
    int enabled, size, normalized, stride; GLenum type;
    GLuint buffer; const void *ptr;
    float cur[4];
} sgl_attrib;

typedef struct {
    sgl_image *color; float *depth; uint8_t *stencil; int w, h;
} sgl_target;

typedef struct sgl_ctx {
    GLenum error;
    sgl_texture tex[SGL_MAX_OBJ]; sgl_buffer buf[SGL_MAX_OBJ]; sgl_shader sh[SGL_MAX_SHADER];
    sgl_program prog[SGL_MAX_PROG]; sgl_framebuffer fb[SGL_MAX_OBJ]; sgl_renderbuffer rb[SGL_MAX_OBJ];
    /* default framebuffer (window surface) */
    sgl_image win; float *win_depth; uint8_t *win_stencil;
    /* bindings */
    GLuint array_buf, elem_buf, cur_prog, cur_fb, cur_rb;
    int active_unit; GLuint unit2d[SGL_MAX_UNITS], unitcube[SGL_MAX_UNITS];
    sgl_attrib attr[SGL_MAX_ATTR];
    /* state */
    int vx, vy, vw, vh; float near_, far_;
    int scissor, sx, sy, sw, sh_;
    float clear_c[4], clear_d; int clear_s;
    int blend; GLenum bsrc_rgb, bdst_rgb, bsrc_a, bdst_a, beq_rgb, beq_a; float bcolor[4];
    int depth_test, depth_mask; GLenum depth_func;
    int stencil_test; GLenum sfunc[2], sfail[2], szfail[2], szpass[2]; int sref[2]; unsigned smask[2], swmask[2];
    int cull; GLenum cull_mode, front_face;
    int cmask[4];
    int dither, poly_offset; float po_factor, po_units;
    float line_width;
    int unpack_align, pack_align;
    GLenum hint_mipmap;
    /* statistics */
    long draws, tris, frags;
} sgl_ctx;

extern sgl_ctx *sgl_cur;
void sgl_set_error(GLenum e);
sgl_ctx *sgl_create(int w, int h);
void sgl_resize(sgl_ctx *c, int w, int h);
void sgl_make_current(sgl_ctx *c);

/* sgl_raster.c */
void sgl_draw(sgl_ctx *c, GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices);
void sgl_clear(sgl_ctx *c, GLbitfield mask);
int sgl_get_target(sgl_ctx *c, sgl_target *t);
extern unsigned sgl_epoch;
void sgl_cache_flush(sgl_ctx *c);       /* make the window image current (before it is read) */
void sgl_cache_frame_end(sgl_ctx *c);   /* at eglSwapBuffers */

/* sgl_tex.c */
void sgl_image_alloc(sgl_image *im, int w, int h, GLenum ifmt);
void sgl_image_upload(sgl_image *im, int x, int y, int w, int h, GLenum fmt, GLenum type, const void *data, int align);
sgl_v4 sgl_sample(const sgl_sctx *x, int unit, sgl_v4 coord, float bias);
sgl_v4 sgl_sample_cube(const sgl_sctx *x, int unit, sgl_v4 dir);
const sgl_shader_entry *sgl_find_shader(unsigned hash, int len);
unsigned sgl_fnv(const void *p, int n);

/* optional hook: called by eglSwapBuffers implementations / replay with the finished window image */
extern void (*sgl_present_hook)(const uint32_t *rgba, int w, int h);
extern void (*sgl_log)(const char *fmt, ...);

/* sgl_remote.c: host GPU rendering (SGL_REMOTE=1) */
#include "sgl_remote.h"
void sgl_rem_teximage(int op, GLenum target, int level, int xo, int yo, int w, int h, GLenum fmt, GLenum type, const void *px, int align);
void sgl_rem_link(GLuint id, const sgl_program *p);
void sgl_rem_draw(sgl_ctx *c, GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices);
#endif
