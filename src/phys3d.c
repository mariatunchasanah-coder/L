#include "phys3d.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef PHYS_MALLOC
#define PHYS_MALLOC  malloc
#define PHYS_REALLOC realloc
#define PHYS_FREE    free
#endif

/* ============================ Matematika ============================ */
typedef PVec3 V3;
typedef PQuat Q4;
typedef struct { double m[9]; } M3;   /* row-major */

static inline V3 V(double x, double y, double z) { V3 r = {x, y, z}; return r; }
static inline V3 vadd(V3 a, V3 b)   { return V(a.x+b.x, a.y+b.y, a.z+b.z); }
static inline V3 vsub(V3 a, V3 b)   { return V(a.x-b.x, a.y-b.y, a.z-b.z); }
static inline V3 vscale(V3 a, double s) { return V(a.x*s, a.y*s, a.z*s); }
static inline V3 vneg(V3 a)         { return V(-a.x, -a.y, -a.z); }
static inline double vdot(V3 a, V3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline V3 vcross(V3 a, V3 b) {
    return V(a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x);
}
static inline double vlen(V3 a) { return sqrt(vdot(a, a)); }
static inline V3 vnorm(V3 a) {
    double l = vlen(a);
    return l > 1e-12 ? vscale(a, 1.0 / l) : V(0, 1, 0);
}
static inline int vfinite(V3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }
static inline double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline V3 m3mul(const M3 *m, V3 v) {
    return V(m->m[0]*v.x + m->m[1]*v.y + m->m[2]*v.z,
             m->m[3]*v.x + m->m[4]*v.y + m->m[5]*v.z,
             m->m[6]*v.x + m->m[7]*v.y + m->m[8]*v.z);
}
static inline V3 m3mulT(const M3 *m, V3 v) {   /* transpose(m) * v */
    return V(m->m[0]*v.x + m->m[3]*v.y + m->m[6]*v.z,
             m->m[1]*v.x + m->m[4]*v.y + m->m[7]*v.z,
             m->m[2]*v.x + m->m[5]*v.y + m->m[8]*v.z);
}
static inline V3 axis_of(const M3 *m, int k) { return V(m->m[k], m->m[3+k], m->m[6+k]); }

static Q4 qmul(Q4 a, Q4 b) {
    Q4 r = {
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z
    };
    return r;
}
static Q4 qnorm(Q4 q) {
    double l = sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (!(l > 1e-12) || !isfinite(l)) { Q4 i = {0, 0, 0, 1}; return i; }  /* NaN & inf */
    q.x /= l; q.y /= l; q.z /= l; q.w /= l;
    return q;
}
static Q4 qnlerp(Q4 a, Q4 b, double t) {   /* jalur terpendek */
    double d = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
    double s = d < 0 ? -1.0 : 1.0;
    Q4 r = { a.x + (s*b.x - a.x)*t, a.y + (s*b.y - a.y)*t,
             a.z + (s*b.z - a.z)*t, a.w + (s*b.w - a.w)*t };
    return qnorm(r);
}

PQuat phys_quat_identity(void) { PQuat q = {0, 0, 0, 1}; return q; }
PQuat phys_quat_from_axis_angle(PVec3 axis, double a) {
    V3 n = vnorm(axis);
    double s = sin(a * 0.5);
    PQuat q = { n.x * s, n.y * s, n.z * s, cos(a * 0.5) };
    return q;
}

/* ============================ Struktur data ============================ */
typedef struct {
    int active, sleeping, isSensor, noSleep;
    unsigned gen;
    PhysShape shape;
    V3 size;
    V3 pos; Q4 rot;
    V3 prevPos; Q4 prevRot;          /* untuk interpolasi render */
    V3 vel, angvel, force, torque;
    double mass, invMass;
    V3 invInertia;                   /* diagonal, ruang lokal */
    double restitution, friction, linDamp, angDamp;
    unsigned category, mask;
    double sleepTime;
    unsigned islandId;               /* id island saat tidur (0 = sendiri) */
    void *user;
    /* data turunan */
    M3 R, invIw;
    V3 aabbMin, aabbMax;
} Body;

typedef struct {
    int a, b, key;                   /* key = benda dinamis (untuk rantai pencarian) */
    PhysBody ha, hb;
    V3 point, normal, localA;
    double depth;
    int sensor, isBegin, matched, warm;
    double warmN; V3 warmT;
    /* cache solver */
    V3 ra, rb, t1, t2;
    double nMass, t1Mass, t2Mass, bias, friction;
    double accN, accT1, accT2;
} Contact;

typedef struct { double minx, maxx; int idx; } SweepItem;

struct PhysWorld {
    Body *bodies;       int count, cap;
    Contact *contacts;  int ncontacts, ccap;
    Contact *prev;      int nprev, pcap;
    PhysContact *events; int nevents, ecap;
    /* scratch */
    SweepItem *sweep; int *head, *uf; double *ufTime; int scap;
    int *nextIdx; int ncap;
    V3 gravity;
    double fixedDt, accumulator;
    int maxSubsteps, iterations;
    double beta, slop, maxLin, maxAng;
    double sleepTime, sleepLin2, sleepAng2;
    int sleepEnabled;
    unsigned nextIsland;
};

#define SOLVER_MAX_BIAS    3.0
#define REST_THRESHOLD     1.0
#define WARM_DIST          0.05
#define WARM_NORMAL_DOT    0.9
#define MAX_EVENTS         1024
#define CLIP_MAX           16
#define MAX_BODIES         0xFFFFF
#define H_INDEX(h) ((h) & 0xFFFFFu)
#define H_GEN(h)   ((h) >> 20)

static void *grow_ptr(void *old, int *cap, int need, size_t elem) {
    if (need <= *cap) return old;
    int nc = *cap > 0 ? *cap : 16;
    while (nc < need) { if (nc > 0x3FFFFFFF) return NULL; nc *= 2; }
    void *n = PHYS_REALLOC(old, (size_t)nc * elem);
    if (!n) return NULL;
    *cap = nc;
    return n;
}

static Body *get_body(const PhysWorld *w, PhysBody h) {
    if (!w || !h) return NULL;
    unsigned i = H_INDEX(h);
    if ((int)i >= w->count) return NULL;
    Body *b = &w->bodies[i];
    if (!b->active || b->gen != H_GEN(h)) return NULL;
    return b;
}
static PhysBody make_handle(const PhysWorld *w, int idx) {
    return (w->bodies[idx].gen << 20) | (unsigned)idx;
}

/* Hitung ulang matriks rotasi, inverse inertia dunia, dan AABB */
static void refresh(Body *b) {
    double x = b->rot.x, y = b->rot.y, z = b->rot.z, qw = b->rot.w;
    double *m = b->R.m;
    m[0] = 1 - 2*(y*y + z*z); m[1] = 2*(x*y - z*qw);     m[2] = 2*(x*z + y*qw);
    m[3] = 2*(x*y + z*qw);     m[4] = 1 - 2*(x*x + z*z); m[5] = 2*(y*z - x*qw);
    m[6] = 2*(x*z - y*qw);     m[7] = 2*(y*z + x*qw);     m[8] = 1 - 2*(x*x + y*y);
    double d[3] = { b->invInertia.x, b->invInertia.y, b->invInertia.z };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double s = 0;
            for (int k = 0; k < 3; k++) s += m[i*3+k] * d[k] * m[j*3+k];
            b->invIw.m[i*3+j] = s;
        }
    switch (b->shape) {
    case PHYS_SPHERE: {
        double r = b->size.x;
        b->aabbMin = V(b->pos.x - r, b->pos.y - r, b->pos.z - r);
        b->aabbMax = V(b->pos.x + r, b->pos.y + r, b->pos.z + r);
    } break;
    case PHYS_BOX: {
        double h[3] = { b->size.x, b->size.y, b->size.z }, e[3];
        for (int i = 0; i < 3; i++)
            e[i] = fabs(m[i*3])*h[0] + fabs(m[i*3+1])*h[1] + fabs(m[i*3+2])*h[2];
        b->aabbMin = V(b->pos.x - e[0], b->pos.y - e[1], b->pos.z - e[2]);
        b->aabbMax = V(b->pos.x + e[0], b->pos.y + e[1], b->pos.z + e[2]);
    } break;
    default:
        b->aabbMin = V(-1e30, -1e30, -1e30);
        b->aabbMax = V( 1e30,  1e30,  1e30);
    }
}

