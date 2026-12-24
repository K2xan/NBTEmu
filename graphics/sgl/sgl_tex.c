/* sgl_tex.c - images, texture upload and sampling, shader lookup */
#include <stdlib.h>
#include <string.h>
#include "sgl.h"
#include <emmintrin.h>

unsigned sgl_fnv(const void *p, int n) {
    const unsigned char *b = p; unsigned h = 2166136261u;
    while (n--) { h ^= *b++; h *= 16777619u; }
    return h;
}

/* The shader table.  Two ways to get it:
 *  - SGL_TABLE_FILE (published builds): from /boot/bin/emu-shaders.tbl, made on the user's PC from their own firmware by
 *    tools/emu/shadertable.py.  It only has names, types and offsets, enough for rendering on the host GPU (sgl_remote.c).
 *  - otherwise compiled in: sgl_shaders.c, translated from the firmware's shaders for the software renderer.  Never publish that. */
#ifdef SGL_TABLE_FILE
#include <fcntl.h>
#include <unistd.h>
static sgl_shader_entry *tab; static int ntab;
static const sgl_sym *syms(const unsigned char **q, const unsigned char *e) {
    int i, n; sgl_sym *s; const unsigned char *p = *q;
    if (e - p < 2) return NULL;
    n = p[0] | p[1] << 8; p += 2;
    s = calloc(n + 1, sizeof *s); if (!s) return NULL;
    for (i = 0; i < n; i++) {               /* u8 type, u8 count, u16 offset, name\0 */
        if (e - p < 6) return NULL;
        s[i].type = p[0]; s[i].count = p[1]; s[i].off = p[2] | p[3] << 8; s[i].name = (const char *)p + 4;
        p = memchr(p + 4, 0, e - p - 4); if (!p) return NULL;
        p++;
    }
    *q = p; return s;
}
static void load_table(void) {
    static unsigned char *d; int fd = open("/boot/bin/emu-shaders.tbl", O_RDONLY), n, size, i, r; const unsigned char *p, *e; uint32_t w[5];
    if (fd < 0) { sgl_log("sgl: /boot/bin/emu-shaders.tbl is missing"); return; }
    size = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET); d = malloc(size > 0 ? size : 1);
    for (n = 0; d && n < size && (r = read(fd, d + n, size - n)) > 0; n += r) ;
    close(fd);
    if (!d || n < 8 || memcmp(d, "SGT1", 4)) { sgl_log("sgl: bad shader table"); return; }
    memcpy(w, d + 4, 4); p = d + 8; e = d + n; n = w[0];
    tab = calloc(n + 1, sizeof *tab); if (!tab) return;
    for (i = 0; i < n; i++) {               /* u32 hash, len, kind | fragcoord << 8, ulen, vlen; attributes, uniforms, varyings */
        sgl_shader_entry *t = &tab[ntab];
        if (e - p < 20) break;
        memcpy(w, p, 20); p += 20;
        t->hash = w[0]; t->len = w[1]; t->kind = w[2] & 0xff; t->fragcoord = w[2] >> 8; t->ulen = w[3]; t->vlen = w[4];
        if (!(t->attrs = syms(&p, e)) || !(t->unis = syms(&p, e)) || !(t->vars = syms(&p, e))) { sgl_log("sgl: shader table is cut off"); break; }
        ntab++;
    }
    sgl_log("sgl: %d shaders in the table", ntab);
}
const sgl_shader_entry *sgl_find_shader(unsigned hash, int len) {
    static int loaded; int i;
    if (!loaded) { loaded = 1; load_table(); }
    for (i = 0; i < ntab; i++) if (tab[i].hash == hash && tab[i].len == len) return &tab[i];
    return NULL;
}
#else
const sgl_shader_entry *sgl_find_shader(unsigned hash, int len) {
    int i;
    for (i = 0; i < sgl_shader_count; i++)
        if (sgl_shader_table[i].hash == hash && sgl_shader_table[i].len == len) return &sgl_shader_table[i];
    return NULL;
}
#endif

