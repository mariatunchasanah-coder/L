#include "fisika3d.h"
#include "phys3d.h"
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ===================== 1) Util dasar ===================== */
/* Sama persis gaya fisika.c (NEED_NUMS, BOOLV, errF) supaya pesan error
   dan validasi argumen konsisten di seluruh bahasaku. */

static void errF(const char* fmt, const char* extra) {
    fprintf(stderr, "*** FISIKA3D: ");
    fprintf(stderr, fmt, extra);
    fprintf(stderr, " ***\n");
}

static int checkNums(const char* fn, Value* args, int argc, int nNum) {
    if (argc < nNum) {
        fprintf(stderr, "*** FISIKA3D: %s butuh minimal %d argumen, tapi hanya diberi %d ***\n", fn, nNum, argc);
        return 0;
    }
    for (int i = 0; i < nNum; i++) {
        if (args[i].type != 0) {
            fprintf(stderr, "*** FISIKA3D: %s: argumen ke-%d harus berupa angka ***\n", fn, i + 1);
            return 0;
        }
    }
    return 1;
}

#define NEED_NUMS(n) do { if (!checkNums(name, args, argc, (n))) { *outResult = makeNumber(0); return 1; } } while (0)
#define BOOLV(x) makeNumber((x) ? 1 : 0)

static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* argumen angka opsional ke-i; kalau tidak ada atau bukan angka -> def */
static double optNum(Value* args, int argc, int i, double def) {
    return (i < argc && args[i].type == 0) ? args[i].num : def;
}

/* ===================== 2) Dunia global ===================== */
/* Satu PhysWorld* global, dibuat malas (lazy) saat fungsi Tubuh3D*
   pertama kali dipanggil -- konsisten dengan fisika.c yang juga tidak
   butuh "inisialisasi" eksplisit dari skrip .nv. */

static PhysWorld* g_world = NULL;

static PhysWorld* world(void) {
    if (!g_world) {
        PhysWorldDesc d = phys_world_desc_default();
        g_world = phys_world_create(&d);
    }
    return g_world;
}

void fisika3DShutdown(void) {
    if (g_world) { phys_world_destroy(g_world); g_world = NULL; }
}

/* Handle PhysBody (unsigned int, 0 = tidak valid) disimpan langsung
   sebagai angka ke skrip .nv -- TIDAK dipetakan ulang ke index+1 seperti
   TIPE_TUBUH 2D, karena phys3d sendiri sudah 0 = invalid dan generation
   counter sudah membuatnya aman dipakai apa adanya. */

static PhysBody bodyFromValue(const char* fn, Value v) {
    if (v.type != 0) { errF("%s: id tubuh harus berupa angka (hasil dari Tubuh3DBola/Tubuh3DKotak/dst).%s", fn); return 0; }
    PhysBody h = (PhysBody)(unsigned long)v.num;
    if (!phys_body_valid(world(), h)) {
        fprintf(stderr, "*** FISIKA3D: %s: id tubuh %lu tidak valid (sudah dihapus / belum pernah dibuat) ***\n", fn, (unsigned long)h);
        return 0;
    }
    return h;
}

static Value vec3ToArray(PVec3 v) {
    Value arr = makeArray();
    arrPush(&arr, makeNumber(v.x));
    arrPush(&arr, makeNumber(v.y));
    arrPush(&arr, makeNumber(v.z));
    return arr;
}

static Value quatToArray(PQuat q) {
    Value arr = makeArray();
    arrPush(&arr, makeNumber(q.x));
    arrPush(&arr, makeNumber(q.y));
    arrPush(&arr, makeNumber(q.z));
    arrPush(&arr, makeNumber(q.w));
    return arr;
}

/* ===================== 3) Dispatch builtin ===================== */

