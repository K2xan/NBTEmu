/* sgl_raster.c - vertex processing, clipping, rasterization, per-fragment operations */
#include <stdlib.h>
#include <string.h>
#include "sgl.h"
#include "sgl_os.h"
#include <emmintrin.h>
uint64_t sgl_cyc_draw;   /* ClockCycles spent in sgl_draw (profiling, logged per frame by eglSwapBuffers) */

typedef struct { sgl_v4 pos; sgl_v4 v[SGL_MAX_VARY]; float psize; } vtx;
typedef struct { float x, y, z, iw; sgl_v4 v[SGL_MAX_VARY]; } svtx;     /* window space, varyings premultiplied by 1/w */

int sgl_get_target(sgl_ctx *c, sgl_target *t) {
    memset(t, 0, sizeof *t);
    if (!c->cur_fb) {
        t->color = &c->win; t->depth = c->win_depth; t->stencil = c->win_stencil; t->w = c->win.w; t->h = c->win.h;
        return 1;
    }
    {
        sgl_framebuffer *f = &c->fb[c->cur_fb]; int k;
        for (k = 0; k < 3; k++) {
            sgl_image *im = NULL;
            if (!f->attach[k]) continue;
            if (f->attach_type[k] == GL_TEXTURE) im = &c->tex[f->attach[k]].img;
            else if (f->attach_type[k] == GL_RENDERBUFFER) im = &c->rb[f->attach[k]].img;
            if (!im) continue;
            if (k == 0) { t->color = im; t->w = im->w; t->h = im->h; }
            if (k == 1 && im->depth) { t->depth = im->depth; if (!t->w) { t->w = im->w; t->h = im->h; } }
            if (k == 2 && im->stencil) t->stencil = im->stencil;
            if (k == 1 && im->stencil && !t->stencil) t->stencil = im->stencil;
        }
        if (t->color && !t->color->px) t->color = NULL;
        return t->w > 0;
    }
}

static inline uint32_t hmix(uint32_t h, uint32_t v);
static uint32_t hwords(uint32_t h, const void *p, size_t bytes);
static uint32_t hstate(const sgl_ctx *c, uint32_t h);
static unsigned sampled_units(const sgl_program *p);
static int cache_on(sgl_ctx *c);
static int cache_event(sgl_ctx *c, uint32_t sig);
static void cache_after(sgl_ctx *c);
static void cache_clear_parts(uint32_t h);
static inline uint32_t pack4(sgl_v4 col) {           /* 4 floats already clamped to [0,1] -> RGBA8 (same rounding as to8) */
    __m128 f; __m128i i; memcpy(&f, &col, 16);
    i = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(f, _mm_set1_ps(255.0f)), _mm_set1_ps(0.5f)));
    i = _mm_packs_epi32(i, i); i = _mm_packus_epi16(i, i);
    return (uint32_t)_mm_cvtsi128_si32(i);
}
static inline sgl_v4 unpack8(uint32_t p) {
    __m128i v = _mm_cvtsi32_si128((int)p), z = _mm_setzero_si128();
    __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(v, z), z)), _mm_set1_ps(1.0f / 255.0f));
    sgl_v4 r; memcpy(&r, &f, 16); return r;
}
static inline uint8_t to8(float f) { f = f < 0 ? 0 : (f > 1 ? 1 : f); return (uint8_t)(f * 255.0f + 0.5f); }

static void clip_rect(sgl_ctx *c, const sgl_target *t, int *x0, int *y0, int *x1, int *y1) {
    if (*x0 < 0) *x0 = 0; if (*y0 < 0) *y0 = 0;
    if (*x1 > t->w) *x1 = t->w; if (*y1 > t->h) *y1 = t->h;
    if (c->scissor) {
        if (*x0 < c->sx) *x0 = c->sx; if (*y0 < c->sy) *y0 = c->sy;
        if (*x1 > c->sx + c->sw) *x1 = c->sx + c->sw; if (*y1 > c->sy + c->sh_) *y1 = c->sy + c->sh_;
    }
}

void sgl_clear(sgl_ctx *c, GLbitfield mask) {
    sgl_target t; int x0 = 0, y0 = 0, x1, y1, x, y, cached = 0;
    if (!sgl_get_target(c, &t)) return;
    if (c->cur_fb) { if (t.color) t.color->ver = ++sgl_epoch; }
    else if (cache_on(c)) {
        uint32_t h = hmix(0x2545f491u, 0xC1EA4u);
        h = hmix(h, mask); h = hwords(h, c->clear_c, 16); h = hwords(h, &c->clear_d, 4); h = hmix(h, c->clear_s);
        h = hmix(h, c->depth_mask); h = hmix(h, c->swmask[0]); for (x = 0; x < 4; x++) h = hmix(h, c->cmask[x]);
        h = hmix(h, c->scissor); if (c->scissor) { h = hmix(h, c->sx); h = hmix(h, c->sy); h = hmix(h, c->sw); h = hmix(h, c->sh_); }
        cache_clear_parts(h);
        if (cache_event(c, h)) return;
        cached = 1;
    }
    x1 = t.w; y1 = t.h; clip_rect(c, &t, &x0, &y0, &x1, &y1);
    if ((mask & GL_COLOR_BUFFER_BIT) && t.color) {
        uint32_t v = to8(c->clear_c[0]) | to8(c->clear_c[1]) << 8 | to8(c->clear_c[2]) << 16 | (uint32_t)to8(c->clear_c[3]) << 24;
        uint32_t keep = (c->cmask[0] ? 0 : 0xff) | (c->cmask[1] ? 0 : 0xff00) | (c->cmask[2] ? 0 : 0xff0000) | (c->cmask[3] ? 0 : 0xff000000u);
        for (y = y0; y < y1; y++) {
            uint32_t *row = t.color->px + (size_t)y * t.w;
            for (x = x0; x < x1; x++) row[x] = (row[x] & keep) | (v & ~keep);
        }
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) && t.depth && c->depth_mask)
        for (y = y0; y < y1; y++) for (x = x0; x < x1; x++) t.depth[(size_t)y * t.w + x] = c->clear_d;
    if ((mask & GL_STENCIL_BUFFER_BIT) && t.stencil)
        for (y = y0; y < y1; y++) for (x = x0; x < x1; x++) {
            uint8_t *s = &t.stencil[(size_t)y * t.w + x];
            *s = (uint8_t)((*s & ~c->swmask[0]) | (c->clear_s & c->swmask[0]));
        }
    if (cached) cache_after(c);
}