/* ============================ Sleep / wake ============================ */
static inline int inactive(const Body *b) { return b->invMass == 0 || b->sleeping; }

static void wake_island_of(PhysWorld *w, Body *b) {
    if (!b->sleeping) return;
    unsigned id = b->islandId;
    b->sleeping = 0; b->sleepTime = 0; b->islandId = 0;
    if (!id) return;
    for (int i = 0; i < w->count; i++) {
        Body *o = &w->bodies[i];
        if (o->active && o->sleeping && o->islandId == id) {
            o->sleeping = 0; o->sleepTime = 0; o->islandId = 0;
        }
    }
}
static void wake_body(PhysWorld *w, Body *b) {
    if (b->invMass > 0) { wake_island_of(w, b); b->sleepTime = 0; }
}
static int aabb_overlap_m(const Body *a, const Body *b, double m) {
    return !(a->aabbMax.x + m < b->aabbMin.x || a->aabbMin.x - m > b->aabbMax.x ||
             a->aabbMax.y + m < b->aabbMin.y || a->aabbMin.y - m > b->aabbMax.y ||
             a->aabbMax.z + m < b->aabbMin.z || a->aabbMin.z - m > b->aabbMax.z);
}
/* bangunkan benda tidur yang menyentuh/dekat AABB b (mis. penopangnya dipindah/dihapus) */
static void wake_touching(PhysWorld *w, const Body *b) {
    for (int i = 0; i < w->count; i++) {
        Body *o = &w->bodies[i];
        if (o == b || !o->active || !o->sleeping) continue;
        if (aabb_overlap_m(b, o, 0.05)) wake_island_of(w, o);
    }
}

/* ============================ Dunia ============================ */
static double pos_or(double v, double d) { return (isfinite(v) && v > 0) ? v : d; }

PhysWorldDesc phys_world_desc_default(void) {
    PhysWorldDesc d;
    memset(&d, 0, sizeof d);
    d.gravity = V(0, -9.81, 0);
    d.fixed_dt = 1.0 / 120.0;
    d.max_substeps = 10;
    d.solver_iterations = 10;
    d.baumgarte = 0.2;
    d.penetration_slop = 0.005;
    d.max_linear_speed = 200.0;
    d.max_angular_speed = 100.0;
    d.sleep_time = 0.5;
    d.sleep_linear_threshold = 0.03;
    d.sleep_angular_threshold = 0.05;
    d.disable_sleep = 0;
    return d;
}
PhysWorld *phys_world_create(const PhysWorldDesc *desc) {
    PhysWorldDesc d = desc ? *desc : phys_world_desc_default();
    PhysWorld *w = PHYS_MALLOC(sizeof *w);
    if (!w) return NULL;
    memset(w, 0, sizeof *w);
    w->gravity = vfinite(d.gravity) ? d.gravity : V(0, -9.81, 0);
    w->fixedDt = pos_or(d.fixed_dt, 1.0 / 120.0);
    w->maxSubsteps = d.max_substeps > 0 ? d.max_substeps : 10;
    w->iterations  = d.solver_iterations > 0 ? d.solver_iterations : 10;
    w->beta   = pos_or(d.baumgarte, 0.2);
    w->slop   = (isfinite(d.penetration_slop) && d.penetration_slop > 0) ? d.penetration_slop : 0.005;
    w->maxLin = pos_or(d.max_linear_speed, 200.0);
    w->maxAng = pos_or(d.max_angular_speed, 100.0);
    w->sleepTime = pos_or(d.sleep_time, 0.5);
    double sl = pos_or(d.sleep_linear_threshold, 0.03);
    double sa = pos_or(d.sleep_angular_threshold, 0.05);
    w->sleepLin2 = sl * sl; w->sleepAng2 = sa * sa;
    w->sleepEnabled = !d.disable_sleep;
    w->nextIsland = 1;
    return w;
}
void phys_world_destroy(PhysWorld *w) {
    if (!w) return;
    PHYS_FREE(w->bodies);  PHYS_FREE(w->contacts); PHYS_FREE(w->prev);
    PHYS_FREE(w->events);  PHYS_FREE(w->sweep);    PHYS_FREE(w->head);
    PHYS_FREE(w->uf);      PHYS_FREE(w->ufTime);   PHYS_FREE(w->nextIdx);
    PHYS_FREE(w);
}
void phys_world_set_gravity(PhysWorld *w, PVec3 g) {
    if (!w || !vfinite(g)) return;
    w->gravity = g;
    for (int i = 0; i < w->count; i++)
        if (w->bodies[i].active) wake_island_of(w, &w->bodies[i]);
}
PVec3 phys_world_get_gravity(const PhysWorld *w) { return w ? w->gravity : V(0, 0, 0); }
int phys_world_body_count(const PhysWorld *w) {
    if (!w) return 0;
    int n = 0;
    for (int i = 0; i < w->count; i++) if (w->bodies[i].active) n++;
    return n;
}
int phys_world_awake_count(const PhysWorld *w) {
    if (!w) return 0;
    int n = 0;
    for (int i = 0; i < w->count; i++) {
        const Body *b = &w->bodies[i];
        if (b->active && b->invMass > 0 && !b->sleeping) n++;
    }
    return n;
}
double phys_world_get_alpha(const PhysWorld *w) {
    if (!w) return 0;
    return clampd(w->accumulator / w->fixedDt, 0.0, 1.0);
}

/* ============================ Benda ============================ */
PhysBodyDesc phys_body_desc_default(void) {
    PhysBodyDesc d;
    memset(&d, 0, sizeof d);
    d.shape = PHYS_SPHERE;
    d.size = V(0.5, 0.5, 0.5);
    d.rotation = phys_quat_identity();
    d.mass = 1.0;
    d.restitution = 0.2;
    d.friction = 0.5;
    d.linear_damping = 0.01;
    d.angular_damping = 0.05;
    d.category = 1;
    d.mask = PHYS_ALL_MASK;
    return d;
}

