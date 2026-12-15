#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

PSP_MODULE_INFO("GorillaPullPSP", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_WIDTH  512
#define SCR_WIDTH  480
#define SCR_HEIGHT 272

static unsigned int __attribute__((aligned(16))) list[262144];

typedef struct {
    unsigned int color;
    float x, y, z;
} Vertex;

typedef struct {
    float x, y, oldX, oldY;
    float homeX, homeY;
    float radius;
    int pinned;
    int detached;
} Node;

typedef struct {
    int a, b;
    float restLen;
    float maxStretch;
    int broken;
    float breakTimer;
} Joint;

typedef struct {
    float x, y, vx, vy, size;
    unsigned int color;
    int life;
} Particle;

// 0=TorsoSup, 1=TorsoInf, 2=Cabeca, 3=CotoveloEsq, 4=MaoEsq, 5=CotoveloDir, 6=MaoDir
#define NUM_NODES 7
// 0=TorsoSup-TorsoInf, 1=TorsoSup-Cabeca, 2=TorsoSup-CotEsq, 3=CotEsq-MaoEsq, 4=TorsoSup-CotDir, 5=CotDir-MaoDir
#define NUM_JOINTS 6
#define MAX_PARTICLES 180

Node nodes[NUM_NODES];
Joint joints[NUM_JOINTS];
Particle particles[MAX_PARTICLES];

int skinMode = 0;      // 0 = Gilla VR, 1 = Gorilla Tag
int ragdollMode = 1;   // 1 = Ragdoll Fixo, 0 = Estatico
int strengthLevel = 1; // 0 = Baixa, 1 = Normal, 2 = Alta
int gtagColorIdx = 0;  // 0=Preto, 1=Roxo, 2=Azul, 3=Laranja
int hatMode = 0;       // 0=Nenhum, 1=Festa, 2=Cartola
int showControls = 0;  // Menu de comandos no START
int grabbedNode = -1;

float curX = 240.0f, curY = 136.0f;
float shockX = 0.0f, shockY = 0.0f, shockRadius = 0.0f;
float animTime = 0.0f;

#define RGBA(r,g,b,a) (((a)<<24)|((b)<<16)|((g)<<8)|(r))

unsigned int gtagColors[4] = {
    RGBA(34, 34, 38, 255),
    RGBA(118, 42, 185, 255),
    RGBA(30, 110, 220, 255),
    RGBA(225, 115, 25, 255)
};

typedef struct {
    char ch;
    unsigned char rows[7];
} Glyph5x7;

static const Glyph5x7 font5x7[] = {
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x13,0x15,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}}
};

int exit_callback(int arg1, int arg2, void *common) {
    sceKernelExitGame();
    return 0;
}

int callback_thread(SceSize args, void *argp) {
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

void setup_callbacks(void) {
    int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0) sceKernelStartThread(thid, 0, 0);
}

void draw_rect(float x, float y, float w, float h, unsigned int color) {
    Vertex* v = (Vertex*)sceGuGetMemory(2 * sizeof(Vertex));
    v[0].color = color; v[0].x = x;     v[0].y = y;     v[0].z = 0.0f;
    v[1].color = color; v[1].x = x + w; v[1].y = y + h; v[1].z = 0.0f;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
}

