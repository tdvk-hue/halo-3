// Dynamic 2-player split-screen: when one player dies and is waiting to respawn, smoothly expands the surviving
// player's viewport (and camera/HUD/first-person FOV) into fullscreen, then smoothly returns to split-screen as the
// other player respawns. Draws a subtle Halo-styled status banner at the bottom edge so both players can always see
// the respawn countdown or co-op safe-respawn blocker while fullscreen.
#include <xtl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_dynamic_splitscreen.h"
#include "cseries/cseries.h"
#include "math/real_math_types.h"
#include "memory/data.h"
#include "game/player_types.h"
#include "game/player_data.h"
#include "game/player_mapping_globals.h"
#include "game/player_mapping_types.h"
#include "game/players_global_data.h"
#include "game/players_globals_types.h"
#include "game/game_globals.h"
#include "game/game_globals_storage.h"
#include "game/game_time_types.h"
#include "game/game_engine_globals.h"
#include "game/game_engine_scoring_globals.h"
#include "game/game_engine_display.h"
#include "cutscene/cinematic_globals_types.h"
#include "rasterizer/rasterizer.h"
#include "rasterizer/rasterizer_render_globals_types.h"
#include "rasterizer/rasterizer_vertex_screen_types.h"
#include "rasterizer/rasterizer_global_definitions.h"
#include "rasterizer/rasterizer_viewport_state.h"
#include "rasterizer/rasterizer_states.h"
#include "rasterizer/rasterizer_device_states.h"
#include "rasterizer/rasterizer_stencil.h"
#include "rasterizer/rasterizer_state_globals.h"
#include "rasterizer/dx9/rasterizer_dynamic_screen_geometry_types.h"
#include "rasterizer/dx9/rasterizer_dynamic_screen_calls.h"
#include "render/screen_postprocess.h"
#include "render/views/player_view_types.h"
#include "interface/user_interface_text_render.h"
#include "interface/c_window_manager.h"
#include "interface/c_gui_screen_widget.h"
#include "tag_files/string_ids.h"
#include "text/draw_string.h"
#include "text/draw_string_types.h"
#include "text/font_cache_types.h"
#include "tag_files/tag_groups.h"
#include "cache/cache_file_tag_resource_runtime_interface.h"
#include "cache/tag_resource_cache_thread_lock.h"
#include "multithreading/thread_tls.h"
#include "runtime/port_config.h"

extern "C" unsigned long g_rasterizer_resolved_surface_mask[7];

namespace {

// Timing constants (wall-clock seconds so transitions run smoothly at any refresh rate).
const float k_death_grace_sec = 1.35f;      // Let the death cam play before expanding.
const float k_expand_duration_sec = 0.42f;  // Split-screen -> fullscreen transition duration.
const float k_collapse_duration_sec = 0.36f;// Fullscreen -> split-screen transition duration.
const float k_pre_respawn_sec = 0.36f;      // Start re-opening split-screen just ahead of MP spawn.
const float k_min_remaining_to_start = 1.0f;// Skip expanding if MP respawn is already imminent.

// Authored UI space (matches Halo 3's 1152x640 UI coordinate space).
const float k_authored_width = 1152.0f;
const float k_authored_height = 640.0f;
const long k_font_body = 6; // conduit-18

// Stock Halo 3 UI palette (0xAARRGGBB).
const unsigned long k_pill_top = 0xc2081424;
const unsigned long k_pill_bottom = 0xdc050c18;
const unsigned long k_pill_border = 0x887eb2dc;
const unsigned long k_pill_top_hl = 0x48b8e0ff;
const unsigned long k_accent_blue = 0xff70c8f4;
const unsigned long k_accent_amber = 0xfff2a842;
const unsigned long k_progress_bg = 0x441c3248;
const unsigned long k_progress_fill = 0xe474cff8;
const unsigned long k_progress_cap = 0xffe6f7ff;
const unsigned long k_text_hilite = 0xfff4f8fd;
const unsigned long k_text_shadow = 0x88000000;

struct s_dynamic_splitscreen_state
{
    bool has_clock;
    LARGE_INTEGER last_qpc;
    LARGE_INTEGER qpc_freq;
    unsigned long last_tick_ms;

    int mode;              // 0 = stock, 1 = animating, 2 = full expanded
    float progress;        // [0.0, 1.0] linear
    float eased;           // [0.0, 1.0] cubic ease-in-out
    long living_slot;       // 0 (top) or 1 (bottom), or -1
    long living_user_index; // local user index (0..3) of expanded player
    long dead_slot;         // 1 - living_slot, or -1
    long dead_user_index;   // local user index (0..3) of dead player

    float death_grace;     // seconds the dead player has stayed dead
    long grace_dead_slot;  // slot currently tracked by death_grace
    long peak_respawn_ticks;
    float peak_respawn_sec;
    long last_respawn_seconds;
    float interp_respawn_sec;
    bool saw_mp_countdown;
    bool paused;
    long last_game_time;

    // Cached screen geometry from setup_view for consistent blit & divider placement this frame.
    bool geom_valid;
    short screen_w;
    short screen_h;
    short split_y;
    short stock_dead_h;
    short stock_dead_x0;
    short stock_dead_x1;

