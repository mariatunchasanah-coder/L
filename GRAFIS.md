# Modul Grafis bahasaku (v26.7)

Sejak v26.7 semua fungsi punya **nama pendek** (kolom kiri). Nama lama `GrafisXxx`
(kolom kanan) tetap jalan, jadi program lama tidak perlu diubah. Kalau kamu bikin
fungsi sendiri dengan nama yang sama (mis. `Fungsi Kotak(...)`), fungsimu yang dipakai.

Warna `r, g, b` = 0-255 (di luar rentang otomatis dipotong). `isi` opsional:
`Benar` = terisi (default), `Salah` = hanya garis tepi. Argumen kurang / bukan angka
-> pesan `*** GRAFIS: ... ***` dan hasil 0.

## Layar & frame
| Nama baru | Nama lama | Keterangan |
|---|---|---|
| `BukaLayar(lebar, tinggi [, judul])` | GrafisBuka | buka window; 1 = sukses |
| `TutupLayar()` | GrafisTutup | |
| `LayarJalan()` | GrafisJalan | proses event; 0 kalau window ditutup |
| `Latar(r,g,b)` | GrafisBersihkan | isi seluruh layar |
| `Tampil()` | GrafisTampilkan | tampilkan frame |
| `Jeda(ms)` | GrafisTunda | mis. 16 = ~60 fps |
| `LebarLayar()` / `TinggiLayar()` | GrafisLebar / GrafisTinggi | |
| `Milidetik()` | GrafisWaktu | waktu dalam ms, untuk animasi |
| `JudulLayar(teks)` | GrafisJudul | ganti judul window |
| `SimpanLayar("file.bmp")` | GrafisSimpan | screenshot, sebelum `Tampil()` |
| `Alpha(0..255)` | GrafisAlpha | transparansi gambar berikutnya |

## Gambar
| Nama baru | Nama lama |
|---|---|
| `Titik(x,y, r,g,b)` | GrafisTitik |
| `Garis(x1,y1,x2,y2, r,g,b)` | GrafisGaris |
| `GarisTebal(x1,y1,x2,y2, tebal, r,g,b)` | GrafisGarisTebal |
| `Kotak(x,y,w,h, r,g,b [,isi])` | GrafisKotak |
| `KotakBulat(x,y,w,h, radius, r,g,b [,isi])` | GrafisKotakBulat |
| `Lingkaran(cx,cy,radius, r,g,b [,isi])` | GrafisLingkaran |
| `Elips(cx,cy,rx,ry, r,g,b [,isi])` | GrafisElips |
| `Segitiga(x1,y1,x2,y2,x3,y3, r,g,b [,isi])` | GrafisSegitiga |

## Teks (font bitmap 5x7 bawaan)
| Nama baru | Nama lama | Keterangan |
|---|---|---|
| `Teks(x,y, teks, r,g,b [,skala])` | GrafisTeks | teks boleh angka; skala 2-3 nyaman dibaca |
| `LebarTeks(teks [,skala])` | GrafisLebarTeks | untuk rata tengah/kanan |

## Input
| Nama baru | Nama lama | Keterangan |
|---|---|---|
| `MouseX()` / `MouseY()` | GrafisMouseX/Y | posisi mouse |
| `MouseKlik("KIRI")` | GrafisMouseKlik | true sekali saat diklik |
| `MouseTahan("KIRI")` | GrafisMouseTahan | true selama ditahan |
| `MouseRoda()` | GrafisMouseRoda | putaran roda (+ atas, - bawah) |
| `Tahan("KIRI")` | GrafisTombolDitekan | true selama tombol ditahan |
| `Tekan("SPASI")` | GrafisTombolTekan | true sekali saat baru ditekan |

Nama tombol: `KIRI KANAN ATAS BAWAH SPASI ENTER ESC TAB HAPUS SHIFT CTRL ALT`,
atau nama SDL seperti `"A"`, `"1"`, `"F5"`.

Catatan: di dalam teks `"... { }"`, hindari tanda kutip ber-escape (`\"`). Simpan
hasilnya ke variabel dulu, baru dipakai di teks.

