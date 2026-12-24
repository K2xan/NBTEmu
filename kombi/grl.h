/* Vector graphics.  In the car a MeP helper processor plus rasteriser draws lines and polygons for the library "GRL"; here the
 * library's entry points (found by name in the firmware's own symbol table) are carried out directly on the target surface.
 * Coordinates are 1/16 pixel, colours 0xRRGGBBAA. */
static struct { u32 addr; int w, h, fmt; u32 color; int lw, ps, caps, blend, ready; } vg = { .lw = 16, .ps = 16, .blend = 1 };
static u64 vg_calls[16];
/* blending off = the colour and its transparency replace what is there (a transparent colour cuts a hole), only the edge is mixed */
static void vg_put(int x, int y, int cov) {                                                        /* cov 0..256 */
    u8 *p = host((vg.addr & 0x1fffffff) + (u32)(y * vg.w + x) * (vg.fmt & 1 ? 4 : 2)); if (!p) return;
    int a = (int)(vg.color & 255) * cov >> 8, s[3] = { vg.color >> 24, vg.color >> 16 & 255, vg.color >> 8 & 255 }, i; if (!vg.blend) a = cov * 255 >> 8; if (!a) return;
    if (vg.fmt & 1) { u32 d; memcpy(&d, p, 4); int k[4] = { d >> 8 & 255, d >> 16 & 255, d >> 24, d & 255 }, o[3] = { s[2], s[1], s[0] };
        for (i = 0; i < 3; i++) k[i] = (o[i] * a + k[i] * (255 - a)) / 255; k[3] = (vg.blend ? a : (int)(vg.color & 255) * a / 255) + k[3] * (255 - a) / 255; d = k[3] | k[0] << 8 | k[1] << 16 | (u32)k[2] << 24; memcpy(p, &d, 4);
    } else { u16 d; memcpy(&d, p, 2); int r_ = (d >> 11) * 255 / 31, g = (d >> 5 & 63) * 255 / 63, b = (d & 31) * 255 / 31;
        r_ = (s[0] * a + r_ * (255 - a)) / 255; g = (s[1] * a + g * (255 - a)) / 255; b = (s[2] * a + b * (255 - a)) / 255; d = (r_ >> 3) << 11 | (g >> 2) << 5 | b >> 3; memcpy(p, &d, 2); }
}
/* even-odd fill, 4 sub-scanlines with exact horizontal coverage */
static void vg_poly(const float *px, const float *py, int n) {
    static int cov[4096]; float lo = 1e9, hi = -1e9; int i, j, y, s; if (!vg.addr || n < 3) return;
    for (i = 0; i < n; i++) { if (py[i] < lo) lo = py[i]; if (py[i] > hi) hi = py[i]; }
    int y0 = (int)floorf(lo), y1 = (int)ceilf(hi); if (y0 < 0) y0 = 0; if (y1 > vg.h) y1 = vg.h;
    for (y = y0; y < y1; y++) {
        int mn = vg.w, mx = -1;
        for (s = 0; s < 4; s++) {
            float X[64], sy = y + (s + 0.5f) / 4; int k = 0;
            for (i = 0, j = n - 1; i < n; j = i++) if ((py[i] <= sy) != (py[j] <= sy) && k < 64) X[k++] = px[i] + (sy - py[i]) * (px[j] - px[i]) / (py[j] - py[i]);
            for (i = 1; i < k; i++) { float t = X[i]; for (j = i; j && X[j - 1] > t; j--) X[j] = X[j - 1]; X[j] = t; }
            for (i = 0; i + 1 < k; i += 2) {
                float a = X[i] < 0 ? 0 : X[i], b = X[i + 1] > vg.w ? vg.w : X[i + 1]; if (b <= a) continue; int xa = (int)a, xb = (int)ceilf(b);
                for (j = xa; j < xb; j++) { float l = a > j ? a : j, r_ = b < j + 1 ? b : j + 1; cov[j] += (int)((r_ - l) * 64 + 0.5f); } if (xa < mn) mn = xa; if (xb - 1 > mx) mx = xb - 1;
            }
        }
        for (i = mn; i <= mx; i++) if (cov[i]) { vg_put(i, y, cov[i] > 256 ? 256 : cov[i]); cov[i] = 0; }
    }
}
static void vg_line(float x0, float y0, float x1, float y1, float w) {
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy); if (l == 0) return; float nx = -dy / l * w / 2, ny = dx / l * w / 2;
    float X[4] = { x0 + nx, x1 + nx, x1 - nx, x0 - nx }, Y[4] = { y0 + ny, y1 + ny, y1 - ny, y0 - ny }; vg_poly(X, Y, 4);
}
static void vg_point(float x, float y, float d) { float X[24], Y[24]; int i; for (i = 0; i < 24; i++) { X[i] = x + cosf(i * 0.2617994f) * d / 2; Y[i] = y + sinf(i * 0.2617994f) * d / 2; } vg_poly(X, Y, 24); }
enum { V_INIT = 1, V_ISINIT, V_SWITCH, V_POINT, V_LINE, V_FPOLY, V_COLOR, V_LWIDTH, V_PSIZE, V_ENDS, V_BLEND, V_NOP, V_COPY };
static const struct { const char *n; int id; } vg_names[] = { { "boGRL_InitVxWorks", V_INIT }, { "boGRL_isInitialized", V_ISINIT }, { "boGRL_SwitchBuffers", V_SWITCH }, { "vGRL_AddPoint", V_POINT },
    { "vGRL_AddLine", V_LINE }, { "vGRL_AddFilledImagePolygon", V_FPOLY }, { "vGRL_AddFilledPolygon", V_FPOLY }, { "vGRL_SetColor", V_COLOR }, { "vGRL_SetLineWidth", V_LWIDTH }, { "vGRL_SetPointSize", V_PSIZE },
    { "vGRL_SetLineEndStyle", V_ENDS }, { "vGRL_SetAlphaBlendEnable", V_BLEND }, { "vGRL_SetPointAA", V_NOP }, { "vGRL_SetLineAA", V_NOP }, { "vGRL_SetPolygonAA", V_NOP }, { "vGRL_SetPolyBlurEnable", V_NOP },
    { "vGRL_Flush", V_NOP }, { "vGRL_Finish", V_NOP }, { "eGRL_GetCurrentError", V_NOP }, { "vGRL_ClearCurrentError", V_NOP }, { 0, 0 } };
