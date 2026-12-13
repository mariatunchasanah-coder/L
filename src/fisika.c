#include "fisika.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

/* ===================== 1) Util dasar ===================== */

static void errF(const char* fmt, const char* extra) {
    fprintf(stderr, "*** FISIKA: ");
    fprintf(stderr, fmt, extra);
    fprintf(stderr, " ***\n");
}

static int checkNums(const char* fn, Value* args, int argc, int nNum) {
    if (argc < nNum) {
        fprintf(stderr, "*** FISIKA: %s butuh minimal %d argumen, tapi hanya diberi %d ***\n", fn, nNum, argc);
        return 0;
    }
    for (int i = 0; i < nNum; i++) {
        if (args[i].type != 0) {
            fprintf(stderr, "*** FISIKA: %s: argumen ke-%d harus berupa angka ***\n", fn, i + 1);
            return 0;
        }
    }
    return 1;
}

#define NEED_NUMS(n) do { if (!checkNums(name, args, argc, (n))) { *outResult = makeNumber(0); return 1; } } while (0)
#define BOOLV(x) makeNumber((x) ? 1 : 0)

static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ===================== 2) Fungsi geometri/tabrakan tanpa state =====================
   Semua fungsi di bagian ini murni (tidak menyimpan apa pun), jadi bisa
   dipakai langsung tanpa sistem Tubuh kalau mau cek tabrakan manual. */

static int aabbOverlap(double x1,double y1,double w1,double h1,double x2,double y2,double w2,double h2) {
    return (x1 < x2 + w2) && (x1 + w1 > x2) && (y1 < y2 + h2) && (y1 + h1 > y2);
}
static int circleOverlap(double cx1,double cy1,double r1,double cx2,double cy2,double r2) {
    double dx = cx2 - cx1, dy = cy2 - cy1;
    double rr = r1 + r2;
    return (dx*dx + dy*dy) <= rr*rr;
}
static int boxCircleOverlap(double x,double y,double w,double h,double cx,double cy,double r) {
    double nx = clampd(cx, x, x + w);
    double ny = clampd(cy, y, y + h);
    double dx = cx - nx, dy = cy - ny;
    return (dx*dx + dy*dy) <= r*r;
}

/* ===================== 3) Dunia fisika & sistem Tubuh ===================== */

#define MAX_TUBUH   512
#define MAX_KONTAK  16
#define TIPE_KOTAK     0
#define TIPE_LINGKARAN 1

typedef struct {
    int aktif;
    int tipe;             /* TIPE_KOTAK atau TIPE_LINGKARAN */
    double x, y;           /* kotak: pojok kiri-atas; lingkaran: pusat */
    double w, h;           /* kotak: lebar/tinggi. lingkaran: w = radius (h tak dipakai) */
    double vx, vy;
    double pantulan;       /* restitusi 0..1 */
    double gesekan;        /* 0..1, dipakai saat diTanah */
    int statis;            /* 1 = tidak digerakkan gravitasi/tabrakan (lantai, dinding, dst) */
    int diTanah;           /* dihitung ulang tiap PerbaruiFisika */
    int kena[MAX_KONTAK];
    int kenaCount;
} Tubuh;

static Tubuh g_tubuh[MAX_TUBUH];
static int   g_tubuhHigh = 0;   /* 1 + index tertinggi yang pernah dipakai, buat batas loop */

static double g_gravX = 0.0, g_gravY = 980.0;  /* piksel/detik^2, default mirip gravitasi bumi dalam skala game */

static int tubuhAlokBaru(void) {
    for (int i = 0; i < MAX_TUBUH; i++) {
        if (!g_tubuh[i].aktif) {
            if (i + 1 > g_tubuhHigh) g_tubuhHigh = i + 1;
            return i;
        }
    }
    return -1;
}

/* id skrip = index + 1 (0 = gagal/tidak valid), konsisten dengan
   konvensi id di graphics.c (MuatGambar, MuatFont, dst). */
static Tubuh* tubuhGet(const char* fn, Value idVal) {
    if (idVal.type != 0) { errF("%s: id harus berupa angka (hasil dari TubuhKotak/TubuhLingkaran).%s", fn); return NULL; }
    int idx = (int)idVal.num - 1;
    if (idx < 0 || idx >= MAX_TUBUH || !g_tubuh[idx].aktif) {
        fprintf(stderr, "*** FISIKA: %s: id tubuh %d tidak valid (sudah dihapus / belum pernah dibuat) ***\n", fn, (int)idVal.num);
        return NULL;
    }
    return &g_tubuh[idx];
}