## Contoh
```
BukaLayar(400, 300, "Game");
Selama (LayarJalan()) {
    Latar(20, 20, 40);
    Kotak(50, 50, 100, 60, 255, 0, 0);
    Teks(10, 10, "Halo!", 255, 255, 255, 2);
    Jika (Tekan("ESC")) { TutupLayar(); }
    Tampil();
    Jeda(16);
}
```

## Gambar & sprite (v26.7)
`.bmp` langsung jalan; PNG/JPG butuh `libsdl2-image-2.0-0` (kalau tidak ada, muncul pesan jelas).
Gambar mengikuti `Alpha()`. Ukuran `w`/`h` negatif = dicermin.

| Fungsi | Keterangan |
|---|---|
| `MuatGambar("f.bmp" [, r,g,b])` | hasil = id (0 = gagal); r,g,b opsional = warna transparan |
| `Gambar(id, x, y [, w, h])` | gambar utuh / diskalakan |
| `GambarBagian(id, sx,sy,sw,sh, x,y [, w,h])` | potong sebagian (sprite sheet) |
| `GambarFrame(id, nomor, lebarFrame, tinggiFrame, x, y [, skala])` | frame ke-`nomor` (mulai 0); skala negatif = cermin |
| `GambarPutar(id, x, y, sudut [, skala, balikH, balikV])` | putar (derajat, searah jarum jam) |
| `LebarGambar(id)` / `TinggiGambar(id)` | ukuran asli |
| `BuangGambar(id)` | bebaskan (maks 256 gambar sekaligus) |
| `GambarMode("PIKSEL"/"HALUS")` | filter untuk gambar yang dimuat sesudahnya |

## Poligon & gradien (v26.7)
| Fungsi | Keterangan |
|---|---|
| `Poligon(titik, r,g,b [,isi])` | `[x1,y1,x2,y2,...]` atau `[[x1,y1],...]`; cekung boleh (even-odd) |
| `GradienV(x,y,w,h, r1,g1,b1, r2,g2,b2)` | atas -> bawah |
| `GradienH(x,y,w,h, r1,g1,b1, r2,g2,b2)` | kiri -> kanan |
| `GradienBulat(cx,cy,radius, r1,g1,b1, r2,g2,b2)` | pusat = warna 1, tepi = warna 2 |

## Suara (v26.7)
Mixer sendiri (44.1 kHz, 32 suara bersamaan), tanpa SDL_mixer. Tidak butuh window.

| Fungsi | Keterangan |
|---|---|
| `Nada(frekuensi, durasiMs [, volume, bentuk])` | bentuk: `SINUS KOTAK GERGAJI SEGITIGA NOISE`; hasil = nomor suara |
| `MuatSuara("f.wav")` | WAV PCM 8/16/24/32-bit atau float; hasil = id |
| `Mainkan(id [, volume, ulang])` | hasil = nomor suara |
| `Hentikan([nomor])` | tanpa argumen = semua |
| `BuangSuara(id)` / `VolumeSuara(0-100)` / `SuaraMain()` | |

Menunggu suara selesai: `Selama (SuaraMain() > 0) { Jeda(10); }`

## Font TTF (v26.8)
Pembaca font `.ttf` buatan sendiri (tanpa SDL_ttf/FreeType), anti-alias, mendukung Unicode (huruf
beraksen: `Ü ï é`), dan `\n` untuk banyak baris. Belum: font `.otf` berbasis CFF, kerning.

| Fungsi | Keterangan |
|---|---|
| `MuatFont("file.ttf")` | id font (0 = gagal, alasannya dicetak). Tidak butuh window. Maks 16 |
| `TeksFont(id, ukuran, x, y, teks, r,g,b)` | x,y = pojok kiri-atas; ukuran 4..300 px; ikut `Alpha()` |
| `LebarTeksFont(id, ukuran, teks)` | lebar piksel (untuk rata tengah/kanan) |
| `TinggiTeksFont(id, ukuran)` | tinggi satu baris |
| `BuangFont(id)` | |

## Bentuk dari koordinat (v26.8)
Titik boleh `[x1,y1,x2,y2,...]` atau `[[x1,y1],[x2,y2],...]`. Fungsi pembuat titik mengembalikan larik
(tidak butuh window), jadi bisa langsung dipakai `Poligon`, `BuatBentuk`, dsb.

