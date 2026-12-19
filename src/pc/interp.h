/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PC_INTERP_H
#define PC_INTERP_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct HSD_CObj;
struct HSD_JObj;

/* Frame interpolation for displays faster than the 60 Hz simulation
 * (src/pc/interp.c). The launcher preference, MELEE_INTERP=0|1 overriding;
 * off in netplay and on phones. */
bool pc_is_interp_enabled(void);

/* gm_801A4D34: a scene loop starts; nothing drawn before it is a valid
 * starting point for a blend. */
void pc_interp_scene_begin(void);
/* gm_RunSimTick: one simulation tick ran. */
void pc_interp_note_tick(void);
/* gm_801A4D34, after a batch of ticks and before the batch's own render:
 * present the in-between frames that fit before the next frame boundary.
 * Leaves the simulation state exactly as it found it. */
void pc_interp_present_extras(void);
/* gm_801A4D34, around the batch's own render. */
void pc_interp_canonical_begin(void);
void pc_interp_canonical_end(void);
/* A screen camera about to be used: HSD_CObjSetCurrent for the screen pass,
 * and Camera_8002A4AC's rebuild of the copy camera the game projects with. */
void pc_interp_cobj_blend(struct HSD_CObj* cobj);
/* ifmagnify: the next pc_interp_cobj_blend of this camera captures that
 * subject, so a bubble blends against its own fighter's last capture. */
void pc_interp_cobj_subject(struct HSD_CObj* cobj, int subject);
/* Camera_8002F3AC: the game moved the camera straight to its target. */
void pc_interp_camera_cut(void);
/* JObjRelease: the address may hold a different joint from now on. */
void pc_interp_jobj_release(struct HSD_JObj* jobj);
/* HSD_AudioSFXStartParam: a sound effect starts. The audio state is outside
 * what an extra frame puts back, so one started while an extra frame is
 * drawn would outlive it; such starts are counted and logged. */
void pc_interp_note_sound(int sound_id);

#ifdef __cplusplus
}
#endif

#endif