PhysBody phys_body_create(PhysWorld *w, const PhysBodyDesc *d) {
    if (!w || !d) return 0;
    if (d->shape != PHYS_SPHERE && d->shape != PHYS_BOX && d->shape != PHYS_PLANE) return 0;
    if (!vfinite(d->position) || !vfinite(d->velocity) || !vfinite(d->angular_velocity) ||
        !vfinite(d->size) || !isfinite(d->mass)) return 0;
    if (d->shape == PHYS_SPHERE && !(d->size.x > 0)) return 0;
    if (d->shape == PHYS_BOX && !(d->size.x > 0 && d->size.y > 0 && d->size.z > 0)) return 0;

    int idx = -1;
    for (int i = 0; i < w->count; i++)
        if (!w->bodies[i].active) { idx = i; break; }
    if (idx < 0) {
        if (w->count >= MAX_BODIES) return 0;
        int oc = w->cap;
        Body *nb = grow_ptr(w->bodies, &w->cap, w->count + 1, sizeof(Body));
        if (!nb) return 0;
        if (w->cap > oc) memset(nb + oc, 0, (size_t)(w->cap - oc) * sizeof(Body));
        w->bodies = nb;
        idx = w->count++;
    }
    Body *b = &w->bodies[idx];
    unsigned gen = b->gen ? b->gen : 1;
    memset(b, 0, sizeof *b);
    b->gen = gen;
    b->active = 1;
    b->shape = d->shape;
    b->size  = d->size;
    b->pos   = d->position;
    b->rot   = qnorm(d->rotation);
    b->prevPos = b->pos; b->prevRot = b->rot;
    b->vel   = d->velocity;
    b->angvel = d->angular_velocity;
    b->restitution = clampd(isfinite(d->restitution) ? d->restitution : 0.0, 0.0, 1.0);
    b->friction    = (isfinite(d->friction) && d->friction > 0) ? d->friction : 0.0;
    b->linDamp = (isfinite(d->linear_damping)  && d->linear_damping  > 0) ? d->linear_damping  : 0.0;
    b->angDamp = (isfinite(d->angular_damping) && d->angular_damping > 0) ? d->angular_damping : 0.0;
    b->user = d->userdata;
    b->category = d->category ? d->category : 1u;
    b->mask     = d->mask ? d->mask : PHYS_ALL_MASK;
    b->isSensor = d->is_sensor != 0;
    b->noSleep  = d->no_sleep != 0;

    double mass = (d->shape == PHYS_PLANE) ? 0.0 : d->mass;
    if (mass > 0) {
        b->mass = mass;
        b->invMass = 1.0 / mass;
        if (d->shape == PHYS_SPHERE) {
            double I = 0.4 * mass * d->size.x * d->size.x;
            b->invInertia = V(1/I, 1/I, 1/I);
        } else { /* BOX: I = m/3 * (h1^2 + h2^2) */
            double hx = d->size.x, hy = d->size.y, hz = d->size.z;
            b->invInertia = V(3.0 / (mass * (hy*hy + hz*hz)),
                              3.0 / (mass * (hx*hx + hz*hz)),
                              3.0 / (mass * (hx*hx + hy*hy)));
        }
    } else {
        b->vel = b->angvel = V(0, 0, 0);
    }
    refresh(b);
    return make_handle(w, idx);
}

int phys_body_destroy(PhysWorld *w, PhysBody h) {
    Body *b = get_body(w, h);
    if (!b) return 0;
    wake_touching(w, b);                    /* benda yang disangga harus bangun */
    if (b->sleeping) wake_island_of(w, b);
    b->active = 0;
    b->gen = (b->gen + 1) & 0xFFF;
    if (!b->gen) b->gen = 1;
    while (w->count > 0 && !w->bodies[w->count - 1].active) w->count--;
    return 1;
}
int phys_body_valid(const PhysWorld *w, PhysBody h) { return get_body(w, h) != NULL; }

/* ---- getter ---- */
#define GETTER(type, name, expr, zero) \
    type name(const PhysWorld *w, PhysBody h) { \
        Body *b = get_body(w, h); return b ? (expr) : (zero); }
GETTER(PVec3, phys_body_get_position, b->pos, V(0,0,0))
GETTER(PQuat, phys_body_get_rotation, b->rot, phys_quat_identity())
GETTER(PVec3, phys_body_get_velocity, b->vel, V(0,0,0))
GETTER(PVec3, phys_body_get_angular_velocity, b->angvel, V(0,0,0))
GETTER(void*, phys_body_get_userdata, b->user, NULL)
GETTER(double, phys_body_get_mass, b->mass, 0.0)
GETTER(int, phys_body_is_sleeping, b->sleeping, 0)

PVec3 phys_body_get_render_position(const PhysWorld *w, PhysBody h) {
    Body *b = get_body(w, h);
    if (!b) return V(0, 0, 0);
    double t = phys_world_get_alpha(w);
    return vadd(b->prevPos, vscale(vsub(b->pos, b->prevPos), t));
}
PQuat phys_body_get_render_rotation(const PhysWorld *w, PhysBody h) {
    Body *b = get_body(w, h);
    if (!b) return phys_quat_identity();
    return qnlerp(b->prevRot, b->rot, phys_world_get_alpha(w));
}
int phys_body_get_shape(const PhysWorld *w, PhysBody h, PhysShape *shape, PVec3 *size, int *is_static) {
    Body *b = get_body(w, h);
    if (!b) return 0;
    if (shape) *shape = b->shape;
    if (size) *size = b->size;
    if (is_static) *is_static = (b->invMass == 0);
    return 1;
}

/* ---- setter ---- */
void phys_body_set_userdata(PhysWorld *w, PhysBody h, void *u) {
    Body *b = get_body(w, h); if (b) b->user = u;
}
void phys_body_set_position(PhysWorld *w, PhysBody h, PVec3 p) {
    Body *b = get_body(w, h);
    if (!b || !vfinite(p)) return;
    wake_touching(w, b);                    /* AABB lama */
    b->pos = p; b->prevPos = p;
    refresh(b);
    wake_body(w, b);
    wake_touching(w, b);                    /* AABB baru */
}
void phys_body_set_rotation(PhysWorld *w, PhysBody h, PQuat q) {
    Body *b = get_body(w, h);
    if (!b) return;
    wake_touching(w, b);
    b->rot = qnorm(q); b->prevRot = b->rot;
    refresh(b);
    wake_body(w, b);
    wake_touching(w, b);
}
void phys_body_set_velocity(PhysWorld *w, PhysBody h, PVec3 v) {
    Body *b = get_body(w, h);
    if (b && b->invMass > 0 && vfinite(v)) { wake_body(w, b); b->vel = v; }
}
void phys_body_set_angular_velocity(PhysWorld *w, PhysBody h, PVec3 v) {
    Body *b = get_body(w, h);
    if (b && b->invMass > 0 && vfinite(v)) { wake_body(w, b); b->angvel = v; }
}
void phys_body_set_material(PhysWorld *w, PhysBody h, double restitution, double friction) {
    Body *b = get_body(w, h);
    if (!b) return;
    b->restitution = clampd(isfinite(restitution) ? restitution : 0.0, 0.0, 1.0);
    b->friction = (isfinite(friction) && friction > 0) ? friction : 0.0;
}
void phys_body_set_damping(PhysWorld *w, PhysBody h, double linear, double angular) {
    Body *b = get_body(w, h);
    if (!b) return;
    b->linDamp = (isfinite(linear)  && linear  > 0) ? linear  : 0.0;
    b->angDamp = (isfinite(angular) && angular > 0) ? angular : 0.0;
}
void phys_body_set_filter(PhysWorld *w, PhysBody h, unsigned int category, unsigned int mask) {
    Body *b = get_body(w, h);
    if (!b) return;
    b->category = category ? category : 1u;
    b->mask = mask ? mask : PHYS_ALL_MASK;
    wake_body(w, b); wake_touching(w, b);
}
void phys_body_set_sensor(PhysWorld *w, PhysBody h, int is_sensor) {
    Body *b = get_body(w, h);
    if (!b) return;
    b->isSensor = is_sensor != 0;
    wake_body(w, b); wake_touching(w, b);
}
void phys_body_apply_force(PhysWorld *w, PhysBody h, PVec3 f) {
    Body *b = get_body(w, h);
    if (b && b->invMass > 0 && vfinite(f)) { wake_body(w, b); b->force = vadd(b->force, f); }
}
void phys_body_apply_force_at(PhysWorld *w, PhysBody h, PVec3 f, PVec3 p) {
    Body *b = get_body(w, h);
    if (!b || b->invMass == 0 || !vfinite(f) || !vfinite(p)) return;
    wake_body(w, b);
    b->force  = vadd(b->force, f);
    b->torque = vadd(b->torque, vcross(vsub(p, b->pos), f));
}
void phys_body_apply_torque(PhysWorld *w, PhysBody h, PVec3 t) {
    Body *b = get_body(w, h);
    if (b && b->invMass > 0 && vfinite(t)) { wake_body(w, b); b->torque = vadd(b->torque, t); }
}
void phys_body_apply_impulse(PhysWorld *w, PhysBody h, PVec3 j) {
    Body *b = get_body(w, h);
    if (b && b->invMass > 0 && vfinite(j)) { wake_body(w, b); b->vel = vadd(b->vel, vscale(j, b->invMass)); }
}
void phys_body_apply_impulse_at(PhysWorld *w, PhysBody h, PVec3 j, PVec3 p) {
    Body *b = get_body(w, h);
    if (!b || b->invMass == 0 || !vfinite(j) || !vfinite(p)) return;
    wake_body(w, b);
    b->vel = vadd(b->vel, vscale(j, b->invMass));
    b->angvel = vadd(b->angvel, m3mul(&b->invIw, vcross(vsub(p, b->pos), j)));
}
void phys_body_wake(PhysWorld *w, PhysBody h) {
    Body *b = get_body(w, h); if (b) wake_body(w, b);
}
void phys_body_sleep(PhysWorld *w, PhysBody h) {
    Body *b = get_body(w, h);
    if (!b || b->invMass == 0) return;
    b->sleeping = 1; b->islandId = 0;
    b->vel = b->angvel = V(0, 0, 0);
    b->prevPos = b->pos; b->prevRot = b->rot;
}

