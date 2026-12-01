/* battle-weapon-ps1 - dibuat oleh hidraneseiei21
 * Game "lane defense" bergaya Battle Cats tapi tema senjata/robot militer
 * untuk PS1: unit berjalan otomatis di satu jalur menuju base musuh, pemain
 * mengeluarkan unit pakai resource yang bertambah otomatis, menang kalau
 * base musuh hancur duluan.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <psxgpu.h>
#include <psxpad.h>
#include <psxapi.h>

#define SCREEN_W 320
#define SCREEN_H 240
#define OT_LEN   8
#define BUFFER_LEN 65536

typedef struct {
    DISPENV  disp;
    DRAWENV  draw;
    uint32_t ot[OT_LEN];
    uint8_t  buf[BUFFER_LEN];
} RenderBuffer;

static RenderBuffer buffers[2];
static uint8_t     *nextpri;
static int          active;

enum { L_UI = 0, L_FX = 1, L_UNIT = 2, L_BASE = 3, L_LANE = 4, L_BG = 5 };

static void *primAlloc(int size) {
    uint8_t *base = buffers[active].buf;
    if (nextpri + size > base + BUFFER_LEN) return NULL;
    void *p = nextpri;
    nextpri += size;
    return p;
}

static int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static void rect(int layer, int x, int y, int w, int h, int r, int g, int b) {
    TILE *t = (TILE *)primAlloc(sizeof(TILE));
    if (!t) return;
    setTile(t);
    setXY0(t, x, y);
    setWH(t, w, h);
    setRGB0(t, clamp255(r), clamp255(g), clamp255(b));
    addPrim(&buffers[active].ot[layer], t);
}

static void tri(int layer,
                int x0, int y0, int r0, int g0, int b0,
                int x1, int y1, int r1, int g1, int b1,
                int x2, int y2, int r2, int g2, int b2) {
    POLY_G3 *p = (POLY_G3 *)primAlloc(sizeof(POLY_G3));
    if (!p) return;
    setPolyG3(p);
    setXY3(p, x0, y0, x1, y1, x2, y2);
    setRGB0(p, clamp255(r0), clamp255(g0), clamp255(b0));
    setRGB1(p, clamp255(r1), clamp255(g1), clamp255(b1));
    setRGB2(p, clamp255(r2), clamp255(g2), clamp255(b2));
    addPrim(&buffers[active].ot[layer], p);
}

static void initVideo(void) {
    ResetGraph(0);
    SetDefDispEnv(&buffers[0].disp, 0, 0,        SCREEN_W, SCREEN_H);
    SetDefDrawEnv(&buffers[0].draw, 0, SCREEN_H, SCREEN_W, SCREEN_H);
    SetDefDispEnv(&buffers[1].disp, 0, SCREEN_H, SCREEN_W, SCREEN_H);
    SetDefDrawEnv(&buffers[1].draw, 0, 0,        SCREEN_W, SCREEN_H);
    for (int i = 0; i < 2; i++) {
        setRGB0(&buffers[i].draw, 20, 25, 45);
        buffers[i].draw.isbg = 1;
        buffers[i].draw.dtd  = 1;
    }
    active = 0;
    PutDispEnv(&buffers[0].disp);
    PutDrawEnv(&buffers[0].draw);
    SetDispMask(1);
}

static void flip(void) {
    DrawSync(0);
    VSync(0);
    PutDispEnv(&buffers[active].disp);
    PutDrawEnv(&buffers[active].draw);
    DrawOTag(&buffers[active].ot[OT_LEN - 1]);
    active ^= 1;
    ClearOTagR(buffers[active].ot, OT_LEN);
    nextpri = buffers[active].buf;
}

static uint8_t padbuf[2][34];

/* ---------- Sistem inti (gaya lane-defense Battle Cats) ---------- */
#define LANE_Y      130      /* ketinggian lajur tempat unit berjalan */
#define LANE_H      30
#define BASE_W      20
#define BASE_HP_MAX 1000
#define MAX_UNITS   24       /* total unit aktif kedua sisi */

/* [BALANCE] Tiap tipe unit: biaya, cooldown spawn, HP, damage, jarak serang,
   kecepatan jalan, dan warna. Desain dasar Battle Cats: murah&cepat vs
   mahal&kuat, ada trade-off jelas. */
