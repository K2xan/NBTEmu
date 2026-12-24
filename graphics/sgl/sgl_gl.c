/* sgl_gl.c - OpenGL ES 2.0 API on top of the sgl rasterizer */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "sgl.h"

sgl_ctx *sgl_cur;
void (*sgl_present_hook)(const uint32_t *rgba, int w, int h);
void (*sgl_log)(const char *fmt, ...);
#define LOG(...) do { if (sgl_log) sgl_log(__VA_ARGS__); } while (0)
#define C sgl_cur
#define GLAPI GL_APICALL
#define E GL_APIENTRY

void sgl_set_error(GLenum e) { if (C && C->error == GL_NO_ERROR) C->error = e; }

void sgl_resize(sgl_ctx *c, int w, int h) {
    sgl_image_alloc(&c->win, w, h, GL_RGBA);
    free(c->win_depth); free(c->win_stencil);
    c->win_depth = malloc(sizeof(float) * (size_t)w * h); c->win_stencil = calloc((size_t)w * h, 1);
    { size_t i; for (i = 0; i < (size_t)w * h; i++) c->win_depth[i] = 1.0f; }
}

sgl_ctx *sgl_create(int w, int h) {
    sgl_ctx *c = calloc(1, sizeof *c); int i;
    if (!c) return NULL;
    sgl_remote_init();                      /* SGL_REMOTE=1: render on the host GPU (sgl_remote.c) */
    if (sgl_remote && !sgl_remote_sw) { w = w > 1 ? 1 : w; h = h > 1 ? 1 : h; }   /* no software window buffers needed */
    sgl_resize(c, w, h);
    c->vw = w; c->vh = h; c->near_ = 0; c->far_ = 1; c->sw = w; c->sh_ = h;
    c->clear_d = 1; c->bsrc_rgb = c->bsrc_a = GL_ONE; c->bdst_rgb = c->bdst_a = GL_ZERO;
    c->beq_rgb = c->beq_a = GL_FUNC_ADD; c->depth_mask = 1; c->depth_func = GL_LESS;
    for (i = 0; i < 2; i++) { c->sfunc[i] = GL_ALWAYS; c->sfail[i] = c->szfail[i] = c->szpass[i] = GL_KEEP; c->smask[i] = c->swmask[i] = 0xff; }
    c->cull_mode = GL_BACK; c->front_face = GL_CCW; c->cmask[0] = c->cmask[1] = c->cmask[2] = c->cmask[3] = 1;
    c->line_width = 1; c->unpack_align = c->pack_align = 4; c->dither = 1;
    for (i = 0; i < SGL_MAX_ATTR; i++) c->attr[i].cur[3] = 1, c->attr[i].size = 4, c->attr[i].type = GL_FLOAT;
    return c;
}
void sgl_make_current(sgl_ctx *c) { sgl_cur = c; }

/* ------------------------------------------------------------ state */
GLAPI GLenum E glGetError(void) { GLenum e = C ? C->error : GL_NO_ERROR; if (C) C->error = GL_NO_ERROR; return e; }
static int *cap(GLenum c) {
    switch (c) {
    case GL_BLEND: return &C->blend; case GL_DEPTH_TEST: return &C->depth_test; case GL_STENCIL_TEST: return &C->stencil_test;
    case GL_CULL_FACE: return &C->cull; case GL_SCISSOR_TEST: return &C->scissor; case GL_DITHER: return &C->dither;
    case GL_POLYGON_OFFSET_FILL: return &C->poly_offset;
    }
    return NULL;
}
GLAPI void E glEnable(GLenum c) { int *p = cap(c); if (p) *p = 1; REM(REM_ENABLE, 1, c); }
GLAPI void E glDisable(GLenum c) { int *p = cap(c); if (p) *p = 0; REM(REM_DISABLE, 1, c); }
GLAPI GLboolean E glIsEnabled(GLenum c) { int *p = cap(c); return p ? (GLboolean)*p : 0; }
GLAPI void E glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { C->vx = x; C->vy = y; C->vw = w; C->vh = h; REM(REM_VIEWPORT, 4, x, y, w, h); }
GLAPI void E glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { C->sx = x; C->sy = y; C->sw = w; C->sh_ = h; REM(REM_SCISSOR, 4, x, y, w, h); }
GLAPI void E glDepthRangef(GLclampf n, GLclampf f) { C->near_ = n; C->far_ = f; REM(REM_DEPTHRANGE, 2, REMF(n), REMF(f)); }
GLAPI void E glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) { C->clear_c[0] = r; C->clear_c[1] = g; C->clear_c[2] = b; C->clear_c[3] = a; REM(REM_CLEARCOLOR, 4, REMF(r), REMF(g), REMF(b), REMF(a)); }
GLAPI void E glClearDepthf(GLclampf d) { C->clear_d = d; REM(REM_CLEARDEPTH, 1, REMF(d)); }
GLAPI void E glClearStencil(GLint s) { C->clear_s = s; REM(REM_CLEARSTENCIL, 1, s); }
GLAPI void E glClear(GLbitfield m) { if (sgl_remote) { REM(REM_CLEAR, 1, m); if (!sgl_remote_sw) return; } sgl_clear(C, m); }
GLAPI void E glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { C->cmask[0] = r; C->cmask[1] = g; C->cmask[2] = b; C->cmask[3] = a; REM(REM_COLORMASK, 4, r, g, b, a); }
GLAPI void E glDepthMask(GLboolean f) { C->depth_mask = f; REM(REM_DEPTHMASK, 1, f); }
GLAPI void E glDepthFunc(GLenum f) { C->depth_func = f; REM(REM_DEPTHFUNC, 1, f); }
GLAPI void E glBlendFunc(GLenum s, GLenum d) { C->bsrc_rgb = C->bsrc_a = s; C->bdst_rgb = C->bdst_a = d; REM(REM_BLENDFUNC, 4, s, d, s, d); }
GLAPI void E glBlendFuncSeparate(GLenum sr, GLenum dr, GLenum sa, GLenum da) { C->bsrc_rgb = sr; C->bdst_rgb = dr; C->bsrc_a = sa; C->bdst_a = da; REM(REM_BLENDFUNC, 4, sr, dr, sa, da); }
GLAPI void E glBlendEquation(GLenum m) { C->beq_rgb = C->beq_a = m; REM(REM_BLENDEQ, 2, m, m); }
GLAPI void E glBlendEquationSeparate(GLenum r, GLenum a) { C->beq_rgb = r; C->beq_a = a; REM(REM_BLENDEQ, 2, r, a); }
GLAPI void E glBlendColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) { C->bcolor[0] = r; C->bcolor[1] = g; C->bcolor[2] = b; C->bcolor[3] = a; REM(REM_BLENDCOLOR, 4, REMF(r), REMF(g), REMF(b), REMF(a)); }
GLAPI void E glCullFace(GLenum m) { C->cull_mode = m; REM(REM_CULLFACE, 1, m); }
GLAPI void E glFrontFace(GLenum m) { C->front_face = m; REM(REM_FRONTFACE, 1, m); }
GLAPI void E glLineWidth(GLfloat w) { C->line_width = w; REM(REM_LINEWIDTH, 1, REMF(w)); }
GLAPI void E glPolygonOffset(GLfloat f, GLfloat u) { C->po_factor = f; C->po_units = u; REM(REM_POLYOFFSET, 2, REMF(f), REMF(u)); }
GLAPI void E glSampleCoverage(GLclampf v, GLboolean i) { (void)v; (void)i; }
GLAPI void E glHint(GLenum t, GLenum m) { if (t == GL_GENERATE_MIPMAP_HINT) C->hint_mipmap = m; }
GLAPI void E glFinish(void) {}
GLAPI void E glFlush(void) {}
GLAPI void E glReleaseShaderCompiler(void) {}
GLAPI void E glPixelStorei(GLenum p, GLint v) { if (p == GL_UNPACK_ALIGNMENT) C->unpack_align = v; else if (p == GL_PACK_ALIGNMENT) C->pack_align = v; }
static void sfun(int f, GLenum fn, GLint ref, GLuint m) { C->sfunc[f] = fn; C->sref[f] = ref; C->smask[f] = m; REM(REM_STENCILFUNC, 4, f ? GL_BACK : GL_FRONT, fn, ref, m); }
GLAPI void E glStencilFunc(GLenum f, GLint r, GLuint m) { sfun(0, f, r, m); sfun(1, f, r, m); }
GLAPI void E glStencilFuncSeparate(GLenum face, GLenum f, GLint r, GLuint m) {
    if (face != GL_BACK) sfun(0, f, r, m);
    if (face != GL_FRONT) sfun(1, f, r, m);
}
GLAPI void E glStencilMask(GLuint m) { C->swmask[0] = C->swmask[1] = m; REM(REM_STENCILMASK, 2, GL_FRONT_AND_BACK, m); }
GLAPI void E glStencilMaskSeparate(GLenum face, GLuint m) { if (face != GL_BACK) C->swmask[0] = m; if (face != GL_FRONT) C->swmask[1] = m; REM(REM_STENCILMASK, 2, face, m); }
static void sop3(int f, GLenum a, GLenum b, GLenum d) { C->sfail[f] = a; C->szfail[f] = b; C->szpass[f] = d; REM(REM_STENCILOP, 4, f ? GL_BACK : GL_FRONT, a, b, d); }
GLAPI void E glStencilOp(GLenum a, GLenum b, GLenum d) { sop3(0, a, b, d); sop3(1, a, b, d); }
GLAPI void E glStencilOpSeparate(GLenum face, GLenum a, GLenum b, GLenum d) {
    if (face != GL_BACK) sop3(0, a, b, d);
    if (face != GL_FRONT) sop3(1, a, b, d);
}