void draw_char(float x, float y, char c, float scale, unsigned int color) {
    char up = (c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c;
    const unsigned char* rows = font5x7[sizeof(font5x7)/sizeof(font5x7[0]) - 1].rows;
    for (int i = 0; i < (int)(sizeof(font5x7)/sizeof(font5x7[0])); i++) {
        if (font5x7[i].ch == up) {
            rows = font5x7[i].rows;
            break;
        }
    }
    for (int r = 0; r < 7; r++) {
        for (int col = 0; col < 5; col++) {
            if (rows[r] & (1 << (4 - col))) {
                draw_rect(x + col * scale, y + r * scale, scale, scale, color);
            }
        }
    }
}

void draw_text(float x, float y, const char* str, float scale, unsigned int color) {
    float cx = x;
    for (int i = 0; str[i] != '\0'; i++) {
        draw_char(cx, y, str[i], scale, color);
        cx += 6.0f * scale;
    }
}

void draw_circle(float cx, float cy, float r, unsigned int color, int segs) {
    Vertex* v = (Vertex*)sceGuGetMemory((segs + 2) * sizeof(Vertex));
    v[0].color = color; v[0].x = cx; v[0].y = cy; v[0].z = 0.0f;
    for (int i = 0; i <= segs; i++) {
        float a = (float)i * 2.0f * 3.1415926f / (float)segs;
        v[i + 1].color = color;
        v[i + 1].x = cx + cosf(a) * r;
        v[i + 1].y = cy + sinf(a) * r;
        v[i + 1].z = 0.0f;
    }
    sceGuDrawArray(GU_TRIANGLE_FAN, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, segs + 2, 0, v);
}

void draw_thick_line(float x1, float y1, float x2, float y2, float thickness, unsigned int color) {
    float dx = x2 - x1;
    float dy = y2 - y1;
    float len = sqrtf(dx*dx + dy*dy);
    if (len < 0.001f) return;
    float nx = (-dy / len) * (thickness * 0.5f);
    float ny = (dx / len) * (thickness * 0.5f);

    Vertex* v = (Vertex*)sceGuGetMemory(4 * sizeof(Vertex));
    v[0].color = color; v[0].x = x1 + nx; v[0].y = y1 + ny; v[0].z = 0.0f;
    v[1].color = color; v[1].x = x1 - nx; v[1].y = y1 - ny; v[1].z = 0.0f;
    v[2].color = color; v[2].x = x2 + nx; v[2].y = y2 + ny; v[2].z = 0.0f;
    v[3].color = color; v[3].x = x2 - nx; v[3].y = y2 - ny; v[3].z = 0.0f;
    sceGuDrawArray(GU_TRIANGLE_STRIP, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 4, 0, v);
}

void spawn_blood(float x, float y, int count, float speed) {
    for (int i = 0; i < MAX_PARTICLES && count > 0; i++) {
        if (particles[i].life <= 0) {
            float ang = ((float)(rand() % 360)) * 3.14159f / 180.0f;
            float spd = ((float)(rand() % 100) / 100.0f) * speed + 0.5f;
            particles[i].x = x;
            particles[i].y = y;
            particles[i].vx = cosf(ang) * spd;
            particles[i].vy = sinf(ang) * spd - 1.2f;
            particles[i].size = (float)(rand() % 3 + 2);
            particles[i].color = (rand() % 2 == 0) ? RGBA(215, 15, 25, 255) : RGBA(150, 5, 12, 255);
            particles[i].life = 40 + (rand() % 35);
            count--;
        }
    }
}

float get_stretch_mult(void) {
    if (strengthLevel == 0) return 2.45f; // Forca baixa: mais dificil de arrancar
    if (strengthLevel == 2) return 1.55f; // Forca alta: arranca facil
    return 1.95f;                         // Forca normal
}

float get_pull_speed(void) {
    if (strengthLevel == 0) return 3.6f;
    if (strengthLevel == 2) return 7.2f;
    return 5.4f;
}

void reset_gorilla(void) {
    float cx = 240.0f, cy = 128.0f;
    float coords[NUM_NODES][3] = {
        {cx, cy, 24.0f},                 // 0: Torso Superior
        {cx, cy + 24.0f, 22.0f},        // 1: Torso Inferior (metade de baixo)
        {cx, cy - 42.0f, 22.0f},        // 2: Cabeca
        {cx - 58.0f, cy - 2.0f, 13.0f}, // 3: Cotovelo Esq
        {cx - 94.0f, cy + 22.0f, 15.0f},// 4: Mao Esq
        {cx + 58.0f, cy - 2.0f, 13.0f}, // 5: Cotovelo Dir
        {cx + 94.0f, cy + 22.0f, 15.0f} // 6: Mao Dir
    };

    for (int i = 0; i < NUM_NODES; i++) {
        nodes[i].x = nodes[i].oldX = nodes[i].homeX = coords[i][0];
        nodes[i].y = nodes[i].oldY = nodes[i].homeY = coords[i][1];
        nodes[i].radius = coords[i][2];
        nodes[i].pinned = (i == 0) ? 1 : 0;
        nodes[i].detached = 0;
    }

    int links[NUM_JOINTS][2] = {
        {0, 1}, // Meio do tronco (divide o tronco em cima/baixo)
        {0, 2}, // Pescoco
        {0, 3}, // Ombro Esq
        {3, 4}, // Braco Esq
        {0, 5}, // Ombro Dir
        {5, 6}  // Braco Dir
    };

    float mult = get_stretch_mult();
    for (int i = 0; i < NUM_JOINTS; i++) {
        joints[i].a = links[i][0];
        joints[i].b = links[i][1];
        float dx = nodes[links[i][1]].homeX - nodes[links[i][0]].homeX;
        float dy = nodes[links[i][1]].homeY - nodes[links[i][0]].homeY;
        joints[i].restLen = sqrtf(dx*dx + dy*dy);
        joints[i].maxStretch = joints[i].restLen * mult;
        joints[i].broken = 0;
        joints[i].breakTimer = 0.0f;
    }
    grabbedNode = -1;
}

void update_stretch_limits(void) {
    float mult = get_stretch_mult();
    for (int i = 0; i < NUM_JOINTS; i++) {
        joints[i].maxStretch = joints[i].restLen * mult;
    }
}

void draw_cheese_pull(float x1, float y1, float x2, float y2, float progress) {
    float dx = x2 - x1;
    float dy = y2 - y1;
    float dist = sqrtf(dx*dx + dy*dy);
    if (dist < 1.0f) return;

    float nx = -dy / dist;
    float ny = dx / dist;
    float sag = dist * 0.16f;

    int strands = 5;
    for (int s = 0; s < strands; s++) {
        float offset = ((float)s - 2.0f) * 4.5f * (1.0f - progress * 0.6f);
        float thick = (4.5f - fabsf((float)s - 2.0f) * 0.8f) * (1.0f - progress * 0.72f);
        if (thick < 0.8f) thick = 0.8f;

        unsigned int col = (s % 2 == 0) ? RGBA(220, 18, 28, 255) : RGBA(165, 8, 16, 255);
        int steps = 10;
        float prevX = x1 + nx * offset;
        float prevY = y1 + ny * offset;

        for (int i = 1; i <= steps; i++) {
            float t = (float)i / (float)steps;
            float arch = sinf(t * 3.14159f);
            float pinch = 1.0f - arch * (0.45f + progress * 0.45f);
            float px = x1 + dx * t + nx * (offset * pinch);
            float py = y1 + dy * t + ny * (offset * pinch) + arch * sag;
            draw_thick_line(prevX, prevY, px, py, thick * pinch, col);
            prevX = px;
            prevY = py;
        }
    }
}

void update_physics(void) {
    if (showControls) return;

    animTime += 0.05f;
    float breathY = sinf(animTime) * 2.0f;
    nodes[0].x = nodes[0].homeX;
    nodes[0].y = nodes[0].homeY + breathY;

    if (shockRadius > 0.0f) {
        shockRadius += 12.0f;
        if (shockRadius > 140.0f) shockRadius = 0.0f;
    }

    for (int i = 1; i < NUM_NODES; i++) {
        if (grabbedNode == i) {
            nodes[i].x = curX;
            nodes[i].y = curY;
            nodes[i].oldX = curX;
            nodes[i].oldY = curY;
            continue;
        }

        if (nodes[i].detached) {
            float vx = (nodes[i].x - nodes[i].oldX) * 0.965f;
            float vy = (nodes[i].y - nodes[i].oldY) * 0.965f + 0.36f;
            nodes[i].oldX = nodes[i].x;
            nodes[i].oldY = nodes[i].y;
            nodes[i].x += vx;
            nodes[i].y += vy;

            float floorY = SCR_HEIGHT - 14.0f - nodes[i].radius;
            if (nodes[i].y > floorY) {
                nodes[i].y = floorY;
                nodes[i].oldX = nodes[i].x - vx * 0.72f;
                nodes[i].oldY = nodes[i].y + vy * 0.3f;
            }
            if (nodes[i].x < nodes[i].radius) nodes[i].x = nodes[i].radius;
            if (nodes[i].x > SCR_WIDTH - nodes[i].radius) nodes[i].x = SCR_WIDTH - nodes[i].radius;
        } else if (ragdollMode) {
            // Ragdoll real: balanco livre com gravidade e inercia
            float vx = (nodes[i].x - nodes[i].oldX) * 0.96f;
            float vy = (nodes[i].y - nodes[i].oldY) * 0.96f + 0.28f;
            nodes[i].oldX = nodes[i].x;
            nodes[i].oldY = nodes[i].y;
            nodes[i].x += vx;
            nodes[i].y += vy;

            float floorY = SCR_HEIGHT - 14.0f - nodes[i].radius;
            if (nodes[i].y > floorY) {
                nodes[i].y = floorY;
                nodes[i].oldX = nodes[i].x - vx * 0.72f;
                nodes[i].oldY = nodes[i].y + vy * 0.35f;
            }
            if (nodes[i].x < nodes[i].radius) nodes[i].x = nodes[i].radius;
            if (nodes[i].x > SCR_WIDTH - nodes[i].radius) nodes[i].x = SCR_WIDTH - nodes[i].radius;
        } else {
            float targetY = nodes[i].homeY + breathY;
            nodes[i].x += (nodes[i].homeX - nodes[i].x) * 0.25f;
            nodes[i].y += (targetY - nodes[i].y) * 0.25f;
            nodes[i].oldX = nodes[i].x;
            nodes[i].oldY = nodes[i].y;
        }
    }

    for (int iter = 0; iter < 4; iter++) {
        for (int j = 0; j < NUM_JOINTS; j++) {
            if (joints[j].broken) continue;
            Node* a = &nodes[joints[j].a];
            Node* b = &nodes[joints[j].b];
            float dx = b->x - a->x;
            float dy = b->y - a->y;
            float dist = sqrtf(dx*dx + dy*dy);
            if (dist < 0.001f) continue;

            if (iter == 0 && dist > joints[j].maxStretch) {
                joints[j].broken = 1;
                joints[j].breakTimer = 1.0f;
                b->detached = 1;
                if (j == 2) nodes[4].detached = 1;
                if (j == 4) nodes[6].detached = 1;
                spawn_blood((a->x + b->x)*0.5f, (a->y + b->y)*0.5f, 28, 4.8f);
                continue;
            }

            if (ragdollMode || grabbedNode == joints[j].b || a->detached) {
                float diff = (joints[j].restLen - dist) / dist;
                float stiffness = (grabbedNode == joints[j].b) ? 0.25f : 0.48f;
                float ox = dx * diff * stiffness;
                float oy = dy * diff * stiffness;
                if (!a->pinned && grabbedNode != joints[j].a) { a->x -= ox * 0.5f; a->y -= oy * 0.5f; }
                if (grabbedNode != joints[j].b) { b->x += ox; b->y += oy; }
            }
        }
    }

    for (int j = 0; j < NUM_JOINTS; j++) {
        if (joints[j].broken && joints[j].breakTimer > 0.0f) {
            joints[j].breakTimer -= 0.018f;
            if (rand() % 3 == 0) {
                Node* a = &nodes[joints[j].a];
                Node* b = &nodes[joints[j].b];
                spawn_blood((a->x + b->x)*0.5f, (a->y + b->y)*0.5f, 1, 1.2f);
            }
        }
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].life > 0) {
            particles[i].x += particles[i].vx;
            particles[i].y += particles[i].vy;
            particles[i].vy += 0.25f;
            if (particles[i].y > SCR_HEIGHT - 14.0f) {
                particles[i].y = SCR_HEIGHT - 14.0f;
                particles[i].vx *= 0.5f;
                particles[i].vy = 0.0f;
            }
            particles[i].life--;
        }
    }
}