    // Cached waiting-for-respawn banner state.
    wchar_t banner_text[160];
    bool banner_warning;
    float banner_countdown_frac; // [0, 1], <= 0 means no countdown bar
};

s_dynamic_splitscreen_state g_ds;

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float ease_smootherstep(float t)
{
    t = clampf(t, 0.0f, 1.0f);
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

static short lerp_short(short a, short b, float t)
{
    return (short)floorf((float)a + ((float)b - (float)a) * t + 0.5f);
}

static float measure_dt(bool paused)
{
    float dt = 0.0f;
    LARGE_INTEGER now;
    if (!g_ds.has_clock) {
        g_ds.has_clock = true;
        g_ds.qpc_freq.QuadPart = 0;
        QueryPerformanceFrequency(&g_ds.qpc_freq);
        if (g_ds.qpc_freq.QuadPart > 0)
            QueryPerformanceCounter(&g_ds.last_qpc);
        g_ds.last_tick_ms = GetTickCount();
        return 0.0f;
    }
    if (g_ds.qpc_freq.QuadPart > 0 && QueryPerformanceCounter(&now)) {
        long long delta = now.QuadPart - g_ds.last_qpc.QuadPart;
        g_ds.last_qpc = now;
        if (delta > 0)
            dt = (float)((double)delta / (double)g_ds.qpc_freq.QuadPart);
    } else {
        unsigned long tick = GetTickCount();
        unsigned long delta = tick - g_ds.last_tick_ms;
        g_ds.last_tick_ms = tick;
        dt = (float)delta * 0.001f;
    }
    if (paused)
        return 0.0f;
    return clampf(dt, 0.0f, 0.05f);
}

static void reset_state()
{
    g_ds.mode = 0;
    g_ds.progress = 0.0f;
    g_ds.eased = 0.0f;
    g_ds.living_slot = -1;
    g_ds.living_user_index = -1;
    g_ds.dead_slot = -1;
    g_ds.dead_user_index = -1;
    g_ds.death_grace = 0.0f;
    g_ds.grace_dead_slot = -1;
    g_ds.peak_respawn_ticks = 0;
    g_ds.peak_respawn_sec = 0.0f;
    g_ds.last_respawn_seconds = -1;
    g_ds.interp_respawn_sec = 0.0f;
    g_ds.saw_mp_countdown = false;
    g_ds.paused = false;
    g_ds.last_game_time = -1;
    g_ds.geom_valid = false;
    g_ds.banner_text[0] = 0;
    g_ds.banner_warning = false;
    g_ds.banner_countdown_frac = 0.0f;
}

static const player_datum *get_player_for_user(long user_index)
{
    if (user_index < 0 || user_index >= 4 || !player_mapping_globals || !player_data || !player_data->data)
        return NULL;
    long player_index = player_mapping_globals->player_indices[user_index];
    if (player_index == NONE)
        return NULL;
    long abs_index = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
    if (abs_index < 0 || abs_index >= player_data->maximum_count)
        return NULL;
    const player_datum *player = &((const player_datum *)player_data->data)[abs_index];
    if (player->identifier == 0)
        return NULL;
    return player;
}

static bool dead_window_has_modal_screen(long dead_user_index)
{
    if (dead_user_index < 0 || dead_user_index >= 4)
        return false;
    long count = g_window_manager.m_screen_count[dead_user_index];
    if (count <= 0)
        return false;
    if (count > 10)
        count = 10;
    for (long i = 0; i < count; ++i) {
        c_gui_screen_widget *screen = g_window_manager.m_screens[dead_user_index][i];
        if (!screen || screen->transitioning_out())
            continue;
        // Only yield for genuine interactive prompts (Boot Betrayer, Player Select, Forge, Terminals).
        // Never block on passive death-cam/HUD screens Halo 3 auto-mounts on death (such as
        // _string_id_observer_camera_list_splitscreen or _string_id_scoreboard_half).
        switch (screen->m_name) {
        case _string_id_boot_betrayer:
        case _string_id_boot_betrayer_splitscreen:
        case _string_id_scoreboard_player_select_splitscreen:
        case _string_id_sandbox_objects_menu:
        case _string_id_sandbox_objects_menu_splitscreen:
        case _string_id_sandbox_object_properties_panel:
        case _string_id_sandbox_object_properties_panel_splitscreen:
        case _string_id_terminal_screen:
            return true;
        default:
            break;
        }
    }
    return false;
}

// Returns remaining multiplayer respawn time in seconds on BOTH host/local (sub-second tick precision
// via respawn_timer) and non-host online MP clients (whole-second replicated respawn_seconds with
// smooth local sub-second interpolation). Returns <= 0.0f when no numeric countdown is active.
static float update_mp_remaining_sec(const player_datum *dead, long tick_rate, float dt)
{
    if (!dead)
        return 0.0f;
    if (tick_rate <= 0)
        tick_rate = 30;

    // Host / local MP ticks respawn_timer down every tick. Verify it's consistent with respawn_seconds
    // (on non-host clients respawn_timer may be 0 or hold unrelated waypoint ticks).
    if (dead->respawn_timer > 0) {
        float timer_sec = (float)dead->respawn_timer / (float)tick_rate;
        if (dead->respawn_seconds <= 0 || fabsf(timer_sec - ((float)dead->respawn_seconds + 0.5f)) < 2.0f) {
            g_ds.last_respawn_seconds = dead->respawn_seconds;
            g_ds.interp_respawn_sec = timer_sec;
            if (timer_sec > g_ds.peak_respawn_sec)
                g_ds.peak_respawn_sec = timer_sec;
            return timer_sec;
        }
    }

    // Non-host online MP client path: host truncates respawn_seconds = ticks / tick_rate, so
    // respawn_seconds == N corresponds to [N.0, N.99]s remaining, and dropping 1 -> 0 means ~0.95s left.
    long sec = dead->respawn_seconds;
    if (sec > 0) {
        if (g_ds.last_respawn_seconds != sec) {
            g_ds.last_respawn_seconds = sec;
            g_ds.interp_respawn_sec = (float)sec + 0.95f;
        } else {
            g_ds.interp_respawn_sec -= dt;
            if (g_ds.interp_respawn_sec < (float)sec)
                g_ds.interp_respawn_sec = (float)sec;
        }
        if (g_ds.interp_respawn_sec > g_ds.peak_respawn_sec)
            g_ds.peak_respawn_sec = g_ds.interp_respawn_sec;
        return g_ds.interp_respawn_sec;
    }

    if (g_ds.last_respawn_seconds > 0) {
        // Just transitioned 1 -> 0 on client: smoothly count down the final sub-second before spawn.
        g_ds.last_respawn_seconds = 0;
        if (g_ds.interp_respawn_sec > 0.95f || g_ds.interp_respawn_sec <= 0.0f)
            g_ds.interp_respawn_sec = 0.95f;
    }
    if (g_ds.interp_respawn_sec > 0.0f) {
        g_ds.interp_respawn_sec -= dt;
        if (g_ds.interp_respawn_sec < 0.0f)
            g_ds.interp_respawn_sec = 0.0f;
        return g_ds.interp_respawn_sec;
    }

    return 0.0f;
}

static long append_escaped_wide(wchar_t *dst, long pos, long cap, const wchar_t *src, long max_src)
{
    for (long i = 0; i < max_src && src[i] != 0 && pos < cap - 2; ++i) {
        wchar_t ch = src[i];
        if (ch == '\r' || ch == '\n' || ch == '\t')
            ch = ' ';
        else if (ch < 0x20)
            continue;
        if (ch == '|') {
            if (pos + 2 >= cap)
                break;
            dst[pos++] = '|';
        }
        dst[pos++] = ch;
    }
    dst[pos] = 0;
    return pos;
}

static long append_ascii(wchar_t *dst, long pos, long cap, const char *src)
{
    while (*src && pos < cap - 2) {
        char c = *src++;
        if (c == '|') {
            if (pos + 2 >= cap)
                break;
            dst[pos++] = '|';
        }
        dst[pos++] = (wchar_t)(unsigned char)c;
    }
    dst[pos] = 0;
    return pos;
}

static void build_banner_text(const player_datum *dead, long dead_slot, long dead_user_index, long tick_rate, float mp_remaining_sec)
{
    const long cap = (long)(sizeof(g_ds.banner_text) / sizeof(g_ds.banner_text[0]));
    long pos = 0;
    g_ds.banner_text[0] = 0;
    g_ds.banner_warning = false;
    g_ds.banner_countdown_frac = 0.0f;
    if (!dead)
        return;

    // Dead player's gamertag (or clean fallback).
    bool has_name = false;
    for (long i = 0; i < 16 && dead->configuration.host.player_name[i] != 0; ++i) {
        if (dead->configuration.host.player_name[i] > ' ') {
            has_name = true;
            break;
        }
    }
    if (has_name) {
        pos = append_escaped_wide(g_ds.banner_text, pos, cap, dead->configuration.host.player_name, 16);
    } else {
        pos = append_ascii(g_ds.banner_text, pos, cap, dead_slot == 0 ? "Player 1" : "Player 2");
    }
    if (pos + 5 < cap) {
        g_ds.banner_text[pos++] = L' ';
        g_ds.banner_text[pos++] = L' ';
        g_ds.banner_text[pos++] = (wchar_t)0x00b7;
        g_ds.banner_text[pos++] = L' ';
        g_ds.banner_text[pos++] = L' ';
        g_ds.banner_text[pos] = 0;
    }

    if (tick_rate <= 0)
        tick_rate = 30;

    // Campaign Co-op respawn state.
    const bool is_campaign = game_globals && game_globals->options.game_mode == 1;
    if (is_campaign || dead->coop_respawn_pending) {
        if (dead->coop_respawn_delay_ticks > 0) {
            if (dead->coop_respawn_delay_ticks > g_ds.peak_respawn_ticks)
                g_ds.peak_respawn_ticks = dead->coop_respawn_delay_ticks;
            long secs = (dead->coop_respawn_delay_ticks + tick_rate - 1) / tick_rate;
            char buf[64];
            sprintf_s(buf, sizeof(buf), "Respawning in %lds", secs);
            append_ascii(g_ds.banner_text, pos, cap, buf);
            if (g_ds.peak_respawn_ticks > 0)
                g_ds.banner_countdown_frac = clampf((float)dead->coop_respawn_delay_ticks / (float)g_ds.peak_respawn_ticks, 0.0f, 1.0f);
            return;
        }
        unsigned short failure = players_globals ? players_globals->respawn_failure : 0;
        switch (failure) {
        case _player_respawn_failure_friend_in_combat:
            g_ds.banner_warning = true;
            append_ascii(g_ds.banner_text, pos, cap, "In combat");
            break;
        case _player_respawn_failure_friend_airborne_or_moving:
            g_ds.banner_warning = true;
            append_ascii(g_ds.banner_text, pos, cap, "Get to solid ground");
            break;
        case _player_respawn_failure_friend_in_vehicle:
            g_ds.banner_warning = true;
            append_ascii(g_ds.banner_text, pos, cap, "Exit vehicle");
            break;
        case _player_respawn_failure_nearby_enemies_pursuing_friend:
            g_ds.banner_warning = true;
            append_ascii(g_ds.banner_text, pos, cap, "Enemies nearby");
            break;
        case _player_respawn_failure_scripting_says_it_isnt_safe:
        case _player_respawn_failure_can_not_find_valid_location:
        case _player_respawn_failure_waiting_for_checkpoint:
            g_ds.banner_warning = true;
            append_ascii(g_ds.banner_text, pos, cap, "Waiting for safe spawn");
            break;
        default:
            append_ascii(g_ds.banner_text, pos, cap, "Waiting to respawn");
            break;
        }
        return;
    }

    // Multiplayer respawn state (works on both host/local and non-host online MP clients).
    if (mp_remaining_sec > 0.05f) {
        long secs = (long)ceilf(mp_remaining_sec);
        if (secs < 1)
            secs = 1;
        char buf[64];
        sprintf_s(buf, sizeof(buf), "Respawning in %lds", secs);
        append_ascii(g_ds.banner_text, pos, cap, buf);
        if (g_ds.peak_respawn_sec > 0.05f)
            g_ds.banner_countdown_frac = clampf(mp_remaining_sec / g_ds.peak_respawn_sec, 0.0f, 1.0f);
        return;
    }

    // Fallback to Halo 3's own multiplayer HUD state message when timer is 0 (e.g., waiting for round / press X).
    wchar_t engine_msg[256];
    engine_msg[0] = 0;
    if (dead_user_index >= 0 && dead_user_index < 4 &&
        game_engine_hud_get_state_message(dead_user_index, engine_msg, 256, false) &&
        engine_msg[0] != 0) {
        bool non_space = false;
        for (long i = 0; i < 256 && engine_msg[i] != 0; ++i) {
            if (engine_msg[i] > ' ') {
                non_space = true;
                break;
            }
        }
        if (non_space) {
            append_escaped_wide(g_ds.banner_text, pos, cap, engine_msg, 96);
            return;
        }
    }

    append_ascii(g_ds.banner_text, pos, cap, "Waiting to respawn");
}

// ---- UI overlay drawing helpers (matching Halo 3's native UI colour space and Conduit font) ----

static bool tag_resources_render_ready()
{
    const c_cache_file_tag_resource_runtime_manager *manager = g_geometry_globals.manager;
    if (manager == NULL || manager->m_cache_file_resource_gestalt_index == NONE)
        return false;
    const long thread = get_current_thread_index();
    const c_tag_resource_thread_access &access = manager->m_resource_cache.m_render_access;
    if (thread < 0 || thread >= access.m_access_cache_count || access.m_per_thread_access_cache == NULL)
        return false;
    const c_tag_resource_cache_file_access_cache *cache = access.m_per_thread_access_cache[thread];
    return cache != NULL && cache->m_resource_handles.begin() != NULL && cache->m_resource_values.begin() != NULL;
}

struct s_overlay_frame
{
    float width, height;
    float scale, x, y;
    float text_scale;
    float alpha;
    c_rasterizer_texture_ref white;
};

static __forceinline float ox(const s_overlay_frame *f, float a) { return f->x + a * f->scale; }
static __forceinline float oy(const s_overlay_frame *f, float a) { return f->y + a * f->scale; }

static unsigned long ui_fill_color(unsigned long color)
{
    static unsigned char table[256];
    static bool built = false;
    if (!built) {
        for (long i = 0; i < 256; ++i)
            table[i] = (unsigned char)(255.0 * pow((double)i / 255.0, 1.0 / 0.585) + 0.5);
        built = true;
    }
    return (color & 0xff000000) | ((unsigned long)table[(color >> 16) & 0xff] << 16) |
           ((unsigned long)table[(color >> 8) & 0xff] << 8) | table[color & 0xff];
}

static unsigned long faded_color(float alpha, unsigned long color)
{
    unsigned long a = (unsigned long)((float)(color >> 24) * alpha + 0.5f);
    if (a > 255)
        a = 255;
    return (a << 24) | (color & 0x00ffffff);
}

static void draw_quad_corners(const s_overlay_frame *f, float x0, float y0, float x1, float y1,
    unsigned long tl, unsigned long tr, unsigned long br, unsigned long bl)
{
    if (!f->white.valid() || x1 <= x0 || y1 <= y0)
        return;
    rasterizer_dynamic_screen_geometry_parameters params;
    memset(static_cast<void *>(&params), 0, sizeof(params));
    params.scale0.i = params.scale0.j = 1.0f;
    params.scale1.i = params.scale1.j = 1.0f;
    params.textures[0] = f->white;
    params.explicit_shader_index = NONE;
    params.alpha_blend_mode = c_rasterizer::_alpha_blend_alpha_blend;

    const float left = ox(f, x0), right = ox(f, x1), top = oy(f, y0), bottom = oy(f, y1);
    const unsigned long cols[4] = { tl, tr, br, bl };
    const float xs[4] = { left, right, right, left };
    const float ys[4] = { top, top, bottom, bottom };
    const float us[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
    const float vs[4] = { 0.0f, 0.0f, 1.0f, 1.0f };

    rasterizer_vertex_screen verts[4];
    for (long i = 0; i < 4; ++i) {
        verts[i].x = xs[i];
        verts[i].y = ys[i];
        verts[i].u = us[i];
        verts[i].v = vs[i];
        verts[i].color = faded_color(f->alpha, ui_fill_color(cols[i]));
    }
    rasterizer_draw_dynamic_screen_quad(&params, verts);
}

static void draw_rect(const s_overlay_frame *f, float x0, float y0, float x1, float y1, unsigned long color)
{
    draw_quad_corners(f, x0, y0, x1, y1, color, color, color, color);
}

static void draw_outline(const s_overlay_frame *f, float x0, float y0, float x1, float y1, unsigned long color)
{
    const float px = 1.0f / f->scale;
    draw_rect(f, x0, y0, x1, y0 + px, color);
    draw_rect(f, x0, y1 - px, x1, y1, color);
    draw_rect(f, x0, y0 + px, x0 + px, y1 - px, color);
    draw_rect(f, x1 - px, y0 + px, x1, y1 - px, color);
}

static void measure_text(const s_overlay_frame *f, const wchar_t *text, long font, float *out_w, float *out_h)
{
    *out_w = 0.0f;
    *out_h = 0.0f;
    if (!text || text[0] == 0)
        return;
    c_user_interface_draw_string draw;
    c_font_cache cache;
    draw.set_font((e_font_id)font);
    draw.m_justification = _text_justification_left;
    draw.m_scale = f->text_scale;
    draw.m_flags.set(c_draw_string::_text_flag_wrap_horizontally, false);
    real_rectangle2d bounds;
    bounds.x0 = 0.0f;
    bounds.y0 = 0.0f;
    bounds.x1 = 8192.0f;
    bounds.y1 = 8192.0f;
    draw.m_bounds = bounds;
    draw.m_clip_bounds = bounds;
    rectangle2d measured;
    if (draw.compute_wchar_string_bounds(&cache, text, &measured, NULL) && measured.x1 >= measured.x0) {
        *out_w = (float)(measured.x1 - measured.x0) / f->scale;
        *out_h = (float)(measured.y1 - measured.y0) / f->scale;
    }
}

static void draw_text_centered(const s_overlay_frame *f, const wchar_t *text, long font,
    float x0, float y0, float x1, float y1, unsigned long color)
{
    if (!text || text[0] == 0)
        return;
    static s_gui_text_widget_extra_large_render_data data;
    memset(&data, 0, sizeof(data));
    data.font = font;
    data.style = _text_style_none;
    data.justification = _text_justification_center;
    data.shadow_style = 1;
    data.color = faded_color(f->alpha, color);
    const float shadow_a = (float)(k_text_shadow >> 24) * (float)(color >> 24) / 255.0f;
    data.shadow_color = faded_color(f->alpha, ((unsigned long)shadow_a) << 24);
    data.wrap_horizontally = false;
    data.scale = f->text_scale;
    data.bounds.x0 = ox(f, x0);
    data.bounds.y0 = oy(f, y0);
    data.bounds.x1 = ox(f, x1);
    data.bounds.y1 = oy(f, y1);
    data.clip_bounds = data.bounds;
    long i = 0;
    for (; i < (long)(sizeof(data.text) / sizeof(data.text[0])) - 1 && text[i] != 0; ++i)
        data.text[i] = text[i];
    data.text[i] = 0;
    rectangle2d viewport;
    viewport.x0 = 0;
    viewport.y0 = 0;
    viewport.x1 = (short)f->width;
    viewport.y1 = (short)f->height;
    user_interface_text_render(&data, &viewport);
}

} // namespace

extern "C" void dynamic_splitscreen_begin_frame(long camera_count, const long *user_indices, bool paused, bool loading)
{
    const float dt = measure_dt(paused);
    g_ds.paused = paused;
    g_ds.geom_valid = false;

    const bool cinematic = cinematic_globals && cinematic_globals->in_progress;
    if (camera_count != 2 || !user_indices || loading || cinematic) {
        reset_state();
        return;
    }

    g_ds.paused = paused;
    if (game_time_globals) {
        long cur_time = game_time_globals->time;
        if (g_ds.last_game_time >= 0 && cur_time < g_ds.last_game_time) {
            // Campaign checkpoint reverted (game tick rewound): reset cleanly to split-screen during reload fade.
            reset_state();
            g_ds.last_game_time = cur_time;
            return;
        }
        g_ds.last_game_time = cur_time;
    }

    const player_datum *p0 = get_player_for_user(user_indices[0]);
    const player_datum *p1 = get_player_for_user(user_indices[1]);
    if (!p0 || !p1) {
        reset_state();
        return;
    }

    const bool enabled = port_config_dynamic_splitscreen() != 0;
    const bool is_campaign = game_globals && game_globals->options.game_mode == 1;
    bool round_blocked = false;
    if (game_globals && game_globals->game_finished)
        round_blocked = true;
    if (game_globals && game_globals->options.game_mode == 2 && game_engine_globals) {
        short ge_state = game_engine_globals->game_engine_state;
        if (ge_state == 2 || ge_state == 3)
            round_blocked = true;
    }

    const bool alive0 = p0->unit_index != NONE;
    const bool alive1 = p1->unit_index != NONE;
    const long tick_rate = (game_time_globals && game_time_globals->ticks_per_second > 0)
                               ? (long)game_time_globals->ticks_per_second
                               : 30;

    float target = 0.0f;
    long desired_living = -1;
    const player_datum *dead_player = NULL;
    long dead_user = -1;

    float mp_remaining_sec = 0.0f;
    if (enabled && !round_blocked && (alive0 != alive1)) {
        desired_living = alive0 ? 0 : 1;
        long dead_slot = 1 - desired_living;
        dead_player = dead_slot == 0 ? p0 : p1;
        dead_user = user_indices[dead_slot];

        if (g_ds.grace_dead_slot != dead_slot) {
            g_ds.grace_dead_slot = dead_slot;
            g_ds.death_grace = 0.0f;
            g_ds.peak_respawn_ticks = 0;
            g_ds.peak_respawn_sec = 0.0f;
            g_ds.last_respawn_seconds = -1;
            g_ds.interp_respawn_sec = 0.0f;
            g_ds.saw_mp_countdown = false;
        }
        g_ds.death_grace += dt;

        const bool is_coop = is_campaign || dead_player->coop_respawn_pending;
        if (!is_coop)
            mp_remaining_sec = update_mp_remaining_sec(dead_player, tick_rate, dt);

        if (!is_coop && mp_remaining_sec > k_pre_respawn_sec)
            g_ds.saw_mp_countdown = true;

        bool about_to_respawn = !is_coop && g_ds.saw_mp_countdown &&
                                mp_remaining_sec <= k_pre_respawn_sec;

        bool too_short_to_start = g_ds.progress <= 0.0f && !is_coop &&
                                  mp_remaining_sec > 0.0f &&
                                  mp_remaining_sec < k_min_remaining_to_start;

        // Yield back to split-screen if the dead player has an interactive modal prompt (e.g. Boot Betrayer).
        bool dead_has_modal = dead_window_has_modal_screen(dead_user);

        // If we were expanded for the opposite player, finish collapsing to 0 before switching.
        if (dead_has_modal || (g_ds.progress > 0.0f && g_ds.living_slot != -1 && g_ds.living_slot != desired_living)) {
            target = 0.0f;
        } else if ((g_ds.progress > 0.0f && g_ds.living_slot == desired_living && !about_to_respawn) ||
                   (g_ds.death_grace >= k_death_grace_sec && !about_to_respawn && !too_short_to_start)) {
            g_ds.living_slot = desired_living;
            g_ds.living_user_index = user_indices[desired_living];
            g_ds.dead_slot = dead_slot;
            g_ds.dead_user_index = dead_user;
            target = 1.0f;
        }
    } else if (enabled && !round_blocked && is_campaign && !alive0 && !alive1 &&
               g_ds.progress > 0.0f && g_ds.living_slot != -1) {
        // Both players dead in Campaign Co-op while fullscreen: hold fullscreen until checkpoint revert
        // rather than flashing split-screen right before reload. (In MP, collapse so both see their own death cams.)
        g_ds.living_user_index = user_indices[g_ds.living_slot];
        g_ds.dead_user_index = user_indices[g_ds.dead_slot];
        target = 1.0f;
    } else {
        g_ds.grace_dead_slot = -1;
        g_ds.death_grace = 0.0f;
        g_ds.peak_respawn_ticks = 0;
        g_ds.peak_respawn_sec = 0.0f;
        g_ds.last_respawn_seconds = -1;
        g_ds.interp_respawn_sec = 0.0f;
        g_ds.saw_mp_countdown = false;
        target = 0.0f;
    }

    if (target > g_ds.progress) {
        g_ds.progress += dt / k_expand_duration_sec;
        if (g_ds.progress >= 1.0f)
            g_ds.progress = 1.0f;
    } else if (target < g_ds.progress) {
        g_ds.progress -= dt / k_collapse_duration_sec;
        if (g_ds.progress <= 0.0f)
            g_ds.progress = 0.0f;
    }

    g_ds.eased = ease_smootherstep(g_ds.progress);

    if (g_ds.progress <= 0.0f || g_ds.living_slot < 0) {
        g_ds.mode = 0;
        g_ds.living_slot = -1;
        g_ds.living_user_index = -1;
        g_ds.dead_slot = -1;
        g_ds.dead_user_index = -1;
        g_ds.banner_text[0] = 0;
        g_ds.banner_warning = false;
        g_ds.banner_countdown_frac = 0.0f;
        return;
    }

    g_ds.mode = (g_ds.progress >= 1.0f) ? 2 : 1;

    // Refresh waiting-for-respawn banner text while expanded or transitioning.
    if (g_ds.dead_slot >= 0) {
        if (!alive0 && !alive1 && is_campaign) {
            // Both dead in Campaign Co-op -> checkpoint revert imminent; hide waiting banner.
            g_ds.banner_text[0] = 0;
            g_ds.banner_warning = false;
            g_ds.banner_countdown_frac = 0.0f;
        } else {
            const player_datum *banner_dead = (g_ds.dead_slot == 0) ? p0 : p1;
            long banner_user = user_indices[g_ds.dead_slot];
            if (banner_dead && banner_dead->unit_index == NONE) {
                build_banner_text(banner_dead, g_ds.dead_slot, banner_user, tick_rate, mp_remaining_sec);
            } else {
                g_ds.banner_countdown_frac = 0.0f;
            }
        }
    }
}

extern "C" int dynamic_splitscreen_active(void)
{
    return g_ds.mode;
}

extern "C" int dynamic_splitscreen_is_living_user(long user_index)
{
    return (g_ds.mode != 0 && user_index >= 0 && user_index == g_ds.living_user_index) ? 1 : 0;
}

extern "C" int dynamic_splitscreen_use_fullscreen_hud(long user_index)
{
    return (g_ds.mode != 0 && g_ds.eased >= 0.5f && user_index >= 0 && user_index == g_ds.living_user_index) ? 1 : 0;
}

extern "C" float dynamic_splitscreen_get_eased(void)
{
    return g_ds.mode != 0 ? g_ds.eased : 0.0f;
}

extern "C" int dynamic_splitscreen_should_render_view(long slot)
{
    if (g_ds.mode == 2 && slot == g_ds.dead_slot)
        return 0;
    return 1;
}

extern "C" int dynamic_splitscreen_should_blit_view(long slot)
{
    if (g_ds.mode == 2)
        return 0; // Living view rendered directly to surface 1, identical to 1P.
    if (g_ds.mode == 1 && slot == g_ds.dead_slot && g_ds.geom_valid) {
        short dead_h = (g_ds.dead_slot == 1) ? (short)(g_ds.screen_h - g_ds.split_y) : g_ds.split_y;
        if (dead_h <= 0)
            return 0;
    }
    return 1;
}

extern "C" int dynamic_splitscreen_is_last_rendered_view(long slot, long camera_count)
{
    if (g_ds.mode == 2)
        return (slot == g_ds.living_slot) ? 1 : 0;
    return (slot == camera_count - 1) ? 1 : 0;
}

extern "C" int dynamic_splitscreen_setup_view(long slot, const rectangle2d *fullscreen_bounds,
    const rectangle2d *fullscreen_title_safe, rectangle2d *window_bounds, rectangle2d *window_title_safe,
    short *offset_x, short *offset_y, long *antialiasing_mode, long *window_type, long *effective_window_count)
{
    if (g_ds.mode == 0 || !fullscreen_bounds || !window_bounds || !window_title_safe ||
        !offset_x || !offset_y || !antialiasing_mode || !window_type || !effective_window_count)
        return 0;

    const short full_w = (short)(fullscreen_bounds->x1 - fullscreen_bounds->x0);
    const short full_h = (short)(fullscreen_bounds->y1 - fullscreen_bounds->y0);
    if (full_w <= 0 || full_h <= 0)
        return 0;

    const short half_h = (short)(full_h >> 1);
    short split_y;
    if (g_ds.living_slot == 0)
        split_y = lerp_short(half_h, full_h, g_ds.eased);
    else
        split_y = lerp_short(half_h, 0, g_ds.eased);

    g_ds.screen_w = full_w;
    g_ds.screen_h = full_h;
    g_ds.split_y = split_y;
    g_ds.geom_valid = true;

    if (slot == g_ds.dead_slot) {
        // Record the dead player's stock surface dimensions and keep its render target completely stock.
        g_ds.stock_dead_h = (short)(window_bounds->y1 - window_bounds->y0);
        g_ds.stock_dead_x0 = *offset_x;
        g_ds.stock_dead_x1 = (short)(*offset_x + (window_bounds->x1 - window_bounds->x0));
        return 0;
    }

    if (slot != g_ds.living_slot)
        return 0;

    // Living player: smoothly interpolate screen rect from stock 2P half -> full screen.
    const short stock_x0 = *offset_x;
    const short stock_x1 = (short)(*offset_x + (window_bounds->x1 - window_bounds->x0));
    const short live_x0 = lerp_short(stock_x0, fullscreen_bounds->x0, g_ds.eased);
    const short live_x1 = lerp_short(stock_x1, fullscreen_bounds->x1, g_ds.eased);
    const short live_y0 = (g_ds.living_slot == 0) ? 0 : split_y;
    const short live_y1 = (g_ds.living_slot == 0) ? split_y : full_h;
    const short live_w = (short)(live_x1 - live_x0);
    const short live_h = (short)(live_y1 - live_y0);

    // Smoothly interpolate HUD title-safe bounds (in window-local coordinates) from stock 2P -> stock 1P.
    rectangle2d full_safe;
    if (fullscreen_title_safe && fullscreen_title_safe->x1 > fullscreen_title_safe->x0 &&
        fullscreen_title_safe->y1 > fullscreen_title_safe->y0) {
        full_safe = *fullscreen_title_safe;
    } else {
        full_safe.x0 = (short)(full_w / 20);
        full_safe.x1 = (short)(full_w - full_w / 20);
        full_safe.y0 = (short)(full_h / 20);
        full_safe.y1 = (short)(full_h - full_h / 20);
    }

    rectangle2d stock_safe = *window_title_safe;
    window_title_safe->x0 = lerp_short(stock_safe.x0, full_safe.x0, g_ds.eased);
    window_title_safe->y0 = lerp_short(stock_safe.y0, full_safe.y0, g_ds.eased);
    window_title_safe->x1 = lerp_short(stock_safe.x1, full_safe.x1, g_ds.eased);
    window_title_safe->y1 = lerp_short(stock_safe.y1, full_safe.y1, g_ds.eased);
    if (window_title_safe->x0 < 0) window_title_safe->x0 = 0;
    if (window_title_safe->y0 < 0) window_title_safe->y0 = 0;
    if (window_title_safe->x1 > live_w) window_title_safe->x1 = live_w;
    if (window_title_safe->y1 > live_h) window_title_safe->y1 = live_h;

    *offset_x = live_x0;
    *offset_y = live_y0;
    window_bounds->x0 = 0;
    window_bounds->y0 = 0;
    window_bounds->x1 = live_w;
    window_bounds->y1 = live_h;

    // Always use full-resolution render targets (aa_mode 0) so live_h > H/2 never overflows half-height targets.
    *antialiasing_mode = 0;
    if (g_ds.mode == 2) {
        // Fully fullscreen: render directly to surface 1 (zero extra resolve or blit).
        *window_type = 0;
        *effective_window_count = 1;
    } else {
        // Animating: resolve into surface 20 (full W x H, identical 7e3 format & -5 bias as surfaces 59/60).
        *window_type = 20;
        *effective_window_count = 2;
    }
    return 1;
}

extern "C" int dynamic_splitscreen_get_fp_fov_scale(long slot, float stock_split_scale, float full_scale, float *out_scale)
{
    if (g_ds.mode == 0 || slot != g_ds.living_slot || !out_scale)
        return 0;
    *out_scale = stock_split_scale + (full_scale - stock_split_scale) * g_ds.eased;
    return 1;
}

extern "C" int dynamic_splitscreen_get_blit_rects(long slot, const rectangle2d *fullscreen_bounds,
    const rectangle2d *window_bounds, short offset_x, short offset_y, long window_type,
    real_rectangle2d *source_rect, real_rectangle2d *dest_rect)
{
    if (g_ds.mode == 0 || !fullscreen_bounds || !window_bounds || !source_rect || !dest_rect)
        return 0;
    if (g_ds.mode == 2)
        return -1;

    const float full_w = (float)fullscreen_bounds->x1;
    const float full_h = (float)fullscreen_bounds->y1;
    if (full_w <= 0.0f || full_h <= 0.0f)
        return 0;

    if (slot == g_ds.living_slot && window_type == 20) {
        // Living view was resolved into (0, 0, live_w, live_h) of full-size surface 20.
        const float live_w = (float)window_bounds->x1;
        const float live_h = (float)window_bounds->y1;
        source_rect->x0 = 0.0f;
        source_rect->y0 = 0.0f;
        source_rect->x1 = clampf(live_w / full_w, 0.0f, 1.0f);
        source_rect->y1 = clampf(live_h / full_h, 0.0f, 1.0f);
        dest_rect->x0 = (float)offset_x / full_w;
        dest_rect->x1 = (float)(offset_x + window_bounds->x1) / full_w;
        dest_rect->y0 = (float)offset_y / full_h;
        dest_rect->y1 = (float)(offset_y + window_bounds->y1) / full_h;
        return 1;
    }

    if (slot == g_ds.dead_slot && g_ds.geom_valid) {
        const short dead_y0 = (g_ds.dead_slot == 1) ? g_ds.split_y : 0;
        const short dead_y1 = (g_ds.dead_slot == 1) ? g_ds.screen_h : g_ds.split_y;
        const short dead_h = (short)(dead_y1 - dead_y0);
        if (dead_h <= 0 || g_ds.stock_dead_h <= 0)
            return -1;
        const float frac = clampf((float)dead_h / (float)g_ds.stock_dead_h, 0.0f, 1.0f);
        source_rect->x0 = 0.0f;
        source_rect->x1 = 1.0f;
        if (g_ds.dead_slot == 1) {
            // Curtain wipe over bottom half: scene stays anchored in place as divider glides down/up.
            source_rect->y0 = 1.0f - frac;
            source_rect->y1 = 1.0f;
        } else {
            // Curtain wipe over top half: scene stays anchored in place as divider glides up/down.
            source_rect->y0 = 0.0f;
            source_rect->y1 = frac;
        }
        dest_rect->x0 = (float)g_ds.stock_dead_x0 / full_w;
        dest_rect->x1 = (float)g_ds.stock_dead_x1 / full_w;
        dest_rect->y0 = (float)dead_y0 / full_h;
        dest_rect->y1 = (float)dead_y1 / full_h;
        return 1;
    }

    return 0;
}

extern "C" int dynamic_splitscreen_get_divider_y(short screen_height, short *out_y)
{
    if (g_ds.mode == 0)
        return 0;
    if (g_ds.mode == 2)
        return -1;
    if (out_y) {
        if (g_ds.geom_valid && g_ds.screen_h > 0 && screen_height == g_ds.screen_h) {
            *out_y = g_ds.split_y;
        } else {
            short half_h = (short)(screen_height >> 1);
            *out_y = (g_ds.living_slot == 0)
                         ? lerp_short(half_h, screen_height, g_ds.eased)
                         : lerp_short(half_h, 0, g_ds.eased);
        }
    }
    return 1;
}

extern "C" void dynamic_splitscreen_render_overlay(void)
{
    if (g_ds.mode == 0)
        return;

    const bool draw_curtain = (g_ds.mode == 1 && g_ds.eased > 0.01f && g_ds.eased < 0.99f);
    const float fade = clampf((g_ds.eased - 0.18f) / 0.82f, 0.0f, 1.0f);
    const bool draw_pill = (!g_ds.paused && fade > 0.01f && g_ds.banner_text[0] != 0);
    if (!draw_curtain && !draw_pill)
        return;

    const bool drawable = global_game_globals && global_game_globals->rasterizer_globals_ref.index != NONE &&
                          tag_resources_render_ready() && c_rasterizer::get_device() != NULL &&
                          c_rasterizer::render_globals.width > 0 && c_rasterizer::render_globals.height > 0;
    if (!drawable)
        return;

    s_overlay_frame frame;
    frame.width = (float)c_rasterizer::render_globals.width;
    frame.height = (float)c_rasterizer::render_globals.height;
    const float sx = frame.width / k_authored_width;
    const float sy = frame.height / k_authored_height;
    frame.scale = sx < sy ? sx : sy;
    frame.x = (frame.width - k_authored_width * frame.scale) * 0.5f;
    frame.y = (frame.height - k_authored_height * frame.scale) * 0.5f;
    frame.alpha = 1.0f;
    {
        const c_user_interface_draw_string reference;
        const float display_scale = reference.get_scale_internal() / reference.get_scale();
        frame.text_scale = display_scale > 0.0f ? frame.scale / display_scale : frame.scale;
    }
    const c_rasterizer_globals *globals =
        (const c_rasterizer_globals *)tag_get('rasg', global_game_globals->rasterizer_globals_ref.index);
    frame.white = globals != NULL && globals->m_default_textures_refs.count() > 0
                      ? globals->get_default_texture_rasterizer_texture_ref(0)
                      : c_rasterizer_texture_ref();

    // Save rasterizer state cleanly before drawing 2D overlay.
    const c_rasterizer::e_surface targets[4] = {
        c_rasterizer::get_render_target(0), c_rasterizer::get_render_target(1),
        c_rasterizer::get_render_target(2), c_rasterizer::get_render_target(3),
    };
    unsigned long saved_resolved_mask[7];
    memcpy(saved_resolved_mask, g_rasterizer_resolved_surface_mask, sizeof(saved_resolved_mask));
    const s_rasterizer_last_rectangles rectangles = g_rasterizer_last_rectangles;
    DWORD scissor_test = FALSE, cull_mode = D3DCULL_CCW;
    c_rasterizer::get_device()->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissor_test);
    c_rasterizer::get_device()->GetRenderState(D3DRS_CULLMODE, &cull_mode);
    const long z_buffer_mode = g_rasterizer_current_z_buffer_mode;
    const c_rasterizer::e_stencil_mode stencil_mode = g_rasterizer_stencil_mode;
    const c_rasterizer::e_alpha_blend_mode alpha_blend_mode = c_rasterizer::get_current_alpha_blend_mode();
    c_player_view *player_view = c_player_view::get_current();
    c_player_view::set_current(NULL);

    c_screen_postprocess::setup_rasterizer_for_postprocess(false);
    c_rasterizer::set_render_target(0, c_rasterizer::_surface_display);
    for (long i = 1; i < 4; ++i)
        c_rasterizer::set_render_target(i, c_rasterizer::_surface_none);
    c_rasterizer::set_stencil_mode(c_rasterizer::_stencil_mode_off);
    rectangle2d bounds;
    bounds.x0 = 0;
    bounds.y0 = 0;
    bounds.x1 = (short)frame.width;
    bounds.y1 = (short)frame.height;
    c_rasterizer::begin(bounds, bounds);

    const float px = 1.0f / frame.scale;

    // 1. Subtle curtain vignette over the shrinking dead player's strip + crisp Halo-blue edge sheen along divider.
    if (draw_curtain) {
        const float full_x0 = -frame.x * px;
        const float full_x1 = (frame.width - frame.x) * px;
        const float full_y0 = -frame.y * px;
        const float full_y1 = (frame.height - frame.y) * px;
        const float full_h = full_y1 - full_y0;
        const float half_h = full_h * 0.5f;
        const float dim_alpha = clampf(g_ds.eased * 0.56f, 0.0f, 0.56f);
        const unsigned long dim_col = ((unsigned long)(dim_alpha * 255.0f + 0.5f) << 24) | 0x00040912;
        const float sheen_alpha = sinf(g_ds.eased * 3.14159265f) * 0.55f;
        const unsigned long sheen_col = ((unsigned long)(sheen_alpha * 255.0f + 0.5f) << 24) | 0x007ec4ec;

        frame.alpha = 1.0f;
        if (g_ds.living_slot == 0) {
            float div_y = full_y0 + half_h + half_h * g_ds.eased;
            draw_rect(&frame, full_x0, div_y, full_x1, full_y1, dim_col);
            draw_rect(&frame, full_x0, div_y - px * 2.0f, full_x1, div_y - px * 0.5f, sheen_col);
        } else {
            float div_y = full_y0 + half_h * (1.0f - g_ds.eased);
            draw_rect(&frame, full_x0, full_y0, full_x1, div_y, dim_col);
            draw_rect(&frame, full_x0, div_y + px * 0.5f, full_x1, div_y + px * 2.0f, sheen_col);
        }
    }

    // 2. Sleek Halo 3 glass status pill at bottom-center (hidden while paused).
    if (draw_pill) {
        frame.alpha = fade;
        float tw = 0.0f, th = 0.0f;
        measure_text(&frame, g_ds.banner_text, k_font_body, &tw, &th);
        const float accent_w = 3.0f;
        const float pad_x = 16.0f;
        float pill_w = tw + pad_x * 2.0f + accent_w + 4.0f;
        if (pill_w < 190.0f) pill_w = 190.0f;
        if (pill_w > 640.0f) pill_w = 640.0f;
        const float pill_h = 26.0f;
        const float slide_y = (1.0f - fade) * 10.0f;
        const float x0 = (k_authored_width - pill_w) * 0.5f;
        const float x1 = x0 + pill_w;
        const float y1 = k_authored_height - 14.0f + slide_y;
        const float y0 = y1 - pill_h;

        draw_quad_corners(&frame, x0, y0, x1, y1, k_pill_top, k_pill_top, k_pill_bottom, k_pill_bottom);
        draw_outline(&frame, x0, y0, x1, y1, k_pill_border);
        draw_rect(&frame, x0 + px, y0 + px, x1 - px, y0 + px * 2.0f, k_pill_top_hl);

        unsigned long accent = k_accent_blue;
        if (g_ds.banner_warning) {
            float phase = (float)(GetTickCount() % 1400u) / 1400.0f;
            float pulse = 0.62f + 0.38f * (0.5f + 0.5f * sinf(phase * 6.2831853f));
            unsigned long a = (unsigned long)(255.0f * pulse + 0.5f);
            accent = (a << 24) | (k_accent_amber & 0x00ffffff);
        }
        draw_rect(&frame, x0 + px, y0 + px, x0 + px + accent_w, y1 - px, accent);

        if (g_ds.banner_countdown_frac > 0.001f) {
            const float bar_h = 2.0f;
            const float bx0 = x0 + px + accent_w;
            const float bx1 = x1 - px;
            const float by0 = y1 - px - bar_h;
            const float by1 = y1 - px;
            const float fill_x = bx0 + (bx1 - bx0) * g_ds.banner_countdown_frac;
            draw_rect(&frame, bx0, by0, bx1, by1, k_progress_bg);
            draw_rect(&frame, bx0, by0, fill_x, by1, k_progress_fill);
            if (fill_x - bx0 > 3.0f)
                draw_rect(&frame, fill_x - 2.0f, by0, fill_x, by1, k_progress_cap);
        }

        const float text_h = th > 0.0f ? th : 16.0f;
        const float text_y0 = y0 + (pill_h - text_h) * 0.5f - 1.0f;
        draw_text_centered(&frame, g_ds.banner_text, k_font_body,
            x0 + accent_w + 5.0f, text_y0, x1 - 5.0f, y1, k_text_hilite);
    }

    // Restore rasterizer state exactly.
    c_rasterizer::clear_sampler_textures(0);
    for (long i = 0; i < 4; ++i)
        c_rasterizer::set_render_target(i, targets[i]);
    c_rasterizer::set_depth_stencil_surface(c_rasterizer::_surface_none);
    memcpy(g_rasterizer_resolved_surface_mask, saved_resolved_mask, sizeof(saved_resolved_mask));
    c_rasterizer::set_viewport(rectangles.viewport, 0.0f, 1.0f);
    c_rasterizer::set_scissor_rect(scissor_test ? &rectangles.scissor : NULL);
    c_rasterizer::get_device()->SetRenderState(D3DRS_CULLMODE, cull_mode);
    g_rasterizer_last_rectangles = rectangles;
    c_rasterizer::set_z_buffer_mode((c_rasterizer::e_z_buffer_mode)z_buffer_mode);
    c_rasterizer::set_stencil_mode(stencil_mode);
    if (c_rasterizer::get_current_alpha_blend_mode() != alpha_blend_mode) {
        c_rasterizer::set_current_alpha_blend_mode(alpha_blend_mode);
        rasterizer_set_device_alpha_blend_mode(c_rasterizer::get_device(), alpha_blend_mode);
    }
    c_player_view::set_current(player_view);
}