/* ------------------------------------------------------------ vertex attributes */
GLAPI void E glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr) {
    sgl_attrib *a; if (i >= SGL_MAX_ATTR) { sgl_set_error(GL_INVALID_VALUE); return; }
    a = &C->attr[i]; a->size = size; a->type = type; a->normalized = norm; a->stride = stride; a->ptr = ptr; a->buffer = C->array_buf;
    if (C->array_buf) REM(REM_VAPTR, 6, i, size, type, norm, stride, (uint32_t)(size_t)ptr);
}
GLAPI void E glEnableVertexAttribArray(GLuint i) { if (i < SGL_MAX_ATTR) C->attr[i].enabled = 1; REM(REM_ENABLEVA, 1, i); }
GLAPI void E glDisableVertexAttribArray(GLuint i) { if (i < SGL_MAX_ATTR) C->attr[i].enabled = 0; REM(REM_DISABLEVA, 1, i); }
static void vattr(GLuint i, float x, float y, float z, float w) { if (i < SGL_MAX_ATTR) { float *v = C->attr[i].cur; v[0] = x; v[1] = y; v[2] = z; v[3] = w; REM(REM_VATTRIB, 5, i, REMF(x), REMF(y), REMF(z), REMF(w)); } }
GLAPI void E glVertexAttrib1f(GLuint i, GLfloat x) { vattr(i, x, 0, 0, 1); }
GLAPI void E glVertexAttrib2f(GLuint i, GLfloat x, GLfloat y) { vattr(i, x, y, 0, 1); }
GLAPI void E glVertexAttrib3f(GLuint i, GLfloat x, GLfloat y, GLfloat z) { vattr(i, x, y, z, 1); }
GLAPI void E glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { vattr(i, x, y, z, w); }
GLAPI void E glVertexAttrib1fv(GLuint i, const GLfloat *v) { vattr(i, v[0], 0, 0, 1); }
GLAPI void E glVertexAttrib2fv(GLuint i, const GLfloat *v) { vattr(i, v[0], v[1], 0, 1); }
GLAPI void E glVertexAttrib3fv(GLuint i, const GLfloat *v) { vattr(i, v[0], v[1], v[2], 1); }
GLAPI void E glVertexAttrib4fv(GLuint i, const GLfloat *v) { vattr(i, v[0], v[1], v[2], v[3]); }
GLAPI void E glGetVertexAttribfv(GLuint i, GLenum p, GLfloat *v) {
    if (i >= SGL_MAX_ATTR) return;
    if (p == GL_CURRENT_VERTEX_ATTRIB) memcpy(v, C->attr[i].cur, 16); else *v = 0;
}
GLAPI void E glGetVertexAttribiv(GLuint i, GLenum p, GLint *v) {
    sgl_attrib *a; if (i >= SGL_MAX_ATTR) return; a = &C->attr[i];
    switch (p) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED: *v = a->enabled; break; case GL_VERTEX_ATTRIB_ARRAY_SIZE: *v = a->size; break;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE: *v = a->stride; break; case GL_VERTEX_ATTRIB_ARRAY_TYPE: *v = a->type; break;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: *v = a->normalized; break; case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: *v = a->buffer; break;
    default: *v = 0;
    }
}
GLAPI void E glGetVertexAttribPointerv(GLuint i, GLenum p, void **v) { (void)p; if (i < SGL_MAX_ATTR) *v = (void *)C->attr[i].ptr; }

/* ------------------------------------------------------------ drawing */
GLAPI void E glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (sgl_remote) { if (C->cur_prog && C->prog[C->cur_prog].linked) { C->draws++; sgl_rem_draw(C, mode, first, count, 0, NULL); } if (!sgl_remote_sw) return; }
    sgl_draw(C, mode, first, count, 0, NULL);
}
GLAPI void E glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *idx) {
    if (sgl_remote) { if (C->cur_prog && C->prog[C->cur_prog].linked) { C->draws++; sgl_rem_draw(C, mode, 0, count, type, idx); } if (!sgl_remote_sw) return; }
    sgl_draw(C, mode, 0, count, type, idx);
}

/* ------------------------------------------------------------ object names */
#define GENFN(fn, arr, max) GLAPI void E fn(GLsizei n, GLuint *ids) { int i, k = 1; \
    for (i = 0; i < n; i++) { while (k < max && C->arr[k].used) k++; if (k >= max) { ids[i] = 0; sgl_set_error(GL_OUT_OF_MEMORY); continue; } \
        memset(&C->arr[k], 0, sizeof C->arr[k]); C->arr[k].used = 1; ids[i] = k; } }
