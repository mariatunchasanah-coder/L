#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../include/ttf.h"

struct TTFont {
    unsigned char* d; long size;
    long head, maxp, loca, glyf, cmap, hhea, hmtx;
    long cmapSub; int cmapFmt;
    int upem, locaFmt, numGlyphs, numHM, ascent, descent, lineGap;
};

/* ---------- pembaca byte aman (di luar batas -> 0) ---------- */
static unsigned u8(const TTFont* f, long o) { return (o >= 0 && o < f->size) ? f->d[o] : 0; }
static unsigned u16(const TTFont* f, long o) { return (u8(f, o) << 8) | u8(f, o + 1); }
static int s16(const TTFont* f, long o) { return (short)u16(f, o); }
static unsigned long u32(const TTFont* f, long o) { return ((unsigned long)u16(f, o) << 16) | u16(f, o + 2); }

static long findTable(const TTFont* f, const char* tag) {
    int n = (int)u16(f, 4);
    for (int i = 0; i < n; i++) {
        long r = 12 + 16L * i;
        if (r + 16 > f->size) break;
        if (memcmp(f->d + r, tag, 4) == 0) {
            long off = (long)u32(f, r + 8);
            return (off > 0 && off < f->size) ? off : 0;
        }
    }
    return 0;
}

TTFont* ttfOpen(const char* path, const char** err) {
    static const char* E_NOFILE = "file font tidak bisa dibuka";
    FILE* fp = fopen(path, "rb");
    if (!fp) { *err = E_NOFILE; return NULL; }
    fseek(fp, 0, SEEK_END); long size = ftell(fp); fseek(fp, 0, SEEK_SET);
    if (size < 64 || size > 64L * 1024 * 1024) { fclose(fp); *err = "ukuran file font tidak wajar"; return NULL; }
    unsigned char* d = (unsigned char*)malloc((size_t)size);
    if (!d || fread(d, 1, (size_t)size, fp) != (size_t)size) { free(d); fclose(fp); *err = "gagal membaca file font"; return NULL; }
    fclose(fp);
    TTFont* f = (TTFont*)calloc(1, sizeof(TTFont));
    if (!f) { free(d); *err = "kehabisan memori"; return NULL; }
    f->d = d; f->size = size;
    unsigned long ver = u32(f, 0);
    if (memcmp(d, "OTTO", 4) == 0) { *err = "font CFF (.otf) belum didukung, pakai .ttf"; goto fail; }
    if (memcmp(d, "ttcf", 4) == 0) { *err = "koleksi font (.ttc) belum didukung"; goto fail; }
    if (ver != 0x00010000UL && memcmp(d, "true", 4) != 0) { *err = "bukan file TrueType yang valid"; goto fail; }
    f->head = findTable(f, "head"); f->maxp = findTable(f, "maxp"); f->loca = findTable(f, "loca");
    f->glyf = findTable(f, "glyf"); f->cmap = findTable(f, "cmap"); f->hhea = findTable(f, "hhea");
    f->hmtx = findTable(f, "hmtx");
    if (!f->head || !f->maxp || !f->loca || !f->glyf || !f->cmap || !f->hhea || !f->hmtx) {
        *err = "tabel font tidak lengkap (butuh head, maxp, loca, glyf, cmap, hhea, hmtx)"; goto fail;
    }
    f->upem = (int)u16(f, f->head + 18); if (f->upem < 16) f->upem = 1000;
    f->locaFmt = s16(f, f->head + 50);
    f->numGlyphs = (int)u16(f, f->maxp + 4);
    f->ascent = s16(f, f->hhea + 4); f->descent = s16(f, f->hhea + 6); f->lineGap = s16(f, f->hhea + 8);
    f->numHM = (int)u16(f, f->hhea + 34); if (f->numHM < 1) f->numHM = 1;
    /* pilih subtabel cmap Unicode: prioritas format 12, lalu format 4 */
    int nt = (int)u16(f, f->cmap + 2); int bestScore = -1;
    for (int i = 0; i < nt; i++) {
        long r = f->cmap + 4 + 8L * i;
        unsigned plat = u16(f, r), enc = u16(f, r + 2); long so = f->cmap + (long)u32(f, r + 4);
        int fmt = (int)u16(f, so);
        int uni = (plat == 3 && (enc == 1 || enc == 10)) || plat == 0;
        if (!uni || (fmt != 4 && fmt != 12)) continue;
        int score = (fmt == 12 ? 2 : 1);
        if (score > bestScore) { bestScore = score; f->cmapSub = so; f->cmapFmt = fmt; }
    }
    if (bestScore < 0) { *err = "font tidak punya tabel karakter Unicode yang didukung"; goto fail; }
    return f;
fail:
    free(f->d); free(f); return NULL;
}

