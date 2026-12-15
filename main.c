// Gorilla Pull PSP - homebrew (PSPSDK). Compile: make  -> EBOOT.PBP
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>
#include <math.h>
#include <stdlib.h>

PSP_MODULE_INFO("GorillaPull", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_W 512
#define SCR_W 480
#define SCR_H 272
#define FLOOR 240.0f
#define RGB(r,g,b) (0xff000000u | ((b)<<16) | ((g)<<8) | (r))

static unsigned int __attribute__((aligned(16))) list[262144];

typedef struct { unsigned int c; float x, y, z; } V;
#define VFMT (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)

/* ---------- callbacks de saída (botão HOME) ---------- */
static int exit_cb(int a, int b, void *c) { sceKernelExitGame(); return 0; }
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

/* ---------- desenho ---------- */
static void ellipse(float x, float y, float rx, float ry, unsigned int col) {
    const int N = 20;
    V *v = (V *)sceGuGetMemory((N + 2) * sizeof(V));
    v[0].c = col; v[0].x = x; v[0].y = y; v[0].z = 0;
    for (int i = 0; i <= N; i++) {
        float a = i * 6.2831853f / N;
        v[i + 1].c = col; v[i + 1].x = x + cosf(a) * rx; v[i + 1].y = y + sinf(a) * ry; v[i + 1].z = 0;
    }
    sceGuDrawArray(GU_TRIANGLE_FAN, VFMT, N + 2, 0, v);
}
static void circle(float x, float y, float r, unsigned int c) { ellipse(x, y, r, r, c); }

static void rect(float x, float y, float w, float h, unsigned int col) {
    V *v = (V *)sceGuGetMemory(4 * sizeof(V));
    v[0] = (V){col, x, y, 0}; v[1] = (V){col, x + w, y, 0};
    v[2] = (V){col, x, y + h, 0}; v[3] = (V){col, x + w, y + h, 0};
    sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, 4, 0, v);
}
static void thick(float x1, float y1, float x2, float y2, float w, unsigned int col) {
    float dx = x2 - x1, dy = y2 - y1, d = sqrtf(dx * dx + dy * dy);
    if (d < 0.001f) return;
    float nx = -dy / d * w * 0.5f, ny = dx / d * w * 0.5f;
    V *v = (V *)sceGuGetMemory(4 * sizeof(V));
    v[0] = (V){col, x1 + nx, y1 + ny, 0}; v[1] = (V){col, x1 - nx, y1 - ny, 0};
    v[2] = (V){col, x2 + nx, y2 + ny, 0}; v[3] = (V){col, x2 - nx, y2 - ny, 0};
    sceGuDrawArray(GU_TRIANGLE_STRIP, VFMT, 4, 0, v);
}

/* ---------- jogo ---------- */
typedef struct { float x, y, ox, oy; } P;
typedef struct {
    int on, cheese, isHead;
    float sx, sy;      /* soquete no corpo */
    float rx, ry;      /* ponta em repouso */
    float r, len;
    float dx, dy;      /* deslocamento do puxão */
    P a, b;            /* a = ponta (mão/cabeça), b = toco */
} Part;

typedef struct { float x, y, vx, vy; int life; } Goo;

#define NP 5
static Part parts[NP];
static Goo goo[64];
static float gravity = 1.0f, strength = 1.0f;
static int skin = 0;           /* 0 = Gilla azul, 1 = Gorilla Tag preto */
static float cx = 240, cy = 130;
static int grabbed = -1, grabbedDet = 0;
static float gx, gy;

static void spawn_goo(float x, float y, int n) {
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 64; k++) if (goo[k].life <= 0) {
            float a = (rand() % 628) / 100.0f, s = 1 + (rand() % 30) / 10.0f;
            goo[k] = (Goo){x, y, cosf(a) * s, sinf(a) * s - 1.5f, 60};
            break;
        }
}

static void init_parts(void) {
    /* 0 cabeça, 1 braço esq, 2 braço dir, 3 perna esq, 4 perna dir */
    parts[0] = (Part){1, 0, 1, 240, 100, 240, 72, 24, 34};
    parts[1] = (Part){1, 0, 0, 200, 115, 160, 195, 14, 85};
    parts[2] = (Part){1, 0, 0, 280, 115, 320, 195, 14, 85};
    parts[3] = (Part){1, 0, 0, 222, 190, 212, 236, 14, 45};
    parts[4] = (Part){1, 0, 0, 258, 190, 268, 236, 14, 45};
    for (int i = 0; i < NP; i++) { parts[i].dx = parts[i].dy = 0; parts[i].cheese = 0; }
    for (int k = 0; k < 64; k++) goo[k].life = 0;
    grabbed = -1;
}