void draw_controls_menu_gu(void) {
    draw_rect(32, 18, 416, 236, RGBA(14, 17, 28, 242));
    draw_rect(32, 18, 416, 3, RGBA(255, 200, 40, 255));
    draw_rect(32, 251, 416, 3, RGBA(255, 200, 40, 255));

    draw_text(95, 28, "COMANDOS - GORILLA PULL", 2.0f, RGBA(255, 215, 50, 255));

    draw_text(48, 54, "ANALOGICO / D-PAD : MOVER CURSOR", 1.45f, RGBA(235, 240, 250, 255));
    draw_text(48, 74, "X (CRUZ)          : AGARRAR E PUXAR", 1.45f, RGBA(110, 185, 255, 255));
    draw_text(48, 94, "QUADRADO          : GILLA / GORILLA TAG", 1.45f, RGBA(255, 130, 195, 255));
    draw_text(48, 114, "TRIANGULO         : RAGDOLL / ESTATICO", 1.45f, RGBA(120, 235, 155, 255));
    draw_text(48, 134, "CIRCULO           : ONDA DE CHOQUE", 1.45f, RGBA(255, 110, 110, 255));
    draw_text(48, 154, "SELECT            : NIVEL DE FORCA", 1.45f, RGBA(255, 190, 90, 255));
    draw_text(48, 174, "R                 : COR E CHAPEU", 1.45f, RGBA(255, 205, 80, 255));
    draw_text(48, 194, "L                 : CURAR / RESETAR", 1.45f, RGBA(150, 215, 255, 255));

    const char* fLabel = (strengthLevel == 0) ? "FORCA ATUAL: BAIXA" :
                         (strengthLevel == 2) ? "FORCA ATUAL: ALTA" : "FORCA ATUAL: NORMAL";
    draw_text(130, 214, fLabel, 1.45f, RGBA(255, 225, 95, 255));
    draw_text(112, 232, "APERTE START PARA FECHAR", 1.5f, RGBA(255, 225, 70, 255));
}

