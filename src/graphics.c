#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dlfcn.h>
#include "../include/graphics.h"
#include "../include/interpreter.h"
#include "../include/ttf.h"
#include "../include/grafis3d.h"
Value callCallable(Value fn, Value* args, int argc, int line);

/* ===== graphics.c =====
   Lihat graphics.h untuk catatan arsitektur (kenapa dlopen, bukan link
   langsung ke SDL2). Ringkasan isi file ini:

   1) Prototipe fungsi SDL2 yang dipakai + struct ABI manual (SDL_Event,
      SDL_Rect, dll) -- ditulis ulang, bukan #include header asli.
   2) Pointer fungsi (p_SDL_Init, p_SDL_CreateWindow, dst) yang diisi
      lewat dlsym() saat loadSDL() dipanggil pertama kali.
   3) State modul: window, renderer SDL2 yang aktif, status keyboard
      per-frame, posisi/klik mouse.
   4) Primitif gambar: GrafisKotak pakai SDL_RenderFillRect/DrawRect
      bawaan; GrafisLingkaran pakai algoritma midpoint circle (SDL2
      tidak punya fill-circle bawaan) digambar sebagai kumpulan garis
      horizontal (scanline) supaya terisi penuh, bukan cuma outline.
   5) tryGraphicsBuiltin() -- dispatcher yang dipanggil dari builtin.c.

   v26.6: ditambah transparansi (GrafisAlpha), teks dengan font bitmap
   bawaan (GrafisTeks/GrafisLebarTeks), elips, kotak bulat, garis tebal,
   input edge-triggered (GrafisTombolTekan, GrafisMouseRoda), GrafisWaktu,
   GrafisJudul, screenshot BMP (GrafisSimpan), plus validasi argumen.
   v26.7: nama pendek (BukaLayar, Kotak, ...), gambar/sprite (MuatGambar,
   Gambar, GambarFrame, GambarPutar), Poligon, Gradien*, dan suara (Nada,
   MuatSuara, Mainkan) dengan mixer sendiri.
   Daftar lengkap & contoh: lihat GRAFIS.md. */

/* ===================== 1) Deklarasi manual ABI SDL2 ===================== */

typedef struct { int x, y, w, h; } SDL_Rect;

/* SDL_Event adalah union besar (56 byte di semua platform 2.0.x);
   kita hanya butuh field type + beberapa field keyboard/mouse. Layout
   persis SDL2 (type di offset 0, lalu union). Memakai buffer mentah
   dengan field yang relevan di-overlay manual supaya aman walau SDL2
   menambah varian event baru di versi mendatang (ABI type selalu di
   offset 0, dan struct spesifik di bawah ini sesuai urutan field asli
   SDL2 publik). */
typedef struct {
    unsigned int type;
    unsigned int timestamp;
    unsigned char state;
    unsigned char repeat;
    unsigned char padding2, padding3;
    unsigned int scancode_unused; /* SDL_Keysym punya scancode dulu */
} SDLKeyPrefix; /* hanya dipakai untuk offset referensi, lihat di bawah */

/* SDL_KeyboardEvent (persis layout SDL2):
   Uint32 type; Uint32 timestamp; Uint32 windowID; Uint8 state;
   Uint8 repeat; Uint8 padding2; Uint8 padding3;
   SDL_Keysym keysym { Uint32 scancode; Sint32 sym; Uint16 mod; Uint32 unused; } */
typedef struct {
    unsigned int type;
    unsigned int timestamp;
    unsigned int windowID;
    unsigned char state;
    unsigned char repeat;
    unsigned char padding2, padding3;
    unsigned int scancode;
    int sym;
    unsigned short mod;
    unsigned int unused_;
} SDL_KeyboardEvent;

/* SDL_MouseButtonEvent:
   Uint32 type; Uint32 timestamp; Uint32 windowID; Uint32 which;
   Uint8 button; Uint8 state; Uint8 clicks; Uint8 padding1;
   Sint32 x; Sint32 y; */
typedef struct {
    unsigned int type, timestamp, windowID, which;
    unsigned char button, state, clicks, padding1;
    int x, y;
} SDL_MouseButtonEvent;

/* SDL_MouseMotionEvent:
   Uint32 type; Uint32 timestamp; Uint32 windowID; Uint32 which;
   Uint32 state; Sint32 x; Sint32 y; Sint32 xrel; Sint32 yrel; */
typedef struct {
    unsigned int type, timestamp, windowID, which, state;
    int x, y, xrel, yrel;
} SDL_MouseMotionEvent;

/* SDL_Event union -- 56 byte, padding memastikan ukurannya cukup
   untuk semua varian event SDL2 (lebih dari cukup, aman overlay). */
/* SDL_MouseWheelEvent (v26.6):
   Uint32 type, timestamp, windowID, which; Sint32 x, y; Uint32 direction */
typedef struct {
    unsigned int type, timestamp, windowID, which;
    int x, y;
    unsigned int direction;
} SDL_MouseWheelEvent;

typedef union {
    unsigned int type;
    SDL_KeyboardEvent key;
    SDL_MouseButtonEvent button;
    SDL_MouseMotionEvent motion;
    SDL_MouseWheelEvent wheel;
    char _padding[64];
} SDL_Event;

#define SDL_INIT_VIDEO 0x00000020u
#define SDL_WINDOWPOS_UNDEFINED 0x1FFF0000u
#define SDL_WINDOW_SHOWN 0x00000004u
#define SDL_RENDERER_ACCELERATED 0x00000002u
#define SDL_RENDERER_PRESENTVSYNC 0x00000004u
#define SDL_QUIT_EVENT 0x100u
#define SDL_KEYDOWN_EVENT 0x300u
#define SDL_KEYUP_EVENT 0x301u
#define SDL_MOUSEBUTTONDOWN_EVENT 0x401u
#define SDL_MOUSEBUTTONUP_EVENT 0x402u
#define SDL_MOUSEMOTION_EVENT 0x400u
#define SDL_MOUSEWHEEL_EVENT 0x403u
#define SDL_BLENDMODE_BLEND_ 1

typedef void SDL_Window;
typedef void SDL_Renderer;

/* v26.7: awalan SDL_Surface (flags, format, w, h -- layout ABI publik SDL2) */
typedef struct { unsigned int flags; void* format; int w, h; } SDL_SurfacePrefix;

/* v26.7: SDL_AudioSpec (layout ABI publik SDL2) */
typedef void (*SDL_AudioCallback_)(void* userdata, unsigned char* stream, int len);
typedef struct {
    int freq;
    unsigned short format;
    unsigned char channels, silence;
    unsigned short samples, padding;
    unsigned int size;
    SDL_AudioCallback_ callback;
    void* userdata;
} SDL_AudioSpec;
#define SDL_INIT_AUDIO_ 0x00000010u

/* ===================== 2) Pointer fungsi diisi via dlsym ===================== */

static void* sdlHandle = NULL;
static int sdlLoadAttempted = 0;
static int sdlLoadOk = 0;

static int      (*p_SDL_Init)(unsigned int flags);
static void     (*p_SDL_Quit)(void);
static SDL_Window* (*p_SDL_CreateWindow)(const char* title, int x, int y, int w, int h, unsigned int flags);
static void     (*p_SDL_DestroyWindow)(SDL_Window*);
static SDL_Renderer* (*p_SDL_CreateRenderer)(SDL_Window*, int index, unsigned int flags);
static void     (*p_SDL_DestroyRenderer)(SDL_Renderer*);
static int      (*p_SDL_SetRenderDrawColor)(SDL_Renderer*, unsigned char r, unsigned char g, unsigned char b, unsigned char a);
static int      (*p_SDL_RenderClear)(SDL_Renderer*);
static void     (*p_SDL_RenderPresent)(SDL_Renderer*);
static int      (*p_SDL_RenderFillRect)(SDL_Renderer*, const SDL_Rect*);
static int      (*p_SDL_RenderDrawRect)(SDL_Renderer*, const SDL_Rect*);
static int      (*p_SDL_RenderDrawLine)(SDL_Renderer*, int x1, int y1, int x2, int y2);
static int      (*p_SDL_RenderDrawPoint)(SDL_Renderer*, int x, int y);
static int      (*p_SDL_PollEvent)(SDL_Event*);
static const char* (*p_SDL_GetError)(void);
static void     (*p_SDL_Delay)(unsigned int ms);
static const unsigned char* (*p_SDL_GetKeyboardState)(int* numkeys);
static int      (*p_SDL_GetMouseState)(int* x, int* y);
static int      (*p_SDL_GetScancodeFromName)(const char* name);
/* v26.6 */
static int      (*p_SDL_SetRenderDrawBlendMode)(SDL_Renderer*, int blendMode);
static unsigned int (*p_SDL_GetTicks)(void);
static void     (*p_SDL_SetWindowTitle)(SDL_Window*, const char* title);
static int      (*p_SDL_GetRendererOutputSize)(SDL_Renderer*, int* w, int* h);
static int      (*p_SDL_RenderReadPixels)(SDL_Renderer*, const SDL_Rect* rect, unsigned int format, void* pixels, int pitch);
/* v26.7: gambar */
static void*    (*p_SDL_RWFromFile)(const char* file, const char* mode);
static SDL_SurfacePrefix* (*p_SDL_LoadBMP_RW)(void* rw, int freesrc);
static int      (*p_SDL_SetColorKey)(SDL_SurfacePrefix*, int flag, unsigned int key);
static unsigned int (*p_SDL_MapRGB)(const void* format, unsigned char r, unsigned char g, unsigned char b);
static int      (*p_SDL_SetHint)(const char* name, const char* value);
static void*    (*p_SDL_CreateTextureFromSurface)(SDL_Renderer*, SDL_SurfacePrefix*);
static void     (*p_SDL_FreeSurface)(SDL_SurfacePrefix*);
static void     (*p_SDL_DestroyTexture)(void*);
static int      (*p_SDL_SetTextureBlendMode)(void*, int blendMode);
static int      (*p_SDL_SetTextureAlphaMod)(void*, unsigned char alpha);
static int      (*p_SDL_RenderCopyEx)(SDL_Renderer*, void* tex, const SDL_Rect* src, const SDL_Rect* dst, double angle, const void* center, int flip);
static void*    (*p_SDL_CreateTexture)(SDL_Renderer*, unsigned int format, int access, int w, int h);
static int      (*p_SDL_UpdateTexture)(void*, const SDL_Rect* rect, const void* pixels, int pitch);
static int      (*p_SDL_SetTextureColorMod)(void*, unsigned char r, unsigned char g, unsigned char b);
/* v26.7: audio */
static int      (*p_SDL_InitSubSystem)(unsigned int flags);
static void     (*p_SDL_QuitSubSystem)(unsigned int flags);
static unsigned int (*p_SDL_OpenAudioDevice)(const char* dev, int iscapture, const SDL_AudioSpec* want, SDL_AudioSpec* have, int allowed);
static void     (*p_SDL_PauseAudioDevice)(unsigned int dev, int pause_on);
static void     (*p_SDL_CloseAudioDevice)(unsigned int dev);
static void     (*p_SDL_LockAudioDevice)(unsigned int dev);
static void     (*p_SDL_UnlockAudioDevice)(unsigned int dev);

/* v27.5: gamepad/joystick (SDL_GameController API). Fungsi-fungsi ini
   SUDAH menjadi bagian dari libSDL2 inti (bukan library terpisah
   seperti SDL2_image/SDL2_ttf), tapi tetap di-load lewat dlsym()
   TERPISAH dari LOADSYM wajib di loadSDLSyms() -- supaya kalau ada
   sistem dengan SDL2 yang sangat tua tanpa simbol ini, modul grafis
   LAIN (gambar, suara, dst) tetap jalan normal; hanya builtin Gamepad*
   yang akan memberi pesan "tidak didukung" alih-alih bikin SELURUH
   window/grafis gagal load. Subsystem SDL_INIT_GAMECONTROLLER juga
   diinit malas (lazy) saat builtin Gamepad* pertama dipanggil, sama
   seperti pola audio (ensureAudio) -- tidak mengubah SDL_Init(VIDEO)
   yang sudah ada di loadSDL(). */
#define SDL_INIT_GAMECONTROLLER_ 0x00002000u
#define SDL_INIT_JOYSTICK_       0x00000200u
typedef void SDL_GameController_;
static int      (*p_SDL_NumJoysticks)(void) = NULL;
static int      (*p_SDL_IsGameController)(int joystick_index) = NULL;
static SDL_GameController_* (*p_SDL_GameControllerOpen)(int joystick_index) = NULL;
static void     (*p_SDL_GameControllerClose)(SDL_GameController_*) = NULL;
static int      (*p_SDL_GameControllerGetAttached)(SDL_GameController_*) = NULL;
static const char* (*p_SDL_GameControllerName)(SDL_GameController_*) = NULL;
static unsigned char (*p_SDL_GameControllerGetButton)(SDL_GameController_*, int button) = NULL;
static short    (*p_SDL_GameControllerGetAxis)(SDL_GameController_*, int axis) = NULL;
static int      (*p_SDL_GameControllerRumble)(SDL_GameController_*, unsigned short low, unsigned short high, unsigned int durationMs) = NULL;
static int gamepadSymsTried = 0, gamepadSymsOk = 0;
static int gamepadSubsystemOk = 0;
#define MAX_GAMEPAD 4
static SDL_GameController_* g_gamepad[MAX_GAMEPAD] = {0};

#define LOADSYM(var, name) do { \
        *(void**)(&(var)) = dlsym(sdlHandle, name); \
        if (!(var)) { fprintf(stderr, "*** GRAFIS: gagal memuat simbol SDL2 '%s' ***\n", name); return 0; } \
    } while (0)

static int symsAttempted = 0, symsOk = 0;

/* v26.7: memuat library + semua simbol. Dipisah dari SDL_Init(VIDEO) supaya
   audio (Nada/Mainkan) tetap bisa jalan tanpa window / di mesin tanpa layar. */
static int loadSDLSyms(void) {
    if (symsAttempted) return symsOk;
    symsAttempted = 1;

    const char* candidates[] = {
        "libSDL2-2.0.so.0", "libSDL2.so", "libSDL2-2.0.so", "libSDL2.dylib", NULL
    };
    for (int i = 0; candidates[i]; i++) {
        sdlHandle = dlopen(candidates[i], RTLD_NOW | RTLD_GLOBAL);
        if (sdlHandle) break;
    }
    if (!sdlHandle) {
        fprintf(stderr, "*** GRAFIS: libSDL2 tidak ditemukan di sistem ini.\n"
                        "    Pasang paket runtime SDL2, contoh di Debian/Ubuntu:\n"
                        "        sudo apt-get install libsdl2-2.0-0\n"
                        "    lalu jalankan ulang program ini. ***\n");
        return 0;
    }

    LOADSYM(p_SDL_Init, "SDL_Init");
    LOADSYM(p_SDL_Quit, "SDL_Quit");
    LOADSYM(p_SDL_CreateWindow, "SDL_CreateWindow");
    LOADSYM(p_SDL_DestroyWindow, "SDL_DestroyWindow");
    LOADSYM(p_SDL_CreateRenderer, "SDL_CreateRenderer");
    LOADSYM(p_SDL_DestroyRenderer, "SDL_DestroyRenderer");
    LOADSYM(p_SDL_SetRenderDrawColor, "SDL_SetRenderDrawColor");
    LOADSYM(p_SDL_RenderClear, "SDL_RenderClear");
    LOADSYM(p_SDL_RenderPresent, "SDL_RenderPresent");
    LOADSYM(p_SDL_RenderFillRect, "SDL_RenderFillRect");
    LOADSYM(p_SDL_RenderDrawRect, "SDL_RenderDrawRect");
    LOADSYM(p_SDL_RenderDrawLine, "SDL_RenderDrawLine");
    LOADSYM(p_SDL_RenderDrawPoint, "SDL_RenderDrawPoint");
    LOADSYM(p_SDL_PollEvent, "SDL_PollEvent");
    LOADSYM(p_SDL_GetError, "SDL_GetError");
    LOADSYM(p_SDL_Delay, "SDL_Delay");
    LOADSYM(p_SDL_GetKeyboardState, "SDL_GetKeyboardState");
    LOADSYM(p_SDL_GetMouseState, "SDL_GetMouseState");
    LOADSYM(p_SDL_GetScancodeFromName, "SDL_GetScancodeFromName");
    LOADSYM(p_SDL_SetRenderDrawBlendMode, "SDL_SetRenderDrawBlendMode");
    LOADSYM(p_SDL_GetTicks, "SDL_GetTicks");
    LOADSYM(p_SDL_SetWindowTitle, "SDL_SetWindowTitle");
    LOADSYM(p_SDL_GetRendererOutputSize, "SDL_GetRendererOutputSize");
    LOADSYM(p_SDL_RenderReadPixels, "SDL_RenderReadPixels");
    LOADSYM(p_SDL_RWFromFile, "SDL_RWFromFile");
    LOADSYM(p_SDL_LoadBMP_RW, "SDL_LoadBMP_RW");
    LOADSYM(p_SDL_SetColorKey, "SDL_SetColorKey");
    LOADSYM(p_SDL_MapRGB, "SDL_MapRGB");
    LOADSYM(p_SDL_SetHint, "SDL_SetHint");
    LOADSYM(p_SDL_CreateTextureFromSurface, "SDL_CreateTextureFromSurface");
    LOADSYM(p_SDL_FreeSurface, "SDL_FreeSurface");
    LOADSYM(p_SDL_DestroyTexture, "SDL_DestroyTexture");
    LOADSYM(p_SDL_SetTextureBlendMode, "SDL_SetTextureBlendMode");
    LOADSYM(p_SDL_SetTextureAlphaMod, "SDL_SetTextureAlphaMod");
    LOADSYM(p_SDL_RenderCopyEx, "SDL_RenderCopyEx");
    LOADSYM(p_SDL_CreateTexture, "SDL_CreateTexture");
    LOADSYM(p_SDL_UpdateTexture, "SDL_UpdateTexture");
    LOADSYM(p_SDL_SetTextureColorMod, "SDL_SetTextureColorMod");
    LOADSYM(p_SDL_InitSubSystem, "SDL_InitSubSystem");
    LOADSYM(p_SDL_QuitSubSystem, "SDL_QuitSubSystem");
    LOADSYM(p_SDL_OpenAudioDevice, "SDL_OpenAudioDevice");
    LOADSYM(p_SDL_PauseAudioDevice, "SDL_PauseAudioDevice");
    LOADSYM(p_SDL_CloseAudioDevice, "SDL_CloseAudioDevice");
    LOADSYM(p_SDL_LockAudioDevice, "SDL_LockAudioDevice");
    LOADSYM(p_SDL_UnlockAudioDevice, "SDL_UnlockAudioDevice");
    symsOk = 1;
    return 1;
}

static int loadSDL(void) {
    if (sdlLoadAttempted) return sdlLoadOk;
    sdlLoadAttempted = 1;
    if (!loadSDLSyms()) return 0;

    if (p_SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "*** GRAFIS: SDL_Init gagal: %s ***\n", p_SDL_GetError());
        return 0;
    }
    sdlLoadOk = 1;
    return 1;
}

/* ===================== 3) State modul ===================== */

static SDL_Window* g_window = NULL;
static SDL_Renderer* g_renderer = NULL;
static int g_windowOpen = 0;
static int g_windowW = 0, g_windowH = 0; /* v26.5: dari GrafisBuka untuk GrafisLebar/Tinggi */
static int g_mouseX = 0, g_mouseY = 0;
static int g_mouseDown[6] = {0};       /* index 1..3 dipakai (kiri/tengah/kanan) */
static int g_mouseClickedThisFrame[6] = {0};
static int g_wheelY = 0;               /* v26.6: putaran roda mouse sejak GrafisJalan terakhir */
static unsigned char g_keyPressedThisFrame[512]; /* v26.6: tombol yang BARU ditekan di frame ini */
static int g_mouseReleasedThisFrame[6] = {0};   /* v26.8 */
static unsigned char g_keyReleasedThisFrame[512]; /* v26.8 */
static int g_alpha = 255;              /* v26.6: transparansi global (0-255) untuk semua gambar */

