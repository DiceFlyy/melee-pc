/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Stretching loaded menu art to a wider picture.
 *
 * A few menu models were drawn to end just past the 16:9 edge. For a wider
 * picture, pc_vtx_push_past_edge moves the vertices that lie past that edge
 * straight out, in the loaded vertex arrays, so the pieces they belong to
 * reach the new edge. The arrays and their descriptors are disc data, so
 * this file is compiled with the game.
 */
#include "pc/compat.h"
#include "pc/pc.h"

#include <dolphin/gx.h>
#include <dolphin/mtx.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/pobj.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { EDGE_UNSEEN, EDGE_LEFT, EDGE_RIGHT, EDGE_INSIDE, EDGE_MOVED = 0x80 };
enum { PASS_SORT, PASS_MEASURE, PASS_MOVE };

/* A smaller shift (under a tenth of a pixel at 1440 lines) is rounding left
 * by an earlier call on the same data, which already took the side to
 * reach: character select builds its model again from the loaded archive on
 * return from Rules or Name Entry. */
#define SHIFT_MIN 1e-4f

typedef struct {
    u8* data; /* GX_VA_POS entries: big-endian f32 x, y, z */
    u32 stride;
    u32 count;
    u8* edge; /* EDGE_* per entry */
} EdgeArray;

typedef struct {
    EdgeArray arrays[8];
    int n_arrays;
    int pass;
    EdgeArray* array;
    Mtx to_view;
    Mtx from_view;
    float tan_x; /* half the camera's picture width at depth 1, in view space */
    float edge;  /* vertices farther out than this, on either side, may move */
    float reach; /* where the nearest moved vertex of each side ends up */
    float nearest[2];
    float shift[2];
    u32 moved;
} EdgeWalk;