typedef struct {
    const char *name;
    int cost;
    int cooldown;     /* frame sebelum bisa spawn tipe ini lagi */
    int hp;
    int dmg;
    int range;         /* jarak serang dalam piksel */
    int atkCooldown;   /* frame antar serangan */
    int speed;          /* piksel per frame saat jalan */
    int r, g, b;
} UnitDef;

enum { U_GRUNT = 0, U_TANK, U_SNIPER, U_BRAWLER, NUM_UNIT_TYPES };

static const UnitDef unitDefs[NUM_UNIT_TYPES] = {
    /* name      cost cd   hp  dmg range atkCd spd  r    g    b */
    { "GRUNT",   15,  40,  30,  5,  14,   30,  1, 230, 210, 80  },
    { "TANK",    40,  90, 150, 10,  14,   45,  1,  90, 140, 230 },
    { "SNIPER",  30,  70,  20, 18,  60,   55,  1, 220,  90, 200 },
    { "BRAWLER", 25,  55,  60, 14,  16,   25,  1, 230, 110, 60  },
};

typedef struct {
    int alive;
    int type;
    int side;        /* 0 = pemain (jalan ke kanan), 1 = musuh (jalan ke kiri) */
    int x;            /* posisi horizontal di lajur */
    int hp;
    int atkTimer;     /* countdown sebelum bisa menyerang lagi */
    int flashTimer;   /* efek kena hit (flash putih singkat) */
} Unit;

static Unit units[MAX_UNITS];

static int playerMoney = 50;
static int enemyMoney  = 999999;   /* musuh AI tidak dibatasi uang, dibatasi cooldown & timer */
static int playerBaseHP = BASE_HP_MAX;
static int enemyBaseHP  = BASE_HP_MAX;
static int playerCooldown[NUM_UNIT_TYPES];   /* cooldown spawn per tipe, sisi pemain */
static int enemySpawnTimer = 120;             /* AI musuh: countdown sampai spawn berikutnya */
static int gameOver = 0;        /* 0 = berjalan, 1 = menang, 2 = kalah */


/* Cari slot unit kosong & aktifkan. side 0 = pemain (spawn di kiri, x kecil),
   side 1 = musuh (spawn di kanan, x besar). Return 1 bila berhasil. */
static int spawnUnit(int type, int side) {
    for (int i = 0; i < MAX_UNITS; i++) {
        if (units[i].alive) continue;
        units[i].alive = 1;
        units[i].type = type;
        units[i].side = side;
        units[i].x = side == 0 ? BASE_W + 4 : SCREEN_W - BASE_W - 6;
        units[i].hp = unitDefs[type].hp;
        units[i].atkTimer = 0;
        units[i].flashTimer = 0;
        return 1;
    }
    return 0;
}

/* Cari musuh terdekat di depan unit (searah jalan) dalam jangkauan range.
   Return index unit lawan, atau -1 bila tidak ada / base yang jadi target. */
static int findTargetInRange(int idx) {
    const Unit *u = &units[idx];
    int best = -1, bestDist = 999999;
    for (int j = 0; j < MAX_UNITS; j++) {
        if (j == idx || !units[j].alive) continue;
        if (units[j].side == u->side) continue;   /* bukan lawan */
        int dist = units[j].x - u->x;
        if (u->side == 1) dist = -dist;   /* musuh jalan ke kiri, balik tanda */
        if (dist < 0) continue;           /* lawan di belakang, bukan di depan */
        if (dist <= unitDefs[u->type].range && dist < bestDist) { bestDist = dist; best = j; }
    }
    return best;
}

static void updateUnits(void) {
    for (int i = 0; i < MAX_UNITS; i++) {
        Unit *u = &units[i];
        if (!u->alive) continue;
        if (u->flashTimer > 0) u->flashTimer--;
        if (u->atkTimer > 0) u->atkTimer--;

        int target = findTargetInRange(i);
        if (target >= 0) {
            /* ada lawan dalam jangkauan: diam & serang, tidak jalan maju */
            if (u->atkTimer == 0) {
                units[target].hp -= unitDefs[u->type].dmg;
                units[target].flashTimer = 6;
                u->atkTimer = unitDefs[u->type].atkCooldown;
                if (units[target].hp <= 0) units[target].alive = 0;
            }
            continue;
        }

        /* cek apakah sudah sampai base lawan: side 0 menuju base kanan,
           side 1 menuju base kiri */
        int reachedBase = (u->side == 0 && u->x >= SCREEN_W - BASE_W - 6) ||
                           (u->side == 1 && u->x <= BASE_W + 4);
        if (reachedBase) {
            if (u->atkTimer == 0) {
                if (u->side == 0) enemyBaseHP  -= unitDefs[u->type].dmg;
                else              playerBaseHP -= unitDefs[u->type].dmg;
                u->atkTimer = unitDefs[u->type].atkCooldown;
            }
            continue;
        }

        /* jalan maju sesuai arah sisi */
        u->x += (u->side == 0) ? unitDefs[u->type].speed : -unitDefs[u->type].speed;
    }

    if (playerBaseHP <= 0 && !gameOver) gameOver = 2;
    if (enemyBaseHP  <= 0 && !gameOver) gameOver = 1;
}