/* ---------------------------------------------------------------- vertex fetch + shading */
static float comp(const uint8_t *p, GLenum type, int norm, int i) {
    switch (type) {
    case GL_FLOAT: { float f; memcpy(&f, p + 4 * i, 4); return f; }
    case GL_FIXED: { int32_t v; memcpy(&v, p + 4 * i, 4); return v / 65536.0f; }
    case GL_UNSIGNED_BYTE: return norm ? p[i] / 255.0f : p[i];
    case GL_BYTE: { int8_t v = (int8_t)p[i]; return norm ? (2 * v + 1) / 255.0f : v; }
    case GL_UNSIGNED_SHORT: { uint16_t v; memcpy(&v, p + 2 * i, 2); return norm ? v / 65535.0f : v; }
    case GL_SHORT: { int16_t v; memcpy(&v, p + 2 * i, 2); return norm ? (2 * v + 1) / 65535.0f : v; }
    }
    return 0;
}
static int tsize(GLenum type) {
    return (type == GL_FLOAT || type == GL_FIXED) ? 4 : (type == GL_SHORT || type == GL_UNSIGNED_SHORT) ? 2 : 1;
}

static void shade_vertex(sgl_ctx *c, sgl_program *p, unsigned idx, vtx *out, const sgl_sctx *sx) {
    sgl_v4 A[SGL_MAX_ATTR]; int l;
    memset(A, 0, sizeof A);
    for (l = 0; l < SGL_MAX_ATTR; l++) {
        int s = p->attr_slot[l]; sgl_attrib *a = &c->attr[l];
        if (s < 0) continue;
        if (a->enabled) {
            const uint8_t *base = a->buffer ? c->buf[a->buffer].data + (size_t)a->ptr : (const uint8_t *)a->ptr;
            int stride = a->stride ? a->stride : a->size * tsize(a->type), k;
            sgl_v4 v = {0, 0, 0, 1};
            if (!base) { A[s] = v; continue; }
            base += (size_t)stride * idx;
            for (k = 0; k < a->size; k++) v[k] = comp(base, a->type, a->normalized, k);
            A[s] = v;
        } else A[s] = (sgl_v4){a->cur[0], a->cur[1], a->cur[2], a->cur[3]};
    }
    memset(out, 0, sizeof *out);
    out->psize = 1.0f;
    ((sgl_vs_fn)p->ve->fn)(sx, p->vu, A, out->v, &out->pos, &out->psize);
}

/* ---------------------------------------------------------------- clipping (homogeneous, near & far planes) */
static void lerp_vtx(vtx *r, const vtx *a, const vtx *b, float t, int nv) {
    int i;
    r->pos = a->pos + (b->pos - a->pos) * sgl_bc(t);
    for (i = 0; i < nv; i++) r->v[i] = a->v[i] + (b->v[i] - a->v[i]) * sgl_bc(t);
    r->psize = a->psize;
}
static int clip_poly(vtx *in, int n, vtx *out, int nv) {
    vtx tmp[12]; vtx *src = in, *dst = tmp; int plane, i, m = n;
    for (plane = 0; plane < 2; plane++) {
        int k = 0;
        for (i = 0; i < m; i++) {
            vtx *a = &src[i], *b = &src[(i + 1) % m];
            float da = plane ? a->pos[3] - a->pos[2] : a->pos[3] + a->pos[2];
            float db = plane ? b->pos[3] - b->pos[2] : b->pos[3] + b->pos[2];
            if (da >= 0) dst[k++] = *a;
            if ((da >= 0) != (db >= 0)) lerp_vtx(&dst[k++], a, b, da / (da - db), nv);
        }
        m = k;
        if (plane == 0) { src = dst; dst = out; } 
        if (m < 3) return 0;
    }
    return m;      /* result is in out */
}

/* ---------------------------------------------------------------- per-fragment operations */
static inline int cmpf(GLenum f, float a, float b) {
    switch (f) {
    case GL_NEVER: return 0; case GL_LESS: return a < b; case GL_EQUAL: return a == b; case GL_LEQUAL: return a <= b;
    case GL_GREATER: return a > b; case GL_NOTEQUAL: return a != b; case GL_GEQUAL: return a >= b; default: return 1;
    }
}
static inline uint8_t sop(GLenum op, uint8_t s, int ref) {
    switch (op) {
    case GL_ZERO: return 0; case GL_REPLACE: return (uint8_t)ref; case GL_INCR: return s == 255 ? 255 : s + 1;
    case GL_DECR: return s ? s - 1 : 0; case GL_INVERT: return (uint8_t)~s; case GL_INCR_WRAP: return s + 1;
    case GL_DECR_WRAP: return s - 1; default: return s;
    }
}
static inline sgl_v4 bfac(sgl_ctx *c, GLenum f, sgl_v4 s, sgl_v4 d, int alpha) {
    float sa = s[3];
    switch (f) {
    case GL_ZERO: return sgl_bc(0); case GL_ONE: return sgl_bc(1);
    case GL_SRC_COLOR: return s; case GL_ONE_MINUS_SRC_COLOR: return sgl_bc(1) - s;
    case GL_DST_COLOR: return d; case GL_ONE_MINUS_DST_COLOR: return sgl_bc(1) - d;
    case GL_SRC_ALPHA: return sgl_bc(sa); case GL_ONE_MINUS_SRC_ALPHA: return sgl_bc(1 - sa);
    case GL_DST_ALPHA: return sgl_bc(d[3]); case GL_ONE_MINUS_DST_ALPHA: return sgl_bc(1 - d[3]);
    case GL_CONSTANT_COLOR: return (sgl_v4){c->bcolor[0], c->bcolor[1], c->bcolor[2], c->bcolor[3]};
    case GL_ONE_MINUS_CONSTANT_COLOR: return sgl_bc(1) - (sgl_v4){c->bcolor[0], c->bcolor[1], c->bcolor[2], c->bcolor[3]};
    case GL_CONSTANT_ALPHA: return sgl_bc(c->bcolor[3]); case GL_ONE_MINUS_CONSTANT_ALPHA: return sgl_bc(1 - c->bcolor[3]);
    case GL_SRC_ALPHA_SATURATE: { float k = sa < 1 - d[3] ? sa : 1 - d[3]; return alpha ? sgl_bc(1) : sgl_bc(k); }
    }
    return sgl_bc(1);
}
static inline sgl_v4 beq(GLenum e, sgl_v4 a, sgl_v4 b) {
    return e == GL_FUNC_SUBTRACT ? a - b : e == GL_FUNC_REVERSE_SUBTRACT ? b - a : a + b;
}

typedef struct {
    sgl_ctx *c; sgl_program *p; sgl_target t; sgl_sctx sx; int nfv; int has_stencil, has_depth;
    long frags, tris; int band_n, band_k;   /* per-thread stats; this thread draws rows with (y>>3) % band_n == band_k */
    int bfast; float bk[8];   /* blend fast path: factor = k0 + k1*src_alpha for rgb src/dst, alpha src/dst */
    int skip0;     /* blending leaves dst unchanged for a transparent fragment: 2 = when alpha 0, 1 = when rgba all 0 */
} rstate;

