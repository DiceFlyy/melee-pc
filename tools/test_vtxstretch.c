/* The real menu-frame stretch, run on a small model with aurora's matrix
 * code; no GPU required. */
/* The game also declares __assert, with the retail SDK signature. */
#define __assert libc_assert
#include <assert.h>
#undef __assert
#include <stdio.h>
#include "../src/pc/vtxarray.c"
#include "../src/pc/vtxstretch.c"

uintptr_t OSBaseAddress;
static const void* ext_ptrs[16];
static uint32_t n_ext_ptrs;
uint32_t pc_register_ext_ptr(const void* p) {
    for (uint32_t i = 0; i < n_ext_ptrs; i++) {
        if (ext_ptrs[i] == p)
            return i + 1;
    }
    assert(n_ext_ptrs < sizeof ext_ptrs / sizeof ext_ptrs[0]);
    ext_ptrs[n_ext_ptrs++] = p;
    return n_ext_ptrs;
}
void* pc_resolve_ext_ptr(uint32_t id) {
    return id && id <= n_ext_ptrs ? (void*)ext_ptrs[id - 1] : NULL;
}
void __assert(const char* file, u32 line, const char* expr) {
    fprintf(stderr, "%s:%u: %s\n", file, (unsigned)line, expr);
    abort();
}
/* Every joint here has its matrix set, so nothing may ask to rebuild one. */
void HSD_JObjSetupMatrixSub(HSD_JObj* jobj) {
    (void)jobj;
    abort();
}

/* A camera a little above and to the right of the model, looking down at it. */
static const Vec3 eye = {12, 8, 130}, interest = {0, 2, 0};
static const double fov = 25, aspect = 73.0 / 60.0;
static int projection = PROJ_PERSPECTIVE;
int HSD_CObjGetProjectionType(HSD_CObj* cobj) {
    (void)cobj;
    return projection;
}
f32 HSD_CObjGetFov(HSD_CObj* cobj) {
    (void)cobj;
    return (f32)fov;
}
f32 HSD_CObjGetAspect(HSD_CObj* cobj) {
    (void)cobj;
    return (f32)aspect;
}
void HSD_CObjGetEyePosition(HSD_CObj* cobj, Vec3* p) {
    (void)cobj;
    *p = eye;
}
int HSD_CObjGetUpVector(HSD_CObj* cobj, Vec3* up) {
    (void)cobj;
    up->x = 0;
    up->y = 1;
    up->z = 0;
    return 0;
}
void HSD_CObjGetInterest(HSD_CObj* cobj, Vec3* p) {
    (void)cobj;
    *p = interest;
}

/* Positions in their joint's space, all in one array as menu models keep
 * them. Joint a doubles x and moves the model, joint e moves it 100 to the
 * right, joints b and c leave it. */
static const float model[][3] = {
    {10, 0, 0},     /* 0: inside */
    {35, 5, 0},     /* 1: inside */
    {40.5f, 10, 0}, /* 2: right, the nearest there */
    {42, 10, 1},    /* 3: right */
    {-15, 0, 0},    /* 4: left, the nearest there */
    {-17, 3, 2},    /* 5: left */
    {40, 0, 0},     /* 6: right through joint a, inside through joint b */
    {100, 0, 200},  /* 7: behind the camera */
    {100, 0, 0},    /* 8: drawn by nothing */
    {100, 0, 0},    /* 9: drawn only by a billboard */
    {60, 0, 0},     /* 10: drawn only by an envelope model */
    {-20, 0, 0},    /* 11: left through joint a, right through joint e */
    {0, 0, 0},      /* 12: inside through joint b, right through joint e */
};
enum { N_POS = sizeof model / sizeof model[0] };
static u8 positions[N_POS * 12];
static u8 before[sizeof positions];
static u8 again[sizeof positions];

