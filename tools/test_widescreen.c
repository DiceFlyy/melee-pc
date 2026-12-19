#include "../src/pc/widescreen.c"
#include <stdlib.h>
#define assert(x)                                                                                  \
    do {                                                                                           \
        if (!(x))                                                                                  \
            abort();                                                                               \
    } while (0)
#include <stdio.h>
static u32 window_w = 1920, window_h = 1080;
static u32 render_w = 1920, render_h = 1080;
static float requested = -1;
static HSD_RenderPass test_pass = HSD_RP_SCREEN;
HSD_RenderPass HSD_GetCurrentRenderPass(void) {
    return test_pass;
}
void AuroraSetViewportPolicy(AuroraViewportPolicy policy) {
    (void)policy;
}
void AuroraGetRenderSize(u32* w, u32* h) {
    *w = render_w;
    *h = render_h;
}
void AuroraGetWindowSize(u32* w, u32* h) {
    *w = window_w;
    *h = window_h;
}
void AuroraSetPresentationAspect(float aspect) {
    requested = aspect;
}
static u32 test_flags = 0;
u32 HSD_CObjGetFlags(HSD_CObj* cobj) {
    (void)cobj;
    return test_flags;
}
void HSD_CObjGetScissor(HSD_CObj* cobj, Scissor* scissor) {
    (void)cobj;
    scissor->left = 0;
    scissor->right = 640;
    scissor->top = 0;
    scissor->bottom = 480;
}
void HSD_CObjGetViewportf(HSD_CObj* cobj, HSD_RectF32* viewport) {
    (void)cobj;
    viewport->xmin = 0;
    viewport->xmax = 640;
    viewport->ymin = 0;
    viewport->ymax = 480;
}
static int test_hud_mode = 0;
int pc_get_hud_mode(void) {
    return test_hud_mode;
}
static int pushes;
static float pushed_edge, pushed_reach;
uint32_t pc_vtx_push_past_edge(HSD_JObj* root, HSD_CObj* cobj, float edge, float reach) {
    (void)root;
    (void)cobj;
    pushes++;
    pushed_edge = edge;
    pushed_reach = reach;
    return 0;
}
void pc_log_line(const char* fmt, ...) {
    (void)fmt;
}
static void near(float a, float b) {
    assert(fabsf(a - b) < 0.001f);
}

/* The framebuffer follows the requested aspect, letterboxed in the window. */
static void present(void) {
    if (!window_w || !window_h || requested <= 0) {
        render_w = window_w;
        render_h = window_h;
        return;
    }
    if ((float)window_w / window_h > requested) {
        render_h = window_h;
        render_w = (u32)lroundf(window_h * requested);
    } else {
        render_w = window_w;
        render_h = (u32)lroundf(window_w / requested);
    }
}

static u16 copied_x, copied_y, copied_width, copied_height;
void HSD_ImageDescCopyFromEFB(HSD_ImageDesc* image, u16 x, u16 y, GXBool clear, bool sync) {
    /* Read the bytes as the GCC-compiled HSD caller does, even under Clang. */
    const unsigned char* bytes = (const unsigned char*)image;
    copied_width = (bytes[4] << 8) | bytes[5];
    copied_height = (bytes[6] << 8) | bytes[7];
    copied_x = x;
    copied_y = y;
    assert(clear && sync);
}

static float scene(int mode, int kind, u32 w, u32 h) {
    window_w = w;
    window_h = h;
    pc_widescreen_set_mode(mode);
    pc_widescreen_set_scene(kind);
    present();
    return pc_widescreen_scale();
}

/* The widest aspect each scene may present; a new entry in the table must
 * be added here too. */
static float scene_cap(int kind) {
    switch (kind) {
    case GS_VS:
    case GS_SUDDEN_DEATH:
    case GS_TRAINING:
        return 100;
    case GS_MENU:
    case GS_SSS:
    case GS_TOY_COLLECTION:
    case GS_PRIZE_INTERFACE:
    case GS_CSS:
        return 2.4f;
    default:
        return 73.0f / 60.0f;
    }
}