static void resolvePair(Tubuh* a, int ia, Tubuh* b, int ib) {
    if (a->statis && b->statis) return;

    double nx = 0, ny = 0;   /* normal, mengarah dari b ke a */
    double depth = 0;
    int ada = 0;

    if (a->tipe == TIPE_KOTAK && b->tipe == TIPE_KOTAK) {
        if (!aabbOverlap(a->x,a->y,a->w,a->h, b->x,b->y,b->w,b->h)) return;
        double overlapX = fmin(a->x + a->w, b->x + b->w) - fmax(a->x, b->x);
        double overlapY = fmin(a->y + a->h, b->y + b->h) - fmax(a->y, b->y);
        double acx = a->x + a->w/2, acy = a->y + a->h/2;
        double bcx = b->x + b->w/2, bcy = b->y + b->h/2;
        if (overlapX < overlapY) { nx = (acx < bcx) ? -1 : 1; ny = 0; depth = overlapX; }
        else                     { nx = 0; ny = (acy < bcy) ? -1 : 1; depth = overlapY; }
        ada = 1;
    } else if (a->tipe == TIPE_LINGKARAN && b->tipe == TIPE_LINGKARAN) {
        double dx = a->x - b->x, dy = a->y - b->y;
        double dist = sqrt(dx*dx + dy*dy);
        double rr = a->w + b->w;
        if (dist >= rr || dist < 1e-9) { if (dist >= rr) return; dx = 1; dy = 0; dist = 1e-9; }
        nx = dx/dist; ny = dy/dist; depth = rr - dist; ada = 1;
    } else {
        /* satu kotak, satu lingkaran -- urutkan supaya k = kotak, c = lingkaran */
        Tubuh* k = (a->tipe == TIPE_KOTAK) ? a : b;
        Tubuh* c = (a->tipe == TIPE_KOTAK) ? b : a;
        double closeX = clampd(c->x, k->x, k->x + k->w);
        double closeY = clampd(c->y, k->y, k->y + k->h);
        double dx = c->x - closeX, dy = c->y - closeY;
        double dist = sqrt(dx*dx + dy*dy);
        if (dist >= c->w) return;
        double ddx, ddy;
        if (dist < 1e-9) { ddx = 0; ddy = -1; dist = 1e-9; } else { ddx = dx/dist; ddy = dy/dist; }
        depth = c->w - dist;
        /* normal dihitung mengarah dari b ke a secara konsisten di bawah */
        if (a->tipe == TIPE_LINGKARAN) { nx = ddx; ny = ddy; } else { nx = -ddx; ny = -ddy; }
        ada = 1;
    }
    if (!ada || depth <= 0) return;

    double invA = a->statis ? 0.0 : 1.0;
    double invB = b->statis ? 0.0 : 1.0;
    double totalInv = invA + invB;
    if (totalInv <= 0) return;

    /* koreksi posisi (MTV), dibagi sesuai mobilitas masing-masing */
    a->x += nx * depth * (invA / totalInv);
    a->y += ny * depth * (invA / totalInv);
    b->x -= nx * depth * (invB / totalInv);
    b->y -= ny * depth * (invB / totalInv);

    /* impuls kecepatan sepanjang normal */
    double rvx = b->vx - a->vx, rvy = b->vy - a->vy;
    double rvn = rvx * nx + rvy * ny;
    if (rvn < 0) {
        double e = (a->pantulan + b->pantulan) / 2.0;
        double j = -(1.0 + e) * rvn / totalInv;
        a->vx -= j * nx * invA; a->vy -= j * ny * invA;
        b->vx += j * nx * invB; b->vy += j * ny * invB;
    }

    /* tandai "di tanah": a didorong ke arah +n, b didorong ke arah -n (lihat
       koreksi posisi di atas). Tubuh "di tanah" kalau arah dorongannya ke
       ATAS (artinya ada sesuatu yang menahan dari bawah). */
    if (ny < -0.5 && !a->statis) a->diTanah = 1;
    if (ny >  0.5 && !b->statis) b->diTanah = 1;

    if (a->kenaCount < MAX_KONTAK) a->kena[a->kenaCount++] = ib + 1;
    if (b->kenaCount < MAX_KONTAK) b->kena[b->kenaCount++] = ia + 1;
}

/* ===================== 4) Dispatch builtin ===================== */

