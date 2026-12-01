# Battle Weapon PS1

Game lane-defense bergaya Battle Cats (tema senjata/robot militer, bukan hewan)
untuk PlayStation 1, dibuat dengan PSn00bSDK.

**Kreator:** hidraneseiei21

## Konsep
Unit berjalan otomatis satu arah di sebuah lajur menuju base lawan. Pemain
tidak mengendalikan gerak unit secara langsung — cukup pilih dan keluarkan
unit memakai resource (MONEY) yang bertambah otomatis. Unit saling bertarung
otomatis saat berpapasan. Menang kalau base musuh hancur duluan.

## Kontrol
- **D-Pad Kiri/Kanan**: pilih tipe unit di strip bawah layar
- **X**: keluarkan unit yang dipilih (kalau uang cukup dan tidak cooldown)
- **START** (saat game over): main lagi

## Tipe unit (v1)
| Unit    | Biaya | HP  | Damage | Jangkauan | Catatan |
|---------|-------|-----|--------|-----------|---------|
| GRUNT   | 15    | 30  | 5      | dekat     | murah, cooldown singkat |
| TANK    | 40    | 150 | 10     | dekat     | HP besar, cooldown lama |
| SNIPER  | 30    | 20  | 18     | jauh      | damage besar, HP rapuh |
| BRAWLER | 25    | 60  | 14     | dekat     | seimbang |

## Status pengembangan
Ini masih versi awal (v1): satu lajur, 4 tipe unit, AI musuh spawn acak
sederhana. Build sudah dipastikan kompil bersih dan mekanik pertempuran sudah
diuji lewat simulasi terpisah (lihat catatan commit), tapi **belum pernah
dijalankan di emulator/hardware PS1 sungguhan** — kalau ada error build,
kirim log CI-nya.

## Build
Lihat `.github/workflows/build.yml` untuk build otomatis via GitHub Actions,
atau build lokal dengan PSn00bSDK + CMake + Ninja.