int main(void) {
    /* Original mode and unsupported scenes present the classic aspect. */
    near(scene(0, GS_VS, 1920, 1080), 1);
    near(requested, 73.0f / 60.0f);
    near(render_w, 1314);
    near(render_h, 1080);
    near(scene(1, GS_TITLE, 1920, 1080), 1);
    near(requested, 73.0f / 60.0f);

    /* 16:9 widens by exactly the aspect ratio of the aspect ratios (320/219). */
    near(scene(1, GS_VS, 1920, 1080), (16.0f / 9) / (73.0f / 60.0f));
    near(requested, 16.0f / 9);
    near(render_w, 1920);
    near(render_h, 1080);

    /* 16:9 in a wider window letterboxes sideways, not vertically. */
    near(scene(1, GS_VS, 2560, 1080), (16.0f / 9) / (73.0f / 60.0f));
    near(render_w, 1920);
    near(render_h, 1080);

    /* Ultrawide 21:9 fills windows from 64:27 to 12:5 and boxes the rest to
     * the nearer of the two, in fights and menus alike. */
    near(scene(3, GS_VS, 3440, 1440), (3440.0f / 1440) / (73.0f / 60.0f));
    near(render_w, 3440);
    near(render_h, 1440);
    near(scene(3, GS_VS, 2560, 1080), (64.0f / 27) / (73.0f / 60.0f));
    near(render_w, 2560);
    near(scene(3, GS_VS, 1920, 1080), (64.0f / 27) / (73.0f / 60.0f));
    near(render_w, 1920);
    near(render_h, 810);
    near(scene(3, GS_VS, 5120, 1440), 2.4f / (73.0f / 60.0f));
    near(render_w, 3456);
    near(scene(3, GS_MENU, 3440, 1440), (3440.0f / 1440) / (73.0f / 60.0f));
    near(scene(3, GS_CSS, 3440, 1440), (3440.0f / 1440) / (73.0f / 60.0f));
    near(scene(3, GS_TITLE, 3440, 1440), 1);
    near(scene(4, GS_VS, 3440, 1440), 1);

    /* 16:9 in a narrower window keeps 16:9 and letterboxes top/bottom. */
    near(scene(1, GS_VS, 1280, 800), (16.0f / 9) / (73.0f / 60.0f));
    near(render_w, 1280);
    near(render_h, 720);

    /* Auto follows the window and never narrows below the original aspect. */
    near(scene(2, GS_VS, 2560, 1080), (2560.0f / 1080) / (73.0f / 60.0f));
    near(requested, 2560.0f / 1080);
    near(render_w, 2560);
    near(render_h, 1080);
    near(scene(2, GS_VS, 800, 1000), 1);
    near(requested, 73.0f / 60.0f);
    near(render_w, 800);
    near(render_h, 658);

    /* Invalid modes and degenerate windows fall back to the original aspect. */
    near(scene(99, GS_VS, 1920, 1080), 1);
    near(requested, 73.0f / 60.0f);
    near(scene(2, GS_VS, 0, 0), 1);
    near(requested, 73.0f / 60.0f);

    /* Offscreen passes are never widened. */
    window_w = 2560;
    window_h = 1080;
    pc_widescreen_set_mode(2);
    pc_widescreen_set_scene(GS_VS);
    present();
    test_pass = HSD_RP_OFFSCREEN;
    near(pc_widescreen_scale(), 1);
    test_pass = HSD_RP_SCREEN;
    near(pc_widescreen_scale(), (2560.0f / 1080) / (73.0f / 60.0f));

    /* HUD horizontal offset: 0 in Classic (4:3) mode, (scale - 1) * 320 in Wide (16:9). */
    test_hud_mode = 0;
    scene(1, GS_VS, 1920, 1080);
    near(pc_widescreen_hud_offset(), 0.0f);

    test_hud_mode = 1;
    scene(0, GS_VS, 1920, 1080);
    near(pc_widescreen_hud_offset(), 0.0f);

    scene(1, GS_VS, 1920, 1080);
    near(pc_widescreen_hud_offset(), ((16.0f / 9.0f) / (73.0f / 60.0f) - 1.0f) * 320.0f);

    /* The offset belongs to the scene, so whichever pass the scene's setup
     * happens to run in reads the same value. */
    test_pass = HSD_RP_OFFSCREEN;
    near(pc_widescreen_hud_offset(), ((16.0f / 9.0f) / (73.0f / 60.0f) - 1.0f) * 320.0f);
    test_pass = HSD_RP_SCREEN;

    /* A fight entered from a 4:3 scene sets its HUD up while the 4:3
     * framebuffer is still the one in use: the offset must already be the
     * one for the aspect the fight is about to present. */
    test_hud_mode = 1;
    window_w = 3440;
    window_h = 1440;
    render_w = 1752;
    render_h = 1440;
    pc_widescreen_set_mode(2);
    pc_widescreen_set_scene(GS_VS);
    near(pc_widescreen_scale(), 1);
    near(pc_widescreen_hud_offset(), ((3440.0f / 1440) / (73.0f / 60.0f) - 1.0f) * 320.0f);
    near(pc_widescreen_hud_offset(), 308.31f);
    near(pc_widescreen_hud_timer_x(0.0f), 308.31f * 0.09125f);

    /* A window change mid-scene changes the picture at once and the HUD from
     * the next scene. */
    window_w = 1920;
    window_h = 1080;
    pc_widescreen_update();
    present();
    near(pc_widescreen_scale(), (1920.0f / 1080) / (73.0f / 60.0f));
    near(pc_widescreen_hud_offset(), 308.31f);
    scene(2, GS_VS, 1920, 1080);
    near(pc_widescreen_hud_offset(), ((1920.0f / 1080) / (73.0f / 60.0f) - 1.0f) * 320.0f);

    near(scene(2, GS_VS, 5120, 1440), (5120.0f / 1440) / (73.0f / 60.0f));
    near(pc_widescreen_hud_offset(), 615.16f);
    scene(2, GS_TITLE, 5120, 1440);
    near(pc_widescreen_hud_offset(), 0.0f);
    test_hud_mode = 0;
    scene(2, GS_VS, 5120, 1440);
    near(pc_widescreen_hud_offset(), 0.0f);

    /* One table decides which scenes widen; anything it does not know,
     * including no scene at all, keeps the original picture. */
    for (int kind = -1; kind <= 0xFF; kind++) {
        for (int mode = 1; mode <= 3; mode++) {
            for (int wide = 0; wide < 2; wide++) {
                u32 w = wide ? 5120 : 3440;
                float want = mode == 1 ? 16.0f / 9 :
                             mode == 2 ? (float)w / 1440 :
                                         fmaxf(64.0f / 27, fminf((float)w / 1440, 2.4f));
                scene(mode, kind, w, 1440);
                near(requested, fmaxf(73.0f / 60.0f, fminf(want, scene_cap(kind))));
            }
        }
    }
    /* Menus, character select included: full width at 3440x1440,
     * pillarboxed at 32:9, and 16:9 mode stays 16:9. Results stay original. */
    near(scene(2, GS_MENU, 3440, 1440), (3440.0f / 1440) / (73.0f / 60.0f));
    near(render_w, 3440);
    near(scene(2, GS_MENU, 5120, 1440), 2.4f / (73.0f / 60.0f));
    near(render_w, 3456);
    near(scene(1, GS_MENU, 3440, 1440), (16.0f / 9) / (73.0f / 60.0f));
    near(scene(2, GS_CSS, 3440, 1440), (3440.0f / 1440) / (73.0f / 60.0f));
    near(scene(1, GS_CSS, 3440, 1440), (16.0f / 9) / (73.0f / 60.0f));
    near(scene(2, GS_RESULTS, 3440, 1440), 1);
    near(scene(2, -1, 3440, 1440), 1);

    /* Character select's frame is stretched only when the scene will present
     * wider than 16:9, and always out past the widest picture it can show,
     * so a window resized after it loads never uncovers a gap. */
    {
        static int root, cobj;
        HSD_JObj* frame = (HSD_JObj*)&root;
        HSD_CObj* camera = (HSD_CObj*)&cobj;
        /* mode, window width, window height, stretched */
        int extends[][4] = {
            {0, 3440, 1440, 0},
            {1, 3440, 1440, 0},
            {2, 1920, 1080, 0},
            {2, 1920, 1440, 0},
            {2, 2560, 1080, 1},
            {2, 3440, 1440, 1},
            {2, 5120, 1440, 1},
            {3, 1920, 1080, 1},
            {3, 3440, 1440, 1},
            {3, 0, 0, 1},
        };
        for (size_t i = 0; i < sizeof extends / sizeof extends[0]; i++) {
            scene(extends[i][0], -1, extends[i][1], extends[i][2]);
            pushes = 0;
            pc_widescreen_extend_frame(frame, camera, GS_CSS);
            assert(pushes == extends[i][3]);
            if (pushes) {
                near(pushed_edge, (16.0f / 9) / (73.0f / 60.0f));
                near(pushed_reach, 2.4f / (73.0f / 60.0f) + 0.02f);
            }
        }
        scene(3, -1, 3440, 1440);
        pushes = 0;
        pc_widescreen_extend_frame(NULL, camera, GS_CSS);
        pc_widescreen_extend_frame(frame, NULL, GS_CSS);
        pc_widescreen_extend_frame(frame, camera, GS_RESULTS);
        assert(pushes == 0);
    }

    /* The widened frame in the camera's own 4:3 screen units. */
    float lo, hi;
    scene(0, GS_VS, 3440, 1440);
    pc_widescreen_frame_x(NULL, &lo, &hi);
    near(lo, 0);
    near(hi, 640);
    scene(2, GS_VS, 3440, 1440);
    pc_widescreen_frame_x(NULL, &lo, &hi);
    near(lo, 320 - 320 * ((3440.0f / 1440) / (73.0f / 60.0f)));
    near(hi, 320 + 320 * ((3440.0f / 1440) / (73.0f / 60.0f)));
    near(lo, -308.31f);
    test_flags = PC_COBJ_FILL_FRAME;
    pc_widescreen_frame_x((HSD_CObj*)&test_flags, &lo, &hi);
    near(lo, 0);
    near(hi, 640);
    test_flags = 0;
    scene(1, GS_VS, 3440, 1440);
    pc_widescreen_frame_x(NULL, &lo, &hi);
    near(hi - lo, 640 * ((16.0f / 9) / (73.0f / 60.0f)));

    /* HUD anchoring helpers */
    test_hud_mode = 0;
    scene(1, GS_VS, 1920, 1080);
    near(pc_widescreen_hud_timer_x(0.0f), 0.0f);
    near(pc_widescreen_hud_player_x(0, 4, -21.0f), -21.0f);
    near(pc_widescreen_hud_player_x(1, 4, -7.0f), -7.0f);
    near(pc_widescreen_hud_player_x(2, 4, 7.0f), 7.0f);
    near(pc_widescreen_hud_player_x(3, 4, 21.0f), 21.0f);
    near(pc_widescreen_hud_player_x(0, 2, -10.0f), -10.0f);
    near(pc_widescreen_hud_player_x(1, 2, 10.0f), 10.0f);

    test_hud_mode = 1;
    scene(1, GS_VS, 1920, 1080);
    float hud_off = pc_widescreen_hud_offset() * 0.09125f;
    near(pc_widescreen_hud_timer_x(0.0f), hud_off);
    near(pc_widescreen_hud_player_x(0, 4, -21.0f), -21.0f - hud_off);
    near(pc_widescreen_hud_player_x(1, 4, -7.0f), -7.0f - hud_off / 3.0f);
    near(pc_widescreen_hud_player_x(2, 4, 7.0f), 7.0f + hud_off / 3.0f);
    near(pc_widescreen_hud_player_x(3, 4, 21.0f), 21.0f + hud_off);
    near(pc_widescreen_hud_player_x(0, 2, -10.0f), -10.0f - hud_off);
    near(pc_widescreen_hud_player_x(1, 2, 10.0f), 10.0f + hud_off);

    /* Disc image dimensions are big-endian on every host/compiler. */
    _Alignas(HSD_ImageDesc) unsigned char image_bytes[sizeof(HSD_ImageDesc)] = {0};
    image_bytes[5] = 64;
    image_bytes[7] = 64;
    HSD_ImageDesc* image = (HSD_ImageDesc*)image_bytes;
    scene(0, GS_VS, 1920, 1080);
    pc_widescreen_copy_efb(image, 0, 0, 32.0f, true);
    assert(copied_x == 0 && copied_y == 0);
    assert(copied_width == 64 && copied_height == 64);
    scene(1, GS_VS, 1920, 1080);
    pc_widescreen_copy_efb(image, 0, 0, 32.0f, true);
    assert(copied_x == 10 && copied_y == 0);
    assert(copied_width == 44 && copied_height == 64);
    assert(image_bytes[4] == 0 && image_bytes[5] == 64);
    pc_widescreen_copy_efb(NULL, 0, 0, 32.0f, true);

    puts("PASS: widescreen aspect selection, framebuffer fit and scale");
}
