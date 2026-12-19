/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Frame interpolation for displays that refresh faster than the 60 Hz
 * simulation.
 *
 * gm_801A4D34 runs a tick and then, before that tick's own ("canonical")
 * render, calls pc_interp_present_extras. Each extra frame blends every joint
 * (relative to its parent) and every screen camera between what the previous
 * canonical render drew and what this tick produced, renders, presents, and
 * then puts back the whole simulation state the tick left: the same regions a
 * rollback snapshot covers (pc_state_scratch_take/restore). Melee's renders
 * write state the simulation reads later -- fighter screen visibility, the
 * magnifier, shadows, particle spawns and the RNG they draw from -- so only
 * the canonical render may keep its writes, and it runs exactly as it would
 * with interpolation off.
 *
 * The price is display latency. An extra frame shows a moment between the
 * last two ticks, so the canonical frame is held (pc_vi_hold_present) until
 * a period after its tick's point on the tick grid: the newest tick reaches
 * the screen up to one tick later than without interpolation. Input sampling
 * and the simulation are unchanged.
 */
#include "compat.h"
#include "pc/interp.h"
#include "pc/launcher.h"
#include "pc/net.h"
#include "pc/pc.h"
#include "pc/slp.h"

#include <aurora/aurora.h>
#include <dolphin/ar.h>
#include <dolphin/dvd.h>
#include <dolphin/gx.h>
#include <dolphin/mtx.h>
#include <melee/lb/lbmthp.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/gobj.h>
#include <sysdolphin/baselib/initialize.h>
#include <sysdolphin/baselib/jobj.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wscalar-storage-order" /* disc-struct unions in lb/types.h */
#include <melee/ft/fighter.h>
#include <melee/ft/forward.h>
#include <melee/ft/inlines.h>
#pragma GCC diagnostic pop

#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_EXTRAS 8
/* Farther than this in one tick is a teleport, a respawn or a reused
 * address, never motion worth drawing in between. */
#define SNAP_DIST2 (60.0f * 60.0f)
/* cos(45 deg): quaternions that far apart are 90 degrees of turn in one
 * tick, e.g. a fighter's instant turnaround. */
#define SNAP_QUAT_DOT 0.70710678f
#define CAM_MAX 48
#define MARGIN_NS 500000ull
#define PI_F 3.14159265f
/* An extra frame whose next aurora frame took this much longer than a
 * refresh to open: the display or the GPU is not taking presents at the
 * rate they are being made. */
#define STALL_SLACK_NS 2000000ull
#define BACKOFF_MIN_NS 2000000000ull
#define BACKOFF_MAX_NS 32000000000ull
#define IO_SETTLE_NS 2000000000ull

typedef enum {
    MODE_IDLE,
    MODE_CANON,
    MODE_EXTRA,
} InterpMode;

static InterpMode s_mode;
static float s_alpha;
static bool s_prev_valid;
/* A restore failed: off for the rest of the session. */
static bool s_disabled;
/* Disc or ARAM I/O started inside an extra frame: off for the scene. */
static bool s_scene_stopped;
/* Simulation ticks since the last canonical render. */
static int s_ticks;
/* Where the newest tick sits on the 60 Hz grid the ticks keep, in
 * pc_monotonic_ns time. A tick starts when the game's pad alarm fires, on
 * that alarm's own grid, which can sit anywhere up to a period after the
 * frame boundary's; the frames in between are timed from here. */
static uint64_t s_grid_ns;
/* Extra frames are suspended until then, after a stall. */
static uint64_t s_resume_ns;
static uint64_t s_backoff_ns = BACKOFF_MIN_NS;

/* ---- joints ------------------------------------------------------------- */

#define TOMBSTONE ((const void*)(uintptr_t)1)

typedef struct {
    const void* key;
    Mtx mtx;
    float rotz;
} JRec;

/* World matrices the last canonical render drew, by joint address. Lives in
 * malloc'd memory: nothing here may be part of the snapshot regions. */
static JRec* s_tab;
static uint32_t s_tab_cap;

static uint32_t ptr_hash(const void* p) {
    uint64_t x = (uint64_t)(uintptr_t)p;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    return (uint32_t)x;
}

static JRec* tab_find(const void* key) {
    if (s_tab_cap == 0)
        return NULL;
    uint32_t mask = s_tab_cap - 1;
    uint32_t i = ptr_hash(key) & mask;
    for (uint32_t n = 0; n < s_tab_cap; n++, i = (i + 1) & mask) {
        if (s_tab[i].key == NULL)
            return NULL;
        if (s_tab[i].key == key)
            return &s_tab[i];
    }
    return NULL;
}

static bool tab_reset(uint32_t entries) {
    uint32_t cap = s_tab_cap != 0 ? s_tab_cap : 4096;
    while (cap < entries * 2)
        cap *= 2;
    if (cap != s_tab_cap) {
        JRec* t = realloc(s_tab, cap * sizeof *t);
        if (t == NULL)
            return false;
        s_tab = t;
        s_tab_cap = cap;
    }
    for (uint32_t i = 0; i < s_tab_cap; i++)
        s_tab[i].key = NULL;
    return true;
}