| Fungsi | Keterangan |
|---|---|
| `BuatBentuk(titik)` | simpan bentuk, hasil = id (titik relatif ke (0,0)). Maks 64 |
| `GambarBentuk(id, x,y, r,g,b [, isi, skala, sudut])` | gambar digeser ke x,y, diskalakan, diputar (derajat) |
| `BuangBentuk(id)` | |
| `PoligonBeraturan(sisi, radius [, sudutAwal])` | segi-n beraturan |
| `Bintang(ujung, rLuar, rDalam [, sudutAwal])` | bintang |
| `Bezier(x0,y0,x1,y1,x2,y2,x3,y3 [, langkah])` | kurva Bezier kubik |
| `Kurva(titik [, langkah, tertutup])` | kurva mulus yang MELEWATI semua titik (Catmull-Rom) |
| `TransformTitik(titik, dx, dy [, skala, sudut])` | skala, putar, geser -> larik baru |
| `Polilinear(titik, r,g,b [, tertutup, tebal])` | garis sambung (kurva terbuka) |

```
Var hati = BuatBentuk(Kurva([[0,-10],[20,-30],[40,-10],[0,30],[-40,-10],[-20,-30]], 10, Benar));
GambarBentuk(hati, 100, 100, 255, 60, 100);
Poligon(TransformTitik(Bintang(5, 40, 16), 300, 100, 1, 15), 255, 220, 0);
```

## Suara dari script (v26.8)
| Fungsi | Keterangan |
|---|---|
| `BuatSuara(larikSampel [, laju])` | dari larik angka -1..1 (mono, laju default 44100) -> id; mainkan dengan `Mainkan(id)` |
| `BuatNada(frek, durasiMs [, volume, bentuk])` | nada jadi id (tidak langsung bunyi) |
| `Melodi("C4:200 E4 G4+C5:500 R:100" [, volume, bentuk])` | langsung dimainkan, hasil = nomor suara |
| `BuatMelodi(teks [, volume, bentuk])` | sama, tapi jadi id suara |
| `SimpanSuara(id, "file.wav")` | simpan ke WAV 16-bit |

Notasi melodi: nada `A-G` + `#`/`b` + oktaf (`C4`, `F#3`, `Bb5`), atau angka Hz (`440`); `R` = jeda;
`:ms` = durasi (berlaku terus sampai diganti); `+` = akor (beberapa nada sekaligus). Maks 5 menit.

## Ikat tombol -> aksi apa saja (v26.8)
Ikat tombol ke fungsi (nama fungsi atau fungsi anonim). Fungsi dipanggil otomatis di dalam `LayarJalan()`,
jadi isinya bebas: ubah variabel, mainkan suara, gambar, tutup layar, dll.

| Fungsi | Keterangan |
|---|---|
| `IkatTombol("SPASI", fungsi [, mode, data])` | mode: `"TEKAN"` (sekali per tekan, default), `"TAHAN"` (tiap frame), `"LEPAS"` |
| `IkatTombol(["A","B","KIRI"], fungsi)` | banyak tombol sekaligus |
| `IkatTombol("CTRL+SHIFT+S", fungsi)` | kombinasi dengan CTRL / SHIFT / ALT |
| `IkatTombol("APA_SAJA", fungsi)` | tombol apa pun; fungsi menerima kode tombolnya |
| `IkatMouse("KIRI", fungsi [, mode, data])` | tombol mouse |
| `LepasIkat(nomor)` / `LepasIkat()` | lepas satu / semua |

Kalau `data` diisi, fungsi dipanggil dengan data itu sebagai argumen. Hasil `IkatTombol` = nomor ikatan (maks 128).

```
Var skor = 0;
Fungsi Tembak() { skor = skor + 1; Melodi("A5:60 E5:60"); }
Fungsi Salam(nama) { Cetak("Halo {nama}"); }
IkatTombol("SPASI", Tembak);
IkatTombol(["A","B"], Salam, "TEKAN", "Budi");
IkatTombol("ESC", Fungsi() { TutupLayar(); });
```

## 3D (v27)
Modul grafis 3D dasar: lihat **GRAFIS3D.md** (Kubus3D, Bola3D, MuatOBJ, Objek3D, Kamera3D, dst). Demo: `tes_3d_demo.nv`.
