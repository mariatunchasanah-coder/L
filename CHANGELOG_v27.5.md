# Changelog v27 -> v27.5

## Baru: pewarisan Objek (`Dari` / `Induk`)

- `Objek Anak Dari Induk { ... }` -- anak mewarisi semua field dan
  Metode induknya; mendefinisikan ulang nama Metode yang sama berarti
  override, tapi versi induk tetap bisa dipanggil dari dalam override
  lewat `Induk.NamaMetode(argumen...)`.
- Field dan Metode di-flatten sekali saat program dimuat
  (`preScanStructs`), jadi lookup tetap O(1)/linear seperti sebelum
  ada pewarisan -- tidak ada chain lookup dinamis saat runtime.
- Pewarisan berantai (`C Dari B Dari A`) didukung; urutan definisi
  `Objek` di source tidak masalah (anak boleh ditulis sebelum induk).
- Siklus pewarisan dan induk yang tidak dikenal terdeteksi saat
  program dimuat, dengan pesan error jelas (bukan crash/infinite loop).
- Token baru di lexer: `Dari`, `Induk` -- keduanya sebelumnya bukan
  keyword, jadi tidak ada breaking change untuk program lama.
- Lihat `WARISAN.md` untuk detail dan contoh.

## Baru: Gamepad / Joystick (`Gamepad*`)

- Builtin baru di `graphics.c`: `GamepadJumlah`, `GamepadTersambung`,
  `GamepadNama`, `GamepadTombol`, `GamepadAnalog`, `GamepadGetar`
  (maks 4 controller), lewat SDL_GameController API.
- Simbol SDL2 untuk gamepad di-dlsym TERPISAH dari loader wajib
  (`loadSDLSyms`) dan subsystem-nya diinit malas (lazy) saat builtin
  Gamepad* pertama dipanggil -- kalau SDL2 di sistem sangat lama tidak
  punya simbol ini, hanya fitur gamepad yang dilewati (dengan pesan
  jelas), modul grafis/audio lain tidak ikut terganggu.
- Nama tombol/sumbu yang salah ketik memunculkan error dengan daftar
  nama valid, bukan diam-diam selalu `Salah`.
- Lihat `GAMEPAD.md` untuk daftar lengkap fungsi, nama tombol & sumbu.

## Baru: modul fisika 3D rigid-body (Tubuh3D*)

- Ditambahkan `src/phys3d.c` + `include/phys3d.h`: mesin fisika 3D
  rigid-body murni (C99, hanya libm), versi 2.0.
- Ditambahkan `src/fisika3d.c` + `include/fisika3d.h`: pembungkus
  builtin bahasaku di atas phys3d (fungsi Tubuh3D*), mengikuti pola
  fisika.c (2D) yang sudah ada -- satu dunia global, tidak butuh
  BukaLayar().
- Didaftarkan di `src/builtin.c` (tryFisika3DBuiltin, dicek setelah
  grafis3D) dan `src/main.c` (fisika3DShutdown() dipanggil saat
  program berakhir).
- `Makefile` diperbarui untuk mengcompile kedua file baru.

## Perbaikan di mesin phys3d v2 (dibanding draf v1 yang belum sempat masuk project)

1. Kontak kotak-kotak sekarang pakai Sutherland-Hodgman clipping
   (sebelumnya: kontak satu titik di sudut kalau muka referensi lebih
   kecil dari muka insiden -> papan miring, tumpukan tidak stabil).
2. Warm starting antar substep -> tumpukan kotak diam lebih cepat,
   tidak bergetar.
3. Validasi penuh di phys_body_create (ukuran <= 0, NaN/inf di
   posisi/kecepatan/ukuran, desc NULL) -> return 0 alih-alih crash
   atau meledak jadi NaN.
4. Semua getter/setter/query mengecek w == NULL dan out == NULL.
5. Handle PhysContact disimpan saat kontak dibuat (bukan dibentuk
   ulang saat query) -> tidak ada lagi handle menggantung yang
   terlihat valid.
6. Event "mulai bersentuhan" per step (phys_world_get_event) --
   sebelumnya kontak di substep awal yang hilang di substep
   berikutnya tidak pernah terlihat, jadi suara/damage bisa
   terlewat.
7. Broadphase sweep-and-prune (sumbu X) menggantikan O(n^2).
8. Solver: gesekan dulu, normal terakhir (supaya normal
   diprioritaskan, gesekan pakai batas yang sudah terbaru).
9. Pasangan benda sejenis selalu diurutkan sama agar normal kontak
   tidak berbalik antar substep (memudahkan warm start).
10. Sleeping per island (union-find) -- benda diam otomatis tidur,
    bangun otomatis kalau disentuh benda lain atau penopangnya
    dipindah/dihapus.
11. Interpolasi render: phys_world_get_alpha +
    phys_body_get_render_position/rotation, supaya gerakan tidak
    patah-patah kalau render rate != fixed_dt.
12. Semua input quaternion/posisi/kecepatan dicek isfinite agar NaN
    tidak merambat ke seluruh simulasi.
13. Parameter solver (baumgarte, slop, batas kecepatan, sleep
    threshold) sekarang bisa diatur lewat PhysWorldDesc (0 = pakai
    default lama).
14. Fitur baru: filter tabrakan (category/mask), sensor/trigger,
    raycast dengan mask + ignore, overlap query bola.
15. phys_body_destroy sekarang men-trim count dan membangunkan
    tetangga yang disangga benda yang dihapus.

Semua fungsi lama phys3d dipertahankan dengan signature yang sama,
jadi fisika3d.c tidak perlu diubah sama sekali -- sudah dicek dan
di-build bersih.

## Batasan yang masih ada di phys3d v2

- Belum ada bentuk capsule/convex, hanya sphere/box/plane.
- Kontak masih non-spekulatif, tidak ada CCD -- benda sangat cepat
  dan tipis bisa menembus (pertimbangkan turunkan max_linear_speed
  untuk game tertentu).
- Tidak ada joint (hinge/distance) -- langkah berikutnya yang
  disarankan kalau mau lanjut.
- Wrap generasi handle: setelah 4095 kali pakai ulang slot yang
  sama, handle lama secara teoretis bisa kembali "terlihat valid".

## Verifikasi

- `make CC=gcc` dan `make CC=gcc debug` (dengan -fsanitize=address)
  build bersih tanpa warning dengan -Wall -Wextra.
- Tes cepat papan-jatuh-ke-kubus dari dokumen phys3d v2 lulus:
  papan tetap datar (rotasi ~identitas), y ~= 1.1, dan body tertidur
  setelah diam -- cocok dengan ekspektasi di dokumen, berbeda dari
  bug v1 (papan miring karena kontak cadangan satu titik).