/* ============================ Deteksi tumbukan ============================ */
static void add_contact(PhysWorld *w, int a, int b, V3 p, V3 n, double depth) {
    Contact *t = grow_ptr(w->contacts, &w->ccap, w->ncontacts + 1, sizeof(Contact));
    if (!t) return;
    w->contacts = t;
    Body *A = &w->bodies[a], *B = &w->bodies[b];
    Contact *c = &w->contacts[w->ncontacts++];
    memset(c, 0, sizeof *c);
    c->a = a; c->b = b;
    c->ha = make_handle(w, a); c->hb = make_handle(w, b);
    c->key = (A->invMass > 0) ? a : b;
    c->point = p; c->normal = n; c->depth = depth;
    c->localA = m3mulT(&A->R, vsub(p, A->pos));
    c->sensor = A->isSensor || B->isSensor;
}
static V3 box_vertex(const Body *b, int i) {
    double sx = (i & 1) ? 1 : -1, sy = (i & 2) ? 1 : -1, sz = (i & 4) ? 1 : -1;
    V3 p = b->pos;
    p = vadd(p, vscale(axis_of(&b->R, 0), sx * b->size.x));
    p = vadd(p, vscale(axis_of(&b->R, 1), sy * b->size.y));
    p = vadd(p, vscale(axis_of(&b->R, 2), sz * b->size.z));
    return p;
}

/* Konvensi: normal selalu dari A ke B. Urutan shape: SPHERE < BOX < PLANE */
static void sphere_sphere(PhysWorld *w, int ia, int ib) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    V3 d = vsub(B->pos, A->pos);
    double r = A->size.x + B->size.x, d2 = vdot(d, d);
    if (d2 >= r * r) return;
    double dist = sqrt(d2);
    V3 n = dist > 1e-12 ? vscale(d, 1.0 / dist) : V(0, 1, 0);
    double depth = r - dist;
    add_contact(w, ia, ib, vadd(A->pos, vscale(n, A->size.x - depth * 0.5)), n, depth);
}
static void sphere_plane(PhysWorld *w, int ia, int ib) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    V3 np = axis_of(&B->R, 1);
    double dist = vdot(np, vsub(A->pos, B->pos));
    double r = A->size.x;
    if (dist >= r) return;
    add_contact(w, ia, ib, vsub(A->pos, vscale(np, dist)), vneg(np), r - dist);
}
static void box_plane(PhysWorld *w, int ia, int ib) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    V3 np = axis_of(&B->R, 1);
    for (int i = 0; i < 8; i++) {
        V3 p = box_vertex(A, i);
        double dist = vdot(np, vsub(p, B->pos));
        if (dist < 0) add_contact(w, ia, ib, p, vneg(np), -dist);
    }
}
static void sphere_box(PhysWorld *w, int ia, int ib) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    V3 h = B->size;
    double r = A->size.x;
    V3 local = m3mulT(&B->R, vsub(A->pos, B->pos));
    V3 cl = V(clampd(local.x, -h.x, h.x), clampd(local.y, -h.y, h.y), clampd(local.z, -h.z, h.z));
    V3 diff = vsub(local, cl);
    double d2 = vdot(diff, diff);
    V3 nLocal, pLocal = cl;
    double depth;
    if (d2 > 1e-18) {                        /* pusat bola di luar kotak */
        if (d2 >= r * r) return;
        double dist = sqrt(d2);
        nLocal = vscale(diff, 1.0 / dist);
        depth = r - dist;
    } else {                                 /* pusat bola di dalam kotak */
        double px = h.x - fabs(local.x), py = h.y - fabs(local.y), pz = h.z - fabs(local.z);
        pLocal = local;
        if (px <= py && px <= pz) {
            nLocal = V(local.x < 0 ? -1 : 1, 0, 0); depth = r + px; pLocal.x = nLocal.x * h.x;
        } else if (py <= pz) {
            nLocal = V(0, local.y < 0 ? -1 : 1, 0); depth = r + py; pLocal.y = nLocal.y * h.y;
        } else {
            nLocal = V(0, 0, local.z < 0 ? -1 : 1); depth = r + pz; pLocal.z = nLocal.z * h.z;
        }
    }
    V3 nBoxToSphere = m3mul(&B->R, nLocal);
    V3 pW = vadd(B->pos, m3mul(&B->R, pLocal));
    add_contact(w, ia, ib, pW, vneg(nBoxToSphere), depth);   /* A (bola) -> B (kotak) */
}

/* --- kotak-kotak: clipping muka (Sutherland-Hodgman) --- */
typedef struct { V3 p; double depth; } CPt;

