# Modul Grafis 3D bahasaku (v27)

3D dasar, **tanpa library baru**: rasterizer software (CPU) dengan z-buffer, hasilnya
ditempel ke layar SDL2 yang sama dengan grafis 2D. Jadi HUD/teks 2D bisa ditaruh
di bawah **dan** di atas 3D. Tanpa `BukaLayar` pun jalan (offscreen + `Simpan3D`).

**Dasar yang dipakai ulang** (algoritma & format terbuka, ditulis ulang dalam C,
bukan salin kode): edge function + barycentric + z-buffer ala tutorial *tinyrenderer*
dan seri 3D *olcPixelGameEngine*; kamera lookAt + proyeksi perspektif; pemotongan
bidang dekat (Sutherland-Hodgman); pemotongan garis (Liang-Barsky); format **Wavefront OBJ**.

Dunia: tangan kanan, **Y ke atas**, kamera awal melihat ke -Z. Sudut dalam **derajat**.
Sisi depan segitiga = titik berlawanan arah jarum jam (konvensi OBJ).

## Siklus frame
```
Mulai3D(r,g,b)    // bersihkan frame 3D; tanpa warna = latar transparan (2D di bawah terlihat)
... Objek3D / Garis3D / Titik3D ...
Selesai3D()       // tampilkan ke layar (sebelum Tampil())
```
Urutan lengkap per frame: `LayarJalan()` → `Latar()` → gambar 2D latar → `Mulai3D()` →
gambar 3D → `Selesai3D()` → HUD 2D → `Tampil()`.

## Kamera & cahaya
| Fungsi | Keterangan |
|---|---|
| `Kamera3D(px,py,pz, tx,ty,tz [,fov])` | posisi, titik yang dilihat, sudut pandang vertikal (default 60, 10..150) |
| `Cahaya3D(x,y,z [,ambien])` | arah **menuju sumber cahaya** (mis. 0.5,1,0.8 = dari atas-kanan-depan); ambien 0..1 (default 0.25) |
| `Mode3D("PADAT"/"KAWAT"/"KEDUANYA")` | cara menggambar objek berikutnya |
| `Culling3D(Benar/Salah)` | buang sisi belakang (default Benar). `Salah` = dua sisi (perlu untuk bidang/lantai yang dilihat dari bawah) |
| `Resolusi3D(n)` | render di 1/n ukuran layar (1..8) → lebih cepat & gaya piksel |
| `Ukuran3D(w,h)` | ukuran framebuffer saat TIDAK ada layar (default 640x480) |

## Mesh (bentuk)
Semua mengembalikan **id mesh** (0 = gagal). Maks 64 mesh sekaligus.

| Fungsi | Keterangan |
|---|---|
| `Kubus3D(ukuran)` | kubus berpusat di (0,0,0) |
| `Bola3D(radius [,segmen])` | segmen 4..96 (default 16) |
| `Silinder3D(radius, tinggi [,segmen])` | sumbu Y, dengan tutup |
| `Bidang3D(lebar, dalam [,bagi])` | bidang datar di y=0 menghadap atas; `bagi` = jumlah kotak per sisi (kisi lantai di mode KAWAT) |
| `MuatOBJ("file.obj")` | model Wavefront OBJ: `v`, `f` (a, a/b/c, a//c, indeks negatif, poligon>3 dipecah) |
| `Hapus3D(mesh)` | bebaskan mesh |
| `InfoMesh3D(mesh)` | `[jumlahTitik, jumlahSegitiga]` |
| `Batas3D(mesh)` | `[minX,minY,minZ,maxX,maxY,maxZ]` — berguna untuk menskalakan model OBJ |

## Menggambar
| Fungsi | Keterangan |
|---|---|
| `Objek3D(mesh, x,y,z, r,g,b [,rx,ry,rz [,skala]])` | gambar mesh; rotasi derajat (urutan: Z, lalu X, lalu Y); skala > 0 |
| `Garis3D(x1,y1,z1, x2,y2,z2, r,g,b)` | garis 3D (ikut z-buffer) |
| `Titik3D(x,y,z, r,g,b [,ukuran])` | titik persegi `ukuran` piksel |
| `Proyeksi3D(x,y,z)` | `[layarX, layarY, jarak]` atau `null` kalau di belakang kamera (cek dengan `JenisNilai(p) == "larik"`) — untuk menaruh label teks 2D pada titik 3D |
| `Simpan3D("file.bmp")` | simpan frame 3D (latar transparan jadi hitam) |

Pencahayaan: flat shading per segitiga (ambien + arah). Warna `r,g,b` 0-255.

## Contoh
```
BukaLayar(640, 480, "3D");
Var kubus = Kubus3D(2);
Var lantai = Bidang3D(12, 12, 12);
Var sudut = 0;
Selama (LayarJalan()) {
    sudut = sudut + 1;
    Latar(20, 20, 30);
    Kamera3D(4, 3, 6, 0, 0, 0);
    Mulai3D();
    Mode3D("KAWAT");  Objek3D(lantai, 0, -1, 0, 80, 120, 80);
    Mode3D("PADAT");  Objek3D(kubus, 0, 0, 0, 220, 90, 60, 0, sudut, 0);
    Selesai3D();
    Tampil();
    Jeda(16);
}
```
Demo interaktif: `tes_3d_demo.nv` (panah = putar kamera, W/S = zoom, SPASI = ganti mode).

## Batas yang disengaja (versi dasar)
Flat shading (belum Gouraud/tekstur), tanpa bayangan, pemotongan hanya terhadap bidang
dekat (sisi layar ditangani per piksel), objek tidak diurutkan (z-buffer yang mengurus).
Model OBJ besar tetap jalan, tapi tiap frame menggambar ulang semua segitiga di CPU.
