#include "grafis3d.h"
#include "graphics.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ===================== 1) Util & vektor ===================== */

#define DEG2RAD   0.017453292519943295
#define NEAR_Z    0.05
#define MAX_MESH  64
#define MAX_TRI_TOTAL  300000L
#define MAX_VERT_TOTAL 600000L

typedef struct { double x, y, z; } V3;
static V3 mk(double x, double y, double z) { V3 r = { x, y, z }; return r; }
static V3 vadd(V3 a, V3 b) { return mk(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 vsub(V3 a, V3 b) { return mk(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 vmul(V3 a, double s) { return mk(a.x * s, a.y * s, a.z * s); }
static double vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 vcross(V3 a, V3 b) { return mk(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static double vlen(V3 a) { return sqrt(vdot(a, a)); }
static V3 vnorm(V3 a) { double l = vlen(a); return l < 1e-12 ? mk(0, 0, 0) : vmul(a, 1.0 / l); }
static V3 vlerp(V3 a, V3 b, double t) { return vadd(a, vmul(vsub(b, a), t)); }

static int clamp255(double v) { return v < 0 ? 0 : (v > 255 ? 255 : (int)v); }

static void err3(const char* fmt, const char* extra) {
    fprintf(stderr, "*** GRAFIS3D: ");
    fprintf(stderr, fmt, extra);
    fprintf(stderr, " ***\n");
}

static int checkNums(const char* fn, Value* args, int argc, int nNum) {
    if (argc < nNum) {
        fprintf(stderr, "*** GRAFIS3D: %s butuh minimal %d argumen, tapi hanya diberi %d ***\n", fn, nNum, argc);
        return 0;
    }
    for (int i = 0; i < nNum; i++) {
        if (args[i].type != 0) {
            fprintf(stderr, "*** GRAFIS3D: %s: argumen ke-%d harus berupa angka ***\n", fn, i + 1);
            return 0;
        }
    }
    return 1;
}
#define NEED_NUMS(n) do { if (!checkNums(name, args, argc, (n))) { *outResult = makeNumber(0); return 1; } } while (0)

/* argumen opsional angka ke-i; kalau ada tapi bukan angka -> def */
static double optNum(Value* args, int argc, int i, double def) {
    return (i < argc && args[i].type == 0) ? args[i].num : def;
}

/* ===================== 2) Mesh ===================== */
/* flag tepi per segitiga: bit0 = tepi a-b, bit1 = b-c, bit2 = c-a.
   Bit 1 = tepi ikut digambar di mode KAWAT (diagonal kotak disembunyikan). */

typedef struct {
    V3* v; int nv;
    int* t; int nt;
    unsigned char* ef;
    int aktif;
} Mesh;

static Mesh g_mesh[MAX_MESH];
static long g_totTri = 0, g_totVert = 0;

typedef struct { V3* v; int nv, cv; int* t; unsigned char* ef; int nt, ct; int fail; } MB;

static int mbV(MB* m, double x, double y, double z) {
    if (m->nv == m->cv) {
        int nc = m->cv ? m->cv * 2 : 64;
        V3* nv = (V3*)realloc(m->v, sizeof(V3) * nc);
        if (!nv) { m->fail = 1; return 0; }
        m->v = nv; m->cv = nc;
    }
    m->v[m->nv] = mk(x, y, z);
    return m->nv++;
}
static void mbT(MB* m, int a, int b, int c, int flags) {
    if (m->nt == m->ct) {
        int nc = m->ct ? m->ct * 2 : 64;
        int* nt = (int*)realloc(m->t, sizeof(int) * 3 * nc);
        if (!nt) { m->fail = 1; return; }
        m->t = nt;
        unsigned char* ne = (unsigned char*)realloc(m->ef, nc);
        if (!ne) { m->fail = 1; return; }
        m->ef = ne; m->ct = nc;
    }
    m->t[m->nt * 3] = a; m->t[m->nt * 3 + 1] = b; m->t[m->nt * 3 + 2] = c;
    m->ef[m->nt] = (unsigned char)flags;
    m->nt++;
}
/* kotak a-b-c-d (urutan melingkar) jadi 2 segitiga, diagonal a-c disembunyikan */
static void mbQuad(MB* m, int a, int b, int c, int d) {
    mbT(m, a, b, c, 3);
    mbT(m, a, c, d, 6);
}
static void mbFree(MB* m) { free(m->v); free(m->t); free(m->ef); memset(m, 0, sizeof(*m)); }

/* Untuk bentuk cembung yang berpusat di titik asal: balik urutan titik
   segitiga yang normalnya menghadap ke dalam, supaya semua sisi depan
   menghadap keluar. Menukar titik 2 dan 3 menukar juga bit tepi 0 <-> 2. */
static void mbFixOutward(MB* m) {
    for (int i = 0; i < m->nt; i++) {
        V3 a = m->v[m->t[i * 3]], b = m->v[m->t[i * 3 + 1]], c = m->v[m->t[i * 3 + 2]];
        V3 n = vcross(vsub(b, a), vsub(c, a));
        V3 cen = vmul(vadd(vadd(a, b), c), 1.0 / 3.0);
        if (vdot(n, cen) < 0) {
            int tmp = m->t[i * 3 + 1]; m->t[i * 3 + 1] = m->t[i * 3 + 2]; m->t[i * 3 + 2] = tmp;
            unsigned char f = m->ef[i];
            m->ef[i] = (unsigned char)((f & 2) | ((f & 1) ? 4 : 0) | ((f & 4) ? 1 : 0));
        }
    }
}

/* serahkan hasil builder ke slot mesh; mengembalikan id (1..64) atau 0 */
static int mbFinish(MB* m, int fixOut) {
    if (m->fail || m->nt == 0 || m->nv == 0) { err3("kehabisan memori membuat mesh.%s", ""); mbFree(m); return 0; }
    if (g_totTri + m->nt > MAX_TRI_TOTAL || g_totVert + m->nv > MAX_VERT_TOTAL) {
        err3("total mesh terlalu besar (batas 300000 segitiga / 600000 titik). Hapus mesh lama dengan Hapus3D().%s", "");
        mbFree(m); return 0;
    }
    int slot = -1;
    for (int i = 0; i < MAX_MESH; i++) if (!g_mesh[i].aktif) { slot = i; break; }
    if (slot < 0) { err3("sudah mencapai batas 64 mesh sekaligus. Hapus yang tak dipakai dengan Hapus3D().%s", ""); mbFree(m); return 0; }
    if (fixOut) mbFixOutward(m);
    g_mesh[slot].v = m->v; g_mesh[slot].nv = m->nv;
    g_mesh[slot].t = m->t; g_mesh[slot].nt = m->nt;
    g_mesh[slot].ef = m->ef; g_mesh[slot].aktif = 1;
    g_totTri += m->nt; g_totVert += m->nv;
    memset(m, 0, sizeof(*m));
    return slot + 1;
}

static Mesh* meshGet(const char* fn, Value v) {
    int id = (v.type == 0) ? (int)v.num : 0;
    if (id < 1 || id > MAX_MESH || !g_mesh[id - 1].aktif) {
        fprintf(stderr, "*** GRAFIS3D: %s: id mesh tidak valid (pakai hasil Kubus3D/Bola3D/MuatOBJ/dst, dan jangan sudah dihapus) ***\n", fn);
        return NULL;
    }
    return &g_mesh[id - 1];
}

static void meshFree(Mesh* m) {
    free(m->v); free(m->t); free(m->ef);
    g_totTri -= m->nt; g_totVert -= m->nv;
    memset(m, 0, sizeof(*m));
}

static int buildKubus(double s) {
    MB m; memset(&m, 0, sizeof(m));
    double h = s / 2;
    int v[8];
    v[0] = mbV(&m, -h, -h, -h); v[1] = mbV(&m,  h, -h, -h);
    v[2] = mbV(&m,  h,  h, -h); v[3] = mbV(&m, -h,  h, -h);
    v[4] = mbV(&m, -h, -h,  h); v[5] = mbV(&m,  h, -h,  h);
    v[6] = mbV(&m,  h,  h,  h); v[7] = mbV(&m, -h,  h,  h);
    mbQuad(&m, v[4], v[5], v[6], v[7]); /* +z */
    mbQuad(&m, v[0], v[1], v[2], v[3]); /* -z */
    mbQuad(&m, v[1], v[5], v[6], v[2]); /* +x */
    mbQuad(&m, v[0], v[3], v[7], v[4]); /* -x */
    mbQuad(&m, v[3], v[2], v[6], v[7]); /* +y */
    mbQuad(&m, v[0], v[1], v[5], v[4]); /* -y */
    return mbFinish(&m, 1);
}

static int buildBola(double r, int seg) {
    MB m; memset(&m, 0, sizeof(m));
    int L = seg / 2; if (L < 2) L = 2;
    int top = mbV(&m, 0, r, 0);
    for (int i = 1; i < L; i++) {
        double phi = M_PI * i / L;
        double y = r * cos(phi), rr = r * sin(phi);
        for (int j = 0; j < seg; j++) {
            double th = 2 * M_PI * j / seg;
            mbV(&m, rr * cos(th), y, rr * sin(th));
        }
    }
    int bot = mbV(&m, 0, -r, 0);
#define RING(i, j) (1 + ((i) - 1) * seg + ((j) % seg))
    for (int j = 0; j < seg; j++) mbT(&m, top, RING(1, j), RING(1, j + 1), 3);
    for (int i = 1; i < L - 1; i++)
        for (int j = 0; j < seg; j++)
            mbQuad(&m, RING(i, j), RING(i, j + 1), RING(i + 1, j + 1), RING(i + 1, j));
    for (int j = 0; j < seg; j++) mbT(&m, bot, RING(L - 1, j + 1), RING(L - 1, j), 3);
#undef RING
    return mbFinish(&m, 1);
}

static int buildSilinder(double r, double h, int seg) {
    MB m; memset(&m, 0, sizeof(m));
    for (int j = 0; j < seg; j++) { double th = 2 * M_PI * j / seg; mbV(&m, r * cos(th),  h / 2, r * sin(th)); }
    for (int j = 0; j < seg; j++) { double th = 2 * M_PI * j / seg; mbV(&m, r * cos(th), -h / 2, r * sin(th)); }
    int ct = mbV(&m, 0,  h / 2, 0);
    int cb = mbV(&m, 0, -h / 2, 0);
    for (int j = 0; j < seg; j++) {
        int j2 = (j + 1) % seg;
        mbQuad(&m, j, j2, seg + j2, seg + j);
        mbT(&m, ct, j, j2, 2);
        mbT(&m, cb, seg + j2, seg + j, 2);
    }
    return mbFinish(&m, 1);
}

static int buildBidang(double w, double d, int n) {
    MB m; memset(&m, 0, sizeof(m));
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++)
            mbV(&m, -w / 2 + w * i / n, 0, d / 2 - d * j / n);
#define P(i, j) ((j) * (n + 1) + (i))
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++)
            mbQuad(&m, P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1));
#undef P
    return mbFinish(&m, 0); /* normal sudah +Y, bukan bentuk cembung */
}

/* Muat Wavefront OBJ: baris "v x y z" dan "f a b c ..." (a, a/b, a/b/c,
   a//c; indeks negatif relatif didukung; poligon dipecah kipas). */
static int loadOBJ(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) { err3("MuatOBJ: tidak bisa membuka file '%s'", path); return 0; }
    MB m; memset(&m, 0, sizeof(m));
    char* line = NULL; size_t cap = 0;
    int ok = 1, lineNo = 0;
    while (ok && getline(&line, &cap, f) >= 0) {
        lineNo++;
        char* p = line; while (*p == ' ' || *p == '\t') p++;
        if (p[0] == 'v' && (p[1] == ' ' || p[1] == '\t')) {
            double x, y, z;
            if (sscanf(p + 1, "%lf %lf %lf", &x, &y, &z) != 3) { fprintf(stderr, "*** GRAFIS3D: MuatOBJ: baris %d: titik 'v' tidak valid ***\n", lineNo); ok = 0; break; }
            if (m.nv >= MAX_VERT_TOTAL) { err3("MuatOBJ: terlalu banyak titik.%s", ""); ok = 0; break; }
            mbV(&m, x, y, z);
        } else if (p[0] == 'f' && (p[1] == ' ' || p[1] == '\t')) {
            int idx[256]; int n = 0;
            p++;
            for (;;) {
                while (*p == ' ' || *p == '\t') p++;
                if (!(isdigit((unsigned char)*p) || *p == '-' || *p == '+')) break;
                char* end; long k = strtol(p, &end, 10);
                if (end == p) break;
                p = end;
                while (*p && !isspace((unsigned char)*p)) p++; /* lewati /vt/vn */
                if (k < 0) k = m.nv + k + 1;
                if (k < 1 || k > m.nv) { fprintf(stderr, "*** GRAFIS3D: MuatOBJ: baris %d: indeks titik di luar jangkauan ***\n", lineNo); ok = 0; break; }
                if (n >= 256) { fprintf(stderr, "*** GRAFIS3D: MuatOBJ: baris %d: poligon > 256 titik ***\n", lineNo); ok = 0; break; }
                idx[n++] = (int)k - 1;
            }
            if (!ok) break;
            if (n < 3) continue;
            if (m.nt + n - 2 > MAX_TRI_TOTAL) { err3("MuatOBJ: terlalu banyak segitiga.%s", ""); ok = 0; break; }
            for (int k = 1; k + 1 < n; k++) {
                int fl = 2 | (k == 1 ? 1 : 0) | (k + 1 == n - 1 ? 4 : 0);
                mbT(&m, idx[0], idx[k], idx[k + 1], fl);
            }
        }
    }
    free(line); fclose(f);
    if (!ok) { mbFree(&m); return 0; }
    if (m.nv == 0 || m.nt == 0) { err3("MuatOBJ: file tidak berisi titik/segitiga ('%s')", path); mbFree(&m); return 0; }
    return mbFinish(&m, 0);
}

/* ===================== 3) State render ===================== */

static unsigned int* g_fb = NULL;
static float* g_zb = NULL;
static int g_fw = 0, g_fh = 0;
static int g_scale = 1, g_offW = 640, g_offH = 480;
static int g_begun = 0;

static V3 g_camPos = { 0, 0, 5 }, g_camTgt = { 0, 0, 0 };
static V3 g_right = { 1, 0, 0 }, g_up = { 0, 1, 0 }, g_fwd = { 0, 0, -1 };
static double g_fov = 60.0, g_focal = 500.0;
static V3 g_light = { 0.3, 0.8, 0.5 };  /* arah KE sumber cahaya, sudah dinormalkan */
static double g_ambient = 0.25;
static int g_mode = 0;   /* 0 padat, 1 kawat, 2 keduanya */
static int g_cull = 1;

static void camUpdate(void) {
    V3 f = vnorm(vsub(g_camTgt, g_camPos));
    V3 up0 = mk(0, 1, 0);
    V3 r = vcross(f, up0);
    if (vlen(r) < 1e-6) { up0 = mk(0, 0, 1); r = vcross(f, up0); } /* melihat lurus atas/bawah */
    r = vnorm(r);
    g_fwd = f; g_right = r; g_up = vcross(r, f);
}

static int ensureBuffer(void) {
    int ww, wh, tw, th;
    if (graphicsWindowSize(&ww, &wh)) { tw = ww / g_scale; th = wh / g_scale; }
    else { tw = g_offW / g_scale; th = g_offH / g_scale; }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (g_fb && g_zb && tw == g_fw && th == g_fh) return 1;
    free(g_fb); free(g_zb); g_fb = NULL; g_zb = NULL;
    g_fb = (unsigned int*)malloc(sizeof(unsigned int) * (size_t)tw * th);
    g_zb = (float*)malloc(sizeof(float) * (size_t)tw * th);
    if (!g_fb || !g_zb) {
        free(g_fb); free(g_zb); g_fb = NULL; g_zb = NULL; g_fw = g_fh = 0;
        err3("kehabisan memori untuk framebuffer 3D.%s", "");
        return 0;
    }
    g_fw = tw; g_fh = th;
    return 1;
}

static void focalUpdate(void) {
    g_focal = (g_fh / 2.0) / tan(g_fov * DEG2RAD / 2.0);
}

static int beginFrame(int hasBg, int r, int g, int b) {
    if (!ensureBuffer()) return 0;
    unsigned int bg = hasBg ? (0xFFu << 24) | ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b : 0u;
    size_t n = (size_t)g_fw * g_fh;
    for (size_t i = 0; i < n; i++) { g_fb[i] = bg; g_zb[i] = 0.0f; }
    focalUpdate();
    g_begun = 1;
    return 1;
}
static int autoBegin(void) { return g_begun ? 1 : beginFrame(0, 0, 0, 0); }

/* ===================== 4) Proyeksi, rasterisasi ===================== */

typedef struct { double x, y, iz; } SV;

static V3 toView(V3 p) {
    V3 d = vsub(p, g_camPos);
    return mk(vdot(d, g_right), vdot(d, g_up), vdot(d, g_fwd));
}
static SV project(V3 v) {
    SV s;
    s.x = g_fw * 0.5 + g_focal * v.x / v.z;
    s.y = g_fh * 0.5 - g_focal * v.y / v.z;
    s.iz = 1.0 / v.z;
    return s;
}

static double min3(double a, double b, double c) { double m = a < b ? a : b; return m < c ? m : c; }
static double max3(double a, double b, double c) { double m = a > b ? a : b; return m > c ? m : c; }

/* Isi segitiga (koordinat layar) dengan edge function + z-buffer.
   z disimpan sebagai 1/z (linear di ruang layar): lebih besar = lebih dekat. */
static void rasterTri(SV a, SV b, SV c, unsigned int col) {
    double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (!(fabs(area) > 1e-12) || !isfinite(area)) return;
    double fx0 = min3(a.x, b.x, c.x), fx1 = max3(a.x, b.x, c.x);
    double fy0 = min3(a.y, b.y, c.y), fy1 = max3(a.y, b.y, c.y);
    if (fx1 < 0 || fy1 < 0 || fx0 > g_fw || fy0 > g_fh) return;
    int x0 = fx0 < 0 ? 0 : (int)floor(fx0), x1 = fx1 > g_fw - 1 ? g_fw - 1 : (int)ceil(fx1);
    int y0 = fy0 < 0 ? 0 : (int)floor(fy0), y1 = fy1 > g_fh - 1 ? g_fh - 1 : (int)ceil(fy1);
    double inv = 1.0 / area;
    /* edge(p) untuk sisi b->c (bobot a), c->a (bobot b), a->b (bobot c) */
    double d0 = -(c.y - b.y) * inv, d1 = -(a.y - c.y) * inv, d2 = -(b.y - a.y) * inv;
    for (int y = y0; y <= y1; y++) {
        double px = x0 + 0.5, py = y + 0.5;
        double w0 = ((c.x - b.x) * (py - b.y) - (c.y - b.y) * (px - b.x)) * inv;
        double w1 = ((a.x - c.x) * (py - c.y) - (a.y - c.y) * (px - c.x)) * inv;
        double w2 = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) * inv;
        size_t row = (size_t)y * g_fw;
        for (int x = x0; x <= x1; x++, w0 += d0, w1 += d1, w2 += d2) {
            if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
            float zi = (float)(w0 * a.iz + w1 * b.iz + w2 * c.iz);
            size_t k = row + x;
            if (zi > g_zb[k]) { g_zb[k] = zi; g_fb[k] = col; }
        }
    }
}

/* Garis layar dengan uji kedalaman; dipotong ke layar (Liang-Barsky). */
static int lbClip(double p, double q, double* t0, double* t1) {
    if (p == 0) return q >= 0;
    double r = q / p;
    if (p < 0) { if (r > *t1) return 0; if (r > *t0) *t0 = r; }
    else       { if (r < *t0) return 0; if (r < *t1) *t1 = r; }
    return 1;
}
static void rasterLine(SV a, SV b, unsigned int col) {
    if (!isfinite(a.x) || !isfinite(a.y) || !isfinite(b.x) || !isfinite(b.y)) return;
    double dx = b.x - a.x, dy = b.y - a.y, t0 = 0, t1 = 1;
    double xmax = g_fw - 1, ymax = g_fh - 1;
    if (!lbClip(-dx, a.x, &t0, &t1) || !lbClip(dx, xmax - a.x, &t0, &t1) ||
        !lbClip(-dy, a.y, &t0, &t1) || !lbClip(dy, ymax - a.y, &t0, &t1)) return;
    double ax = a.x + dx * t0, ay = a.y + dy * t0, az = a.iz + (b.iz - a.iz) * t0;
    double bx = a.x + dx * t1, by = a.y + dy * t1, bz = a.iz + (b.iz - a.iz) * t1;
    double ddx = bx - ax, ddy = by - ay;
    int steps = (int)ceil(fabs(ddx) > fabs(ddy) ? fabs(ddx) : fabs(ddy));
    if (steps < 1) steps = 1;
    for (int i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        int x = (int)floor(ax + ddx * t + 0.5), y = (int)floor(ay + ddy * t + 0.5);
        if (x < 0 || y < 0 || x >= g_fw || y >= g_fh) continue;
        double iz = az + (bz - az) * t;
        size_t k = (size_t)y * g_fw + x;
        if (iz * 1.002 + 1e-9 >= g_zb[k]) { if (iz > g_zb[k]) g_zb[k] = (float)iz; g_fb[k] = col; }
    }
}

/* garis di ruang dunia: potong terhadap bidang dekat, proyeksikan, gambar */
static void lineWorld(V3 a, V3 b, unsigned int col) {
    V3 va = toView(a), vb = toView(b);
    if (va.z < NEAR_Z && vb.z < NEAR_Z) return;
    if (va.z < NEAR_Z) va = vlerp(va, vb, (NEAR_Z - va.z) / (vb.z - va.z));
    else if (vb.z < NEAR_Z) vb = vlerp(vb, va, (NEAR_Z - vb.z) / (va.z - vb.z));
    rasterLine(project(va), project(vb), col);
}

static unsigned int packRGB(double r, double g, double b) {
    return (0xFFu << 24) | ((unsigned)clamp255(r) << 16) | ((unsigned)clamp255(g) << 8) | (unsigned)clamp255(b);
}

/* segitiga ruang-view dipotong terhadap z >= NEAR_Z (Sutherland-Hodgman) */
static void fillTriView(V3 a, V3 b, V3 c, unsigned int col) {
    V3 in[3] = { a, b, c }, out[4]; int n = 0;
    for (int i = 0; i < 3; i++) {
        V3 cur = in[i], nxt = in[(i + 1) % 3];
        int cIn = cur.z >= NEAR_Z, nIn = nxt.z >= NEAR_Z;
        if (cIn) out[n++] = cur;
        if (cIn != nIn) out[n++] = vlerp(cur, nxt, (NEAR_Z - cur.z) / (nxt.z - cur.z));
    }
    if (n < 3) return;
    SV s0 = project(out[0]);
    for (int i = 1; i + 1 < n; i++) rasterTri(s0, project(out[i]), project(out[i + 1]), col);
}

/* ===================== 5) Gambar objek ===================== */

static void mat3mul(const double* a, const double* b, double* o) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            o[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
}

static V3* g_scr = NULL; static int g_scrCap = 0;

static int drawMesh(Mesh* m, V3 pos, double rx, double ry, double rz, double s, double cr, double cg, double cb) {
    if (!autoBegin()) return 0;
    if (m->nv > g_scrCap) {
        V3* ns = (V3*)realloc(g_scr, sizeof(V3) * m->nv);
        if (!ns) { err3("kehabisan memori.%s", ""); return 0; }
        g_scr = ns; g_scrCap = m->nv;
    }
    double sx = sin(rx * DEG2RAD), cx = cos(rx * DEG2RAD);
    double sy = sin(ry * DEG2RAD), cy = cos(ry * DEG2RAD);
    double sz = sin(rz * DEG2RAD), cz = cos(rz * DEG2RAD);
    double Rz[9] = { cz, -sz, 0, sz, cz, 0, 0, 0, 1 };
    double Rx[9] = { 1, 0, 0, 0, cx, -sx, 0, sx, cx };
    double Ry[9] = { cy, 0, sy, 0, 1, 0, -sy, 0, cy };
    double T[9], R[9];
    mat3mul(Rx, Rz, T); mat3mul(Ry, T, R);   /* R = Ry * Rx * Rz */
    for (int i = 0; i < m->nv; i++) {
        V3 p = vmul(m->v[i], s);
        g_scr[i] = mk(R[0] * p.x + R[1] * p.y + R[2] * p.z + pos.x,
                      R[3] * p.x + R[4] * p.y + R[5] * p.z + pos.y,
                      R[6] * p.x + R[7] * p.y + R[8] * p.z + pos.z);
    }
    int solid = (g_mode == 0 || g_mode == 2), wire = (g_mode == 1 || g_mode == 2);
    double wk = solid ? 0.35 : 1.0; /* kawat di atas padat dibuat lebih gelap */
    unsigned int wcol = packRGB(cr * wk, cg * wk, cb * wk);
    for (int i = 0; i < m->nt; i++) {
        V3 a = g_scr[m->t[i * 3]], b = g_scr[m->t[i * 3 + 1]], c = g_scr[m->t[i * 3 + 2]];
        V3 n = vcross(vsub(b, a), vsub(c, a));
        int front = vdot(n, vsub(g_camPos, a)) > 0;
        if (!front && g_cull && g_mode != 1) continue;
        if (solid) {
            V3 nn = vnorm(n);
            if (!front) nn = vmul(nn, -1);
            double lam = vdot(nn, g_light); if (lam < 0) lam = 0;
            double br = g_ambient + (1.0 - g_ambient) * lam;
            fillTriView(toView(a), toView(b), toView(c), packRGB(cr * br, cg * br, cb * br));
        }
        if (wire) {
            unsigned char f = m->ef[i];
            if (f & 1) lineWorld(a, b, wcol);
            if (f & 2) lineWorld(b, c, wcol);
            if (f & 4) lineWorld(c, a, wcol);
        }
    }
    return 1;
}

/* ===================== 6) Simpan BMP ===================== */

static void w16(FILE* f, unsigned v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void w32(FILE* f, unsigned v) { w16(f, v & 0xFFFF); w16(f, (v >> 16) & 0xFFFF); }

static int saveBMP(const char* path) {
    if (!g_fb) return 0;
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    unsigned row = ((unsigned)g_fw * 3 + 3) & ~3u, img = row * (unsigned)g_fh;
    fputc('B', f); fputc('M', f); w32(f, 54 + img); w32(f, 0); w32(f, 54);
    w32(f, 40); w32(f, (unsigned)g_fw); w32(f, (unsigned)g_fh); w16(f, 1); w16(f, 24);
    w32(f, 0); w32(f, img); w32(f, 2835); w32(f, 2835); w32(f, 0); w32(f, 0);
    unsigned char* line = (unsigned char*)calloc(row, 1);
    if (!line) { fclose(f); return 0; }
    for (int y = g_fh - 1; y >= 0; y--) {
        for (int x = 0; x < g_fw; x++) {
            unsigned int p = g_fb[(size_t)y * g_fw + x];
            int op = (p >> 24) != 0;
            line[x * 3] = op ? (p & 255) : 0; line[x * 3 + 1] = op ? ((p >> 8) & 255) : 0; line[x * 3 + 2] = op ? ((p >> 16) & 255) : 0;
        }
        fwrite(line, 1, row, f);
    }
    free(line);
    return fclose(f) == 0;
}

/* ===================== 7) Dispatch builtin ===================== */

void grafis3DShutdown(void) {
    for (int i = 0; i < MAX_MESH; i++) if (g_mesh[i].aktif) meshFree(&g_mesh[i]);
    free(g_fb); free(g_zb); free(g_scr);
    g_fb = NULL; g_zb = NULL; g_scr = NULL; g_fw = g_fh = 0; g_scrCap = 0; g_begun = 0;
}

static int endsWith3D(const char* s) {
    size_t n = strlen(s);
    return n >= 3 && s[n - 2] == '3' && s[n - 1] == 'D';
}

int tryGrafis3DBuiltin(const char* name, Value* args, int argc, Value* outResult) {
    /* jalur cepat: bukan nama 3D -> langsung lewat (dipanggil utk setiap fungsi non-builtin) */
    if (!endsWith3D(name) && strcmp(name, "MuatOBJ") != 0) return 0;

    if (strcmp(name, "Mulai3D") == 0) {
        /* Mulai3D([r,g,b]) -- tanpa warna: latar transparan (2D di bawahnya tetap terlihat) */
        int has = (argc >= 3 && args[0].type == 0 && args[1].type == 0 && args[2].type == 0);
        int ok = beginFrame(has, has ? clamp255(args[0].num) : 0, has ? clamp255(args[1].num) : 0, has ? clamp255(args[2].num) : 0);
        *outResult = makeNumber(ok ? 1 : 0); return 1;
    }
    if (strcmp(name, "Selesai3D") == 0) {
        if (!g_begun || !g_fb) { err3("Selesai3D: belum ada frame. Panggil Mulai3D() dulu.%s", ""); *outResult = makeNumber(0); return 1; }
        graphicsBlitARGB(g_fb, g_fw, g_fh); /* tanpa window: diam saja (pakai Simpan3D) */
        g_begun = 0;
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Simpan3D") == 0) {
        if (argc < 1 || args[0].type != 1 || !args[0].str) { err3("Simpan3D butuh nama file (teks)%s", ""); *outResult = makeNumber(0); return 1; }
        if (!g_fb) { err3("Simpan3D: belum ada frame 3D. Panggil Mulai3D() dan gambar dulu.%s", ""); *outResult = makeNumber(0); return 1; }
        int ok = saveBMP(args[0].str);
        if (!ok) err3("Simpan3D: gagal menulis '%s'", args[0].str);
        *outResult = makeNumber(ok); return 1;
    }
    if (strcmp(name, "Kamera3D") == 0) {
        NEED_NUMS(6);
        V3 p = mk(args[0].num, args[1].num, args[2].num), t = mk(args[3].num, args[4].num, args[5].num);
        if (vlen(vsub(t, p)) < 1e-9) { err3("Kamera3D: posisi kamera dan titik target tidak boleh sama.%s", ""); *outResult = makeNumber(0); return 1; }
        g_camPos = p; g_camTgt = t;
        if (argc >= 7 && args[6].type == 0) { g_fov = args[6].num; if (g_fov < 10) g_fov = 10; if (g_fov > 150) g_fov = 150; }
        camUpdate();
        if (g_fh > 0) focalUpdate();
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Cahaya3D") == 0) {
        NEED_NUMS(3);
        V3 l = vnorm(mk(args[0].num, args[1].num, args[2].num));
        if (vlen(l) < 0.5) { err3("Cahaya3D: arah tidak boleh (0,0,0).%s", ""); *outResult = makeNumber(0); return 1; }
        g_light = l;
        if (argc >= 4 && args[3].type == 0) { g_ambient = args[3].num; if (g_ambient < 0) g_ambient = 0; if (g_ambient > 1) g_ambient = 1; }
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Mode3D") == 0) {
        if (argc < 1 || args[0].type != 1 || !args[0].str) { err3("Mode3D butuh teks: \"PADAT\", \"KAWAT\", atau \"KEDUANYA\"%s", ""); *outResult = makeNumber(0); return 1; }
        char buf[16]; size_t i = 0;
        for (; args[0].str[i] && i < sizeof(buf) - 1; i++) buf[i] = (char)toupper((unsigned char)args[0].str[i]);
        buf[i] = 0;
        if (strcmp(buf, "PADAT") == 0) g_mode = 0;
        else if (strcmp(buf, "KAWAT") == 0) g_mode = 1;
        else if (strcmp(buf, "KEDUANYA") == 0) g_mode = 2;
        else { err3("Mode3D: mode '%s' tidak dikenal (pakai PADAT, KAWAT, atau KEDUANYA)", args[0].str); *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Culling3D") == 0) {
        g_cull = (argc < 1) ? 1 : truthy(args[0]);
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Resolusi3D") == 0) {
        NEED_NUMS(1);
        int n = (int)args[0].num; if (n < 1) n = 1; if (n > 8) n = 8;
        g_scale = n; g_begun = 0;
        *outResult = makeNumber(n); return 1;
    }
    if (strcmp(name, "Ukuran3D") == 0) {
        NEED_NUMS(2);
        int w = (int)args[0].num, h = (int)args[1].num;
        if (w < 16) w = 16;
        if (h < 16) h = 16;
        if (w > 4096) w = 4096;
        if (h > 4096) h = 4096;
        g_offW = w; g_offH = h; g_begun = 0;
        *outResult = makeNumber(1); return 1;
    }

    /* ---- pembuat mesh ---- */
    if (strcmp(name, "Kubus3D") == 0) {
        NEED_NUMS(1);
        if (!(args[0].num > 0)) { err3("Kubus3D: ukuran harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(buildKubus(args[0].num)); return 1;
    }
    if (strcmp(name, "Bola3D") == 0) {
        NEED_NUMS(1);
        if (!(args[0].num > 0)) { err3("Bola3D: radius harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        int seg = (int)optNum(args, argc, 1, 16); if (seg < 4) seg = 4; if (seg > 96) seg = 96;
        *outResult = makeNumber(buildBola(args[0].num, seg)); return 1;
    }
    if (strcmp(name, "Silinder3D") == 0) {
        NEED_NUMS(2);
        if (!(args[0].num > 0) || !(args[1].num > 0)) { err3("Silinder3D: radius dan tinggi harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        int seg = (int)optNum(args, argc, 2, 16); if (seg < 3) seg = 3; if (seg > 96) seg = 96;
        *outResult = makeNumber(buildSilinder(args[0].num, args[1].num, seg)); return 1;
    }
    if (strcmp(name, "Bidang3D") == 0) {
        NEED_NUMS(2);
        if (!(args[0].num > 0) || !(args[1].num > 0)) { err3("Bidang3D: lebar dan dalam harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        int n = (int)optNum(args, argc, 2, 1); if (n < 1) n = 1; if (n > 64) n = 64;
        *outResult = makeNumber(buildBidang(args[0].num, args[1].num, n)); return 1;
    }
    if (strcmp(name, "MuatOBJ") == 0) {
        if (argc < 1 || args[0].type != 1 || !args[0].str) { err3("MuatOBJ butuh nama file (teks)%s", ""); *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(loadOBJ(args[0].str)); return 1;
    }
    if (strcmp(name, "Hapus3D") == 0) {
        NEED_NUMS(1);
        Mesh* m = meshGet(name, args[0]);
        if (!m) { *outResult = makeNumber(0); return 1; }
        meshFree(m);
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "InfoMesh3D") == 0) {
        NEED_NUMS(1);
        Mesh* m = meshGet(name, args[0]);
        if (!m) { *outResult = makeNull(); return 1; }
        Value arr = makeArray();
        arrPush(&arr, makeNumber(m->nv)); arrPush(&arr, makeNumber(m->nt));
        *outResult = arr; return 1;
    }
    if (strcmp(name, "Batas3D") == 0) {
        NEED_NUMS(1);
        Mesh* m = meshGet(name, args[0]);
        if (!m) { *outResult = makeNull(); return 1; }
        V3 lo = m->v[0], hi = m->v[0];
        for (int i = 1; i < m->nv; i++) {
            V3 p = m->v[i];
            if (p.x < lo.x) lo.x = p.x;
            if (p.y < lo.y) lo.y = p.y;
            if (p.z < lo.z) lo.z = p.z;
            if (p.x > hi.x) hi.x = p.x;
            if (p.y > hi.y) hi.y = p.y;
            if (p.z > hi.z) hi.z = p.z;
        }
        Value arr = makeArray();
        arrPush(&arr, makeNumber(lo.x)); arrPush(&arr, makeNumber(lo.y)); arrPush(&arr, makeNumber(lo.z));
        arrPush(&arr, makeNumber(hi.x)); arrPush(&arr, makeNumber(hi.y)); arrPush(&arr, makeNumber(hi.z));
        *outResult = arr; return 1;
    }

    /* ---- menggambar ---- */
    if (strcmp(name, "Objek3D") == 0) {
        /* Objek3D(mesh, x,y,z, r,g,b [, rx,ry,rz [, skala]]) */
        NEED_NUMS(7);
        Mesh* m = meshGet(name, args[0]);
        if (!m) { *outResult = makeNumber(0); return 1; }
        double s = optNum(args, argc, 10, 1.0);
        if (!(s > 0)) { err3("Objek3D: skala harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        int ok = drawMesh(m, mk(args[1].num, args[2].num, args[3].num),
                          optNum(args, argc, 7, 0), optNum(args, argc, 8, 0), optNum(args, argc, 9, 0), s,
                          clamp255(args[4].num), clamp255(args[5].num), clamp255(args[6].num));
        *outResult = makeNumber(ok); return 1;
    }
    if (strcmp(name, "Garis3D") == 0) {
        NEED_NUMS(9);
        if (!autoBegin()) { *outResult = makeNumber(0); return 1; }
        lineWorld(mk(args[0].num, args[1].num, args[2].num), mk(args[3].num, args[4].num, args[5].num),
                  packRGB(args[6].num, args[7].num, args[8].num));
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Titik3D") == 0) {
        /* Titik3D(x,y,z, r,g,b [, ukuran]) */
        NEED_NUMS(6);
        if (!autoBegin()) { *outResult = makeNumber(0); return 1; }
        V3 v = toView(mk(args[0].num, args[1].num, args[2].num));
        if (v.z >= NEAR_Z) {
            SV s = project(v);
            int sz = (int)optNum(args, argc, 6, 1); if (sz < 1) sz = 1; if (sz > 64) sz = 64;
            unsigned int col = packRGB(args[3].num, args[4].num, args[5].num);
            int cx = (int)floor(s.x), cy = (int)floor(s.y);
            for (int dy = -(sz / 2); dy < sz - sz / 2; dy++)
                for (int dx = -(sz / 2); dx < sz - sz / 2; dx++) {
                    int x = cx + dx, y = cy + dy;
                    if (x < 0 || y < 0 || x >= g_fw || y >= g_fh) continue;
                    size_t k = (size_t)y * g_fw + x;
                    if (s.iz * 1.002 + 1e-9 >= g_zb[k]) { if (s.iz > g_zb[k]) g_zb[k] = (float)s.iz; g_fb[k] = col; }
                }
        }
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(name, "Proyeksi3D") == 0) {
        /* Proyeksi3D(x,y,z) -> [layarX, layarY, jarak] atau null kalau di belakang kamera */
        NEED_NUMS(3);
        if (!ensureBuffer()) { *outResult = makeNull(); return 1; }
        focalUpdate();
        V3 v = toView(mk(args[0].num, args[1].num, args[2].num));
        if (v.z < NEAR_Z) { *outResult = makeNull(); return 1; }
        SV s = project(v);
        Value arr = makeArray();
        arrPush(&arr, makeNumber(s.x * g_scale)); arrPush(&arr, makeNumber(s.y * g_scale)); arrPush(&arr, makeNumber(v.z));
        *outResult = arr; return 1;
    }
    return 0;
}
