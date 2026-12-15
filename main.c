cd /mnt/user-data/outputs/gorilla_psp && sed -i 's/^LIBS = .*/LIBS = -lpspgu -lpspge -lpspdisplay -lpspctrl -lpspaudio -lm/' Makefile && cat > main.c << 'EOF'
/* ============================================================================
 * GORILLA PULL - versao PSP (homebrew, PSPSDK)
 * Port fiel do jogo HTML: Gilla / Gorilla Tag, Estatico / Ragdoll Fixo,
 * Puxar / Choque, chapeus, gravidade, forca, curar, som, cheese pull.
 * Compilar: make  ->  EBOOT.PBP
 * ==========================================================================*/
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>
#include <pspaudio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

PSP_MODULE_INFO("GorillaPull", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_W 512
#define SCR_W 480
#define SCR_H 272
#define PI 3.14159265f
#define TAU 6.2831853f
#define RGBA(r,g,b,a) ((((unsigned)(a))<<24)|(((unsigned)(b))<<16)|(((unsigned)(g))<<8)|((unsigned)(r)))
#define RGB(r,g,b) RGBA(r,g,b,255)
#define HEX(h) RGB((((h)>>16)&255),(((h)>>8)&255),((h)&255))
#define HEXA(h,a) RGBA((((h)>>16)&255),(((h)>>8)&255),((h)&255),(a))

typedef unsigned int u32;
static u32 __attribute__((aligned(16))) dlist[524288];

typedef struct { u32 c; float x, y, z; } V;
#define VFMT (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)

/* ------------------------------------------------------------------ globais */
static float width = SCR_W, height = SCR_H, floorY = SCR_H - 28;
static int gravityT = 10, strengthT = 10;        /* decimos: 0..20 / 5..20 */
static float gravityMul = 1.0f, strengthMul = 1.0f;
static int charMode = 0;      /* 0 gilla, 1 gtag */
static int gtagColor = 0;     /* 0..4 */
static int poseMode = 0;      /* 0 estatico, 1 ragdoll */
static int activeTool = 0;    /* 0 puxar, 1 choque */
static int activeHat = 0;     /* 0 none 1 party 2 tophat 3 banana */
static double tms = 0;        /* tempo em ms */

static float frand(void) { return (rand() & 0x7fff) / 32768.0f; }
static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

typedef struct { u32 furMain, furLight, furDark, hand, outline; } Pal;
static const Pal PALS[5] = {
    {HEX(0x232328), HEX(0x34343d), HEX(0x141418), HEX(0x18181c), HEX(0x09090b)},
    {HEX(0x7e22ce), HEX(0x9333ea), HEX(0x581c87), HEX(0x6b21a8), HEX(0x2e1065)},
    {HEX(0x0284c7), HEX(0x0ea5e9), HEX(0x0369a1), HEX(0x075985), HEX(0x082f49)},
    {HEX(0xea580c), HEX(0xf97316), HEX(0xc2410c), HEX(0x9a3412), HEX(0x431407)},
    {HEX(0x65a30d), HEX(0x84cc16), HEX(0x4d7c0f), HEX(0x3f6212), HEX(0x1a2e05)}
};

/* ================================================================== SOM ====
 * Sintetizador procedural (equivalente ao Web Audio do HTML) */
typedef struct {
    volatile int active; int wave; float f0, f1, vol, dur, t; double phase; int delay; float lp;
} Voice;
#define NV 16
static Voice voices[NV];
static volatile int muted = 0;
static volatile int running = 1;

static void snd_add(int wave, float f0, float f1, float vol, float dur, float delay) {
    if (muted) return;
    for (int i = 0; i < NV; i++) if (!voices[i].active) {
        Voice *v = &voices[i];
        v->wave = wave; v->f0 = f0; v->f1 = f1; v->vol = vol; v->dur = dur;
        v->t = 0; v->phase = 0; v->delay = (int)(delay * 44100.0f); v->lp = 0;
        v->active = 1;
        return;
    }
}
static double lastStretch = 0, lastThud = 0;
static void snd_stretch(float tension) {
    if (tms - lastStretch < 115) return; lastStretch = tms;
    float base = 110 + (tension < 1.5f ? tension : 1.5f) * 185;
    snd_add(1, base, base * 1.25f, 0.038f, 0.09f, 0);
}
static void snd_tear(void)  { snd_add(3, 430, 140, 0.26f, 0.22f, 0); }
static void snd_snap(void)  { snd_add(0, 520, 95, 0.22f, 0.14f, 0); }
static void snd_blast(void) { snd_add(2, 160, 32, 0.25f, 0.28f, 0); }
static void snd_heal(void) {
    float fr[3] = {330, 440, 660};
    for (int i = 0; i < 3; i++) snd_add(0, fr[i], fr[i], 0.11f, 0.18f, i * 0.05f);
}
static void snd_thud(float speed) {
    if (tms - lastThud < 90) return; lastThud = tms;
    float vol = speed * 0.022f; if (vol > 0.22f) vol = 0.22f;
    snd_add(0, 110, 38, vol, 0.12f, 0);
}

static int audio_thread(SceSize args, void *argp) {
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, 1024, PSP_AUDIO_FORMAT_STEREO);
    if (ch < 0) return 0;
    static short __attribute__((aligned(64))) buf[1024 * 2];
    static float mix[1024];
    while (running) {
        memset(mix, 0, sizeof(mix));
        for (int vi = 0; vi < NV; vi++) {
            Voice *v = &voices[vi];
            if (!v->active) continue;
            for (int base = 0; base < 1024; base += 64) {
                if (v->delay >= 64) { v->delay -= 64; continue; }
                float u = v->t / v->dur;
                if (u >= 1.0f) { v->active = 0; break; }
                float f = v->f0 * powf(v->f1 / v->f0, u);
                float env = v->vol * powf(0.001f / v->vol, u);
                int start = 0; if (v->delay > 0) { start = v->delay; v->delay = 0; }
                float a = TAU * f / 44100.0f; if (a > 1) a = 1;
                for (int i = start; i < 64; i++) {
                    float s;
                    float ph = (float)v->phase;
                    if (v->wave == 0) s = sinf(TAU * ph);
                    else if (v->wave == 1) s = 4 * fabsf(ph - 0.5f) - 1;
                    else if (v->wave == 2) s = 2 * ph - 1;
                    else { float n = (rand() & 0xffff) / 32768.0f - 1.0f; v->lp += a * (n - v->lp); s = v->lp * 3; }
                    v->phase += f / 44100.0; if (v->phase >= 1.0) v->phase -= 1.0;
                    mix[base + i] += s * env;
                    v->t += 1.0f / 44100.0f;
                }
            }
        }
        for (int i = 0; i < 1024; i++) {
            float o = mix[i] * 2.0f; if (o > 1) o = 1; if (o < -1) o = -1;
            short sv = (short)(o * 30000);
            buf[2 * i] = sv; buf[2 * i + 1] = sv;
        }
        sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, buf);
    }
    sceAudioChRelease(ch);
    return 0;
}

/* ============================================================ MINI CANVAS ==
 * API parecida com Canvas 2D (path, fill, stroke, translate, rotate) */
typedef struct { float a, b, c, d, e, f; } Mat;
static Mat M = {1, 0, 0, 1, 0, 0};
static Mat mstack[8]; static int msp = 0;
static void c_reset(void) { M = (Mat){1, 0, 0, 1, 0, 0}; msp = 0; }
static void c_save(void) { if (msp < 8) mstack[msp++] = M; }
static void c_restore(void) { if (msp > 0) M = mstack[--msp]; }
static void c_translate(float x, float y) { M.e += M.a * x + M.c * y; M.f += M.b * x + M.d * y; }
static void c_rotate(float t) {
    float c = cosf(t), s = sinf(t);
    float a = M.a * c + M.c * s, b = M.b * c + M.d * s;
    float cc = -M.a * s + M.c * c, d = -M.b * s + M.d * c;
    M.a = a; M.b = b; M.c = cc; M.d = d;
}
static float msc(void) { return sqrtf(M.a * M.a + M.b * M.b); }

#define MAXP 320
typedef struct { float x, y, ly; } PT;
static PT path[MAXP]; static int np = 0; static int p_closed = 0;
static float lx0 = 0, ly0 = 0;

static void p_begin(void) { np = 0; p_closed = 0; }
static void p_add(float x, float y) {
    float dx = M.a * x + M.c * y + M.e, dy = M.b * x + M.d * y + M.f;
    lx0 = x; ly0 = y;
    if (np > 0 && fabsf(path[np - 1].x - dx) < 0.05f && fabsf(path[np - 1].y - dy) < 0.05f) return;
    if (np < MAXP) { path[np].x = dx; path[np].y = dy; path[np].ly = y; np++; }
}
#define p_move p_add
#define p_line p_add
static void p_close(void) {
    if (np > 2 && fabsf(path[np - 1].x - path[0].x) < 0.05f && fabsf(path[np - 1].y - path[0].y) < 0.05f) np--;
    p_closed = 1;
}
static void p_arc(float cx, float cy, float r, float a0, float a1) {
    float da = a1 - a0;
    int n = (int)(fabsf(da) * r * msc() / 4.5f) + 3; if (n > 48) n = 48;
    for (int i = 0; i <= n; i++) { float a = a0 + da * i / n; p_add(cx + cosf(a) * r, cy + sinf(a) * r); }
}
static void p_ellipse(float cx, float cy, float rx, float ry, float rot, float a0, float a1) {
    float cr = cosf(rot), sr = sinf(rot), da = a1 - a0, rm = rx > ry ? rx : ry;
    int n = (int)(fabsf(da) * rm * msc() / 4.5f) + 4; if (n > 48) n = 48;
    for (int i = 0; i <= n; i++) {
        float a = a0 + da * i / n, ex = cosf(a) * rx, ey = sinf(a) * ry;
        p_add(cx + ex * cr - ey * sr, cy + ex * sr + ey * cr);
    }
}
static void p_quad(float cx, float cy, float x, float y) {
    float x0 = lx0, y0 = ly0;
    for (int i = 1; i <= 8; i++) {
        float t = i / 8.0f, it = 1 - t;
        p_add(it * it * x0 + 2 * it * t * cx + t * t * x, it * it * y0 + 2 * it * t * cy + t * t * y);
    }
}
static void p_rect(float x, float y, float w, float h) {
    p_add(x, y); p_add(x + w, y); p_add(x + w, y + h); p_add(x, y + h); p_close();
}
static void p_roundrect(float x, float y, float w, float h, float r) {
    float m = (w < h ? w : h) * 0.5f; if (r > m) r = m;
    p_add(x + r, y); p_add(x + w - r, y);
    p_arc(x + w - r, y + r, r, -PI / 2, 0); p_add(x + w, y + h - r);
    p_arc(x + w - r, y + h - r, r, 0, PI / 2); p_add(x + r, y + h);
    p_arc(x + r, y + h - r, r, PI / 2, PI); p_add(x, y + r);
    p_arc(x + r, y + r, r, PI, PI * 1.5f);
    p_close();
}

