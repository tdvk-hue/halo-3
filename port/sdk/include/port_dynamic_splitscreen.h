#ifndef PORT_DYNAMIC_SPLITSCREEN_H
#define PORT_DYNAMIC_SPLITSCREEN_H

#include "math/real_math_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Advance the 2-player dynamic split-screen state machine once per rendered frame.
void dynamic_splitscreen_begin_frame(long camera_count, const long *user_indices, bool paused, bool loading);

// 0 = inactive (stock split-screen), 1 = animating transition, 2 = fully expanded fullscreen.
int dynamic_splitscreen_active(void);

// Returns 1 if local user `user_index` is the expanded/living player view.
int dynamic_splitscreen_is_living_user(long user_index);

// Returns 1 if local user `user_index` should use the 1-player fullscreen CHUD layout.
int dynamic_splitscreen_use_fullscreen_hud(long user_index);

// Returns the smoothed transition progress in [0.0, 1.0].
float dynamic_splitscreen_get_eased(void);

// Whether player view slot `slot` should execute player_view_render_frame this frame.
int dynamic_splitscreen_should_render_view(long slot);

// Whether player view slot `slot` should be blitted to surface 1 during split-screen composition.
int dynamic_splitscreen_should_blit_view(long slot);

// Whether player view slot `slot` is the final rendered player view this frame (for GPU fence wait).
int dynamic_splitscreen_is_last_rendered_view(long slot, long camera_count);

// Adjusts a 2-player view's bounds, safe area, offset, render target mode, and effective window count.
// Returns 1 if modified, 0 if stock layout should be kept.
int dynamic_splitscreen_setup_view(long slot, const rectangle2d *fullscreen_bounds,
    const rectangle2d *fullscreen_title_safe, rectangle2d *window_bounds, rectangle2d *window_title_safe,
    short *offset_x, short *offset_y, long *antialiasing_mode, long *window_type, long *effective_window_count);

// Smoothly blends the living player's first-person weapon FOV scale during split <-> fullscreen transitions.
// Returns 1 if *out_scale was written, 0 to use stock logic.
int dynamic_splitscreen_get_fp_fov_scale(long slot, float stock_split_scale, float full_scale, float *out_scale);

// Computes source and destination UV rects for screen_postprocess_blit_player_view.
// Returns 1 if custom rects were written, -1 to skip blitting this view, 0 to use stock logic.
int dynamic_splitscreen_get_blit_rects(long slot, const rectangle2d *fullscreen_bounds,
    const rectangle2d *window_bounds, short offset_x, short offset_y, long window_type,
    real_rectangle2d *source_rect, real_rectangle2d *dest_rect);

// Computes the 2-player horizontal divider Y coordinate.
// Returns 0 for stock divider, 1 to draw at *out_y (and suppress 1152x640 pillarboxes), -1 to hide divider.
int dynamic_splitscreen_get_divider_y(short screen_height, short *out_y);

// Draws the subtle Halo-styled waiting-for-respawn status indicator while expanded or transitioning.
void dynamic_splitscreen_render_overlay(void);

#ifdef __cplusplus
}
#endif

#endif // PORT_DYNAMIC_SPLITSCREEN_H
