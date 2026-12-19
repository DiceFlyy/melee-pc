/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PC_PC_H
#define PC_PC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Game-visible memory. Runtime structs carry 64-bit pointers, so give the
 * game's heaps more room than the GameCube's 24MB. */
#define PC_MEM1_SIZE (96u * 1024 * 1024)
#define PC_ARAM_SIZE (16u * 1024 * 1024)

void pc_platform_init(void);

/* Frame boundary: presents the current frame, pumps events, starts the next
 * frame and runs due OSAlarms. Called from VIWaitForRetrace. */
void pc_frame_boundary(void);
/* Simulation frame period the boundary paces to (60.000 Hz), src/pc/vi.c. */
uint64_t pc_sim_period_ns(void);
/* Sleep (at most 1 ms) toward the next due OSAlarm instead of spinning for it,
 * and a 0.1 ms sleep for the game's disc wait loops, src/pc/os.c. */
void pc_os_wait_alarm(void);
void pc_os_yield(void);
/* While held, re-enabling interrupts delivers no OSAlarm: a frame drawn only
 * for display (src/pc/interp.c) must not enqueue pad samples into state it
 * is about to put back. */
void pc_os_hold_alarms(bool held);

/* Interpolated presents between frame boundaries (src/pc/vi.c): ending then
 * reopening the aurora frame outside the boundary itself. */
void pc_vi_extra_end_frame(void);
void pc_vi_extra_begin_frame(void);
/* Interpolated frames were shown this tick: present the tick's own frame no
 * earlier than until_ns (SDL_GetTicksNS time), not as soon as it is drawn. */
void pc_vi_hold_present(uint64_t until_ns);

/* The rollback snapshot regions copied aside and put back, apart from the
 * rollback ring and its statistics (src/pc/net_snapshot.c). take is false
 * while a disc or ARAM transfer could still write into them. */
bool pc_state_scratch_take(void);
bool pc_state_scratch_restore(void);

/* Append a line to the diagnostic log (src/pc/main.c), so frame stalls
 * interleave with aurora's own records and can be attributed to whatever
 * the engine reported around them. */
void pc_log_line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/* Keyboard -> virtual controller (src/pc/keyboard.c). */
typedef union SDL_Event SDL_Event;
void pc_keyboard_event(const SDL_Event* e);
void pc_keyboard_apply(void);
int pc_get_key_binding(int slot);
void pc_touch_apply(void);

/* GameCube adapter (WUP-028) read directly for raw 8-bit values
 * (src/pc/gcadapter.c). init runs before SDL_Init so SDL's own driver leaves
 * the adapter alone; poll runs on the 1000 Hz thread; status hands the
 * origin-relative pad for a port to the virtual-pad merge (keyboard.c). */
void pc_gcadapter_init(void);
void pc_gcadapter_poll(void);
void pc_gcadapter_apply(void); /* main-thread publication to virtual pads */
struct PADStatus;
bool pc_gcadapter_status(int port, struct PADStatus* out);
/* HUD snapshot: raw[6] = stick x,y  c-stick x,y  L R as the adapter reports
 * them (0-255). Returns false when no controller is in that slot. Safe from
 * any thread. */
bool pc_gcadapter_raw(int port, uint8_t raw[6], bool* wireless);
uint64_t pc_gcadapter_report_count(void);

/* Input latency meter (src/pc/input_poll.c): the 1000 Hz thread stamps each
 * sample; pc_frame_boundary records how old the sample the sim is about to
 * consume is. Stats cover the last 600 frames; any out-param may be NULL. */
uint64_t pc_monotonic_ns(void);
void pc_input_latency_record(void);
bool pc_input_latency(float* mean_ms, float* max_ms, float* p99_ms);
/* MELEE_INPUT_HUD=1: in-match controller diagnostic text (if/ifinput.c) and
 * a log summary every 600 frames. */
bool pc_is_input_hud_enabled(void);

/* Set once the window is closed; the game loop is expected to exit. */
extern bool pc_exit_requested;

/* Vertex array byte sizes for aurora's GXSetArray (src/pc/vtxarray.c).
 * pc_vtx_array_scan walks a PObj's display list at load time; the size of
 * an indexed attribute array is then (max index + 1) * stride. */