void sgl_image_alloc(sgl_image *im, int w, int h, GLenum ifmt) {
    free(im->px); free(im->depth); free(im->stencil);
    memset(im, 0, sizeof *im);
    im->w = w; im->h = h; im->ifmt = ifmt; im->ver = ++sgl_epoch;
    if (w <= 0 || h <= 0) return;
    if (ifmt == GL_DEPTH_COMPONENT16 || ifmt == GL_DEPTH_COMPONENT || ifmt == GL_DEPTH_COMPONENT24_OES || ifmt == GL_DEPTH24_STENCIL8_OES) {
        im->depth = calloc((size_t)w * h, sizeof(float));
        if (ifmt == GL_DEPTH24_STENCIL8_OES) im->stencil = calloc((size_t)w * h, 1);
    } else if (ifmt == GL_STENCIL_INDEX8) {
        im->stencil = calloc((size_t)w * h, 1);
    } else {
        im->px = calloc((size_t)w * h, 4);
    }
}

static int bpp(GLenum fmt, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) return 2;
    switch (fmt) {
    case GL_RGBA: case GL_BGRA_EXT: return 4;
    case GL_RGB: return 3;
    case GL_LUMINANCE_ALPHA: return 2;
    default: return 1;
    }
}

static uint32_t pack(unsigned r, unsigned g, unsigned b, unsigned a) { return r | g << 8 | b << 16 | (uint32_t)a << 24; }

static uint32_t convert(const uint8_t *s, GLenum fmt, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5) {
        unsigned v = s[0] | s[1] << 8;
        return pack(((v >> 11) & 31) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31, 255);
    }
    if (type == GL_UNSIGNED_SHORT_4_4_4_4) {
        unsigned v = s[0] | s[1] << 8;
        return pack(((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
    }
    if (type == GL_UNSIGNED_SHORT_5_5_5_1) {
        unsigned v = s[0] | s[1] << 8;
        return pack(((v >> 11) & 31) * 255 / 31, ((v >> 6) & 31) * 255 / 31, ((v >> 1) & 31) * 255 / 31, (v & 1) * 255);
    }
    switch (fmt) {
    case GL_RGBA: return pack(s[0], s[1], s[2], s[3]);
    case GL_BGRA_EXT: return pack(s[2], s[1], s[0], s[3]);
    case GL_RGB: return pack(s[0], s[1], s[2], 255);
    case GL_LUMINANCE_ALPHA: return pack(s[0], s[0], s[0], s[1]);
    case GL_LUMINANCE: return pack(s[0], s[0], s[0], 255);
    case GL_ALPHA: return pack(0, 0, 0, s[0]);
    default: return pack(s[0], s[0], s[0], 255);
    }
}

void sgl_image_upload(sgl_image *im, int x, int y, int w, int h, GLenum fmt, GLenum type, const void *data, int align) {
    int bp = bpp(fmt, type), row, i;
    size_t stride = (size_t)w * bp;
    if (!im->px || !data) return;
    im->ver = ++sgl_epoch;
    if (align > 1) stride = (stride + align - 1) / align * align;
    for (row = 0; row < h; row++) {
        int ty = y + row;
        const uint8_t *s = (const uint8_t *)data + stride * row;
        uint32_t *d;
        if (ty < 0 || ty >= im->h) continue;
        d = im->px + (size_t)ty * im->w;
        for (i = 0; i < w; i++) {
            int tx = x + i;
            if (tx >= 0 && tx < im->w) d[tx] = convert(s + (size_t)i * bp, fmt, type);
        }
    }
}

static inline int wrap(int i, int n, GLenum mode) {
    if (n <= 1) return 0;
    if (mode == GL_REPEAT) {
        if (!(n & (n - 1))) return i & (n - 1);                 /* power of two */
        if (i >= n && i < 2 * n) return i - n;                  /* one period off: no division */
        if (i < 0 && i >= -n) return i + n;
        i %= n; return i < 0 ? i + n : i;
    }
    if (mode == GL_MIRRORED_REPEAT) {
        int p = 2 * n; i %= p; if (i < 0) i += p;
        return i < n ? i : p - 1 - i;
    }
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

static inline sgl_v4 unpack(uint32_t p) {           /* RGBA8 -> 4 floats in [0,1], SSE2 */
    __m128i v = _mm_cvtsi32_si128((int)p), z = _mm_setzero_si128();
    __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(v, z), z)), _mm_set1_ps(1.0f / 255.0f));
    sgl_v4 r; memcpy(&r, &f, 16); return r;
}