static void fragment(rstate *r, int x, int y, float z, int front, const sgl_v4 *fv, float iw) {
    sgl_ctx *c = r->c; size_t o = (size_t)y * r->t.w + x; int f = front ? 0 : 1;
    uint8_t *sp = r->has_stencil ? &r->t.stencil[o] : NULL;
    sgl_v4 col;
    if (sp && c->stencil_test) {
        unsigned m = c->smask[f];
        if (!cmpf(c->sfunc[f], (float)(c->sref[f] & m), (float)(*sp & m))) {
            *sp = (uint8_t)((*sp & ~c->swmask[f]) | (sop(c->sfail[f], *sp, c->sref[f]) & c->swmask[f])); return;
        }
    }
    if (c->depth_test && r->has_depth) {
        if (!cmpf(c->depth_func, z, r->t.depth[o])) {
            if (sp && c->stencil_test) *sp = (uint8_t)((*sp & ~c->swmask[f]) | (sop(c->szfail[f], *sp, c->sref[f]) & c->swmask[f]));
            return;
        }
    }
    r->sx.fragcoord = (sgl_v4){x + 0.5f, y + 0.5f, z, iw};
    r->sx.front = front;
    col = (sgl_v4){0, 0, 0, 1};
#ifdef BENCH_NOSHADER
    col = fv[0];
#else
    if (!((sgl_fs_fn)r->p->fe->fn)(&r->sx, r->p->fu, fv, &col)) return;
#endif
    r->frags++;
    if (sp && c->stencil_test) *sp = (uint8_t)((*sp & ~c->swmask[f]) | (sop(c->szpass[f], *sp, c->sref[f]) & c->swmask[f]));
    if (c->depth_test && r->has_depth && c->depth_mask) r->t.depth[o] = z;
    if (!r->t.color) return;
    {
        uint32_t *px = &r->t.color->px[o], old = *px, nw;
        col = sgl_vclamp(col, sgl_bc(0), sgl_bc(1));
        if (r->skip0 && col[3] == 0.0f && (r->skip0 == 2 || (col[0] == 0.0f && col[1] == 0.0f && col[2] == 0.0f))) return;
        if (c->blend && r->bfast) {
            sgl_v4 d = unpack8(old), res; float sa = col[3];
            float fs = r->bk[0] + r->bk[1] * sa, fd = r->bk[2] + r->bk[3] * sa, fsa = r->bk[4] + r->bk[5] * sa, fda = r->bk[6] + r->bk[7] * sa;
            res = col * sgl_bc(fs) + d * sgl_bc(fd);
            res[3] = col[3] * fsa + d[3] * fda;
            col = sgl_vmin(res, sgl_bc(1.0f));
        } else if (c->blend) {
            const float k = 1.0f / 255.0f;
            sgl_v4 d = {(old & 255) * k, ((old >> 8) & 255) * k, ((old >> 16) & 255) * k, (old >> 24) * k};
            sgl_v4 sf = bfac(c, c->bsrc_rgb, col, d, 0), df = bfac(c, c->bdst_rgb, col, d, 0);
            sgl_v4 rgb = beq(c->beq_rgb, col * sf, d * df);
            float sa = bfac(c, c->bsrc_a, col, d, 1)[3], da = bfac(c, c->bdst_a, col, d, 1)[3];
            float a = c->beq_a == GL_FUNC_SUBTRACT ? col[3] * sa - d[3] * da : c->beq_a == GL_FUNC_REVERSE_SUBTRACT ? d[3] * da - col[3] * sa : col[3] * sa + d[3] * da;
            col = (sgl_v4){rgb[0], rgb[1], rgb[2], a};
        }
        nw = pack4(sgl_vmax(col, sgl_bc(0.0f)));
        if (!(c->cmask[0] && c->cmask[1] && c->cmask[2] && c->cmask[3])) {
            uint32_t keep = (c->cmask[0] ? 0 : 0xff) | (c->cmask[1] ? 0 : 0xff00) | (c->cmask[2] ? 0 : 0xff0000) | (c->cmask[3] ? 0 : 0xff000000u);
            nw = (old & keep) | (nw & ~keep);
        }
        *px = nw;
    }
}

/* ---------------------------------------------------------------- triangle rasterization */
static void to_window(sgl_ctx *c, const vtx *v, svtx *s, const sgl_program *p) {
    float iw = 1.0f / v->pos[3]; int i;
    s->x = c->vx + (v->pos[0] * iw + 1.0f) * 0.5f * c->vw;
    s->y = c->vy + (v->pos[1] * iw + 1.0f) * 0.5f * c->vh;
    s->z = c->near_ + (v->pos[2] * iw + 1.0f) * 0.5f * (c->far_ - c->near_);
    s->iw = iw;
    for (i = 0; i < p->nvary; i++) s->v[i] = v->v[p->vary_map[i]] * sgl_bc(iw);
}

/* Triangle rasterization: per scanline, find the span inside all three edges, then step
 * depth, 1/w and the (1/w-premultiplied) varyings incrementally along x.
 * When all vertices share the same w (2D UI) the per-pixel perspective division is skipped. */