/* ===================== 4) Util internal ===================== */

static void errAt(const char* fmt, const char* extra) {
    fprintf(stderr, "*** GRAFIS: ");
    fprintf(stderr, fmt, extra);
    fprintf(stderr, " ***\n");
}

static int ensureWindowOpen(void) {
    if (!g_windowOpen || !g_renderer) {
        errAt("belum ada window terbuka. Panggil BukaLayar(lebar, tinggi, judul) dulu.%s", "");
        return 0;
    }
    return 1;
}

/* v26.6: cek jumlah & tipe argumen. Sebelumnya args[] dibaca langsung
   tanpa cek argc, jadi GrafisKotak(1,2) membaca memori sampah. Sekarang
   jumlah argumen kurang / bukan angka -> pesan error jelas + hasil 0. */
static int checkArgs(const char* fn, Value* args, int argc, int nNum) {
    if (argc < nNum) {
        fprintf(stderr, "*** GRAFIS: %s butuh minimal %d argumen, tapi hanya diberi %d ***\n", fn, nNum, argc);
        return 0;
    }
    for (int i = 0; i < nNum; i++) {
        if (args[i].type != 0) {
            fprintf(stderr, "*** GRAFIS: %s: argumen ke-%d harus berupa angka ***\n", fn, i + 1);
            return 0;
        }
    }
    return 1;
}

#define NEED_WINDOW() do { if (!ensureWindowOpen()) { *outResult = makeNumber(0); return 1; } } while (0)
#define NEED_NUMS(n)  do { if (!checkArgs(name, args, argc, (n))) { *outResult = makeNumber(0); return 1; } } while (0)

static int clamp255(double v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (int)v;
}

/* v27: kamera scroll. Antara KameraMulai(x,y) dan KameraSelesai(), semua
   gambar (Kotak, Lingkaran, Garis, Gambar, dst) digeser -(x,y) -- jadi
   skrip tetap pakai koordinat DUNIA, bukan koordinat layar, buat level
   yang lebih besar dari layar (platformer/RPG). Panggilan Teks()/UI di
   LUAR blok KameraMulai/KameraSelesai tidak ikut tergeser (cocok buat HUD).
   Satu-satunya choke point: R_FillRect/R_DrawRect/R_DrawLine/R_DrawPoint
   di bawah, dan drawImage() -- semua fungsi gambar lain sudah lewat salah
   satu dari ini. */
static int g_camActive = 0;
static double g_camX = 0.0, g_camY = 0.0;
static inline int camX(int x) { return g_camActive ? x - (int)g_camX : x; }
static inline int camY(int y) { return g_camActive ? y - (int)g_camY : y; }

static void R_FillRect(const SDL_Rect* r) {
    SDL_Rect rr = *r; rr.x = camX(rr.x); rr.y = camY(rr.y);
    p_SDL_RenderFillRect(g_renderer, &rr);
}
static void R_DrawRect(const SDL_Rect* r) {
    SDL_Rect rr = *r; rr.x = camX(rr.x); rr.y = camY(rr.y);
    p_SDL_RenderDrawRect(g_renderer, &rr);
}
static void R_DrawLine(int x1, int y1, int x2, int y2) {
    p_SDL_RenderDrawLine(g_renderer, camX(x1), camY(y1), camX(x2), camY(y2));
}
static void R_DrawPoint(int x, int y) {
    p_SDL_RenderDrawPoint(g_renderer, camX(x), camY(y));
}

/* v26.6: warna r,g,b diambil dari 3 Value berurutan, nilai di luar 0-255
   di-clamp (dulu dibungkus/overflow oleh SDL), alpha dari GrafisAlpha(). */
static void setDrawColor(const Value* c) {
    p_SDL_SetRenderDrawColor(g_renderer, clamp255(c[0].num), clamp255(c[1].num), clamp255(c[2].num), g_alpha);
}

static void hline(int x1, int x2, int y) {
    R_DrawLine(x1, y, x2, y);
}

/* Lingkaran terisi penuh (bukan cuma outline) via algoritma midpoint,
   digambar sebagai rangkaian garis horizontal per baris -- SDL2 tidak
   menyediakan fill-circle bawaan. */
static void fillCircle(int cx, int cy, int radius) {
    if (radius < 0) radius = -radius;
    for (int dy = -radius; dy <= radius; dy++) {
        int dx = (int)floor(sqrt((double)(radius*radius - dy*dy)) + 0.5);
        hline(cx-dx, cx+dx, cy+dy);
    }
}

/* Outline lingkaran (dipakai kalau isi=Salah) via midpoint circle
   algorithm klasik, titik demi titik di 8 oktan. */
static void outlineCircle(int cx, int cy, int radius) {
    if (radius < 0) radius = -radius;
    int x = radius, y = 0, err = 0;
    while (x >= y) {
        R_DrawPoint(cx+x, cy+y);
        R_DrawPoint(cx+y, cy+x);
        R_DrawPoint(cx-y, cy+x);
        R_DrawPoint(cx-x, cy+y);
        R_DrawPoint(cx-x, cy-y);
        R_DrawPoint(cx-y, cy-x);
        R_DrawPoint(cx+y, cy-x);
        R_DrawPoint(cx+x, cy-y);
        y++;
        if (err <= 0) { err += 2*y + 1; }
        if (err > 0)  { x--; err -= 2*x + 1; }
    }
}

/* v26.6: elips terisi, sapuan per baris: lebar tiap baris = rx*sqrt(1-(dy/ry)^2). */
static void fillEllipse(int cx, int cy, int rx, int ry) {
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if (rx == 0 || ry == 0) { R_DrawLine(cx-rx, cy-ry, cx+rx, cy+ry); return; }
    for (int dy = -ry; dy <= ry; dy++) {
        double t = (double)dy / ry;
        double d = 1.0 - t*t;
        if (d < 0) d = 0;
        int dx = (int)floor(rx * sqrt(d) + 0.5);
        hline(cx-dx, cx+dx, cy+dy);
    }
}

/* v26.6: outline elips = poligon sisi banyak yang rapat. */
static void outlineEllipse(int cx, int cy, int rx, int ry) {
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    int n = (rx + ry) * 2;
    if (n < 24) n = 24;
    if (n > 2000) n = 2000;
    int px = cx + rx, py = cy;
    for (int i = 1; i <= n; i++) {
        double a = 6.283185307179586 * i / n;
        int x = cx + (int)floor(rx * cos(a) + 0.5);
        int y = cy + (int)floor(ry * sin(a) + 0.5);
        R_DrawLine(px, py, x, y);
        px = x; py = y;
    }
}

/* v26.5: normalisasi rect dengan w/h negatif (mis. GrafisKotak dipanggil
   dengan lebar/tinggi minus, umum terjadi kalau orang menghitung w/h
   dari selisih dua titik tanpa cek urutan). Tanpa ini, SDL2 menerima
   rect itu tanpa error tapi tidak menggambar apa pun -- membingungkan
   karena programnya "jalan" tapi kotaknya hilang diam-diam. */
static SDL_Rect normalizeRect(int x, int y, int w, int h) {
    SDL_Rect r;
    r.x = (w < 0) ? x + w : x;
    r.y = (h < 0) ? y + h : y;
    r.w = (w < 0) ? -w : w;
    r.h = (h < 0) ? -h : h;
    return r;
}

/* v26.5: segitiga terisi via scanline fill (urutkan 3 titik secara-y,
   lalu sapu baris demi baris, interpolasi linear batas kiri/kanan).
   Standar untuk rasterisasi segitiga tanpa butuh library tambahan. */
static void fillTriangle(int x1,int y1, int x2,int y2, int x3,int y3) {
    /* urutkan titik berdasarkan y: (x1,y1) teratas, (x3,y3) terbawah */
    if (y1>y2) { int tx=x1,ty=y1; x1=x2;y1=y2; x2=tx;y2=ty; }
    if (y1>y3) { int tx=x1,ty=y1; x1=x3;y1=y3; x3=tx;y3=ty; }
    if (y2>y3) { int tx=x2,ty=y2; x2=x3;y2=y3; x3=tx;y3=ty; }

    for (int y=y1; y<=y3; y++) {
        int xa;
        /* sisi panjang: dari titik 1 ke titik 3 */
        if (y3 != y1) xa = x1 + (int)((long)(x3-x1) * (y-y1) / (y3-y1));
        else xa = x1;

        int xb;
        if (y < y2) {
            /* separuh atas: sisi dari titik 1 ke titik 2 */
            xb = (y2 != y1) ? x1 + (int)((long)(x2-x1) * (y-y1) / (y2-y1)) : x2;
        } else {
            /* separuh bawah: sisi dari titik 2 ke titik 3 */
            xb = (y3 != y2) ? x2 + (int)((long)(x3-x2) * (y-y2) / (y3-y2)) : x3;
        }
        int lo = xa < xb ? xa : xb;
        int hi = xa < xb ? xb : xa;
        hline(lo, hi, y);
    }
}

static void outlineTriangle(int x1,int y1,int x2,int y2,int x3,int y3) {
    R_DrawLine(x1,y1, x2,y2);
    R_DrawLine(x2,y2, x3,y3);
    R_DrawLine(x3,y3, x1,y1);
}

/* v26.6: garis dengan ketebalan bebas = persegi panjang miring yang
   digambar sebagai 2 segitiga terisi. Tebal <= 1 jatuh ke garis biasa. */
static void thickLine(int x1, int y1, int x2, int y2, int t) {
    if (t <= 1) { R_DrawLine(x1, y1, x2, y2); return; }
    double dx = x2 - x1, dy = y2 - y1;
    double len = sqrt(dx*dx + dy*dy);
    if (len < 0.5) { fillCircle(x1, y1, t / 2); return; }
    double nx = -dy / len * t / 2.0, ny = dx / len * t / 2.0;
    int ax = (int)floor(x1 + nx + 0.5), ay = (int)floor(y1 + ny + 0.5);
    int bx = (int)floor(x1 - nx + 0.5), by = (int)floor(y1 - ny + 0.5);
    int cx = (int)floor(x2 - nx + 0.5), cy = (int)floor(y2 - ny + 0.5);
    int dx2 = (int)floor(x2 + nx + 0.5), dy2 = (int)floor(y2 + ny + 0.5);
    fillTriangle(ax, ay, bx, by, cx, cy);
    fillTriangle(ax, ay, cx, cy, dx2, dy2);
}

/* v26.6: kotak sudut membulat. Terisi: tiap baris dipotong sesuai
   lengkung sudut. Outline: 4 sisi lurus + 4 busur seperempat lingkaran. */
static void fillRoundRect(SDL_Rect rc, int r) {
    for (int i = 0; i < rc.h; i++) {
        int d = -1, inset = 0;
        if (i < r) d = r - 1 - i;
        else if (i >= rc.h - r) d = i - (rc.h - r);
        if (d >= 0) {
            double dy = d + 0.5;
            double dxv = sqrt((double)r*r - dy*dy);
            inset = r - (int)floor(dxv + 0.5);
        }
        hline(rc.x + inset, rc.x + rc.w - 1 - inset, rc.y + i);
    }
}

static void outlineRoundRect(SDL_Rect rc, int r) {
    int x2 = rc.x + rc.w - 1, y2 = rc.y + rc.h - 1;
    R_DrawLine(rc.x + r, rc.y, x2 - r, rc.y);
    R_DrawLine(rc.x + r, y2, x2 - r, y2);
    R_DrawLine(rc.x, rc.y + r, rc.x, y2 - r);
    R_DrawLine(x2, rc.y + r, x2, y2 - r);
    int n = r * 2; if (n < 6) n = 6;
    int ccx[4] = { rc.x + r, x2 - r, rc.x + r, x2 - r };
    int ccy[4] = { rc.y + r, rc.y + r, y2 - r, y2 - r };
    int sx[4] = { -1, 1, -1, 1 };
    int sy[4] = { -1, -1, 1, 1 };
    for (int k = 0; k < 4; k++) {
        int px = ccx[k] + sx[k] * r, py = ccy[k];
        for (int i = 1; i <= n; i++) {
            double a = 1.5707963267948966 * i / n;
            int x = ccx[k] + sx[k] * (int)floor(r * cos(a) + 0.5);
            int y = ccy[k] + sy[k] * (int)floor(r * sin(a) + 0.5);
            R_DrawLine(px, py, x, y);
            px = x; py = y;
        }
    }
}

/* ---- v26.6: teks. Font bitmap 5x7 bawaan (ASCII 32-126), jadi tidak
   butuh SDL_ttf / file font apa pun. Tiap baris glyph = 1 byte, bit 4
   (0x10) = piksel paling kiri. Skala 1 = 5x7 piksel, skala n = n kali
   lipat. Jarak antar huruf 1 piksel*skala, tinggi baris 8*skala. */
