# Gamepad / Joystick (v27.5)

Builtin untuk controller (Xbox/PlayStation/generik yang dikenal SDL2),
lewat `SDL_GameController` API. Tidak butuh `BukaLayar()` lebih dulu --
pemanggilan builtin Gamepad* pertama kali otomatis menyiapkan subsystem-nya
sendiri (sama seperti `Nada`/`MuatSuara` untuk audio).

```
LayarJalan() {
    Jika GamepadTombol(0, "A") {
        Cetak("Lompat!");
    }
    Var gerakX = GamepadAnalog(0, "KIRI_X");   // -1..1
    pemain.x = pemain.x + gerakX * 5;
}
```

## Fungsi

| Fungsi | Keterangan |
|---|---|
| `GamepadJumlah()` | jumlah controller terpasang & dikenal SDL (joystick generik tanpa mapping tidak dihitung) |
| `GamepadTersambung(idx)` | Benar/Salah -- controller ke-`idx` (0-based) ada dan bisa dibuka |
| `GamepadNama(idx)` | nama controller sebagai teks, `""` kalau tidak ada |
| `GamepadTombol(idx, nama)` | Benar/Salah -- status tombol saat ini |
| `GamepadAnalog(idx, nama)` | angka: stick -1..1, trigger (LT/RT) 0..1 |
| `GamepadGetar(idx, kuat, durasiMs)` | rumble; `kuat` 0..100. Salah kalau tidak didukung device/driver |

Maks 4 controller (`idx` 0..3).

## Nama tombol (`GamepadTombol`)

`A`, `B`, `X`, `Y`, `ATAS`, `BAWAH`, `KIRI`, `KANAN`, `L1` (alias `LB`),
`R1` (alias `RB`), `STICK_KIRI`, `STICK_KANAN`, `MULAI` (alias `START`),
`PILIH` (alias `BACK`), `GUIDE`.

## Nama sumbu (`GamepadAnalog`)

`KIRI_X`, `KIRI_Y`, `KANAN_X`, `KANAN_Y`, `LT`, `RT`.

## Catatan

- Nama tombol/sumbu yang salah ketik memunculkan pesan error yang
  menyebut daftar nama valid, bukan diam-diam selalu mengembalikan
  `Salah`/`0` -- supaya typo cepat ketahuan.
- Kalau SDL2 di sistem sangat lama dan tidak punya simbol
  `SDL_GameController*`, builtin Gamepad* memberi pesan sekali lalu
  selalu mengembalikan "tidak ada controller" -- modul grafis/audio
  lain tetap jalan normal, tidak ikut gagal.
- `GamepadGetar` butuh `SDL_GameControllerRumble` yang didukung
  driver/hardware-nya; kalau tidak, hasilnya `Salah` tanpa error
  (rumble memang fitur opsional di banyak controller & OS).