static void raster_tri(rstate *r, const svtx *a, const svtx *b, const svtx *d, int front) {
    sgl_ctx *c = r->c;
    float area = (b->x - a->x) * (d->y - a->y) - (b->y - a->y) * (d->x - a->x);
    int x0, y0, x1, y1, y, i, n = r->nfv, affine;
    float inv, A[3], B[3], Cc[3];
    float dzdx, dzdy, z0, dwdx, dwdy, w0c;
    sgl_v4 dvdx[SGL_MAX_VARY], dvdy[SGL_MAX_VARY], v0c[SGL_MAX_VARY];
    const svtx *P[3];
    long long X[3], Y[3], EA[3], EB[3], EC[3]; int sign;
    if (area == 0) return;
    inv = 1.0f / area;
    x0 = (int)floorf(fminf(a->x, fminf(b->x, d->x))); x1 = (int)ceilf(fmaxf(a->x, fmaxf(b->x, d->x)));
    y0 = (int)floorf(fminf(a->y, fminf(b->y, d->y))); y1 = (int)ceilf(fmaxf(a->y, fmaxf(b->y, d->y)));
    if (x0 < c->vx) x0 = c->vx; if (y0 < c->vy) y0 = c->vy;
    if (x1 > c->vx + c->vw) x1 = c->vx + c->vw; if (y1 > c->vy + c->vh) y1 = c->vy + c->vh;
    clip_rect(c, &r->t, &x0, &y0, &x1, &y1);
    if (x0 >= x1 || y0 >= y1) return;
    r->tris++;
    /* normalized barycentric weight of vertex k:  w_k(x,y) = A[k]*x + B[k]*y + Cc[k]  (edge opposite to k) */
    P[0] = a; P[1] = b; P[2] = d;
    for (i = 0; i < 3; i++) {
        const svtx *p = P[(i + 1) % 3], *q = P[(i + 2) % 3];
        A[i] = (p->y - q->y) * inv; B[i] = (q->x - p->x) * inv; Cc[i] = (p->x * q->y - q->x * p->y) * inv;
    }
    /* exact coverage: vertices snapped to 1/16 pixel, integer edge functions E_k(X,Y) = EA*X + EB*Y + EC,
     * oriented so the inside is positive; pixels exactly on an edge belong to top/left edges only */
    sign = area > 0 ? 1 : -1;
    for (i = 0; i < 3; i++) { X[i] = (long long)floorf(P[i]->x * 16.0f + 0.5f); Y[i] = (long long)floorf(P[i]->y * 16.0f + 0.5f); }
    for (i = 0; i < 3; i++) {
        int p = (i + 1) % 3, q = (i + 2) % 3;
        EA[i] = sign * (Y[p] - Y[q]); EB[i] = sign * (X[q] - X[p]); EC[i] = sign * (X[p] * Y[q] - X[q] * Y[p]);
        /* top-left rule: on an edge that is not top or left, a pixel exactly on it is outside */
        if (!(EA[i] > 0 || (EA[i] == 0 && EB[i] < 0))) EC[i] -= 1;
    }
    /* plane equations for z, 1/w and varyings: f(x,y) = sum_k w_k f_k */
    dzdx = A[0] * a->z + A[1] * b->z + A[2] * d->z; dzdy = B[0] * a->z + B[1] * b->z + B[2] * d->z;
    z0 = Cc[0] * a->z + Cc[1] * b->z + Cc[2] * d->z;
    dwdx = A[0] * a->iw + A[1] * b->iw + A[2] * d->iw; dwdy = B[0] * a->iw + B[1] * b->iw + B[2] * d->iw;
    w0c = Cc[0] * a->iw + Cc[1] * b->iw + Cc[2] * d->iw;
    affine = a->iw == b->iw && b->iw == d->iw;
    {   /* in the affine case the varyings are used without the 1/w premultiplication */
        float k = affine ? 1.0f / a->iw : 1.0f;
        for (i = 0; i < n; i++) {
            sgl_v4 va = a->v[i] * sgl_bc(k), vb = b->v[i] * sgl_bc(k), vd = d->v[i] * sgl_bc(k);
            dvdx[i] = va * sgl_bc(A[0]) + vb * sgl_bc(A[1]) + vd * sgl_bc(A[2]);
            dvdy[i] = va * sgl_bc(B[0]) + vb * sgl_bc(B[1]) + vd * sgl_bc(B[2]);
            v0c[i] = va * sgl_bc(Cc[0]) + vb * sgl_bc(Cc[1]) + vd * sgl_bc(Cc[2]);
        }
    }
    for (y = y0; y < y1; y++) {
        float py = y + 0.5f, lo = x0 + 0.5f, hi = x1 - 0.5f;
        if (r->band_n > 1 && ((y >> 3) % r->band_n) != r->band_k) { if ((y & 7) == 0 || y == y0) y |= 7; continue; }
        int xs, xe, x, k;
        /* span: for each edge, A*x + (B*py + C) >= 0 */
        for (k = 0; k < 3; k++) {
            float e = B[k] * py + Cc[k];
            if (A[k] > 0) { float t = -e / A[k]; if (t > lo) lo = t; }
            else if (A[k] < 0) { float t = -e / A[k]; if (t < hi) hi = t; }
            else if (e < 0) { lo = 1; hi = 0; }
        }
        if (lo > hi) continue;
        xs = (int)ceilf(lo - 0.5f) - 1; xe = (int)floorf(hi - 0.5f) + 1;     /* float span, widened; exact test below */
        if (xs < x0) xs = x0; if (xe > x1 - 1) xe = x1 - 1;
        if (xs > xe) continue;
        {
            float px = xs + 0.5f;
            float z = z0 + dzdx * px + dzdy * py, iw = w0c + dwdx * px + dwdy * py;
            sgl_v4 v[SGL_MAX_VARY], fv[SGL_MAX_VARY];
            long long PX = 16LL * xs + 8, PY = 16LL * y + 8;
            long long e0 = EA[0] * PX + EB[0] * PY + EC[0], e1 = EA[1] * PX + EB[1] * PY + EC[1], e2 = EA[2] * PX + EB[2] * PY + EC[2];
            long long s0 = EA[0] * 16, s1 = EA[1] * 16, s2 = EA[2] * 16;
            for (i = 0; i < n; i++) v[i] = v0c[i] + dvdx[i] * sgl_bc(px) + dvdy[i] * sgl_bc(py);
            for (x = xs; x <= xe; x++) {
                if ((e0 | e1 | e2) >= 0) {
                    if (affine) fragment(r, x, y, z, front, v, iw);
                    else {
                        float kk = 1.0f / iw;
                        for (i = 0; i < n; i++) fv[i] = v[i] * sgl_bc(kk);
                        fragment(r, x, y, z, front, fv, iw);
                    }
                }
                e0 += s0; e1 += s1; e2 += s2;
                z += dzdx; iw += dwdx;
                for (i = 0; i < n; i++) v[i] += dvdx[i];
            }
        }
    }
}

static void draw_tri(rstate *r, vtx *a, vtx *b, vtx *d) {
    sgl_ctx *c = r->c; vtx in[3], out[12]; svtx s[12]; int n, i, front;
    float area;
    in[0] = *a; in[1] = *b; in[2] = *d;
    n = clip_poly(in, 3, out, r->p->ve->vlen);
    if (!n) return;
    for (i = 0; i < n; i++) to_window(c, &out[i], &s[i], r->p);
    area = 0;
    for (i = 0; i < n; i++) { int j = (i + 1) % n; area += s[i].x * s[j].y - s[j].x * s[i].y; }
    front = (area > 0) == (c->front_face == GL_CCW);
    if (c->cull && (c->cull_mode == GL_FRONT_AND_BACK || (c->cull_mode == GL_BACK && !front) || (c->cull_mode == GL_FRONT && front))) return;
    for (i = 1; i + 1 < n; i++) raster_tri(r, &s[0], &s[i], &s[i + 1], front);
}

