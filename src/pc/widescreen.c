/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "compat.h"
#include "widescreen.h"
#include "pc.h"
#include <math.h>
#include <dolphin/gx/GXAurora.h>
#include <melee/gm/forward.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/initialize.h>
#include <sysdolphin/baselib/tobj.h>

/* Widescreen is a framebuffer-shape change, not a viewport trick: Aurora sizes
 * the content framebuffer to the presented aspect and letterboxes it inside the
 * window, so logical 640x480 always maps onto the whole framebuffer with no
 * offset. Every mapping Aurora derives from that -- viewports, scissors and EFB
 * copy regions -- therefore stays consistent, and the only thing the game has to
 * do is divide the submitted horizontal projection term by the same factor. */

/* Melee renders to a 640x480 framebuffer on GameCube. Due to NTSC analog line
 * timings and sample rate (ITU-R BT.601 / SMPTE 170M), the GameCube video
 * interface has a non-square pixel aspect ratio (PAR) of 73:80 (~0.9125).
 * The effective display aspect ratio (DAR) is therefore (640/480) * (73/80)
 * = 73:60 (~1.2167, or 584x480 at 1x). Displaying Melee at 4:3 (1.3333) results
 * in an image stretched horizontally by ~9.6%. Dolphin (since 4.0-7138) and
 * Slippi emulate this hardware PAR, presenting Melee at 73:60.
 *
 * For 16:9 widescreen, the FOV scale is (16/9) / (73/60) = 320/219 (~1.4612),
 * matching the canonical Melee widescreen Gecko code / Slippi ASM. */
#define ORIGINAL_ASPECT (73.0f / 60.0f)

/* Menus whose backdrops were measured to cover 21:9 but not 32:9 stop here:
 * 12:5 keeps 3440x1440 (2.389) and 3840x1600 (2.4) full width and pillarboxes
 * anything wider. */
#define MENU_MAX_ASPECT (12.0f / 5.0f)

/* Ultrawide 21:9 keeps a window between 64:27 (2560x1080) and 12:5
 * (3840x1600) full, 3440x1440 included, and boxes any other window to the
 * nearer of the two. */
#define ULTRAWIDE_MIN_ASPECT (64.0f / 27.0f)

/* 0 original, 1 16:9, 2 the window's aspect, 3 ultrawide 21:9. */
static int s_mode;
static float s_scene_max = ORIGINAL_ASPECT;
/* s_scene_max > ORIGINAL_ASPECT; read by tools/special_smash_gdb.py. */
static bool s_supported;
/* Wide HUD anchors are written into the scene once, as it starts, so they
 * come from the aspect the scene settles at rather than from whatever
 * framebuffer is still on screen from the scene before. */
static float s_hud_scale = 1.0f;

/* The widest aspect each scene may present. Fights take any window; a menu
 * only goes as wide as its backdrop was checked to reach; anything not listed
 * here (results, cutscenes, movies, unknown or future scenes) keeps the
 * original picture. */
static float scene_max_aspect(int scene_kind) {
    switch (scene_kind) {
    case GS_VS:
    case GS_SUDDEN_DEATH:
    case GS_TRAINING:
        return INFINITY;
    case GS_MENU: /* the main menu and every menu reached from it */
    case GS_SSS:
    case GS_TOY_COLLECTION:
    case GS_PRIZE_INTERFACE:
    case GS_CSS: /* its frame and top bar are stretched as it loads, see
                  * pc_widescreen_extend_frame */
        return MENU_MAX_ASPECT;
    default:
        return ORIGINAL_ASPECT;
    }
}

/* The aspect the chosen mode asks for, before any scene limit. */
static float wanted_aspect(void) {
    u32 width = 0, height = 0;
    float window;
    if (s_mode == 1)
        return 16.0f / 9.0f;
    AuroraGetWindowSize(&width, &height);
    if (s_mode == 3) {
        window = width && height ? (float)width / height : ULTRAWIDE_MIN_ASPECT;
        return fmaxf(ULTRAWIDE_MIN_ASPECT, fminf(window, MENU_MAX_ASPECT));
    }
    return width && height ? (float)width / height : ORIGINAL_ASPECT;
}

static float target_for(float scene_max) {
    if (!s_mode)
        return ORIGINAL_ASPECT;
    return fmaxf(ORIGINAL_ASPECT, fminf(wanted_aspect(), scene_max));
}

static float pc_widescreen_target(void) {
    return target_for(s_scene_max);
}

void pc_widescreen_set_mode(int mode) {
    s_mode = mode >= 0 && mode <= 3 ? mode : 0;
    AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH);
    pc_widescreen_update();
}