int tryFisikaBuiltin(const char* name, Value* args, int argc, Value* outResult) {

    if (strcmp(name, "Gravitasi") == 0) {
        NEED_NUMS(2);
        g_gravX = args[0].num; g_gravY = args[1].num;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhKotak") == 0) {
        /* TubuhKotak(x,y,w,h [,statis]) -> id (0 = gagal, kehabisan slot) */
        NEED_NUMS(4);
        int idx = tubuhAlokBaru();
        if (idx < 0) { errF("TubuhKotak: sudah mencapai batas %d tubuh sekaligus.%s", ""); *outResult = makeNumber(0); return 1; }
        Tubuh* t = &g_tubuh[idx];
        memset(t, 0, sizeof(*t));
        t->aktif = 1; t->tipe = TIPE_KOTAK;
        t->x = args[0].num; t->y = args[1].num; t->w = args[2].num; t->h = args[3].num;
        t->pantulan = 0.0; t->gesekan = 0.1;
        t->statis = (argc >= 5) ? truthy(args[4]) : 0;
        *outResult = makeNumber(idx + 1); return 1;
    }

    if (strcmp(name, "TubuhLingkaran") == 0) {
        /* TubuhLingkaran(cx,cy,r [,statis]) -> id */
        NEED_NUMS(3);
        int idx = tubuhAlokBaru();
        if (idx < 0) { errF("TubuhLingkaran: sudah mencapai batas %d tubuh sekaligus.%s", ""); *outResult = makeNumber(0); return 1; }
        Tubuh* t = &g_tubuh[idx];
        memset(t, 0, sizeof(*t));
        t->aktif = 1; t->tipe = TIPE_LINGKARAN;
        t->x = args[0].num; t->y = args[1].num; t->w = args[2].num;
        t->pantulan = 0.0; t->gesekan = 0.1;
        t->statis = (argc >= 4) ? truthy(args[3]) : 0;
        *outResult = makeNumber(idx + 1); return 1;
    }

    if (strcmp(name, "TubuhHapus") == 0) {
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->aktif = 0;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhAda") == 0) {
        if (argc < 1 || args[0].type != 0) { *outResult = BOOLV(0); return 1; }
        int idx = (int)args[0].num - 1;
        *outResult = BOOLV(idx >= 0 && idx < MAX_TUBUH && g_tubuh[idx].aktif);
        return 1;
    }

    if (strcmp(name, "TubuhAturPosisi") == 0) {
        NEED_NUMS(3);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->x = args[1].num; t->y = args[2].num;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhPosisi") == 0) {
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNull(); return 1; }
        Value arr = makeArray();
        arrPush(&arr, makeNumber(t->x));
        arrPush(&arr, makeNumber(t->y));
        *outResult = arr; return 1;
    }

    if (strcmp(name, "TubuhAturKecepatan") == 0) {
        NEED_NUMS(3);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->vx = args[1].num; t->vy = args[2].num;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhKecepatan") == 0) {
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNull(); return 1; }
        Value arr = makeArray();
        arrPush(&arr, makeNumber(t->vx));
        arrPush(&arr, makeNumber(t->vy));
        *outResult = arr; return 1;
    }

    if (strcmp(name, "TubuhDorong") == 0) {
        /* TubuhDorong(id, dvx, dvy) -- tambah langsung ke kecepatan (impuls),
           cocok buat lompat: TubuhDorong(pemain, 0, -500) */
        NEED_NUMS(3);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->vx += args[1].num; t->vy += args[2].num;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhAturPantulan") == 0) {
        NEED_NUMS(2);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->pantulan = clampd(args[1].num, 0, 1);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhAturGesekan") == 0) {
        NEED_NUMS(2);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->gesekan = clampd(args[1].num, 0, 1);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhAturStatis") == 0) {
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        if (!t) { *outResult = makeNumber(0); return 1; }
        t->statis = (argc >= 2) ? truthy(args[1]) : 1;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "TubuhDiTanah") == 0) {
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        *outResult = BOOLV(t && t->diTanah); return 1;
    }

    if (strcmp(name, "TubuhTabrakan") == 0) {
        /* TubuhTabrakan(id) -> larik id tubuh lain yang bersentuhan FRAME INI
           (diisi ulang tiap PerbaruiFisika dipanggil) */
        NEED_NUMS(1);
        Tubuh* t = tubuhGet(name, args[0]);
        Value arr = makeArray();
        if (t) for (int i = 0; i < t->kenaCount; i++) arrPush(&arr, makeNumber(t->kena[i]));
        *outResult = arr; return 1;
    }

    if (strcmp(name, "ResetFisika") == 0) {
        memset(g_tubuh, 0, sizeof(g_tubuh));
        g_tubuhHigh = 0;
        g_gravX = 0.0; g_gravY = 980.0;
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "JumlahTubuh") == 0) {
        int c = 0;
        for (int i = 0; i < g_tubuhHigh; i++) if (g_tubuh[i].aktif) c++;
        *outResult = makeNumber(c); return 1;
    }

    if (strcmp(name, "PerbaruiFisika") == 0) {
        /* PerbaruiFisika(dt) -- dt dalam detik, mis. 1/60. Urutan per frame:
           1) gravitasi + integrasi posisi tiap tubuh dinamis
           2) deteksi & selesaikan semua pasangan tabrakan (MTV + restitusi)
           3) gesekan diterapkan ke tubuh yang diTanah */
        NEED_NUMS(1);
        double dt = args[0].num;

        for (int i = 0; i < g_tubuhHigh; i++) {
            Tubuh* t = &g_tubuh[i];
            if (!t->aktif) continue;
            t->kenaCount = 0;
            t->diTanah = 0;
            if (t->statis) continue;
            t->vx += g_gravX * dt;
            t->vy += g_gravY * dt;
            t->x += t->vx * dt;
            t->y += t->vy * dt;
        }

        for (int i = 0; i < g_tubuhHigh; i++) {
            if (!g_tubuh[i].aktif) continue;
            for (int j = i + 1; j < g_tubuhHigh; j++) {
                if (!g_tubuh[j].aktif) continue;
                resolvePair(&g_tubuh[i], i, &g_tubuh[j], j);
            }
        }

        for (int i = 0; i < g_tubuhHigh; i++) {
            Tubuh* t = &g_tubuh[i];
            if (t->aktif && !t->statis && t->diTanah) t->vx *= (1.0 - t->gesekan);
        }

        *outResult = makeNumber(1); return 1;
    }

    /* ===== fungsi tabrakan tanpa state (bisa dipakai tanpa sistem Tubuh) ===== */

    if (strcmp(name, "TabrakKotak") == 0) {
        NEED_NUMS(8);
        *outResult = BOOLV(aabbOverlap(args[0].num,args[1].num,args[2].num,args[3].num,
                                        args[4].num,args[5].num,args[6].num,args[7].num));
        return 1;
    }
    if (strcmp(name, "TabrakLingkaran") == 0) {
        NEED_NUMS(6);
        *outResult = BOOLV(circleOverlap(args[0].num,args[1].num,args[2].num,
                                          args[3].num,args[4].num,args[5].num));
        return 1;
    }
    if (strcmp(name, "TabrakKotakLingkaran") == 0) {
        NEED_NUMS(7);
        *outResult = BOOLV(boxCircleOverlap(args[0].num,args[1].num,args[2].num,args[3].num,
                                             args[4].num,args[5].num,args[6].num));
        return 1;
    }
    if (strcmp(name, "TitikDiKotak") == 0) {
        NEED_NUMS(6);
        double px=args[0].num, py=args[1].num, x=args[2].num, y=args[3].num, w=args[4].num, h=args[5].num;
        *outResult = BOOLV(px >= x && px <= x+w && py >= y && py <= y+h);
        return 1;
    }
    if (strcmp(name, "TitikDiLingkaran") == 0) {
        NEED_NUMS(5);
        double px=args[0].num, py=args[1].num, cx=args[2].num, cy=args[3].num, r=args[4].num;
        double dx=px-cx, dy=py-cy;
        *outResult = BOOLV(dx*dx+dy*dy <= r*r);
        return 1;
    }

    /* ===== util matematika kecil yang sering kepakai saat bikin game ===== */

    if (strcmp(name, "JarakTitik") == 0) {
        NEED_NUMS(4);
        double dx = args[2].num - args[0].num, dy = args[3].num - args[1].num;
        *outResult = makeNumber(sqrt(dx*dx + dy*dy));
        return 1;
    }
    if (strcmp(name, "SudutTitik") == 0) {
        /* SudutTitik(x1,y1,x2,y2) -> sudut dalam derajat dari titik 1 ke titik 2 */
        NEED_NUMS(4);
        double dx = args[2].num - args[0].num, dy = args[3].num - args[1].num;
        *outResult = makeNumber(atan2(dy, dx) * 180.0 / M_PI);
        return 1;
    }
    if (strcmp(name, "Lerp") == 0) {
        NEED_NUMS(3);
        double a = args[0].num, b = args[1].num, t = args[2].num;
        *outResult = makeNumber(a + (b - a) * t);
        return 1;
    }
    if (strcmp(name, "Batasi") == 0) {
        /* Batasi(nilai, min, maks) -- clamp */
        NEED_NUMS(3);
        *outResult = makeNumber(clampd(args[0].num, args[1].num, args[2].num));
        return 1;
    }

    return 0;
}