/* Only after tab_reset sized the table for every entry that follows. */
static void tab_put(const void* key, Mtx m, float rotz) {
    uint32_t mask = s_tab_cap - 1;
    for (uint32_t i = ptr_hash(key) & mask;; i = (i + 1) & mask) {
        if (s_tab[i].key == NULL || s_tab[i].key == key) {
            s_tab[i].key = key;
            memcpy(s_tab[i].mtx, m, sizeof(Mtx));
            s_tab[i].rotz = rotz;
            return;
        }
    }
}

typedef struct {
    HSD_JObj* jobj;
    /* Index of the parent's entry, or -1 when the joint is blended in world
     * space: a tree root, or a matrix that does not follow its parent. */
    int parent;
} Walked;

static Walked* s_walk;
static int s_walk_n, s_walk_cap;

static bool walk_push(HSD_JObj* j, int parent) {
    if (s_walk_n == s_walk_cap) {
        int cap = s_walk_cap != 0 ? s_walk_cap * 2 : 4096;
        Walked* w = realloc(s_walk, (size_t)cap * sizeof *w);
        if (w == NULL)
            return false;
        s_walk = w;
        s_walk_cap = cap;
    }
    s_walk[s_walk_n].jobj = j;
    s_walk[s_walk_n].parent = parent;
    s_walk_n++;
    return true;
}

/* Pre-order, so a parent's entry always comes before its children's. An
 * instance's child tree is shared and drawn relative to the instance joint,
 * so the shared tree itself is left alone. */
static void walk_jobj(HSD_JObj* j, int parent, int depth) {
    if (j->flags & (JOBJ_MTX_INDEP_PARENT | JOBJ_USER_DEF_MTX))
        parent = -1;
    const int self = s_walk_n;
    if (!walk_push(j, parent))
        return;
    if ((j->flags & JOBJ_INSTANCE) || depth >= 64)
        return;
    for (HSD_JObj* c = j->child; c != NULL; c = c->next)
        walk_jobj(c, self, depth + 1);
}

/* Every joint tree hanging off a GObj that is linked for drawing, and the
 * fighters' entry platforms, which their fighter draws but no GObj owns.
 * Class 4 is not enough to know a fighter: menus create their own objects in
 * class 4 with user data of another type. Only a fighter's user data is
 * released by Fighter_Unload_8006DABC. */
static void walk_all(void) {
    s_walk_n = 0;
    if (HSD_GObjGXLinkHead == NULL)
        return;
    for (int i = 0; i <= HSD_GObjLibInitData.gx_link_max; i++) {
        for (HSD_GObj* g = HSD_GObjGXLinkHead[i]; g != NULL; g = g->next_gx) {
            if (g->obj_kind == HSD_GObj_JObjKind && g->hsd_obj != NULL)
                walk_jobj(g->hsd_obj, -1, 0);
            if (g->user_data_remove_func == Fighter_Unload_8006DABC && g->user_data != NULL) {
                HSD_JObj* platform = GET_FIGHTER(g)->x20A0_accessory;
                if (platform != NULL)
                    walk_jobj(platform, -1, 0);
            }
        }
    }
}

typedef struct {
    HSD_JObj* jobj;
    const JRec* prev; /* NULL: the last canonical render did not draw it */
    int parent;
    signed char inv_cur, inv_prev; /* 0 not computed yet, 1 valid, -1 singular */
    Mtx cur;
    Mtx icur, iprev;
} Work;

static Work* s_work;
static int s_work_n, s_work_cap;

static void prepare_work(void) {
    walk_all();
    s_work_n = 0;
    if (s_work_cap < s_walk_n) {
        Work* w = realloc(s_work, (size_t)s_walk_n * sizeof *w);
        if (w == NULL)
            return;
        s_work = w;
        s_work_cap = s_walk_n;
    }
    for (int i = 0; i < s_walk_n; i++) {
        Work* w = &s_work[i];
        w->jobj = s_walk[i].jobj;
        w->prev = tab_find(w->jobj);
        w->parent = s_walk[i].parent;
        w->inv_cur = 0;
        w->inv_prev = 0;
    }
    s_work_n = s_walk_n;
}