/* Points with 8-bit position indices, padded to one 32-byte block. */
static u8 list_a[32] = {GX_DRAW_POINTS, 0, 9, 0, 1, 2, 3, 4, 5, 6, 7, 11};
static u8 list_b[32] = {GX_DRAW_POINTS, 0, 2, 6, 12};
static u8 list_c[32] = {GX_DRAW_POINTS, 0, 1, 9};
static u8 list_d[32] = {GX_DRAW_POINTS, 0, 1, 10};
static u8 list_e[32] = {GX_DRAW_POINTS, 0, 2, 11, 12};
static HSD_VtxDescList verts[] = {{.attr = GX_VA_POS,
                                      .attr_type = GX_INDEX8,
                                      .comp_cnt = GX_POS_XYZ,
                                      .comp_type = GX_F32,
                                      .stride = 12},
    {.attr = GX_VA_NULL}};
static HSD_PObj pobj_a, pobj_b, pobj_c, pobj_d, pobj_e;
static HSD_DObj dobj_a, dobj_b, dobj_c, dobj_e;
static HSD_JObj root, joint_a, joint_b, joint_c, joint_e;
static const double scale_a[3] = {2, 1, 1}, move_a[3] = {-25.65, 23.65, -0.5};
static const double one[3] = {1, 1, 1}, stay[3] = {0, 0, 0}, move_e[3] = {100, 0, 0};

static void set_pobj(HSD_PObj* pobj, u8* list, u16 type) {
    pobj->verts = verts;
    pobj->display = list;
    pobj->n_display = 1;
    pobj->flags = type;
    scan_display_list(verts, list, 32);
}

static void build(void) {
    for (int i = 0; i < N_POS; i++) {
        for (int c = 0; c < 3; c++)
            write_be_f32(positions + i * 12 + c * 4, model[i][c]);
    }
    memcpy(before, positions, sizeof positions);
    DP_SET(verts[0].vertex, positions);
    set_pobj(&pobj_a, list_a, POBJ_SKIN);
    set_pobj(&pobj_b, list_b, POBJ_SKIN);
    set_pobj(&pobj_c, list_c, POBJ_SKIN);
    set_pobj(&pobj_d, list_d, POBJ_ENVELOPE);
    set_pobj(&pobj_e, list_e, POBJ_SKIN);
    pobj_a.next = &pobj_d;
    dobj_a.pobj = &pobj_a;
    dobj_b.pobj = &pobj_b;
    dobj_c.pobj = &pobj_c;
    dobj_e.pobj = &pobj_e;
    root.child = &joint_a;
    joint_a.next = &joint_b;
    joint_b.next = &joint_c;
    joint_c.next = &joint_e;
    joint_a.u.dobj = &dobj_a;
    joint_b.u.dobj = &dobj_b;
    joint_c.u.dobj = &dobj_c;
    joint_e.u.dobj = &dobj_e;
    joint_c.flags = JOBJ_BILLBOARD;
    PSMTXIdentity(root.mtx);
    PSMTXIdentity(joint_a.mtx);
    PSMTXIdentity(joint_b.mtx);
    PSMTXIdentity(joint_c.mtx);
    PSMTXIdentity(joint_e.mtx);
    for (int r = 0; r < 3; r++) {
        joint_a.mtx[r][r] = (f32)scale_a[r];
        joint_a.mtx[r][3] = (f32)move_a[r];
        joint_e.mtx[r][3] = (f32)move_e[r];
    }
}

/* Where a position lies as the camera sees it, worked out here in double
 * precision: x across the picture in half-widths of it, y up, and depth. */
typedef struct {
    double x, y, depth;
} Seen;

