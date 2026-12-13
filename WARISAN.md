# Pewarisan Objek (v27.5)

`Objek` sekarang bisa mewarisi field dan Metode dari `Objek` lain lewat
`Dari`, dan memanggil versi induk dari dalam sebuah override lewat `Induk`.

```
Objek Entitas {
    nama
    hp

    Metode Serang(target) {
        Cetak(Ini.nama + " menyerang " + target.nama);
    }

    Metode Sapa() {
        Cetak("Halo, aku " + Ini.nama);
    }
}

Objek Musuh Dari Entitas {
    serangan

    Metode Serang(target) {
        Induk.Serang(target);          // jalankan versi Entitas dulu
        target.hp = target.hp - Ini.serangan;
        Cetak(target.nama + " sekarang hp=" + target.hp);
    }
}

Var e = Buat(Entitas, "Petarung", 100);
Var m = Buat(Musuh, "Goblin", 50, 10);

e.Sapa();          // dari Entitas
m.Sapa();          // diwarisi, tidak perlu didefinisikan ulang di Musuh
m.Serang(e);        // override Musuh, yang memanggil Induk.Serang di dalamnya
```

## Aturan

- **Field**: field induk muncul duluan, lalu field milik struct anak
  sendiri, dalam urutan itu. `Buat(Musuh, ...)` mengisi field secara
  positional sesuai urutan hasil ini (field warisan dulu, baru field
  baru punya anak).
- **Metode**: anak otomatis punya semua Metode induknya. Kalau anak
  mendefinisikan ulang nama Metode yang sama, versi anak yang dipakai
  (override) -- tapi versi induk tetap bisa dipanggil lewat
  `Induk.NamaMetode(argumen...)` dari dalam Metode manapun milik anak.
- **`Induk`** hanya valid di dalam badan sebuah `Metode` (butuh `Ini`).
  Dia selalu memanggil implementasi milik **induk langsung** dari
  struct `Ini`, bukan implementasi Metode yang sedang berjalan saat
  itu -- jadi aman dipakai di override tanpa membuat rekursi tak
  berujung.
- Pewarisan berantai (`C Dari B`, `B Dari A`) didukung; field dan
  Metode mengalir turun sepanjang rantai.
- Siklus pewarisan (`A Dari B`, `B Dari A`) dan induk yang tidak
  dikenal (`Objek X Dari TidakAda`) dideteksi saat program dimuat dan
  menghentikan program dengan pesan error yang jelas, bukan crash
  atau loop tak berujung.
- Urutan definisi `Objek` di source **tidak masalah** -- anak boleh
  ditulis sebelum induknya di file yang sama.

## Catatan implementasi (untuk yang mau baca/ubah interpreter)

Field dan Metode di-"flatten" sekali saat program dimuat
(`preScanStructs` di `interpreter.c`), bukan di-lookup lewat rantai
dinamis saat runtime. Jadi akses field/Metode tetap secepat sebelum
ada pewarisan (lookup linear langsung ke `StructDef` struct itu
sendiri, tidak perlu naik ke induk satu-satu tiap kali dipanggil).
`Induk.Metode(...)` adalah satu-satunya jalur yang tetap perlu
menelusuri rantai induk (lewat `findOwnMethodFuncIndex` di
`value.c`), karena itu memang maknanya: "versi SEBELUM di-override".