void ttfClose(TTFont* f) { if (f) { free(f->d); free(f); } }

static int glyphIndex(const TTFont* f, unsigned cp) {
    long s = f->cmapSub;
    if (f->cmapFmt == 12) {
        unsigned long n = u32(f, s + 12);
        for (unsigned long i = 0; i < n && i < 100000; i++) {
            long g = s + 16 + 12L * (long)i;
            unsigned long a = u32(f, g), b = u32(f, g + 4), gi = u32(f, g + 8);
            if (cp >= a && cp <= b) return (int)(gi + (cp - a));
        }
        return 0;
    }
    if (cp > 0xFFFF) return 0;
    int segX2 = (int)u16(f, s + 6);
    long endC = s + 14, startC = endC + segX2 + 2, delta = startC + segX2, rangeO = delta + segX2;
    for (int i = 0; i < segX2 / 2; i++) {
        unsigned e = u16(f, endC + 2L * i);
        if (cp > e) continue;
        unsigned st = u16(f, startC + 2L * i);
        if (cp < st) return 0;
        unsigned ro = u16(f, rangeO + 2L * i), dl = u16(f, delta + 2L * i);
        if (ro == 0) return (int)((cp + dl) & 0xFFFF);
        unsigned g = u16(f, rangeO + 2L * i + ro + 2L * (cp - st));
        return g ? (int)((g + dl) & 0xFFFF) : 0;
    }
    return 0;
}

static int advanceOf(const TTFont* f, int gid) {
    int i = gid < f->numHM ? gid : f->numHM - 1;
    return (int)u16(f, f->hmtx + 4L * i);
}

/* ---------- daftar sisi (edge) dalam satuan piksel ---------- */
typedef struct { float x0, y0, x1, y1; } Edge;
typedef struct { Edge* e; int n, cap; } EdgeList;
typedef struct { double a, b, c, d, e, f; } Mat;   /* x' = a x + c y + e ; y' = b x + d y + f */

static int addEdge(EdgeList* L, double x0, double y0, double x1, double y1) {
    if (L->n >= 400000) return 0;
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 1024;
        Edge* ne = (Edge*)realloc(L->e, sizeof(Edge) * (size_t)nc);
        if (!ne) return 0;
        L->e = ne; L->cap = nc;
    }
    L->e[L->n++] = (Edge){ (float)x0, (float)y0, (float)x1, (float)y1 };
    return 1;
}

typedef struct { double x, y; int on; } Pt;

/* Konteks emisi: font units -> piksel (skala s, pen origin ox, baseline by) */
typedef struct { EdgeList* L; double s, ox, by; int quad; } Emit;

static void emitLine(Emit* E, const Mat* M, double x0, double y0, double x1, double y1) {
    double ax = M->a * x0 + M->c * y0 + M->e, ay = M->b * x0 + M->d * y0 + M->f;
    double bx = M->a * x1 + M->c * y1 + M->e, by = M->b * x1 + M->d * y1 + M->f;
    addEdge(E->L, E->ox + ax * E->s, E->by - ay * E->s, E->ox + bx * E->s, E->by - by * E->s);
}

static void emitQuad(Emit* E, const Mat* M, Pt p0, Pt p1, Pt p2) {
    double px = p0.x, py = p0.y;
    for (int i = 1; i <= E->quad; i++) {
        double t = (double)i / E->quad, u = 1 - t;
        double x = u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x;
        double y = u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y;
        emitLine(E, M, px, py, x, y);
        px = x; py = y;
    }
}

static void emitContour(Emit* E, const Mat* M, const Pt* p, int n) {
    if (n < 2) return;
    Pt* r = (Pt*)malloc(sizeof(Pt) * (size_t)(n + 2));
    if (!r) return;
    int m = 0;
    if (p[0].on) { for (int i = 0; i < n; i++) r[m++] = p[i]; r[m++] = p[0]; }
    else if (p[n - 1].on) { r[m++] = p[n - 1]; for (int i = 0; i < n - 1; i++) r[m++] = p[i]; r[m++] = p[n - 1]; }
    else {
        Pt s = { (p[0].x + p[n - 1].x) / 2, (p[0].y + p[n - 1].y) / 2, 1 };
        r[m++] = s; for (int i = 0; i < n; i++) r[m++] = p[i]; r[m++] = s;
    }
    Pt cur = r[0]; int i = 1;
    while (i < m) {
        if (r[i].on) { emitLine(E, M, cur.x, cur.y, r[i].x, r[i].y); cur = r[i]; i++; }
        else {
            Pt q = r[i], nx = r[i + 1 < m ? i + 1 : m - 1];
            if (nx.on) { emitQuad(E, M, cur, q, nx); cur = nx; i += 2; }
            else { Pt mid = { (q.x + nx.x) / 2, (q.y + nx.y) / 2, 1 }; emitQuad(E, M, cur, q, mid); cur = mid; i++; }
        }
    }
    free(r);
}