static struct { u32 a; int id; } vg_hook[32]; static int nhook;
static u32 gw(u32 a) { u32 v = 0; u8 *h = host(a & 0x1fffffff); if (h) memcpy(&v, h, 4); return v; }
/* returns 1 when the call was carried out here */
static int vg_call(u32 at) {
    int i, id = 0, n; u32 a0 = (u32)r[4], a1 = (u32)r[5]; float X[500], Y[500]; for (i = 0; i < nhook; i++) if (vg_hook[i].a == at) id = vg_hook[i].id; if (!id) return 0;
    r[2] = 1; vg_calls[id]++;
    if (opt_g && id != V_NOP) fprintf(stderr, "[%llu] VG %d %x %x %x %x\n", (unsigned long long)icount, id, a0, a1, (u32)r[6], (u32)r[7]);
    switch (id) {
    case V_INIT: vg.ready = 1; r[2] = (u64)(s64)(s32)(a0 + 0x1000); break;
    case V_ISINIT: r[2] = vg.ready; break;
    case V_SWITCH: vg.addr = gw(a0); vg.w = gw(a0 + 4) & 0xffff; vg.h = gw(a0 + 4) >> 16; vg.fmt = gw(a0 + 8) & 255; { static int k; if (k++ < 4) fprintf(stderr, "[%llu] VG surface %08x %dx%d format %d\n", (unsigned long long)icount, vg.addr, vg.w, vg.h, vg.fmt); } break;
    case V_COLOR: vg.color = a0; break; case V_LWIDTH: vg.lw = a0 & 255; break; case V_PSIZE: vg.ps = a0 & 255; break; case V_ENDS: vg.caps = a0; break; case V_BLEND: vg.blend = a0 & 1; break;
    case V_POINT: vg_point((s32)a0 / 16.f, (s32)a1 / 16.f, vg.ps); break;
    case V_LINE: vg_line((s32)a0 / 16.f, (s32)a1 / 16.f, (s32)r[6] / 16.f, (s32)r[7] / 16.f, vg.lw); break;
    case V_FPOLY: n = a1 > 500 ? 500 : a1; for (i = 0; i < n; i++) { X[i] = (s32)gw(a0 + 8 * i) / 16.f; Y[i] = (s32)gw(a0 + 8 * i + 4) / 16.f; } if (opt_g) { fprintf(stderr, " pts"); for (i = 0; i < n; i++) fprintf(stderr, " %.1f,%.1f", X[i], Y[i]); fprintf(stderr, " on %08x\n", vg.addr); } vg_poly(X, Y, n); break;
    default: r[2] = 0; }
    pc = (u32)r[31]; npc = pc + 4; inslot = 0; return 1;
}
static void vg_init(void) { int i; for (i = 0; vg_names[i].n; i++) { u32 a = symaddr(vg_names[i].n); if (a - 0x80000000u < RAMSZ) { vg_hook[nhook].a = a; vg_hook[nhook++].id = vg_names[i].id; bpmap[(a & 0x1fffffff) >> 5] |= 1 << ((a >> 2) & 7); } } }