static float dot3(const float* a, const float* b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* m's 3x3 part as rotation q (x, y, z, w) times per-axis scale s. False
 * when an axis is degenerate or the axes are not orthogonal (shear). */
static bool decompose(const Mtx m, float q[4], float s[3]) {
    float c[3][3];
    for (int k = 0; k < 3; k++) {
        float x = m[0][k], y = m[1][k], z = m[2][k];
        float len = sqrtf(x * x + y * y + z * z);
        if (!(len > 1e-6f))
            return false;
        c[k][0] = x / len;
        c[k][1] = y / len;
        c[k][2] = z / len;
        s[k] = len;
    }
    if (fabsf(dot3(c[0], c[1])) > 0.02f || fabsf(dot3(c[0], c[2])) > 0.02f ||
        fabsf(dot3(c[1], c[2])) > 0.02f)
    {
        return false;
    }
    float det = c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) +
                c[0][1] * (c[1][2] * c[2][0] - c[1][0] * c[2][2]) +
                c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0]);
    if (det < 0) {
        c[0][0] = -c[0][0];
        c[0][1] = -c[0][1];
        c[0][2] = -c[0][2];
        s[0] = -s[0];
    }
    float r00 = c[0][0], r01 = c[1][0], r02 = c[2][0];
    float r10 = c[0][1], r11 = c[1][1], r12 = c[2][1];
    float r20 = c[0][2], r21 = c[1][2], r22 = c[2][2];
    float tr = r00 + r11 + r22;
    if (tr > 0) {
        float S = sqrtf(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * S;
        q[0] = (r21 - r12) / S;
        q[1] = (r02 - r20) / S;
        q[2] = (r10 - r01) / S;
    } else if (r00 > r11 && r00 > r22) {
        float S = sqrtf(1.0f + r00 - r11 - r22) * 2.0f;
        q[3] = (r21 - r12) / S;
        q[0] = 0.25f * S;
        q[1] = (r01 + r10) / S;
        q[2] = (r02 + r20) / S;
    } else if (r11 > r22) {
        float S = sqrtf(1.0f + r11 - r00 - r22) * 2.0f;
        q[3] = (r02 - r20) / S;
        q[0] = (r01 + r10) / S;
        q[1] = 0.25f * S;
        q[2] = (r12 + r21) / S;
    } else {
        float S = sqrtf(1.0f + r22 - r00 - r11) * 2.0f;
        q[3] = (r10 - r01) / S;
        q[0] = (r02 + r20) / S;
        q[1] = (r12 + r21) / S;
        q[2] = 0.25f * S;
    }
    return true;
}

static void compose(const float q[4], const float s[3], Mtx out) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[3][3] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
        {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
        {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)},
    };
    for (int row = 0; row < 3; row++) {
        for (int k = 0; k < 3; k++)
            out[row][k] = r[row][k] * s[k];
    }
}

static bool normalize4(float q[4]) {
    float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(len > 1e-6f))
        return false;
    for (int k = 0; k < 4; k++)
        q[k] /= len;
    return true;
}

/* out's 3x3 part = a's blended toward b's by t; false when that is a cut.
 * Whatever decompose leaves out (a little shear) is carried as a residual,
 * so t = 0 and t = 1 give a and b exactly. */
static bool blend3x3(const Mtx a, const Mtx b, float t, Mtx out) {
    float qa[4], sa[3], qb[4], sb[3];
    if (decompose(a, qa, sa) && decompose(b, qb, sb) && normalize4(qa) && normalize4(qb)) {
        for (int k = 0; k < 3; k++) {
            if (!(sa[k] * sb[k] > 0))
                return false;
            float ratio = sb[k] / sa[k];
            if (ratio > 2.0f || ratio < 0.5f)
                return false;
        }
        Mtx ra, rb;
        compose(qa, sa, ra);
        compose(qb, sb, rb);
        float d = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
        if (d < 0) {
            d = -d;
            for (int k = 0; k < 4; k++)
                qb[k] = -qb[k];
        }
        if (d < SNAP_QUAT_DOT)
            return false;
        float q[4], s[3];
        for (int k = 0; k < 4; k++)
            q[k] = qa[k] + (qb[k] - qa[k]) * t;
        if (!normalize4(q))
            return false;
        for (int k = 0; k < 3; k++)
            s[k] = sa[k] + (sb[k] - sa[k]) * t;
        compose(q, s, out);
        for (int row = 0; row < 3; row++) {
            for (int k = 0; k < 3; k++)
                out[row][k] += (a[row][k] - ra[row][k]) * (1.0f - t) + (b[row][k] - rb[row][k]) * t;
        }
        return true;
    }
    float diff = 0, mag = 0;
    for (int row = 0; row < 3; row++) {
        for (int k = 0; k < 3; k++) {
            float e = b[row][k] - a[row][k];
            diff += e * e;
            mag += b[row][k] * b[row][k];
        }
    }
    if (diff > 0.05f * mag)
        return false;
    for (int row = 0; row < 3; row++) {
        for (int k = 0; k < 3; k++)
            out[row][k] = a[row][k] + (b[row][k] - a[row][k]) * t;
    }
    return true;
}

typedef enum {
    BLEND_FULL,
    BLEND_MOVE, /* turn or scale is a cut: b's, only the position moves */
    BLEND_NONE, /* teleport: b */
} BlendKind;