static void loadGlyph(const TTFont* f, int gid, const Mat* M, Emit* E, int depth) {
    if (gid < 0 || gid >= f->numGlyphs || depth > 5) return;
    long o0, o1;
    if (f->locaFmt == 0) { o0 = 2L * u16(f, f->loca + 2L * gid); o1 = 2L * u16(f, f->loca + 2L * gid + 2); }
    else { o0 = (long)u32(f, f->loca + 4L * gid); o1 = (long)u32(f, f->loca + 4L * gid + 4); }
    if (o1 <= o0) return;                      /* glyph kosong (mis. spasi) */
    long g = f->glyf + o0;
    int nc = s16(f, g);
    if (nc >= 0) {
        long p = g + 10;
        int* ends = (int*)malloc(sizeof(int) * (size_t)(nc + 1));
        if (!ends) return;
        for (int i = 0; i < nc; i++) ends[i] = (int)u16(f, p + 2L * i);
        p += 2L * nc;
        int total = nc ? ends[nc - 1] + 1 : 0;
        if (total <= 0 || total > 20000) { free(ends); return; }
        p += 2 + (long)u16(f, p);              /* lewati instruksi */
        unsigned char* fl = (unsigned char*)malloc((size_t)total);
        Pt* pts = (Pt*)malloc(sizeof(Pt) * (size_t)total);
        if (!fl || !pts) { free(ends); free(fl); free(pts); return; }
        for (int i = 0; i < total;) {
            unsigned char v = (unsigned char)u8(f, p++);
            fl[i++] = v;
            if (v & 8) { int rep = (int)u8(f, p++); while (rep-- > 0 && i < total) fl[i++] = v; }
        }
        int x = 0;
        for (int i = 0; i < total; i++) {
            if (fl[i] & 2) { int dx = (int)u8(f, p++); x += (fl[i] & 16) ? dx : -dx; }
            else if (!(fl[i] & 16)) { x += s16(f, p); p += 2; }
            pts[i].x = x; pts[i].on = fl[i] & 1;
        }
        int y = 0;
        for (int i = 0; i < total; i++) {
            if (fl[i] & 4) { int dy = (int)u8(f, p++); y += (fl[i] & 32) ? dy : -dy; }
            else if (!(fl[i] & 32)) { y += s16(f, p); p += 2; }
            pts[i].y = y;
        }
        int st = 0;
        for (int c = 0; c < nc; c++) {
            int en = ends[c];
            if (en >= st && en < total) emitContour(E, M, pts + st, en - st + 1);
            st = en + 1;
        }
        free(ends); free(fl); free(pts);
    } else {
        long p = g + 10; unsigned flags;
        int guard = 0;
        do {
            flags = u16(f, p); int sub = (int)u16(f, p + 2); p += 4;
            double dx, dy;
            if (flags & 1) { dx = s16(f, p); dy = s16(f, p + 2); p += 4; }
            else { dx = (signed char)u8(f, p); dy = (signed char)u8(f, p + 1); p += 2; }
            if (!(flags & 2)) { dx = 0; dy = 0; }      /* pencocokan titik: tidak didukung */
            double a = 1, b = 0, c = 0, d = 1;
            if (flags & 8) { a = d = s16(f, p) / 16384.0; p += 2; }
            else if (flags & 0x40) { a = s16(f, p) / 16384.0; d = s16(f, p + 2) / 16384.0; p += 4; }
            else if (flags & 0x80) { a = s16(f, p) / 16384.0; b = s16(f, p + 2) / 16384.0; c = s16(f, p + 4) / 16384.0; d = s16(f, p + 6) / 16384.0; p += 8; }
            Mat ch = { a, b, c, d, dx, dy }, N;
            N.a = M->a * ch.a + M->c * ch.b; N.b = M->b * ch.a + M->d * ch.b;
            N.c = M->a * ch.c + M->c * ch.d; N.d = M->b * ch.c + M->d * ch.d;
            N.e = M->a * ch.e + M->c * ch.f + M->e; N.f = M->b * ch.e + M->d * ch.f + M->f;
            loadGlyph(f, sub, &N, E, depth + 1);
        } while ((flags & 0x20) && ++guard < 64);
    }
}

/* ---------- UTF-8 ---------- */
static unsigned nextCp(const unsigned char** pp) {
    const unsigned char* p = *pp; unsigned c = *p++;
    if (c < 0x80) { *pp = p; return c; }
    int n = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
    unsigned cp = (n == 3) ? (c & 7) : (n == 2) ? (c & 15) : (n == 1) ? (c & 31) : 0xFFFD;
    for (int i = 0; i < n; i++) { if ((*p & 0xC0) != 0x80) { cp = 0xFFFD; break; } cp = (cp << 6) | (*p & 63); p++; }
    *pp = p; return cp;
}