static Seen seen(int i, const double scale[3], const double move[3]) {
    double p[3], f[3], s[3], u[3], d[3], len;
    double tan_y = tan(fov * 3.14159265358979 / 360);
    Seen out;
    for (int c = 0; c < 3; c++) {
        p[c] = read_be_f32(positions + i * 12 + c * 4) * scale[c] + move[c];
    }
    f[0] = eye.x - interest.x;
    f[1] = eye.y - interest.y;
    f[2] = eye.z - interest.z;
    len = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (int c = 0; c < 3; c++)
        f[c] /= len;
    s[0] = f[2]; /* up (0, 1, 0) cross f */
    s[1] = 0;
    s[2] = -f[0];
    len = sqrt(s[0] * s[0] + s[2] * s[2]);
    s[0] /= len;
    s[2] /= len;
    u[0] = f[1] * s[2] - f[2] * s[1];
    u[1] = f[2] * s[0] - f[0] * s[2];
    u[2] = f[0] * s[1] - f[1] * s[0];
    d[0] = p[0] - eye.x;
    d[1] = p[1] - eye.y;
    d[2] = p[2] - eye.z;
    out.depth = -(d[0] * f[0] + d[1] * f[1] + d[2] * f[2]);
    out.x = (d[0] * s[0] + d[1] * s[1] + d[2] * s[2]) / (out.depth * tan_y * aspect);
    out.y = (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / (out.depth * tan_y);
    return out;
}

static void near(double a, double b) {
    if (fabs(a - b) > 1e-4) {
        fprintf(stderr, "%f != %f\n", a, b);
        abort();
    }
}

static bool unchanged(int i) {
    return memcmp(positions + i * 12, before + i * 12, 12) == 0;
}

int main(void) {
    const float edge = (16.0f / 9) / (73.0f / 60), reach = (12.0f / 5) / (73.0f / 60) + 0.02f;
    static HSD_CObj camera;
    Seen was[N_POS];
    double shift_right, shift_left;

    build();
    assert(pc_vtx_array_size(positions) == N_POS * 12);
    for (int i = 0; i < N_POS; i++)
        was[i] = seen(i, scale_a, move_a);
    /* The model is placed as the comments in it say. */
    assert(fabs(was[0].x) < edge && fabs(was[1].x) < edge);
    assert(was[2].x > edge && was[3].x > was[2].x);
    assert(was[4].x < -edge && was[5].x < was[4].x);
    assert(was[6].x > edge && fabs(seen(6, one, stay).x) < edge);
    assert(was[7].depth < 0);
    assert(seen(9, one, stay).x > edge && was[10].x > edge);
    assert(was[11].x < -edge && seen(11, one, move_e).x > edge);
    assert(fabs(seen(12, one, stay).x) < edge && seen(12, one, move_e).x > edge);

    /* Each side moves by one amount, the least that takes its nearest vertex
     * to reach, and only across the picture: height and depth stay. Joint a
     * doubles x, so a move worked out in the wrong space would show here. */
    assert(pc_vtx_push_past_edge(&root, &camera, edge, reach) == 4);
    shift_right = reach - was[2].x;
    shift_left = reach + was[4].x;
    for (int i = 2; i <= 5; i++) {
        Seen now = seen(i, scale_a, move_a);
        near(now.x, was[i].x + (i <= 3 ? shift_right : -shift_left));
        near(now.y, was[i].y);
        near(now.depth, was[i].depth);
    }
    near(seen(2, scale_a, move_a).x, reach);
    near(seen(4, scale_a, move_a).x, -reach);
    /* Inside, drawn somewhere else inside or on the other side (whichever
     * use comes first), behind the camera, never drawn, billboarded or
     * enveloped: left alone. */
    for (int i = 0; i < N_POS; i++)
        assert((i >= 2 && i <= 5) != unchanged(i));

    /* Character select builds its model again from the same loaded data on
     * return from Rules or Name Entry: each side's nearest vertex is already
     * at reach, so a second call moves nothing, not even by rounding. */
    memcpy(again, positions, sizeof positions);
    assert(pc_vtx_push_past_edge(&root, &camera, edge, reach) == 0);
    assert(memcmp(positions, again, sizeof positions) == 0);

    /* Already far enough out: nothing to do. */
    build();
    assert(pc_vtx_push_past_edge(&root, &camera, edge, edge) == 0);
    assert(memcmp(positions, before, sizeof positions) == 0);

    /* Only a perspective camera's picture edge is known. */
    projection = PROJ_ORTHO;
    assert(pc_vtx_push_past_edge(&root, &camera, edge, reach) == 0);
    assert(memcmp(positions, before, sizeof positions) == 0);
    projection = PROJ_PERSPECTIVE;
    assert(pc_vtx_push_past_edge(NULL, &camera, edge, reach) == 0);
    assert(pc_vtx_push_past_edge(&root, NULL, edge, reach) == 0);
    assert(memcmp(positions, before, sizeof positions) == 0);

    puts("PASS: menu frame stretch moves only what lies past the edge");
    return 0;
}