void pc_widescreen_set_scene(int scene_kind) {
    s_scene_max = scene_max_aspect(scene_kind);
    s_supported = s_scene_max > ORIGINAL_ASPECT;
    s_hud_scale = pc_widescreen_target() / ORIGINAL_ASPECT;
    pc_widescreen_update();
}

void pc_widescreen_update(void) {
    AuroraSetPresentationAspect(pc_widescreen_target());
}

void pc_widescreen_extend_frame(HSD_JObj* root, HSD_CObj* cobj, int scene_kind) {
    float scene_max = scene_max_aspect(scene_kind);
    float target = target_for(scene_max);
    u32 moved;
    if (root == NULL || cobj == NULL || target <= 16.0f / 9.0f + 1e-3f)
        return;
    moved = pc_vtx_push_past_edge(root, cobj, (16.0f / 9.0f) / ORIGINAL_ASPECT,
        (isfinite(scene_max) ? scene_max : target) / ORIGINAL_ASPECT + 0.02f);
    pc_log_line("widescreen: %u frame vertices moved out for an aspect of %.3f", moved, target);
}

/* Derived from the framebuffer actually in use, so geometry stays consistent
 * while a requested aspect change is still working its way through. */
float pc_widescreen_scale(void) {
    u32 width, height;
    if (HSD_GetCurrentRenderPass() != HSD_RP_SCREEN)
        return 1;
    AuroraGetRenderSize(&width, &height);
    if (!width || !height)
        return 1;
    return fmaxf(1.0f, ((float)width / height) / ORIGINAL_ASPECT);
}

float pc_widescreen_cobj_scale(struct HSD_CObj* cobj) {
    if (cobj != NULL && (HSD_CObjGetFlags(cobj) & PC_COBJ_FILL_FRAME)) {
        return 1;
    }
    return pc_widescreen_scale();
}

float pc_widescreen_hud_offset(void) {
    if (pc_get_hud_mode() != 1 || s_hud_scale <= 1.0f) {
        return 0.0f;
    }
    return (s_hud_scale - 1.0f) * 320.0f;
}

void pc_widescreen_frame_x(struct HSD_CObj* cobj, float* lo, float* hi) {
    Scissor scissor;
    HSD_RectF32 viewport;
    HSD_CObjGetScissor(cobj, &scissor);
    HSD_CObjGetViewportf(cobj, &viewport);
    *lo = scissor.left;
    *hi = scissor.right;
    pc_widescreen_widen(
        pc_widescreen_cobj_scale(cobj), (viewport.xmin + viewport.xmax) * 0.5f, lo, hi);
}

/* Melee's HUD projection uses a fixed perspective camera (FOV 41.539 deg, distance 64.0)
 * where 1 logical pixel at z=0 corresponds to 0.1 * (73/80) = 0.09125 world units
 * (GameCube NTSC PAR 73:80, matching ifmagnify.c). */
#define PC_HUD_WORLD_SCALE 0.09125f

float pc_widescreen_hud_timer_x(float original_x) {
    float offset = pc_widescreen_hud_offset();
    if (offset <= 0.0f) {
        return original_x;
    }
    return original_x + offset * PC_HUD_WORLD_SCALE;
}

float pc_widescreen_hud_player_x(int player_idx, int total_players, float original_x) {
    float offset = pc_widescreen_hud_offset();
    if (offset <= 0.0f || total_players <= 1 || player_idx < 0 || player_idx >= total_players) {
        return original_x;
    }
    float t = -1.0f + 2.0f * (float)player_idx / (float)(total_players - 1);
    return original_x + t * (offset * PC_HUD_WORLD_SCALE);
}

void pc_widescreen_copy_efb(
    struct HSD_ImageDesc* idesc, int origx, int origy, float center_x, int clear) {
    float scale, left, right;
    u16 width;

    if (idesc == NULL) {
        return;
    }

    scale = pc_widescreen_scale();
    if (scale <= 1.0f) {
        HSD_ImageDescCopyFromEFB(idesc, origx, origy, clear, true);
        return;
    }

    left = origx;
    right = origx + idesc->width;
    pc_widescreen_widen(1.0f / scale, center_x, &left, &right);

    /* Borrowing idesc->width for the call keeps src == dst, which is what
     * makes Aurora resolve the mapped rect 1:1 instead of resampling it: the
     * copy comes back at the region's true physical size with the 4:3 aspect
     * the model's UVs expect. The declared width is restored immediately;
     * nothing else reads it between these two lines. */
    width = idesc->width;
    idesc->width = (u16)lroundf(right - left);
    HSD_ImageDescCopyFromEFB(idesc, (u16)lroundf(left), (u16)origy, clear, true);
    idesc->width = width;
}
