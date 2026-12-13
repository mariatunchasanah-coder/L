#ifndef BAHASAKU_GRAFIS3D_H
#define BAHASAKU_GRAFIS3D_H

#include "value.h"

/* ===== grafis3d.h =====
   Modul grafis 3D dasar untuk bahasaku (v27).

   Cara kerja: rasterizer SOFTWARE murni (CPU), tanpa OpenGL/Vulkan.
   Segitiga digambar ke framebuffer ARGB milik modul ini dengan
   z-buffer, lalu framebuffer itu dikirim ke layar lewat SATU fungsi
   kecil di graphics.c (graphicsBlitARGB). Jadi:
   - tidak ada dependensi baru (tetap cuma dlopen SDL2 seperti biasa);
   - hasil 3D bisa ditumpuk dengan gambar 2D (HUD, teks, dll);
   - tanpa BukaLayar() pun jalan: render offscreen + Simpan3D("x.bmp").

   Fondasi yang dipakai ulang (algoritma/format terbuka, bukan salinan
   kode -- ditulis ulang dalam C untuk bahasaku):
   - rasterisasi segitiga dengan edge function / koordinat barycentric
     dan z-buffer, urutan materi seperti di tutorial "tinyrenderer"
     (Dmitry Sokolov) dan seri 3D "olcPixelGameEngine" (javidx9);
   - proyeksi perspektif + kamera lookAt (grafika komputer standar);
   - pemotongan segitiga terhadap bidang dekat (Sutherland-Hodgman);
   - pemotongan garis ke layar (Liang-Barsky);
   - format model Wavefront OBJ (spesifikasi terbuka).

   Koordinat dunia: tangan kanan, sumbu Y ke ATAS. Kamera default
   melihat ke arah -Z. Sudut dalam DERAJAT. Sisi depan segitiga =
   urutan titik berlawanan arah jarum jam (konvensi OBJ). */

int tryGrafis3DBuiltin(const char* name, Value* args, int argc, Value* outResult);

/* Dipanggil dari graphicsShutdownIfNeeded() / akhir program. */
void grafis3DShutdown(void);

#endif