struct HSD_PObjDesc;
void pc_vtx_array_scan(const struct HSD_PObjDesc* desc);
uint32_t pc_vtx_array_size(const void* data);

/* A loaded PObj's GX_VA_POS descriptor, or NULL. pc_vtx_for_each_position
 * calls visit with the position index of every vertex its display list
 * draws, so an index drawn twice is visited twice; it visits nothing and
 * returns false unless the positions are an indexed array. */
struct HSD_PObj;
struct HSD_VtxDescList;
const struct HSD_VtxDescList* pc_vtx_position_desc(const struct HSD_PObj* pobj);
bool pc_vtx_for_each_position(
    const struct HSD_PObj* pobj, void (*visit)(void* ctx, uint32_t idx), void* ctx);

/* Moves sideways, in the loaded vertex data, every vertex of root's rigid
 * models that the perspective camera cobj sees past edge on either side and
 * that is drawn nowhere inside it. edge and reach are in half-widths of the
 * camera's own picture; each side moves by one amount, the least that puts
 * its nearest moved vertex at reach, so the pieces keep their shape. Returns
 * how many vertices moved. */
struct HSD_JObj;
struct HSD_CObj;
uint32_t pc_vtx_push_past_edge(
    struct HSD_JObj* root, struct HSD_CObj* cobj, float edge, float reach);

/* Decode one THP-JPEG frame into GX I8-tiled Y/U/V planes (src/pc/thp.c). */
void pc_thp_decode_frame(const void* jpeg, void* tile_y, void* tile_u, void* tile_v);

/* GX/VI entry points the game uses that aurora does not declare
 * (implemented in src/pc/gx.c and src/pc/vi.c). */
struct _GXFogAdjTable;
void GXInitFogAdjTable(struct _GXFogAdjTable* table, uint16_t width, float projmtx[4][4]);
uint16_t VIPadFrameBufferWidth(uint16_t width);

/* Feature queries */
bool pc_is_custom_textures_enabled(void);
bool pc_is_unlock_all_enabled(void);
bool pc_is_frozen_stadium_enabled(void);
bool pc_is_free_camera_enabled(void);
bool pc_is_ucf_enabled(void);
int pc_get_hud_mode(void);
float pc_get_music_volume(void);
float pc_get_sfx_volume(void);
/* Build version string ("v0.1.8-beta"), src/pc/version.cpp. */
const char* pc_app_version(void);

/* The whole unlock surface the RNG-visible unlock predicates read, packed
 * into one scalar: chars:16 | stages:16 | features:8 | latch4:8 | latch5:8 |
 * latch6:8. Implemented in src/melee/gm/gmmain_lib.c, next to the save-data
 * layout and the NUM_UNLOCKABLE_* constants that define it; netplay
 * snapshots it, forces pc_unlock_state_all() for the session and puts it
 * back at disconnect (src/pc/net_handshake.c). */
uint64_t pc_unlock_state_get(void);
void pc_unlock_state_set(uint64_t state);
uint64_t pc_unlock_state_all(void);
/* Per-install random id, generated once and kept in launcher.cfg
 * (src/pc/launcher.cpp); the LAN lobby's host election key. */
uint64_t pc_install_id(void);
/* Build identity peers must share to play (the app version, src/pc/version.cpp). */
const char* pc_app_rev(void);

/* Audio volume control */
void pc_audio_set_volume(float volume);
void pc_audio_set_music_volume(float volume);
void pc_audio_set_sfx_volume(float volume);
float pc_audio_get_music_volume(void);
float pc_audio_get_sfx_volume(void);
/* false bypasses the aux effects (stage reverb and echo); the dry mix is
 * unchanged. On by default. */
void pc_audio_set_reverb(bool on);

/* Texture replacements (src/pc/textures.cpp) */
void pc_textures_init(void);
void pc_textures_reload(void);
void pc_textures_shutdown(void);
const char* pc_textures_get_path(void);

/* Pipeline prewarm (src/pc/vi.c): blocks up to max_wait_ms while background
 * shader-pipeline compiles drain, returns how many are still pending. Call
 * from a load screen; 0 only polls. */
uint32_t pc_gfx_prewarm(uint32_t max_wait_ms);
void pc_gfx_scene(uint64_t key);

#ifdef __cplusplus
}
#endif

#endif