/* pertahankan bagian poligon dengan dot(nrm, p) <= off */
static int clip_poly(const V3 *in, int n, V3 nrm, double off, V3 *out) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        V3 a = in[i], b = in[(i + 1) % n];
        double da = vdot(nrm, a) - off, db = vdot(nrm, b) - off;
        if (da <= 0 && m < CLIP_MAX) out[m++] = a;
        if (((da < 0 && db > 0) || (da > 0 && db < 0)) && m < CLIP_MAX) {
            double t = da / (da - db);
            out[m++] = vadd(a, vscale(vsub(b, a), t));
        }
    }
    return m;
}
/* kurangi ke maks 4 titik: terdalam, terjauh darinya, lalu area terbesar di kedua sisi */
static int reduce_contacts(const CPt *pts, int m, V3 n, CPt *out) {
    if (m <= 4) { for (int i = 0; i < m; i++) out[i] = pts[i]; return m; }
    int i0 = 0;
    for (int i = 1; i < m; i++) if (pts[i].depth > pts[i0].depth) i0 = i;
    int i1 = -1; double bd = -1;
    for (int i = 0; i < m; i++) {
        if (i == i0) continue;
        V3 d = vsub(pts[i].p, pts[i0].p);
        double l2 = vdot(d, d);
        if (l2 > bd) { bd = l2; i1 = i; }
    }
    int i2 = -1, i3 = -1; double mx = 0, mn = 0;
    V3 e = vsub(pts[i1].p, pts[i0].p);
    for (int i = 0; i < m; i++) {
        if (i == i0 || i == i1) continue;
        double a = vdot(vcross(e, vsub(pts[i].p, pts[i0].p)), n);
        if (a > mx) { mx = a; i2 = i; }
        if (a < mn) { mn = a; i3 = i; }
    }
    int k = 0;
    out[k++] = pts[i0]; out[k++] = pts[i1];
    if (i2 >= 0) out[k++] = pts[i2];
    if (i3 >= 0) out[k++] = pts[i3];
    return k;
}
static void face_contacts(PhysWorld *w, int ia, int ib, int refIsA, int axisIdx, V3 L, double pen) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    Body *R = refIsA ? A : B, *I = refIsA ? B : A;
    V3 Nr = refIsA ? L : vneg(L);                       /* dari R menuju I */
    double hr[3] = { R->size.x, R->size.y, R->size.z };
    double hi[3] = { I->size.x, I->size.y, I->size.z };
    V3 ax[3] = { axis_of(&R->R, 0), axis_of(&R->R, 1), axis_of(&R->R, 2) };
    V3 ix[3] = { axis_of(&I->R, 0), axis_of(&I->R, 1), axis_of(&I->R, 2) };

    /* muka insiden: sumbu I yang paling sejajar dengan Nr, menghadap ke R */
    int k = 0; double bestAbs = -1;
    for (int j = 0; j < 3; j++) {
        double d = fabs(vdot(ix[j], Nr));
        if (d > bestAbs) { bestAbs = d; k = j; }
    }
    V3 Ni = vdot(ix[k], Nr) > 0 ? vneg(ix[k]) : ix[k];
    int u = (k + 1) % 3, v = (k + 2) % 3;
    V3 c  = vadd(I->pos, vscale(Ni, hi[k]));
    V3 eu = vscale(ix[u], hi[u]), ev = vscale(ix[v], hi[v]);
    V3 poly[CLIP_MAX], tmp[CLIP_MAX];
    poly[0] = vadd(vadd(c, eu), ev);
    poly[1] = vadd(vsub(c, eu), ev);
    poly[2] = vsub(vsub(c, eu), ev);
    poly[3] = vsub(vadd(c, eu), ev);
    int n = 4;

    /* klip terhadap 4 bidang samping muka referensi */
    for (int s = 0; s < 3 && n > 0; s++) {
        if (s == axisIdx) continue;
        for (int sg = -1; sg <= 1 && n > 0; sg += 2) {
            V3 nrm = vscale(ax[s], sg);
            double off = vdot(nrm, R->pos) + hr[s];
            n = clip_poly(poly, n, nrm, off, tmp);
            memcpy(poly, tmp, (size_t)n * sizeof(V3));
        }
    }

    double planeD = vdot(Nr, R->pos) + hr[axisIdx];
    CPt pts[CLIP_MAX], red[4];
    int m = 0;
    for (int i = 0; i < n; i++) {
        double depth = planeD - vdot(Nr, poly[i]);
        if (depth > 0) { pts[m].p = poly[i]; pts[m].depth = depth; m++; }
    }
    if (m == 0) {                                       /* cadangan numerik: titik I terdalam */
        double minProj = 1e300; V3 deepest = I->pos;
        for (int q = 0; q < 8; q++) {
            V3 p = box_vertex(I, q);
            double pr = vdot(Nr, p);
            if (pr < minProj) { minProj = pr; deepest = p; }
        }
        add_contact(w, ia, ib, deepest, L, pen);
        return;
    }
    int cnt = reduce_contacts(pts, m, Nr, red);
    for (int i = 0; i < cnt; i++)
        add_contact(w, ia, ib, vadd(red[i].p, vscale(Nr, red[i].depth * 0.5)), L, red[i].depth);
}
static void box_box(PhysWorld *w, int ia, int ib) {
    Body *A = &w->bodies[ia], *B = &w->bodies[ib];
    V3 Aa[3], Ba[3];
    for (int k = 0; k < 3; k++) { Aa[k] = axis_of(&A->R, k); Ba[k] = axis_of(&B->R, k); }
    double hA[3] = { A->size.x, A->size.y, A->size.z };
    double hB[3] = { B->size.x, B->size.y, B->size.z };
    V3 t = vsub(B->pos, A->pos);
    double best = 1e300; int bestIdx = -1; V3 bestL = V(0, 1, 0);
    /* SAT: 3 + 3 sumbu muka + 9 sumbu tepi-tepi */
    for (int i = 0; i < 15; i++) {
        V3 L;
        if (i < 3)      L = Aa[i];
        else if (i < 6) L = Ba[i - 3];
        else {
            L = vcross(Aa[(i - 6) / 3], Ba[(i - 6) % 3]);
            double l2 = vdot(L, L);
            if (l2 < 1e-8) continue;                 /* tepi sejajar */
            L = vscale(L, 1.0 / sqrt(l2));
        }
        double ra = 0, rb = 0;
        for (int k = 0; k < 3; k++) {
            ra += hA[k] * fabs(vdot(L, Aa[k]));
            rb += hB[k] * fabs(vdot(L, Ba[k]));
        }
        double dist = vdot(t, L);
        double pen = ra + rb - fabs(dist);
        if (pen < 0) return;                         /* sumbu pemisah */
        if (dist < 0) L = vneg(L);                   /* orientasikan A -> B */
        int better = (i < 6) ? (pen < best) : (pen * 1.05 + 1e-4 < best);  /* utamakan muka */
        if (better) { best = pen; bestIdx = i; bestL = L; }
    }
    if (bestIdx < 0) return;
    if (bestIdx < 3)       face_contacts(w, ia, ib, 1, bestIdx,     bestL, best);
    else if (bestIdx < 6)  face_contacts(w, ia, ib, 0, bestIdx - 3, bestL, best);
    else {                                           /* tepi-tepi */
        int ii = (bestIdx - 6) / 3, jj = (bestIdx - 6) % 3;
        V3 L = bestL, pA = A->pos, pB = B->pos;
        for (int k = 0; k < 3; k++) if (k != ii)
            pA = vadd(pA, vscale(Aa[k], (vdot(L, Aa[k]) > 0 ?  1 : -1) * hA[k]));
        for (int k = 0; k < 3; k++) if (k != jj)
            pB = vadd(pB, vscale(Ba[k], (vdot(L, Ba[k]) > 0 ? -1 :  1) * hB[k]));
        V3 d1 = Aa[ii], d2 = Ba[jj], r = vsub(pA, pB);
        double b = vdot(d1, d2), cc = vdot(d1, r), f = vdot(d2, r), den = 1.0 - b * b;
        if (den < 1e-9) den = 1e-9;
        double s = (b * f - cc) / den;
        double u = b * s + f;
        V3 c1 = vadd(pA, vscale(d1, s)), c2 = vadd(pB, vscale(d2, u));
        add_contact(w, ia, ib, vscale(vadd(c1, c2), 0.5), L, best);
    }
}
static void narrow_phase(PhysWorld *w, int a, int b) {
    Body *A = &w->bodies[a], *B = &w->bodies[b];
    switch (A->shape) {
    case PHYS_SPHERE:
        if (B->shape == PHYS_SPHERE)     sphere_sphere(w, a, b);
        else if (B->shape == PHYS_BOX)   sphere_box(w, a, b);
        else                             sphere_plane(w, a, b);
        break;
    case PHYS_BOX:
        if (B->shape == PHYS_BOX)        box_box(w, a, b);
        else if (B->shape == PHYS_PLANE) box_plane(w, a, b);
        break;
    default: break;
    }
}