void render_scene(void) {
    sceGuStart(GU_DIRECT, list);

    if (skinMode == 0) {
        sceGuClearColor(RGBA(18, 12, 24, 255));
    } else {
        sceGuClearColor(RGBA(45, 78, 52, 255));
    }
    sceGuClear(GU_COLOR_BUFFER_BIT);

    if (skinMode == 0) {
        draw_circle(240.0f, 140.0f, 140.0f, RGBA(82, 14, 22, 255), 28);
        draw_rect(0, SCR_HEIGHT - 14, SCR_WIDTH, 14, RGBA(28, 26, 36, 255));
    } else {
        draw_circle(240.0f, 95.0f, 115.0f, RGBA(72, 115, 75, 255), 28);
        draw_rect(0, SCR_HEIGHT - 14, SCR_WIDTH, 14, RGBA(52, 38, 26, 255));
    }

    unsigned int furCol = (skinMode == 0) ? RGBA(18, 95, 245, 255) : gtagColors[gtagColorIdx];
    unsigned int darkFur = (skinMode == 0) ? RGBA(10, 58, 175, 255) : RGBA(20, 20, 24, 255);
    int segs = (skinMode == 0) ? 24 : 7;

    for (int j = 0; j < NUM_JOINTS; j++) {
        Node* a = &nodes[joints[j].a];
        Node* b = &nodes[joints[j].b];
        if (!joints[j].broken) {
            float dx = b->x - a->x;
            float dy = b->y - a->y;
            float dist = sqrtf(dx*dx + dy*dy);
            if (dist > joints[j].restLen * 1.15f) {
                float prog = (dist - joints[j].restLen) / (joints[j].maxStretch - joints[j].restLen);
                if (prog > 1.0f) prog = 1.0f;
                draw_cheese_pull(a->x, a->y, b->x, b->y, prog);
            }
        } else if (joints[j].breakTimer > 0.0f) {
            draw_cheese_pull(a->x, a->y, b->x, b->y, 1.0f - joints[j].breakTimer);
        }
    }

    int armJoints[4] = {2, 3, 4, 5};
    for (int k = 0; k < 4; k++) {
        int j = armJoints[k];
        if (!joints[j].broken) {
            Node* a = &nodes[joints[j].a];
            Node* b = &nodes[joints[j].b];
            draw_thick_line(a->x, a->y, b->x, b->y, 20.0f, darkFur);
            draw_thick_line(a->x, a->y, b->x, b->y, 16.0f, furCol);
        }
    }

    // Tronco Inferior (no 1) + barriga cinza presa nele
    draw_circle(nodes[1].x, nodes[1].y, nodes[1].radius + 2.0f, darkFur, segs);
    draw_circle(nodes[1].x, nodes[1].y, nodes[1].radius, furCol, segs);
    if (skinMode == 0) {
        draw_circle(nodes[1].x, nodes[1].y + 2.0f, 14.0f, RGBA(155, 160, 168, 255), 20);
    } else {
        draw_circle(nodes[1].x, nodes[1].y + 2.0f, 13.0f, RGBA(175, 178, 182, 255), 6);
    }

    // Tronco Superior (no 0)
    draw_circle(nodes[0].x, nodes[0].y, nodes[0].radius + 2.0f, darkFur, segs);
    draw_circle(nodes[0].x, nodes[0].y, nodes[0].radius, furCol, segs);

    // Cotovelos e Maos (nos 3..6)
    for (int i = 3; i <= 6; i++) {
        draw_circle(nodes[i].x, nodes[i].y, nodes[i].radius + 2.0f, darkFur, segs);
        draw_circle(nodes[i].x, nodes[i].y, nodes[i].radius, furCol, segs);
    }

    // Cabeca (no 2)
    float hx = nodes[2].x;
    float hy = nodes[2].y;
    draw_circle(hx - 22.0f, hy - 2.0f, 7.0f, RGBA(175, 180, 188, 255), segs);
    draw_circle(hx + 22.0f, hy - 2.0f, 7.0f, RGBA(175, 180, 188, 255), segs);
    draw_circle(hx, hy, 24.0f, darkFur, segs);
    draw_circle(hx, hy, 21.5f, furCol, segs);

    if (skinMode == 0) {
        draw_circle(hx - 6.0f, hy - 6.0f, 8.0f, RGBA(245, 245, 250, 255), 18);
        draw_circle(hx + 6.0f, hy - 6.0f, 8.0f, RGBA(245, 245, 250, 255), 18);
        draw_circle(hx - 5.0f, hy - 6.0f, 4.0f, RGBA(12, 12, 16, 255), 14);
        draw_circle(hx + 5.0f, hy - 6.0f, 4.0f, RGBA(12, 12, 16, 255), 14);
        draw_rect(hx - 11.0f, hy + 1.0f, 22.0f, 16.0f, RGBA(175, 180, 188, 255));
        draw_rect(hx - 8.0f, hy + 4.0f, 16.0f, 11.0f, RGBA(22, 14, 18, 255));
    } else {
        draw_rect(hx - 13.0f, hy - 10.0f, 26.0f, 11.0f, RGBA(185, 188, 192, 255));
        draw_rect(hx - 8.0f, hy + 1.0f, 16.0f, 15.0f, RGBA(185, 188, 192, 255));
        draw_rect(hx - 10.5f, hy - 8.5f, 7.5f, 7.5f, RGBA(255, 255, 255, 255));
        draw_rect(hx + 3.0f, hy - 8.5f, 7.5f, 7.5f, RGBA(255, 255, 255, 255));
        draw_rect(hx - 8.0f, hy - 6.0f, 4.0f, 4.0f, RGBA(15, 15, 18, 255));
        draw_rect(hx + 4.5f, hy - 6.0f, 4.0f, 4.0f, RGBA(15, 15, 18, 255));
        draw_rect(hx - 5.0f, hy + 10.0f, 10.0f, 2.5f, RGBA(45, 45, 50, 255));
    }

    if (hatMode == 1) {
        Vertex* v = (Vertex*)sceGuGetMemory(3 * sizeof(Vertex));
        v[0].color = RGBA(255, 60, 120, 255); v[0].x = hx;         v[0].y = hy - 44.0f; v[0].z = 0;
        v[1].color = RGBA(255, 210, 40, 255); v[1].x = hx - 12.0f; v[1].y = hy - 20.0f; v[1].z = 0;
        v[2].color = RGBA(60, 200, 255, 255); v[2].x = hx + 12.0f; v[2].y = hy - 20.0f; v[2].z = 0;
        sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 3, 0, v);
    } else if (hatMode == 2) {
        draw_rect(hx - 16.0f, hy - 24.0f, 32.0f, 4.0f, RGBA(25, 25, 30, 255));
        draw_rect(hx - 10.0f, hy - 40.0f, 20.0f, 16.0f, RGBA(35, 35, 42, 255));
        draw_rect(hx - 10.0f, hy - 28.0f, 20.0f, 3.0f, RGBA(200, 30, 45, 255));
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].life > 0) {
            draw_circle(particles[i].x, particles[i].y, particles[i].size, particles[i].color, 8);
        }
    }

    if (shockRadius > 0.0f) {
        draw_circle(shockX, shockY, shockRadius, RGBA(255, 220, 80, 90), 24);
    }

    if (showControls) {
        draw_controls_menu_gu();
    }

    unsigned int curCol = (grabbedNode != -1) ? RGBA(255, 70, 70, 255) : RGBA(255, 235, 90, 255);
    draw_circle(curX, curY, 6.0f, RGBA(20, 20, 25, 255), 12);
    draw_circle(curX, curY, 4.2f, curCol, 12);

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

