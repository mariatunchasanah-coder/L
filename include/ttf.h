#ifndef BAHASAKU_TTF_H
#define BAHASAKU_TTF_H

/* ===== ttf.h =====
   Pembaca & rasterizer font TrueType (.ttf) buatan sendiri -- tanpa
   FreeType / SDL_ttf, sejalan dengan filosofi graphics.c (tidak ada
   dependensi tambahan). Mendukung: tabel glyf (glyph sederhana & majemuk),
   cmap format 4 & 12 (Unicode), hmtx/hhea. Anti-alias lewat supersampling
   vertikal 4x + cakupan horizontal eksak. Belum didukung: font CFF (.otf
   berlogo "OTTO"), kerning, hinting, font variabel (dipakai instance bawaan). */

typedef struct TTFont TTFont;

/* Buka font. Gagal -> NULL dan *err diisi pesan singkat (string statis). */
TTFont* ttfOpen(const char* path, const char** err);
void    ttfClose(TTFont* f);

/* Render teks UTF-8 (boleh berisi '\n') pada ukuran px (tinggi em, dalam
   piksel) menjadi bitmap cakupan 8-bit (w*h byte, malloc; bebaskan dengan
   free). Mengembalikan NULL kalau teks kosong / terlalu besar. */
unsigned char* ttfRenderText(TTFont* f, const char* utf8, double px, int* w, int* h);

/* Ukuran tanpa merender. */
int ttfTextWidth(TTFont* f, const char* utf8, double px);
int ttfLineHeight(TTFont* f, double px);

#endif
