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
    int partType; // 0=torso, 1=head, 2=elbowL, 3=handL, 4=elbowR, 5=handR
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

#define NUM_NODES 6
#define NUM_JOINTS 5
#define MAX_PARTICLES 160

Node nodes[NUM_NODES];
Joint joints[NUM_JOINTS];
Particle particles[MAX_PARTICLES];

int skinMode = 0;      // 0 = Gilla VR, 1 = Gorilla Tag
int ragdollMode = 1;   // 1 = Ragdoll Fixo, 0 = Estatico
int gtagColorIdx = 0;  // 0=Preto, 1=Roxo, 2=Azul, 3=Laranja
int hatMode = 0;       // 0=Nenhum, 1=Festa, 2=Cartola
int showControls = 0;  // Menu de comandos ao apertar START
int grabbedNode = -1;

float curX = 240.0f, curY = 136.0f;
float shockX = 0.0f, shockY = 0.0f, shockRadius = 0.0f;
float animTime = 0.0f;

// Cores ABGR (formato nativo PSP GU)
#define RGBA(r,g,b,a) (((a)<<24)|((b)<<16)|((g)<<8)|(r))

unsigned int gtagColors[4] = {
    RGBA(34, 34, 38, 255),
    RGBA(118, 42, 185, 255),
    RGBA(30, 110, 220, 255),
    RGBA(225, 115, 25, 255)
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
            particles[i].color = (rand() % 2 == 0) ? RGBA(210, 15, 25, 255) : RGBA(150, 5, 12, 255);
            particles[i].life = 35 + (rand() % 35);
            count--;
        }
    }
}

void reset_gorilla(void) {
    float cx = 240.0f, cy = 136.0f;
    // Bracos abertos pros lados no estilo Gorilla Tag / Gilla VR
    float coords[NUM_NODES][3] = {
        {cx, cy, 30.0f},                // 0: Torso
        {cx, cy - 46.0f, 22.0f},        // 1: Cabeca
        {cx - 56.0f, cy - 4.0f, 13.0f}, // 2: Cotovelo Esq
        {cx - 90.0f, cy + 20.0f, 15.0f},// 3: Mao Esq
        {cx + 56.0f, cy - 4.0f, 13.0f}, // 4: Cotovelo Dir
        {cx + 90.0f, cy + 20.0f, 15.0f} // 5: Mao Dir
    };

    for (int i = 0; i < NUM_NODES; i++) {
        nodes[i].x = nodes[i].oldX = nodes[i].homeX = coords[i][0];
        nodes[i].y = nodes[i].oldY = nodes[i].homeY = coords[i][1];
        nodes[i].radius = coords[i][2];
        nodes[i].pinned = (i == 0) ? 1 : 0;
        nodes[i].detached = 0;
        nodes[i].partType = i;
    }

    int links[NUM_JOINTS][2] = {{0,1}, {0,2}, {2,3}, {0,4}, {4,5}};
    for (int i = 0; i < NUM_JOINTS; i++) {
        joints[i].a = links[i][0];
        joints[i].b = links[i][1];
        float dx = nodes[links[i][1]].homeX - nodes[links[i][0]].homeX;
        float dy = nodes[links[i][1]].homeY - nodes[links[i][0]].homeY;
        joints[i].restLen = sqrtf(dx*dx + dy*dy);
        joints[i].maxStretch = joints[i].restLen * 2.25f;
        joints[i].broken = 0;
        joints[i].breakTimer = 0.0f;
    }
    grabbedNode = -1;
}