static float read_be_f32(const u8* p) {
    u32 bits = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static void write_be_f32(u8* p, float value) {
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    p[0] = (u8)(bits >> 24);
    p[1] = (u8)(bits >> 16);
    p[2] = (u8)(bits >> 8);
    p[3] = (u8)bits;
}

static void edge_vertex(void* ctx, uint32_t idx) {
    EdgeWalk* w = ctx;
    EdgeArray* a = w->array;
    u8* p;
    u8* edge;
    Vec3 local, view;
    float depth, x, dx;
    int right, side;

    if (idx >= a->count)
        return;
    edge = &a->edge[idx];
    if (w->pass != PASS_SORT && *edge != EDGE_LEFT && *edge != EDGE_RIGHT)
        return;
    p = a->data + idx * a->stride;
    local.x = read_be_f32(p);
    local.y = read_be_f32(p + 4);
    local.z = read_be_f32(p + 8);
    PSMTXMultVec(w->to_view, &local, &view);
    depth = -view.z;
    x = depth > 1e-3f ? view.x / (depth * w->tan_x) : 0.0f;
    right = *edge == EDGE_RIGHT;
    switch (w->pass) {
    case PASS_SORT:
        side = depth <= 1e-3f ? EDGE_INSIDE :
               x < -w->edge   ? EDGE_LEFT :
               x > w->edge    ? EDGE_RIGHT :
                                EDGE_INSIDE;
        *edge = *edge == EDGE_UNSEEN || *edge == side ? side : EDGE_INSIDE;
        break;
    case PASS_MEASURE:
        w->nearest[right] = fminf(w->nearest[right], fabsf(x));
        break;
    default:
        if (w->shift[right] <= 0.0f)
            break;
        dx = (right ? 1.0f : -1.0f) * w->shift[right] * depth * w->tan_x;
        local.x += w->from_view[0][0] * dx;
        local.y += w->from_view[1][0] * dx;
        local.z += w->from_view[2][0] * dx;
        write_be_f32(p, local.x);
        write_be_f32(p + 4, local.y);
        write_be_f32(p + 8, local.z);
        *edge |= EDGE_MOVED;
        w->moved++;
        break;
    }
}

static EdgeArray* edge_array(EdgeWalk* w, u8* data, u32 stride) {
    EdgeArray* a;
    int i;
    for (i = 0; i < w->n_arrays; i++) {
        if (w->arrays[i].data == data)
            return w->arrays[i].stride == stride ? &w->arrays[i] : NULL;
    }
    if (w->pass != PASS_SORT || w->n_arrays == (int)(sizeof w->arrays / sizeof w->arrays[0]))
        return NULL;
    a = &w->arrays[w->n_arrays];
    a->count = pc_vtx_array_size(data) / stride;
    a->edge = a->count ? calloc(a->count, 1) : NULL;
    if (a->edge == NULL)
        return NULL;
    a->data = data;
    a->stride = stride;
    w->n_arrays++;
    return a;
}

/* Only models drawn where their own joint's matrix puts them: skinned and
 * shape-animated ones take their positions from elsewhere, and billboards
 * (left out by edge_jobj) are turned to face the camera as they are drawn. */
static void edge_pobj(EdgeWalk* w, HSD_JObj* jobj, HSD_PObj* pobj, MtxPtr view) {
    const HSD_VtxDescList* pos;
    if (pobj_type(pobj) != POBJ_SKIN || pobj->u.jobj != NULL)
        return;
    pos = pc_vtx_position_desc(pobj);
    if (pos == NULL || pos->comp_cnt != GX_POS_XYZ || pos->comp_type != GX_F32 || pos->stride < 12)
        return;
    w->array = edge_array(w, DP(u8, pos->vertex), pos->stride);
    if (w->array == NULL)
        return;
    PSMTXConcat(view, HSD_JObjGetMtxPtr(jobj), w->to_view);
    if (w->pass == PASS_MOVE && !PSMTXInverse(w->to_view, w->from_view))
        return;
    pc_vtx_for_each_position(pobj, edge_vertex, w);
}

static void edge_jobj(EdgeWalk* w, HSD_JObj* jobj, MtxPtr view) {
    HSD_DObj* dobj;
    HSD_PObj* pobj;
    for (; jobj != NULL; jobj = jobj->next) {
        if (union_type_dobj(jobj) && !(jobj->flags & (JOBJ_BILLBOARD_FIELD | JOBJ_PBILLBOARD))) {
            for (dobj = jobj->u.dobj; dobj != NULL; dobj = dobj->next) {
                for (pobj = dobj->pobj; pobj != NULL; pobj = pobj->next)
                    edge_pobj(w, jobj, pobj, view);
            }
        }
        if (!(jobj->flags & JOBJ_INSTANCE))
            edge_jobj(w, jobj->child, view);
    }
}

uint32_t pc_vtx_push_past_edge(HSD_JObj* root, HSD_CObj* cobj, float edge, float reach) {
    EdgeWalk w;
    Vec3 eye, up, interest;
    Mtx view;
    int i;

    if (root == NULL || cobj == NULL || HSD_CObjGetProjectionType(cobj) != PROJ_PERSPECTIVE)
        return 0;
    memset(&w, 0, sizeof w);
    w.edge = edge;
    w.reach = reach;
    w.tan_x = tanf(HSD_CObjGetFov(cobj) * (3.14159265f / 360.0f)) * HSD_CObjGetAspect(cobj);
    w.nearest[0] = w.nearest[1] = INFINITY;
    HSD_CObjGetEyePosition(cobj, &eye);
    HSD_CObjGetUpVector(cobj, &up);
    HSD_CObjGetInterest(cobj, &interest);
    C_MTXLookAt(view, &eye, &up, &interest);
    for (w.pass = PASS_SORT; w.pass <= PASS_MOVE; w.pass++) {
        if (w.pass == PASS_MOVE) {
            for (i = 0; i < 2; i++) {
                float shift = w.reach - w.nearest[i];
                w.shift[i] = shift > SHIFT_MIN ? shift : 0.0f;
            }
        }
        edge_jobj(&w, root, view);
    }
    for (i = 0; i < w.n_arrays; i++)
        free(w.arrays[i].edge);
    return w.moved;
}