/* out = a blended toward b by t; out must not be a or b. */
static BlendKind blend(const Mtx a, const Mtx b, float t, Mtx out) {
    if (memcmp(a, b, sizeof(Mtx)) == 0) {
        memcpy(out, b, sizeof(Mtx));
        return BLEND_FULL;
    }
    float d0 = b[0][3] - a[0][3];
    float d1 = b[1][3] - a[1][3];
    float d2 = b[2][3] - a[2][3];
    if (d0 * d0 + d1 * d1 + d2 * d2 > SNAP_DIST2) {
        memcpy(out, b, sizeof(Mtx));
        return BLEND_NONE;
    }
    BlendKind kind = BLEND_FULL;
    if (!blend3x3(a, b, t, out)) {
        for (int row = 0; row < 3; row++) {
            for (int k = 0; k < 3; k++)
                out[row][k] = b[row][k];
        }
        kind = BLEND_MOVE;
    }
    out[0][3] = a[0][3] + d0 * t;
    out[1][3] = a[1][3] + d1 * t;
    out[2][3] = a[2][3] + d2 * t;
    return kind;
}

static float wrap_pi(float a) {
    a = fmodf(a, 2.0f * PI_F);
    if (a > PI_F)
        a -= 2.0f * PI_F;
    else if (a < -PI_F)
        a += 2.0f * PI_F;
    return a;
}

/* The parent's inverse world matrix, this tick's or the last canonical
 * render's, computed at most once per extra frame. */
static MtxPtr parent_inverse(Work* p, bool prev) {
    signed char* state = prev ? &p->inv_prev : &p->inv_cur;
    MtxPtr inv = prev ? p->iprev : p->icur;
    if (*state == 0) {
        bool ok = prev ? p->prev != NULL && PSMTXInverse(p->prev->mtx, inv) != 0 :
                         PSMTXInverse(p->cur, inv) != 0;
        *state = ok ? 1 : -1;
    }
    return *state > 0 ? inv : NULL;
}

static uint32_t s_joints_blended, s_joints_cut;

static void count_blend(BlendKind kind) {
    if (kind == BLEND_FULL)
        s_joints_blended++;
    else
        s_joints_cut++;
}

/* Bring every joint up to date the way the render would and keep that, then
 * overwrite the world matrices with the blend. A tree root is blended in
 * world space. Every other joint blends its transform relative to its
 * parent and is rebuilt on the parent's blended matrix, so a cut snaps the
 * joint's own motion but never detaches it, and limbs turn on arcs rather
 * than chords. A joint the last canonical render did not draw follows its
 * parent as the tick placed it. */
static void apply_joints(float t) {
    for (int i = 0; i < s_work_n; i++)
        HSD_JObjSetupMatrix(s_work[i].jobj);
    for (int i = 0; i < s_work_n; i++)
        memcpy(s_work[i].cur, s_work[i].jobj->mtx, sizeof(Mtx));
    for (int i = 0; i < s_work_n; i++) {
        Work* w = &s_work[i];
        HSD_JObj* j = w->jobj;
        if (w->parent < 0) {
            if (w->prev != NULL)
                count_blend(blend(w->prev->mtx, w->cur, t, j->mtx));
        } else {
            Work* p = &s_work[w->parent];
            MtxPtr icur = parent_inverse(p, false);
            if (icur == NULL)
                continue;
            Mtx local, shown;
            PSMTXConcat(icur, w->cur, local);
            MtxPtr iprev = w->prev != NULL ? parent_inverse(p, true) : NULL;
            if (iprev != NULL) {
                Mtx lprev;
                PSMTXConcat(iprev, w->prev->mtx, lprev);
                count_blend(blend(lprev, local, t, shown));
            } else {
                memcpy(shown, local, sizeof(Mtx));
            }
            PSMTXConcat(p->jobj->mtx, shown, j->mtx);
        }
        /* A roll billboard takes its spin from the local rotate.z at draw
         * time, not from the matrix. */
        if (w->prev != NULL && (j->flags & JOBJ_BILLBOARD_FIELD) == JOBJ_RBILLBOARD &&
            !(j->flags & JOBJ_USE_QUATERNION))
        {
            float d = wrap_pi(j->rotate.z - w->prev->rotz);
            if (fabsf(d) <= 0.5f * PI_F)
                j->rotate.z -= d * (1.0f - t);
        }
    }
}

/* ---- cameras ------------------------------------------------------------ */

typedef struct {
    const HSD_CObj* key;
    int occurrence;
    Vec3 eye, interest, up;
    float roll;
    bool has_up;
    u8 projection;
    float param[4];
    float nearz, farz;
} CRec;

static CRec s_cam_prev[CAM_MAX], s_cam_next[CAM_MAX];
static int s_cam_prev_n, s_cam_next_n;

/* How often each camera has been used in the render under way: one camera
 * can be set up more than once per frame. */