static void drawUnit(const Unit *u) {
    const UnitDef *d = &unitDefs[u->type];
    int y = LANE_Y + LANE_H / 2;
    int flashed = u->flashTimer > 0;
    int r = flashed ? 255 : d->r, g = flashed ? 255 : d->g, b = flashed ? 255 : d->b;
    /* kotak badan + segitiga arah hadap (kiri utk musuh, kanan utk pemain) */
    rect(L_UNIT, u->x - 5, y - 7, 10, 14, r, g, b);
    if (u->side == 0)
        tri(L_UNIT, u->x + 5, y - 7, r, g, b, u->x + 5, y + 7, r, g, b, u->x + 9, y, r, g, b);
    else
        tri(L_UNIT, u->x - 5, y - 7, r, g, b, u->x - 5, y + 7, r, g, b, u->x - 9, y, r, g, b);
    /* bar HP kecil di atas unit */
    int hpw = 10 * u->hp / d->hp; if (hpw < 0) hpw = 0; if (hpw > 10) hpw = 10;
    rect(L_UNIT, u->x - 5, y - 12, 10, 2, 40, 40, 40);
    rect(L_UNIT, u->x - 5, y - 12, hpw, 2, 80, 220, 90);
}

static uint16_t prevBtn = 0xFFFF;

static int pressed(uint16_t btn, uint16_t mask) {
    return !(btn & mask) && (prevBtn & mask);
}

static int readPad0(uint16_t *btn) {
    PADTYPE *pad = (PADTYPE *)padbuf[0];
    if (pad->stat != 0) { *btn = 0xFFFF; return 0; }
    *btn = pad->btn;
    return 1;
}

/* Strip pemilihan unit di bagian bawah layar: 4 slot, kursor geser D-Pad
   kiri/kanan, highlight slot yang dipilih, redupkan slot yang belum
   terjangkau uang/masih cooldown supaya pemain tahu kenapa tidak bisa pakai. */
static void drawUnitStrip(int cursor) {
    int slotW = SCREEN_W / NUM_UNIT_TYPES;
    rect(L_UI, 0, SCREEN_H - 36, SCREEN_W, 36, 15, 18, 30);
    for (int i = 0; i < NUM_UNIT_TYPES; i++) {
        const UnitDef *d = &unitDefs[i];
        int sx = i * slotW;
        int affordable = (playerMoney >= d->cost) && (playerCooldown[i] == 0);
        int dim = affordable ? 0 : 1;
        int sel = (i == cursor);
        rect(L_UI, sx + 2, SCREEN_H - 34, slotW - 4, 32, sel ? 70 : 30, sel ? 90 : 34, sel ? 140 : 48);
        rect(L_UI, sx + 6, SCREEN_H - 30, 10, 10, dim ? d->r / 3 : d->r, dim ? d->g / 3 : d->g, dim ? d->b / 3 : d->b);
        if (playerCooldown[i] > 0) {
            int cw = (slotW - 12) * playerCooldown[i] / d->cooldown;
            rect(L_UI, sx + 6, SCREEN_H - 16, slotW - 12, 3, 60, 60, 70);
            rect(L_UI, sx + 6, SCREEN_H - 16, cw,          3, 220, 90, 90);
        }
    }
}

static void drawBaseHP(void) {
    int w = 80;
    int pw = w * playerBaseHP / BASE_HP_MAX; if (pw < 0) pw = 0;
    int ew = w * enemyBaseHP  / BASE_HP_MAX; if (ew < 0) ew = 0;
    rect(L_UI, 8, 8, w, 6, 40, 40, 50);
    rect(L_UI, 8, 8, pw, 6, 70, 170, 230);
    rect(L_UI, SCREEN_W - 8 - w, 8, w, 6, 40, 40, 50);
    rect(L_UI, SCREEN_W - 8 - w, 8, ew, 6, 230, 80, 80);
}

