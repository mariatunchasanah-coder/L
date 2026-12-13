#ifndef BAHASAKU_FISIKA_H
#define BAHASAKU_FISIKA_H

#include "value.h"

/* ===== fisika.h =====
   Modul fisika 2D + deteksi tabrakan untuk bahasaku.

   Beda dengan graphics.c, modul ini TIDAK bergantung sama sekali pada
   SDL2 atau window -- murni matematika (array statis + trig dari
   <math.h>). Konsekuensinya:
   - Fungsi TabrakKotak/TabrakLingkaran/dll dan sistem Tubuh bisa
     dipakai TANPA BukaLayar() sama sekali, misalnya buat simulasi,
     tes otomatis, atau game berbasis teks.
   - Untuk menggambar, kombinasikan sendiri di skrip .nv: ambil posisi
     lewat TubuhPosisi(id) lalu gambar pakai Kotak()/Lingkaran() dari
     modul grafis seperti biasa. Modul fisika tidak pernah memanggil
     fungsi grafis apa pun.

   Model fisika yang dipakai sengaja sederhana (cocok buat game 2D
   kasual, bukan simulasi akurat): integrasi Euler semi-implisit,
   semua tubuh dinamis dianggap bermassa sama (tidak ada AturMassa),
   resolusi tabrakan pakai vektor translasi minimum (MTV) + pantulan
   berbasis restitusi. Ini cukup buat platformer, breakout, bola
   memantul, dsb -- bukan buat fisika presisi seperti Box2D. */

int tryFisikaBuiltin(const char* name, Value* args, int argc, Value* outResult);

#endif