/* ---- broadphase: sweep and prune sumbu X; plane diuji terpisah ---- */
static int sweep_cmp(const void *pa, const void *pb) {
    const SweepItem *a = pa, *b = pb;
    if (a->minx < b->minx) return -1;
    if (a->minx > b->minx) return 1;
    return a->idx - b->idx;                          /* deterministik */
}
/* return 1 jika ada benda dibangunkan (deteksi harus diulang) */
static int test_pair(PhysWorld *w, int i, int j) {
    Body *A = &w->bodies[i], *B = &w->bodies[j];
    if (inactive(A) && inactive(B)) return 0;
    if (!((A->category & B->mask) && (B->category & A->mask))) return 0;
    if (!aabb_overlap_m(A, B, 0.0)) return 0;
    int a = i, b = j;
    if (A->shape > B->shape || (A->shape == B->shape && i > j)) { a = j; b = i; }
    int n0 = w->ncontacts;
    narrow_phase(w, a, b);
    if (w->ncontacts > n0 && !A->isSensor && !B->isSensor) {
        if (A->sleeping && !inactive(B)) { wake_island_of(w, A); return 1; }
        if (B->sleeping && !inactive(A)) { wake_island_of(w, B); return 1; }
    }
    return 0;
}
static int detect(PhysWorld *w) {
    w->ncontacts = 0;
    SweepItem *s = w->sweep; int *planes = w->uf;
    int n = 0, np = 0;
    for (int i = 0; i < w->count; i++) {
        const Body *b = &w->bodies[i];
        if (!b->active) continue;
        if (b->shape == PHYS_PLANE) { planes[np++] = i; continue; }
        s[n].minx = b->aabbMin.x; s[n].maxx = b->aabbMax.x; s[n].idx = i; n++;
    }
    qsort(s, (size_t)n, sizeof(SweepItem), sweep_cmp);
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n && s[b].minx <= s[a].maxx; b++)
            if (test_pair(w, s[a].idx, s[b].idx)) return 1;
    for (int p = 0; p < np; p++)
        for (int a = 0; a < n; a++)
            if (test_pair(w, planes[p], s[a].idx)) return 1;
    return 0;
}

/* ---- pencocokan kontak antar substep (warm start + deteksi "begin") ---- */
static void match_contacts(PhysWorld *w) {
    for (int i = 0; i < w->cap; i++) w->head[i] = -1;
    for (int k = 0; k < w->nprev; k++) {
        int key = w->prev[k].key;
        w->nextIdx[k] = w->head[key];
        w->head[key] = k;
    }
    for (int i = 0; i < w->ncontacts; i++) {
        Contact *c = &w->contacts[i];
        const Body *A = &w->bodies[c->a];
        int pairFound = 0, best = -1; double bestD = WARM_DIST * WARM_DIST;
        for (int k = w->head[c->key]; k >= 0; k = w->nextIdx[k]) {
            Contact *o = &w->prev[k];
            if (o->ha != c->ha || o->hb != c->hb) continue;
            pairFound = 1;
            if (o->matched || c->sensor || o->sensor) continue;
            if (vdot(o->normal, c->normal) < WARM_NORMAL_DOT) continue;
            V3 pOld = vadd(A->pos, m3mul(&A->R, o->localA));   /* titik lama di pose A sekarang */
            V3 d = vsub(pOld, c->point);
            double d2 = vdot(d, d);
            if (d2 < bestD) { bestD = d2; best = k; }
        }
        c->isBegin = !pairFound;
        if (best >= 0) {
            Contact *o = &w->prev[best];
            o->matched = 1;
            c->warm = 1;
            c->warmN = o->accN;
            c->warmT = vadd(vscale(o->t1, o->accT1), vscale(o->t2, o->accT2));
        }
    }
}

/* ============================ Solver (sequential impulse) ============================ */
static inline V3 vel_at(const Body *b, V3 r) { return vadd(b->vel, vcross(b->angvel, r)); }
static double eff_mass(const Body *A, const Body *B, V3 ra, V3 rb, V3 d) {
    V3 ia = vcross(m3mul(&A->invIw, vcross(ra, d)), ra);
    V3 ib = vcross(m3mul(&B->invIw, vcross(rb, d)), rb);
    double k = A->invMass + B->invMass + vdot(d, vadd(ia, ib));
    return k > 1e-12 ? 1.0 / k : 0.0;
}
static void apply_pair_impulse(Body *A, Body *B, V3 ra, V3 rb, V3 P) {
    A->vel    = vsub(A->vel, vscale(P, A->invMass));
    A->angvel = vsub(A->angvel, m3mul(&A->invIw, vcross(ra, P)));
    B->vel    = vadd(B->vel, vscale(P, B->invMass));
    B->angvel = vadd(B->angvel, m3mul(&B->invIw, vcross(rb, P)));
}
static void prepare(PhysWorld *w, double dt) {
    for (int i = 0; i < w->ncontacts; i++) {
        Contact *c = &w->contacts[i];
        if (c->sensor) continue;
        Body *A = &w->bodies[c->a], *B = &w->bodies[c->b];
        V3 n = c->normal;
        c->ra = vsub(c->point, A->pos);
        c->rb = vsub(c->point, B->pos);
        c->t1 = (fabs(n.x) >= 0.57735) ? vnorm(V(n.y, -n.x, 0)) : vnorm(V(0, n.z, -n.y));
        c->t2 = vcross(n, c->t1);
        c->nMass  = eff_mass(A, B, c->ra, c->rb, n);
        c->t1Mass = eff_mass(A, B, c->ra, c->rb, c->t1);
        c->t2Mass = eff_mass(A, B, c->ra, c->rb, c->t2);
        c->friction = sqrt(A->friction * B->friction);
        double vn = vdot(vsub(vel_at(B, c->rb), vel_at(A, c->ra)), n);
        double e = A->restitution > B->restitution ? A->restitution : B->restitution;
        double rest = (vn < -REST_THRESHOLD) ? -e * vn : 0.0;
        double baum = (w->beta / dt) * fmax(c->depth - w->slop, 0.0);
        if (baum > SOLVER_MAX_BIAS) baum = SOLVER_MAX_BIAS;
        c->bias = rest + baum;
        if (c->warm && rest <= 0.0) {                    /* warm start (tidak untuk tumbukan memantul) */
            double maxF = c->friction * c->warmN;
            c->accN  = c->warmN;
            c->accT1 = clampd(vdot(c->warmT, c->t1), -maxF, maxF);
            c->accT2 = clampd(vdot(c->warmT, c->t2), -maxF, maxF);
            V3 P = vadd(vscale(n, c->accN), vadd(vscale(c->t1, c->accT1), vscale(c->t2, c->accT2)));
            apply_pair_impulse(A, B, c->ra, c->rb, P);
        }
    }
}
static void solve(PhysWorld *w) {
    for (int it = 0; it < w->iterations; it++) {
        for (int i = 0; i < w->ncontacts; i++) {
            Contact *c = &w->contacts[i];
            if (c->sensor) continue;
            Body *A = &w->bodies[c->a], *B = &w->bodies[c->b];
            /* gesekan dulu (kerucut Coulomb), normal terakhir supaya diprioritaskan */
            double maxF = c->friction * c->accN;
            V3 rv = vsub(vel_at(B, c->rb), vel_at(A, c->ra));
            double lam = -vdot(rv, c->t1) * c->t1Mass;
            double newAcc = clampd(c->accT1 + lam, -maxF, maxF);
            lam = newAcc - c->accT1; c->accT1 = newAcc;
            apply_pair_impulse(A, B, c->ra, c->rb, vscale(c->t1, lam));
            rv = vsub(vel_at(B, c->rb), vel_at(A, c->ra));
            lam = -vdot(rv, c->t2) * c->t2Mass;
            newAcc = clampd(c->accT2 + lam, -maxF, maxF);
            lam = newAcc - c->accT2; c->accT2 = newAcc;
            apply_pair_impulse(A, B, c->ra, c->rb, vscale(c->t2, lam));
            /* normal */
            rv = vsub(vel_at(B, c->rb), vel_at(A, c->ra));
            lam = (c->bias - vdot(rv, c->normal)) * c->nMass;
            newAcc = fmax(c->accN + lam, 0.0);
            lam = newAcc - c->accN; c->accN = newAcc;
            apply_pair_impulse(A, B, c->ra, c->rb, vscale(c->normal, lam));
        }
    }
}