GENFN(glGenBuffers, buf, SGL_MAX_OBJ)
GENFN(glGenTextures, tex, SGL_MAX_OBJ)
GENFN(glGenFramebuffers, fb, SGL_MAX_OBJ)
GENFN(glGenRenderbuffers, rb, SGL_MAX_OBJ)

/* ------------------------------------------------------------ buffers */
static sgl_buffer *bbuf(GLenum t) { GLuint b = t == GL_ELEMENT_ARRAY_BUFFER ? C->elem_buf : C->array_buf; return b ? &C->buf[b] : NULL; }
GLAPI void E glBindBuffer(GLenum t, GLuint b) {
    if (b >= SGL_MAX_OBJ) { sgl_set_error(GL_INVALID_VALUE); return; }
    if (b) C->buf[b].used = 1;
    if (t == GL_ELEMENT_ARRAY_BUFFER) C->elem_buf = b; else C->array_buf = b;
    REM(REM_BINDBUFFER, 2, t, b);
}
GLAPI void E glBufferData(GLenum t, GLsizeiptr size, const void *data, GLenum usage) {
    sgl_buffer *b = bbuf(t); (void)usage;
    if (!b) { sgl_set_error(GL_INVALID_OPERATION); return; }
    free(b->data); b->data = malloc(size ? size : 1); b->size = size;
    if (data) memcpy(b->data, data, size); else memset(b->data, 0, size);
    if (sgl_remote) { uint32_t w[2] = { t, usage }; sgl_rem_blob(REM_BUFFERDATA, 2, w, b->data, size); }
}
GLAPI void E glBufferSubData(GLenum t, GLintptr off, GLsizeiptr size, const void *data) {
    sgl_buffer *b = bbuf(t);
    if (!b || off + size > b->size) { sgl_set_error(GL_INVALID_VALUE); return; }
    memcpy(b->data + off, data, size);
    if (sgl_remote) { uint32_t w[2] = { t, (uint32_t)off }; sgl_rem_blob(REM_BUFFERSUBDATA, 2, w, data, size); }
}
GLAPI void E glDeleteBuffers(GLsizei n, const GLuint *ids) {
    int i, k;
    for (i = 0; i < n; i++) if (ids[i] && ids[i] < SGL_MAX_OBJ) {
        GLuint b = ids[i]; REM(REM_DELBUFFER, 1, b); free(C->buf[b].data); memset(&C->buf[b], 0, sizeof C->buf[b]);
        if (C->array_buf == b) C->array_buf = 0; if (C->elem_buf == b) C->elem_buf = 0;
        for (k = 0; k < SGL_MAX_ATTR; k++) if (C->attr[k].buffer == b) C->attr[k].buffer = 0;
    }
}
GLAPI GLboolean E glIsBuffer(GLuint b) { return b && b < SGL_MAX_OBJ && C->buf[b].used; }
GLAPI void E glGetBufferParameteriv(GLenum t, GLenum p, GLint *v) { sgl_buffer *b = bbuf(t); *v = (b && p == GL_BUFFER_SIZE) ? (GLint)b->size : (p == GL_BUFFER_USAGE ? GL_STATIC_DRAW : 0); }