static const unsigned char font5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /*   */
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, /* ! */
    {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, /* " */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* # */
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, /* $ */
    {0x19,0x19,0x02,0x04,0x08,0x13,0x13}, /* % */
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, /* & */
    {0x04,0x04,0x08,0x00,0x00,0x00,0x00}, /* ' */
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* ( */
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* ) */
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, /* (*) */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
    {0x00,0x00,0x00,0x00,0x0C,0x04,0x08}, /* , */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* . */
    {0x01,0x01,0x02,0x04,0x08,0x10,0x10}, /* (/) */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, /* : */
    {0x00,0x0C,0x0C,0x00,0x0C,0x04,0x08}, /* ; */
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* < */
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, /* = */
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* > */
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, /* ? */
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, /* @ */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, /* [ */
    {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, /* (\) */
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, /* ] */
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, /* ^ */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* _ */
    {0x08,0x04,0x02,0x00,0x00,0x00,0x00}, /* ` */
    {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F}, /* a */
    {0x10,0x10,0x16,0x19,0x11,0x11,0x1E}, /* b */
    {0x00,0x00,0x0E,0x10,0x10,0x11,0x0E}, /* c */
    {0x01,0x01,0x0D,0x13,0x11,0x11,0x0F}, /* d */
    {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E}, /* e */
    {0x06,0x09,0x08,0x1C,0x08,0x08,0x08}, /* f */
    {0x00,0x0F,0x11,0x11,0x0F,0x01,0x0E}, /* g */
    {0x10,0x10,0x16,0x19,0x11,0x11,0x11}, /* h */
    {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E}, /* i */
    {0x02,0x00,0x06,0x02,0x02,0x12,0x0C}, /* j */
    {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, /* k */
    {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E}, /* l */
    {0x00,0x00,0x1A,0x15,0x15,0x11,0x11}, /* m */
    {0x00,0x00,0x16,0x19,0x11,0x11,0x11}, /* n */
    {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E}, /* o */
    {0x00,0x1E,0x11,0x11,0x1E,0x10,0x10}, /* p */
    {0x00,0x0D,0x13,0x11,0x0F,0x01,0x01}, /* q */
    {0x00,0x00,0x16,0x19,0x10,0x10,0x10}, /* r */
    {0x00,0x00,0x0F,0x10,0x0E,0x01,0x1E}, /* s */
    {0x08,0x08,0x1C,0x08,0x08,0x09,0x06}, /* t */
    {0x00,0x00,0x11,0x11,0x11,0x13,0x0D}, /* u */
    {0x00,0x00,0x11,0x11,0x11,0x0A,0x04}, /* v */
    {0x00,0x00,0x11,0x11,0x15,0x15,0x0A}, /* w */
    {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11}, /* x */
    {0x00,0x11,0x11,0x11,0x0F,0x01,0x0E}, /* y */
    {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F}, /* z */
    {0x03,0x04,0x04,0x08,0x04,0x04,0x03}, /* { */
    {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, /* | */
    {0x18,0x04,0x04,0x02,0x04,0x04,0x18}, /* } */
    {0x00,0x08,0x15,0x02,0x00,0x00,0x00}, /* ~ */
};

static void drawGlyph(int x, int y, int ch, int s) {
    if (ch < 32 || ch > 126) ch = '?';
    const unsigned char* g = font5x7[ch - 32];
    for (int row = 0; row < 7; row++) {
        int col = 0;
        while (col < 5) {
            if (g[row] & (1 << (4 - col))) {
                int start = col;
                while (col < 5 && (g[row] & (1 << (4 - col)))) col++;
                SDL_Rect r = { x + start * s, y + row * s, (col - start) * s, s };
                R_FillRect(&r);
            } else col++;
        }
    }
}

/* Byte lanjutan UTF-8 (10xxxxxx) dilewati supaya karakter non-ASCII
   tergambar sebagai satu '?' saja, bukan dua-tiga. */
static void drawText(int x, int y, const char* str, int s) {
    int cx = x;
    for (const unsigned char* p = (const unsigned char*)str; *p; p++) {
        if (*p == '\n') { cx = x; y += 8 * s; continue; }
        if (*p == '\t') { cx += 4 * 6 * s; continue; }
        if (*p >= 0x80 && *p < 0xC0) continue;
        drawGlyph(cx, y, (*p >= 0x80) ? '?' : *p, s);
        cx += 6 * s;
    }
}

static int textWidth(const char* str, int s) {
    int best = 0, cnt = 0;
    for (const unsigned char* p = (const unsigned char*)str; ; p++) {
        if (*p == '\n' || *p == 0) {
            int w = cnt > 0 ? cnt * 6 * s - s : 0;
            if (w > best) best = w;
            cnt = 0;
            if (*p == 0) break;
            continue;
        }
        if (*p == '\t') { cnt += 4; continue; }
        if (*p >= 0x80 && *p < 0xC0) continue;
        cnt++;
    }
    return best;
}

/* Argumen teks boleh string ATAU angka (angka diformat otomatis), jadi
   GrafisTeks(10,10,skor,...) langsung jalan tanpa konversi manual. */
static const char* argAsText(Value v, char* buf, size_t n) {
    if (v.type == 1 && v.str) return v.str;
    if (v.type == 0) {
        if (v.num == floor(v.num) && fabs(v.num) < 1e15) snprintf(buf, n, "%.0f", v.num);
        else snprintf(buf, n, "%g", v.num);
        return buf;
    }
    return "";
}

static int clampScale(Value v) {
    int s = (int)v.num;
    if (s < 1) s = 1;
    if (s > 64) s = 64;
    return s;
}

/* v26.6: screenshot -> file BMP 24-bit (format paling sederhana, bisa dibuka
   di hampir semua viewer). Tanpa library tambahan. */
static void put16(FILE* f, unsigned v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put32(FILE* f, unsigned v) { put16(f, v & 0xFFFF); put16(f, (v >> 16) & 0xFFFF); }

static int saveBMP(const char* path) {
    int w = 0, h = 0;
    if (p_SDL_GetRendererOutputSize(g_renderer, &w, &h) != 0 || w <= 0 || h <= 0) {
        errAt("gagal membaca ukuran layar: %s", p_SDL_GetError());
        return 0;
    }
    unsigned char* px = (unsigned char*)malloc((size_t)w * h * 4);
    if (!px) { errAt("kehabisan memori untuk screenshot.%s", ""); return 0; }
    /* 372645892 = SDL_PIXELFORMAT_ARGB8888; di memori little-endian urutannya B,G,R,A */
    if (p_SDL_RenderReadPixels(g_renderer, NULL, 372645892u, px, w * 4) != 0) {
        errAt("gagal membaca piksel: %s", p_SDL_GetError());
        free(px);
        return 0;
    }
    FILE* f = fopen(path, "wb");
    if (!f) { errAt("tidak bisa menulis file '%s'", path); free(px); return 0; }
    unsigned rowSize = (unsigned)((w * 3 + 3) & ~3);
    fputc('B', f); fputc('M', f);
    put32(f, 54 + rowSize * h); put32(f, 0); put32(f, 54);
    put32(f, 40); put32(f, (unsigned)w); put32(f, (unsigned)h);
    put16(f, 1); put16(f, 24); put32(f, 0); put32(f, rowSize * h);
    put32(f, 2835); put32(f, 2835); put32(f, 0); put32(f, 0);
    unsigned char pad[4] = {0, 0, 0, 0};
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f);
        fwrite(pad, 1, rowSize - (unsigned)w * 3, f);
    }
    fclose(f);
    free(px);
    return 1;
}

/* v26.5: terima nama tombol mouse dalam Bahasa Indonesia ("KIRI",
   "TENGAH", "KANAN") ATAU angka SDL asli (1,2,3) -- dipakai oleh
   GrafisMouseKlik dan GrafisMouseTahan supaya konsisten dengan
   GrafisTombolDitekan yang juga menerima nama string. */
static int resolveMouseButton(Value v) {
    if (v.type == 1 && v.str) {
        if (strcasecmp(v.str,"KIRI")==0) return 1;
        if (strcasecmp(v.str,"TENGAH")==0) return 2;
        if (strcasecmp(v.str,"KANAN")==0) return 3;
        return 1; /* nama tak dikenal -> default kiri, bukan crash */
    }
    int btn = (int)v.num;
    if (btn<1||btn>3) return 1;
    return btn;
}

/* v26.6: nama tombol keyboard -> scancode SDL. Dipakai bersama oleh
   GrafisTombolDitekan (ditahan) dan GrafisTombolTekan (baru ditekan).
   Alias Bahasa Indonesia/umum ke nama resmi SDL2; nama lain (huruf
   tunggal "A", "1", "F5", dll) langsung diteruskan ke SDL. */
static int scancodeFromArg(Value v) {
    if (!sdlLoadOk || v.type != 1 || !v.str) return 0;
    const char* k = v.str;
    const char* n = k;
    if (strcasecmp(k,"KIRI")==0) n="Left";
    else if (strcasecmp(k,"KANAN")==0) n="Right";
    else if (strcasecmp(k,"ATAS")==0) n="Up";
    else if (strcasecmp(k,"BAWAH")==0) n="Down";
    else if (strcasecmp(k,"SPASI")==0) n="Space";
    else if (strcasecmp(k,"ENTER")==0) n="Return";
    else if (strcasecmp(k,"ESC")==0) n="Escape";
    else if (strcasecmp(k,"TAB")==0) n="Tab";
    else if (strcasecmp(k,"HAPUS")==0) n="Backspace";
    else if (strcasecmp(k,"SHIFT")==0) n="Left Shift";
    else if (strcasecmp(k,"CTRL")==0) n="Left Ctrl";
    else if (strcasecmp(k,"ALT")==0) n="Left Alt";
    int sc = p_SDL_GetScancodeFromName(n);
    return sc > 0 ? sc : 0;
}

static void pollEvents(void) {
    for (int i=0;i<6;i++) g_mouseClickedThisFrame[i] = 0;
    memset(g_keyPressedThisFrame, 0, sizeof(g_keyPressedThisFrame));
    memset(g_keyReleasedThisFrame, 0, sizeof(g_keyReleasedThisFrame));
    for (int i=0;i<6;i++) g_mouseReleasedThisFrame[i] = 0;
    g_wheelY = 0;
#ifdef MYBAHASA_TEST_EVENTS
    /* hanya untuk pengujian otomatis: menyuntik event palsu per frame */
    static int tf = 0; tf++;
    if (tf == 2) { g_keyPressedThisFrame[44] = 1; }                       /* SPASI ditekan */
    if (tf == 3) { g_keyPressedThisFrame[4] = 1; }                        /* A ditekan */
    if (tf == 4) { g_keyReleasedThisFrame[44] = 1; g_mouseClickedThisFrame[1] = 1; g_mouseDown[1] = 1; }
    if (tf == 5) { g_mouseReleasedThisFrame[1] = 1; g_mouseDown[1] = 0; g_keyPressedThisFrame[22] = 1; }  /* S */
#endif
    SDL_Event ev;
    while (p_SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT_EVENT) {
            g_windowOpen = 0;
        } else if (ev.type == SDL_MOUSEBUTTONDOWN_EVENT) {
            int b = ev.button.button;
            if (b>=0 && b<6) { g_mouseDown[b]=1; g_mouseClickedThisFrame[b]=1; }
        } else if (ev.type == SDL_MOUSEBUTTONUP_EVENT) {
            int b = ev.button.button;
            if (b>=0 && b<6) { g_mouseDown[b]=0; g_mouseReleasedThisFrame[b]=1; }
        } else if (ev.type == SDL_MOUSEWHEEL_EVENT) {
            g_wheelY += ev.wheel.y;
        } else if (ev.type == SDL_KEYDOWN_EVENT) {
            unsigned sc = ev.key.scancode;
            if (!ev.key.repeat && sc < 512) g_keyPressedThisFrame[sc] = 1;
        } else if (ev.type == SDL_KEYUP_EVENT) {
            unsigned sc = ev.key.scancode;
            if (sc < 512) g_keyReleasedThisFrame[sc] = 1;
        }
    }
    p_SDL_GetMouseState(&g_mouseX, &g_mouseY);
}

/* ===================== v26.7: gambar/sprite, poligon, gradien ===================== */

typedef struct { void* tex; int w, h; } ImgSlot;
#define MAX_IMG 256
static ImgSlot g_img[MAX_IMG];
static int g_imgFilter = 0;            /* 0 = piksel (nearest), 1 = halus (linear) */
static void* imgLibHandle = NULL;
static int imgLibTried = 0;
static SDL_SurfacePrefix* (*p_IMG_Load)(const char*) = NULL;

static void freeAllTextures(void) {
    for (int i = 0; i < MAX_IMG; i++) {
        if (g_img[i].tex && p_SDL_DestroyTexture) p_SDL_DestroyTexture(g_img[i].tex);
        g_img[i].tex = NULL; g_img[i].w = g_img[i].h = 0;
    }
}

/* BMP dimuat langsung oleh SDL2 (tanpa library tambahan). PNG/JPG dicoba
   lewat libSDL2_image kalau terpasang (dlopen, sama seperti SDL2 sendiri);
   kalau tidak ada, muncul pesan yang jelas. */
static SDL_SurfacePrefix* loadSurface(const char* path) {
    size_t n = strlen(path);
    if (n >= 4 && strcasecmp(path + n - 4, ".bmp") == 0)
        return p_SDL_LoadBMP_RW(p_SDL_RWFromFile(path, "rb"), 1);
    if (!imgLibTried) {
        imgLibTried = 1;
        const char* cand[] = { "libSDL2_image-2.0.so.0", "libSDL2_image.so", "libSDL2_image-2.0.0.dylib", NULL };
        for (int i = 0; cand[i]; i++) { imgLibHandle = dlopen(cand[i], RTLD_NOW); if (imgLibHandle) break; }
        if (imgLibHandle) *(void**)(&p_IMG_Load) = dlsym(imgLibHandle, "IMG_Load");
    }
    if (p_IMG_Load) return p_IMG_Load(path);
    fprintf(stderr, "*** GRAFIS: format selain .bmp butuh libSDL2_image. Pasang paket libsdl2-image-2.0-0 "
                    "(Debian/Ubuntu), atau konversi gambarnya ke .bmp. ***\n");
    return NULL;
}

static int loadImage(const char* path, int useKey, int kr, int kg, int kb) {
    FILE* t = fopen(path, "rb");
    if (!t) { errAt("file gambar '%s' tidak ditemukan", path); return 0; }
    fclose(t);
    int slot = -1;
    for (int i = 0; i < MAX_IMG; i++) if (!g_img[i].tex) { slot = i; break; }
    if (slot < 0) { errAt("terlalu banyak gambar dimuat (maks 256), pakai BuangGambar().%s", ""); return 0; }
    SDL_SurfacePrefix* s = loadSurface(path);
    if (!s) { errAt("gagal memuat gambar '%s'", path); return 0; }
    if (useKey) p_SDL_SetColorKey(s, 1, p_SDL_MapRGB(s->format, (unsigned char)kr, (unsigned char)kg, (unsigned char)kb));
    p_SDL_SetHint("SDL_RENDER_SCALE_QUALITY", g_imgFilter ? "1" : "0");
    void* tex = p_SDL_CreateTextureFromSurface(g_renderer, s);
    int w = s->w, h = s->h;
    p_SDL_FreeSurface(s);
    if (!tex) { errAt("gagal membuat tekstur: %s", p_SDL_GetError()); return 0; }
    p_SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND_);
    g_img[slot].tex = tex; g_img[slot].w = w; g_img[slot].h = h;
    return slot + 1;
}

static ImgSlot* imgGet(const char* fn, Value v) {
    int id = (v.type == 0) ? (int)v.num : 0;
    if (id < 1 || id > MAX_IMG || !g_img[id - 1].tex) {
        fprintf(stderr, "*** GRAFIS: %s: id gambar tidak valid (pakai hasil MuatGambar, dan jangan sudah dibuang) ***\n", fn);
        return NULL;
    }
    return &g_img[id - 1];
}

/* w/h negatif = cermin (flip), posisi x,y tetap pojok kiri-atas */
static SDL_Rect rectFlip(int x, int y, int w, int h, int* flip) {
    *flip = 0;
    if (w < 0) { w = -w; *flip |= 1; }
    if (h < 0) { h = -h; *flip |= 2; }
    SDL_Rect r = { x, y, w, h };
    return r;
}

static void drawImage(ImgSlot* im, const SDL_Rect* src, const SDL_Rect* dst, double angle, int flip) {
    p_SDL_SetTextureAlphaMod(im->tex, (unsigned char)g_alpha);
    SDL_Rect d = *dst; d.x = camX(d.x); d.y = camY(d.y);
    p_SDL_RenderCopyEx(g_renderer, im->tex, src, &d, angle, NULL, flip);
}

/* ---- poligon: titik boleh [x1,y1,x2,y2,...] atau [[x1,y1],[x2,y2],...] ---- */
#define MAX_POLY 4096
static int readPoints(Value arr, double* px, double* py) {
    int n = 0;
    if (arr.arrLen > 0 && arr.arr[0].type == 2) {
        if (arr.arrLen > MAX_POLY) return -1;
        for (int i = 0; i < arr.arrLen; i++) {
            Value p = arr.arr[i];
            if (p.type != 2 || p.arrLen < 2 || p.arr[0].type != 0 || p.arr[1].type != 0) return -1;
            px[n] = p.arr[0].num; py[n] = p.arr[1].num; n++;
        }
    } else {
        if (arr.arrLen % 2 != 0 || arr.arrLen / 2 > MAX_POLY) return -1;
        for (int i = 0; i + 1 < arr.arrLen; i += 2) {
            if (arr.arr[i].type != 0 || arr.arr[i+1].type != 0) return -1;
            px[n] = arr.arr[i].num; py[n] = arr.arr[i+1].num; n++;
        }
    }
    return n;
}

static int cmpDouble(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return (x > y) - (x < y);
}

/* Isi poligon bebas (termasuk cekung) dengan aturan even-odd: tiap baris
   dicari titik potong dengan semua sisi, diurutkan, lalu diisi berpasangan. */
static void fillPolygon(const double* px, const double* py, int n) {
    double minY = py[0], maxY = py[0];
    for (int i = 1; i < n; i++) { if (py[i] < minY) minY = py[i]; if (py[i] > maxY) maxY = py[i]; }
    double* xs = (double*)malloc(sizeof(double) * (size_t)n);
    if (!xs) return;
    for (int y = (int)floor(minY); y <= (int)ceil(maxY); y++) {
        double yc = y + 0.5;
        int c = 0;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            double y1 = py[i], y2 = py[j];
            if ((y1 <= yc && y2 > yc) || (y2 <= yc && y1 > yc))
                xs[c++] = px[i] + (yc - y1) * (px[j] - px[i]) / (y2 - y1);
        }
        qsort(xs, (size_t)c, sizeof(double), cmpDouble);
        for (int k = 0; k + 1 < c; k += 2) {
            int lo = (int)ceil(xs[k] - 0.5), hi = (int)ceil(xs[k+1] - 0.5) - 1;
            if (lo <= hi) hline(lo, hi, y);
        }
    }
    free(xs);
}

static void outlinePolygon(const double* px, const double* py, int n) {
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        R_DrawLine((int)floor(px[i] + 0.5), (int)floor(py[i] + 0.5),
                             (int)floor(px[j] + 0.5), (int)floor(py[j] + 0.5));
    }
}

/* ---- gradien ---- */
static void gradColor(const Value* c1, const Value* c2, double t) {
    int r = clamp255(c1[0].num + (c2[0].num - c1[0].num) * t + 0.5);
    int g = clamp255(c1[1].num + (c2[1].num - c1[1].num) * t + 0.5);
    int b = clamp255(c1[2].num + (c2[2].num - c1[2].num) * t + 0.5);
    p_SDL_SetRenderDrawColor(g_renderer, r, g, b, g_alpha);
}

/* Gradien melingkar: pusat = warna 1, tepi = warna 2. Digambar sebagai
   cincin-cincin yang TIDAK saling menimpa (jadi tetap benar dengan Alpha). */
static void radialGradient(int cx, int cy, int radius, const Value* c1, const Value* c2) {
    if (radius < 0) radius = -radius;
    if (radius == 0) return;
    int N = radius < 64 ? radius : 64;
    for (int dy = -radius; dy <= radius; dy++) {
        for (int k = 0; k < N; k++) {
            double Ri = (double)radius * k / N, Ro = (double)radius * (k + 1) / N;
            if (abs(dy) >= Ro) continue;
            int xo = (int)floor(sqrt(Ro*Ro - (double)dy*dy) + 0.5);
            gradColor(c1, c2, (k + 0.5) / N);
            if (abs(dy) < Ri) {
                int xi = (int)floor(sqrt(Ri*Ri - (double)dy*dy) + 0.5);
                if (xo > xi) { hline(cx - xo, cx - xi - 1, cy + dy); hline(cx + xi + 1, cx + xo, cy + dy); }
            } else {
                hline(cx - xo, cx + xo, cy + dy);
            }
        }
    }
}

/* ===================== v26.7: suara ===================== */
/* Mixer sendiri dengan callback SDL2 (44.1 kHz, stereo, 16-bit): sampai 32
   suara dimainkan bersamaan -- nada sintetis (Nada) dan file WAV
   (MuatSuara/Mainkan). Tidak butuh SDL_mixer. */

#define MAX_VOICES 32
#define MAX_SOUNDS 128
#define AUDIO_RATE 44100
typedef struct {
    int active, kind, shape, sound, loop;   /* kind: 1 = nada, 2 = sampel WAV */
    double phase, freq, pos;
    long remaining, total;
    float vol;
    float* own; long ownFrames;   /* kind 3: buffer milik suara ini (Melodi) */
} Voice;
typedef struct { float* data; long frames; } Sound;   /* stereo float, sudah di 44.1 kHz */

static Voice g_voices[MAX_VOICES];
static Sound g_sounds[MAX_SOUNDS];
static unsigned int g_audioDev = 0;
static int g_audioFailed = 0;
static float g_master = 0.8f;
static unsigned int g_rng = 22222u;

#define ALOCK()   do { if (g_audioDev) p_SDL_LockAudioDevice(g_audioDev); } while (0)
#define AUNLOCK() do { if (g_audioDev) p_SDL_UnlockAudioDevice(g_audioDev); } while (0)

static void audioCallback(void* ud, unsigned char* stream, int len) {
    (void)ud;
    short* out = (short*)stream;
    int frames = len / 4;
    for (int f = 0; f < frames; f++) {
        float l = 0, r = 0;
        for (int i = 0; i < MAX_VOICES; i++) {
            Voice* v = &g_voices[i];
            if (!v->active) continue;
            if (v->kind == 1) {
                float s;
                switch (v->shape) {
                    case 1:  s = v->phase < 0.5 ? 0.5f : -0.5f; break;                         /* kotak */
                    case 2:  s = (float)(v->phase * 2.0 - 1.0) * 0.5f; break;                  /* gergaji */
                    case 3:  s = (float)(v->phase < 0.5 ? v->phase * 4 - 1 : 3 - v->phase * 4) * 0.7f; break; /* segitiga */
                    case 4:  g_rng = g_rng * 1664525u + 1013904223u;
                             s = (float)((g_rng >> 16) & 0x7FFF) / 16384.0f - 1.0f; s *= 0.5f; break;      /* noise */
                    default: s = (float)sin(6.283185307179586 * v->phase); break;               /* sinus */
                }
                /* envelope 5 ms naik + 10 ms turun supaya tidak "klik" di awal/akhir */
                long elapsed = v->total - v->remaining;
                float env = 1.0f;
                if (elapsed < AUDIO_RATE / 200) env = (float)elapsed / (AUDIO_RATE / 200);
                if (v->remaining < AUDIO_RATE / 100) {
                    float e2 = (float)v->remaining / (AUDIO_RATE / 100);
                    if (e2 < env) env = e2;
                }
                s *= v->vol * env;
                l += s; r += s;
                v->phase += v->freq / AUDIO_RATE;
                if (v->phase >= 1.0) v->phase -= 1.0;
                if (--v->remaining <= 0) v->active = 0;
            } else {
                const float* sdata; long sframes;
                if (v->kind == 3) { sdata = v->own; sframes = v->ownFrames; }
                else { Sound* sd = &g_sounds[v->sound]; sdata = sd->data; sframes = sd->frames; }
                long idx = (long)v->pos;
                if (!sdata || idx >= sframes) {
                    if (v->loop && sdata && sframes > 0) { v->pos = 0; idx = 0; }
                    else { v->active = 0; if (v->kind == 3) { free(v->own); v->own = NULL; } continue; }
                }
                l += sdata[idx * 2] * v->vol;
                r += sdata[idx * 2 + 1] * v->vol;
                v->pos += 1.0;
            }
        }
        l *= g_master; r *= g_master;
        if (l > 1.0f) l = 1.0f;
        if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f;
        if (r < -1.0f) r = -1.0f;
        out[f * 2]     = (short)(l * 32767.0f);
        out[f * 2 + 1] = (short)(r * 32767.0f);
    }
}

/* v27.5: load simbol SDL_GameController* (lazy, opsional) + init
   subsystem SDL_INIT_GAMECONTROLLER. Return 1 kalau gamepad API siap
   dipakai, 0 kalau SDL2 di sistem ini tidak punya simbolnya (SDL2
   sangat tua) atau subsystem gagal diinit -- dalam kedua kasus,
   builtin Gamepad* memberi hasil "tidak ada controller" alih-alih
   crash, dan modul grafis lain tidak terpengaruh sama sekali. */
static int ensureGamepad(void) {
    if (gamepadSymsTried && !gamepadSymsOk) return 0;
    if (!loadSDLSyms()) return 0;      /* window/dlopen SDL2 tetap wajib ada */
    if (!gamepadSymsTried) {
        gamepadSymsTried = 1;
        *(void**)(&p_SDL_NumJoysticks) = dlsym(sdlHandle, "SDL_NumJoysticks");
        *(void**)(&p_SDL_IsGameController) = dlsym(sdlHandle, "SDL_IsGameController");
        *(void**)(&p_SDL_GameControllerOpen) = dlsym(sdlHandle, "SDL_GameControllerOpen");
        *(void**)(&p_SDL_GameControllerClose) = dlsym(sdlHandle, "SDL_GameControllerClose");
        *(void**)(&p_SDL_GameControllerGetAttached) = dlsym(sdlHandle, "SDL_GameControllerGetAttached");
        *(void**)(&p_SDL_GameControllerName) = dlsym(sdlHandle, "SDL_GameControllerName");
        *(void**)(&p_SDL_GameControllerGetButton) = dlsym(sdlHandle, "SDL_GameControllerGetButton");
        *(void**)(&p_SDL_GameControllerGetAxis) = dlsym(sdlHandle, "SDL_GameControllerGetAxis");
        *(void**)(&p_SDL_GameControllerRumble) = dlsym(sdlHandle, "SDL_GameControllerRumble"); /* opsional, boleh NULL */
        if (!p_SDL_NumJoysticks || !p_SDL_IsGameController || !p_SDL_GameControllerOpen ||
            !p_SDL_GameControllerClose || !p_SDL_GameControllerGetButton || !p_SDL_GameControllerGetAxis) {
            fprintf(stderr, "*** GRAFIS: SDL2 di sistem ini tidak mendukung Gamepad* "
                            "(versi SDL2 terlalu lama). Fitur gamepad dilewati. ***\n");
            gamepadSymsOk = 0;
            return 0;
        }
        gamepadSymsOk = 1;
    }
    if (!gamepadSubsystemOk) {
        if (p_SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER_ | SDL_INIT_JOYSTICK_) != 0) {
            fprintf(stderr, "*** GRAFIS: gagal mengaktifkan subsystem gamepad: %s ***\n", p_SDL_GetError());
            return 0;
        }
        gamepadSubsystemOk = 1;
    }
    return 1;
}