int main(void) {
    initVideo();
    InitPAD(padbuf[0], 34, padbuf[1], 34);
    StartPAD();
    ChangeClearPAD(0);

    FntLoad(960, 0);
    int fntTop = FntOpen(8,  18, SCREEN_W - 16, 16, 0, 64);
    int fntMid = FntOpen(60, 100, SCREEN_W - 120, 40, 0, 96);

    ClearOTagR(buffers[0].ot, OT_LEN);
    nextpri = buffers[0].buf;

    srand(VSync(-1));

    int frame = 0;
    int cursor = 0;
    int moneyAccum = 0;   /* akumulator supaya uang bertambah 1/detik, bukan per frame */

    while (1) {
        uint16_t btn;
        readPad0(&btn);

        if (!gameOver) {
            /* --- input pemain: pilih & spawn unit --- */
            if (pressed(btn, PAD_LEFT))  cursor = (cursor + NUM_UNIT_TYPES - 1) % NUM_UNIT_TYPES;
            if (pressed(btn, PAD_RIGHT)) cursor = (cursor + 1) % NUM_UNIT_TYPES;
            if (pressed(btn, PAD_CROSS)) {
                const UnitDef *d = &unitDefs[cursor];
                if (playerMoney >= d->cost && playerCooldown[cursor] == 0) {
                    if (spawnUnit(cursor, 0)) {
                        playerMoney -= d->cost;
                        playerCooldown[cursor] = d->cooldown;
                    }
                }
            }

            /* --- resource otomatis: +1 uang tiap 60 frame (~1 detik @60fps) --- */
            moneyAccum++;
            if (moneyAccum >= 60) { moneyAccum = 0; playerMoney += 3; }
            for (int i = 0; i < NUM_UNIT_TYPES; i++)
                if (playerCooldown[i] > 0) playerCooldown[i]--;

            /* --- AI musuh: spawn unit acak secara berkala, makin cepat seiring waktu --- */
            if (--enemySpawnTimer <= 0) {
                int type = rand() % NUM_UNIT_TYPES;
                spawnUnit(type, 1);
                int minInterval = 50;
                int interval = 140 - frame / 300;    /* makin lama makin sering spawn */
                if (interval < minInterval) interval = minInterval;
                enemySpawnTimer = interval;
            }

            updateUnits();
        } else {
            if (pressed(btn, PAD_START)) {
                /* restart */
                for (int i = 0; i < MAX_UNITS; i++) units[i].alive = 0;
                playerMoney = 50; playerBaseHP = BASE_HP_MAX; enemyBaseHP = BASE_HP_MAX;
                for (int i = 0; i < NUM_UNIT_TYPES; i++) playerCooldown[i] = 0;
                enemySpawnTimer = 120;
                gameOver = 0;
                frame = 0;
            }
        }
        prevBtn = btn;

        /* ---------- gambar ---------- */
        rect(L_BG,   0, 0,   SCREEN_W, 120, 20, 25, 45);
        rect(L_BG,   0, 160, SCREEN_W, 80,  15, 18, 30);
        rect(L_LANE, 0, 120, SCREEN_W, 40, 40, 70, 40);

        rect(L_BASE, 4,   126, BASE_W, 28, 60, 160, 230);
        rect(L_BASE, SCREEN_W - BASE_W - 4, 126, BASE_W, 28, 230, 70, 70);

        for (int i = 0; i < MAX_UNITS; i++)
            if (units[i].alive) drawUnit(&units[i]);

        drawBaseHP();
        if (!gameOver) drawUnitStrip(cursor);

        FntPrint(fntTop, "BATTLE WEAPON   MONEY %d", playerMoney);
        FntFlush(fntTop);

        if (gameOver == 1) { FntPrint(fntMid, "YOU WIN!\nPRESS START"); FntFlush(fntMid); }
        else if (gameOver == 2) { FntPrint(fntMid, "YOU LOSE\nPRESS START"); FntFlush(fntMid); }
        else { FntPrint(fntMid, ""); FntFlush(fntMid); }

        flip();
        frame++;
        if (frame > 999999) frame = 0;
    }
    return 0;
}