/* ------------------------------------------------------------ textures */
static sgl_texture *btex(GLenum t) {
    GLuint id = (t == GL_TEXTURE_2D) ? C->unit2d[C->active_unit] : C->unitcube[C->active_unit];
    return id ? &C->tex[id] : NULL;
}
GLAPI void E glActiveTexture(GLenum u) { int i = u - GL_TEXTURE0; if (i < 0 || i >= SGL_MAX_UNITS) { sgl_set_error(GL_INVALID_ENUM); return; } C->active_unit = i; REM(REM_ACTIVETEX, 1, i); }
GLAPI void E glBindTexture(GLenum t, GLuint id) {
    sgl_texture *x;
    if (id >= SGL_MAX_OBJ) { sgl_set_error(GL_INVALID_VALUE); return; }
    if (t == GL_TEXTURE_2D) C->unit2d[C->active_unit] = id; else C->unitcube[C->active_unit] = id;
    REM(REM_BINDTEX, 2, t, id);
    if (!id) return;
    x = &C->tex[id];
    if (!x->target) { x->used = 1; x->target = t; x->min = GL_NEAREST_MIPMAP_LINEAR; x->mag = GL_LINEAR; x->wraps = x->wrapt = GL_REPEAT; }
}
GLAPI void E glDeleteTextures(GLsizei n, const GLuint *ids) {
    int i, u;
    for (i = 0; i < n; i++) if (ids[i] && ids[i] < SGL_MAX_OBJ) {
        GLuint id = ids[i]; REM(REM_DELTEX, 1, id); sgl_image_alloc(&C->tex[id].img, 0, 0, 0); memset(&C->tex[id], 0, sizeof C->tex[id]);
        for (u = 0; u < SGL_MAX_UNITS; u++) { if (C->unit2d[u] == id) C->unit2d[u] = 0; if (C->unitcube[u] == id) C->unitcube[u] = 0; }
    }
}
GLAPI GLboolean E glIsTexture(GLuint id) { return id && id < SGL_MAX_OBJ && C->tex[id].used; }
static void texparam(GLenum t, GLenum p, GLint v) {
    sgl_texture *x = btex(t); REM(REM_TEXPARAM, 3, t, p, v); if (!x) return;
    switch (p) {
    case GL_TEXTURE_MIN_FILTER: x->min = v; break; case GL_TEXTURE_MAG_FILTER: x->mag = v; break;
    case GL_TEXTURE_WRAP_S: x->wraps = v; break; case GL_TEXTURE_WRAP_T: x->wrapt = v; break;
    }
}
GLAPI void E glTexParameteri(GLenum t, GLenum p, GLint v) { texparam(t, p, v); }
GLAPI void E glTexParameterf(GLenum t, GLenum p, GLfloat v) { texparam(t, p, (GLint)v); }
GLAPI void E glTexParameteriv(GLenum t, GLenum p, const GLint *v) { texparam(t, p, v[0]); }
GLAPI void E glTexParameterfv(GLenum t, GLenum p, const GLfloat *v) { texparam(t, p, (GLint)v[0]); }
GLAPI void E glGetTexParameteriv(GLenum t, GLenum p, GLint *v) {
    sgl_texture *x = btex(t); *v = 0; if (!x) return;
    *v = p == GL_TEXTURE_MIN_FILTER ? (GLint)x->min : p == GL_TEXTURE_MAG_FILTER ? (GLint)x->mag : p == GL_TEXTURE_WRAP_S ? (GLint)x->wraps : (GLint)x->wrapt;
}
GLAPI void E glGetTexParameterfv(GLenum t, GLenum p, GLfloat *v) { GLint i; glGetTexParameteriv(t, p, &i); *v = (GLfloat)i; }
GLAPI void E glTexImage2D(GLenum t, GLint lvl, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *px) {
    sgl_texture *x = btex(t == GL_TEXTURE_2D ? t : GL_TEXTURE_CUBE_MAP); (void)border;
    if (sgl_remote) sgl_rem_teximage(REM_TEXIMAGE, t, lvl, 0, 0, w, h, fmt, type, px, C->unpack_align);
    if (!x) { sgl_set_error(GL_INVALID_OPERATION); return; }
    if (lvl != 0) return;                         /* only the base level is kept */
    sgl_image_alloc(&x->img, w, h, ifmt);
    if (px) sgl_image_upload(&x->img, 0, 0, w, h, fmt, type, px, C->unpack_align);
}
GLAPI void E glTexSubImage2D(GLenum t, GLint lvl, GLint xo, GLint yo, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *px) {
    sgl_texture *x = btex(t == GL_TEXTURE_2D ? t : GL_TEXTURE_CUBE_MAP);
    if (sgl_remote) sgl_rem_teximage(REM_TEXSUBIMAGE, t, lvl, xo, yo, w, h, fmt, type, px, C->unpack_align);
    if (!x || lvl != 0) return;
    sgl_image_upload(&x->img, xo, yo, w, h, fmt, type, px, C->unpack_align);
}
GLAPI void E glCompressedTexImage2D(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void *d) {
    sgl_texture *x = btex(t); (void)f; (void)b; (void)n; (void)d;
    if (x && l == 0) sgl_image_alloc(&x->img, w, h, GL_RGBA);
    LOG("sgl: compressed texture format 0x%x not supported", f);
}
GLAPI void E glCompressedTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei n, const void *d) {
    (void)t; (void)l; (void)x; (void)y; (void)w; (void)h; (void)f; (void)n; (void)d;
}
GLAPI void E glGenerateMipmap(GLenum t) { REM(REM_GENMIPMAP, 1, t); }
GLAPI void E glCopyTexSubImage2D(GLenum t, GLint lvl, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h) {
    sgl_texture *tx = btex(t); sgl_target tg; int i, j;
    if (sgl_remote) { REM(REM_COPYTEXSUB, 8, t, lvl, xo, yo, x, y, w, h); if (!sgl_remote_sw) return; }
    if (!tx || lvl || !tx->img.px || !sgl_get_target(C, &tg) || !tg.color) return;
    if (!C->cur_fb) sgl_cache_flush(C);
    tx->img.ver = ++sgl_epoch;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
        int sx = x + i, sy = y + j, dx = xo + i, dy = yo + j;
        if (sx < 0 || sy < 0 || sx >= tg.w || sy >= tg.h || dx < 0 || dy < 0 || dx >= tx->img.w || dy >= tx->img.h) continue;
        tx->img.px[(size_t)dy * tx->img.w + dx] = tg.color->px[(size_t)sy * tg.w + sx];
    }
}
GLAPI void E glCopyTexImage2D(GLenum t, GLint lvl, GLenum ifmt, GLint x, GLint y, GLsizei w, GLsizei h, GLint b) {
    sgl_texture *tx = btex(t); (void)b;
    if (sgl_remote) { REM(REM_COPYTEXIMAGE, 7, t, lvl, ifmt, x, y, w, h); if (!sgl_remote_sw) { if (tx && !lvl) sgl_image_alloc(&tx->img, w, h, ifmt); return; } }
    if (!tx || lvl) return;
    sgl_image_alloc(&tx->img, w, h, ifmt);
    glCopyTexSubImage2D(t, 0, 0, 0, x, y, w, h);
}
GLAPI void E glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *px) {
    sgl_target tg; int i, j; uint8_t *d = px; (void)type;
    if (sgl_remote && !sgl_remote_sw) { static int warned; if (!warned++) LOG("sgl remote: glReadPixels not supported (returns zeros)"); memset(px, 0, (size_t)w * h * 4); return; }
    if (!C->cur_fb) sgl_cache_flush(C);
    if (!sgl_get_target(C, &tg) || !tg.color) return;
    for (j = 0; j < h; j++) {
        uint8_t *row = d + (size_t)j * ((w * (fmt == GL_RGB ? 3 : 4) + C->pack_align - 1) / C->pack_align * C->pack_align);
        for (i = 0; i < w; i++) {
            uint32_t p = 0; int sx = x + i, sy = y + j;
            if (sx >= 0 && sy >= 0 && sx < tg.w && sy < tg.h) p = tg.color->px[(size_t)sy * tg.w + sx];
            if (fmt == GL_RGB) { row[3 * i] = p & 255; row[3 * i + 1] = (p >> 8) & 255; row[3 * i + 2] = (p >> 16) & 255; }
            else if (fmt == GL_BGRA_EXT) { row[4 * i] = (p >> 16) & 255; row[4 * i + 1] = (p >> 8) & 255; row[4 * i + 2] = p & 255; row[4 * i + 3] = p >> 24; }
            else memcpy(row + 4 * i, &p, 4);
        }
    }
}

/* ------------------------------------------------------------ renderbuffers / framebuffers */
GLAPI void E glBindRenderbuffer(GLenum t, GLuint id) { (void)t; if (id < SGL_MAX_OBJ) { C->cur_rb = id; if (id) C->rb[id].used = 1; REM(REM_BINDRB, 1, id); } }
GLAPI void E glRenderbufferStorage(GLenum t, GLenum ifmt, GLsizei w, GLsizei h) {
    (void)t; if (!C->cur_rb) { sgl_set_error(GL_INVALID_OPERATION); return; }
    REM(REM_RBSTORAGE, 3, ifmt, w, h);
    if (ifmt == GL_RGBA4 || ifmt == GL_RGB565 || ifmt == GL_RGB5_A1 || ifmt == GL_RGBA8_OES || ifmt == GL_RGB8_OES) ifmt = GL_RGBA;
    sgl_image_alloc(&C->rb[C->cur_rb].img, w, h, ifmt);
    if (C->rb[C->cur_rb].img.depth) { size_t i; for (i = 0; i < (size_t)w * h; i++) C->rb[C->cur_rb].img.depth[i] = 1.0f; }
}
GLAPI void E glDeleteRenderbuffers(GLsizei n, const GLuint *ids) {
    int i; for (i = 0; i < n; i++) if (ids[i] && ids[i] < SGL_MAX_OBJ) { REM(REM_DELRB, 1, ids[i]); sgl_image_alloc(&C->rb[ids[i]].img, 0, 0, 0); memset(&C->rb[ids[i]], 0, sizeof C->rb[0]); if (C->cur_rb == ids[i]) C->cur_rb = 0; }
}
GLAPI GLboolean E glIsRenderbuffer(GLuint id) { return id && id < SGL_MAX_OBJ && C->rb[id].used; }
GLAPI void E glGetRenderbufferParameteriv(GLenum t, GLenum p, GLint *v) {
    sgl_image *im = &C->rb[C->cur_rb].img; (void)t;
    *v = p == GL_RENDERBUFFER_WIDTH ? im->w : p == GL_RENDERBUFFER_HEIGHT ? im->h : p == GL_RENDERBUFFER_INTERNAL_FORMAT ? (GLint)im->ifmt : 8;
}
GLAPI void E glBindFramebuffer(GLenum t, GLuint id) { (void)t; if (id < SGL_MAX_OBJ) { C->cur_fb = id; if (id) C->fb[id].used = 1; REM(REM_BINDFB, 1, id); } }
static int aslot(GLenum a) { return a == GL_COLOR_ATTACHMENT0 ? 0 : a == GL_DEPTH_ATTACHMENT ? 1 : a == GL_STENCIL_ATTACHMENT ? 2 : -1; }
GLAPI void E glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint lvl) {
    int s = aslot(a); (void)t; (void)tt; (void)lvl;
    if (!C->cur_fb || s < 0) { sgl_set_error(GL_INVALID_OPERATION); return; }
    C->fb[C->cur_fb].attach_type[s] = GL_TEXTURE; C->fb[C->cur_fb].attach[s] = tex;
    REM(REM_FBTEX, 4, a, tt, tex, lvl);
}
GLAPI void E glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint rb) {
    int s = aslot(a); (void)t; (void)rt;
    if (!C->cur_fb || s < 0) { sgl_set_error(GL_INVALID_OPERATION); return; }
    C->fb[C->cur_fb].attach_type[s] = GL_RENDERBUFFER; C->fb[C->cur_fb].attach[s] = rb;
    REM(REM_FBRB, 2, a, rb);
}
GLAPI GLenum E glCheckFramebufferStatus(GLenum t) { sgl_target tg; (void)t; return sgl_get_target(C, &tg) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT; }
GLAPI void E glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
    int i; for (i = 0; i < n; i++) if (ids[i] && ids[i] < SGL_MAX_OBJ) { REM(REM_DELFB, 1, ids[i]); memset(&C->fb[ids[i]], 0, sizeof C->fb[0]); if (C->cur_fb == ids[i]) C->cur_fb = 0; }
}
GLAPI GLboolean E glIsFramebuffer(GLuint id) { return id && id < SGL_MAX_OBJ && C->fb[id].used; }
GLAPI void E glGetFramebufferAttachmentParameteriv(GLenum t, GLenum a, GLenum p, GLint *v) {
    int s = aslot(a); (void)t; *v = 0;
    if (!C->cur_fb || s < 0) return;
    if (p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) *v = C->fb[C->cur_fb].attach[s] ? (GLint)C->fb[C->cur_fb].attach_type[s] : GL_NONE;
    else if (p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME) *v = C->fb[C->cur_fb].attach[s];
}

