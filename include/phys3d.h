#ifndef PHYS3D_H
#define PHYS3D_H
/* ===== phys3d.h (v2) =====
   Mesin fisika 3D rigid body, C99 murni (hanya libm).
   Kompatibel mundur dengan v27: semua fungsi lama tetap; field baru ada di
   AKHIR struct dan nilai 0 berarti "pakai default".
   Fitur v2: warm starting, clipping kontak kotak-kotak, sweep-and-prune,
   sleeping per island, filter tabrakan, sensor/trigger, event begin-contact,
   raycast dengan mask, overlap query, interpolasi render.
   Desain: tanpa global state, handle bergenerasi (0 = tidak valid),
   allocator bisa diganti lewat PHYS_MALLOC/PHYS_REALLOC/PHYS_FREE. */
#ifdef __cplusplus
extern "C" {
#endif

#define PHYS3D_VERSION "2.0"
#define PHYS_ALL_MASK 0xFFFFFFFFu

typedef struct { double x, y, z; }    PVec3;
typedef struct { double x, y, z, w; } PQuat;
typedef struct PhysWorld PhysWorld;
typedef unsigned int PhysBody;            /* 0 = handle tidak valid */

typedef enum {
    PHYS_SPHERE = 0,   /* size.x = radius                         */
    PHYS_BOX    = 1,   /* size = half-extents (setengah panjang)  */
    PHYS_PLANE  = 2    /* bidang tak hingga, normal = sumbu Y lokal, selalu statis */
} PhysShape;

typedef struct {
    PVec3  gravity;
    double fixed_dt;          /* default 1/120 */
    int    max_substeps;      /* batas langkah per phys_world_step (default 10) */
    int    solver_iterations; /* default 10 */
    /* ---- v2: semua 0 = default ---- */
    double baumgarte;               /* 0.2   : kekuatan koreksi penetrasi */
    double penetration_slop;        /* 0.005 : toleransi penetrasi (m) */
    double max_linear_speed;        /* 200   : m/s */
    double max_angular_speed;       /* 100   : rad/s */
    double sleep_time;              /* 0.5   : detik diam sebelum tidur */
    double sleep_linear_threshold;  /* 0.03  : m/s */
    double sleep_angular_threshold; /* 0.05  : rad/s */
    int    disable_sleep;           /* 1 = matikan sleeping global */
} PhysWorldDesc;

typedef struct {
    PhysShape shape;
    PVec3  size;
    PVec3  position;
    PQuat  rotation;
    PVec3  velocity, angular_velocity;
    double mass;              /* <= 0 = statis */
    double restitution;       /* 0..1 */
    double friction;          /* koefisien gesek (>= 0) */
    double linear_damping, angular_damping;
    void  *userdata;
    /* ---- v2 ---- */
    unsigned int category;    /* bit grup benda ini (0 -> 1) */
    unsigned int mask;        /* grup yang boleh ditabrak (0 -> semua) */
    int    is_sensor;         /* 1 = trigger: melapor kontak, tanpa respons fisika */
    int    no_sleep;          /* 1 = benda ini tidak pernah tidur */
} PhysBodyDesc;

typedef struct {
    PhysBody a, b;
    PVec3  point, normal;     /* normal mengarah dari a ke b */
    double depth;
    double impulse;           /* impuls normal (event: jumlah semua titik pasangan) */
    int    sensor;            /* v2: 1 jika melibatkan sensor */
} PhysContact;
typedef PhysContact PhysContactEvent;

typedef struct {
    PhysBody body;
    double   distance;
    PVec3    point, normal;
} PhysRayHit;

/* ---- utilitas ---- */
PQuat phys_quat_identity(void);
PQuat phys_quat_from_axis_angle(PVec3 axis, double radians);

/* ---- dunia ---- */
PhysWorldDesc phys_world_desc_default(void);
PhysWorld *phys_world_create(const PhysWorldDesc *desc);
void       phys_world_destroy(PhysWorld *w);
int        phys_world_step(PhysWorld *w, double dt);   /* return: jumlah substep */
void       phys_world_set_gravity(PhysWorld *w, PVec3 g);
PVec3      phys_world_get_gravity(const PhysWorld *w);
int        phys_world_body_count(const PhysWorld *w);  /* benda aktif */
int        phys_world_awake_count(const PhysWorld *w); /* v2: dinamis yang tidak tidur */
double     phys_world_get_alpha(const PhysWorld *w);   /* v2: sisa akumulator 0..1 untuk interpolasi */

/* ---- benda ---- */
PhysBodyDesc phys_body_desc_default(void);
PhysBody phys_body_create(PhysWorld *w, const PhysBodyDesc *d);   /* 0 jika gagal/tidak valid */
int      phys_body_destroy(PhysWorld *w, PhysBody b);             /* 1 = sukses */
int      phys_body_valid(const PhysWorld *w, PhysBody b);

PVec3 phys_body_get_position(const PhysWorld *w, PhysBody b);
PQuat phys_body_get_rotation(const PhysWorld *w, PhysBody b);
PVec3 phys_body_get_velocity(const PhysWorld *w, PhysBody b);
PVec3 phys_body_get_angular_velocity(const PhysWorld *w, PhysBody b);
void *phys_body_get_userdata(const PhysWorld *w, PhysBody b);
void  phys_body_set_userdata(PhysWorld *w, PhysBody b, void *u);                 /* v2 */
double phys_body_get_mass(const PhysWorld *w, PhysBody b);                       /* v2: 0 = statis */
/* posisi/rotasi terinterpolasi untuk menggambar (v2) */
PVec3 phys_body_get_render_position(const PhysWorld *w, PhysBody b);
PQuat phys_body_get_render_rotation(const PhysWorld *w, PhysBody b);
/* bentuk + ukuran; is_static diisi 1 kalau massa 0. 1 = sukses */
int   phys_body_get_shape(const PhysWorld *w, PhysBody b, PhysShape *shape, PVec3 *size, int *is_static);

void phys_body_set_position(PhysWorld *w, PhysBody b, PVec3 p);   /* teleport (tanpa interpolasi) */
void phys_body_set_rotation(PhysWorld *w, PhysBody b, PQuat q);
void phys_body_set_velocity(PhysWorld *w, PhysBody b, PVec3 v);
void phys_body_set_angular_velocity(PhysWorld *w, PhysBody b, PVec3 v);
void phys_body_set_material(PhysWorld *w, PhysBody b, double restitution, double friction);
void phys_body_set_damping(PhysWorld *w, PhysBody b, double linear, double angular);
void phys_body_set_filter(PhysWorld *w, PhysBody b, unsigned int category, unsigned int mask); /* v2 */
void phys_body_set_sensor(PhysWorld *w, PhysBody b, int is_sensor);                              /* v2 */

void phys_body_apply_force(PhysWorld *w, PhysBody b, PVec3 f);   /* sampai akhir step() */
void phys_body_apply_force_at(PhysWorld *w, PhysBody b, PVec3 f, PVec3 world_point); /* v2 */
void phys_body_apply_torque(PhysWorld *w, PhysBody b, PVec3 t);
void phys_body_apply_impulse(PhysWorld *w, PhysBody b, PVec3 j);
void phys_body_apply_impulse_at(PhysWorld *w, PhysBody b, PVec3 j, PVec3 world_point);

/* sleeping (v2) */
int  phys_body_is_sleeping(const PhysWorld *w, PhysBody b);
void phys_body_wake(PhysWorld *w, PhysBody b);
void phys_body_sleep(PhysWorld *w, PhysBody b);

/* ---- query ---- */
int phys_world_contact_count(const PhysWorld *w);                 /* kontak substep terakhir */
int phys_world_get_contact(const PhysWorld *w, int index, PhysContact *out);
/* event "mulai bersentuhan" selama phys_world_step terakhir (1 per pasangan benda) */
int phys_world_event_count(const PhysWorld *w);
int phys_world_get_event(const PhysWorld *w, int index, PhysContactEvent *out);

int phys_world_raycast(const PhysWorld *w, PVec3 origin, PVec3 dir,
                       double max_dist, PhysRayHit *out);
/* v2: mask = kategori yang boleh terkena, ignore = handle yang dilewati (0 = tidak ada).
   Sensor selalu dilewati. Sinar yang berawal di dalam benda padat tidak mengenainya. */
int phys_world_raycast_ex(const PhysWorld *w, PVec3 origin, PVec3 dir, double max_dist,
                          unsigned int mask, PhysBody ignore, PhysRayHit *out);
/* v2: benda yang bersentuhan dengan bola. return jumlah yang ditulis (<= max_out) */
int phys_world_overlap_sphere(const PhysWorld *w, PVec3 center, double radius,
                              unsigned int mask, PhysBody *out, int max_out);

#ifdef __cplusplus
}
#endif
#endif