int main(void) {
    setup_callbacks();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, (void*)0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, (void*)(BUF_WIDTH * SCR_HEIGHT * 4), BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    reset_gorilla();

    SceCtrlData pad;
    unsigned int oldButtons = 0;

    while (1) {
        sceCtrlReadBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~oldButtons;

        if (pressed & PSP_CTRL_START) {
            showControls = !showControls;
            grabbedNode = -1;
        }

        if (!showControls) {
            float spd = get_pull_speed();
            float ax = ((float)pad.Lx - 128.0f) / 128.0f;
            float ay = ((float)pad.Ly - 128.0f) / 128.0f;
            if (fabsf(ax) > 0.18f) curX += ax * spd;
            if (fabsf(ay) > 0.18f) curY += ay * spd;
            if (pad.Buttons & PSP_CTRL_LEFT)  curX -= spd * 0.8f;
            if (pad.Buttons & PSP_CTRL_RIGHT) curX += spd * 0.8f;
            if (pad.Buttons & PSP_CTRL_UP)    curY -= spd * 0.8f;
            if (pad.Buttons & PSP_CTRL_DOWN)  curY += spd * 0.8f;

            if (curX < 6.0f) curX = 6.0f;
            if (curX > SCR_WIDTH - 6.0f) curX = SCR_WIDTH - 6.0f;
            if (curY < 6.0f) curY = 6.0f;
            if (curY > SCR_HEIGHT - 6.0f) curY = SCR_HEIGHT - 6.0f;

            if (pad.Buttons & PSP_CTRL_CROSS) {
                if (grabbedNode == -1) {
                    float bestDist = 36.0f;
                    for (int i = 1; i < NUM_NODES; i++) {
                        float dx = nodes[i].x - curX;
                        float dy = nodes[i].y - curY;
                        float d = sqrtf(dx*dx + dy*dy);
                        if (d < bestDist) {
                            bestDist = d;
                            grabbedNode = i;
                        }
                    }
                }
            } else {
                grabbedNode = -1;
            }

            if (pressed & PSP_CTRL_SQUARE) {
                skinMode = 1 - skinMode;
            }

            if (pressed & PSP_CTRL_TRIANGLE) {
                ragdollMode = 1 - ragdollMode;
            }

            if (pressed & PSP_CTRL_SELECT) {
                strengthLevel = (strengthLevel + 1) % 3;
                update_stretch_limits();
            }

            if (pressed & PSP_CTRL_CIRCLE) {
                shockX = curX;
                shockY = curY;
                shockRadius = 8.0f;
                float impulse = (strengthLevel == 0) ? 12.0f : (strengthLevel == 2) ? 26.0f : 18.0f;
                for (int i = 1; i < NUM_NODES; i++) {
                    float dx = nodes[i].x - curX;
                    float dy = nodes[i].y - curY;
                    float d = sqrtf(dx*dx + dy*dy);
                    if (d < 85.0f && d > 0.1f) {
                        nodes[i].oldX -= (dx / d) * impulse;
                        nodes[i].oldY -= (dy / d) * impulse - 6.0f;
                    }
                }
            }

            if (pressed & PSP_CTRL_RTRIGGER) {
                if (skinMode == 1) {
                    gtagColorIdx = (gtagColorIdx + 1) % 4;
                }
                hatMode = (hatMode + 1) % 3;
            }

            if (pressed & PSP_CTRL_LTRIGGER) {
                reset_gorilla();
            }
        }

        oldButtons = pad.Buttons;
        update_physics();
        render_scene();
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