/* packed RGBA8 lerp, f = 0..256: (a*(256-f) + b*f) >> 8 per channel, two channels at a time */
static inline uint32_t plerp(uint32_t a, uint32_t b, unsigned f) {
    unsigned g = 256 - f;
    uint32_t rb = (((a & 0x00ff00ffu) * g + (b & 0x00ff00ffu) * f) >> 8) & 0x00ff00ffu;
    uint32_t ag = ((((a >> 8) & 0x00ff00ffu) * g + ((b >> 8) & 0x00ff00ffu) * f) >> 8) & 0x00ff00ffu;
    return rb | ag << 8;
}

static sgl_v4 fetch(const sgl_texture *t, float s, float tt) {
    const sgl_image *im = &t->img;
    int w = im->w, h = im->h;
    if (t->mag == GL_NEAREST) {
        float fx = s * w, fy = tt * h;
        int x = (int)floorf(fx), y = (int)floorf(fy);
        if ((unsigned)x >= (unsigned)w) x = wrap(x, w, t->wraps);
        if ((unsigned)y >= (unsigned)h) y = wrap(y, h, t->wrapt);
        return unpack(im->px[(size_t)y * w + x]);
    } else {
        /* bilinear in 8-bit fixed point: weights in 1/256, texels blended packed, converted to float once */
        float fx = s * w - 0.5f, fy = tt * h - 0.5f;
        float x0f = floorf(fx), y0f = floorf(fy);
        unsigned ax = (unsigned)((fx - x0f) * 256.0f + 0.5f), ay = (unsigned)((fy - y0f) * 256.0f + 0.5f);
        int x0 = (int)x0f, y0 = (int)y0f, x1 = x0 + 1, y1 = y0 + 1;
        if ((unsigned)x0 >= (unsigned)(w - 1) || (unsigned)y0 >= (unsigned)(h - 1)) {    /* rare: an edge is involved */
            x0 = wrap(x0, w, t->wraps); x1 = wrap(x1, w, t->wraps);
            y0 = wrap(y0, h, t->wrapt); y1 = wrap(y1, h, t->wrapt);
        }
        {
            const uint32_t *r0 = im->px + (size_t)y0 * w, *r1 = im->px + (size_t)y1 * w;
            uint32_t top = ax ? plerp(r0[x0], r0[x1], ax) : r0[x0];
            uint32_t bot = ax ? plerp(r1[x0], r1[x1], ax) : r1[x0];
            return unpack(ay ? plerp(top, bot, ay) : top);
        }
    }
}

sgl_v4 sgl_sample(const sgl_sctx *x, int unit, sgl_v4 coord, float bias) {
    sgl_ctx *c = x->gl; const sgl_texture *t;
    (void)bias;
    if (unit < 0 || unit >= SGL_MAX_UNITS) return (sgl_v4){0, 0, 0, 1};
    t = &c->tex[c->unit2d[unit]];
    if (!c->unit2d[unit] || !t->img.px) return (sgl_v4){0, 0, 0, 1};
    return fetch(t, coord[0], coord[1]);
}

sgl_v4 sgl_sample_cube(const sgl_sctx *x, int unit, sgl_v4 dir) {
    (void)x; (void)unit; (void)dir;
    return (sgl_v4){0, 0, 0, 1};       /* cube maps are not used by the HMI */
}