void draw_rect(float x, float y, float w, float h, unsigned int color) {
    Vertex* v = (Vertex*)sceGuGetMemory(2 * sizeof(Vertex));
    v[0].color = color; v[0].x = x;     v[0].y = y;     v[0].z = 0.0f;
    v[1].color = color; v[1].x = x + w; v[1].y = y + h; v[1].z = 0.0f;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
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
    float breathY = sinf(animTime) * 2.2f;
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
            float vx = (nodes[i].x - nodes[i].oldX) * 0.96f;
            float vy = (nodes[i].y - nodes[i].oldY) * 0.96f + 0.35f;
            nodes[i].oldX = nodes[i].x;
            nodes[i].oldY = nodes[i].y;
            nodes[i].x += vx;
            nodes[i].y += vy;

            float floorY = SCR_HEIGHT - 14.0f - nodes[i].radius;
            if (nodes[i].y > floorY) {
                nodes[i].y = floorY;
                nodes[i].oldX = nodes[i].x - vx * 0.75f;
                nodes[i].oldY = nodes[i].y + vy * 0.35f;
            }
            if (nodes[i].x < nodes[i].radius) nodes[i].x = nodes[i].radius;
            if (nodes[i].x > SCR_WIDTH - nodes[i].radius) nodes[i].x = SCR_WIDTH - nodes[i].radius;
        } else if (ragdollMode) {
            // Ragdoll fixo: gravidade leve + mola suave para manter a pose aberta do gorila
            float targetX = nodes[i].homeX;
            float targetY = nodes[i].homeY + breathY;
            float springX = (targetX - nodes[i].x) * 0.08f;
            float springY = (targetY - nodes[i].y) * 0.08f;

            float vx = (nodes[i].x - nodes[i].oldX) * 0.92f + springX;
            float vy = (nodes[i].y - nodes[i].oldY) * 0.92f + 0.14f + springY;
            nodes[i].oldX = nodes[i].x;
            nodes[i].oldY = nodes[i].y;
            nodes[i].x += vx;
            nodes[i].y += vy;

            float floorY = SCR_HEIGHT - 14.0f - nodes[i].radius;
            if (nodes[i].y > floorY) {
                nodes[i].y = floorY;
                nodes[i].oldX = nodes[i].x - vx * 0.7f;
                nodes[i].oldY = nodes[i].y + vy * 0.3f;
            }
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
                if (j == 1) nodes[3].detached = 1;
                if (j == 3) nodes[5].detached = 1;
                spawn_blood((a->x + b->x)*0.5f, (a->y + b->y)*0.5f, 24, 4.5f);
                continue;
            }

            if (ragdollMode || grabbedNode == joints[j].b || a->detached) {
                float diff = (joints[j].restLen - dist) / dist;
                float stiffness = (grabbedNode == joints[j].b) ? 0.35f : 0.5f;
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

void draw_controls_overlay(void) {
    // Fundo escuro semi-transparente
    draw_rect(0, 0, SCR_WIDTH, SCR_HEIGHT, RGBA(10, 12, 18, 210));
    // Caixa principal
    draw_rect(64, 28, 352, 216, RGBA(24, 28, 40, 255));
    draw_rect(64, 28, 352, 4, RGBA(255, 195, 45, 255));
    draw_rect(64, 240, 352, 4, RGBA(255, 195, 45, 255));

    // Lista visual de botoes e indicadores de funcao
    // 1. Analogico / D-Pad -> Mover Mao
    draw_circle(100, 62, 9, RGBA(255, 220, 70, 255), 16);
    draw_rect(120, 56, 260, 12, RGBA(220, 225, 235, 255));

    // 2. X (Cruz) -> Agarrar e Puxar
    draw_circle(100, 90, 9, RGBA(75, 145, 255, 255), 16);
    draw_rect(120, 84, 230, 12, RGBA(220, 55, 75, 255));

    // 3. Quadrado -> Trocar Gilla VR / Gorilla Tag
    draw_rect(91, 110, 18, 18, RGBA(255, 105, 180, 255));
    draw_rect(120, 113, 250, 12, RGBA(60, 165, 255, 255));

    // 4. Triangulo -> Ragdoll Fixo / Estatico
    draw_circle(100, 146, 9, RGBA(65, 215, 130, 255), 16);
    draw_rect(120, 140, 240, 12, RGBA(155, 100, 235, 255));

    // 5. Circulo -> Onda de Choque
    draw_circle(100, 174, 9, RGBA(245, 75, 75, 255), 16);
    draw_rect(120, 168, 210, 12, RGBA(255, 175, 45, 255));

    // 6. R / L -> Cor e Chapeu (R) | Curar/Resetar (L)
    draw_rect(86, 195, 13, 14, RGBA(255, 195, 45, 255));
    draw_rect(102, 195, 13, 14, RGBA(80, 210, 120, 255));
    draw_rect(125, 196, 260, 12, RGBA(180, 190, 205, 255));

    // Rodape: Aperte START para fechar
    draw_rect(140, 218, 200, 10, RGBA(255, 215, 65, 255));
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
        draw_circle(240.0f, 140.0f, 135.0f, RGBA(75, 14, 22, 255), 24);
        draw_rect(0, SCR_HEIGHT - 14, SCR_WIDTH, 14, RGBA(28, 26, 36, 255));
    } else {
        draw_circle(240.0f, 95.0f, 110.0f, RGBA(72, 115, 75, 255), 24);
        draw_rect(0, SCR_HEIGHT - 14, SCR_WIDTH, 14, RGBA(52, 38, 26, 255));
    }

    unsigned int furCol = (skinMode == 0) ? RGBA(18, 95, 245, 255) : gtagColors[gtagColorIdx];
    unsigned int darkFur = (skinMode == 0) ? RGBA(10, 60, 180, 255) : RGBA(20, 20, 24, 255);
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

    int armJoints[4] = {1, 2, 3, 4};
    for (int k = 0; k < 4; k++) {
        int j = armJoints[k];
        if (!joints[j].broken) {
            Node* a = &nodes[joints[j].a];
            Node* b = &nodes[joints[j].b];
            draw_thick_line(a->x, a->y, b->x, b->y, 20.0f, darkFur);
            draw_thick_line(a->x, a->y, b->x, b->y, 16.0f, furCol);
        }
    }

    draw_circle(nodes[0].x, nodes[0].y, 32.0f, darkFur, segs);
    draw_circle(nodes[0].x, nodes[0].y, 29.0f, furCol, segs);
    draw_circle(nodes[0].x, nodes[0].y + 3.0f, 16.0f, RGBA(155, 160, 168, 255), segs);

    for (int i = 2; i <= 5; i++) {
        draw_circle(nodes[i].x, nodes[i].y, nodes[i].radius + 2.0f, darkFur, segs);
        draw_circle(nodes[i].x, nodes[i].y, nodes[i].radius, furCol, segs);
    }

    float hx = nodes[1].x;
    float hy = nodes[1].y;
    draw_circle(hx - 22.0f, hy - 2.0f, 7.0f, RGBA(175, 180, 188, 255), segs);
    draw_circle(hx + 22.0f, hy - 2.0f, 7.0f, RGBA(175, 180, 188, 255), segs);
    draw_circle(hx, hy, 24.0f, darkFur, segs);
    draw_circle(hx, hy, 21.5f, furCol, segs);

    if (skinMode == 0) {
        draw_circle(hx - 6.0f, hy - 6.0f, 7.5f, RGBA(245, 245, 250, 255), 16);
        draw_circle(hx + 6.0f, hy - 6.0f, 7.5f, RGBA(245, 245, 250, 255), 16);
        draw_circle(hx - 5.0f, hy - 6.0f, 3.8f, RGBA(12, 12, 16, 255), 12);
        draw_circle(hx + 5.0f, hy - 6.0f, 3.8f, RGBA(12, 12, 16, 255), 12);
        draw_rect(hx - 11.0f, hy + 1.0f, 22.0f, 16.0f, RGBA(175, 180, 188, 255));
        draw_rect(hx - 8.0f, hy + 4.0f, 16.0f, 11.0f, RGBA(22, 14, 18, 255));
    } else {
        draw_rect(hx - 13.0f, hy - 10.0f, 26.0f, 11.0f, RGBA(185, 188, 192, 255));
        draw_rect(hx - 8.0f, hy + 1.0f, 16.0f, 15.0f, RGBA(185, 188, 192, 255));
        draw_rect(hx - 10.0f, hy - 8.0f, 7.0f, 7.0f, RGBA(255, 255, 255, 255));
        draw_rect(hx + 3.0f, hy - 8.0f, 7.0f, 7.0f, RGBA(255, 255, 255, 255));
        draw_rect(hx - 8.0f, hy - 6.0f, 4.0f, 4.0f, RGBA(15, 15, 18, 255));
        draw_rect(hx + 5.0f, hy - 6.0f, 4.0f, 4.0f, RGBA(15, 15, 18, 255));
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
        draw_controls_overlay();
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

        // START abre ou fecha a lista de comandos
        if (pressed & PSP_CTRL_START) {
            showControls = !showControls;
            grabbedNode = -1;
        }

        if (!showControls) {
            float ax = ((float)pad.Lx - 128.0f) / 128.0f;
            float ay = ((float)pad.Ly - 128.0f) / 128.0f;
            if (fabsf(ax) > 0.18f) curX += ax * 5.2f;
            if (fabsf(ay) > 0.18f) curY += ay * 5.2f;
            if (pad.Buttons & PSP_CTRL_LEFT)  curX -= 4.0f;
            if (pad.Buttons & PSP_CTRL_RIGHT) curX += 4.0f;
            if (pad.Buttons & PSP_CTRL_UP)    curY -= 4.0f;
            if (pad.Buttons & PSP_CTRL_DOWN)  curY += 4.0f;

            if (curX < 6.0f) curX = 6.0f;
            if (curX > SCR_WIDTH - 6.0f) curX = SCR_WIDTH - 6.0f;
            if (curY < 6.0f) curY = 6.0f;
            if (curY > SCR_HEIGHT - 6.0f) curY = SCR_HEIGHT - 6.0f;

            if (pad.Buttons & PSP_CTRL_CROSS) {
                if (grabbedNode == -1) {
                    float bestDist = 34.0f;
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

            if (pressed & PSP_CTRL_CIRCLE) {
                shockX = curX;
                shockY = curY;
                shockRadius = 8.0f;
                for (int i = 1; i < NUM_NODES; i++) {
                    float dx = nodes[i].x - curX;
                    float dy = nodes[i].y - curY;
                    float d = sqrtf(dx*dx + dy*dy);
                    if (d < 85.0f && d > 0.1f) {
                        nodes[i].oldX -= (dx / d) * 18.0f;
                        nodes[i].oldY -= (dy / d) * 18.0f - 6.0f;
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