static u32 lerp_col(u32 a, u32 b, float t) {
    int ar = a & 255, ag = (a >> 8) & 255, ab = (a >> 16) & 255, aa = (a >> 24) & 255;
    int br = b & 255, bg = (b >> 8) & 255, bb = (b >> 16) & 255, ba = (b >> 24) & 255;
    return RGBA((int)(ar + (br - ar) * t), (int)(ag + (bg - ag) * t), (int)(ab + (bb - ab) * t), (int)(aa + (ba - aa) * t));
}
static void centroid(float *cx, float *cy) {
    float sx = 0, sy = 0;
    for (int i = 0; i < np; i++) { sx += path[i].x; sy += path[i].y; }
    *cx = sx / np; *cy = sy / np;
}
static void fill(u32 col) {
    if (np < 3) return;
    float cx, cy; centroid(&cx, &cy);
    V *v = (V *)sceGuGetMemory((np + 2) * sizeof(V));
    v[0] = (V){col, cx, cy, 0};
    for (int i = 0; i < np; i++) v[i + 1] = (V){col, path[i].x, path[i].y, 0};
    v[np + 1] = v[1];
    sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, np + 2, 0, v);
}
static void fill_rad(u32 cc, u32 ce) {
    if (np < 3) return;
    float cx, cy; centroid(&cx, &cy);
    V *v = (V *)sceGuGetMemory((np + 2) * sizeof(V));
    v[0] = (V){cc, cx, cy, 0};
    for (int i = 0; i < np; i++) v[i + 1] = (V){ce, path[i].x, path[i].y, 0};
    v[np + 1] = v[1];
    sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, np + 2, 0, v);
}
static void fill_lin(u32 c0, u32 c1, u32 c2) {
    if (np < 3) return;
    float mn = 1e9f, mx = -1e9f;
    for (int i = 0; i < np; i++) { if (path[i].ly < mn) mn = path[i].ly; if (path[i].ly > mx) mx = path[i].ly; }
    float rg = mx - mn; if (rg < 0.001f) rg = 1;
    float cx, cy; centroid(&cx, &cy);
    V *v = (V *)sceGuGetMemory((np + 2) * sizeof(V));
    v[0] = (V){c1, cx, cy, 0};
    for (int i = 0; i < np; i++) {
        float t = (path[i].ly - mn) / rg;
        u32 c = t < 0.5f ? lerp_col(c0, c1, t * 2) : lerp_col(c1, c2, (t - 0.5f) * 2);
        v[i + 1] = (V){c, path[i].x, path[i].y, 0};
    }
    v[np + 1] = v[1];
    sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, np + 2, 0, v);
}
static void dirn(int i, int j, float *dx, float *dy) {
    float x = path[j].x - path[i].x, y = path[j].y - path[i].y, l = sqrtf(x * x + y * y) + 1e-6f;
    *dx = x / l; *dy = y / l;
}
static void stroke(u32 col, float w) {
    int n = np; if (n < 2) return;
    int closed = p_closed && n > 2;
    V *v = (V *)sceGuGetMemory(2 * (n + 1) * sizeof(V)); int k = 0;
    for (int i = 0; i < n; i++) {
        float d1x, d1y, d2x, d2y;
        if (closed) { dirn((i + n - 1) % n, i, &d1x, &d1y); dirn(i, (i + 1) % n, &d2x, &d2y); }
        else if (i == 0) { dirn(i, i + 1, &d2x, &d2y); d1x = d2x; d1y = d2y; }
        else if (i == n - 1) { dirn(i - 1, i, &d1x, &d1y); d2x = d1x; d2y = d1y; }
        else { dirn(i - 1, i, &d1x, &d1y); dirn(i, i + 1, &d2x, &d2y); }
        float nx = -(d1y + d2y), ny = d1x + d2x, nl = sqrtf(nx * nx + ny * ny);
        float p2x = -d2y, p2y = d2x;
        if (nl < 1e-3f) { nx = p2x; ny = p2y; } else { nx /= nl; ny /= nl; }
        float dot = nx * p2x + ny * p2y; if (dot < 0.45f) dot = 0.45f;
        float off = w * 0.5f / dot;
        float px = path[i].x, py = path[i].y;
        if (!closed) {
            if (i == 0) { px -= d2x * w * 0.5f; py -= d2y * w * 0.5f; }
            if (i == n - 1) { px += d1x * w * 0.5f; py += d1y * w * 0.5f; }
        }
        v[k++] = (V){col, px + nx * off, py + ny * off, 0};
        v[k++] = (V){col, px - nx * off, py - ny * off, 0};
    }
    if (closed) { v[k] = v[0]; v[k + 1] = v[1]; k += 2; }
    sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, k, 0, v);
}

/* atalhos */
static void circ(float x, float y, float r, u32 fc, u32 sc, float lw) {
    p_begin(); p_arc(x, y, r, 0, TAU); p_close();
    if (fc) fill(fc);
    if (lw > 0) stroke(sc, lw);
}
static void rect_fill(float x, float y, float w, float h, u32 c) { p_begin(); p_rect(x, y, w, h); fill(c); }
static void rect_stroke(float x, float y, float w, float h, u32 c, float lw) { p_begin(); p_rect(x, y, w, h); stroke(c, lw); }
static void line_w(float x1, float y1, float x2, float y2, float w, u32 c) { p_begin(); p_move(x1, y1); p_line(x2, y2); stroke(c, w); }

/* desenho direto em coordenadas de tela (fundo / HUD) */
static void dev_rect(float x, float y, float w, float h, u32 c) {
    V *v = (V *)sceGuGetMemory(4 * sizeof(V));
    v[0] = (V){c, x, y, 0}; v[1] = (V){c, x + w, y, 0}; v[2] = (V){c, x, y + h, 0}; v[3] = (V){c, x + w, y + h, 0};
    sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, 4, 0, v);
}
static void dev_vgrad(float x, float y, float w, float h, u32 ct, u32 cb) {
    if (h <= 0) return;
    V *v = (V *)sceGuGetMemory(4 * sizeof(V));
    v[0] = (V){ct, x, y, 0}; v[1] = (V){ct, x + w, y, 0}; v[2] = (V){cb, x, y + h, 0}; v[3] = (V){cb, x + w, y + h, 0};
    sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, 4, 0, v);
}
static void dev_circle(float x, float y, float r, u32 c) {
    const int N = 28;
    V *v = (V *)sceGuGetMemory((N + 2) * sizeof(V));
    v[0] = (V){c, x, y, 0};
    for (int i = 0; i <= N; i++) { float a = i * TAU / N; v[i + 1] = (V){c, x + cosf(a) * r, y + sinf(a) * r, 0}; }
    sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, N + 2, 0, v);
}