/* ============================ Event & sleeping ============================ */
static void collect_events(PhysWorld *w) {
    for (int i = 0; i < w->ncontacts; i++) {
        const Contact *c = &w->contacts[i];
        if (!c->isBegin) continue;
        int found = -1;
        for (int e = 0; e < w->nevents; e++)
            if (w->events[e].a == c->ha && w->events[e].b == c->hb) { found = e; break; }
        if (found >= 0) {
            w->events[found].impulse += c->accN;
            if (c->depth > w->events[found].depth) w->events[found].depth = c->depth;
            continue;
        }
        if (w->nevents >= MAX_EVENTS) continue;
        PhysContact *t = grow_ptr(w->events, &w->ecap, w->nevents + 1, sizeof(PhysContact));
        if (!t) continue;
        w->events = t;
        PhysContact *ev = &w->events[w->nevents++];
        ev->a = c->ha; ev->b = c->hb;
        ev->point = c->point; ev->normal = c->normal;
        ev->depth = c->depth; ev->impulse = c->accN; ev->sensor = c->sensor;
    }
}
static int uf_find(int *p, int x) {
    while (p[x] != x) { p[x] = p[p[x]]; x = p[x]; }
    return x;
}
static void update_sleep(PhysWorld *w, double dt) {
    if (!w->sleepEnabled) return;
    int n = w->count;
    int *par = w->uf, *rootId = w->head; double *minT = w->ufTime;
    for (int i = 0; i < n; i++) { par[i] = i; minT[i] = 1e300; rootId[i] = 0; }
    for (int k = 0; k < w->ncontacts; k++) {
        const Contact *c = &w->contacts[k];
        if (c->sensor) continue;
        const Body *A = &w->bodies[c->a], *B = &w->bodies[c->b];
        if (A->invMass > 0 && B->invMass > 0 && !A->sleeping && !B->sleeping) {
            int ra = uf_find(par, c->a), rb = uf_find(par, c->b);
            if (ra != rb) par[ra] = rb;
        }
    }
    for (int i = 0; i < n; i++) {
        Body *b = &w->bodies[i];
        if (!b->active || b->invMass == 0 || b->sleeping) continue;
        if (b->noSleep || vdot(b->vel, b->vel) > w->sleepLin2 ||
            vdot(b->angvel, b->angvel) > w->sleepAng2) b->sleepTime = 0;
        else b->sleepTime += dt;
        int r = uf_find(par, i);
        if (b->sleepTime < minT[r]) minT[r] = b->sleepTime;
    }
    for (int i = 0; i < n; i++) {
        Body *b = &w->bodies[i];
        if (!b->active || b->invMass == 0 || b->sleeping) continue;
        int r = uf_find(par, i);
        if (minT[r] < w->sleepTime) continue;
        if (!rootId[r]) {
            rootId[r] = (int)w->nextIsland++;
            if (w->nextIsland > 0x7FFFFFFFu) w->nextIsland = 1;
        }
        b->sleeping = 1; b->islandId = (unsigned)rootId[r];
        b->vel = b->angvel = V(0, 0, 0);
        b->prevPos = b->pos; b->prevRot = b->rot;
    }
}

/* ============================ Langkah simulasi ============================ */
static int ensure_scratch(PhysWorld *w) {
    if (w->scap < w->cap) {
        int nc = w->cap;
        SweepItem *s = PHYS_REALLOC(w->sweep, (size_t)nc * sizeof *s);   if (!s) return 0; w->sweep = s;
        int *h = PHYS_REALLOC(w->head, (size_t)nc * sizeof *h);          if (!h) return 0; w->head = h;
        int *u = PHYS_REALLOC(w->uf, (size_t)nc * sizeof *u);            if (!u) return 0; w->uf = u;
        double *t = PHYS_REALLOC(w->ufTime, (size_t)nc * sizeof *t);     if (!t) return 0; w->ufTime = t;
        w->scap = nc;
    }
    if (w->ncap < w->nprev) {
        int *nx = grow_ptr(w->nextIdx, &w->ncap, w->nprev, sizeof(int));
        if (!nx) return 0;
        w->nextIdx = nx;
    }
    return 1;
}
static void substep(PhysWorld *w, double dt) {
    /* kontak substep lalu -> prev (untuk warm start) */
    { Contact *t = w->prev; w->prev = w->contacts; w->contacts = t;
      int tc = w->pcap; w->pcap = w->ccap; w->ccap = tc;
      w->nprev = w->ncontacts; w->ncontacts = 0; }
    if (!ensure_scratch(w)) { w->nprev = 0; return; }

    for (int guard = 0; guard <= w->count && detect(w); guard++) { }   /* ulang jika ada yang dibangunkan */
    match_contacts(w);

    for (int i = 0; i < w->count; i++) {
        Body *b = &w->bodies[i];
        if (!b->active || b->invMass == 0 || b->sleeping) continue;
        V3 acc = vadd(w->gravity, vscale(b->force, b->invMass));
        b->vel = vadd(b->vel, vscale(acc, dt));
        b->angvel = vadd(b->angvel, vscale(m3mul(&b->invIw, b->torque), dt));
        b->vel    = vscale(b->vel,    1.0 / (1.0 + b->linDamp * dt));
        b->angvel = vscale(b->angvel, 1.0 / (1.0 + b->angDamp * dt));
    }
    prepare(w, dt);
    solve(w);
    for (int i = 0; i < w->count; i++) {
        Body *b = &w->bodies[i];
        if (!b->active || b->invMass == 0 || b->sleeping) continue;
        /* batas kecepatan + penjaga NaN */
        double ls = vlen(b->vel), as = vlen(b->angvel);
        if (!(ls <= w->maxLin)) b->vel = vfinite(b->vel) ? vscale(b->vel, w->maxLin / ls) : V(0, 0, 0);
        if (!(as <= w->maxAng)) b->angvel = vfinite(b->angvel) ? vscale(b->angvel, w->maxAng / as) : V(0, 0, 0);
        b->prevPos = b->pos; b->prevRot = b->rot;
        b->pos = vadd(b->pos, vscale(b->vel, dt));
        Q4 wq = { b->angvel.x, b->angvel.y, b->angvel.z, 0 };
        Q4 dq = qmul(wq, b->rot);
        b->rot.x += 0.5 * dt * dq.x; b->rot.y += 0.5 * dt * dq.y;
        b->rot.z += 0.5 * dt * dq.z; b->rot.w += 0.5 * dt * dq.w;
        b->rot = qnorm(b->rot);
        if (!vfinite(b->pos)) {
            b->pos = V(0, 0, 0); b->vel = b->angvel = V(0, 0, 0);
            b->rot = phys_quat_identity(); b->prevPos = b->pos; b->prevRot = b->rot;
        }
        refresh(b);
    }
    collect_events(w);
    update_sleep(w, dt);
}
int phys_world_step(PhysWorld *w, double dt) {
    if (!w) return 0;
    if (!(dt > 0) || !isfinite(dt)) dt = 0;
    w->accumulator += dt;
    if (w->accumulator >= w->fixedDt) w->nevents = 0;       /* event dihitung per step */
    int n = 0;
    while (w->accumulator >= w->fixedDt && n < w->maxSubsteps) {
        substep(w, w->fixedDt);
        w->accumulator -= w->fixedDt;
        n++;
    }
    if (w->accumulator >= w->fixedDt) w->accumulator = 0;   /* hindari spiral of death */
    if (n > 0)
        for (int i = 0; i < w->count; i++)
            w->bodies[i].force = w->bodies[i].torque = V(0, 0, 0);
    return n;
}