/* Buka (kalau belum) controller ke-idx (0-based, sesuai urutan SDL)
   dan kembalikan handle-nya, atau NULL kalau tidak ada / bukan
   controller yang dikenal SDL (joystick generik tanpa mapping). */
static SDL_GameController_* openGamepad(int idx) {
    if (idx < 0 || idx >= MAX_GAMEPAD) return NULL;
    if (g_gamepad[idx] && p_SDL_GameControllerGetAttached(g_gamepad[idx])) return g_gamepad[idx];
    g_gamepad[idx] = NULL;
    if (idx >= p_SDL_NumJoysticks()) return NULL;
    if (!p_SDL_IsGameController(idx)) return NULL;
    g_gamepad[idx] = p_SDL_GameControllerOpen(idx);
    return g_gamepad[idx];
}

/* Nama tombol Nv -> konstanta SDL_GameControllerButton (urutan ABI
   publik SDL2, stabil sejak SDL 2.0.0). Dikembalikan -1 kalau nama
   tidak dikenal. */
static int gamepadButtonFromName(const char* n) {
    if (!n) return -1;
    if (strcasecmp(n,"A")==0) return 0;
    if (strcasecmp(n,"B")==0) return 1;
    if (strcasecmp(n,"X")==0) return 2;
    if (strcasecmp(n,"Y")==0) return 3;
    if (strcasecmp(n,"PILIH")==0 || strcasecmp(n,"BACK")==0) return 4;
    if (strcasecmp(n,"GUIDE")==0) return 5;
    if (strcasecmp(n,"MULAI")==0 || strcasecmp(n,"START")==0) return 6;
    if (strcasecmp(n,"STICK_KIRI")==0) return 7;
    if (strcasecmp(n,"STICK_KANAN")==0) return 8;
    if (strcasecmp(n,"L1")==0 || strcasecmp(n,"LB")==0) return 9;
    if (strcasecmp(n,"R1")==0 || strcasecmp(n,"RB")==0) return 10;
    if (strcasecmp(n,"ATAS")==0) return 11;
    if (strcasecmp(n,"BAWAH")==0) return 12;
    if (strcasecmp(n,"KIRI")==0) return 13;
    if (strcasecmp(n,"KANAN")==0) return 14;
    return -1;
}
/* Nama sumbu Nv -> konstanta SDL_GameControllerAxis. */
static int gamepadAxisFromName(const char* n) {
    if (!n) return -1;
    if (strcasecmp(n,"KIRI_X")==0) return 0;
    if (strcasecmp(n,"KIRI_Y")==0) return 1;
    if (strcasecmp(n,"KANAN_X")==0) return 2;
    if (strcasecmp(n,"KANAN_Y")==0) return 3;
    if (strcasecmp(n,"LT")==0) return 4;
    if (strcasecmp(n,"RT")==0) return 5;
    return -1;
}

static int ensureAudio(void) {
    if (g_audioDev) return 1;
    if (g_audioFailed) return 0;
    if (!loadSDLSyms()) { g_audioFailed = 1; return 0; }
    if (p_SDL_InitSubSystem(SDL_INIT_AUDIO_) != 0) {
        fprintf(stderr, "*** GRAFIS: audio tidak bisa diinisialisasi: %s ***\n", p_SDL_GetError());
        g_audioFailed = 1; return 0;
    }
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want)); memset(&have, 0, sizeof(have));
    want.freq = AUDIO_RATE; want.format = 0x8010 /* S16 little-endian */; want.channels = 2;
    want.samples = 1024; want.callback = audioCallback;
    g_audioDev = p_SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!g_audioDev) {
        fprintf(stderr, "*** GRAFIS: tidak ada perangkat audio yang bisa dibuka: %s ***\n", p_SDL_GetError());
        p_SDL_QuitSubSystem(SDL_INIT_AUDIO_);
        g_audioFailed = 1; return 0;
    }
    p_SDL_PauseAudioDevice(g_audioDev, 0);
    return 1;
}

static int startVoice(const Voice* tmpl) {
    ALOCK();
    int slot = -1;
    for (int i = 0; i < MAX_VOICES; i++) if (!g_voices[i].active) { slot = i; break; }
    if (slot < 0) { /* penuh: curi suara yang paling cepat habis */
        slot = 0; long best = -1;
        for (int i = 0; i < MAX_VOICES; i++)
            if (g_voices[i].kind == 1 && (best < 0 || g_voices[i].remaining < best)) { best = g_voices[i].remaining; slot = i; }
    }
    if (g_voices[slot].kind == 3 && g_voices[slot].own) { free(g_voices[slot].own); }
    g_voices[slot] = *tmpl;
    g_voices[slot].active = 1;
    AUNLOCK();
    return slot + 1;
}

static int shapeFromArg(Value v) {
    if (v.type != 1 || !v.str) return 0;
    if (strcasecmp(v.str, "KOTAK") == 0) return 1;
    if (strcasecmp(v.str, "GERGAJI") == 0) return 2;
    if (strcasecmp(v.str, "SEGITIGA") == 0) return 3;
    if (strcasecmp(v.str, "NOISE") == 0 || strcasecmp(v.str, "ACAK") == 0) return 4;
    return 0; /* SINUS & nama tak dikenal */
}

static unsigned rd16(const unsigned char* p) { return p[0] | (p[1] << 8); }
static unsigned rd32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }

/* Baca file WAV (PCM 8/16/24/32-bit atau float 32-bit, mono/stereo, laju
   sampel apa pun) -> float stereo 44.1 kHz via interpolasi linear. */
static int loadWav(const char* path, Sound* out) {
    FILE* f = fopen(path, "rb");
    if (!f) { errAt("file suara '%s' tidak ditemukan", path); return 0; }
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size < 44 || size > 64L * 1024 * 1024) { fclose(f); errAt("ukuran file WAV '%s' tidak wajar", path); return 0; }
    unsigned char* b = (unsigned char*)malloc((size_t)size);
    if (!b || fread(b, 1, (size_t)size, f) != (size_t)size) { if (b) free(b); fclose(f); errAt("gagal membaca '%s'", path); return 0; }
    fclose(f);
    if (memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WAVE", 4) != 0) { free(b); errAt("'%s' bukan file WAV yang valid", path); return 0; }
    unsigned tag = 0, ch = 0, rate = 0, bits = 0;
    const unsigned char* dptr = NULL; long dlen = 0;
    long pos = 12;
    while (pos + 8 <= size) {
        unsigned csz = rd32(b + pos + 4);
        const unsigned char* cd = b + pos + 8;
        if (memcmp(b + pos, "fmt ", 4) == 0 && csz >= 16 && pos + 8 + 16 <= size) {
            tag = rd16(cd); ch = rd16(cd + 2); rate = rd32(cd + 4); bits = rd16(cd + 14);
            if (tag == 0xFFFE && csz >= 26 && pos + 8 + 26 <= size) tag = rd16(cd + 24);
        } else if (memcmp(b + pos, "data", 4) == 0) {
            dptr = cd; dlen = (long)csz;
            if (dlen > size - pos - 8) dlen = size - pos - 8;
            break;
        }
        pos += 8 + (long)csz + (csz & 1);
    }
    int okFmt = (tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (tag == 3 && bits == 32);
    if (!dptr || !okFmt || ch < 1 || ch > 8 || rate == 0) {
        free(b); errAt("format WAV '%s' belum didukung (pakai PCM 8/16/24/32-bit atau float 32-bit)", path); return 0;
    }
    long bytesPer = bits / 8;
    long srcFrames = dlen / (long)(ch * bytesPer);
    if (srcFrames < 1) { free(b); errAt("file WAV '%s' kosong", path); return 0; }
    long outFrames = (long)((double)srcFrames * AUDIO_RATE / rate);
    if (outFrames < 1) outFrames = 1;
    float* data = (float*)malloc(sizeof(float) * 2 * (size_t)outFrames);
    if (!data) { free(b); errAt("kehabisan memori untuk '%s'", path); return 0; }
    for (long i = 0; i < outFrames; i++) {
        double sp = (double)i * rate / AUDIO_RATE;
        long i0 = (long)sp; double fr = sp - i0;
        long i1 = i0 + 1 < srcFrames ? i0 + 1 : srcFrames - 1;
        if (i0 >= srcFrames) i0 = srcFrames - 1;
        for (int c = 0; c < 2; c++) {
            unsigned chan = (ch > 1) ? (unsigned)c : 0;
            float s[2];
            long fr_i[2] = { i0, i1 };
            for (int k = 0; k < 2; k++) {
                const unsigned char* p = dptr + (fr_i[k] * (long)ch + chan) * bytesPer;
                if (tag == 3) { float fv; memcpy(&fv, p, 4); s[k] = fv; }
                else if (bits == 8) s[k] = ((int)p[0] - 128) / 128.0f;
                else if (bits == 16) s[k] = (short)rd16(p) / 32768.0f;
                else if (bits == 24) { int v = p[0] | (p[1] << 8) | (p[2] << 16); if (v & 0x800000) v -= 0x1000000; s[k] = v / 8388608.0f; }
                else s[k] = (int)rd32(p) / 2147483648.0f;
            }
            data[i * 2 + c] = s[0] + (s[1] - s[0]) * (float)fr;
        }
    }
    free(b);
    out->data = data; out->frames = outFrames;
    return 1;
}

static int validSound(Value v) {
    int id = (v.type == 0) ? (int)v.num : 0;
    return (id >= 1 && id <= MAX_SOUNDS && g_sounds[id - 1].data) ? id : 0;
}

static void audioShutdown(void) {
    if (g_audioDev) {
        /* program selesai tapi masih ada nada yang bunyi: tunggu sampai habis
           (maks 10 detik, suara berulang tidak ditunggu) supaya Nada() di
           akhir program tidak terpotong */
        for (int waited = 0; waited < 10000; waited += 10) {
            int busy = 0;
            ALOCK();
            for (int i = 0; i < MAX_VOICES; i++) if (g_voices[i].active && !g_voices[i].loop) busy = 1;
            AUNLOCK();
            if (!busy) break;
            p_SDL_Delay(10);
        }
        p_SDL_CloseAudioDevice(g_audioDev); g_audioDev = 0;
        p_SDL_QuitSubSystem(SDL_INIT_AUDIO_);
    }
    for (int i = 0; i < MAX_VOICES; i++) if (g_voices[i].kind == 3) free(g_voices[i].own);
    memset(g_voices, 0, sizeof(g_voices));
    for (int i = 0; i < MAX_SOUNDS; i++) { free(g_sounds[i].data); g_sounds[i].data = NULL; g_sounds[i].frames = 0; }
    g_audioFailed = 0;
}


/* ===================== v26.8: font TTF ===================== */

#define MAX_FONT 16
static TTFont* g_fonts[MAX_FONT];

typedef struct { int font, size; char* text; void* tex; int w, h; unsigned long age; } TextCache;
#define TC_N 48
static TextCache g_tc[TC_N];
static unsigned long g_tcClock = 0;

static void freeTextCache(void) {
    for (int i = 0; i < TC_N; i++) {
        if (g_tc[i].tex && p_SDL_DestroyTexture) p_SDL_DestroyTexture(g_tc[i].tex);
        free(g_tc[i].text);
        memset(&g_tc[i], 0, sizeof(g_tc[i]));
    }
}

static void freeAllFonts(void) {
    for (int i = 0; i < MAX_FONT; i++) { if (g_fonts[i]) ttfClose(g_fonts[i]); g_fonts[i] = NULL; }
}

static TTFont* fontGet(const char* fn, Value v) {
    int id = (v.type == 0) ? (int)v.num : 0;
    if (id < 1 || id > MAX_FONT || !g_fonts[id - 1]) {
        fprintf(stderr, "*** GRAFIS: %s: id font tidak valid (pakai hasil MuatFont, dan jangan sudah dibuang) ***\n", fn);
        return NULL;
    }
    return g_fonts[id - 1];
}

/* Ambil (atau buat) tekstur teks. Tekstur berwarna putih + alpha = cakupan,
   warna diberikan lewat ColorMod, jadi satu cache melayani semua warna. */
static TextCache* textTexture(int fontId, int size, const char* text) {
    int oldest = 0;
    for (int i = 0; i < TC_N; i++) {
        if (g_tc[i].tex && g_tc[i].font == fontId && g_tc[i].size == size && strcmp(g_tc[i].text, text) == 0) {
            g_tc[i].age = ++g_tcClock; return &g_tc[i];
        }
        if (!g_tc[i].tex) oldest = i;
        else if (g_tc[oldest].tex && g_tc[i].age < g_tc[oldest].age) oldest = i;
    }
    int w, h;
    unsigned char* cov = ttfRenderText(g_fonts[fontId - 1], text, size, &w, &h);
    if (!cov) return NULL;
    unsigned int* px = (unsigned int*)malloc(sizeof(unsigned int) * (size_t)w * h);
    if (!px) { free(cov); return NULL; }
    for (long i = 0; i < (long)w * h; i++) px[i] = ((unsigned int)cov[i] << 24) | 0x00FFFFFFu;
    free(cov);
    void* tex = p_SDL_CreateTexture(g_renderer, 0x16362004u /* ARGB8888 */, 0 /* static */, w, h);
    if (tex) {
        p_SDL_UpdateTexture(tex, NULL, px, w * 4);
        p_SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND_);
    }
    free(px);
    if (!tex) return NULL;
    TextCache* t = &g_tc[oldest];
    if (t->tex) p_SDL_DestroyTexture(t->tex);
    free(t->text);
    t->font = fontId; t->size = size; t->text = strdup(text); t->tex = tex; t->w = w; t->h = h; t->age = ++g_tcClock;
    return t;
}

/* ===================== v26.8: bentuk dari koordinat ===================== */

typedef struct { double* x; double* y; int n; } Shape;
#define MAX_SHAPE 64
static Shape g_shapes[MAX_SHAPE];

static Value pointsToArray(const double* px, const double* py, int n) {
    Value r = makeArray();
    for (int i = 0; i < n; i++) { arrPush(&r, makeNumber(px[i])); arrPush(&r, makeNumber(py[i])); }
    return r;
}

static void xform(double* px, double* py, int n, double dx, double dy, double sc, double deg) {
    double a = deg * 3.14159265358979323846 / 180.0, ca = cos(a), sa = sin(a);
    for (int i = 0; i < n; i++) {
        double x = px[i] * sc, y = py[i] * sc;
        px[i] = x * ca - y * sa + dx;
        py[i] = x * sa + y * ca + dy;
    }
}

/* Catmull-Rom: kurva mulus melewati semua titik */
static int catmull(const double* px, const double* py, int n, int steps, int closed, double* ox, double* oy, int cap) {
    int m = 0, segs = closed ? n : n - 1;
    for (int i = 0; i < segs; i++) {
        int i0 = closed ? (i + n - 1) % n : (i > 0 ? i - 1 : 0);
        int i1 = i, i2 = (i + 1) % n;
        int i3 = closed ? (i + 2) % n : (i + 2 < n ? i + 2 : n - 1);
        for (int k = 0; k < steps; k++) {
            if (m >= cap) return m;
            double t = (double)k / steps, t2 = t * t, t3 = t2 * t;
            ox[m] = 0.5 * ((2 * px[i1]) + (-px[i0] + px[i2]) * t + (2 * px[i0] - 5 * px[i1] + 4 * px[i2] - px[i3]) * t2 + (-px[i0] + 3 * px[i1] - 3 * px[i2] + px[i3]) * t3);
            oy[m] = 0.5 * ((2 * py[i1]) + (-py[i0] + py[i2]) * t + (2 * py[i0] - 5 * py[i1] + 4 * py[i2] - py[i3]) * t2 + (-py[i0] + 3 * py[i1] - 3 * py[i2] + py[i3]) * t3);
            m++;
        }
    }
    if (!closed && m < cap) { ox[m] = px[n - 1]; oy[m] = py[n - 1]; m++; }
    return m;
}

/* ===================== v26.8: sintesis suara dari script ===================== */

static double oscShape(int shape, double phase, unsigned int* rng) {
    switch (shape) {
        case 1: return phase < 0.5 ? 0.5 : -0.5;
        case 2: return (phase * 2.0 - 1.0) * 0.5;
        case 3: return (phase < 0.5 ? phase * 4 - 1 : 3 - phase * 4) * 0.7;
        case 4: *rng = *rng * 1664525u + 1013904223u; return (((*rng >> 16) & 0x7FFF) / 16384.0 - 1.0) * 0.5;
        default: return sin(6.283185307179586 * phase);
    }
}

static int addSound(Sound sd) {
    for (int i = 0; i < MAX_SOUNDS; i++) if (!g_sounds[i].data) {
        ALOCK(); g_sounds[i] = sd; AUNLOCK();
        return i + 1;
    }
    return 0;
}

/* Nama nada -> frekuensi. "C4" "F#3" "Bb5" "A" (oktaf 4) atau angka (Hz). R / - = jeda (0). -1 = tidak valid */
static double noteFreq(const char* s) {
    if (!*s) return -1;
    if (strcasecmp(s, "R") == 0 || strcmp(s, "-") == 0 || strcasecmp(s, "JEDA") == 0) return 0;
    if ((*s >= '0' && *s <= '9') || *s == '.') { char* e; double f = strtod(s, &e); return (*e == 0 && f >= 1 && f <= 20000) ? f : -1; }
    static const int semi[7] = { 9, 11, 0, 2, 4, 5, 7 };   /* A B C D E F G */
    char c = *s; if (c >= 'a' && c <= 'g') c = (char)(c - 32);
    if (c < 'A' || c > 'G') return -1;
    int st = semi[c - 'A']; s++;
    if (*s == '#') { st++; s++; } else if (*s == 'b') { st--; s++; }
    int oct = 4;
    if (*s >= '0' && *s <= '9') { oct = *s - '0'; s++; }
    if (*s) return -1;
    int midi = 12 * (oct + 1) + st;
    return 440.0 * pow(2.0, (midi - 69) / 12.0);
}