/* ---------------------------------------------------------------- fonte 5x7 */
static const unsigned char FONT[59][5] = {
{0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
{0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
{0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
{0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
{0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43}
};
static int text(int x, int y, const char *s, u32 col) {
    int len = (int)strlen(s), cnt = 0;
    for (const char *p = s; *p; p++) {
        int ch = *p; if (ch >= 'a' && ch <= 'z') ch -= 32; if (ch < 32 || ch > 90) ch = '?';
        for (int c = 0; c < 5; c++) cnt += __builtin_popcount(FONT[ch - 32][c]);
    }
    if (cnt == 0) return len * 6;
    V *v = (V *)sceGuGetMemory(cnt * 2 * sizeof(V)); int k = 0, cx = x;
    for (const char *p = s; *p; p++) {
        int ch = *p; if (ch >= 'a' && ch <= 'z') ch -= 32; if (ch < 32 || ch > 90) ch = '?';
        for (int c = 0; c < 5; c++) {
            unsigned char bits = FONT[ch - 32][c];
            for (int r = 0; r < 7; r++) if (bits & (1 << r)) {
                v[k++] = (V){col, (float)(cx + c), (float)(y + r), 0};
                v[k++] = (V){col, (float)(cx + c + 1), (float)(y + r + 1), 0};
            }
        }
        cx += 6;
    }
    sceGuDrawArray(GU_SPRITES, VFMT, k, 0, v);
    return len * 6;
}

/* ================================================================= FISICA ==*/
typedef struct { float x, y, oldx, oldy, radius, mass; int pinned; } Pt;
static void pt_init(Pt *p, float x, float y, float r, float m) {
    p->x = x; p->y = y; p->oldx = x; p->oldy = y; p->radius = r; p->mass = m; p->pinned = 0;
}
static void pt_reset_vel(Pt *p) { p->oldx = p->x; p->oldy = p->y; }
static void pt_update(Pt *p, float gravity, float friction) {
    if (p->pinned) return;
    float vx = (p->x - p->oldx) * friction, vy = (p->y - p->oldy) * friction;
    p->oldx = p->x; p->oldy = p->y;
    p->x += vx; p->y += vy + gravity;
    if (p->y + p->radius > floorY) {
        float is = fabsf(vy); if (is > 2.5f) snd_thud(is);
        p->y = floorY - p->radius; p->oldx = p->x - vx * 0.82f; p->oldy = p->y + vy * 0.35f;
    }
    if (p->y - p->radius < 20) { p->y = 20 + p->radius; p->oldy = p->y + vy * 0.3f; }
    if (p->x - p->radius < 15) { p->x = 15 + p->radius; p->oldx = p->x + vx * 0.4f; }
    else if (p->x + p->radius > width - 15) { p->x = width - 15 - p->radius; p->oldx = p->x + vx * 0.4f; }
}
static void solve_stick(Pt *a, Pt *b, float len, float stiff) {
    float dx = b->x - a->x, dy = b->y - a->y, dist = hypotf(dx, dy); if (dist < 0.001f) dist = 0.001f;
    float diff = ((len - dist) / dist) * stiff;
    if (a->pinned && b->pinned) return;
    if (a->pinned) { b->x += dx * diff; b->y += dy * diff; return; }
    if (b->pinned) { a->x -= dx * diff; a->y -= dy * diff; return; }
    float tm = a->mass + b->mass, m1 = b->mass / tm, m2 = a->mass / tm;
    a->x -= dx * diff * m1; a->y -= dy * diff * m1; b->x += dx * diff * m2; b->y += dy * diff * m2;
}

/* ---------- particulas ---------- */
typedef struct { float x, y, vx, vy, radius, life; int active, sparkle; } Goo;
static Goo goo[200];
typedef struct { float x, y, rx, ry; } Decal;
static Decal decals[56]; static int ndecals = 0, decalHead = 0;
typedef struct { float x, y, r, maxR, alpha; int active; } Shock;
static Shock shocks[8];

static void add_goo(float x, float y, float vx, float vy, float r, int sparkle) {
    for (int i = 0; i < 200; i++) if (!goo[i].active) {
        goo[i] = (Goo){x, y, vx, vy, r, 1.0f, 1, sparkle}; return;
    }
}
static void spawn_goo(float x, float y, int count, float speedScale) {
    for (int i = 0; i < count; i++) {
        float ang = frand() * TAU, sp = (1 + frand() * 4.5f) * speedScale;
        add_goo(x + (frand() - 0.5f) * 10, y + (frand() - 0.5f) * 10, cosf(ang) * sp, sinf(ang) * sp - 1.5f, 3 + frand() * 4.5f, 0);
    }
}
static void add_decal(float x, float y, float rx, float ry) {
    decals[decalHead] = (Decal){x, y, rx, ry};
    decalHead = (decalHead + 1) % 56; if (ndecals < 56) ndecals++;
}
static void update_goo(float gravity) {
    for (int i = 0; i < 200; i++) {
        Goo *g = &goo[i]; if (!g->active) continue;
        if (g->sparkle) {
            g->x += g->vx; g->y += g->vy; g->vy -= 0.08f; g->life -= 0.035f;
            if (g->life <= 0) g->active = 0;
            continue;
        }
        g->vy += gravity * 0.85f; g->x += g->vx; g->y += g->vy;
        if (g->y + g->radius >= floorY) {
            g->active = 0;
            add_decal(g->x, floorY + 2, g->radius * (1.5f + frand()), fmaxf(2.5f, g->radius * 0.45f));
        }
    }
}

/* ---------- membros arrancados ---------- */
enum { LT_HEAD, LT_LFORE, LT_RFORE, LT_LFULL, LT_RFULL };
typedef struct { float o1, o2, thick, sag, phase, broken; } Strand;
typedef struct {
    int type, active, hasMid, cheese; float scale, sockX, sockY, maxStretch;
    Pt p1, p2, pMid; float length, len1, len2; Strand st[6];
} Limb;
#define MAXLIMB 16
static Limb limbs[MAXLIMB]; static int limbRR = 0;

enum { PART_NONE = -1, PART_HEAD = 0, PART_LUPPER, PART_LFORE, PART_RUPPER, PART_RFORE };
typedef struct {
    float x, y; int isDown, grabbedPart; Pt *grabbedRagdollPt, *grabbedDetached;
    float grabOffsetX, grabOffsetY, pullOffsetX, pullOffsetY;
} Pointer;
static Pointer pointer = {240, 130, 0, PART_NONE, NULL, NULL, 0, 0, 0, 0};

static Pt *limb_stump(Limb *l) { return l->type == LT_HEAD ? &l->p2 : &l->p1; }
static int limb_points(Limb *l, Pt **out) {
    int n = 0; out[n++] = &l->p1; if (l->hasMid) out[n++] = &l->pMid; out[n++] = &l->p2; return n;
}
static Limb *limb_new(int type, float x, float y, float vx, float vy, float angle, float sc, float sx, float sy) {
    Limb *l = NULL;
    for (int i = 0; i < MAXLIMB; i++) if (!limbs[i].active) { l = &limbs[i]; break; }
    if (!l) {
        l = &limbs[limbRR]; limbRR = (limbRR + 1) % MAXLIMB;
        Pt *old[3]; int n = limb_points(l, old);
        for (int i = 0; i < n; i++) {
            if (pointer.grabbedDetached == old[i]) pointer.grabbedDetached = NULL;
        }
    }
    memset(l, 0, sizeof(Limb));
    l->active = 1; l->type = type; l->scale = sc; l->sockX = sx; l->sockY = sy; l->cheese = 1; l->maxStretch = 235 * sc;
    if (type == LT_HEAD) {
        pt_init(&l->p1, x, y, 34 * sc, 2.0f);
        pt_init(&l->p2, x - sinf(angle) * 32 * sc, y + cosf(angle) * 32 * sc, 14 * sc, 1.2f);
        l->length = 34 * sc;
    } else if (type == LT_LFORE || type == LT_RFORE) {
        pt_init(&l->p1, x, y, 16 * sc, 1.2f);
        pt_init(&l->p2, x + cosf(angle) * 62 * sc, y + sinf(angle) * 62 * sc, 23 * sc, 1.6f);
        l->length = 62 * sc;
    } else {
        pt_init(&l->p1, x, y, 17 * sc, 1.4f);
        float ex = x + cosf(angle) * 56 * sc, ey = y + sinf(angle) * 56 * sc;
        pt_init(&l->pMid, ex, ey, 16 * sc, 1.3f);
        float a2 = angle + (type == LT_LFULL ? -0.25f : 0.25f);
        pt_init(&l->p2, ex + cosf(a2) * 60 * sc, ey + sinf(a2) * 60 * sc, 23 * sc, 1.6f);
        l->len1 = 56 * sc; l->len2 = 60 * sc; l->hasMid = 1;
    }
    Pt *pts[3]; int n = limb_points(l, pts);
    for (int i = 0; i < n; i++) { pts[i]->oldx = pts[i]->x - vx * 0.6f; pts[i]->oldy = pts[i]->y - vy * 0.6f; }
    for (int i = 0; i < 6; i++) {
        l->st[i] = (Strand){(frand() - 0.5f) * 20, (frand() - 0.5f) * 20, 6 + frand() * 8, 0.14f + frand() * 0.24f, frand() * TAU, 0.68f + (i / 6.0f) * 0.32f};
    }
    return l;
}
static void limb_update(Limb *l, float gravity, float friction, Pt *grabbedPoint) {
    Pt *pts[3]; int n = limb_points(l, pts);
    for (int i = 0; i < n; i++) {
        if (pts[i] == grabbedPoint && pointer.isDown) continue;
        pt_update(pts[i], gravity, friction);
    }
    for (int it = 0; it < 5; it++) {
        if (l->hasMid) {
            solve_stick(&l->p1, &l->pMid, l->len1, 1.0f);
            solve_stick(&l->pMid, &l->p2, l->len2, 1.0f);
            float dx = l->p2.x - l->p1.x, dy = l->p2.y - l->p1.y, dist = hypotf(dx, dy); if (dist < 1) dist = 1;
            float minD = (l->len1 + l->len2) * 0.72f;
            if (dist < minD) {
                float diff = (minD - dist) / dist * 0.15f;
                l->p1.x -= dx * diff; l->p1.y -= dy * diff; l->p2.x += dx * diff; l->p2.y += dy * diff;
            }
        } else solve_stick(&l->p1, &l->p2, l->length, 1.0f);
    }
    if (l->cheese) {
        Pt *st = limb_stump(l);
        float dx = st->x - l->sockX, dy = st->y - l->sockY, dist = hypotf(dx, dy); if (dist < 0.001f) dist = 0.001f;
        float sr = dist / l->maxStretch;
        if (sr > 0.15f) snd_stretch(sr);
        if (frand() < 0.2f) {
            float t = 0.2f + frand() * 0.6f;
            spawn_goo(l->sockX + dx * t + (frand() - 0.5f) * 10, l->sockY + dy * t + 6, 1, 0.35f);
        }
        float pb = 0.022f * (1 - (sr < 0.92f ? sr : 0.92f));
        st->x -= dx * pb; st->y -= dy * pb;
        if (dist >= l->maxStretch) {
            l->cheese = 0; snd_snap();
            for (int i = 0; i <= 12; i++) { float t = i / 12.0f; spawn_goo(l->sockX + dx * t, l->sockY + dy * t, 3, 2.5f); }
        }
    }
}

/* ---------- gorila ---------- */
typedef struct { float x, y, radius; } P2;
typedef struct {
    P2 chest, belly, neckSocket, head, lShoulderSocket, lShoulder, lElbow, lForeBase, lHand;
    P2 rShoulderSocket, rShoulder, rElbow, rForeBase, rHand;
} Pose;
typedef struct { Pt neckAnchor, head, lShoulderAnchor, lElbow, lHand, rShoulderAnchor, rElbow, rHand; } Rag;
typedef struct { float baseX, baseY, scale; int att[5]; Rag rag; Pose pose; } Gorilla;
static Gorilla G;

static void compute_layout(float *cx, float *cy, float *sc) {
    float hudBottom = 40;
    float availTop = fmaxf(hudBottom + 14, height * 0.21f);
    float availBottom = floorY - 22;
    float availH = fmaxf(210, availBottom - availTop);
    float scale = fminf(fminf(width / 420.0f, availH / 285.0f), 1.15f);
    *sc = fmaxf(0.55f, scale); *cx = width * 0.5f; *cy = availTop + availH * 0.52f;
}
static void sync_ragdoll_anchors(void) {
    float s = G.scale, cx = G.baseX, cy = G.baseY; Rag *r = &G.rag;
    r->neckAnchor.x = cx; r->neckAnchor.y = cy - 52 * s; pt_reset_vel(&r->neckAnchor);
    r->lShoulderAnchor.x = cx - 42 * s; r->lShoulderAnchor.y = cy - 25 * s; pt_reset_vel(&r->lShoulderAnchor);
    r->rShoulderAnchor.x = cx + 42 * s; r->rShoulderAnchor.y = cy - 25 * s; pt_reset_vel(&r->rShoulderAnchor);
}
static void sync_ragdoll_from_pose(void) {
    Pose *p = &G.pose; Rag *r = &G.rag;
    sync_ragdoll_anchors();
    r->head.x = p->head.x; r->head.y = p->head.y; pt_reset_vel(&r->head);
    r->lElbow.x = p->lElbow.x; r->lElbow.y = p->lElbow.y; pt_reset_vel(&r->lElbow);
    r->lHand.x = p->lHand.x; r->lHand.y = p->lHand.y; pt_reset_vel(&r->lHand);
    r->rElbow.x = p->rElbow.x; r->rElbow.y = p->rElbow.y; pt_reset_vel(&r->rElbow);
    r->rHand.x = p->rHand.x; r->rHand.y = p->rHand.y; pt_reset_vel(&r->rHand);
}

static void compute_pose(double time) {
    Gorilla *g = &G; float s = g->scale; Pose *P = &g->pose;
    if (poseMode == 1) {
        float cx = g->baseX, cy = g->baseY; Rag *r = &g->rag;
        sync_ragdoll_anchors();
        P->chest = (P2){cx, cy - 22 * s, 0}; P->belly = (P2){cx, cy + 40 * s, 0};
        P->neckSocket = (P2){r->neckAnchor.x, r->neckAnchor.y, 0};
        P->head = (P2){r->head.x, r->head.y, 34 * s};
        P->lShoulderSocket = (P2){r->lShoulderAnchor.x, r->lShoulderAnchor.y, 0};
        P->lShoulder = P->lShoulderSocket;
        P->lElbow = (P2){r->lElbow.x, r->lElbow.y, 0}; P->lForeBase = P->lElbow;
        P->lHand = (P2){r->lHand.x, r->lHand.y, 24 * s};
        P->rShoulderSocket = (P2){r->rShoulderAnchor.x, r->rShoulderAnchor.y, 0};
        P->rShoulder = P->rShoulderSocket;
        P->rElbow = (P2){r->rElbow.x, r->rElbow.y, 0}; P->rForeBase = P->rElbow;
        P->rHand = (P2){r->rHand.x, r->rHand.y, 24 * s};
        return;
    }
    float breathY = (float)sin(time * 0.0032) * 4.5f * s;
    float armIdle = (float)sin(time * 0.0032 - 0.6) * 2.5f * s;
    float cx = g->baseX, cy = g->baseY + breathY;
    P->chest = (P2){cx, cy - 22 * s, 0}; P->belly = (P2){cx, cy + 40 * s, 0};
    P->neckSocket = (P2){cx, cy - 52 * s, 0};
    float hpx = 0, hpy = 0;
    if (pointer.grabbedPart == PART_HEAD) { hpx = pointer.pullOffsetX * 0.38f; hpy = pointer.pullOffsetY * 0.38f; }
    P->head = (P2){cx + hpx, cy - 92 * s + hpy, 34 * s};

    P->lShoulderSocket = (P2){cx - 38 * s, cy - 26 * s, 0};
    float lux = 0, luy = 0;
    if (pointer.grabbedPart == PART_LUPPER) { lux = pointer.pullOffsetX * 0.38f; luy = pointer.pullOffsetY * 0.38f; }
    P->lShoulder = (P2){cx - 44 * s + lux, cy - 24 * s + luy, 0};
    P->lElbow = (P2){cx - 94 * s + lux * 1.15f - armIdle, cy + 16 * s + luy * 1.15f + armIdle, 0};
    float lfx = 0, lfy = 0;
    if (pointer.grabbedPart == PART_LFORE) { lfx = pointer.pullOffsetX * 0.42f; lfy = pointer.pullOffsetY * 0.42f; }
    P->lForeBase = (P2){P->lElbow.x + lfx * 0.65f, P->lElbow.y + lfy * 0.65f, 0};
    P->lHand = (P2){cx - 128 * s + lux * 1.15f + lfx - armIdle * 1.4f, cy + 72 * s + luy * 1.15f + lfy + armIdle, 25 * s};

    P->rShoulderSocket = (P2){cx + 38 * s, cy - 26 * s, 0};
    float rux = 0, ruy = 0;
    if (pointer.grabbedPart == PART_RUPPER) { rux = pointer.pullOffsetX * 0.38f; ruy = pointer.pullOffsetY * 0.38f; }
    P->rShoulder = (P2){cx + 44 * s + rux, cy - 24 * s + ruy, 0};
    P->rElbow = (P2){cx + 94 * s + rux * 1.15f + armIdle, cy + 16 * s + ruy * 1.15f + armIdle, 0};
    float rfx = 0, rfy = 0;
    if (pointer.grabbedPart == PART_RFORE) { rfx = pointer.pullOffsetX * 0.42f; rfy = pointer.pullOffsetY * 0.42f; }
    P->rForeBase = (P2){P->rElbow.x + rfx * 0.65f, P->rElbow.y + rfy * 0.65f, 0};
    P->rHand = (P2){cx + 128 * s + rux * 1.15f + rfx + armIdle * 1.4f, cy + 72 * s + ruy * 1.15f + rfy + armIdle, 25 * s};
}

static void init_monkey(void) {
    memset(limbs, 0, sizeof(limbs)); memset(goo, 0, sizeof(goo)); memset(shocks, 0, sizeof(shocks));
    ndecals = 0; decalHead = 0;
    pointer.grabbedPart = PART_NONE; pointer.grabbedRagdollPt = NULL; pointer.grabbedDetached = NULL;
    pointer.pullOffsetX = pointer.pullOffsetY = 0;
    float cx, cy, s; compute_layout(&cx, &cy, &s);
    Rag *r = &G.rag;
    pt_init(&r->neckAnchor, cx, cy - 52 * s, 10 * s, 10);
    pt_init(&r->head, cx, cy - 92 * s, 34 * s, 1.8f);
    pt_init(&r->lShoulderAnchor, cx - 42 * s, cy - 25 * s, 12 * s, 10);
    pt_init(&r->lElbow, cx - 94 * s, cy + 16 * s, 16 * s, 1.3f);
    pt_init(&r->lHand, cx - 128 * s, cy + 72 * s, 24 * s, 1.6f);
    pt_init(&r->rShoulderAnchor, cx + 42 * s, cy - 25 * s, 12 * s, 10);
    pt_init(&r->rElbow, cx + 94 * s, cy + 16 * s, 16 * s, 1.3f);
    pt_init(&r->rHand, cx + 128 * s, cy + 72 * s, 24 * s, 1.6f);
    r->neckAnchor.pinned = r->lShoulderAnchor.pinned = r->rShoulderAnchor.pinned = 1;
    G.baseX = cx; G.baseY = cy; G.scale = s;
    for (int i = 0; i < 5; i++) G.att[i] = 1;
    compute_pose(0);
    if (poseMode == 1) sync_ragdoll_from_pose();
}

static void heal_all(void) {
    snd_heal();
    for (int i = 0; i < 5; i++) G.att[i] = 1;
    memset(limbs, 0, sizeof(limbs));
    pointer.grabbedPart = PART_NONE; pointer.grabbedRagdollPt = NULL; pointer.grabbedDetached = NULL;
    compute_pose(tms); sync_ragdoll_from_pose();
    Pose *p = &G.pose; P2 pts[5] = {p->neckSocket, p->lShoulderSocket, p->lElbow, p->rShoulderSocket, p->rElbow};
    for (int k = 0; k < 5; k++) for (int i = 0; i < 6; i++) {
        float ang = frand() * TAU, sp = 1 + frand() * 2.5f;
        add_goo(pts[k].x, pts[k].y, cosf(ang) * sp, sinf(ang) * sp, 3.5f, 1);
    }
}

static void detach_part(int part) {
    Pose *p = &G.pose; float s = G.scale; int *att = G.att;
    float vx = pointer.pullOffsetX * 0.14f, vy = pointer.pullOffsetY * 0.14f;
    snd_tear();
    Limb *nl = NULL;
    if (part == PART_HEAD && att[0]) {
        att[0] = 0;
        float ang = atan2f(p->head.y - p->neckSocket.y, p->head.x - p->neckSocket.x) + PI / 2;
        nl = limb_new(LT_HEAD, p->head.x, p->head.y, vx, vy, ang, s, p->neckSocket.x, p->neckSocket.y);
        spawn_goo(p->neckSocket.x, p->neckSocket.y, 14, 1.3f);
        pointer.grabbedDetached = &nl->p1;
    } else if (part == PART_LUPPER && att[1]) {
        att[1] = 0;
        float ang = atan2f(p->lElbow.y - p->lShoulder.y, p->lElbow.x - p->lShoulder.x);
        if (att[2]) {
            att[2] = 0;
            nl = limb_new(LT_LFULL, p->lShoulder.x, p->lShoulder.y, vx, vy, ang, s, p->lShoulderSocket.x, p->lShoulderSocket.y);
            pointer.grabbedDetached = &nl->pMid;
        } else {
            nl = limb_new(LT_LFORE, p->lShoulder.x, p->lShoulder.y, vx, vy, ang, s, p->lShoulderSocket.x, p->lShoulderSocket.y);
            pointer.grabbedDetached = &nl->p2;
        }
        spawn_goo(p->lShoulderSocket.x, p->lShoulderSocket.y, 14, 1.3f);
    } else if (part == PART_LFORE && att[2]) {
        att[2] = 0;
        float ang = atan2f(p->lHand.y - p->lForeBase.y, p->lHand.x - p->lForeBase.x);
        nl = limb_new(LT_LFORE, p->lForeBase.x, p->lForeBase.y, vx, vy, ang, s, p->lElbow.x, p->lElbow.y);
        spawn_goo(p->lElbow.x, p->lElbow.y, 12, 1.2f);
        pointer.grabbedDetached = &nl->p2;
    } else if (part == PART_RUPPER && att[3]) {
        att[3] = 0;
        float ang = atan2f(p->rElbow.y - p->rShoulder.y, p->rElbow.x - p->rShoulder.x);
        if (att[4]) {
            att[4] = 0;
            nl = limb_new(LT_RFULL, p->rShoulder.x, p->rShoulder.y, vx, vy, ang, s, p->rShoulderSocket.x, p->rShoulderSocket.y);
            pointer.grabbedDetached = &nl->pMid;
        } else {
            nl = limb_new(LT_RFORE, p->rShoulder.x, p->rShoulder.y, vx, vy, ang, s, p->rShoulderSocket.x, p->rShoulderSocket.y);
            pointer.grabbedDetached = &nl->p2;
        }
        spawn_goo(p->rShoulderSocket.x, p->rShoulderSocket.y, 14, 1.3f);
    } else if (part == PART_RFORE && att[4]) {
        att[4] = 0;
        float ang = atan2f(p->rHand.y - p->rForeBase.y, p->rHand.x - p->rForeBase.x);
        nl = limb_new(LT_RFORE, p->rForeBase.x, p->rForeBase.y, vx, vy, ang, s, p->rElbow.x, p->rElbow.y);
        spawn_goo(p->rElbow.x, p->rElbow.y, 12, 1.2f);
        pointer.grabbedDetached = &nl->p2;
    }
    if (nl) {
        pointer.grabbedPart = PART_NONE; pointer.grabbedRagdollPt = NULL;
        pointer.grabOffsetX = pointer.grabbedDetached->x - pointer.x;
        pointer.grabOffsetY = pointer.grabbedDetached->y - pointer.y;
    }
}

static void trigger_shockwave(float bx, float by) {
    snd_blast();
    for (int i = 0; i < 8; i++) if (!shocks[i].active) { shocks[i] = (Shock){bx, by, 10, 185 * G.scale, 1, 1}; break; }
    float s = G.scale, br = 210 * s;
    for (int i = 0; i < MAXLIMB; i++) if (limbs[i].active) {
        Pt *pts[3]; int n = limb_points(&limbs[i], pts);
        for (int k = 0; k < n; k++) {
            float dx = pts[k]->x - bx, dy = pts[k]->y - by, d = hypotf(dx, dy); if (d < 1) d = 1;
            if (d < br) { float f = (1 - d / br) * 28; pts[k]->oldx -= dx / d * f; pts[k]->oldy -= dy / d * f - 6; }
        }
    }
    int *att = G.att;
    if (poseMode == 1) {
        Rag *r = &G.rag;
        Pt *tp[5] = {&r->head, &r->lElbow, &r->lHand, &r->rElbow, &r->rHand};
        for (int i = 0; i < 5; i++) {
            if (!att[i]) continue;
            float dx = tp[i]->x - bx, dy = tp[i]->y - by, d = hypotf(dx, dy); if (d < 1) d = 1;
            if (d < br) {
                float pw = (1 - d / br) * 34;
                tp[i]->oldx -= dx / d * pw; tp[i]->oldy -= dy / d * pw - 5;
                if (d < 65 * s && strengthMul <= 1.1f) {
                    pointer.pullOffsetX = dx / d * 110; pointer.pullOffsetY = dy / d * 110;
                    detach_part(i);
                    pointer.pullOffsetX = pointer.pullOffsetY = 0;
                }
            }
        }
    } else {
        Pose *p = &G.pose;
        struct { int on; P2 pos; int part; } ck[5] = {
            {att[0], p->head, PART_HEAD}, {att[2], p->lHand, PART_LFORE}, {att[1], p->lElbow, PART_LUPPER},
            {att[4], p->rHand, PART_RFORE}, {att[3], p->rElbow, PART_RUPPER}
        };
        for (int i = 0; i < 5; i++) {
            if (!ck[i].on) continue;
            float dx = ck[i].pos.x - bx, dy = ck[i].pos.y - by, d = hypotf(dx, dy); if (d < 1) d = 1;
            if (d < 75 * s) {
                pointer.pullOffsetX = dx / d * 120; pointer.pullOffsetY = dy / d * 120;
                detach_part(ck[i].part);
                pointer.pullOffsetX = pointer.pullOffsetY = 0;
                break;
            }
        }
    }
}

static float dist_seg(float px, float py, float x1, float y1, float x2, float y2) {
    float l2 = (x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1);
    if (l2 == 0) return hypotf(px - x1, py - y1);
    float t = ((px - x1) * (x2 - x1) + (py - y1) * (y2 - y1)) / l2; t = clampf(t, 0, 1);
    return hypotf(px - (x1 + t * (x2 - x1)), py - (y1 + t * (y2 - y1)));
}

static void pointer_down(void) {
    pointer.isDown = 1; pointer.grabbedPart = PART_NONE; pointer.grabbedRagdollPt = NULL; pointer.grabbedDetached = NULL;
    pointer.pullOffsetX = pointer.pullOffsetY = 0;
    if (activeTool == 1) { trigger_shockwave(pointer.x, pointer.y); return; }
    Pt *closest = NULL; float minD = 1e9f;
    for (int i = 0; i < MAXLIMB; i++) if (limbs[i].active) {
        Pt *pts[3]; int n = limb_points(&limbs[i], pts);
        for (int k = 0; k < n; k++) {
            float d = hypotf(pts[k]->x - pointer.x, pts[k]->y - pointer.y);
            if (d < pts[k]->radius + 28 && d < minD) { minD = d; closest = pts[k]; }
        }
    }
    if (closest) {
        pointer.grabbedDetached = closest;
        pointer.grabOffsetX = closest->x - pointer.x; pointer.grabOffsetY = closest->y - pointer.y;
        return;
    }
    Pose *p = &G.pose; int *att = G.att; float s = G.scale; Rag *r = &G.rag;
    float bestD = 1e9f; int bestPart = PART_NONE; Pt *bestPt = NULL;
    #define CAND(cond, part_, ragpt, dd) if (cond) { float d_ = (dd); if (d_ < bestD) { bestD = d_; bestPart = part_; bestPt = ragpt; } }
    float d;
    d = hypotf(pointer.x - p->head.x, pointer.y - p->head.y);
    CAND(att[0] && d <= p->head.radius + 24 * s, PART_HEAD, &r->head, d)
    d = dist_seg(pointer.x, pointer.y, p->lForeBase.x, p->lForeBase.y, p->lHand.x, p->lHand.y);
    CAND(att[2] && d <= 34 * s, PART_LFORE, &r->lHand, d)
    d = dist_seg(pointer.x, pointer.y, p->lShoulder.x, p->lShoulder.y, p->lElbow.x, p->lElbow.y);
    CAND(att[1] && d <= 32 * s, PART_LUPPER, &r->lElbow, d + 4)
    d = dist_seg(pointer.x, pointer.y, p->rForeBase.x, p->rForeBase.y, p->rHand.x, p->rHand.y);
    CAND(att[4] && d <= 34 * s, PART_RFORE, &r->rHand, d)
    d = dist_seg(pointer.x, pointer.y, p->rShoulder.x, p->rShoulder.y, p->rElbow.x, p->rElbow.y);
    CAND(att[3] && d <= 32 * s, PART_RUPPER, &r->rElbow, d + 4)
    if (bestPart != PART_NONE) {
        pointer.grabbedPart = bestPart; pointer.grabbedRagdollPt = bestPt;
        pointer.grabOffsetX = pointer.x; pointer.grabOffsetY = pointer.y;
    }
}
static void pointer_move(void) {
    if (!pointer.isDown) return;
    if (pointer.grabbedPart != PART_NONE) {
        pointer.pullOffsetX = pointer.x - pointer.grabOffsetX; pointer.pullOffsetY = pointer.y - pointer.grabOffsetY;
    }
}
static void pointer_up(void) {
    pointer.isDown = 0; pointer.grabbedPart = PART_NONE; pointer.grabbedRagdollPt = NULL; pointer.grabbedDetached = NULL;
    pointer.pullOffsetX = pointer.pullOffsetY = 0;
}

static void update_physics(double time) {
    float gravity = 0.48f * gravityMul, friction = 0.982f, s = G.scale; int *att = G.att;
    if (poseMode == 1) {
        Rag *rag = &G.rag; sync_ragdoll_anchors();
        Pt *dyn[5] = {&rag->head, &rag->lElbow, &rag->lHand, &rag->rElbow, &rag->rHand};
        for (int i = 0; i < 5; i++) {
            if (!att[i]) continue;
            if (pointer.isDown && pointer.grabbedRagdollPt == dyn[i]) continue;
            pt_update(dyn[i], gravity, friction);
        }
        if (pointer.isDown && pointer.grabbedRagdollPt && pointer.grabbedPart != PART_NONE) {
            Pt *gp = pointer.grabbedRagdollPt;
            gp->x += (pointer.x - gp->x) * 0.42f; gp->y += (pointer.y - gp->y) * 0.42f;
            gp->oldx = gp->x - (pointer.x - gp->x) * 0.25f; gp->oldy = gp->y - (pointer.y - gp->y) * 0.25f;
            Pt *anchor = &rag->neckAnchor; float nat = 42 * s;
            switch (pointer.grabbedPart) {
                case PART_LUPPER: anchor = &rag->lShoulderAnchor; nat = 58 * s; break;
                case PART_LFORE:  anchor = &rag->lElbow; nat = 64 * s; break;
                case PART_RUPPER: anchor = &rag->rShoulderAnchor; nat = 58 * s; break;
                case PART_RFORE:  anchor = &rag->rElbow; nat = 64 * s; break;
                default: break;
            }
            float over = fmaxf(0, hypotf(gp->x - anchor->x, gp->y - anchor->y) - nat);
            float thr = 82 * s * strengthMul, tension = over / thr;
            if (tension > 0.2f) snd_stretch(tension);
            if (over >= thr) {
                pointer.pullOffsetX = (gp->x - anchor->x) * 0.7f; pointer.pullOffsetY = (gp->y - anchor->y) * 0.7f;
                detach_part(pointer.grabbedPart);
            }
        }
        int grabbing = pointer.isDown && pointer.grabbedPart != PART_NONE;
        float nk = (grabbing && pointer.grabbedPart == PART_HEAD) ? 0.22f : 0.92f;
        float lu = (grabbing && pointer.grabbedPart == PART_LUPPER) ? 0.22f : 0.92f;
        float lf = (grabbing && pointer.grabbedPart == PART_LFORE) ? 0.22f : 0.92f;
        float ru = (grabbing && pointer.grabbedPart == PART_RUPPER) ? 0.22f : 0.92f;
        float rf = (grabbing && pointer.grabbedPart == PART_RFORE) ? 0.22f : 0.92f;
        for (int it = 0; it < 5; it++) {
            if (att[0]) {
                solve_stick(&rag->neckAnchor, &rag->head, 40 * s, nk);
                rag->head.y -= 0.14f * s * (1 - fminf(gravityMul, 1.5f) * 0.35f);
            }
            if (att[1]) solve_stick(&rag->lShoulderAnchor, &rag->lElbow, 56 * s, lu);
            if (att[1] && att[2]) solve_stick(&rag->lElbow, &rag->lHand, 62 * s, lf);
            if (att[3]) solve_stick(&rag->rShoulderAnchor, &rag->rElbow, 56 * s, ru);
            if (att[3] && att[4]) solve_stick(&rag->rElbow, &rag->rHand, 62 * s, rf);
        }
        compute_pose(time);
    } else {
        compute_pose(time);
        if (pointer.isDown && pointer.grabbedPart != PART_NONE) {
            float pd = hypotf(pointer.pullOffsetX, pointer.pullOffsetY);
            float thr = 90 * s * strengthMul, tension = pd / thr;
            if (tension > 0.25f) snd_stretch(tension);
            if (pd >= thr) detach_part(pointer.grabbedPart);
        }
    }
    if (pointer.isDown && pointer.grabbedDetached) {
        float tx = pointer.x + pointer.grabOffsetX, ty = pointer.y + pointer.grabOffsetY;
        Pt *gp = pointer.grabbedDetached;
        gp->x += (tx - gp->x) * 0.48f; gp->y += (ty - gp->y) * 0.48f;
        gp->oldx = gp->x - (tx - gp->x) * 0.2f; gp->oldy = gp->y - (ty - gp->y) * 0.2f;
    }
    for (int i = 0; i < MAXLIMB; i++) if (limbs[i].active) limb_update(&limbs[i], gravity, friction, pointer.grabbedDetached);
    update_goo(gravity);
    for (int i = 0; i < 8; i++) if (shocks[i].active) {
        shocks[i].r += 11; shocks[i].alpha = fmaxf(0, 1 - shocks[i].r / shocks[i].maxR);
        if (shocks[i].r >= shocks[i].maxR) shocks[i].active = 0;
    }
}

/* ================================================================ DESENHO ==*/
static void draw_environment(void) {
    if (charMode == 0) {
        /* fundo radial vermelho escuro */
        float cx = width * 0.5f, cy = height * 0.36f, R = fmaxf(width, height) * 0.78f, R1 = R * 0.45f;
        const int N = 28;
        V *v = (V *)sceGuGetMemory((N + 2) * sizeof(V));
        v[0] = (V){HEX(0x7f1d1d), cx, cy, 0};
        for (int i = 0; i <= N; i++) { float a = i * TAU / N; v[i + 1] = (V){HEX(0x2b0d14), cx + cosf(a) * R1, cy + sinf(a) * R1, 0}; }
        sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, N + 2, 0, v);
        V *w = (V *)sceGuGetMemory((N + 1) * 2 * sizeof(V));
        for (int i = 0; i <= N; i++) {
            float a = i * TAU / N;
            w[2 * i] = (V){HEX(0x2b0d14), cx + cosf(a) * R1, cy + sinf(a) * R1, 0};
            w[2 * i + 1] = (V){HEX(0x090d16), cx + cosf(a) * R, cy + sinf(a) * R, 0};
        }
        sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, (N + 1) * 2, 0, w);
        /* silhuetas */
        u32 sil = RGBA(10, 15, 28, 140);
        dev_rect(width * 0.08f, floorY - 55, 65, 55, sil);
        dev_rect(width * 0.78f, floorY - 70, 75, 70, sil);
        p_begin(); p_ellipse(width * 0.22f, floorY - 22, 32, 22, 0, 0, TAU); p_close(); fill(sil);
        /* chao */
        float gh = height - floorY;
        dev_vgrad(0, floorY, width, gh * 0.25f, HEX(0x1e293b), HEX(0x0f172a));
        dev_vgrad(0, floorY + gh * 0.25f, width, gh * 0.75f, HEX(0x0f172a), HEX(0x020617));
        dev_rect(0, floorY - 1.5f, width, 3, HEX(0x334155));
    } else {
        dev_vgrad(0, 0, width, floorY * 0.45f, HEX(0x38bdf8), HEX(0x7dd3fc));
        dev_vgrad(0, floorY * 0.45f, width, floorY * 0.55f, HEX(0x7dd3fc), HEX(0xbae6fd));
        float pos[4] = {0.1f, 0.32f, 0.72f, 0.91f};
        for (int i = 0; i < 4; i++) {
            float tx = width * pos[i], tw = (i % 2 == 0) ? 58 : 44;
            dev_rect(tx - tw / 2, 0, tw, floorY, HEX(0x5c4033));
            line_w(tx, floorY * 0.42f, tx + (i % 2 == 0 ? 110 : -110), floorY * 0.2f, 18, HEX(0x4a3226));
        }
        for (float x = -30; x < width + 80; x += 75) dev_circle(x, 12, 52, HEX(0x15803d));
        for (float x = 10; x < width + 80; x += 90) dev_circle(x, 5, 42, HEX(0x166534));
        float gh = height - floorY;
        dev_vgrad(0, floorY, width, gh * 0.24f, HEX(0x4d7c0f), HEX(0x365314));
        dev_vgrad(0, floorY + gh * 0.24f, width, gh * 0.04f, HEX(0x365314), HEX(0x5c4033));
        dev_vgrad(0, floorY + gh * 0.28f, width, gh * 0.72f, HEX(0x5c4033), HEX(0x3e2723));
        dev_rect(0, floorY - 2, width, 4, HEX(0x1a2e05));
    }
    for (int i = 0; i < ndecals; i++) {
        Decal *d = &decals[i];
        p_begin(); p_ellipse(d->x, d->y, d->rx, d->ry, 0, 0, TAU); p_close(); fill(HEX(0x991b1b));
        p_begin(); p_ellipse(d->x - d->rx * 0.2f, d->y - d->ry * 0.2f, d->rx * 0.5f, d->ry * 0.4f, 0, 0, TAU); p_close(); fill(HEX(0xef4444));
    }
}

static void draw_cheese_pull(Limb *l, double time) {
    float p1x = l->sockX, p1y = l->sockY; Pt *p2 = limb_stump(l);
    float dx = p2->x - p1x, dy = p2->y - p1y, dist = hypotf(dx, dy); if (dist < 1) dist = 1;
    float sr = fminf(dist / l->maxStretch, 1);
    float nx = -dy / dist, ny = dx / dist;
    float rr = 12 * (1 - sr * 0.25f);
    circ(p1x, p1y, rr, HEX(0xb91c1c), HEX(0x450a0a), 2.5f);
    circ(p2->x, p2->y, rr, HEX(0xb91c1c), HEX(0x450a0a), 2.5f);
    for (int si = 0; si < 6; si++) {
        Strand *st = &l->st[si];
        if (sr > st->broken) continue;
        float lr = sr / st->broken;
        float x1 = p1x + nx * st->o1 * (1 - lr * 0.5f), y1 = p1y + ny * st->o1 * (1 - lr * 0.5f);
        float x2 = p2->x + nx * st->o2 * (1 - lr * 0.5f), y2 = p2->y + ny * st->o2 * (1 - lr * 0.5f);
        float sag = dist * st->sag * (1 - lr * 0.4f);
        float wob = sinf((float)(time * 0.014) + st->phase) * (9 * (1 - lr));
        float mx = (x1 + x2) / 2 + nx * wob, my = (y1 + y2) / 2 + ny * wob + sag;
        float endT = st->thick * (1 - lr * 0.35f), midT = fmaxf(1.2f, st->thick * (1 - lr * 0.88f));
        enum { ST = 14 };
        float bx[ST + 1], by[ST + 1], lnx[ST + 1], lny[ST + 1], rad[ST + 1];
        for (int i = 0; i <= ST; i++) {
            float t = (float)i / ST, it = 1 - t;
            bx[i] = it * it * x1 + 2 * it * t * mx + t * t * x2;
            by[i] = it * it * y1 + 2 * it * t * my + t * t * y2;
            float tx = 2 * it * (mx - x1) + 2 * t * (x2 - mx), ty = 2 * it * (my - y1) + 2 * t * (y2 - my);
            float tl = hypotf(tx, ty); if (tl < 0.001f) tl = 1;
            lnx[i] = -ty / tl; lny[i] = tx / tl;
            float pinch = powf(fabsf(t - 0.5f) * 2, 1.6f);
            rad[i] = (midT + (endT - midT) * pinch) * 0.5f;
        }
        for (int pass = 0; pass < 2; pass++) {
            float extra = pass == 0 ? 1.5f : 0; u32 col = pass == 0 ? HEX(0x450a0a) : HEX(0xdc2626);
            V *v = (V *)sceGuGetMemory((ST + 1) * 2 * sizeof(V));
            for (int i = 0; i <= ST; i++) {
                float r = rad[i] + extra;
                v[2 * i] = (V){col, bx[i] + lnx[i] * r, by[i] + lny[i] * r, 0};
                v[2 * i + 1] = (V){col, bx[i] - lnx[i] * r, by[i] - lny[i] * r, 0};
            }
            sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, (ST + 1) * 2, 0, v);
        }
        p_begin();
        for (int i = 1; i < ST; i++) p_add(bx[i] + lnx[i] * rad[i] * 0.4f, by[i] + lny[i] * rad[i] * 0.4f);
        stroke(RGBA(254, 202, 202, 190), fmaxf(1, midT * 0.35f));
    }
}

static void draw_limb_segment(P2 a, P2 b, float r1, float r2) {
    float dx = b.x - a.x, dy = b.y - a.y, ang = atan2f(dy, dx), dist = hypotf(dx, dy);
    c_save(); c_translate(a.x, a.y); c_rotate(ang);
    if (charMode == 0) {
        p_begin(); p_arc(0, 0, r1, PI * 0.5f, PI * 1.5f); p_line(dist, -r2); p_arc(dist, 0, r2, -PI * 0.5f, PI * 0.5f); p_close();
        fill_lin(HEX(0x3b82f6), HEX(0x1d4ed8), HEX(0x1e3a8a)); stroke(HEX(0x0f172a), 3.5f);
        p_begin(); p_move(4, -r1 * 0.52f); p_line(dist - 4, -r2 * 0.52f); stroke(RGBA(147, 197, 253, 90), 4);
    } else {
        const Pal *pal = &PALS[gtagColor];
        p_begin(); p_move(0, -r1); p_line(dist, -r2); p_line(dist + r2 * 0.35f, 0); p_line(dist, r2); p_line(0, r1); p_line(-r1 * 0.35f, 0); p_close();
        fill(pal->furMain); stroke(pal->outline, 3.5f);
        p_begin(); p_move(2, -r1 + 2); p_line(dist - 2, -r2 + 2); p_line(dist - 4, 0); p_line(2, 0); p_close();
        fill(pal->furLight);
    }
    c_restore();
}

static void draw_hand(P2 elbow, P2 hand, int isLeft, float sc) {
    float ang = atan2f(hand.y - elbow.y, hand.x - elbow.x);
    c_save(); c_translate(hand.x, hand.y); c_rotate(ang - PI / 2);
    float r = 22 * sc, ts = isLeft ? 1.0f : -1.0f;
    if (charMode == 0) {
        p_begin(); p_roundrect(-r * 0.9f, -r * 0.65f, r * 1.8f, r * 1.4f, 12 * sc); fill(HEX(0x1d4ed8)); stroke(HEX(0x0f172a), 3.5f);
        p_begin(); p_ellipse(ts * r * 0.95f, 0, 7 * sc, 12 * sc, ts * 0.45f, 0, TAU); p_close(); fill(HEX(0x2563eb)); stroke(HEX(0x0f172a), 3);
        for (int i = -1; i <= 1; i++) {
            p_begin(); p_roundrect((i * 11 - 4.5f) * sc, r * 0.45f, 9 * sc, 16 * sc, 4.5f * sc);
            fill(HEX(0x2563eb)); stroke(HEX(0x0f172a), 3);
        }
    } else {
        const Pal *pal = &PALS[gtagColor];
        p_begin(); p_move(-r * 0.85f, -r * 0.5f); p_line(r * 0.85f, -r * 0.5f); p_line(r * 0.95f, r * 0.55f); p_line(-r * 0.95f, r * 0.55f); p_close();
        fill(pal->hand); stroke(pal->outline, 3.5f);
        p_begin(); p_move(ts * r * 0.85f, -2 * sc); p_line(ts * r * 1.35f, 8 * sc); p_line(ts * r * 0.9f, 14 * sc); p_close();
        fill(pal->furDark); stroke(pal->outline, 3);
        for (int i = -1; i <= 1; i++) {
            p_begin(); p_rect((i * 11 - 4) * sc, r * 0.5f, 8 * sc, 15 * sc); fill(pal->furDark); stroke(pal->outline, 2.8f);
        }
    }
    c_restore();
}

static void draw_torso(P2 chest, P2 belly, float sc) {
    float ang = atan2f(belly.y - chest.y, belly.x - chest.x) - PI / 2;
    c_save(); c_translate((chest.x + belly.x) / 2, (chest.y + belly.y) / 2); c_rotate(ang);
    if (charMode == 0) {
        p_begin(); p_move(-42 * sc, -32 * sc); p_quad(0, -46 * sc, 42 * sc, -32 * sc);
        p_quad(48 * sc, 12 * sc, 34 * sc, 48 * sc); p_quad(0, 62 * sc, -34 * sc, 48 * sc);
        p_quad(-48 * sc, 12 * sc, -42 * sc, -32 * sc); p_close();
        fill_rad(HEX(0x3366e0), HEX(0x1e3a8a)); stroke(HEX(0x0f172a), 4);
        p_begin(); p_ellipse(0, 10 * sc, 24 * sc, 30 * sc, 0, 0, TAU); p_close(); fill(HEX(0x9ca3af)); stroke(HEX(0x4b5563), 2.5f);
        for (int py = -10; py <= 26; py += 9) for (int px = -14; px <= 14; px += 9) {
            if ((px * px) / 360.0f + (py - 10) * (py - 10) / 650.0f < 0.85f)
                rect_fill(px * sc, py * sc, 2.5f * sc, 2.5f * sc, RGBA(75, 85, 99, 70));
        }
    } else {
        const Pal *pal = &PALS[gtagColor];
        p_begin(); p_move(-42 * sc, -34 * sc); p_line(0, -44 * sc); p_line(42 * sc, -34 * sc); p_line(48 * sc, 10 * sc);
        p_line(32 * sc, 50 * sc); p_line(0, 58 * sc); p_line(-32 * sc, 50 * sc); p_line(-48 * sc, 10 * sc); p_close();
        fill(pal->furMain); stroke(pal->outline, 4);
        p_begin(); p_move(-40 * sc, -32 * sc); p_line(0, -42 * sc); p_line(40 * sc, -32 * sc); p_line(28 * sc, -6 * sc); p_line(-28 * sc, -6 * sc); p_close();
        fill(pal->furLight);
        p_begin(); p_move(-22 * sc, -10 * sc); p_line(22 * sc, -10 * sc); p_line(28 * sc, 14 * sc); p_line(16 * sc, 38 * sc); p_line(-16 * sc, 38 * sc); p_line(-28 * sc, 14 * sc); p_close();
        fill(HEX(0x9ca3af));
        /* barriga pixelada (sem clip: so quadrados totalmente dentro) */
        float step = 6.5f * sc; static const u32 sh[4] = {HEX(0xd1d5db), HEX(0x9ca3af), HEX(0x6b7280), HEX(0xb8bec7)};
        int idx = 0;
        for (float y = -12 * sc; y < 40 * sc; y += step) for (float x = -30 * sc; x < 30 * sc; x += step) {
            int inside = 1; float cy_[2] = {y, y + step}, cx_[2] = {x, x + step};
            for (int a = 0; a < 2 && inside; a++) {
                float yy = cy_[a] / sc, hw;
                if (yy < -10 || yy > 38) { inside = 0; break; }
                hw = yy <= 14 ? 22 + (yy + 10) / 24 * 6 : 28 - (yy - 14) / 24 * 12;
                for (int b = 0; b < 2; b++) if (fabsf(cx_[b] / sc) > hw) inside = 0;
            }
            if (inside) rect_fill(x, y, step + 0.5f, step + 0.5f, sh[(idx * 7 + (int)floorf(y)) & 3]);
            idx++;
        }
        p_begin(); p_move(-22 * sc, -10 * sc); p_line(22 * sc, -10 * sc); p_line(28 * sc, 14 * sc); p_line(16 * sc, 38 * sc); p_line(-16 * sc, 38 * sc); p_line(-28 * sc, 14 * sc); p_close();
        stroke(pal->outline, 3);
    }
    c_restore();
}

static void draw_hat(float r, float sc) {
    if (activeHat == 0) return;
    if (activeHat == 1) {
        p_begin(); p_move(-16 * sc, -r * 0.92f); p_line(0, -r * 1.85f); p_line(16 * sc, -r * 0.92f); p_close();
        fill(HEX(0xec4899)); stroke(HEX(0x09090b), 3);
        line_w(-10 * sc, -r * 1.25f, 10 * sc, -r * 1.25f, 4 * sc, HEX(0xfacc15));
        circ(0, -r * 1.9f, 6 * sc, HEX(0x38bdf8), HEX(0x09090b), 2.5f);
    } else if (activeHat == 2) {
        p_begin(); p_rect(-17 * sc, -r * 1.75f, 34 * sc, 26 * sc); fill(HEX(0x18181b)); stroke(HEX(0x09090b), 3);
        rect_fill(-16 * sc, -r * 1.18f, 32 * sc, 6 * sc, HEX(0xdc2626));
        p_begin(); p_roundrect(-27 * sc, -r * 1.02f, 54 * sc, 7 * sc, 3 * sc); fill(HEX(0x18181b)); stroke(HEX(0x09090b), 3);
    } else {
        c_save(); c_translate(0, -r * 1.05f); c_rotate(-0.15f);
        p_begin(); p_move(-24 * sc, -4 * sc); p_quad(0, 12 * sc, 24 * sc, -8 * sc); p_quad(4 * sc, 22 * sc, -24 * sc, -4 * sc); p_close();
        fill(HEX(0xfacc15)); stroke(HEX(0x713f12), 3);
        rect_fill(21 * sc, -10 * sc, 5 * sc, 4 * sc, HEX(0x451a03));
        c_restore();
    }
}

static int missing_any(void) { for (int i = 0; i < 5; i++) if (!G.att[i]) return 1; return 0; }

static void draw_head(P2 neck, P2 head, int isGrabbed, float sc) {
    float ang = atan2f(head.y - neck.y, head.x - neck.x) + PI / 2;
    int panic = isGrabbed || pointer.grabbedPart != PART_NONE || missing_any();
    c_save(); c_translate(head.x, head.y); c_rotate(ang);
    float r = 34 * sc;
    float look = atan2f(pointer.y - head.y, pointer.x - head.x) - ang;
    if (charMode == 0) {
        for (int sd = -1; sd <= 1; sd += 2) {
            p_begin(); p_ellipse(sd * (r + 3 * sc), -2 * sc, 8 * sc, 11 * sc, sd * 0.15f, 0, TAU); p_close();
            fill(HEX(0x9ca3af)); stroke(HEX(0x0f172a), 3.5f);
        }
        p_begin(); p_move(-r * 0.95f, 6 * sc); p_quad(-r * 1.02f, -r * 0.92f, 0, -r * 1.08f);
        p_quad(r * 1.02f, -r * 0.92f, r * 0.95f, 6 * sc); p_quad(r * 0.88f, r * 1.05f, 0, r * 1.05f);
        p_quad(-r * 0.88f, r * 1.05f, -r * 0.95f, 6 * sc); p_close();
        fill_rad(HEX(0x4a84f2), HEX(0x1e3a8a)); stroke(HEX(0x0f172a), 4);
        p_begin(); p_move(-22 * sc, -14 * sc); p_quad(0, -20 * sc, 22 * sc, -14 * sc); p_line(20 * sc, 24 * sc);
        p_quad(0, 29 * sc, -20 * sc, 24 * sc); p_close(); fill(HEX(0xd1d5db)); stroke(HEX(0x374151), 2.5f);
        float er = panic ? 9.5f * sc : 8.5f * sc;
        for (int i = 0; i < 2; i++) {
            float ex = i == 0 ? -8.5f * sc : 8.5f * sc;
            circ(ex, -8 * sc, er, HEX(0xffffff), HEX(0x111827), 2.5f);
            float px = i == 0 ? 1.5f * sc : -1.5f * sc, py = 0;
            if (pointer.isDown) { px = cosf(look) * 2.5f * sc; py = sinf(look) * 2.5f * sc; }
            circ(ex + px, -8 * sc + py, panic ? 3.5f * sc : 4.3f * sc, HEX(0x09090b), 0, 0);
        }
        circ(-3 * sc, 3 * sc, 1.8f * sc, HEX(0x1f2937), 0, 0); circ(3 * sc, 3 * sc, 1.8f * sc, HEX(0x1f2937), 0, 0);
        float mh = panic ? 17 * sc : 14 * sc;
        p_begin(); p_roundrect(-14 * sc, 7 * sc, 28 * sc, mh, 3 * sc); fill(HEX(0x09090b)); stroke(HEX(0x1f2937), 2.5f);
        p_begin(); p_ellipse(0, 7 * sc + mh * 0.65f, 8 * sc, 4 * sc, 0, 0, TAU); p_close(); fill(HEX(0x7f1d1d));
    } else {
        const Pal *pal = &PALS[gtagColor];
        for (int sd = -1; sd <= 1; sd += 2) {
            p_begin(); p_move(sd * (r - 2 * sc), -10 * sc); p_line(sd * (r + 11 * sc), -6 * sc); p_line(sd * (r + 9 * sc), 9 * sc); p_line(sd * (r - 2 * sc), 8 * sc); p_close();
            fill(HEX(0xd1d5db)); stroke(pal->outline, 3);
        }
        p_begin(); p_move(-r * 0.85f, -18 * sc); p_line(-r * 0.45f, -r * 1.06f); p_line(r * 0.45f, -r * 1.06f); p_line(r * 0.85f, -18 * sc);
        p_line(r * 0.92f, 12 * sc); p_line(r * 0.55f, r * 1.02f); p_line(-r * 0.55f, r * 1.02f); p_line(-r * 0.92f, 12 * sc); p_close();
        fill(pal->furMain); stroke(pal->outline, 4);
        p_begin(); p_move(-r * 0.8f, -18 * sc); p_line(-r * 0.42f, -r * 1.02f); p_line(r * 0.42f, -r * 1.02f); p_line(r * 0.8f, -18 * sc); p_line(0, -14 * sc); p_close();
        fill(pal->furLight);
        p_begin(); p_move(-23 * sc, -16 * sc); p_line(23 * sc, -16 * sc); p_line(21 * sc, 1 * sc); p_line(13 * sc, 4 * sc);
        p_line(12 * sc, 26 * sc); p_line(-12 * sc, 26 * sc); p_line(-13 * sc, 4 * sc); p_line(-21 * sc, 1 * sc); p_close();
        fill(HEX(0xd1d5db)); stroke(HEX(0x09090b), 3);
        rect_fill(-20 * sc, -14 * sc, 40 * sc, 5 * sc, HEX(0x4b5563));
        for (int i = 0; i < 2; i++) {
            float ex = i == 0 ? -10 * sc : 10 * sc;
            rect_fill(ex - 6.5f * sc, -9 * sc, 13 * sc, 9 * sc, HEX(0xffffff));
            rect_stroke(ex - 6.5f * sc, -9 * sc, 13 * sc, 9 * sc, HEX(0x111827), 2);
            float px = -1.5f * sc, py = 0;
            if (pointer.isDown) { px = cosf(look) * 2.5f * sc; py = sinf(look) * 1.5f * sc; }
            rect_fill(ex - 2.5f * sc + px, -7.5f * sc + py, 5.5f * sc, 6 * sc, HEX(0x09090b));
        }
        rect_fill(-5.5f * sc, 4 * sc, 3.5f * sc, 3.5f * sc, HEX(0x1f2937));
        rect_fill(2 * sc, 4 * sc, 3.5f * sc, 3.5f * sc, HEX(0x1f2937));
        if (panic) { rect_fill(-8 * sc, 13 * sc, 16 * sc, 9 * sc, HEX(0x7f1d1d)); rect_stroke(-8 * sc, 13 * sc, 16 * sc, 9 * sc, HEX(0x09090b), 2); }
        else rect_fill(-8 * sc, 16 * sc, 16 * sc, 3 * sc, HEX(0x374151));
    }
    draw_hat(r, sc);
    c_restore();
}

static void draw_stump(float x, float y, float r) {
    circ(x, y, r, HEX(0x991b1b), HEX(0x450a0a), 2.5f);
    circ(x, y, r * 0.36f, HEX(0xfef3c7), 0, 0);
}

static void draw_cursor(void) {
    /* cursor sempre visivel (no PSP nao ha mouse/toque) */
    u32 cc = activeTool == 1 ? HEX(0xf43f5e) : HEX(0xffffff);
    c_reset();
    circ(pointer.x, pointer.y, 7, 0, RGBA(0, 0, 0, 160), 4);
    circ(pointer.x, pointer.y, 7, 0, cc, 2);
    circ(pointer.x, pointer.y, 1.5f, cc, 0, 0);
    if (!pointer.isDown || activeTool != 0) return;
    if (pointer.grabbedDetached) {
        circ(pointer.grabbedDetached->x, pointer.grabbedDetached->y, pointer.grabbedDetached->radius + 10, 0, RGBA(251, 191, 36, 217), 3);
        return;
    }
    if (pointer.grabbedPart != PART_NONE) {
        if (poseMode == 1 && pointer.grabbedRagdollPt) {
            line_w(pointer.grabbedRagdollPt->x, pointer.grabbedRagdollPt->y, pointer.x, pointer.y, 4, RGBA(251, 191, 36, 204));
            return;
        }
        float pd = hypotf(pointer.pullOffsetX, pointer.pullOffsetY), bd = 90 * G.scale * strengthMul, ratio = fminf(pd / bd, 1);
        u32 col = ratio > 0.7f ? RGBA(239, 68, 68, 217) : RGBA(251, 191, 36, 191);
        line_w(pointer.grabOffsetX, pointer.grabOffsetY, pointer.x, pointer.y, 5, col);
        if (ratio > 0.02f) { p_begin(); p_arc(pointer.x, pointer.y, 16, -PI / 2, -PI / 2 + TAU * ratio); stroke(ratio > 0.7f ? HEX(0xef4444) : HEX(0xfbbf24), 4); }
    }
}

static const char *GT_NAMES[5] = {"G-TAG PRETO", "G-TAG ROXO", "G-TAG AZUL", "G-TAG LARANJA", "G-TAG TOXICO"};
static const char *HAT_NAMES[4] = {"NENHUM", "FESTA", "CARTOLA", "BANANA"};

static void draw_hud(void) {
    char b[96]; int x = 8;
    dev_rect(2, 2, 476, 38, RGBA(15, 23, 42, 195));
    x += text(x, 6, "GORILLA PULL", HEX(0xfbbf24)) + 10;
    dev_rect(x, 5, 8, 8, HEX(0x000000)); dev_rect(x + 1, 6, 6, 6, charMode == 0 ? HEX(0x2563eb) : PALS[gtagColor].furLight); x += 13;
    snprintf(b, sizeof b, "SELECT: %s", charMode == 0 ? "GILLA" : GT_NAMES[gtagColor]);
    x += text(x, 6, b, charMode == 0 ? HEX(0x60a5fa) : HEX(0xc084fc)) + 12;
    snprintf(b, sizeof b, "L: %s", poseMode == 0 ? "ESTATICO" : "RAGDOLL FIXO");
    x += text(x, 6, b, poseMode == 0 ? HEX(0xfbbf24) : HEX(0xfb7185)) + 12;
    snprintf(b, sizeof b, "R: CHAPEU %s", HAT_NAMES[activeHat]);
    text(x, 6, b, HEX(0xe2e8f0));

    x = 8;
    snprintf(b, sizeof b, "QUADRADO: FERRAMENTA %s", activeTool == 0 ? "PUXAR" : "CHOQUE");
    x += text(x, 17, b, activeTool == 0 ? HEX(0x818cf8) : HEX(0xfb7185)) + 12;
    x += text(x, 17, "CIRCULO: CURAR", HEX(0x34d399)) + 12;
    x += text(x, 17, "TRIANGULO: RESET", HEX(0xfbbf24)) + 12;
    snprintf(b, sizeof b, "START: SOM %s", muted ? "OFF" : "ON");
    text(x, 17, b, HEX(0xe2e8f0));

    x = 8;
    snprintf(b, sizeof b, "CIMA/BAIXO: GRAVIDADE %d.%dX", gravityT / 10, gravityT % 10);
    x += text(x, 28, b, HEX(0xfbbf24)) + 12;
    const char *fl = strengthMul <= 0.7f ? "FRAGIL" : (strengthMul <= 1.2f ? "NORMAL" : (strengthMul <= 1.6f ? "FORTE" : "TITA"));
    snprintf(b, sizeof b, "ESQ/DIR: FORCA %s", fl);
    x += text(x, 28, b, HEX(0xfb7185)) + 12;
    text(x, 28, "X: AGARRAR / DISPARAR", HEX(0xe2e8f0));

    /* rodape */
    int count = 0; for (int i = 0; i < 5; i++) count += G.att[i];
    dev_rect(4, SCR_H - 22, 150, 15, RGBA(15, 23, 42, 200));
    snprintf(b, sizeof b, "JUNTAS INTACTAS: %d / 5", count);
    text(10, SCR_H - 18, b, count == 5 ? HEX(0x34d399) : (count >= 3 ? HEX(0xfbbf24) : HEX(0xf43f5e)));
    const char *hint = activeTool == 1 ? "CHOQUE: DISPARE (X) PERTO DAS JUNTAS PARA ARRANCAR!"
                     : (poseMode == 0 ? "MODO ESTATICO: PUXOES ESTICAM E ARRANCAM AS JUNTAS!"
                                      : "RAGDOLL FIXO: BALANCE OS BRACOS OU PUXE COM FORCA!");
    int hw = (int)strlen(hint) * 6 + 12;
    dev_rect(SCR_W - hw - 4, SCR_H - 22, hw, 15, RGBA(15, 23, 42, 190));
    text(SCR_W - hw + 2, SCR_H - 18, hint, HEX(0xcbd5e1));
}

static void render(double time) {
    sceGuStart(GU_DIRECT, dlist);
    sceGuClearColor(0xff000000); sceGuClear(GU_COLOR_BUFFER_BIT);
    c_reset();
    draw_environment();
    Pose *p = &G.pose; int *att = G.att; float s = G.scale;

    for (int i = 0; i < MAXLIMB; i++) if (limbs[i].active && limbs[i].cheese) draw_cheese_pull(&limbs[i], time);

    if (!att[0]) draw_stump(p->neckSocket.x, p->neckSocket.y, 11 * s);
    if (!att[1]) draw_stump(p->lShoulderSocket.x, p->lShoulderSocket.y, 11 * s);
    if (att[1] && !att[2]) draw_stump(p->lElbow.x, p->lElbow.y, 10 * s);
    if (!att[3]) draw_stump(p->rShoulderSocket.x, p->rShoulderSocket.y, 11 * s);
    if (att[3] && !att[4]) draw_stump(p->rElbow.x, p->rElbow.y, 10 * s);

    if (att[1]) draw_limb_segment(p->lShoulder, p->lElbow, 17 * s, 15 * s);
    if (att[2]) { draw_limb_segment(p->lForeBase, p->lHand, 16 * s, 19 * s); draw_hand(p->lForeBase, p->lHand, 1, s); }
    draw_torso(p->chest, p->belly, s);
    if (att[3]) draw_limb_segment(p->rShoulder, p->rElbow, 17 * s, 15 * s);
    if (att[4]) { draw_limb_segment(p->rForeBase, p->rHand, 16 * s, 19 * s); draw_hand(p->rForeBase, p->rHand, 0, s); }
    if (att[0]) draw_head(p->neckSocket, p->head, pointer.grabbedPart == PART_HEAD, s);

    for (int i = 0; i < MAXLIMB; i++) {
        Limb *l = &limbs[i]; if (!l->active) continue;
        if (l->type == LT_HEAD) {
            draw_stump(l->p2.x, l->p2.y, 10 * s);
            int gr = pointer.grabbedDetached == &l->p1 || pointer.grabbedDetached == &l->p2;
            draw_head((P2){l->p2.x, l->p2.y, 0}, (P2){l->p1.x, l->p1.y, 0}, gr, s);
        } else if (l->type == LT_LFORE || l->type == LT_RFORE) {
            P2 a = {l->p1.x, l->p1.y, 0}, b = {l->p2.x, l->p2.y, 0};
            draw_stump(a.x, a.y, 10 * s);
            draw_limb_segment(a, b, 16 * s, 19 * s);
            draw_hand(a, b, l->type == LT_LFORE, s);
        } else {
            P2 a = {l->p1.x, l->p1.y, 0}, m = {l->pMid.x, l->pMid.y, 0}, b = {l->p2.x, l->p2.y, 0};
            draw_stump(a.x, a.y, 11 * s);
            draw_limb_segment(a, m, 17 * s, 15 * s);
            draw_limb_segment(m, b, 16 * s, 19 * s);
            draw_hand(m, b, l->type == LT_LFULL, s);
        }
    }
    for (int i = 0; i < 8; i++) if (shocks[i].active) {
        p_begin(); p_arc(shocks[i].x, shocks[i].y, shocks[i].r, 0, TAU); p_close();
        stroke(RGBA(251, 191, 36, (int)(shocks[i].alpha * 255)), 6 * shocks[i].alpha + 0.5f);
    }
    for (int i = 0; i < 200; i++) {
        Goo *g = &goo[i]; if (!g->active) continue;
        if (g->sparkle) circ(g->x, g->y, g->radius, RGBA(52, 211, 153, (int)(clampf(g->life, 0, 1) * 255)), 0, 0);
        else {
            circ(g->x, g->y, g->radius, HEX(0xdc2626), HEX(0x450a0a), 1.5f);
            circ(g->x - g->radius * 0.3f, g->y - g->radius * 0.3f, g->radius * 0.3f, HEX(0xfca5a5), 0, 0);
        }
    }
    draw_cursor();
    draw_hud();
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

/* ============================================================== SISTEMA ===*/
static int exit_cb(int a, int b, void *c) { running = 0; sceKernelExitGame(); return 0; }
static int cb_thread(SceSize s, void *p) {
    int id = sceKernelCreateCallback("Exit", exit_cb, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}
static void setup_callbacks(void) {
    int t = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, 0);
    if (t >= 0) sceKernelStartThread(t, 0, 0);
}

static int rep_cnt[4];
static int repeat_btn(unsigned int held, unsigned int mask, int idx) {
    if (held & mask) { rep_cnt[idx]++; return rep_cnt[idx] == 1 || (rep_cnt[idx] > 18 && rep_cnt[idx] % 3 == 0); }
    rep_cnt[idx] = 0; return 0;
}

int main(void) {
    setup_callbacks();
    sceGuInit(); sceGuStart(GU_DIRECT, dlist);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)0x88000, BUF_W);
    sceGuDepthBuffer((void *)0x110000, BUF_W);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuShadeModel(GU_SMOOTH);
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    int at = sceKernelCreateThread("audio", audio_thread, 0x12, 0x10000, 0, NULL);
    if (at >= 0) sceKernelStartThread(at, 0, NULL);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    init_monkey();

    SceCtrlData pad; unsigned int prev = 0;
    while (running) {
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned int pr = pad.Buttons & ~prev, rel = prev & ~pad.Buttons; prev = pad.Buttons;
        tms += 1000.0 / 60.0;

        float lx = (pad.Lx - 128) / 128.0f, ly = (pad.Ly - 128) / 128.0f;
        if (fabsf(lx) < 0.15f) lx = 0;
        if (fabsf(ly) < 0.15f) ly = 0;
        pointer.x = clampf(pointer.x + lx * 6.5f, 0, SCR_W);
        pointer.y = clampf(pointer.y + ly * 6.5f, 0, SCR_H);

        if (pr & PSP_CTRL_CROSS) pointer_down();
        pointer_move();
        if (rel & PSP_CTRL_CROSS) pointer_up();

        if (pr & PSP_CTRL_SQUARE) activeTool ^= 1;
        if (pr & PSP_CTRL_CIRCLE) heal_all();
        if (pr & PSP_CTRL_TRIANGLE) init_monkey();
        if (pr & PSP_CTRL_START) muted ^= 1;
        if (pr & PSP_CTRL_SELECT) {
            int st = (charMode == 0) ? 0 : gtagColor + 1;
            st = (st + 1) % 6;
            if (st == 0) charMode = 0; else { charMode = 1; gtagColor = st - 1; }
        }
        if (pr & PSP_CTRL_LTRIGGER) {
            poseMode ^= 1;
            if (poseMode == 1) sync_ragdoll_from_pose();
        }
        if (pr & PSP_CTRL_RTRIGGER) activeHat = (activeHat + 1) % 4;

        if (repeat_btn(pad.Buttons, PSP_CTRL_UP, 0) && gravityT < 20) gravityT++;
        if (repeat_btn(pad.Buttons, PSP_CTRL_DOWN, 1) && gravityT > 0) gravityT--;
        if (repeat_btn(pad.Buttons, PSP_CTRL_RIGHT, 2) && strengthT < 20) strengthT++;
        if (repeat_btn(pad.Buttons, PSP_CTRL_LEFT, 3) && strengthT > 5) strengthT--;
        gravityMul = gravityT / 10.0f; strengthMul = strengthT / 10.0f;

        update_physics(tms);
        render(tms);
    }
    return 0;
}
EOF
cat Makefile; wc -l main.c