/* ============================ Query ============================ */
int phys_world_contact_count(const PhysWorld *w) { return w ? w->ncontacts : 0; }
int phys_world_get_contact(const PhysWorld *w, int i, PhysContact *out) {
    if (!w || !out || i < 0 || i >= w->ncontacts) return 0;
    const Contact *c = &w->contacts[i];
    out->a = c->ha; out->b = c->hb;
    out->point = c->point; out->normal = c->normal;
    out->depth = c->depth; out->impulse = c->accN; out->sensor = c->sensor;
    return 1;
}
int phys_world_event_count(const PhysWorld *w) { return w ? w->nevents : 0; }
int phys_world_get_event(const PhysWorld *w, int i, PhysContactEvent *out) {
    if (!w || !out || i < 0 || i >= w->nevents) return 0;
    *out = w->events[i];
    return 1;
}

int phys_world_raycast_ex(const PhysWorld *w, PVec3 o, PVec3 dir, double maxDist,
                          unsigned int mask, PhysBody ignore, PhysRayHit *out) {
    if (!w || !out || !vfinite(o) || !vfinite(dir) || !(maxDist > 0)) return 0;
    double len = vlen(dir);
    if (!(len > 1e-12)) return 0;
    V3 d = vscale(dir, 1.0 / len);
    double bestT = maxDist;
    int hit = 0;
    for (int i = 0; i < w->count; i++) {
        const Body *b = &w->bodies[i];
        if (!b->active || b->isSensor || !(b->category & mask)) continue;
        if (ignore && make_handle(w, i) == ignore) continue;
        double t = 0; V3 n = V(0, 0, 0); int ok = 0;
        switch (b->shape) {
        case PHYS_SPHERE: {
            V3 oc = vsub(o, b->pos);
            double bb = vdot(oc, d), cc = vdot(oc, oc) - b->size.x * b->size.x;
            double disc = bb * bb - cc;
            if (disc >= 0) {
                t = -bb - sqrt(disc);
                if (t >= 0) { ok = 1; n = vnorm(vsub(vadd(o, vscale(d, t)), b->pos)); }
            }
        } break;
        case PHYS_PLANE: {
            V3 np = axis_of(&b->R, 1);
            double den = vdot(np, d);
            if (fabs(den) > 1e-12) {
                t = vdot(np, vsub(b->pos, o)) / den;
                if (t >= 0) { ok = 1; n = den < 0 ? np : vneg(np); }
            }
        } break;
        case PHYS_BOX: {
            V3 lo = m3mulT(&b->R, vsub(o, b->pos)), ld = m3mulT(&b->R, d);
            double lov[3] = { lo.x, lo.y, lo.z }, ldv[3] = { ld.x, ld.y, ld.z };
            double h[3] = { b->size.x, b->size.y, b->size.z };
            double tmin = -1e300, tmax = 1e300, sg = 0; int ax = -1, miss = 0;
            for (int k = 0; k < 3; k++) {
                if (fabs(ldv[k]) < 1e-12) {
                    if (fabs(lov[k]) > h[k]) { miss = 1; break; }
                } else {
                    double t1 = (-h[k] - lov[k]) / ldv[k], t2 = (h[k] - lov[k]) / ldv[k], s = -1;
                    if (t1 > t2) { double tmp = t1; t1 = t2; t2 = tmp; s = 1; }
                    if (t1 > tmin) { tmin = t1; ax = k; sg = s; }
                    if (t2 < tmax) tmax = t2;
                    if (tmin > tmax) { miss = 1; break; }
                }
            }
            if (!miss && ax >= 0 && tmin >= 0) {
                t = tmin; ok = 1;
                double nl[3] = { 0, 0, 0 }; nl[ax] = sg;
                n = m3mul(&b->R, V(nl[0], nl[1], nl[2]));
            }
        } break;
        }
        if (ok && t <= bestT) {
            bestT = t; hit = 1;
            out->body = make_handle(w, i);
            out->distance = t;
            out->point = vadd(o, vscale(d, t));
            out->normal = n;
        }
    }
    return hit;
}
int phys_world_raycast(const PhysWorld *w, PVec3 o, PVec3 dir, double maxDist, PhysRayHit *out) {
    return phys_world_raycast_ex(w, o, dir, maxDist, PHYS_ALL_MASK, 0, out);
}

int phys_world_overlap_sphere(const PhysWorld *w, PVec3 c, double r, unsigned int mask,
                              PhysBody *out, int max_out) {
    if (!w || !out || max_out <= 0 || !vfinite(c) || !(r >= 0)) return 0;
    int n = 0;
    for (int i = 0; i < w->count && n < max_out; i++) {
        const Body *b = &w->bodies[i];
        if (!b->active || !(b->category & mask)) continue;
        int hit = 0;
        switch (b->shape) {
        case PHYS_SPHERE: {
            V3 d = vsub(c, b->pos); double rr = r + b->size.x;
            hit = vdot(d, d) < rr * rr;
        } break;
        case PHYS_PLANE:
            hit = vdot(axis_of(&b->R, 1), vsub(c, b->pos)) < r;
            break;
        case PHYS_BOX: {
            V3 l = m3mulT(&b->R, vsub(c, b->pos)), h = b->size;
            V3 cl = V(clampd(l.x, -h.x, h.x), clampd(l.y, -h.y, h.y), clampd(l.z, -h.z, h.z));
            V3 d = vsub(l, cl);
            hit = vdot(d, d) < r * r || (d.x == 0 && d.y == 0 && d.z == 0);
        } break;
        }
        if (hit) out[n++] = make_handle(w, i);
    }
    return n;
}