static const HSD_CObj* s_occ_key[CAM_MAX];
static int s_occ_count[CAM_MAX];
static int s_occ_n;

/* pc_interp_cobj_subject: a named use of a camera, kept apart from the
 * counted ones. */
#define OCC_SUBJECT 0x10000
static const HSD_CObj* s_subject_cobj;
static int s_subject;

/* Each camera blended in the extra frame under way: the tick's values and
 * the ones it was left showing. A camera copied from a blended one, or one
 * set up again, is turned back into tick values before it is blended, so
 * nothing is blended twice. */
typedef struct {
    CRec tick, shown;
} CBlend;

static CBlend s_cblend[CAM_MAX];
static int s_cblend_n;

static int next_occurrence(const HSD_CObj* c) {
    for (int i = 0; i < s_occ_n; i++) {
        if (s_occ_key[i] == c)
            return s_occ_count[i]++;
    }
    if (s_occ_n == CAM_MAX)
        return -1;
    s_occ_key[s_occ_n] = c;
    s_occ_count[s_occ_n] = 1;
    s_occ_n++;
    return 0;
}

static void cam_read(HSD_CObj* c, CRec* r) {
    HSD_CObjGetEyePosition(c, &r->eye);
    HSD_CObjGetInterest(c, &r->interest);
    r->has_up = (c->flags & 1) != 0;
    if (r->has_up)
        r->up = c->u.up;
    else
        r->roll = c->u.roll;
    r->projection = c->projection_type;
    memcpy(r->param, &c->projection_param, sizeof r->param);
    r->nearz = c->near;
    r->farz = c->far;
}

static bool same_bits(const void* a, const void* b, size_t n) {
    return memcmp(a, b, n) == 0;
}

/* cur came from a camera already blended in this frame: put back the tick's
 * values wherever cur still holds what that blend left. */