/* ------------------------------------------------------------ shaders */
GLAPI GLuint E glCreateShader(GLenum type) {
    int k; for (k = 1; k < SGL_MAX_SHADER && C->sh[k].used; k++);
    if (k >= SGL_MAX_SHADER) { sgl_set_error(GL_OUT_OF_MEMORY); return 0; }
    memset(&C->sh[k], 0, sizeof C->sh[k]); C->sh[k].used = 1; C->sh[k].type = type; REM(REM_SHADER, 2, k, type); return k;
}
GLAPI void E glDeleteShader(GLuint s) { if (s && s < SGL_MAX_SHADER) { C->sh[s].used = 0; REM(REM_DELSHADER, 1, s); } }
GLAPI GLboolean E glIsShader(GLuint s) { return s && s < SGL_MAX_SHADER && C->sh[s].used; }
GLAPI void E glShaderBinary(GLsizei n, const GLuint *sh, GLenum fmt, const void *bin, GLsizei len) {
    int i; unsigned h = sgl_fnv(bin, len); const sgl_shader_entry *e = sgl_find_shader(h, len); (void)fmt;
    if (!e) LOG("sgl: unknown shader binary hash %08x len %d", h, len);
    for (i = 0; i < n; i++) if (sh[i] < SGL_MAX_SHADER) { C->sh[sh[i]].e = e; REM(REM_SHADERBIN, 4, sh[i], h, len, C->sh[sh[i]].type); }
}
GLAPI void E glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len) {
    (void)s; (void)n; (void)str; (void)len; LOG("sgl: glShaderSource not supported (shader %u)", s);
}
GLAPI void E glCompileShader(GLuint s) { (void)s; }
GLAPI void E glGetShaderiv(GLuint s, GLenum p, GLint *v) {
    sgl_shader *x = s < SGL_MAX_SHADER ? &C->sh[s] : NULL; *v = 0; if (!x) return;
    if (p == GL_SHADER_TYPE) *v = x->type; else if (p == GL_COMPILE_STATUS) *v = x->e != NULL; else if (p == GL_DELETE_STATUS) *v = !x->used;
}
GLAPI void E glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *l, GLchar *b) { (void)s; if (l) *l = 0; if (n && b) *b = 0; }
GLAPI void E glGetShaderSource(GLuint s, GLsizei n, GLsizei *l, GLchar *b) { (void)s; if (l) *l = 0; if (n && b) *b = 0; }
GLAPI void E glGetShaderPrecisionFormat(GLenum st, GLenum pt, GLint *r, GLint *p) { (void)st; (void)pt; r[0] = 127; r[1] = 127; *p = 23; }