static void tip_pos(Part *p, float *x, float *y) {
    *x = p->rx + p->dx * 0.4f; *y = p->ry + p->dy * 0.4f;
}

static void detach(int i) {
    Part *p = &parts[i];
    float tx, ty; tip_pos(p, &tx, &ty);
    float dx = tx - p->sx, dy = ty - p->sy, d = sqrtf(dx * dx + dy * dy) + 0.001f;
    p->on = 0; p->cheese = 1;
    p->a = (P){tx, ty, tx - p->dx * 0.08f, ty - p->dy * 0.08f};
    float bx = tx - dx / d * p->len, by = ty - dy / d * p->len;
    p->b = (P){bx, by, bx - p->dx * 0.08f, by - p->dy * 0.08f};
    p->dx = p->dy = 0;
    spawn_goo(p->sx, p->sy, 14);
    grabbed = i; grabbedDet = 1;
}

static void verlet(P *q, float g, float rad) {
    float vx = (q->x - q->ox) * 0.99f, vy = (q->y - q->oy) * 0.99f;
    q->ox = q->x; q->oy = q->y;
    q->x += vx; q->y += vy + g;
    if (q->y + rad > FLOOR) { q->y = FLOOR - rad; q->oy = q->y + vy * 0.35f; q->ox = q->x - vx * 0.8f; }
    if (q->x - rad < 4)     { q->x = 4 + rad;      q->ox = q->x + vx * 0.4f; }
    if (q->x + rad > SCR_W - 4) { q->x = SCR_W - 4 - rad; q->ox = q->x + vx * 0.4f; }
}

static void update(void) {
    float g = 0.45f * gravity;
    for (int i = 0; i < NP; i++) {
        Part *p = &parts[i];
        if (p->on) {
            if (grabbed == i && !grabbedDet) {
                p->dx = cx - gx; p->dy = cy - gy;
                if (sqrtf(p->dx * p->dx + p->dy * p->dy) > 95 * strength) detach(i);
            } else { p->dx *= 0.8f; p->dy *= 0.8f; }
            continue;
        }
        if (grabbed == i && grabbedDet) {
            p->a.x += (cx - p->a.x) * 0.5f; p->a.y += (cy - p->a.y) * 0.5f;
            p->a.ox = p->a.x; p->a.oy = p->a.y;
        } else verlet(&p->a, g, p->r);
        verlet(&p->b, g, 6);
        for (int it = 0; it < 4; it++) {
            float dx = p->b.x - p->a.x, dy = p->b.y - p->a.y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
            float diff = (p->len - d) / d * 0.5f;
            p->a.x -= dx * diff; p->a.y -= dy * diff;
            p->b.x += dx * diff; p->b.y += dy * diff;
        }
        if (p->cheese) {
            float dx = p->b.x - p->sx, dy = p->b.y - p->sy, d = sqrtf(dx * dx + dy * dy);
            p->b.x -= dx * 0.02f; p->b.y -= dy * 0.02f;
            if (d > 150) { p->cheese = 0; spawn_goo(p->sx + dx * 0.5f, p->sy + dy * 0.5f, 10); }
        }
    }
    for (int k = 0; k < 64; k++) if (goo[k].life > 0) {
        goo[k].vy += 0.3f * gravity; goo[k].x += goo[k].vx; goo[k].y += goo[k].vy;
        if (goo[k].y > FLOOR) goo[k].life = 0; else goo[k].life--;
    }
}

static void try_grab(void) {
    float best = 32; int bi = -1, det = 0;
    for (int i = 0; i < NP; i++) {
        Part *p = &parts[i];
        float x, y, d;
        if (p->on) { tip_pos(p, &x, &y); d = hypotf(cx - x, cy - y); if (d < best) { best = d; bi = i; det = 0; } }
        else {
            d = hypotf(cx - p->a.x, cy - p->a.y); if (d < best) { best = d; bi = i; det = 1; }
            d = hypotf(cx - p->b.x, cy - p->b.y); if (d < best) { best = d; bi = i; det = 1; }
        }
    }
    if (bi >= 0) { grabbed = bi; grabbedDet = det; gx = cx; gy = cy; }
}