/* lines and points are expanded to screen aligned quads */
static void draw_quad_win(rstate *r, svtx *q) { raster_tri(r, &q[0], &q[1], &q[2], 1); raster_tri(r, &q[0], &q[2], &q[3], 1); }
static void draw_line(rstate *r, vtx *a, vtx *b) {
    svtx s[2], q[4]; float dx, dy, l, hw = (r->c->line_width > 1 ? r->c->line_width : 1) * 0.5f; int k;
    if (a->pos[3] <= 0 || b->pos[3] <= 0) return;
    to_window(r->c, a, &s[0], r->p); to_window(r->c, b, &s[1], r->p);
    dx = s[1].x - s[0].x; dy = s[1].y - s[0].y; l = sqrtf(dx * dx + dy * dy);
    if (l == 0) return;
    dx = -dy / l * hw; dy = (s[1].x - s[0].x) / l * hw;
    q[0] = s[0]; q[1] = s[1]; q[2] = s[1]; q[3] = s[0];
    q[0].x += dx; q[0].y += dy; q[1].x += dx; q[1].y += dy; q[2].x -= dx; q[2].y -= dy; q[3].x -= dx; q[3].y -= dy;
    for (k = 0; k < 4; k++) (void)k;
    draw_quad_win(r, q);
}
static void draw_point(rstate *r, vtx *a) {
    svtx s, q[4]; float h = (a->psize > 1 ? a->psize : 1) * 0.5f;
    if (a->pos[3] <= 0) return;
    to_window(r->c, a, &s, r->p);
    q[0] = q[1] = q[2] = q[3] = s;
    q[0].x -= h; q[0].y -= h; q[1].x += h; q[1].y -= h; q[2].x += h; q[2].y += h; q[3].x -= h; q[3].y += h;
    draw_quad_win(r, q);
}

extern void (*sgl_log)(const char *fmt, ...);


/* ---------------------------------------------------------------- draw-prefix cache (SGL_CACHE=0 disables)
 * The HMI redraws the whole screen every frame, starting with the same static background layers.  Every window
 * draw/clear gets a signature (program, uniforms, shaded vertices, state, bound textures + content versions).
 * While a frame's leading events match the previous frame's, they are skipped; at the first different event the
 * framebuffer is restored from a snapshot taken after the last matching event.  Snapshots are only taken for the
 * prefix that was stable over the last two frames, so animated frames pay nothing. */
unsigned sgl_epoch;
#define CMAX 8
#define SMAX 128
static struct {
    sgl_ctx *c; uint32_t *winpx; int w, h, on;
    uint32_t prev[SMAX], cur[SMAX]; int prev_n, cur_n, stable;
    uint32_t pcomp[SMAX][6], ccomp[SMAX][6];   /* signature parts: kind/prog, fu, vu, verts, state, textures */
    uint32_t *scol[CMAX]; float *sdep[CMAX]; uint8_t *sst[CMAX]; int valid[CMAX];
    int prefix, skipped, want, fskip;
    long skips, frames, restores;
} K;

static inline uint32_t hmix(uint32_t h, uint32_t v) { h ^= v; h *= 0x01000193u; h ^= h >> 15; return h; }
static uint32_t hwords(uint32_t h, const void *p, size_t bytes) {
    const uint32_t *w = p; size_t i, n = bytes / 4;
    for (i = 0; i < n; i++) h = hmix(h, w[i]);
    return h;
}
/* texture identity for the draw cache: a hash of its pixels, recomputed only when the texture changed;
 * the HMI re-uploads / re-renders some textures with identical content during transitions */
static uint32_t tex_content(sgl_image *im) {
    if (im->hver != im->ver || !im->hver) {
        uint32_t h = hmix(hmix(0x51ed27u, im->w), im->h);
        if (im->px) h = hwords(h, im->px, (size_t)im->w * im->h * 4);
        im->chash = h; im->hver = im->ver;
    }
    return im->chash;
}
/* texture units the program's code samples: sampler uniforms that the code reads (umask) -> their unit numbers */
static unsigned sampled_units(const sgl_program *p) {
    unsigned m = 0; int s;
    const sgl_shader_entry *e[2] = { p->fe, p->ve }; const float *ub[2] = { p->fu, p->vu };
    for (s = 0; s < 2; s++) {
        const sgl_sym *y;
        if (!e[s] || !ub[s] || !e[s]->unis) continue;
        for (y = e[s]->unis; y->name; y++)
            if (y->type == SGL_SAMPLER2D && e[s]->umask[y->off]) { int u = (int)ub[s][y->off]; if (u >= 0 && u < 32) m |= 1u << u; }
    }
    return m;
}
static uint32_t hstate(const sgl_ctx *c, uint32_t h) {
    int k;
    h = hmix(h, c->vx); h = hmix(h, c->vy); h = hmix(h, c->vw); h = hmix(h, c->vh);
    h = hwords(h, &c->near_, 4); h = hwords(h, &c->far_, 4);
    h = hmix(h, c->scissor); if (c->scissor) { h = hmix(h, c->sx); h = hmix(h, c->sy); h = hmix(h, c->sw); h = hmix(h, c->sh_); }
    h = hmix(h, c->blend);
    if (c->blend) { h = hmix(h, c->bsrc_rgb); h = hmix(h, c->bdst_rgb); h = hmix(h, c->bsrc_a); h = hmix(h, c->bdst_a);
                    h = hmix(h, c->beq_rgb); h = hmix(h, c->beq_a); h = hwords(h, c->bcolor, 16); }
    h = hmix(h, c->depth_test); h = hmix(h, c->depth_mask); h = hmix(h, c->depth_func);
    h = hmix(h, c->stencil_test);
    if (c->stencil_test) for (k = 0; k < 2; k++) { h = hmix(h, c->sfunc[k]); h = hmix(h, c->sfail[k]); h = hmix(h, c->szfail[k]);
        h = hmix(h, c->szpass[k]); h = hmix(h, c->sref[k]); h = hmix(h, c->smask[k]); h = hmix(h, c->swmask[k]); }
    h = hmix(h, c->cull); h = hmix(h, c->cull_mode); h = hmix(h, c->front_face);
    for (k = 0; k < 4; k++) h = hmix(h, c->cmask[k]);
    h = hwords(h, &c->line_width, 4); h = hmix(h, c->poly_offset);
    return h;
}