/* ------------------------------------------------------------ programs */
GLAPI GLuint E glCreateProgram(void) {
    int k, i; for (k = 1; k < SGL_MAX_PROG && C->prog[k].used; k++);
    if (k >= SGL_MAX_PROG) { sgl_set_error(GL_OUT_OF_MEMORY); return 0; }
    memset(&C->prog[k], 0, sizeof C->prog[k]); C->prog[k].used = 1;
    for (i = 0; i < SGL_MAX_ATTR; i++) C->prog[k].attr_slot[i] = -1;
    REM(REM_PROGRAM, 1, k);
    return k;
}
GLAPI void E glDeleteProgram(GLuint p) {
    if (!p || p >= SGL_MAX_PROG) return;
    REM(REM_DELPROGRAM, 1, p);
    free(C->prog[p].vu); free(C->prog[p].fu); memset(&C->prog[p], 0, sizeof C->prog[p]);
    if (C->cur_prog == p) C->cur_prog = 0;
}
GLAPI GLboolean E glIsProgram(GLuint p) { return p && p < SGL_MAX_PROG && C->prog[p].used; }
GLAPI void E glAttachShader(GLuint p, GLuint s) {
    if (!p || p >= SGL_MAX_PROG || s >= SGL_MAX_SHADER) return;
    if (C->sh[s].type == GL_VERTEX_SHADER) C->prog[p].vs = s; else C->prog[p].fs = s;
    REM(REM_ATTACH, 2, p, s);
}
GLAPI void E glDetachShader(GLuint p, GLuint s) {
    if (!p || p >= SGL_MAX_PROG) return;
    if (C->prog[p].vs == s) C->prog[p].vs = 0; if (C->prog[p].fs == s) C->prog[p].fs = 0;
    REM(REM_DETACH, 2, p, s);
}
GLAPI void E glBindAttribLocation(GLuint p, GLuint i, const GLchar *n) {
    if (p && p < SGL_MAX_PROG && i < SGL_MAX_ATTR) { strncpy(C->prog[p].bound_attr[i], n, 63); C->prog[p].bound_attr[i][63] = 0; }
}
static int rem_int_uniform;     /* inside useti: uset must not forward the float copy */
static int ustride(int type) { return type >= SGL_MAT2 && type <= SGL_MAT4 ? 4 * (type - SGL_MAT2 + 2) : (type == SGL_FLOAT || type == SGL_INT || type == SGL_BOOL || type >= SGL_SAMPLER2D) ? 1 : 4; }
static void addunis(sgl_program *p, const sgl_sym *s, int frag) {
    for (; s->name; s++) {
        int e;
        for (e = 0; e < s->count; e++) {
            int i; sgl_uniloc *u = NULL;
            for (i = 0; i < p->nloc; i++) if (!strcmp(p->loc[i].name, s->name) && p->loc[i].index == e) { u = &p->loc[i]; break; }
            if (!u) {
                if (p->nloc >= SGL_MAX_UNI) return;
                u = &p->loc[p->nloc++]; memset(u, 0, sizeof *u);
                strncpy(u->name, s->name, 63); u->type = s->type; u->count = s->count; u->index = e; u->voff = u->foff = -1;
            }
            if (frag) u->foff = s->off + e * ustride(s->type); else u->voff = s->off + e * ustride(s->type);
        }
    }
}
GLAPI void E glLinkProgram(GLuint id) {
    sgl_program *p; const sgl_sym *a; int i, used[SGL_MAX_ATTR] = {0};
    if (!id || id >= SGL_MAX_PROG) return;
    p = &C->prog[id]; p->linked = 0; p->nloc = 0;
    p->ve = C->sh[p->vs].e; p->fe = C->sh[p->fs].e;
    if (!p->ve || !p->fe) { LOG("sgl: link of program %u failed (missing shader)", id); if (sgl_remote) sgl_rem_link(id, p); return; }
    free(p->vu); free(p->fu);
    p->vu = calloc(p->ve->ulen + 4, sizeof(float)); p->fu = calloc(p->fe->ulen + 4, sizeof(float));
    for (i = 0; i < SGL_MAX_ATTR; i++) p->attr_slot[i] = -1;
    for (a = p->ve->attrs; a->name; a++)       /* explicitly bound attributes first */
        for (i = 0; i < SGL_MAX_ATTR; i++) if (!strcmp(p->bound_attr[i], a->name)) { p->attr_slot[i] = a->off; used[i] = 1; }
    for (a = p->ve->attrs; a->name; a++) {
        int done = 0;
        for (i = 0; i < SGL_MAX_ATTR; i++) if (p->attr_slot[i] == a->off) done = 1;
        if (done) continue;
        for (i = 0; i < SGL_MAX_ATTR; i++) if (!used[i] && !p->bound_attr[i][0]) { p->attr_slot[i] = a->off; used[i] = 1; break; }
    }
    addunis(p, p->ve->unis, 0); addunis(p, p->fe->unis, 1);
    for (i = 0; i < SGL_MAX_VARY; i++) p->vary_map[i] = 0;
    p->nvary = p->fe->vlen > SGL_MAX_VARY ? SGL_MAX_VARY : p->fe->vlen;
    for (a = p->fe->vars; a->name; a++) {
        const sgl_sym *b; int k, n = a->count * (a->type >= SGL_MAT2 && a->type <= SGL_MAT4 ? a->type - SGL_MAT2 + 2 : 1);
        for (b = p->ve->vars; b->name; b++) if (!strcmp(a->name, b->name)) break;
        if (!b->name) { LOG("sgl: program %u: varying %s not written by vertex shader", id, a->name); continue; }
        for (k = 0; k < n && a->off + k < SGL_MAX_VARY; k++) p->vary_map[a->off + k] = b->off + k;
    }
    p->linked = 1;
    if (sgl_remote) sgl_rem_link(id, p);
}
GLAPI void E glValidateProgram(GLuint p) { (void)p; }
GLAPI void E glUseProgram(GLuint p) { if (p < SGL_MAX_PROG) { C->cur_prog = p; REM(REM_USEPROGRAM, 1, p); } }
GLAPI void E glGetProgramiv(GLuint id, GLenum pn, GLint *v) {
    sgl_program *p = id < SGL_MAX_PROG ? &C->prog[id] : NULL; int i, n = 0, m = 0; *v = 0; if (!p) return;
    switch (pn) {
    case GL_LINK_STATUS: case GL_VALIDATE_STATUS: *v = p->linked; break;
    case GL_ATTACHED_SHADERS: *v = (p->vs != 0) + (p->fs != 0); break;
    case GL_ACTIVE_UNIFORMS: for (i = 0; i < p->nloc; i++) n += p->loc[i].index == 0; *v = n; break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH: for (i = 0; i < p->nloc; i++) if ((int)strlen(p->loc[i].name) + 4 > m) m = strlen(p->loc[i].name) + 4; *v = m; break;
    case GL_ACTIVE_ATTRIBUTES: if (p->ve) { const sgl_sym *a; for (a = p->ve->attrs; a->name; a++) n++; } *v = n; break;
    case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: *v = 64; break;
    }
}
GLAPI void E glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *l, GLchar *b) { (void)p; if (l) *l = 0; if (n && b) *b = 0; }
GLAPI void E glGetAttachedShaders(GLuint id, GLsizei max, GLsizei *cnt, GLuint *sh) {
    sgl_program *p = &C->prog[id]; int n = 0;
    if (p->vs && n < max) sh[n++] = p->vs; if (p->fs && n < max) sh[n++] = p->fs; if (cnt) *cnt = n;
}
GLAPI GLint E glGetAttribLocation(GLuint id, const GLchar *name) {
    sgl_program *p; const sgl_sym *a; int i;
    if (!id || id >= SGL_MAX_PROG || !C->prog[id].linked) return -1;
    p = &C->prog[id];
    for (a = p->ve->attrs; a->name; a++) if (!strcmp(a->name, name))
        for (i = 0; i < SGL_MAX_ATTR; i++) if (p->attr_slot[i] == a->off) return i;
    return -1;
}
static const GLenum gltype[] = {0, GL_FLOAT, GL_FLOAT_VEC2, GL_FLOAT_VEC3, GL_FLOAT_VEC4, GL_INT, GL_INT_VEC2, GL_INT_VEC3, GL_INT_VEC4,
    GL_BOOL, GL_BOOL_VEC2, GL_BOOL_VEC3, GL_BOOL_VEC4, GL_FLOAT_MAT2, GL_FLOAT_MAT3, GL_FLOAT_MAT4, GL_SAMPLER_2D, GL_SAMPLER_CUBE};
GLAPI void E glGetActiveAttrib(GLuint id, GLuint idx, GLsizei bs, GLsizei *len, GLint *size, GLenum *type, GLchar *name) {
    sgl_program *p = &C->prog[id]; const sgl_sym *a; GLuint k = 0;
    if (!p->ve) return;
    for (a = p->ve->attrs; a->name; a++, k++) if (k == idx) {
        if (bs) { strncpy(name, a->name, bs - 1); name[bs - 1] = 0; } if (len) *len = strlen(name); *size = 1; *type = gltype[a->type]; return;
    }
}
GLAPI void E glGetActiveUniform(GLuint id, GLuint idx, GLsizei bs, GLsizei *len, GLint *size, GLenum *type, GLchar *name) {
    sgl_program *p = &C->prog[id]; int i; GLuint k = 0;
    for (i = 0; i < p->nloc; i++) if (p->loc[i].index == 0) {
        if (k++ != idx) continue;
        if (bs) { snprintf(name, bs, "%s%s", p->loc[i].name, p->loc[i].count > 1 ? "[0]" : ""); }
        if (len) *len = strlen(name); *size = p->loc[i].count; *type = gltype[p->loc[i].type]; return;
    }
}
GLAPI GLint E glGetUniformLocation(GLuint id, const GLchar *name) {
    sgl_program *p; char base[64]; int idx = 0, i; const char *br;
    if (!id || id >= SGL_MAX_PROG || !C->prog[id].linked) return -1;
    p = &C->prog[id];
    strncpy(base, name, 63); base[63] = 0;
    br = strchr(base, '[');
    if (br) { idx = atoi(br + 1); base[br - base] = 0; }
    for (i = 0; i < p->nloc; i++) if (!strcmp(p->loc[i].name, base) && p->loc[i].index == idx) return i;
    return -1;
}

