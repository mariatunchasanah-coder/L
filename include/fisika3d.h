#ifndef BAHASAKU_FISIKA3D_H
#define BAHASAKU_FISIKA3D_H

#include "value.h"

/* ===== fisika3d.h =====
   Pembungkus builtin bahasaku di atas mesin rigid-body 3D murni
   (phys3d.h/phys3d.c). Mengikuti gaya fisika.c (fisika 2D): satu dunia
   GLOBAL (bukan multi-dunia dengan id), fungsi dengan awalan Tubuh3D*,
   id skrip = index+1 (0 = gagal), tidak butuh BukaLayar().

   Dipakai BERSAMA grafis3d.c (bukan menggantikannya): fisika3d.c cuma
   mengurus simulasi (posisi, kecepatan, tabrakan, dsb). Untuk
   menggambar, ambil posisi/rotasi lewat Tubuh3DPosisi/Tubuh3DRotasi
   lalu gambar sendiri di skrip .nv pakai Objek3D() dari grafis3d.c --
   persis pola yang sudah dipakai fisika.c (2D) dengan Kotak()/Lingkaran().
   Modul ini tidak pernah memanggil fungsi grafis apa pun. */

int tryFisika3DBuiltin(const char* name, Value* args, int argc, Value* outResult);

/* Dipanggil dari graphicsShutdownIfNeeded() / akhir program, untuk
   membebaskan PhysWorld global kalau pernah dibuat. */
void fisika3DShutdown(void);

#endif