static void cache_reset(sgl_ctx *c) {
    int k;
    for (k = 0; k < CMAX; k++) { free(K.scol[k]); free(K.sdep[k]); free(K.sst[k]); K.scol[k] = NULL; K.sdep[k] = NULL; K.sst[k] = NULL; K.valid[k] = 0; }
    K.c = c; K.winpx = c->win.px; K.w = c->win.w; K.h = c->win.h;
    K.prev_n = K.cur_n = K.stable = 0; K.prefix = 1; K.skipped = 0;
}
static int cache_on(sgl_ctx *c) {
    if (!K.on) { const char *e = getenv("SGL_CACHE"); K.on = (e && *e == '0') ? -1 : 1; }
    if (K.on < 0 || !c->win.px) return 0;
    if (K.c != c || K.winpx != c->win.px || K.w != c->win.w || K.h != c->win.h) cache_reset(c);
    return 1;
}
static void snap_copy(sgl_ctx *c, int k, int save) {
    size_t n = (size_t)c->win.w * c->win.h;
    if (save) {
        if (!K.scol[k]) K.scol[k] = malloc(n * 4);
        if (c->win_depth && !K.sdep[k]) K.sdep[k] = malloc(n * 4);
        if (c->win_stencil && !K.sst[k]) K.sst[k] = malloc(n);
        if (!K.scol[k] || (c->win_depth && !K.sdep[k]) || (c->win_stencil && !K.sst[k])) { K.valid[k] = 0; return; }
        memcpy(K.scol[k], c->win.px, n * 4);
        if (c->win_depth) memcpy(K.sdep[k], c->win_depth, n * 4);
        if (c->win_stencil) memcpy(K.sst[k], c->win_stencil, n);
        K.valid[k] = 1;
    } else {
        memcpy(c->win.px, K.scol[k], n * 4);
        if (c->win_depth) memcpy(c->win_depth, K.sdep[k], n * 4);
        if (c->win_stencil) memcpy(c->win_stencil, K.sst[k], n);
        K.restores++;
    }
}
/* bring the window image up to date: apply the skipped prefix */
void sgl_cache_flush(sgl_ctx *c) {
    int k;
    if (K.c != c || !K.prefix) return;
    if (K.skipped > 0) snap_copy(c, K.skipped - 1, 0);
    K.prefix = 0;
    for (k = K.skipped; k < CMAX; k++) K.valid[k] = 0;
}
/* a window event with signature sig: returns 1 = skip it (its result is in the snapshots) */
static int cache_event(sgl_ctx *c, uint32_t sig) {
    int k = K.cur_n;
    if (K.cur_n < SMAX) K.cur[K.cur_n] = sig;
    K.cur_n++;
    K.want = 0;
    if (K.prefix && k < CMAX && k < K.prev_n && sig == K.prev[k] && K.valid[k]) { K.skipped = k + 1; K.skips++; K.fskip++; return 1; }
    if (K.prefix && k < K.prev_n && k < SMAX) {   /* first mismatch of this frame: say why (SGL_CACHE_LOG) */
        static int lg = -1; if (lg < 0) { const char *e = getenv("SGL_CACHE_LOG"); lg = e ? atoi(e) : 0; }
        if (lg && sgl_log) {
            const uint32_t *a = K.pcomp[k], *b = K.ccomp[k];
            sgl_log("sgl cache: frame %ld event %d differs:%s%s%s%s%s%s", K.frames, k, a[0] != b[0] ? " program" : "", a[1] != b[1] ? " frag-uniforms" : "",
                    a[2] != b[2] ? " vert-uniforms" : "", a[3] != b[3] ? " vertices" : "", a[4] != b[4] ? " state" : "", a[5] != b[5] ? " textures" : "");
            if (a[2] != b[2] && c->prog[c->cur_prog].vu) { const sgl_program *pp = &c->prog[c->cur_prog]; int q;
                for (q = 0; q < pp->ve->ulen && q < 64; q++) if (pp->ve->umask[q]) sgl_log("   vu[%d] = %g", q, pp->vu[q]); }
            if (a[1] != b[1] && c->prog[c->cur_prog].fu) { const sgl_program *pp = &c->prog[c->cur_prog]; int q;
                for (q = 0; q < pp->fe->ulen && q < 64; q++) if (pp->fe->umask[q]) sgl_log("   fu[%d] = %g", q, pp->fu[q]); }
        }
    }
    sgl_cache_flush(c);                      /* restores the skipped prefix, invalidates snapshots from here on */
    K.want = k < CMAX && k < K.stable;       /* this event belongs to the prefix that was stable lately */
    return 0;
}
static void cache_clear_parts(uint32_t h) { if (K.cur_n < SMAX) { memset(K.ccomp[K.cur_n], 0, sizeof K.ccomp[0]); K.ccomp[K.cur_n][4] = h; } }
static void cache_after(sgl_ctx *c) {
    int k = K.cur_n - 1;
    if (K.want && k >= 0 && k < CMAX) snap_copy(c, k, 1);
    K.want = 0;
}
void sgl_cache_frame_end(sgl_ctx *c) {
    int k, n;
    if (!cache_on(c)) return;
    sgl_cache_flush(c);
    n = K.cur_n < K.prev_n ? K.cur_n : K.prev_n; if (n > SMAX) n = SMAX;
    for (k = 0; k < n && K.cur[k] == K.prev[k]; k++) ;
    K.stable = k;
    if (K.cur_n == 0) K.stable = 0;
    memcpy(K.pcomp, K.ccomp, sizeof K.pcomp);
    memcpy(K.prev, K.cur, sizeof K.prev); K.prev_n = K.cur_n < SMAX ? K.cur_n : SMAX;
    {   static int every = -1; if (every < 0) { const char *e = getenv("SGL_CACHE_LOG"); every = e ? atoi(e) : 0; }
        if (every && sgl_log) sgl_log("sgl cache: frame %ld: %d events, skipped %d, stable %d, snapshots %d%d%d%d%d%d%d%d",
                                     K.frames, K.cur_n, K.fskip, K.stable, K.valid[0], K.valid[1], K.valid[2], K.valid[3], K.valid[4], K.valid[5], K.valid[6], K.valid[7]); }
    K.cur_n = 0; K.prefix = 1; K.skipped = 0; K.frames++; K.fskip = 0;
    if (sgl_log && (K.frames <= 40 || K.frames % 50 == 0))
        sgl_log("sgl cache: frame %ld stable prefix %d, %ld events skipped, %ld restores so far", K.frames, K.stable, K.skips, K.restores);
}

/* ---------------------------------------------------------------- worker threads (SGL_THREADS, default: CPU count) */
#include <pthread.h>
#define SGL_MAXT 8
typedef struct { rstate base; vtx *vs; int n; GLenum mode; long frags[SGL_MAXT], tris[SGL_MAXT]; } djob;
static struct { pthread_mutex_t m; pthread_cond_t go, done; unsigned gen; int pending, n; djob *job; } pool =
    { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0, NULL };
static void run_prims(rstate *r, GLenum mode, vtx *vs, int n);
static void job_part(djob *j, int k) {
    rstate r = j->base; r.band_n = pool.n; r.band_k = k; r.frags = r.tris = 0;
    run_prims(&r, j->mode, j->vs, j->n);
    j->frags[k] = r.frags; j->tris[k] = r.tris;
}
static void *worker(void *a) {
    int k = (int)(intptr_t)a; unsigned seen = 0;
    for (;;) {
        djob *j;
        pthread_mutex_lock(&pool.m);
        while (pool.gen == seen) pthread_cond_wait(&pool.go, &pool.m);
        seen = pool.gen; j = pool.job;
        pthread_mutex_unlock(&pool.m);
        job_part(j, k);
        pthread_mutex_lock(&pool.m);
        if (--pool.pending == 0) pthread_cond_signal(&pool.done);
        pthread_mutex_unlock(&pool.m);
    }
    return NULL;
}
static int pool_threads(void) {
    static int init;
    if (!init) {
        const char *e = getenv("SGL_THREADS"); int n = e ? atoi(e) : sgl_ncpu(), k;
        if (n < 1) n = 1; if (n > SGL_MAXT) n = SGL_MAXT;
        pool.n = n; init = 1;
        for (k = 1; k < n; k++) { pthread_t t; if (pthread_create(&t, NULL, worker, (void *)(intptr_t)k)) { pool.n = k; break; } }
        if (sgl_log) sgl_log("sgl: %d render thread(s)", pool.n);
    }
    return pool.n;
}
static void pool_run(djob *j) {
    int k;
    pthread_mutex_lock(&pool.m);
    pool.job = j; pool.pending = pool.n - 1; pool.gen++;
    pthread_cond_broadcast(&pool.go);
    pthread_mutex_unlock(&pool.m);
    job_part(j, 0);
    pthread_mutex_lock(&pool.m);
    while (pool.pending) pthread_cond_wait(&pool.done, &pool.m);
    pthread_mutex_unlock(&pool.m);
    (void)k;
}