#define MAX_TEXT_BYTES 2048

/* Tata letak: kalau E != NULL, sisi dipancarkan. Mengembalikan lebar maksimum & jumlah baris. */
static double layout(TTFont* f, const char* txt, double px, Emit* E, int* lines) {
    double s = px / f->upem, pen = 0, maxW = 0, lh = (f->ascent - f->descent + f->lineGap) * s;
    int ln = 1; const unsigned char* p = (const unsigned char*)txt; int count = 0;
    Mat I = { 1, 0, 0, 1, 0, 0 };
    while (*p && count++ < MAX_TEXT_BYTES) {
        unsigned cp = nextCp(&p);
        if (cp == '\n') { if (pen > maxW) maxW = pen; pen = 0; ln++; if (E) E->by += lh; continue; }
        if (cp == '\r') continue;
        if (cp == '\t') cp = ' ';
        int gid = glyphIndex(f, cp);
        if (E) { E->ox = 1 + pen; loadGlyph(f, gid, &I, E, 0); }
        pen += advanceOf(f, gid) * s;
    }
    if (pen > maxW) maxW = pen;
    if (lines) *lines = ln;
    return maxW;
}

int ttfTextWidth(TTFont* f, const char* txt, double px) { return f ? (int)ceil(layout(f, txt, px, NULL, NULL)) : 0; }
int ttfLineHeight(TTFont* f, double px) { return f ? (int)ceil((f->ascent - f->descent) * px / f->upem) : 0; }

typedef struct { float x; int dir; } Xing;
static int cmpX(const void* a, const void* b) { float x = ((const Xing*)a)->x, y = ((const Xing*)b)->x; return (x > y) - (x < y); }

unsigned char* ttfRenderText(TTFont* f, const char* txt, double px, int* ow, int* oh) {
    if (!f || !txt || !*txt || px < 2 || px > 400) return NULL;
    int lines = 1;
    double wd = layout(f, txt, px, NULL, &lines);
    double s = px / f->upem, lh = (f->ascent - f->descent + f->lineGap) * s;
    int W = (int)ceil(wd) + 3, H = (int)ceil((f->ascent - f->descent) * s + lh * (lines - 1)) + 3;
    if (W < 1 || H < 1 || (long)W * H > 16L * 1024 * 1024) return NULL;
    EdgeList L = { NULL, 0, 0 };
    Emit E = { &L, s, 0, 1 + f->ascent * s, px > 60 ? 12 : 8 };
    layout(f, txt, px, &E, NULL);
    float* cov = (float*)calloc((size_t)W * H, sizeof(float));
    unsigned char* out = (unsigned char*)malloc((size_t)W * H);
    Xing* xs = (Xing*)malloc(sizeof(Xing) * (size_t)(L.n + 1));
    if (!cov || !out || !xs) { free(cov); free(out); free(xs); free(L.e); return NULL; }
    const int SS = 4;
    for (int row = 0; row < H; row++) {
        for (int k = 0; k < SS; k++) {
            float ys = row + (k + 0.5f) / SS;
            int c = 0;
            for (int i = 0; i < L.n; i++) {
                const Edge* e = &L.e[i];
                if ((e->y0 <= ys && e->y1 > ys) || (e->y1 <= ys && e->y0 > ys)) {
                    xs[c].x = e->x0 + (ys - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                    xs[c].dir = (e->y1 > e->y0) ? 1 : -1; c++;
                }
            }
            qsort(xs, (size_t)c, sizeof(Xing), cmpX);
            int wind = 0; float start = 0;
            for (int i = 0; i < c; i++) {
                int was = wind; wind += xs[i].dir;
                if (was == 0 && wind != 0) start = xs[i].x;
                else if (was != 0 && wind == 0) {
                    float a = start < 0 ? 0 : start, b = xs[i].x > W ? W : xs[i].x;
                    if (b <= a) continue;
                    int ia = (int)a, ib = (int)b; if (ib >= W) ib = W - 1;
                    for (int x = ia; x <= ib; x++) {
                        float l = a > x ? a : x, r = b < x + 1 ? b : x + 1;
                        if (r > l) cov[(size_t)row * W + x] += (r - l) / SS;
                    }
                }
            }
        }
    }
    for (long i = 0; i < (long)W * H; i++) { float v = cov[i]; out[i] = (unsigned char)(v >= 1.0f ? 255 : v * 255.0f + 0.5f); }
    free(cov); free(xs); free(L.e);
    *ow = W; *oh = H;
    return out;
}
