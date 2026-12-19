/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Opt-out flag for cameras whose projection box IS the screen rectangle and
 * whose job is to cover the whole frame (full-screen overlays). A HUD camera
 * is geometrically identical to one of these, so only intent separates them:
 * the HUD deliberately keeps its original layout and does NOT set this, while an
 * overlay that must reach both edges does.
 *
 * Bit 29 is free in HSD_CObj::flags -- 0, 1, 30 and 31 are taken, and CObjLoad
 * only ever reseeds the low bits from the disc desc, so a bit set after
 * HSD_CObjLoadDesc survives. */
#define PC_COBJ_FILL_FRAME (1u << 29)

struct HSD_CObj;
struct HSD_ImageDesc;
struct HSD_JObj;

/* 0 original 73:60, 1 16:9, 2 the window's aspect, 3 ultrawide 21:9. */
void pc_widescreen_set_mode(int mode);
/* scene_kind is a GameSceneKind, or -1 when there is no scene. */
void pc_widescreen_set_scene(int scene_kind);

/* For a scene whose frame art was drawn to end just past the 16:9 edge: when
 * the scene will present wider than 16:9, every vertex of root's rigid models
 * that lies past that edge as cobj sees it, and is used nowhere inside it,
 * moves straight out until all of them clear the widest picture the scene can
 * present. Nothing the 16:9 picture shows moves, and each end piece keeps its
 * shape. Edits the loaded vertex data in place. Call it after the model's
 * first pose is applied, each time the model is built from that data: a later
 * call finds the moved vertices already clear and moves nothing. cobj counts
 * as it stands at the call, so a camera turned afterwards (character select's
 * tilts with the C-stick) can bring the ends back into view. */
void pc_widescreen_extend_frame(struct HSD_JObj* root, struct HSD_CObj* cobj, int scene_kind);
void pc_widescreen_update(void);
float pc_widescreen_scale(void);

/* The horizontal scale setupNormalCamera actually divided this camera's
 * projection by. Anything that has to agree with the submitted matrix --
 * erase rects, projected-texture matrices, EFB copy rects -- must ask for it
 * here rather than calling pc_widescreen_scale() directly, so the fill-frame
 * opt-out stays in one place. */
float pc_widescreen_cobj_scale(struct HSD_CObj* cobj);

/* Horizontal offset for anchoring HUD elements when Wide HUD mode is active.
 * Returns 0 in Classic (4:3) mode or when widescreen is not active. It is
 * fixed when the scene starts, from the aspect that scene will present, so an
 * aspect or window change during a scene moves the HUD from the next one. */
float pc_widescreen_hud_offset(void);

/* The horizontal span of the frame this camera draws into, in the camera's own
 * 4:3 screen units (what lbVector_WorldToScreen returns): its scissor, widened
 * about the viewport centre by the scale setupNormalCamera divides it by. At
 * 3440x1440 a 0..640 scissor gives about -308..948. Read only; for draw code
 * that has to know whether something is inside the widened picture. */
void pc_widescreen_frame_x(struct HSD_CObj* cobj, float* lo, float* hi);

/* Helper functions for anchoring HUD elements in widescreen (16:9).
 * Return original_x untouched when Wide HUD is not active or scale <= 1.0. */
float pc_widescreen_hud_player_x(int player_idx, int total_players, float original_x);
float pc_widescreen_hud_timer_x(float original_x);

/* Scale one projection edge pair about `center` -- the widening is a scale
 * about the camera's horizontal centre, not about the world origin. */
static inline void pc_widescreen_widen(float scale, float center, float* lo, float* hi) {
    *lo = center + (*lo - center) * scale;
    *hi = center + (*hi - center) * scale;
}

/* EFB -> texture copy of content drawn through a widened SCREEN-pass camera.
 * That camera's image sits in the centred 1/s of its viewport, so the picture
 * the game declared (idesc->width x idesc->height) is the source rect
 * contracted about `center_x` by the same factor. `center_x` is in logical
 * framebuffer pixels: the horizontal centre of the viewport that drew the
 * content. Identical to HSD_ImageDescCopyFromEFB at scale 1. */
void pc_widescreen_copy_efb(
    struct HSD_ImageDesc* idesc, int origx, int origy, float center_x, int clear);
#ifdef __cplusplus
}
#endif