/* ---------- render ---------- */
static void draw_part(Part *p) {
    unsigned int fur = skin ? RGB(35, 35, 40) : RGB(37, 99, 235);
    unsigned int hand = skin ? RGB(24, 24, 28) : RGB(29, 78, 216);
    float ax, ay, bx, by;
    if (p->on) { tip_pos(p, &ax, &ay); bx = p->sx; by = p->sy; }
    else { ax = p->a.x; ay = p->a.y; bx = p->b.x; by = p->b.y; }

    if (!p->on && p->cheese) {            /* fios de "queijo" vermelho */
        float dx = bx - p->sx, dy = by - p->sy, d = sqrtf(dx * dx + dy * dy);
        float w = 8.0f * (1.0f - d / 150.0f) + 1.5f;
        for (int s = -1; s <= 1; s++) {
            float sag = d * 0.15f;
            thick(p->sx + s * 6, p->sy, bx + s * 6, by + sag * 0.5f, w, RGB(220, 38, 38));
        }
        circle(p->sx, p->sy, 8, RGB(153, 27, 27));
    }
    if (!p->on && !p->cheese && p->isHead == 0) { /* nada */ }

    thick(bx, by, ax, ay, p->isHead ? 12 : 20, fur);
    circle(ax, ay, p->r, p->isHead ? fur : hand);
    if (!p->on) circle(bx, by, 7, RGB(153, 27, 27));
    if (p->isHead) {
        ellipse(ax, ay + 6, p->r * 0.7f, p->r * 0.6f, RGB(209, 213, 219));
        circle(ax - 8, ay - 4, 5, RGB(255, 255, 255)); circle(ax + 8, ay - 4, 5, RGB(255, 255, 255));
        circle(ax - 8, ay - 4, 2, RGB(0, 0, 0));       circle(ax + 8, ay - 4, 2, RGB(0, 0, 0));
        rect(ax - 7, ay + 10, 14, (grabbed >= 0) ? 8 : 4, RGB(9, 9, 11));
    }
}

static void render(void) {
    sceGuStart(GU_DIRECT, list);
    sceGuClearColor(skin ? RGB(125, 211, 252) : RGB(43, 13, 20));
    sceGuClear(GU_COLOR_BUFFER_BIT);
    rect(0, FLOOR, SCR_W, SCR_H - FLOOR, skin ? RGB(77, 124, 15) : RGB(30, 41, 59));

    unsigned int body = skin ? RGB(35, 35, 40) : RGB(37, 99, 235);
    /* partes atrás do tronco: pernas e braços presos, depois tronco */
    for (int i = 3; i < NP; i++) draw_part(&parts[i]);
    for (int i = 1; i < 3; i++) draw_part(&parts[i]);
    ellipse(240, 140, 48, 62, body);
    ellipse(240, 150, 26, 34, RGB(156, 163, 175));
    draw_part(&parts[0]);

    for (int k = 0; k < 64; k++) if (goo[k].life > 0) circle(goo[k].x, goo[k].y, 3, RGB(220, 38, 38));

    /* cursor */
    unsigned int cc = (grabbed >= 0) ? RGB(251, 191, 36) : RGB(255, 255, 255);
    rect(cx - 8, cy - 1, 16, 2, cc); rect(cx - 1, cy - 8, 2, 16, cc);
    if (grabbed >= 0 && !grabbedDet) thick(gx, gy, cx, cy, 3, RGB(239, 68, 68));

    sceGuFinish(); sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

int main(void) {
    setup_callbacks();
    sceGuInit(); sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)0x88000, BUF_W);
    sceGuDepthBuffer((void *)0x110000, BUF_W);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    init_parts();

    SceCtrlData pad; unsigned int prev = 0;
    while (1) {
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned int pr = pad.Buttons & ~prev; prev = pad.Buttons;

        float lx = (pad.Lx - 128) / 128.0f, ly = (pad.Ly - 128) / 128.0f;
        if (fabsf(lx) < 0.15f) lx = 0; if (fabsf(ly) < 0.15f) ly = 0;
        cx += lx * 6; cy += ly * 6;
        if (pad.Buttons & PSP_CTRL_LEFT)  cx -= 4;
        if (pad.Buttons & PSP_CTRL_RIGHT) cx += 4;
        if (pad.Buttons & PSP_CTRL_UP)    cy -= 4;
        if (pad.Buttons & PSP_CTRL_DOWN)  cy += 4;
        if (cx < 0) cx = 0; if (cx > SCR_W) cx = SCR_W;
        if (cy < 0) cy = 0; if (cy > SCR_H) cy = SCR_H;

        if (pr & PSP_CTRL_CROSS) try_grab();
        if (!(pad.Buttons & PSP_CTRL_CROSS)) grabbed = -1;
        if (pr & PSP_CTRL_TRIANGLE) init_parts();                 /* curar/reset */
        if (pr & PSP_CTRL_SQUARE) skin ^= 1;                      /* Gilla <-> G-Tag */
        if (pr & PSP_CTRL_CIRCLE) strength = (strength < 1.1f) ? 1.6f : (strength < 1.4f ? 2.0f : (strength > 1.8f ? 0.6f : 1.0f));
        if (pr & PSP_CTRL_LTRIGGER) { gravity -= 0.25f; if (gravity < 0) gravity = 0; }
        if (pr & PSP_CTRL_RTRIGGER) { gravity += 0.25f; if (gravity > 2) gravity = 2; }

        update();
        render();
    }
    return 0;
}