/* "C4:200 E4 G4+C5:500 R:100" -> Sound stereo. Tiap token: NADA[+NADA...][:ms] (ms terbawa ke token berikutnya). */
static int renderMelody(const char* txt, double vol, int shape, Sound* out, const char** err) {
    long cap = (long)AUDIO_RATE * 300, total = 0;
    float* mix = NULL; long mixCap = 0;
    double defMs = 250; unsigned int rng = 12345u;
    const char* p = txt;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\t' || *p == '\r') p++;
        if (!*p) break;
        char tok[96]; int n = 0;
        while (*p && *p != ' ' && *p != ',' && *p != '\n' && *p != '\t' && *p != '\r') { if (n < 95) tok[n++] = *p; p++; }
        tok[n] = 0;
        double ms = defMs; char* colon = strchr(tok, ':');
        if (colon) { *colon = 0; char* e; double v = strtod(colon + 1, &e); if (*e || v <= 0 || v > 60000) { *err = "durasi nada tidak valid (harus 1..60000 ms)"; free(mix); return 0; } ms = defMs = v; }
        long frames = (long)(ms * AUDIO_RATE / 1000.0);
        if (total + frames > cap) { *err = "melodi terlalu panjang (maks 5 menit)"; free(mix); return 0; }
        if (total + frames > mixCap) {
            long nc = (total + frames) * 2 + 4096; if (nc > cap) nc = cap;
            float* nm = (float*)realloc(mix, sizeof(float) * (size_t)nc);
            if (!nm) { *err = "kehabisan memori"; free(mix); return 0; }
            memset(nm + mixCap, 0, sizeof(float) * (size_t)(nc - mixCap)); mix = nm; mixCap = nc;
        }
        double freqs[8]; int nf = 0; char* sp = tok;
        while (sp && nf < 8) {
            char* plus = strchr(sp, '+'); if (plus) *plus = 0;
            double f = noteFreq(sp);
            if (f < 0) { *err = "nama nada tidak dikenal (contoh benar: C4, F#3, Bb5, 440, R)"; free(mix); return 0; }
            if (f > 0) freqs[nf++] = f;
            sp = plus ? plus + 1 : NULL;
        }
        double amp = (nf > 1 ? 1.0 / sqrt((double)nf) : 1.0) * vol;
        for (int k = 0; k < nf; k++) {
            double ph = 0, inc = freqs[k] / AUDIO_RATE;
            for (long i = 0; i < frames; i++) {
                double env = 1.0;
                if (i < AUDIO_RATE / 200) env = (double)i / (AUDIO_RATE / 200);
                long rem = frames - i; if (rem < AUDIO_RATE / 100) { double e2 = (double)rem / (AUDIO_RATE / 100); if (e2 < env) env = e2; }
                mix[total + i] += (float)(oscShape(shape, ph, &rng) * amp * env);
                ph += inc; if (ph >= 1.0) ph -= 1.0;
            }
        }
        total += frames;
    }
    if (total < 1) { *err = "melodi kosong"; free(mix); return 0; }
    float* data = (float*)malloc(sizeof(float) * 2 * (size_t)total);
    if (!data) { *err = "kehabisan memori"; free(mix); return 0; }
    for (long i = 0; i < total; i++) { float v = mix[i]; if (v > 1) v = 1; if (v < -1) v = -1; data[2 * i] = v; data[2 * i + 1] = v; }
    free(mix);
    out->data = data; out->frames = total;
    return 1;
}

static int saveWav(const char* path, const Sound* sd) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    unsigned long dlen = (unsigned long)sd->frames * 4;
    unsigned char h[44];
    memcpy(h, "RIFF", 4); unsigned long v = 36 + dlen;
    h[4] = v & 255; h[5] = (v >> 8) & 255; h[6] = (v >> 16) & 255; h[7] = (v >> 24) & 255;
    memcpy(h + 8, "WAVEfmt ", 8);
    unsigned long x[4] = { 16, 0, 0, 0 };
    h[16] = 16; h[17] = h[18] = h[19] = 0; h[20] = 1; h[21] = 0; h[22] = 2; h[23] = 0;
    v = AUDIO_RATE; h[24] = v & 255; h[25] = (v >> 8) & 255; h[26] = (v >> 16) & 255; h[27] = (v >> 24) & 255;
    v = AUDIO_RATE * 4; h[28] = v & 255; h[29] = (v >> 8) & 255; h[30] = (v >> 16) & 255; h[31] = (v >> 24) & 255;
    h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0; memcpy(h + 36, "data", 4);
    h[40] = dlen & 255; h[41] = (dlen >> 8) & 255; h[42] = (dlen >> 16) & 255; h[43] = (dlen >> 24) & 255;
    (void)x;
    fwrite(h, 1, 44, f);
    for (long i = 0; i < sd->frames * 2; i++) {
        float s = sd->data[i]; if (s > 1) s = 1; if (s < -1) s = -1;
        short q = (short)(s * 32767.0f); fputc(q & 255, f); fputc((q >> 8) & 255, f);
    }
    fclose(f);
    return 1;
}

/* ===================== v26.8: ikat tombol -> aksi apa saja ===================== */

typedef struct {
    int active, scancode;   /* scancode -1 = tombol apa saja */
    int mouseBtn;           /* > 0 = tombol mouse */
    int mods;               /* 1 shift, 2 ctrl, 4 alt */
    int mode;               /* 0 = TEKAN (sekali), 1 = TAHAN (tiap frame), 2 = LEPAS */
    Value fn, data; int hasData;
} Binding;
#define MAX_BIND 128
static Binding g_bind[MAX_BIND];

static void unbind(int i) {
    Binding* b = &g_bind[i];
    if (!b->active) return;
    if (b->fn.closure) releaseClosure(b->fn.closure);
    if (b->fn.type == 5 && !b->fn.closure) free(b->fn.str);
    b->active = 0;
    memset(&b->fn, 0, sizeof(Value)); memset(&b->data, 0, sizeof(Value));
}

static void unbindAll(void) { for (int i = 0; i < MAX_BIND; i++) unbind(i); }

static int modsHeld(void) {
    const unsigned char* ks = p_SDL_GetKeyboardState(NULL);
    int m = 0;
    if (ks[225] || ks[229]) m |= 1;
    if (ks[224] || ks[228]) m |= 2;
    if (ks[226] || ks[230]) m |= 4;
    return m;
}

/* Dipanggil tiap LayarJalan(), sesudah event dibaca */
static void dispatchBindings(void) {
    const unsigned char* ks = p_SDL_GetKeyboardState(NULL);
    int held = -1;
    for (int i = 0; i < MAX_BIND && g_windowOpen; i++) {
        Binding* b = &g_bind[i];
        if (!b->active) continue;
        int fire = 0, anyKey = 0;
        if (b->mouseBtn > 0) {
            int bt = b->mouseBtn;
            fire = (b->mode == 0) ? g_mouseClickedThisFrame[bt] : (b->mode == 1) ? g_mouseDown[bt] : g_mouseReleasedThisFrame[bt];
        } else if (b->scancode == -1) {
            for (int k = 0; k < 512; k++) if (g_keyPressedThisFrame[k]) { fire = 1; anyKey = k; break; }
        } else if (b->scancode > 0 && b->scancode < 512) {
            int sc = b->scancode;
            if (b->mode == 0) fire = g_keyPressedThisFrame[sc];
            else if (b->mode == 1) fire = ks[sc];
            else fire = g_keyReleasedThisFrame[sc];
        }
        if (!fire) continue;
        if (b->mods) { if (held < 0) held = modsHeld(); if ((held & b->mods) != b->mods && b->mode != 2) continue; }
        Value a[1]; int na = 0;
        if (anyKey) { a[0] = makeNumber(anyKey); na = 1; }
        else if (b->hasData) { a[0] = b->data; na = 1; }
        callCallable(b->fn, a, na, 0);
    }
}

/* "CTRL+SHIFT+S" -> mods + scancode. "APA_SAJA" -> -1. 0 = nama tidak dikenal */
static int parseKeySpec(const char* spec, int* mods) {
    char buf[96]; strncpy(buf, spec, 95); buf[95] = 0;
    *mods = 0;
    if (strcasecmp(buf, "APA_SAJA") == 0 || strcasecmp(buf, "ANY") == 0) return -1;
    char* last = buf; size_t n = strlen(buf);
    for (char* q = buf + n; q > buf + 1; q--) if (*(q - 1) == '+') { last = q; break; }
    if (last != buf) {
        char* m = buf; char* end = last - 1; *end = 0;
        for (char* tk = strtok(m, "+"); tk; tk = strtok(NULL, "+")) {
            if (strcasecmp(tk, "SHIFT") == 0) *mods |= 1;
            else if (strcasecmp(tk, "CTRL") == 0 || strcasecmp(tk, "KONTROL") == 0) *mods |= 2;
            else if (strcasecmp(tk, "ALT") == 0) *mods |= 4;
            else return 0;
        }
    }
    Value kv; memset(&kv, 0, sizeof(kv)); kv.type = 1; kv.str = last;
    return scancodeFromArg(kv);
}

static int bindOne(int sc, int mods, int mouseBtn, int mode, Value fn, const Value* data) {
    for (int i = 0; i < MAX_BIND; i++) if (!g_bind[i].active) {
        Binding* b = &g_bind[i];
        memset(b, 0, sizeof(*b));
        b->active = 1; b->scancode = sc; b->mouseBtn = mouseBtn; b->mods = mods; b->mode = mode;
        b->fn = fn;
        if (fn.closure) retainClosure(fn.closure); else if (fn.str) b->fn.str = strdup(fn.str);
        if (data) { b->data = *data; b->hasData = 1; }
        return i + 1;
    }
    return 0;
}

static int modeFromArg(Value v) {
    if (v.type != 1 || !v.str) return 0;
    if (strcasecmp(v.str, "TAHAN") == 0) return 1;
    if (strcasecmp(v.str, "LEPAS") == 0) return 2;
    return 0;
}


/* v27: jembatan untuk grafis3d.c. Framebuffer ARGB8888 hasil render 3D
   (software) dikirim ke layar lewat satu tekstur streaming yang dibuat
   malas dan dibuat ulang kalau ukurannya berubah. Alpha dipakai, jadi
   latar 3D transparan membiarkan gambar 2D di bawahnya tetap terlihat. */
static void* g_tex3d = NULL;
static int g_tex3dW = 0, g_tex3dH = 0;

static void free3DTexture(void) {
    if (g_tex3d && p_SDL_DestroyTexture) p_SDL_DestroyTexture(g_tex3d);
    g_tex3d = NULL; g_tex3dW = g_tex3dH = 0;
}

int graphicsWindowSize(int* w, int* h) {
    if (!g_windowOpen || !g_renderer) return 0;
    *w = g_windowW; *h = g_windowH;
    return 1;
}

int graphicsBlitARGB(const unsigned int* px, int w, int h) {
    if (!g_windowOpen || !g_renderer || !px || w < 1 || h < 1) return 0;
    if (!g_tex3d || g_tex3dW != w || g_tex3dH != h) {
        free3DTexture();
        g_tex3d = p_SDL_CreateTexture(g_renderer, 0x16362004u /* ARGB8888 */, 1 /* streaming */, w, h);
        if (!g_tex3d) { errAt("gagal membuat tekstur 3D: %s", p_SDL_GetError()); return 0; }
        p_SDL_SetTextureBlendMode(g_tex3d, SDL_BLENDMODE_BLEND_);
        g_tex3dW = w; g_tex3dH = h;
    }
    p_SDL_UpdateTexture(g_tex3d, NULL, px, w * 4);
    p_SDL_SetTextureAlphaMod(g_tex3d, 255);
    SDL_Rect dst = { 0, 0, g_windowW, g_windowH };
    p_SDL_RenderCopyEx(g_renderer, g_tex3d, NULL, &dst, 0.0, NULL, 0);
    return 1;
}

static void closeWindowOnly(void) {
    free3DTexture();
    freeTextCache();
    freeAllTextures();
    if (g_renderer) { p_SDL_DestroyRenderer(g_renderer); g_renderer = NULL; }
    if (g_window) { p_SDL_DestroyWindow(g_window); g_window = NULL; }
    g_windowOpen = 0;
}

void graphicsShutdownIfNeeded(void) {
    closeWindowOnly();
    grafis3DShutdown();
    unbindAll();
    freeAllFonts();
    for (int i = 0; i < MAX_SHAPE; i++) { free(g_shapes[i].x); free(g_shapes[i].y); memset(&g_shapes[i], 0, sizeof(Shape)); }
    audioShutdown();
    /* v27.5: tutup semua controller yang masih terbuka sebelum SDL_Quit */
    if (gamepadSymsOk && p_SDL_GameControllerClose) {
        for (int i = 0; i < MAX_GAMEPAD; i++) {
            if (g_gamepad[i]) { p_SDL_GameControllerClose(g_gamepad[i]); g_gamepad[i] = NULL; }
        }
    }
    gamepadSubsystemOk = 0;
    if (symsOk) { p_SDL_Quit(); }
    sdlLoadOk = 0; sdlLoadAttempted = 0;
    g_windowW = 0; g_windowH = 0;
}

/* ===================== 5) Dispatcher builtin ===================== */

/* v26.7: nama pendek (tanpa awalan "Grafis"), seperti rect()/circle()/text()
   di bahasa lain. Nama lama GrafisXxx TETAP jalan -- program lama aman.
   Fungsi buatan user bernama sama tetap menang (dicek duluan di builtin.c). */
static const char* const kAlias[][2] = {
    {"BukaLayar","GrafisBuka"},       {"TutupLayar","GrafisTutup"},
    {"LayarJalan","GrafisJalan"},     {"Latar","GrafisBersihkan"},
    {"Tampil","GrafisTampilkan"},     {"Jeda","GrafisTunda"},
    {"LebarLayar","GrafisLebar"},     {"TinggiLayar","GrafisTinggi"},
    {"Milidetik","GrafisWaktu"},      {"JudulLayar","GrafisJudul"},
    {"SimpanLayar","GrafisSimpan"},   {"Alpha","GrafisAlpha"},
    {"Titik","GrafisTitik"},          {"Garis","GrafisGaris"},
    {"GarisTebal","GrafisGarisTebal"},{"Kotak","GrafisKotak"},
    {"KotakBulat","GrafisKotakBulat"},{"Lingkaran","GrafisLingkaran"},
    {"Elips","GrafisElips"},          {"Segitiga","GrafisSegitiga"},
    {"Teks","GrafisTeks"},            {"LebarTeks","GrafisLebarTeks"},
    {"MouseX","GrafisMouseX"},        {"MouseY","GrafisMouseY"},
    {"MouseKlik","GrafisMouseKlik"},  {"MouseTahan","GrafisMouseTahan"},
    {"MouseRoda","GrafisMouseRoda"},
    {"Tahan","GrafisTombolDitekan"},  {"Tekan","GrafisTombolTekan"},
    {NULL, NULL}
};

/* ===================== v27: sistem partikel ===================== */
/* Dipakai buat efek cepat: ledakan, jejak, percikan, salju, dst. Tidak
   bergantung ke modul fisika -- murni posisi+kecepatan+umur+warna. */
#define MAX_PARTIKEL 2000
typedef struct {
    int aktif;
    double x, y, vx, vy;
    double umur, umurAwal;
    int r, g, b;
    double ukuran;
} Partikel;
static Partikel g_partikel[MAX_PARTIKEL];
static int g_partikelHigh = 0;
static double g_partGravX = 0.0, g_partGravY = 0.0;

static int partikelAlokBaru(void) {
    for (int i = 0; i < MAX_PARTIKEL; i++) if (!g_partikel[i].aktif) { if (i+1 > g_partikelHigh) g_partikelHigh = i+1; return i; }
    return -1;
}
static double randRange(double lo, double hi) { return lo + ((double)rand() / RAND_MAX) * (hi - lo); }

static int tryParticleBuiltin(const char* name, Value* args, int argc, Value* outResult) {
    const char* canon = name;
    if (strcmp(canon, "GravitasiPartikel") == 0) {
        NEED_NUMS(2); g_partGravX = args[0].num; g_partGravY = args[1].num;
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "TambahPartikel") == 0) {
        /* TambahPartikel(x,y,vx,vy,r,g,b,umurDetik [,ukuran]) -> 1 kalau berhasil */
        NEED_NUMS(8);
        int idx = partikelAlokBaru();
        if (idx < 0) { *outResult = makeNumber(0); return 1; }
        Partikel* p = &g_partikel[idx];
        p->aktif = 1; p->x = args[0].num; p->y = args[1].num; p->vx = args[2].num; p->vy = args[3].num;
        p->r = clamp255(args[4].num); p->g = clamp255(args[5].num); p->b = clamp255(args[6].num);
        p->umurAwal = p->umur = args[7].num > 0 ? args[7].num : 0.01;
        p->ukuran = (argc >= 9 && args[8].type == 0) ? args[8].num : 3;
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "Ledakan") == 0) {
        /* Ledakan(x,y,jumlah,r,g,b [,kecepatan,ukuran,umurDetik]) -- spawn
           partikel menyebar ke segala arah, cocok buat efek hancur/tabrak/api. */
        NEED_NUMS(6);
        int jumlah = (int)args[2].num;
        double kec = (argc >= 7 && args[6].type == 0) ? args[6].num : 120;
        double ukuran = (argc >= 8 && args[7].type == 0) ? args[7].num : 3;
        double umur = (argc >= 9 && args[8].type == 0) ? args[8].num : 0.6;
        for (int i = 0; i < jumlah; i++) {
            int idx = partikelAlokBaru();
            if (idx < 0) break;
            Partikel* p = &g_partikel[idx];
            double sudut = randRange(0, 2 * M_PI);
            double spd = randRange(kec * 0.3, kec);
            p->aktif = 1; p->x = args[0].num; p->y = args[1].num;
            p->vx = cos(sudut) * spd; p->vy = sin(sudut) * spd;
            p->r = clamp255(args[3].num); p->g = clamp255(args[4].num); p->b = clamp255(args[5].num);
            p->umurAwal = p->umur = umur * randRange(0.6, 1.0);
            p->ukuran = ukuran * randRange(0.6, 1.2);
        }
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "PerbaruiPartikel") == 0) {
        NEED_NUMS(1);
        double dt = args[0].num;
        for (int i = 0; i < g_partikelHigh; i++) {
            Partikel* p = &g_partikel[i];
            if (!p->aktif) continue;
            p->vx += g_partGravX * dt; p->vy += g_partGravY * dt;
            p->x += p->vx * dt; p->y += p->vy * dt;
            p->umur -= dt;
            if (p->umur <= 0) p->aktif = 0;
        }
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "GambarPartikel") == 0) {
        NEED_WINDOW();
        int savedAlpha = g_alpha;
        for (int i = 0; i < g_partikelHigh; i++) {
            Partikel* p = &g_partikel[i];
            if (!p->aktif) continue;
            double frac = p->umurAwal > 0 ? (p->umur / p->umurAwal) : 0;
            if (frac < 0) frac = 0; if (frac > 1) frac = 1;
            g_alpha = clamp255(savedAlpha * frac);
            Value warna[3] = { makeNumber(p->r), makeNumber(p->g), makeNumber(p->b) };
            setDrawColor(warna);
            fillCircle(camX((int)p->x), camY((int)p->y), (int)(p->ukuran * frac + 0.5));
        }
        g_alpha = savedAlpha;
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "HapusSemuaPartikel") == 0) {
        memset(g_partikel, 0, sizeof(g_partikel)); g_partikelHigh = 0;
        *outResult = makeNumber(1); return 1;
    }
    if (strcmp(canon, "JumlahPartikel") == 0) {
        int c = 0; for (int i = 0; i < g_partikelHigh; i++) if (g_partikel[i].aktif) c++;
        *outResult = makeNumber(c); return 1;
    }
    return 0;
}

/* ===================== v27: tombol UI (immediate mode) ===================== */
/* Tombol(x,y,w,h,teks [,r,g,b]) langsung GAMBAR kotak+teks dan mengembalikan
   Benar kalau diklik kiri frame ini -- jadi satu panggilan per frame sudah
   cukup buat tombol lengkap (gambar + hover + klik), tanpa harus mengelola
   state sendiri. Dipakai dalam koordinat LAYAR (tidak kena kamera),
   konsisten dengan HUD/UI lain. */
static int tryButtonBuiltin(const char* name, Value* args, int argc, Value* outResult) {
    const char* canon = name;
    if (strcmp(canon, "Tombol") != 0) return 0;
    if (!ensureWindowOpen() || argc < 5 || args[0].type!=0 || args[1].type!=0 || args[2].type!=0 || args[3].type!=0) {
        errAt("Tombol butuh (x,y,w,h,teks [,r,g,b]).%s", "");
        *outResult = makeNumber(0); return 1;
    }
    int x=(int)args[0].num, y=(int)args[1].num, w=(int)args[2].num, h=(int)args[3].num;
    char buf[256];
    const char* teks = argAsText(args[4], buf, sizeof(buf));
    int baseR = (argc>=8 && args[5].type==0) ? clamp255(args[5].num) : 70;
    int baseG = (argc>=8 && args[6].type==0) ? clamp255(args[6].num) : 90;
    int baseB = (argc>=8 && args[7].type==0) ? clamp255(args[7].num) : 160;

    int mx = g_mouseX, my = g_mouseY;
    int hover = (mx >= x && mx < x+w && my >= y && my < y+h);
    int klik = hover && g_mouseClickedThisFrame[1];

    int rr = hover ? (baseR*3)/2 : baseR, gg = hover ? (baseG*3)/2 : baseG, bb = hover ? (baseB*3)/2 : baseB;
    Value isi[3] = { makeNumber(clamp255(rr)), makeNumber(clamp255(gg)), makeNumber(clamp255(bb)) };
    setDrawColor(isi);
    SDL_Rect rc = { x, y, w, h };
    R_FillRect(&rc);
    Value tepi[3] = { makeNumber(255), makeNumber(255), makeNumber(255) };
    setDrawColor(tepi);
    R_DrawRect(&rc);
    int tw = textWidth(teks, 2);
    drawText(x + (w - tw)/2, y + (h - 16)/2, teks, 2);

    *outResult = makeNumber(klik ? 1 : 0);
    return 1;
}