static void untangle(CRec* cur) {
    for (int i = 0; i < s_cblend_n; i++) {
        const CBlend* b = &s_cblend[i];
        if (!same_bits(&cur->eye, &b->shown.eye, sizeof cur->eye) ||
            !same_bits(&cur->interest, &b->shown.interest, sizeof cur->interest))
        {
            continue;
        }
        cur->eye = b->tick.eye;
        cur->interest = b->tick.interest;
        for (int k = 0; k < 4; k++) {
            if (same_bits(&cur->param[k], &b->shown.param[k], sizeof(float)))
                cur->param[k] = b->tick.param[k];
        }
        if (same_bits(&cur->nearz, &b->shown.nearz, sizeof(float)))
            cur->nearz = b->tick.nearz;
        if (same_bits(&cur->farz, &b->shown.farz, sizeof(float)))
            cur->farz = b->tick.farz;
        if (cur->has_up && b->shown.has_up && same_bits(&cur->up, &b->shown.up, sizeof cur->up))
            cur->up = b->tick.up;
        if (!cur->has_up && !b->shown.has_up &&
            same_bits(&cur->roll, &b->shown.roll, sizeof(float)))
        {
            cur->roll = b->tick.roll;
        }
        return;
    }
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static Vec3 lerp3(const Vec3* a, const Vec3* b, float t) {
    Vec3 v = {lerpf(a->x, b->x, t), lerpf(a->y, b->y, t), lerpf(a->z, b->z, t)};
    return v;
}

static float dist3(const Vec3* a, const Vec3* b) {
    float x = a->x - b->x, y = a->y - b->y, z = a->z - b->z;
    return sqrtf(x * x + y * y + z * z);
}

void pc_interp_cobj_subject(HSD_CObj* cobj, int subject) {
    s_subject_cobj = cobj;
    s_subject = subject;
}

void pc_interp_camera_cut(void) {
    s_cam_prev_n = 0;
}

void pc_interp_cobj_blend(HSD_CObj* c) {
    const bool tagged = c != NULL && c == s_subject_cobj;
    const int subject = s_subject;
    if (tagged)
        s_subject_cobj = NULL;
    /* flags & 2: the view matrix is the caller's, not eye and interest. */
    if (s_mode == MODE_IDLE || c == NULL || (c->flags & 2) || c->eyepos == NULL ||
        c->interest == NULL)
    {
        return;
    }
    const int occ = tagged ? OCC_SUBJECT + subject : next_occurrence(c);
    if (occ < 0)
        return;
    if (s_mode == MODE_CANON) {
        if (s_cam_next_n < CAM_MAX) {
            CRec* r = &s_cam_next[s_cam_next_n++];
            cam_read(c, r);
            r->key = c;
            r->occurrence = occ;
        }
        return;
    }
    const CRec* p = NULL;
    for (int i = 0; i < s_cam_prev_n; i++) {
        if (s_cam_prev[i].key == c && s_cam_prev[i].occurrence == occ) {
            p = &s_cam_prev[i];
            break;
        }
    }
    if (p == NULL)
        return;
    CRec cur;
    cam_read(c, &cur);
    untangle(&cur);
    if (cur.projection != p->projection || cur.has_up != p->has_up)
        return;
    /* A cut moves the camera by a large part of its own viewing distance. */
    float limit = 0.5f * dist3(&cur.eye, &cur.interest) + 1.0f;
    if (dist3(&cur.eye, &p->eye) > limit || dist3(&cur.interest, &p->interest) > limit)
        return;
    if (cur.projection == PROJ_PERSPECTIVE && fabsf(cur.param[0] - p->param[0]) > 30.0f)
        return;
    const float t = s_alpha;
    Vec3 eye = lerp3(&p->eye, &cur.eye, t);
    Vec3 interest = lerp3(&p->interest, &cur.interest, t);
    HSD_CObjSetEyePosition(c, &eye);
    HSD_CObjSetInterest(c, &interest);
    if (cur.has_up) {
        Vec3 up = lerp3(&p->up, &cur.up, t);
        HSD_CObjSetUpVector(c, &up);
    } else {
        HSD_CObjSetRoll(c, p->roll + wrap_pi(cur.roll - p->roll) * t);
    }
    if (cur.projection == PROJ_PERSPECTIVE) {
        c->projection_param.perspective.fov = lerpf(p->param[0], cur.param[0], t);
    } else {
        float v[4];
        for (int k = 0; k < 4; k++)
            v[k] = lerpf(p->param[k], cur.param[k], t);
        memcpy(&c->projection_param, v, sizeof v);
    }
    c->near = lerpf(p->nearz, cur.nearz, t);
    c->far = lerpf(p->farz, cur.farz, t);
    if (s_cblend_n < CAM_MAX) {
        CBlend* b = &s_cblend[s_cblend_n++];
        b->tick = cur;
        cam_read(c, &b->shown);
    }
}

/* ---- pacing ------------------------------------------------------------- */

static bool interp_on(void) {
    return !s_disabled && pc_is_interp_enabled();
}

/* One display refresh, rechecked once a second in case the window moved to
 * another monitor. MELEE_INTERP_HZ=<hz> overrides the display's rate. An
 * unknown rate counts as no faster than the simulation: no extra frames. */
static uint64_t present_slot_ns(void) {
    static uint64_t checked_ns;
    static uint64_t slot_ns;
    uint64_t now = pc_monotonic_ns();
    if (slot_ns == 0 || now - checked_ns > 1000000000ull) {
        checked_ns = now;
        float hz = 0;
        const char* env = getenv("MELEE_INTERP_HZ");
        if (env != NULL)
            hz = (float)atof(env);
        if (!(hz > 0)) {
            SDL_Window* w = aurora_get_window();
            SDL_DisplayID d = w != NULL ? SDL_GetDisplayForWindow(w) : 0;
            const SDL_DisplayMode* m = d != 0 ? SDL_GetCurrentDisplayMode(d) : NULL;
            hz = m != NULL ? m->refresh_rate : 0;
        }
        if (hz > 1000)
            hz = 1000;
        slot_ns = hz > 0 ? (uint64_t)(1e9 / hz) : pc_sim_period_ns();
    }
    return slot_ns;
}

/* Start of an extra frame to its handoff to aurora (when it is shown), to
 * its state put back and its next aurora frame open (what it costs), and the
 * canonical render. */
static uint64_t s_est_present_ns = 2000000;
static uint64_t s_est_extra_ns = 3000000;
static uint64_t s_est_canon_ns = 3000000;
static uint64_t s_canon_t0;
/* When an extra frame last ran or the estimate last relaxed. */
static uint64_t s_extra_seen_ns;

/* A sample over a period is a hitch, not a cost: it may move the average by
 * at most an eighth of a period. */
static void ewma(uint64_t* avg, uint64_t sample) {
    const uint64_t cap = pc_sim_period_ns();
    *avg = (*avg * 7 + (sample < cap ? sample : cap)) / 8;
}

/* MELEE_INTERP_DEBUG=1: a line every 600 canonical frames. */
static uint32_t s_stat_canon, s_stat_extras, s_stat_skipped_io, s_stat_stalls, s_stat_refused;
static uint64_t s_stat_lag_ns;
static uint32_t s_stat_lag_n;
/* Sound effects started while an extra frame was drawn, since the start. */
static uint32_t s_extra_sounds;

void pc_interp_note_sound(int sound_id) {
    if (s_mode != MODE_EXTRA)
        return;
    if (++s_extra_sounds <= 10)
        pc_log_line("interp: sound %d started while an extra frame was drawn", sound_id);
    else if (s_extra_sounds == 11)
        pc_log_line("interp: more sounds started in extra frames; not logged one by one");
}

static void stats_tick(void) {
    static int debug = -1;
    if (debug < 0)
        debug = getenv("MELEE_INTERP_DEBUG") != NULL;
    if (!debug || ++s_stat_canon < 600)
        return;
    pc_log_line("interp: %.2f extra frames per tick, present %.2f ms, extra %.2f ms, "
                "canonical %.2f ms, slot %.2f ms, tick lag %.2f ms, joints blended %u cut %u, "
                "none fit %u, skipped for disc i/o %u, stalls %u, sounds in extra frames %u",
        s_stat_extras / (double)s_stat_canon, s_est_present_ns / 1e6, s_est_extra_ns / 1e6,
        s_est_canon_ns / 1e6, present_slot_ns() / 1e6,
        s_stat_lag_n != 0 ? s_stat_lag_ns / 1e6 / s_stat_lag_n : 0.0, s_joints_blended,
        s_joints_cut, s_stat_refused, s_stat_skipped_io, s_stat_stalls, s_extra_sounds);
    s_stat_canon = 0;
    s_stat_refused = 0;
    s_stat_lag_ns = 0;
    s_stat_lag_n = 0;
    s_stat_extras = 0;
    s_stat_skipped_io = 0;
    s_stat_stalls = 0;
    s_joints_blended = 0;
    s_joints_cut = 0;
}

static void render_screen(void) {
    GXInvalidateVtxCache();
    GXInvalidateTexAll();
    HSD_StartRender(HSD_RP_SCREEN);
    HSD_GObj_80390FC0();
    HSD_Init_803755A8();
}

/* A frame drawn only for display started disc or ARAM I/O: its target is in
 * the state about to be put back. Let it land first so the copy does not
 * race the transfer; what it wrote is still lost, so no more extra frames
 * are drawn in this scene. */
static void stop_for_io(void) {
    const uint64_t t0 = pc_monotonic_ns();
    while ((aurora_dvd_inflight() > 0 || aurora_arq_inflight() > 0) &&
           pc_monotonic_ns() - t0 < IO_SETTLE_NS)
    {
        SDL_DelayPrecise(100000);
    }
    s_scene_stopped = true;
    pc_log_line("interp: a frame drawn between ticks started disc i/o; no more of them in "
                "this scene");
}

/* The present queue did not drain at the display's rate. */
static void stall(uint64_t now) {
    s_stat_stalls++;
    s_resume_ns = now + s_backoff_ns;
    s_backoff_ns = s_backoff_ns * 2 < BACKOFF_MAX_NS ? s_backoff_ns * 2 : BACKOFF_MAX_NS;
}

/* ---- entry points ------------------------------------------------------- */

void pc_interp_scene_begin(void) {
    s_prev_valid = false;
    s_scene_stopped = false;
    s_cam_prev_n = 0;
    s_ticks = 0;
    s_resume_ns = 0;
    s_grid_ns = 0;
    s_backoff_ns = BACKOFF_MIN_NS;
    s_est_extra_ns = s_est_canon_ns > 3000000ull ? s_est_canon_ns : 3000000ull;
    if (s_tab_cap != 0)
        tab_reset(0);
}

/* The grid only moves earlier, toward the earliest a tick has started: a
 * tick held up by a present it waited for must not push the next frame's
 * hold, and through it the next tick, later still. A tick more than a period
 * past its grid point (a hitch, a game-speed change) starts a new grid. */
void pc_interp_note_tick(void) {
    s_ticks++;
    const uint64_t now = pc_monotonic_ns();
    const uint64_t period = pc_sim_period_ns();
    const uint64_t next = s_grid_ns + period;
    if (s_grid_ns == 0 || now < next || now - next > period)
        s_grid_ns = now;
    else
        s_grid_ns = next;
    if (s_ticks == 1) {
        s_stat_lag_ns += now - s_grid_ns;
        s_stat_lag_n++;
    }
}

void pc_interp_present_extras(void) {
    if (s_ticks != 1 || !s_prev_valid || s_scene_stopped || !interp_on() || pc_menu_is_open() ||
        lbMthp_IsActive())
    {
        return;
    }
    const uint64_t period = pc_sim_period_ns();
    const uint64_t slot = present_slot_ns();
    /* Presents per tick, its own frame included, evenly spaced and never
     * closer than a refresh: 2 at 120 to 179 Hz, 3 at 180 Hz, 4 at 240 Hz. */
    int frames = (int)(period / slot);
    if (frames > MAX_EXTRAS + 1)
        frames = MAX_EXTRAS + 1;
    uint64_t now = pc_monotonic_ns();
    if (frames < 2 || s_grid_ns == 0 || now < s_resume_ns)
        return;
    const uint64_t t_start = s_grid_ns;
    const uint64_t t_end = t_start + period;
    bool held = false;
    bool fitted = false;
    int presented = 0;
    for (int n = 1; n < frames; n++) {
        const uint64_t target = t_start + period * (uint64_t)n / (uint64_t)frames;
        now = pc_monotonic_ns();
        const uint64_t shown = now + s_est_present_ns > target ? now + s_est_present_ns : target;
        /* Too late for its moment; a later one may still be on time. */
        if (shown > target + slot / 2)
            continue;
        const uint64_t start = shown - s_est_present_ns;
        if (start + s_est_extra_ns + s_est_canon_ns + MARGIN_NS > t_end)
            break;
        if (!held) {
            /* Held before the copy: the copy's own OSRestoreInterrupts must
             * not deliver an alarm into state about to be put back. */
            pc_os_hold_alarms(true);
            held = true;
            if (!pc_state_scratch_take()) {
                s_stat_skipped_io++;
                break;
            }
            prepare_work();
        }
        fitted = true;
        now = pc_monotonic_ns();
        if (start > now)
            SDL_DelayPrecise(start - now);
        float t = (float)(shown - t_start) / (float)period;
        if (t > 0.99f)
            t = 0.99f;
        const uint32_t io = pc_net_io_serial();
        const uint64_t r0 = pc_monotonic_ns();
        s_alpha = t;
        s_mode = MODE_EXTRA;
        s_occ_n = 0;
        s_cblend_n = 0;
        s_subject_cobj = NULL;
        apply_joints(t);
        render_screen();
        s_mode = MODE_IDLE;
        pc_vi_extra_end_frame();
        const uint64_t handed = pc_monotonic_ns();
        presented++;
        if (pc_net_io_serial() != io)
            stop_for_io();
        if (!pc_state_scratch_restore()) {
            s_disabled = true;
            pc_log_line("interp: simulation state could not be restored after an extra "
                        "frame; interpolation is off for the rest of the session");
        }
        const uint64_t restored = pc_monotonic_ns();
        pc_vi_extra_begin_frame();
        const uint64_t done = pc_monotonic_ns();
        s_extra_seen_ns = done;
        s_stat_extras++;
        if (done - restored > slot + STALL_SLACK_NS) {
            stall(done);
            break;
        }
        ewma(&s_est_present_ns, handed - r0);
        ewma(&s_est_extra_ns, done - r0);
        if (s_disabled || s_scene_stopped)
            break;
    }
    if (held)
        pc_os_hold_alarms(false);
    if (presented > 0)
        pc_vi_hold_present(t_end);
    if (!fitted) {
        s_stat_refused++;
        now = pc_monotonic_ns();
        if (now - s_extra_seen_ns > 1000000000ull) {
            /* Nothing has fit for a second: relax the estimate toward the
             * canonical render's, so a scene that got lighter tries again. */
            s_extra_seen_ns = now;
            if (s_est_extra_ns > s_est_canon_ns)
                s_est_extra_ns -= (s_est_extra_ns - s_est_canon_ns) / 8;
        }
    }
}

void pc_interp_canonical_begin(void) {
    s_canon_t0 = pc_monotonic_ns();
    s_occ_n = 0;
    s_cam_next_n = 0;
    s_subject_cobj = NULL;
    s_mode = interp_on() ? MODE_CANON : MODE_IDLE;
}

/* MELEE_INTERP_DEBUG: name each draw that more than one tick ran before.
 * Offline the fighter draw and the magnifier write state the next tick reads
 * (x2188, x221F_b0, the magnifier edge), so where a run batched ticks is
 * where it may part from another run of the same inputs. Logged with
 * interpolation off as well, so an off run can be compared with an on run. */
static void note_batch(int ticks) {
    static int debug = -1;
    static unsigned logged;
    if (debug < 0)
        debug = getenv("MELEE_INTERP_DEBUG") != NULL;
    if (!debug || logged > 1000) {
        return;
    }
    if (++logged > 1000) {
        pc_log_line("interp: more draws after several ticks; no longer logged");
        return;
    }
    pc_log_line("interp: %d ticks ran before the draw at frame %d", ticks, (int)pc_net_sim_frame());
}

void pc_interp_canonical_end(void) {
    ewma(&s_est_canon_ns, pc_monotonic_ns() - s_canon_t0);
    if (s_ticks > 1)
        note_batch(s_ticks);
    s_ticks = 0;
    if (s_mode != MODE_CANON) {
        s_prev_valid = false;
        return;
    }
    s_mode = MODE_IDLE;
    walk_all();
    if (!tab_reset((uint32_t)s_walk_n)) {
        s_prev_valid = false;
        return;
    }
    for (int i = 0; i < s_walk_n; i++) {
        HSD_JObj* j = s_walk[i].jobj;
        if (!HSD_JObjMtxIsDirty(j))
            tab_put(j, j->mtx, j->rotate.z);
    }
    memcpy(s_cam_prev, s_cam_next, (size_t)s_cam_next_n * sizeof *s_cam_prev);
    s_cam_prev_n = s_cam_next_n;
    s_prev_valid = true;
    stats_tick();
}

void pc_interp_jobj_release(HSD_JObj* jobj) {
    if (s_mode == MODE_EXTRA)
        return;
    JRec* r = tab_find(jobj);
    if (r != NULL)
        r->key = TOMBSTONE;
}