static void run_prims(rstate *r, GLenum mode, vtx *vs, int n) {
    int i;
    switch (mode) {
    case GL_TRIANGLES: for (i = 0; i + 2 < n; i += 3) draw_tri(r, &vs[i], &vs[i + 1], &vs[i + 2]); break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < n; i++) {
            if (i & 1) draw_tri(r, &vs[i + 1], &vs[i], &vs[i + 2]); else draw_tri(r, &vs[i], &vs[i + 1], &vs[i + 2]);
        }
        break;
    case GL_TRIANGLE_FAN: for (i = 1; i + 1 < n; i++) draw_tri(r, &vs[0], &vs[i], &vs[i + 1]); break;
    case GL_LINES: for (i = 0; i + 1 < n; i += 2) draw_line(r, &vs[i], &vs[i + 1]); break;
    case GL_LINE_STRIP: for (i = 0; i + 1 < n; i++) draw_line(r, &vs[i], &vs[i + 1]); break;
    case GL_LINE_LOOP: for (i = 0; i < n; i++) draw_line(r, &vs[i], &vs[(i + 1) % n]); break;
    case GL_POINTS: for (i = 0; i < n; i++) draw_point(r, &vs[i]); break;
    }
}

extern int emu_frame;
extern void (*sgl_log)(const char *fmt, ...);
static int drawlog_frame = -2, drawlog_frame2 = -1;
void sgl_draw(sgl_ctx *c, GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices) {
    { const sgl_program *q = &c->prog[c->cur_prog]; if (q->ve && !q->ve->fn) return; }   /* published build: no shader code, only the host GPU draws */
    long f0 = c->frags; uint64_t cyc0 = sgl_cycles();
    sgl_program *p = &c->prog[c->cur_prog]; rstate r; vtx *vs; unsigned *idx; int i, n = count; sgl_tunit tunits[16];
    if (!c->cur_prog || !p->linked || count <= 0) return;
    memset(&r, 0, sizeof r);
    r.c = c; r.p = p; r.nfv = p->nvary;
    if (!sgl_get_target(c, &r.t)) return;
    r.has_depth = r.t.depth != NULL; r.has_stencil = r.t.stencil != NULL;
    {   /* blend fast path for ADD with factors ZERO / ONE / SRC_ALPHA / ONE_MINUS_SRC_ALPHA */
        GLenum f[4] = { c->bsrc_rgb, c->bdst_rgb, c->bsrc_a, c->bdst_a }; int q;
        r.bfast = c->beq_rgb == GL_FUNC_ADD && c->beq_a == GL_FUNC_ADD;
        for (q = 0; q < 4 && r.bfast; q++) switch (f[q]) {
            case GL_ZERO: r.bk[2 * q] = 0; r.bk[2 * q + 1] = 0; break;
            case GL_ONE: r.bk[2 * q] = 1; r.bk[2 * q + 1] = 0; break;
            case GL_SRC_ALPHA: r.bk[2 * q] = 0; r.bk[2 * q + 1] = 1; break;
            case GL_ONE_MINUS_SRC_ALPHA: r.bk[2 * q] = 1; r.bk[2 * q + 1] = -1; break;
            default: r.bfast = 0;
        }
    }
    if (c->blend && c->beq_rgb == GL_FUNC_ADD && c->beq_a == GL_FUNC_ADD && c->bdst_rgb == GL_ONE_MINUS_SRC_ALPHA &&
        (c->bdst_a == GL_ONE_MINUS_SRC_ALPHA || c->bdst_a == GL_ONE))
        r.skip0 = (c->bsrc_rgb == GL_SRC_ALPHA || c->bsrc_rgb == GL_ZERO) ? 2 : c->bsrc_rgb == GL_ONE ? 1 : 0;
    r.sx.tex = sgl_sample; r.sx.texcube = sgl_sample_cube; r.sx.gl = c;
    {   /* bound 2D textures for the inline sampler (sgl_tex2d) */
        int u;
        for (u = 0; u < SGL_MAX_UNITS && u < 16; u++) {
            GLuint id = c->unit2d[u]; const sgl_texture *tx = id && id < SGL_MAX_OBJ ? &c->tex[id] : NULL;
            if (tx && tx->img.px && tx->img.w > 0 && tx->img.h > 0) {
                tunits[u].px = tx->img.px; tunits[u].w = tx->img.w; tunits[u].h = tx->img.h;
                tunits[u].fw = (float)tx->img.w; tunits[u].fh = (float)tx->img.h;
                tunits[u].wraps = tx->wraps; tunits[u].wrapt = tx->wrapt; tunits[u].linear = tx->mag != GL_NEAREST;
            } else tunits[u].px = NULL;
        }
        r.sx.tu = tunits;
    }
    idx = malloc(sizeof(unsigned) * n); vs = malloc(sizeof(vtx) * n);
    if (!idx || !vs) { free(idx); free(vs); return; }
    for (i = 0; i < n; i++) {
        if (!indices && !itype) idx[i] = first + i;
        else {
            const uint8_t *ip = c->elem_buf ? c->buf[c->elem_buf].data + (size_t)indices : (const uint8_t *)indices;
            if (itype == GL_UNSIGNED_BYTE) idx[i] = ip[i];
            else if (itype == GL_UNSIGNED_SHORT) { uint16_t v; memcpy(&v, ip + 2 * i, 2); idx[i] = v; }
            else { uint32_t v; memcpy(&v, ip + 4 * i, 4); idx[i] = v; }
        }
    }
    /* shade vertices (cache consecutive duplicates of the same index cheaply) */
    for (i = 0; i < n; i++) {
        int j, done = 0;
        for (j = i - 1; j >= 0 && j >= i - 8; j--) if (idx[j] == idx[i]) { vs[i] = vs[j]; done = 1; break; }
        if (!done) shade_vertex(c, p, idx[i], &vs[i], &r.sx);
    }
    c->draws++;
    if (c->cur_fb) { if (r.t.color) r.t.color->ver = ++sgl_epoch; }
    else if (cache_on(c)) {   /* window draw: signature for the prefix cache */
        uint32_t h = hmix(0x9e3779b9u, mode), u; int vl = p->ve->vlen < SGL_MAX_VARY ? p->ve->vlen : SGL_MAX_VARY;
        h = hmix(h, n); h = hmix(h, c->cur_prog); h = hmix(h, p->ve->hash); h = hmix(h, p->fe->hash);
        if (p->fu) for (u = 0; u < (uint32_t)p->fe->ulen; u++) if (p->fe->umask[u]) h = hwords(h, &p->fu[u], 4);
        if (p->vu) for (u = 0; u < (uint32_t)p->ve->ulen; u++) if (p->ve->umask[u]) h = hwords(h, &p->vu[u], 4);
        for (i = 0; i < n; i++) { h = hwords(h, &vs[i].pos, 16); h = hwords(h, vs[i].v, 16 * vl); h = hwords(h, &vs[i].psize, 4); }
        h = hstate(c, h);
        for (u = 0; u < SGL_MAX_UNITS; u++) {
            GLuint id = c->unit2d[u]; const sgl_texture *tx;
            if (!id || id >= SGL_MAX_OBJ || !(sampled_units(p) & (1u << u))) continue;
            tx = &c->tex[id];
            h = hmix(h, u); h = hmix(h, tex_content((sgl_image *)&tx->img)); h = hmix(h, tx->min); h = hmix(h, tx->mag);
            h = hmix(h, tx->wraps); h = hmix(h, tx->wrapt);
        }
        {   /* SGL_CACHE_DEBUG=F1,F2: log the signature parts of every window draw in those frames */
            static int df1 = -2, df2; if (df1 == -2) { const char *e = getenv("SGL_CACHE_DEBUG"), *k = e ? strchr(e, ',') : NULL; df1 = e ? atoi(e) : -1; df2 = k ? atoi(k + 1) : -1; }
            if (sgl_log && (emu_frame + 1 == df1 || emu_frame + 1 == df2)) {
                uint32_t hu = p->fu ? hwords(0, p->fu, sizeof(float) * p->fe->ulen) : 0, hv = p->vu ? hwords(0, p->vu, sizeof(float) * p->ve->ulen) : 0, hx = 0;
                int q;
                for (q = 0; q < n; q++) { hx = hwords(hx, &vs[q].pos, 16); hx = hwords(hx, vs[q].v, 16 * vl); }
                sgl_log("cache dbg ev %d prog %u fu %08x vu %08x verts %08x state %08x all %08x", K.cur_n, c->cur_prog, hu, hv, hx, hstate(c, 0), h);
                if (p->fu) for (q = 0; q < p->fe->ulen && q < 24; q++) sgl_log("   fu[%d] = %g", q, p->fu[q]);
                if (p->vu) for (q = 0; q < p->ve->ulen && q < 40; q++) sgl_log("   vu[%d] = %g", q, p->vu[q]);
            }
        }
        if (K.cur_n < SMAX) {   /* parts, for the mismatch report (SGL_CACHE_LOG) */
            uint32_t *q = K.ccomp[K.cur_n], hu = 0, hv = 0, hx = 0, ht = 0;
            if (p->fu) for (u = 0; u < (uint32_t)p->fe->ulen; u++) if (p->fe->umask[u]) hu = hwords(hu, &p->fu[u], 4);
            if (p->vu) for (u = 0; u < (uint32_t)p->ve->ulen; u++) if (p->ve->umask[u]) hv = hwords(hv, &p->vu[u], 4);
            for (i = 0; i < n; i++) { hx = hwords(hx, &vs[i].pos, 16); hx = hwords(hx, vs[i].v, 16 * vl); }
            for (u = 0; u < SGL_MAX_UNITS; u++) if (c->unit2d[u] && c->unit2d[u] < SGL_MAX_OBJ && (sampled_units(p) & (1u << u))) { ht = hmix(ht, tex_content(&c->tex[c->unit2d[u]].img)); }
            q[0] = c->cur_prog; q[1] = hu; q[2] = hv; q[3] = hx; q[4] = hstate(c, 0); q[5] = ht;
        }
        if (cache_event(c, h)) { free(idx); free(vs); sgl_cyc_draw += sgl_cycles() - cyc0; return; }
    }
    {   /* rasterize: on all render threads (row bands) unless the shader keeps global state */
        int nt = pool_threads(), k;
        if (nt > 1 && !p->fe->serial && !p->ve->serial) {
            static djob j;
            j.base = r; j.vs = vs; j.n = n; j.mode = mode;
            pool_run(&j);
            for (k = 0; k < nt; k++) { c->frags += j.frags[k]; c->tris += j.tris[k]; }
        } else {
            r.frags = r.tris = 0; r.band_n = 1;
            run_prims(&r, mode, vs, n);
            c->frags += r.frags; c->tris += r.tris;
        }
    }
    if (!c->cur_fb) cache_after(c);
    if (drawlog_frame == -2) { const char *e = getenv("SGL_DRAWLOG"), *k = e ? strchr(e, ',') : NULL; drawlog_frame = e ? atoi(e) : -1; drawlog_frame2 = k ? atoi(k + 1) : -1; }
    if (sgl_log && (emu_frame + 1 == drawlog_frame || emu_frame + 1 == drawlog_frame2)) {
        GLuint t0 = c->unit2d[0];
        sgl_log("draw %.2f ms prog %u vs %08x fs %08x mode 0x%x n %d vp %d,%d %dx%d fb %u tex0 %u(%dx%d) blend %d depth %d stencil %d sc %d:%d,%d %dx%d -> %ld frags",
                (sgl_cycles() - cyc0) * 1000.0 / sgl_cps(), c->cur_prog, p->ve->hash, p->fe->hash, mode, n, c->vx, c->vy, c->vw, c->vh, c->cur_fb,
                t0, t0 ? c->tex[t0].img.w : 0, t0 ? c->tex[t0].img.h : 0, c->blend, c->depth_test, c->stencil_test, c->scissor, c->sx, c->sy, c->sw, c->sh_, c->frags - f0);
        if (n <= 12) for (i = 0; i < n; i++) {
            float iw = vs[i].pos[3] ? 1.0f / vs[i].pos[3] : 0;
            sgl_log("   v%d idx %u clip %.3f %.3f %.3f %.3f -> win %.1f,%.1f  var0 %.4f %.4f %.4f %.4f", i, idx[i],
                    vs[i].pos[0], vs[i].pos[1], vs[i].pos[2], vs[i].pos[3],
                    c->vx + (vs[i].pos[0] * iw + 1) * 0.5f * c->vw, c->vy + (vs[i].pos[1] * iw + 1) * 0.5f * c->vh,
                    vs[i].v[0][0], vs[i].v[0][1], vs[i].v[0][2], vs[i].v[0][3]);
        }
    }
    free(idx); free(vs);
    sgl_cyc_draw += sgl_cycles() - cyc0;
}