int tryGraphicsBuiltin(const char* name, Value* args, int argc, Value* outResult) {
    const char* canon = name;
    for (int i = 0; kAlias[i][0]; i++) {
        if (strcmp(name, kAlias[i][0]) == 0) { canon = kAlias[i][1]; break; }
    }

    /* ---------- jendela & siklus frame ---------- */

    if (strcmp(canon, "GrafisBuka") == 0) {
        /* GrafisBuka(lebar, tinggi [, judul]) */
        if (!loadSDL()) { *outResult = makeNumber(0); return 1; }
        NEED_NUMS(2);
        int w = (int)args[0].num;
        int h = (int)args[1].num;
        if (w < 1 || h < 1 || w > 16384 || h > 16384) {
            errAt("ukuran window tidak valid (harus 1..16384 per sisi).%s", "");
            *outResult = makeNumber(0); return 1;
        }
        const char* title = (argc>=3 && args[2].type==1 && args[2].str) ? args[2].str : "bahasaku";
        closeWindowOnly(); /* v26.6: GrafisBuka dua kali tidak lagi membocorkan window lama */
        g_window = p_SDL_CreateWindow(title, (int)SDL_WINDOWPOS_UNDEFINED, (int)SDL_WINDOWPOS_UNDEFINED, w, h, SDL_WINDOW_SHOWN);
        if (!g_window) { errAt("gagal membuat window: %s", p_SDL_GetError()); *outResult = makeNumber(0); return 1; }
        /* Coba renderer accelerated+vsync dulu (normal, ada GPU/driver
           video sungguhan). Kalau gagal (mis. SDL_VIDEODRIVER=dummy di
           lingkungan headless/CI tanpa GPU), coba lagi tanpa flag sama
           sekali supaya SDL2 pakai render driver software apa pun yang
           tersedia -- lebih lambat tapi tetap jalan. */
        g_renderer = p_SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!g_renderer) g_renderer = p_SDL_CreateRenderer(g_window, -1, 0);
        if (!g_renderer) {
            errAt("gagal membuat renderer: %s", p_SDL_GetError());
            p_SDL_DestroyWindow(g_window); g_window = NULL;
            *outResult = makeNumber(0); return 1;
        }
        p_SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND_); /* v26.6: dukung GrafisAlpha */
        g_windowOpen = 1;
        g_windowW = w; g_windowH = h; /* v26.5: untuk GrafisLebar()/GrafisTinggi() */
        g_alpha = 255;
        memset(g_mouseDown, 0, sizeof(g_mouseDown));
        memset(g_keyPressedThisFrame, 0, sizeof(g_keyPressedThisFrame));
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisTutup") == 0) {
        graphicsShutdownIfNeeded();
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisJalan") == 0) {
        if (!g_windowOpen) { *outResult = makeNumber(0); return 1; }
        pollEvents();
        dispatchBindings();
        *outResult = makeNumber(g_windowOpen ? 1 : 0);
        return 1;
    }

    if (strcmp(canon, "GrafisBersihkan") == 0) {
        /* GrafisBersihkan(r, g, b) -- selalu opak, tidak terpengaruh GrafisAlpha */
        NEED_WINDOW();
        NEED_NUMS(3);
        p_SDL_SetRenderDrawColor(g_renderer, clamp255(args[0].num), clamp255(args[1].num), clamp255(args[2].num), 255);
        p_SDL_RenderClear(g_renderer);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisTampilkan") == 0) {
        NEED_WINDOW();
        p_SDL_RenderPresent(g_renderer);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisTunda") == 0) {
        /* GrafisTunda(ms) -- pembatas frame rate sederhana (mis. 16 utk ~60fps) */
        NEED_NUMS(1);
        if (sdlLoadOk && args[0].num > 0) p_SDL_Delay((unsigned int)args[0].num);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisLebar") == 0) {
        /* v26.5: lebar window aktif, berguna buat clamp posisi objek
           ke batas layar tanpa hardcode angka di kode game. */
        *outResult = makeNumber(g_windowOpen ? g_windowW : 0);
        return 1;
    }
    if (strcmp(canon, "GrafisTinggi") == 0) {
        *outResult = makeNumber(g_windowOpen ? g_windowH : 0);
        return 1;
    }

    if (strcmp(canon, "GrafisWaktu") == 0) {
        /* v26.6: GrafisWaktu() -> milidetik sejak SDL dimuat. Untuk
           menghitung delta waktu antar frame / animasi berbasis waktu. */
        *outResult = makeNumber(sdlLoadOk ? (double)p_SDL_GetTicks() : 0);
        return 1;
    }

    if (strcmp(canon, "GrafisJudul") == 0) {
        /* v26.6: GrafisJudul("teks") -- ganti judul window saat program jalan */
        NEED_WINDOW();
        char buf[64];
        p_SDL_SetWindowTitle(g_window, argc >= 1 ? argAsText(args[0], buf, sizeof(buf)) : "");
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisSimpan") == 0) {
        /* v26.6: GrafisSimpan("hasil.bmp") -- simpan isi layar jadi gambar.
           Panggil SETELAH menggambar, SEBELUM GrafisTampilkan(). */
        NEED_WINDOW();
        if (argc < 1 || args[0].type != 1 || !args[0].str) {
            errAt("butuh nama file berupa teks, contoh SimpanLayar(\"hasil.bmp\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        *outResult = makeNumber(saveBMP(args[0].str));
        return 1;
    }

    if (strcmp(canon, "GrafisAlpha") == 0) {
        /* v26.6: GrafisAlpha(0..255) -- transparansi untuk SEMUA gambar
           berikutnya (0 = tembus pandang, 255 = opak, default 255). */
        NEED_NUMS(1);
        g_alpha = clamp255(args[0].num);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "KameraMulai") == 0) {
        /* v27: KameraMulai(x,y) -- mulai geser semua gambar berikutnya
           sejauh -(x,y), sampai KameraSelesai() dipanggil. Skrip tetap
           pakai koordinat dunia; cocok buat level lebih besar dari layar
           (platformer/RPG scrolling). Panggilan Teks()/UI di LUAR blok ini
           tidak ikut tergeser -- taruh HUD di luar KameraMulai/Selesai. */
        NEED_NUMS(2);
        g_camActive = 1; g_camX = args[0].num; g_camY = args[1].num;
        *outResult = makeNumber(1);
        return 1;
    }
    if (strcmp(canon, "KameraSelesai") == 0) {
        g_camActive = 0;
        *outResult = makeNumber(1);
        return 1;
    }
    if (strcmp(canon, "KeLayarX") == 0) {
        /* KeLayarX/Y(x,y) -- konversi koordinat dunia ke koordinat layar
           sesuai kamera aktif saat ini. Berguna buat cek klik mouse (yang
           selalu dalam koordinat layar) terhadap objek dunia. */
        NEED_NUMS(1); *outResult = makeNumber(camX((int)args[0].num)); return 1;
    }
    if (strcmp(canon, "KeLayarY") == 0) {
        NEED_NUMS(1); *outResult = makeNumber(camY((int)args[0].num)); return 1;
    }

    /* v27: partikel & tombol UI */
    { Value pr; if (tryParticleBuiltin(canon, args, argc, &pr)) return (*outResult = pr, 1); }
    { Value br; if (tryButtonBuiltin(canon, args, argc, &br)) return (*outResult = br, 1); }

    /* ---------- primitif gambar ---------- */

    if (strcmp(canon, "GrafisKotak") == 0) {
        /* GrafisKotak(x, y, w, h, r, g, b [, isi]) -- w/h negatif dinormalisasi (v26.5) */
        NEED_WINDOW();
        NEED_NUMS(7);
        SDL_Rect rect = normalizeRect((int)args[0].num, (int)args[1].num, (int)args[2].num, (int)args[3].num);
        setDrawColor(&args[4]);
        int isi = (argc>=8) ? truthy(args[7]) : 1;
        if (isi) R_FillRect(&rect);
        else R_DrawRect(&rect);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisKotakBulat") == 0) {
        /* v26.6: GrafisKotakBulat(x, y, w, h, radius, r, g, b [, isi]) */
        NEED_WINDOW();
        NEED_NUMS(8);
        SDL_Rect rc = normalizeRect((int)args[0].num, (int)args[1].num, (int)args[2].num, (int)args[3].num);
        int rad = (int)args[4].num;
        int maxR = (rc.w < rc.h ? rc.w : rc.h) / 2;
        if (rad > maxR) rad = maxR;
        setDrawColor(&args[5]);
        int isi = (argc>=9) ? truthy(args[8]) : 1;
        if (rc.w > 0 && rc.h > 0) {
            if (rad <= 0) {
                if (isi) R_FillRect(&rc); else R_DrawRect(&rc);
            } else if (isi) fillRoundRect(rc, rad);
            else outlineRoundRect(rc, rad);
        }
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisSegitiga") == 0) {
        /* v26.5: GrafisSegitiga(x1,y1, x2,y2, x3,y3, r,g,b [, isi]) */
        NEED_WINDOW();
        NEED_NUMS(9);
        int x1=(int)args[0].num, y1=(int)args[1].num;
        int x2=(int)args[2].num, y2=(int)args[3].num;
        int x3=(int)args[4].num, y3=(int)args[5].num;
        setDrawColor(&args[6]);
        int isi = (argc>=10) ? truthy(args[9]) : 1;
        if (isi) fillTriangle(x1,y1,x2,y2,x3,y3);
        else outlineTriangle(x1,y1,x2,y2,x3,y3);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisLingkaran") == 0) {
        /* GrafisLingkaran(cx, cy, radius, r, g, b [, isi]) */
        NEED_WINDOW();
        NEED_NUMS(6);
        int cx = (int)args[0].num, cy = (int)args[1].num, rad = (int)args[2].num;
        setDrawColor(&args[3]);
        int isi = (argc>=7) ? truthy(args[6]) : 1;
        if (isi) fillCircle(cx, cy, rad); else outlineCircle(cx, cy, rad);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisElips") == 0) {
        /* v26.6: GrafisElips(cx, cy, rx, ry, r, g, b [, isi]) */
        NEED_WINDOW();
        NEED_NUMS(7);
        int cx = (int)args[0].num, cy = (int)args[1].num;
        int rx = (int)args[2].num, ry = (int)args[3].num;
        setDrawColor(&args[4]);
        int isi = (argc>=8) ? truthy(args[7]) : 1;
        if (isi) fillEllipse(cx, cy, rx, ry); else outlineEllipse(cx, cy, rx, ry);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisGaris") == 0) {
        /* GrafisGaris(x1, y1, x2, y2, r, g, b) */
        NEED_WINDOW();
        NEED_NUMS(7);
        setDrawColor(&args[4]);
        R_DrawLine((int)args[0].num, (int)args[1].num, (int)args[2].num, (int)args[3].num);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisGarisTebal") == 0) {
        /* v26.6: GrafisGarisTebal(x1, y1, x2, y2, tebal, r, g, b) */
        NEED_WINDOW();
        NEED_NUMS(8);
        setDrawColor(&args[5]);
        int t = (int)args[4].num;
        if (t > 512) t = 512;
        thickLine((int)args[0].num, (int)args[1].num, (int)args[2].num, (int)args[3].num, t);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisTitik") == 0) {
        /* GrafisTitik(x, y, r, g, b) */
        NEED_WINDOW();
        NEED_NUMS(5);
        setDrawColor(&args[2]);
        R_DrawPoint((int)args[0].num, (int)args[1].num);
        *outResult = makeNumber(1);
        return 1;
    }

    /* ---------- teks (v26.6) ---------- */

    if (strcmp(canon, "GrafisTeks") == 0) {
        /* GrafisTeks(x, y, teks, r, g, b [, skala]) -- font bitmap 5x7 bawaan;
           skala 1 = kecil, 2-3 = nyaman dibaca, dst. Teks boleh angka. */
        NEED_WINDOW();
        if (argc < 6 || args[0].type != 0 || args[1].type != 0 ||
            args[3].type != 0 || args[4].type != 0 || args[5].type != 0) {
            fprintf(stderr, "*** GRAFIS: %s(x, y, teks, r, g, b [, skala]) -- argumen kurang atau bukan angka ***\n", name);
            *outResult = makeNumber(0); return 1;
        }
        char buf[64];
        const char* txt = argAsText(args[2], buf, sizeof(buf));
        int s = (argc >= 7 && args[6].type == 0) ? clampScale(args[6]) : 1;
        setDrawColor(&args[3]);
        drawText((int)args[0].num, (int)args[1].num, txt, s);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GrafisLebarTeks") == 0) {
        /* GrafisLebarTeks(teks [, skala]) -> lebar piksel teks (untuk rata
           tengah / rata kanan). Tidak butuh window terbuka. */
        char buf[64];
        const char* txt = argc >= 1 ? argAsText(args[0], buf, sizeof(buf)) : "";
        int s = (argc >= 2 && args[1].type == 0) ? clampScale(args[1]) : 1;
        *outResult = makeNumber(textWidth(txt, s));
        return 1;
    }

    /* ---------- input ---------- */

    if (strcmp(canon, "GrafisMouseX") == 0) { *outResult = makeNumber(g_mouseX); return 1; }
    if (strcmp(canon, "GrafisMouseY") == 0) { *outResult = makeNumber(g_mouseY); return 1; }
    if (strcmp(canon, "GrafisMouseKlik") == 0) {
        /* GrafisMouseKlik(tombol) -- tombol boleh "KIRI"/"TENGAH"/"KANAN"
           (v26.5, konsisten dengan GrafisTombolDitekan) ATAU angka SDL
           asli 1/2/3 seperti sebelumnya; default kiri kalau diabaikan.
           True hanya pada frame tombol baru ditekan (edge-triggered). */
        int btn = (argc>=1) ? resolveMouseButton(args[0]) : 1;
        *outResult = makeNumber(g_mouseClickedThisFrame[btn] ? 1 : 0);
        return 1;
    }
    if (strcmp(canon, "GrafisMouseTahan") == 0) {
        /* GrafisMouseTahan(tombol) -- true selama tombol masih ditekan;
           terima nama string atau angka, lihat catatan GrafisMouseKlik. */
        int btn = (argc>=1) ? resolveMouseButton(args[0]) : 1;
        *outResult = makeNumber(g_mouseDown[btn] ? 1 : 0);
        return 1;
    }
    if (strcmp(canon, "GrafisMouseRoda") == 0) {
        /* v26.6: GrafisMouseRoda() -> putaran roda mouse di frame ini
           (positif = scroll ke atas/menjauh, negatif = ke bawah, 0 = diam). */
        *outResult = makeNumber(g_wheelY);
        return 1;
    }

    if (strcmp(canon, "GrafisTombolDitekan") == 0) {
        /* GrafisTombolDitekan("KIRI"/"KANAN"/"ATAS"/"BAWAH"/"SPASI"/huruf tunggal/dll)
           -- true SELAMA tombol ditahan (cocok untuk gerak karakter). */
        int scancode = (argc>=1) ? scancodeFromArg(args[0]) : 0;
        if (scancode <= 0) { *outResult = makeNumber(0); return 1; }
        int numkeys = 0;
        const unsigned char* state = p_SDL_GetKeyboardState(&numkeys);
        if (!state || scancode >= numkeys) { *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(state[scancode] ? 1 : 0);
        return 1;
    }

    if (strcmp(canon, "GrafisTombolTekan") == 0) {
        /* v26.6: GrafisTombolTekan("SPASI") -- true HANYA di frame tombol
           baru ditekan (sekali per tekan, auto-repeat diabaikan). Cocok
           untuk loncat, tembak, pause, menu -- aksi satu kali. Nama tombol
           sama persis dengan GrafisTombolDitekan. */
        int scancode = (argc>=1) ? scancodeFromArg(args[0]) : 0;
        *outResult = makeNumber((scancode > 0 && scancode < 512 && g_keyPressedThisFrame[scancode]) ? 1 : 0);
        return 1;
    }

    /* ---------- gambar & sprite (v26.7) ---------- */

    if (strcmp(canon, "MuatGambar") == 0) {
        /* MuatGambar("file.bmp" [, r,g,b]) -> id gambar (0 = gagal).
           r,g,b opsional = warna yang dijadikan transparan (color key). */
        NEED_WINDOW();
        if (argc < 1 || args[0].type != 1 || !args[0].str) {
            errAt("MuatGambar butuh nama file berupa teks, contoh MuatGambar(\"sprite.bmp\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int useKey = (argc >= 4 && args[1].type == 0 && args[2].type == 0 && args[3].type == 0);
        *outResult = makeNumber(loadImage(args[0].str, useKey,
            useKey ? clamp255(args[1].num) : 0, useKey ? clamp255(args[2].num) : 0, useKey ? clamp255(args[3].num) : 0));
        return 1;
    }

    if (strcmp(canon, "Gambar") == 0) {
        /* Gambar(id, x, y [, w, h]) -- w/h negatif = cermin */
        NEED_WINDOW(); NEED_NUMS(3);
        ImgSlot* im = imgGet(name, args[0]);
        if (!im) { *outResult = makeNumber(0); return 1; }
        int w = im->w, h = im->h;
        if (argc >= 5 && args[3].type == 0 && args[4].type == 0) { w = (int)args[3].num; h = (int)args[4].num; }
        int flip; SDL_Rect dst = rectFlip((int)args[1].num, (int)args[2].num, w, h, &flip);
        drawImage(im, NULL, &dst, 0.0, flip);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GambarBagian") == 0) {
        /* GambarBagian(id, sx,sy,sw,sh, x,y [, w,h]) -- potong sebagian gambar (sprite sheet) */
        NEED_WINDOW(); NEED_NUMS(7);
        ImgSlot* im = imgGet(name, args[0]);
        if (!im) { *outResult = makeNumber(0); return 1; }
        SDL_Rect src = { (int)args[1].num, (int)args[2].num, (int)args[3].num, (int)args[4].num };
        int w = src.w, h = src.h;
        if (argc >= 9 && args[7].type == 0 && args[8].type == 0) { w = (int)args[7].num; h = (int)args[8].num; }
        int flip; SDL_Rect dst = rectFlip((int)args[5].num, (int)args[6].num, w, h, &flip);
        drawImage(im, &src, &dst, 0.0, flip);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GambarFrame") == 0) {
        /* GambarFrame(id, nomor, lebarFrame, tinggiFrame, x, y [, skala])
           -- ambil frame ke-nomor (mulai 0, kiri ke kanan lalu ke bawah) dari
           sprite sheet. skala negatif = cermin. */
        NEED_WINDOW(); NEED_NUMS(6);
        ImgSlot* im = imgGet(name, args[0]);
        if (!im) { *outResult = makeNumber(0); return 1; }
        int n = (int)args[1].num, fw = (int)args[2].num, fh = (int)args[3].num;
        if (fw < 1 || fh < 1) { errAt("GambarFrame: ukuran frame harus lebih dari 0.%s", ""); *outResult = makeNumber(0); return 1; }
        int cols = im->w / fw; if (cols < 1) cols = 1;
        if (n < 0) n = 0;
        SDL_Rect src = { (n % cols) * fw, (n / cols) * fh, fw, fh };
        double sc = (argc >= 7 && args[6].type == 0) ? args[6].num : 1.0;
        int flip; SDL_Rect dst = rectFlip((int)args[4].num, (int)args[5].num, (int)(fw * sc), (int)(fh * sc), &flip);
        drawImage(im, &src, &dst, 0.0, flip);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GambarPutar") == 0) {
        /* GambarPutar(id, x, y, sudut [, skala, balikH, balikV]) -- sudut dalam
           derajat searah jarum jam, diputar di tengah gambar; x,y = pojok
           kiri-atas gambar sebelum diputar */
        NEED_WINDOW(); NEED_NUMS(4);
        ImgSlot* im = imgGet(name, args[0]);
        if (!im) { *outResult = makeNumber(0); return 1; }
        double sc = (argc >= 5 && args[4].type == 0) ? args[4].num : 1.0;
        if (sc < 0) sc = -sc;
        SDL_Rect dst = { (int)args[1].num, (int)args[2].num, (int)(im->w * sc), (int)(im->h * sc) };
        int flip = 0;
        if (argc >= 6 && truthy(args[5])) flip |= 1;
        if (argc >= 7 && truthy(args[6])) flip |= 2;
        drawImage(im, NULL, &dst, args[3].num, flip);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "LebarGambar") == 0 || strcmp(canon, "TinggiGambar") == 0) {
        ImgSlot* im = (argc >= 1) ? imgGet(name, args[0]) : NULL;
        *outResult = makeNumber(im ? (canon[0] == 'L' ? im->w : im->h) : 0);
        return 1;
    }

    if (strcmp(canon, "BuangGambar") == 0) {
        ImgSlot* im = (argc >= 1) ? imgGet(name, args[0]) : NULL;
        if (im) { p_SDL_DestroyTexture(im->tex); im->tex = NULL; im->w = im->h = 0; }
        *outResult = makeNumber(im ? 1 : 0);
        return 1;
    }

    if (strcmp(canon, "GambarMode") == 0) {
        /* GambarMode("PIKSEL") = tajam, cocok pixel art (default);
           GambarMode("HALUS") = diperhalus saat diperbesar/diperkecil.
           Berlaku untuk gambar yang dimuat SETELAH ini. */
        if (argc >= 1 && args[0].type == 1 && args[0].str) g_imgFilter = (strcasecmp(args[0].str, "HALUS") == 0) ? 1 : 0;
        *outResult = makeNumber(1);
        return 1;
    }

    /* ---------- poligon & gradien (v26.7) ---------- */

    if (strcmp(canon, "Poligon") == 0) {
        /* Poligon(titik, r,g,b [, isi]) -- titik = [x1,y1,x2,y2,...] atau [[x1,y1],[x2,y2],...] */
        NEED_WINDOW();
        if (argc < 4 || args[0].type != 2 || args[1].type != 0 || args[2].type != 0 || args[3].type != 0) {
            errAt("Poligon(titik, r, g, b [, isi]) -- titik harus array [x1,y1,x2,y2,...] atau [[x1,y1],...].%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int cap = args[0].arrLen > 0 ? args[0].arrLen : 1;
        if (cap > MAX_POLY * 2) { errAt("Poligon: terlalu banyak titik (maks 4096).%s", ""); *outResult = makeNumber(0); return 1; }
        double* px = (double*)malloc(sizeof(double) * (size_t)cap);
        double* py = (double*)malloc(sizeof(double) * (size_t)cap);
        int n = (px && py) ? readPoints(args[0], px, py) : -1;
        if (n < 2) {
            errAt("Poligon: butuh minimal 2 titik berupa angka (jumlah angka harus genap).%s", "");
            free(px); free(py); *outResult = makeNumber(0); return 1;
        }
        setDrawColor(&args[1]);
        int isi = (argc >= 5) ? truthy(args[4]) : 1;
        if (isi && n >= 3) fillPolygon(px, py, n); else outlinePolygon(px, py, n);
        free(px); free(py);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GradienV") == 0 || strcmp(canon, "GradienH") == 0) {
        /* GradienV(x,y,w,h, r1,g1,b1, r2,g2,b2) -- atas->bawah; GradienH -- kiri->kanan */
        NEED_WINDOW(); NEED_NUMS(10);
        SDL_Rect rc = normalizeRect((int)args[0].num, (int)args[1].num, (int)args[2].num, (int)args[3].num);
        if (rc.w > 0 && rc.h > 0) {
            int vertical = (canon[7] == 'V');
            int steps = vertical ? rc.h : rc.w;
            for (int i = 0; i < steps; i++) {
                gradColor(&args[4], &args[7], steps > 1 ? (double)i / (steps - 1) : 0.0);
                if (vertical) hline(rc.x, rc.x + rc.w - 1, rc.y + i);
                else R_DrawLine(rc.x + i, rc.y, rc.x + i, rc.y + rc.h - 1);
            }
        }
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "GradienBulat") == 0) {
        /* GradienBulat(cx,cy,radius, r1,g1,b1, r2,g2,b2) -- pusat = warna 1, tepi = warna 2 */
        NEED_WINDOW(); NEED_NUMS(9);
        radialGradient((int)args[0].num, (int)args[1].num, (int)args[2].num, &args[3], &args[6]);
        *outResult = makeNumber(1);
        return 1;
    }

    /* ---------- suara (v26.7) ---------- */

    if (strcmp(canon, "Nada") == 0) {
        /* Nada(frekuensi, durasiMs [, volume 0-100, bentuk]) -- bunyi langsung
           (tidak menunggu). bentuk: "SINUS" (default), "KOTAK", "GERGAJI",
           "SEGITIGA", "NOISE". Hasil = nomor suara (untuk Hentikan). */
        NEED_NUMS(2);
        if (!ensureAudio()) { *outResult = makeNumber(0); return 1; }
        double freq = args[0].num; if (freq < 20) freq = 20; if (freq > 20000) freq = 20000;
        long frames = (long)(args[1].num * AUDIO_RATE / 1000.0);
        if (frames < 1) { *outResult = makeNumber(0); return 1; }
        double vol = (argc >= 3 && args[2].type == 0) ? args[2].num : 70;
        if (vol < 0) vol = 0; if (vol > 100) vol = 100;
        Voice v; memset(&v, 0, sizeof(v));
        v.kind = 1; v.freq = freq; v.remaining = v.total = frames; v.vol = (float)(vol / 100.0);
        v.shape = (argc >= 4) ? shapeFromArg(args[3]) : 0;
        *outResult = makeNumber(startVoice(&v));
        return 1;
    }

    if (strcmp(canon, "MuatSuara") == 0) {
        /* MuatSuara("file.wav") -> id suara (0 = gagal) */
        if (argc < 1 || args[0].type != 1 || !args[0].str) {
            errAt("MuatSuara butuh nama file berupa teks, contoh MuatSuara(\"ding.wav\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int slot = -1;
        for (int i = 0; i < MAX_SOUNDS; i++) if (!g_sounds[i].data) { slot = i; break; }
        if (slot < 0) { errAt("terlalu banyak suara dimuat (maks 128), pakai BuangSuara().%s", ""); *outResult = makeNumber(0); return 1; }
        Sound sd = { NULL, 0 };
        if (!loadWav(args[0].str, &sd)) { *outResult = makeNumber(0); return 1; }
        ALOCK(); g_sounds[slot] = sd; AUNLOCK();
        *outResult = makeNumber(slot + 1);
        return 1;
    }

    if (strcmp(canon, "Mainkan") == 0) {
        /* Mainkan(idSuara [, volume 0-100, ulang]) -> nomor suara (untuk Hentikan) */
        NEED_NUMS(1);
        int id = validSound(args[0]);
        if (!id) { errAt("Mainkan: id suara tidak valid (pakai hasil MuatSuara).%s", ""); *outResult = makeNumber(0); return 1; }
        if (!ensureAudio()) { *outResult = makeNumber(0); return 1; }
        double vol = (argc >= 2 && args[1].type == 0) ? args[1].num : 100;
        if (vol < 0) vol = 0; if (vol > 100) vol = 100;
        Voice v; memset(&v, 0, sizeof(v));
        v.kind = 2; v.sound = id - 1; v.vol = (float)(vol / 100.0);
        v.loop = (argc >= 3) ? truthy(args[2]) : 0;
        *outResult = makeNumber(startVoice(&v));
        return 1;
    }

    if (strcmp(canon, "Hentikan") == 0) {
        /* Hentikan() = semua suara; Hentikan(nomor) = satu suara */
        if (g_audioDev) {
            ALOCK();
            if (argc >= 1 && args[0].type == 0 && (int)args[0].num >= 1 && (int)args[0].num <= MAX_VOICES)
                { Voice* hv = &g_voices[(int)args[0].num - 1]; hv->active = 0; if (hv->kind == 3) { free(hv->own); hv->own = NULL; } }
            else if (argc == 0)
                for (int i = 0; i < MAX_VOICES; i++) { g_voices[i].active = 0; if (g_voices[i].kind == 3) { free(g_voices[i].own); g_voices[i].own = NULL; } }
            AUNLOCK();
        }
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "BuangSuara") == 0) {
        int id = (argc >= 1) ? validSound(args[0]) : 0;
        if (id) {
            ALOCK();
            for (int i = 0; i < MAX_VOICES; i++) if (g_voices[i].active && g_voices[i].kind == 2 && g_voices[i].sound == id - 1) g_voices[i].active = 0;
            free(g_sounds[id - 1].data); g_sounds[id - 1].data = NULL; g_sounds[id - 1].frames = 0;
            AUNLOCK();
        }
        *outResult = makeNumber(id ? 1 : 0);
        return 1;
    }

    if (strcmp(canon, "VolumeSuara") == 0) {
        /* VolumeSuara(0-100) -- volume utama semua suara (default 80) */
        NEED_NUMS(1);
        double v = args[0].num; if (v < 0) v = 0; if (v > 100) v = 100;
        g_master = (float)(v / 100.0);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "SuaraMain") == 0) {
        /* SuaraMain() -> jumlah suara yang sedang bunyi. Untuk menunggu:
           Selama (SuaraMain() > 0) { Jeda(10); } */
        int cnt = 0;
        if (g_audioDev) {
            ALOCK();
            for (int i = 0; i < MAX_VOICES; i++) if (g_voices[i].active) cnt++;
            AUNLOCK();
        }
        *outResult = makeNumber(cnt);
        return 1;
    }

    /* ---------- font TTF (v26.8) ---------- */

    if (strcmp(canon, "MuatFont") == 0) {
        /* MuatFont("file.ttf") -> id font (0 = gagal). Tidak butuh window. */
        if (argc < 1 || args[0].type != 1 || !args[0].str) {
            errAt("MuatFont butuh nama file berupa teks, contoh MuatFont(\"arial.ttf\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int slot = -1;
        for (int i = 0; i < MAX_FONT; i++) if (!g_fonts[i]) { slot = i; break; }
        if (slot < 0) { errAt("terlalu banyak font dimuat (maks 16), pakai BuangFont().%s", ""); *outResult = makeNumber(0); return 1; }
        const char* why = "";
        TTFont* tf = ttfOpen(args[0].str, &why);
        if (!tf) { fprintf(stderr, "*** GRAFIS: gagal memuat font '%s': %s ***\n", args[0].str, why); *outResult = makeNumber(0); return 1; }
        g_fonts[slot] = tf;
        *outResult = makeNumber(slot + 1);
        return 1;
    }

    if (strcmp(canon, "TeksFont") == 0) {
        /* TeksFont(idFont, ukuran, x, y, teks, r,g,b) -- x,y = pojok kiri-atas; teks boleh berisi \n */
        NEED_WINDOW();
        if (argc < 8 || args[0].type != 0 || args[1].type != 0 || args[2].type != 0 || args[3].type != 0 ||
            args[5].type != 0 || args[6].type != 0 || args[7].type != 0) {
            errAt("TeksFont(idFont, ukuran, x, y, teks, r, g, b) -- argumen kurang atau bukan angka.%s", "");
            *outResult = makeNumber(0); return 1;
        }
        TTFont* tf = fontGet(name, args[0]);
        if (!tf) { *outResult = makeNumber(0); return 1; }
        char buf[64];
        const char* txt = argAsText(args[4], buf, sizeof(buf));
        int size = (int)args[1].num;
        if (size < 4 || size > 300) { errAt("TeksFont: ukuran harus 4..300.%s", ""); *outResult = makeNumber(0); return 1; }
        if (!*txt) { *outResult = makeNumber(1); return 1; }
        TextCache* t = textTexture((int)args[0].num, size, txt);
        if (!t) { errAt("TeksFont: gagal merender teks.%s", ""); *outResult = makeNumber(0); return 1; }
        p_SDL_SetTextureColorMod(t->tex, (unsigned char)clamp255(args[5].num), (unsigned char)clamp255(args[6].num), (unsigned char)clamp255(args[7].num));
        p_SDL_SetTextureAlphaMod(t->tex, (unsigned char)g_alpha);
        SDL_Rect dst = { (int)args[2].num, (int)args[3].num, t->w, t->h };
        p_SDL_RenderCopyEx(g_renderer, t->tex, NULL, &dst, 0.0, NULL, 0);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "LebarTeksFont") == 0 || strcmp(canon, "TinggiTeksFont") == 0) {
        /* LebarTeksFont(id, ukuran, teks) / TinggiTeksFont(id, ukuran) -- tinggi satu baris */
        TTFont* tf = (argc >= 2 && args[1].type == 0) ? fontGet(name, args[0]) : NULL;
        if (!tf) { *outResult = makeNumber(0); return 1; }
        if (canon[0] == 'L') {
            char buf[64];
            const char* txt = argc >= 3 ? argAsText(args[2], buf, sizeof(buf)) : "";
            *outResult = makeNumber(ttfTextWidth(tf, txt, args[1].num));
        } else *outResult = makeNumber(ttfLineHeight(tf, args[1].num));
        return 1;
    }

    if (strcmp(canon, "BuangFont") == 0) {
        TTFont* tf = (argc >= 1) ? fontGet(name, args[0]) : NULL;
        if (tf) {
            int id = (int)args[0].num;
            freeTextCache();
            ttfClose(tf); g_fonts[id - 1] = NULL;
        }
        *outResult = makeNumber(tf ? 1 : 0);
        return 1;
    }

    /* ---------- bentuk dari koordinat (v26.8) ---------- */

    if (strcmp(canon, "BuatBentuk") == 0) {
        /* BuatBentuk(titik) -> id bentuk. Titik relatif terhadap (0,0) = titik pegangan. */
        if (argc < 1 || args[0].type != 2) { errAt("BuatBentuk(titik) -- titik harus array [x1,y1,...] atau [[x1,y1],...].%s", ""); *outResult = makeNumber(0); return 1; }
        int cap = args[0].arrLen > 0 ? args[0].arrLen : 1;
        double* px = (double*)malloc(sizeof(double) * (size_t)cap); double* py = (double*)malloc(sizeof(double) * (size_t)cap);
        int n = (px && py) ? readPoints(args[0], px, py) : -1;
        int slot = -1;
        for (int i = 0; i < MAX_SHAPE; i++) if (!g_shapes[i].x) { slot = i; break; }
        if (n < 2 || slot < 0) {
            if (slot < 0) errAt("terlalu banyak bentuk (maks 64), pakai BuangBentuk().%s", "");
            else errAt("BuatBentuk: butuh minimal 2 titik berupa angka (jumlah angka harus genap).%s", "");
            free(px); free(py); *outResult = makeNumber(0); return 1;
        }
        g_shapes[slot].x = px; g_shapes[slot].y = py; g_shapes[slot].n = n;
        *outResult = makeNumber(slot + 1);
        return 1;
    }

    if (strcmp(canon, "GambarBentuk") == 0) {
        /* GambarBentuk(id, x, y, r,g,b [, isi, skala, sudut]) -- digeser ke x,y, diskalakan, diputar (derajat) */
        NEED_WINDOW(); NEED_NUMS(6);
        int id = (int)args[0].num;
        if (id < 1 || id > MAX_SHAPE || !g_shapes[id - 1].x) { errAt("GambarBentuk: id bentuk tidak valid.%s", ""); *outResult = makeNumber(0); return 1; }
        Shape* sh = &g_shapes[id - 1];
        double* tx = (double*)malloc(sizeof(double) * (size_t)sh->n); double* ty = (double*)malloc(sizeof(double) * (size_t)sh->n);
        if (!tx || !ty) { free(tx); free(ty); *outResult = makeNumber(0); return 1; }
        memcpy(tx, sh->x, sizeof(double) * (size_t)sh->n); memcpy(ty, sh->y, sizeof(double) * (size_t)sh->n);
        double sc = (argc >= 8 && args[7].type == 0) ? args[7].num : 1.0;
        double deg = (argc >= 9 && args[8].type == 0) ? args[8].num : 0.0;
        xform(tx, ty, sh->n, args[1].num, args[2].num, sc, deg);
        setDrawColor(&args[3]);
        int isi = (argc >= 7) ? truthy(args[6]) : 1;
        if (isi && sh->n >= 3) fillPolygon(tx, ty, sh->n); else outlinePolygon(tx, ty, sh->n);
        free(tx); free(ty);
        *outResult = makeNumber(1);
        return 1;
    }

    if (strcmp(canon, "BuangBentuk") == 0) {
        int id = (argc >= 1 && args[0].type == 0) ? (int)args[0].num : 0;
        int ok = (id >= 1 && id <= MAX_SHAPE && g_shapes[id - 1].x);
        if (ok) { free(g_shapes[id - 1].x); free(g_shapes[id - 1].y); memset(&g_shapes[id - 1], 0, sizeof(Shape)); }
        *outResult = makeNumber(ok);
        return 1;
    }

    if (strcmp(canon, "PoligonBeraturan") == 0) {
        /* PoligonBeraturan(sisi, radius [, sudutAwal]) -> larik titik [x1,y1,...] berpusat di (0,0) */
        NEED_NUMS(2);
        int n = (int)args[0].num;
        if (n < 3 || n > 1000) { errAt("PoligonBeraturan: jumlah sisi harus 3..1000.%s", ""); *outResult = makeArray(); return 1; }
        double r = args[1].num, a0 = ((argc >= 3 && args[2].type == 0) ? args[2].num : -90.0) * 3.14159265358979323846 / 180.0;
        Value arr = makeArray();
        for (int i = 0; i < n; i++) {
            double a = a0 + 2.0 * 3.14159265358979323846 * i / n;
            arrPush(&arr, makeNumber(r * cos(a))); arrPush(&arr, makeNumber(r * sin(a)));
        }
        *outResult = arr;
        return 1;
    }

    if (strcmp(canon, "Bintang") == 0) {
        /* Bintang(ujung, radiusLuar, radiusDalam [, sudutAwal]) -> larik titik berpusat di (0,0) */
        NEED_NUMS(3);
        int n = (int)args[0].num;
        if (n < 3 || n > 500) { errAt("Bintang: jumlah ujung harus 3..500.%s", ""); *outResult = makeArray(); return 1; }
        double ro = args[1].num, ri = args[2].num, a0 = ((argc >= 4 && args[3].type == 0) ? args[3].num : -90.0) * 3.14159265358979323846 / 180.0;
        Value arr = makeArray();
        for (int i = 0; i < n * 2; i++) {
            double a = a0 + 3.14159265358979323846 * i / n, r = (i % 2 == 0) ? ro : ri;
            arrPush(&arr, makeNumber(r * cos(a))); arrPush(&arr, makeNumber(r * sin(a)));
        }
        *outResult = arr;
        return 1;
    }

    if (strcmp(canon, "Bezier") == 0) {
        /* Bezier(x0,y0, x1,y1, x2,y2, x3,y3 [, langkah]) -> larik titik kurva kubik (langkah+1 titik) */
        NEED_NUMS(8);
        int st = (argc >= 9 && args[8].type == 0) ? (int)args[8].num : 24;
        if (st < 1) st = 1; if (st > 2000) st = 2000;
        Value arr = makeArray();
        for (int i = 0; i <= st; i++) {
            double t = (double)i / st, u = 1 - t;
            double x = u*u*u*args[0].num + 3*u*u*t*args[2].num + 3*u*t*t*args[4].num + t*t*t*args[6].num;
            double y = u*u*u*args[1].num + 3*u*u*t*args[3].num + 3*u*t*t*args[5].num + t*t*t*args[7].num;
            arrPush(&arr, makeNumber(x)); arrPush(&arr, makeNumber(y));
        }
        *outResult = arr;
        return 1;
    }

    if (strcmp(canon, "Kurva") == 0) {
        /* Kurva(titik [, langkah, tertutup]) -> kurva mulus (Catmull-Rom) yang MELEWATI semua titik */
        if (argc < 1 || args[0].type != 2) { errAt("Kurva(titik [, langkah, tertutup]) -- titik harus array.%s", ""); *outResult = makeArray(); return 1; }
        int cap = args[0].arrLen > 0 ? args[0].arrLen : 1;
        double* px = (double*)malloc(sizeof(double) * (size_t)cap); double* py = (double*)malloc(sizeof(double) * (size_t)cap);
        int n = (px && py) ? readPoints(args[0], px, py) : -1;
        int st = (argc >= 2 && args[1].type == 0) ? (int)args[1].num : 12;
        if (st < 1) st = 1; if (st > 200) st = 200;
        int closed = (argc >= 3) ? truthy(args[2]) : 0;
        if (n < 2) { errAt("Kurva: butuh minimal 2 titik berupa angka.%s", ""); free(px); free(py); *outResult = makeArray(); return 1; }
        long oc = (long)n * st + 2;
        if (oc > 200000) { errAt("Kurva: terlalu banyak titik hasil.%s", ""); free(px); free(py); *outResult = makeArray(); return 1; }
        double* ox = (double*)malloc(sizeof(double) * (size_t)oc); double* oy = (double*)malloc(sizeof(double) * (size_t)oc);
        int m = (ox && oy) ? catmull(px, py, n, st, closed, ox, oy, (int)oc) : 0;
        *outResult = pointsToArray(ox, oy, m);
        free(px); free(py); free(ox); free(oy);
        return 1;
    }

    if (strcmp(canon, "TransformTitik") == 0) {
        /* TransformTitik(titik, dx, dy [, skala, sudut]) -> larik titik baru (skala, putar derajat, lalu geser) */
        if (argc < 3 || args[0].type != 2 || args[1].type != 0 || args[2].type != 0) { errAt("TransformTitik(titik, dx, dy [, skala, sudut]).%s", ""); *outResult = makeArray(); return 1; }
        int cap = args[0].arrLen > 0 ? args[0].arrLen : 1;
        double* px = (double*)malloc(sizeof(double) * (size_t)cap); double* py = (double*)malloc(sizeof(double) * (size_t)cap);
        int n = (px && py) ? readPoints(args[0], px, py) : -1;
        if (n < 1) { errAt("TransformTitik: titik tidak valid.%s", ""); free(px); free(py); *outResult = makeArray(); return 1; }
        xform(px, py, n, args[1].num, args[2].num, (argc >= 4 && args[3].type == 0) ? args[3].num : 1.0, (argc >= 5 && args[4].type == 0) ? args[4].num : 0.0);
        *outResult = pointsToArray(px, py, n);
        free(px); free(py);
        return 1;
    }

    if (strcmp(canon, "Polilinear") == 0) {
        /* Polilinear(titik, r,g,b [, tertutup, tebal]) -- garis sambung lewat semua titik */
        NEED_WINDOW();
        if (argc < 4 || args[0].type != 2 || args[1].type != 0 || args[2].type != 0 || args[3].type != 0) { errAt("Polilinear(titik, r, g, b [, tertutup, tebal]).%s", ""); *outResult = makeNumber(0); return 1; }
        int cap = args[0].arrLen > 0 ? args[0].arrLen : 1;
        double* px = (double*)malloc(sizeof(double) * (size_t)cap); double* py = (double*)malloc(sizeof(double) * (size_t)cap);
        int n = (px && py) ? readPoints(args[0], px, py) : -1;
        if (n < 2) { errAt("Polilinear: butuh minimal 2 titik berupa angka.%s", ""); free(px); free(py); *outResult = makeNumber(0); return 1; }
        setDrawColor(&args[1]);
        int closed = (argc >= 5) ? truthy(args[4]) : 0;
        int th = (argc >= 6 && args[5].type == 0) ? (int)args[5].num : 1;
        for (int i = 0; i + 1 < n + (closed ? 1 : 0); i++) {
            int j = (i + 1) % n;
            int x1 = (int)floor(px[i] + 0.5), y1 = (int)floor(py[i] + 0.5), x2 = (int)floor(px[j] + 0.5), y2 = (int)floor(py[j] + 0.5);
            if (th > 1) thickLine(x1, y1, x2, y2, th); else R_DrawLine(x1, y1, x2, y2);
        }
        free(px); free(py);
        *outResult = makeNumber(1);
        return 1;
    }

    /* ---------- suara dari script (v26.8) ---------- */

    if (strcmp(canon, "BuatSuara") == 0) {
        /* BuatSuara(larikSampel [, lajuSampel=44100]) -> id suara. Sampel angka -1..1 (mono). Dimainkan dengan Mainkan(id). */
        if (argc < 1 || args[0].type != 2 || args[0].arrLen < 1) { errAt("BuatSuara(larikSampel [, laju]) -- butuh larik angka -1..1.%s", ""); *outResult = makeNumber(0); return 1; }
        double rate = (argc >= 2 && args[1].type == 0) ? args[1].num : AUDIO_RATE;
        if (rate < 1000 || rate > 192000) { errAt("BuatSuara: laju sampel harus 1000..192000.%s", ""); *outResult = makeNumber(0); return 1; }
        int ns = args[0].arrLen;
        if (ns > 20000000) { errAt("BuatSuara: terlalu banyak sampel.%s", ""); *outResult = makeNumber(0); return 1; }
        for (int i = 0; i < ns; i++) if (args[0].arr[i].type != 0) { errAt("BuatSuara: semua sampel harus angka.%s", ""); *outResult = makeNumber(0); return 1; }
        long of = (long)((double)ns * AUDIO_RATE / rate); if (of < 1) of = 1;
        if (of > (long)AUDIO_RATE * 600) { errAt("BuatSuara: suara terlalu panjang (maks 10 menit).%s", ""); *outResult = makeNumber(0); return 1; }
        float* data = (float*)malloc(sizeof(float) * 2 * (size_t)of);
        if (!data) { *outResult = makeNumber(0); return 1; }
        for (long i = 0; i < of; i++) {
            double sp = (double)i * rate / AUDIO_RATE; long i0 = (long)sp; double fr = sp - i0;
            if (i0 >= ns) i0 = ns - 1;
            long i1 = i0 + 1 < ns ? i0 + 1 : ns - 1;
            double v = args[0].arr[i0].num + (args[0].arr[i1].num - args[0].arr[i0].num) * fr;
            if (v > 1) v = 1; if (v < -1) v = -1;
            data[2 * i] = data[2 * i + 1] = (float)v;
        }
        Sound sd = { data, of };
        int id = addSound(sd);
        if (!id) { free(data); errAt("terlalu banyak suara dimuat (maks 128), pakai BuangSuara().%s", ""); }
        *outResult = makeNumber(id);
        return 1;
    }

    if (strcmp(canon, "BuatNada") == 0) {
        /* BuatNada(frekuensi, durasiMs [, volume, bentuk]) -> id suara (tidak langsung bunyi; Mainkan(id) berkali-kali) */
        NEED_NUMS(2);
        double freq = args[0].num; if (freq < 20) freq = 20; if (freq > 20000) freq = 20000;
        long frames = (long)(args[1].num * AUDIO_RATE / 1000.0);
        if (frames < 1 || frames > (long)AUDIO_RATE * 60) { errAt("BuatNada: durasi harus 1 ms .. 60000 ms.%s", ""); *outResult = makeNumber(0); return 1; }
        double vol = ((argc >= 3 && args[2].type == 0) ? args[2].num : 70); if (vol < 0) vol = 0; if (vol > 100) vol = 100;
        int shape = (argc >= 4) ? shapeFromArg(args[3]) : 0;
        float* data = (float*)malloc(sizeof(float) * 2 * (size_t)frames);
        if (!data) { *outResult = makeNumber(0); return 1; }
        double ph = 0; unsigned int rng = 777u;
        for (long i = 0; i < frames; i++) {
            double env = 1.0;
            if (i < AUDIO_RATE / 200) env = (double)i / (AUDIO_RATE / 200);
            long rem = frames - i; if (rem < AUDIO_RATE / 100) { double e2 = (double)rem / (AUDIO_RATE / 100); if (e2 < env) env = e2; }
            data[2 * i] = data[2 * i + 1] = (float)(oscShape(shape, ph, &rng) * vol / 100.0 * env);
            ph += freq / AUDIO_RATE; if (ph >= 1.0) ph -= 1.0;
        }
        Sound sd = { data, frames };
        int id = addSound(sd);
        if (!id) { free(data); errAt("terlalu banyak suara dimuat (maks 128), pakai BuangSuara().%s", ""); }
        *outResult = makeNumber(id);
        return 1;
    }

    if (strcmp(canon, "BuatMelodi") == 0 || strcmp(canon, "Melodi") == 0) {
        /* BuatMelodi("C4:200 E4 G4+C5:500 R:100", [volume, bentuk]) -> id suara
           Melodi(...)  -> langsung dimainkan, hasil = nomor suara (untuk Hentikan)
           Nada: A-G + (#|b) + oktaf, atau angka Hz. R = jeda. ":ms" = durasi (berlaku sampai diganti).
           "+" = beberapa nada sekaligus (akor). */
        if (argc < 1 || args[0].type != 1 || !args[0].str) { errAt("Melodi butuh teks nada, contoh Melodi(\"C4:200 E4 G4\").%s", ""); *outResult = makeNumber(0); return 1; }
        int play = (canon[0] == 'M');
        if (play && !ensureAudio()) { *outResult = makeNumber(0); return 1; }
        double vol = ((argc >= 2 && args[1].type == 0) ? args[1].num : 70); if (vol < 0) vol = 0; if (vol > 100) vol = 100;
        int shape = (argc >= 3) ? shapeFromArg(args[2]) : 0;
        Sound sd = { NULL, 0 }; const char* why = "";
        if (!renderMelody(args[0].str, vol / 100.0, shape, &sd, &why)) { errAt("Melodi: %s", why); *outResult = makeNumber(0); return 1; }
        if (play) {
            Voice v; memset(&v, 0, sizeof(v));
            v.kind = 3; v.own = sd.data; v.ownFrames = sd.frames; v.vol = 1.0f;
            int id = startVoice(&v);
            *outResult = makeNumber(id);
        } else {
            int id = addSound(sd);
            if (!id) { free(sd.data); errAt("terlalu banyak suara dimuat (maks 128), pakai BuangSuara().%s", ""); }
            *outResult = makeNumber(id);
        }
        return 1;
    }

    if (strcmp(canon, "SimpanSuara") == 0) {
        /* SimpanSuara(idSuara, "hasil.wav") -- simpan ke file WAV 16-bit stereo 44.1 kHz */
        int id = (argc >= 1) ? validSound(args[0]) : 0;
        if (!id || argc < 2 || args[1].type != 1 || !args[1].str) { errAt("SimpanSuara(idSuara, \"file.wav\") -- id suara tidak valid atau nama file bukan teks.%s", ""); *outResult = makeNumber(0); return 1; }
        int ok = saveWav(args[1].str, &g_sounds[id - 1]);
        if (!ok) errAt("gagal menulis file '%s'", args[1].str);
        *outResult = makeNumber(ok);
        return 1;
    }

    /* ---------- ikat tombol (v26.8) ---------- */

    if (strcmp(canon, "IkatTombol") == 0 || strcmp(canon, "IkatMouse") == 0) {
        /* IkatTombol("SPASI", fungsi [, mode, data])  -- mode: "TEKAN" (sekali, default), "TAHAN" (tiap frame), "LEPAS"
           IkatTombol(["A","B","CTRL+S"], fungsi) -- banyak tombol sekaligus; "APA_SAJA" = tombol apa pun (fungsi diberi kode tombol)
           IkatMouse("KIRI", fungsi [, mode, data])
           fungsi = nama fungsi / fungsi anonim; dipanggil otomatis di dalam LayarJalan(). Kalau `data` diberikan, dikirim sebagai argumen.
           Hasil = nomor ikatan (untuk LepasIkat). */
        int isMouse = (canon[4] == 'M');
        if (!sdlLoadOk) { errAt("belum ada window terbuka. Panggil BukaLayar(lebar, tinggi, judul) dulu.%s", ""); *outResult = makeNumber(0); return 1; }
        if (argc < 2 || args[1].type != 5 || (args[0].type != 1 && !(args[0].type == 2 && !isMouse))) {
            errAt(isMouse ? "IkatMouse(\"KIRI\", fungsi [, mode, data]) -- argumen salah.%s" : "IkatTombol(\"SPASI\" atau [\"A\",\"B\"], fungsi [, mode, data]) -- argumen salah.%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int mode = (argc >= 3) ? modeFromArg(args[2]) : 0;
        const Value* data = (argc >= 4) ? &args[3] : NULL;
        int first = 0;
        if (isMouse) {
            int bt = resolveMouseButton(args[0]);
            if (bt <= 0) { errAt("IkatMouse: nama tombol mouse tidak dikenal (KIRI, TENGAH, KANAN).%s", ""); *outResult = makeNumber(0); return 1; }
            first = bindOne(0, 0, bt, mode, args[1], data);
        } else {
            int nkeys = (args[0].type == 2) ? args[0].arrLen : 1;
            for (int k = 0; k < nkeys; k++) {
                Value kv = (args[0].type == 2) ? args[0].arr[k] : args[0];
                if (kv.type != 1 || !kv.str) { errAt("IkatTombol: nama tombol harus teks.%s", ""); continue; }
                int mods = 0, sc = parseKeySpec(kv.str, &mods);
                if (sc == 0) { fprintf(stderr, "*** GRAFIS: IkatTombol: nama tombol '%s' tidak dikenal ***\n", kv.str); continue; }
                int id = bindOne(sc, mods, 0, (sc == -1) ? 0 : mode, args[1], data);
                if (!id) { errAt("terlalu banyak ikatan tombol (maks 128), pakai LepasIkat().%s", ""); break; }
                if (!first) first = id;
            }
        }
        *outResult = makeNumber(first);
        return 1;
    }

    if (strcmp(canon, "LepasIkat") == 0) {
        /* LepasIkat(nomor) = satu ikatan; LepasIkat() = semua */
        if (argc >= 1 && args[0].type == 0) {
            int id = (int)args[0].num;
            if (id >= 1 && id <= MAX_BIND && g_bind[id - 1].active) { unbind(id - 1); *outResult = makeNumber(1); }
            else *outResult = makeNumber(0);
        } else { unbindAll(); *outResult = makeNumber(1); }
        return 1;
    }

    /* ---------- gamepad/joystick (v27.5) ---------- */

    if (strcmp(canon, "GamepadJumlah") == 0) {
        /* GamepadJumlah() -> jumlah controller yang terpasang & dikenal
           SDL (joystick generik tanpa mapping tidak dihitung). */
        if (!ensureGamepad()) { *outResult = makeNumber(0); return 1; }
        int n = p_SDL_NumJoysticks();
        int count = 0;
        for (int i = 0; i < n && i < MAX_GAMEPAD; i++) if (p_SDL_IsGameController(i)) count++;
        *outResult = makeNumber(count);
        return 1;
    }

    if (strcmp(canon, "GamepadTersambung") == 0) {
        /* GamepadTersambung(idx 0-based) -> Benar/Salah */
        NEED_NUMS(1);
        int idx = (int)args[0].num;
        if (!ensureGamepad()) { *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(openGamepad(idx) != NULL ? 1 : 0);
        return 1;
    }

    if (strcmp(canon, "GamepadNama") == 0) {
        /* GamepadNama(idx) -> teks nama controller, "" kalau tidak ada */
        NEED_NUMS(1);
        int idx = (int)args[0].num;
        if (!ensureGamepad()) { *outResult = makeString(""); return 1; }
        SDL_GameController_* gc = openGamepad(idx);
        if (!gc) { *outResult = makeString(""); return 1; }
        const char* n = p_SDL_GameControllerName(gc);
        *outResult = makeString(n ? n : "");
        return 1;
    }

    if (strcmp(canon, "GamepadTombol") == 0) {
        /* GamepadTombol(idx, "A"/"B"/"X"/"Y"/"ATAS"/"BAWAH"/"KIRI"/"KANAN"/
           "L1"/"R1"/"STICK_KIRI"/"STICK_KANAN"/"MULAI"/"PILIH") -> Benar/Salah.
           Nama tombol tidak dikenal -> pesan error jelas + Salah (bukan
           diam-diam selalu Salah, supaya typo nama tombol ketahuan). */
        if (argc < 2 || args[0].type != 0 || args[1].type != 1 || !args[1].str) {
            errAt("GamepadTombol butuh (indeks, namaTombol), contoh GamepadTombol(0, \"A\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int idx = (int)args[0].num;
        int btn = gamepadButtonFromName(args[1].str);
        if (btn < 0) {
            errAt("GamepadTombol: nama tombol '%s' tidak dikenal (A/B/X/Y/ATAS/BAWAH/KIRI/KANAN/L1/R1/STICK_KIRI/STICK_KANAN/MULAI/PILIH).", args[1].str);
            *outResult = makeNumber(0); return 1;
        }
        if (!ensureGamepad()) { *outResult = makeNumber(0); return 1; }
        SDL_GameController_* gc = openGamepad(idx);
        *outResult = makeNumber(gc ? p_SDL_GameControllerGetButton(gc, btn) : 0);
        return 1;
    }

    if (strcmp(canon, "GamepadAnalog") == 0) {
        /* GamepadAnalog(idx, "KIRI_X"/"KIRI_Y"/"KANAN_X"/"KANAN_Y"/"LT"/"RT")
           -> angka -1..1 untuk stick, 0..1 untuk trigger (LT/RT). */
        if (argc < 2 || args[0].type != 0 || args[1].type != 1 || !args[1].str) {
            errAt("GamepadAnalog butuh (indeks, namaSumbu), contoh GamepadAnalog(0, \"KIRI_X\").%s", "");
            *outResult = makeNumber(0); return 1;
        }
        int idx = (int)args[0].num;
        int axis = gamepadAxisFromName(args[1].str);
        if (axis < 0) {
            errAt("GamepadAnalog: nama sumbu '%s' tidak dikenal (KIRI_X/KIRI_Y/KANAN_X/KANAN_Y/LT/RT).", args[1].str);
            *outResult = makeNumber(0); return 1;
        }
        if (!ensureGamepad()) { *outResult = makeNumber(0); return 1; }
        SDL_GameController_* gc = openGamepad(idx);
        if (!gc) { *outResult = makeNumber(0); return 1; }
        short raw = p_SDL_GameControllerGetAxis(gc, axis);
        double v;
        if (axis == 4 || axis == 5) v = raw / 32767.0;         /* trigger: 0..1 */
        else v = raw / (raw < 0 ? 32768.0 : 32767.0);          /* stick: -1..1 */
        if (v > 1) v = 1; if (v < -1) v = -1;
        *outResult = makeNumber(v);
        return 1;
    }

    if (strcmp(canon, "GamepadGetar") == 0) {
        /* GamepadGetar(idx, kuat 0-100, durasiMs) -> Benar kalau didukung.
           Rumble bukan bagian wajib hardware/driver; kembalikan Salah
           dengan pesan jelas kalau tidak bisa, bukan diam saja. */
        NEED_NUMS(3);
        int idx = (int)args[0].num;
        double kuat = args[1].num; if (kuat < 0) kuat = 0; if (kuat > 100) kuat = 100;
        int durasi = (int)args[2].num; if (durasi < 0) durasi = 0;
        if (!ensureGamepad() || !p_SDL_GameControllerRumble) { *outResult = makeNumber(0); return 1; }
        SDL_GameController_* gc = openGamepad(idx);
        if (!gc) { *outResult = makeNumber(0); return 1; }
        unsigned short level = (unsigned short)(kuat / 100.0 * 0xFFFF);
        int ok = p_SDL_GameControllerRumble(gc, level, level, (unsigned int)durasi) == 0;
        *outResult = makeNumber(ok ? 1 : 0);
        return 1;
    }

    return 0;
}
