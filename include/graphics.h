#ifndef BAHASAKU_GRAPHICS_H
#define BAHASAKU_GRAPHICS_H

#include "value.h"

/* ===== graphics.h =====
   Modul grafis 2D untuk bahasaku, berbasis SDL2.

   PENTING SOAL CARA KERJANYA: modul ini TIDAK di-link ke libSDL2 saat
   compile (tidak ada -lSDL2, tidak ada #include <SDL2/SDL.h>). Semua
   fungsi SDL2 yang dipakai di-load secara dinamis lewat dlopen()/
   dlsym() saat runtime, pertama kali GrafisBuka() dipanggil. Ini
   sengaja, karena environment build banyak orang hanya punya paket
   RUNTIME libsdl2-2.0-0 terpasang (sangat umum, sudah ada di
   kebanyakan distro Linux desktop & banyak container), bukan paket
   DEV libsdl2-dev (header .h + file .so untuk linking) yang jauh
   lebih jarang terpasang dan sering butuh akses internet/package
   manager untuk dipasang.

   Konsekuensinya:
   - myrun tetap bisa di-compile di mesin mana pun tanpa SDL2 dev
     package sama sekali; graphics.c hanya butuh <dlfcn.h> (bagian
     dari libc, selalu ada di Linux).
   - Struct SDL2 yang dipakai di sini (SDL_Event, SDL_Rect, dll)
     ditulis ulang manual sesuai layout ABI publik SDL2 (stabil sejak
     SDL 2.0, didokumentasikan resmi) -- BUKAN disalin dari header asli.
   - Kalau libSDL2 tidak ditemukan di sistem saat runtime, builtin
     Grafis* akan memberi pesan error yang jelas ("libSDL2 tidak
     ditemukan, pasang paket libsdl2-2.0-0 atau setara") alih-alih
     crash tak jelas.

   Semua builtin grafis (GrafisBuka, GrafisKotak, dst) didaftarkan di
   builtin.c lewat callFunctionOrBuiltin(), sama seperti builtin lain
   -- graphics.c hanya menyediakan implementasinya. */

/* Dipanggil dari callFunctionOrBuiltin() di builtin.c untuk mencoba
   menangani nama builtin bertema grafis. Mengembalikan 1 kalau nama
   tersebut adalah builtin grafis (hasil ditulis ke *outResult),
   atau 0 kalau bukan (builtin.c lalu lanjut mengecek nama lain). */
int tryGraphicsBuiltin(const char* name, Value* args, int argc, Value* outResult);

/* Dipanggil sekali di akhir program (main.c) untuk menutup window
   SDL2 kalau masih terbuka dan belum ditutup lewat GrafisTutup(). */
void graphicsShutdownIfNeeded(void);

/* v27: dipakai grafis3d.c. graphicsWindowSize: 1 kalau window terbuka
   (ukuran diisi ke *w,*h). graphicsBlitARGB: tampilkan framebuffer
   ARGB8888 w*h penuh-layar (alpha dihormati); 0 kalau tak ada window. */
int graphicsWindowSize(int* w, int* h);
int graphicsBlitARGB(const unsigned int* px, int w, int h);

#endif