int tryFisika3DBuiltin(const char* name, Value* args, int argc, Value* outResult) {

    if (strcmp(name, "GravitasiFisika3D") == 0) {
        /* GravitasiFisika3D(gx,gy,gz) -- default (0,-9.81,0), sama seperti
           dunia nyata (satuan bebas, konsisten dgn satuan Kamera3D/Objek3D). */
        NEED_NUMS(3);
        PVec3 g = { args[0].num, args[1].num, args[2].num };
        phys_world_set_gravity(world(), g);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DBola") == 0) {
        /* Tubuh3DBola(x,y,z, radius [,massa [,statis]]) -> id (0 = gagal)
           massa <= 0 atau statis=Benar -> benda statis (tak bergerak). */
        NEED_NUMS(4);
        PhysBodyDesc d = phys_body_desc_default();
        d.shape = PHYS_SPHERE;
        d.position = (PVec3){ args[0].num, args[1].num, args[2].num };
        double r = args[3].num;
        if (r <= 0) { errF("Tubuh3DBola: radius harus > 0.%s", ""); *outResult = makeNumber(0); return 1; }
        d.size = (PVec3){ r, r, r };
        double massa = optNum(args, argc, 4, 1.0);
        int statis = (argc >= 6) ? truthy(args[5]) : 0;
        d.mass = statis ? 0.0 : massa;
        PhysBody h = phys_body_create(world(), &d);
        *outResult = makeNumber((double)h); return 1;
    }

    if (strcmp(name, "Tubuh3DKotak") == 0) {
        /* Tubuh3DKotak(x,y,z, lebar,tinggi,dalam [,massa [,statis]]) -> id
           lebar/tinggi/dalam = ukuran PENUH (bukan half-extent) supaya
           cocok dengan Kubus3D(ukuran) di grafis3d.c. */
        NEED_NUMS(6);
        PhysBodyDesc d = phys_body_desc_default();
        d.shape = PHYS_BOX;
        d.position = (PVec3){ args[0].num, args[1].num, args[2].num };
        if (args[3].num <= 0 || args[4].num <= 0 || args[5].num <= 0) {
            errF("Tubuh3DKotak: lebar/tinggi/dalam harus > 0.%s", ""); *outResult = makeNumber(0); return 1;
        }
        d.size = (PVec3){ args[3].num * 0.5, args[4].num * 0.5, args[5].num * 0.5 };
        double massa = optNum(args, argc, 6, 1.0);
        int statis = (argc >= 8) ? truthy(args[7]) : 0;
        d.mass = statis ? 0.0 : massa;
        PhysBody h = phys_body_create(world(), &d);
        *outResult = makeNumber((double)h); return 1;
    }

    if (strcmp(name, "Tubuh3DBidang") == 0) {
        /* Tubuh3DBidang(x,y,z [,nx,ny,nz]) -> id -- bidang tak hingga,
           SELALU statis (sesuai phys3d: PHYS_PLANE massa dipaksa 0).
           Normal default (0,1,0) = lantai datar menghadap ke atas,
           cocok dipasangkan dengan Bidang3D() di grafis3d.c. */
        NEED_NUMS(3);
        PhysBodyDesc d = phys_body_desc_default();
        d.shape = PHYS_PLANE;
        d.position = (PVec3){ args[0].num, args[1].num, args[2].num };
        double nx = optNum(args, argc, 3, 0.0);
        double ny = optNum(args, argc, 4, 1.0);
        double nz = optNum(args, argc, 5, 0.0);
        double len = sqrt(nx*nx + ny*ny + nz*nz);
        if (len < 1e-9) { nx = 0; ny = 1; nz = 0; len = 1; }
        /* phys3d memakai sumbu-Y LOKAL benda sebagai normal bidang, jadi
           normal custom diwujudkan lewat rotasi yang memutar (0,1,0) ke
           arah (nx,ny,nz) yang diminta. */
        PVec3 up = { 0, 1, 0 };
        PVec3 n = { nx/len, ny/len, nz/len };
        double dot = up.x*n.x + up.y*n.y + up.z*n.z;
        if (dot > 0.99999) {
            d.rotation = phys_quat_identity();
        } else if (dot < -0.99999) {
            d.rotation = phys_quat_from_axis_angle((PVec3){1,0,0}, M_PI);
        } else {
            PVec3 axis = { up.y*n.z - up.z*n.y, up.z*n.x - up.x*n.z, up.x*n.y - up.y*n.x };
            double axisLen = sqrt(axis.x*axis.x + axis.y*axis.y + axis.z*axis.z);
            axis.x /= axisLen; axis.y /= axisLen; axis.z /= axisLen;
            d.rotation = phys_quat_from_axis_angle(axis, acos(clampd(dot, -1.0, 1.0)));
        }
        d.mass = 0.0;
        PhysBody h = phys_body_create(world(), &d);
        *outResult = makeNumber((double)h); return 1;
    }

    if (strcmp(name, "Tubuh3DHapus") == 0) {
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        *outResult = makeNumber(phys_body_destroy(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DAda") == 0) {
        if (argc < 1 || args[0].type != 0) { *outResult = BOOLV(0); return 1; }
        PhysBody h = (PhysBody)(unsigned long)args[0].num;
        *outResult = BOOLV(phys_body_valid(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DPosisi") == 0) {
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNull(); return 1; }
        *outResult = vec3ToArray(phys_body_get_position(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DAturPosisi") == 0) {
        NEED_NUMS(4);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_set_position(world(), h, (PVec3){ args[1].num, args[2].num, args[3].num });
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DRotasi") == 0) {
        /* -> [x,y,z,w] quaternion. Untuk menggambar dengan Objek3D (yang
           minta sudut Euler derajat), pakai Tubuh3DRotasiEuler. */
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNull(); return 1; }
        *outResult = quatToArray(phys_body_get_rotation(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DRotasiEuler") == 0) {
        /* -> [rx,ry,rz] derajat, urutan Z,X,Y -- SAMA dengan urutan rotasi
           yang dipakai Objek3D() di grafis3d.c, supaya tinggal:
             Var r = Tubuh3DRotasiEuler(id);
             Objek3D(mesh, px,py,pz, r,g,b, r[0],r[1],r[2]); */
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNull(); return 1; }
        PQuat q = phys_body_get_rotation(world(), h);
        double x=q.x, y=q.y, z=q.z, w=q.w;
        /* Ekstrak Euler dari quaternion dengan urutan Z lalu X lalu Y
           (harus cocok persis dengan konvensi rotasi Objek3D di
           grafis3d.c, lihat GRAFIS3D.md: "rotasi derajat, urutan: Z,
           lalu X, lalu Y"). Derivasi standar matriks rotasi gabungan
           Ry*Rx*Rz dari quaternion unit (x,y,z,w). */
        double sinRx = clampd(-2.0*(y*z - x*w), -1.0, 1.0);
        double rx = asin(sinRx);
        double ry, rz;
        if (fabs(sinRx) < 0.9999) {
            ry = atan2(2.0*(x*z + y*w), 1.0 - 2.0*(x*x + y*y));
            rz = atan2(2.0*(x*y + z*w), 1.0 - 2.0*(x*x + z*z));
        } else {
            /* gimbal lock: rx = +-90 derajat, pilih rz = 0 secara konvensi */
            ry = atan2(-2.0*(x*z - y*w), 1.0 - 2.0*(y*y + z*z));
            rz = 0;
        }
        Value arr = makeArray();
        arrPush(&arr, makeNumber(rx * 180.0 / M_PI));
        arrPush(&arr, makeNumber(ry * 180.0 / M_PI));
        arrPush(&arr, makeNumber(rz * 180.0 / M_PI));
        *outResult = arr; return 1;
    }

    if (strcmp(name, "Tubuh3DAturRotasiSumbu") == 0) {
        /* Tubuh3DAturRotasiSumbu(id, ax,ay,az, sudutDerajat) -- rotasi
           lewat sumbu+sudut (lebih gampang daripada menulis quaternion
           mentah langsung dari skrip .nv). */
        NEED_NUMS(5);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        PVec3 axis = { args[1].num, args[2].num, args[3].num };
        double rad = args[4].num * M_PI / 180.0;
        PQuat q = phys_quat_from_axis_angle(axis, rad);
        phys_body_set_rotation(world(), h, q);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DKecepatan") == 0) {
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNull(); return 1; }
        *outResult = vec3ToArray(phys_body_get_velocity(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DAturKecepatan") == 0) {
        NEED_NUMS(4);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_set_velocity(world(), h, (PVec3){ args[1].num, args[2].num, args[3].num });
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DKecepatanSudut") == 0) {
        NEED_NUMS(1);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNull(); return 1; }
        *outResult = vec3ToArray(phys_body_get_angular_velocity(world(), h)); return 1;
    }

    if (strcmp(name, "Tubuh3DAturKecepatanSudut") == 0) {
        NEED_NUMS(4);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_set_angular_velocity(world(), h, (PVec3){ args[1].num, args[2].num, args[3].num });
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DDorong") == 0) {
        /* Tubuh3DDorong(id, jx,jy,jz) -- impuls sesaat (lompat, tendangan) */
        NEED_NUMS(4);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_apply_impulse(world(), h, (PVec3){ args[1].num, args[2].num, args[3].num });
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DGaya") == 0) {
        /* Tubuh3DGaya(id, fx,fy,fz) -- gaya terus-menerus, berlaku sampai
           PerbaruiFisika3D berikutnya (lalu di-reset otomatis). */
        NEED_NUMS(4);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_apply_force(world(), h, (PVec3){ args[1].num, args[2].num, args[3].num });
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DAturBahan") == 0) {
        /* Tubuh3DAturBahan(id, restitusi, gesekan) */
        NEED_NUMS(3);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_set_material(world(), h, args[1].num, args[2].num);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "Tubuh3DAturRedaman") == 0) {
        /* Tubuh3DAturRedaman(id, linear, sudut) */
        NEED_NUMS(3);
        PhysBody h = bodyFromValue(name, args[0]);
        if (!h) { *outResult = makeNumber(0); return 1; }
        phys_body_set_damping(world(), h, args[1].num, args[2].num);
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "JumlahTubuh3D") == 0) {
        *outResult = makeNumber(phys_world_body_count(world())); return 1;
    }

    if (strcmp(name, "PerbaruiFisika3D") == 0) {
        /* PerbaruiFisika3D(dt) -- dt dalam detik, mis. 1/60. phys3d pakai
           fixed timestep internal (1/120 default) + akumulator, jadi
           panggil ini SEKALI per frame dengan dt dunia-nyata (bukan harus
           1/120 persis); phys3d yang membagi jadi beberapa substep sendiri. */
        NEED_NUMS(1);
        int n = phys_world_step(world(), args[0].num);
        *outResult = makeNumber(n); return 1;
    }

    if (strcmp(name, "ResetFisika3D") == 0) {
        fisika3DShutdown();
        *outResult = makeNumber(1); return 1;
    }

    if (strcmp(name, "JumlahKontak3D") == 0) {
        *outResult = makeNumber(phys_world_contact_count(world())); return 1;
    }

    if (strcmp(name, "Kontak3D") == 0) {
        /* Kontak3D(index) -> [idTubuhA, idTubuhB, px,py,pz, nx,ny,nz, kedalaman, impuls] atau null */
        NEED_NUMS(1);
        PhysContact c;
        if (!phys_world_get_contact(world(), (int)args[0].num, &c)) { *outResult = makeNull(); return 1; }
        Value arr = makeArray();
        arrPush(&arr, makeNumber((double)c.a));
        arrPush(&arr, makeNumber((double)c.b));
        arrPush(&arr, makeNumber(c.point.x));
        arrPush(&arr, makeNumber(c.point.y));
        arrPush(&arr, makeNumber(c.point.z));
        arrPush(&arr, makeNumber(c.normal.x));
        arrPush(&arr, makeNumber(c.normal.y));
        arrPush(&arr, makeNumber(c.normal.z));
        arrPush(&arr, makeNumber(c.depth));
        arrPush(&arr, makeNumber(c.impulse));
        *outResult = arr; return 1;
    }

    if (strcmp(name, "TubuhSentuh3D") == 0) {
        /* TubuhSentuh3D(idA, idB) -> Benar/Salah, cek lewat daftar kontak
           frame terakhir (dihitung ulang tiap PerbaruiFisika3D). */
        NEED_NUMS(2);
        PhysBody a = bodyFromValue(name, args[0]);
        PhysBody b = bodyFromValue(name, args[1]);
        if (!a || !b) { *outResult = BOOLV(0); return 1; }
        int n = phys_world_contact_count(world());
        for (int i = 0; i < n; i++) {
            PhysContact c;
            phys_world_get_contact(world(), i, &c);
            if ((c.a == a && c.b == b) || (c.a == b && c.b == a)) { *outResult = BOOLV(1); return 1; }
        }
        *outResult = BOOLV(0); return 1;
    }

    if (strcmp(name, "Sinar3D") == 0) {
        /* Sinar3D(ox,oy,oz, dx,dy,dz [,jarakMaks]) ->
           [idTubuh, jarak, px,py,pz, nx,ny,nz] atau null kalau tak kena apa-apa */
        NEED_NUMS(6);
        double maxDist = optNum(args, argc, 6, 1e9);
        PhysRayHit hit;
        PVec3 o = { args[0].num, args[1].num, args[2].num };
        PVec3 d = { args[3].num, args[4].num, args[5].num };
        if (!phys_world_raycast(world(), o, d, maxDist, &hit)) { *outResult = makeNull(); return 1; }
        Value arr = makeArray();
        arrPush(&arr, makeNumber((double)hit.body));
        arrPush(&arr, makeNumber(hit.distance));
        arrPush(&arr, makeNumber(hit.point.x));
        arrPush(&arr, makeNumber(hit.point.y));
        arrPush(&arr, makeNumber(hit.point.z));
        arrPush(&arr, makeNumber(hit.normal.x));
        arrPush(&arr, makeNumber(hit.normal.y));
        arrPush(&arr, makeNumber(hit.normal.z));
        *outResult = arr; return 1;
    }

    return 0;
}