/* ------------------------------------------------------------ uniforms */
static void uset(GLint loc, int count, int ncomp, const float *v, int is_matrix) {
    sgl_program *p = &C->prog[C->cur_prog]; int e;
    if (loc < 0 || !C->cur_prog) return;
    if (sgl_remote && !rem_int_uniform) { uint32_t w[3] = { (uint32_t)loc, (uint32_t)ncomp, (uint32_t)count };
        sgl_rem_blob(is_matrix ? REM_UNIFORMMAT : REM_UNIFORMF, 3, w, v, sizeof(float) * (size_t)count * (is_matrix ? ncomp * ncomp : ncomp)); }
    for (e = 0; e < count && loc + e < p->nloc; e++) {
        sgl_uniloc *u = &p->loc[loc + e]; int k, n = is_matrix ? ncomp * ncomp : ncomp;
        float tmp[16];
        if (e && strcmp(u->name, p->loc[loc].name)) break;
        if (is_matrix) {                   /* column N of N floats -> 4-float column slots */
            int c, r; memset(tmp, 0, sizeof tmp);
            for (c = 0; c < ncomp; c++) for (r = 0; r < ncomp; r++) tmp[4 * c + r] = v[e * n + c * ncomp + r];
            n = 4 * ncomp;
        } else for (k = 0; k < n; k++) tmp[k] = v[e * n + k];
        if (u->voff >= 0) memcpy(p->vu + u->voff, tmp, sizeof(float) * n);
        if (u->foff >= 0) memcpy(p->fu + u->foff, tmp, sizeof(float) * n);
    }
}
static void useti(GLint loc, int count, int ncomp, const GLint *v) {
    float f[64]; int i, n = count * ncomp;
    if (sgl_remote && loc >= 0 && C->cur_prog) { uint32_t w[3] = { (uint32_t)loc, (uint32_t)ncomp, (uint32_t)count };
        sgl_rem_blob(REM_UNIFORMI, 3, w, v, sizeof(GLint) * (size_t)count * ncomp); }
    rem_int_uniform++;
    while (n > 64) { useti(loc, 64 / ncomp, ncomp, v); loc += 64 / ncomp; v += 64 / ncomp * ncomp; count -= 64 / ncomp; n = count * ncomp; }
    for (i = 0; i < n; i++) f[i] = (float)v[i];
    uset(loc, count, ncomp, f, 0);
    rem_int_uniform--;
}
GLAPI void E glUniform1f(GLint l, GLfloat x) { uset(l, 1, 1, &x, 0); }
GLAPI void E glUniform2f(GLint l, GLfloat x, GLfloat y) { float v[2] = {x, y}; uset(l, 1, 2, v, 0); }
GLAPI void E glUniform3f(GLint l, GLfloat x, GLfloat y, GLfloat z) { float v[3] = {x, y, z}; uset(l, 1, 3, v, 0); }
GLAPI void E glUniform4f(GLint l, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { float v[4] = {x, y, z, w}; uset(l, 1, 4, v, 0); }
GLAPI void E glUniform1fv(GLint l, GLsizei n, const GLfloat *v) { uset(l, n, 1, v, 0); }
GLAPI void E glUniform2fv(GLint l, GLsizei n, const GLfloat *v) { uset(l, n, 2, v, 0); }
GLAPI void E glUniform3fv(GLint l, GLsizei n, const GLfloat *v) { uset(l, n, 3, v, 0); }
GLAPI void E glUniform4fv(GLint l, GLsizei n, const GLfloat *v) { uset(l, n, 4, v, 0); }
GLAPI void E glUniform1i(GLint l, GLint x) { useti(l, 1, 1, &x); }
GLAPI void E glUniform2i(GLint l, GLint x, GLint y) { GLint v[2] = {x, y}; useti(l, 1, 2, v); }
GLAPI void E glUniform3i(GLint l, GLint x, GLint y, GLint z) { GLint v[3] = {x, y, z}; useti(l, 1, 3, v); }
GLAPI void E glUniform4i(GLint l, GLint x, GLint y, GLint z, GLint w) { GLint v[4] = {x, y, z, w}; useti(l, 1, 4, v); }
GLAPI void E glUniform1iv(GLint l, GLsizei n, const GLint *v) { useti(l, n, 1, v); }
GLAPI void E glUniform2iv(GLint l, GLsizei n, const GLint *v) { useti(l, n, 2, v); }
GLAPI void E glUniform3iv(GLint l, GLsizei n, const GLint *v) { useti(l, n, 3, v); }
GLAPI void E glUniform4iv(GLint l, GLsizei n, const GLint *v) { useti(l, n, 4, v); }
GLAPI void E glUniformMatrix2fv(GLint l, GLsizei n, GLboolean t, const GLfloat *v) { (void)t; uset(l, n, 2, v, 1); }
GLAPI void E glUniformMatrix3fv(GLint l, GLsizei n, GLboolean t, const GLfloat *v) { (void)t; uset(l, n, 3, v, 1); }
GLAPI void E glUniformMatrix4fv(GLint l, GLsizei n, GLboolean t, const GLfloat *v) { (void)t; uset(l, n, 4, v, 1); }
GLAPI void E glGetUniformfv(GLuint id, GLint loc, GLfloat *v) {
    sgl_program *p = &C->prog[id]; sgl_uniloc *u; int n;
    if (loc < 0 || loc >= p->nloc) return;
    u = &p->loc[loc]; n = ustride(u->type);
    memcpy(v, u->voff >= 0 ? p->vu + u->voff : p->fu + u->foff, sizeof(float) * n);
}
GLAPI void E glGetUniformiv(GLuint id, GLint loc, GLint *v) { float f[16]; int i; glGetUniformfv(id, loc, f); for (i = 0; i < 4; i++) v[i] = (GLint)f[i]; }

/* ------------------------------------------------------------ queries */
GLAPI const GLubyte *E glGetString(GLenum n) {
    switch (n) {
    case GL_VENDOR: return (const GLubyte *)"NBTemu";
    case GL_RENDERER: return (const GLubyte *)"NBTemu sgl software renderer";
    case GL_VERSION: return (const GLubyte *)"OpenGL ES 2.0 sgl";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
    case GL_EXTENSIONS: return (const GLubyte *)"GL_OES_rgb8_rgba8 GL_OES_packed_depth_stencil GL_OES_depth24 GL_EXT_texture_format_BGRA8888 GL_OES_element_index_uint GL_NV_platform_binary";
    }
    sgl_set_error(GL_INVALID_ENUM); return NULL;
}
static int geti(GLenum p, GLint *v) {      /* returns number of values written */
    switch (p) {
    case GL_MAX_TEXTURE_SIZE: case GL_MAX_RENDERBUFFER_SIZE: case GL_MAX_CUBE_MAP_TEXTURE_SIZE: *v = 4096; return 1;
    case GL_MAX_VERTEX_ATTRIBS: *v = SGL_MAX_ATTR; return 1;
    case GL_MAX_TEXTURE_IMAGE_UNITS: case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS: *v = SGL_MAX_UNITS; return 1;
    case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: *v = SGL_MAX_UNITS; return 1;
    case GL_MAX_VERTEX_UNIFORM_VECTORS: case GL_MAX_FRAGMENT_UNIFORM_VECTORS: *v = 256; return 1;
    case GL_MAX_VARYING_VECTORS: *v = SGL_MAX_VARY; return 1;
    case GL_NUM_SHADER_BINARY_FORMATS: *v = 1; return 1;
    case GL_SHADER_BINARY_FORMATS: *v = 0x890B; return 1;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS: *v = 0; return 1;
    case GL_SHADER_COMPILER: *v = 0; return 1;
    case GL_MAX_VIEWPORT_DIMS: v[0] = v[1] = 4096; return 2;
    case GL_VIEWPORT: v[0] = C->vx; v[1] = C->vy; v[2] = C->vw; v[3] = C->vh; return 4;
    case GL_SCISSOR_BOX: v[0] = C->sx; v[1] = C->sy; v[2] = C->sw; v[3] = C->sh_; return 4;
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: case GL_STENCIL_BITS: *v = 8; return 1;
    case GL_DEPTH_BITS: *v = 24; return 1;
    case GL_SUBPIXEL_BITS: *v = 4; return 1;
    case GL_ARRAY_BUFFER_BINDING: *v = C->array_buf; return 1;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: *v = C->elem_buf; return 1;
    case GL_CURRENT_PROGRAM: *v = C->cur_prog; return 1;
    case GL_FRAMEBUFFER_BINDING: *v = C->cur_fb; return 1;
    case GL_RENDERBUFFER_BINDING: *v = C->cur_rb; return 1;
    case GL_TEXTURE_BINDING_2D: *v = C->unit2d[C->active_unit]; return 1;
    case GL_TEXTURE_BINDING_CUBE_MAP: *v = C->unitcube[C->active_unit]; return 1;
    case GL_ACTIVE_TEXTURE: *v = GL_TEXTURE0 + C->active_unit; return 1;
    case GL_BLEND: *v = C->blend; return 1; case GL_DEPTH_TEST: *v = C->depth_test; return 1;
    case GL_STENCIL_TEST: *v = C->stencil_test; return 1; case GL_CULL_FACE: *v = C->cull; return 1;
    case GL_SCISSOR_TEST: *v = C->scissor; return 1;
    case GL_BLEND_SRC_RGB: *v = C->bsrc_rgb; return 1; case GL_BLEND_DST_RGB: *v = C->bdst_rgb; return 1;
    case GL_BLEND_SRC_ALPHA: *v = C->bsrc_a; return 1; case GL_BLEND_DST_ALPHA: *v = C->bdst_a; return 1;
    case GL_BLEND_EQUATION_RGB: *v = C->beq_rgb; return 1; case GL_BLEND_EQUATION_ALPHA: *v = C->beq_a; return 1;
    case GL_DEPTH_FUNC: *v = C->depth_func; return 1; case GL_DEPTH_WRITEMASK: *v = C->depth_mask; return 1;
    case GL_CULL_FACE_MODE: *v = C->cull_mode; return 1; case GL_FRONT_FACE: *v = C->front_face; return 1;
    case GL_COLOR_WRITEMASK: v[0] = C->cmask[0]; v[1] = C->cmask[1]; v[2] = C->cmask[2]; v[3] = C->cmask[3]; return 4;
    case GL_STENCIL_FUNC: *v = C->sfunc[0]; return 1; case GL_STENCIL_REF: *v = C->sref[0]; return 1;
    case GL_STENCIL_VALUE_MASK: *v = C->smask[0]; return 1; case GL_STENCIL_WRITEMASK: *v = C->swmask[0]; return 1;
    case GL_STENCIL_BACK_FUNC: *v = C->sfunc[1]; return 1; case GL_STENCIL_BACK_REF: *v = C->sref[1]; return 1;
    case GL_STENCIL_BACK_VALUE_MASK: *v = C->smask[1]; return 1; case GL_STENCIL_BACK_WRITEMASK: *v = C->swmask[1]; return 1;
    case GL_STENCIL_FAIL: *v = C->sfail[0]; return 1; case GL_STENCIL_PASS_DEPTH_FAIL: *v = C->szfail[0]; return 1;
    case GL_STENCIL_PASS_DEPTH_PASS: *v = C->szpass[0]; return 1; case GL_STENCIL_CLEAR_VALUE: *v = C->clear_s; return 1;
    case GL_UNPACK_ALIGNMENT: *v = C->unpack_align; return 1; case GL_PACK_ALIGNMENT: *v = C->pack_align; return 1;
    case GL_IMPLEMENTATION_COLOR_READ_FORMAT: *v = GL_RGBA; return 1;
    case GL_IMPLEMENTATION_COLOR_READ_TYPE: *v = GL_UNSIGNED_BYTE; return 1;
    case GL_GENERATE_MIPMAP_HINT: *v = C->hint_mipmap ? C->hint_mipmap : GL_DONT_CARE; return 1;
    }
    *v = 0; return 0;
}
GLAPI void E glGetIntegerv(GLenum p, GLint *v) { if (!geti(p, v) && p != GL_COMPRESSED_TEXTURE_FORMATS) LOG("sgl: glGetIntegerv(0x%x) unknown", p); }
GLAPI void E glGetFloatv(GLenum p, GLfloat *v) {
    GLint iv[4]; int n, i;
    switch (p) {
    case GL_COLOR_CLEAR_VALUE: memcpy(v, C->clear_c, 16); return;
    case GL_DEPTH_CLEAR_VALUE: *v = C->clear_d; return;
    case GL_DEPTH_RANGE: v[0] = C->near_; v[1] = C->far_; return;
    case GL_BLEND_COLOR: memcpy(v, C->bcolor, 16); return;
    case GL_LINE_WIDTH: *v = C->line_width; return;
    case GL_ALIASED_LINE_WIDTH_RANGE: case GL_ALIASED_POINT_SIZE_RANGE: v[0] = 1; v[1] = 64; return;
    case GL_POLYGON_OFFSET_FACTOR: *v = C->po_factor; return; case GL_POLYGON_OFFSET_UNITS: *v = C->po_units; return;
    }
    n = geti(p, iv); for (i = 0; i < n; i++) v[i] = (GLfloat)iv[i];
    if (!n) *v = 0;
}
GLAPI void E glGetBooleanv(GLenum p, GLboolean *v) { GLint iv[4] = {0}; int n = geti(p, iv), i; for (i = 0; i < (n ? n : 1); i++) v[i] = iv[i] != 0; }
GLAPI void E glGetTexParameterxv(GLenum t, GLenum p, GLint *v) { glGetTexParameteriv(t, p, v); }
