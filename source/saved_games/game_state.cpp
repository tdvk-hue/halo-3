#ifdef HALO3_BOTS_ENABLED
#include "port/sdk/bots/session.h"
#endif
#include "game/campaign_metagame_globals.h"
#include "memory/runtime_state_allocation.h"
#include "scenario/scenario_runtime_symbols.h"
#include "memory/normal_allocation.h"
#include "shell/utility_drive.h"
#include "saved_games/game_state_procs_externs.h"
#include "networking/logic/life_cycle/life_cycle_runtime_globals.h"
#include "memory/tls_globals.h"
#include "memory/tls_data_arrays.h"
#include "camera/camera_globals.h"
#include "memory/static_arrays.h"
#include "main/levels.h"
#include <stdio.h>
#include "cseries/cseries_wrapped.h"
#include "shell/shell.h"
#include "game/game_types.h"
#include "game/map_variant.h"
#include "game/game_options.h"
#include "game/game_results_externs.h"
#include <new>
#include <stdlib.h>
#include "memory/data.h"
#include "game/game_time_types.h"
#include "game/game_globals_storage.h"
#include "game/game_state_accessors.h"
#include "cache/restricted_memory_regions.h"
#include "cache/restricted_memory_regions_inline.h"
#include "game/game.h"
#include "game/players.h"
#include "scenario/scenario.h"
#include "simulation/simulation.h"
#include "cache/cache_file_tag_resource_runtime.h"
#include "cache/security_functions.h"
#include "main/main_game.h"
#include "main/main_time.h"
#include "networking/logic/network_life_cycle.h"
#include "networking/transport/transport_security.h"
#include "saved_games/game_state.h"
#include "saved_games/game_state_procs.h"
#include "saved_games/game_state_xenon.h"
#include "saved_games/saved_film.h"
#include "tag_files/files.h"
#include "tag_files/files_windows.h"
#include "zlib/blam_zlib_memory.h"
#include "game/game_time.h"
#include "memory/memory_pool.h"
#include "saved_games/saved_game_files.h"
#include "saved_games/campaign_autosave.h"
#if !defined(_XBOX) || defined(__clang__)
#include "port_campaign_saves.h"
#include "game/game_save.h"
#include "networking/logic/network_session_interface.h"
#endif
#include "memory/crc.h"
#include "tag_files/file_reference.h"
#include "interface/c_gui_screen_widget.h"
#include "cache/restricted_memory.h"
#include "saved_games/game_state_allocation_callbacks.h"
#include "cache/cache_file_globals.h"
#include "cseries/async.h"
#include "text/text_group.h"
#include "interface/user_interface_networking.h"
#include "memory/zlib_compression_level_types.h"
#include "cseries/write_position_flags_types.h"
#include "cache/cache_files.h"
#include "interface/user_interface_session.h"
#include "memory/data_compress.h"
#include "zlib/blam_zlib_memory_types.h"
#include "main/main_halt.h"
#include "memory/physical_memory_map.h"
#include "main/main.h"
#include "sound/game_sound.h"
#include "bink/bink_playback.h"
#include "physics/havok.h"
#include "gpu_particle/contrail_layout_types.h"
#include "rasterizer/rasterizer_shader_gpr_types.h"

enum memory_stage;
#include <stdarg.h>
#include <string.h>
#include <ppcintrinsics.h>
#include "cseries/crt_xdk.h"

#include "scenario/scenario_game_state.h"
#include "memory/game_state_globals.h"
static_assert(sizeof(void *) != 4 || ((offsetof(s_cache_file_globals, header) + offsetof(s_cache_file_header, digest) +
                                           10 * sizeof(unsigned long) ==
                                       872)),
              "game_state_cache_hash_offset");
#include "multithreading/synchronized_value.h"
#include "saved_games/game_state_externs.h"
#include "saved_games/game_state_constants.h"

#include "saved_games/game_state_memory_mapping_types.h"
#include "cseries/xdk_memory.h"

#include "saved_games/game_state_header_types.h"
struct s_game_state_header : s_game_state_header_layout
{
};

extern "C"
{
#include "multithreading/xenon_intrinsics.h"
}
#include "simulation/simulation_world_types.h"
#include "simulation/simulation_globals.h"
#include "saved_games/game_state_pending_request.h"
#include "main/main_debug_upload.h"
#include "networking/logic/storage/network_http_request_hash.h"
#include "shell/shell_build.h"
#include "networking/logic/network_session_interface.h"
#include "networking/logic/network_banhammer.h"
#include "saved_games/game_state_compression.h"
#include "memory/memory_pool_types.h"
#include "zlib/zlib.h"
#include "cseries/async_helpers.h"
#include "cseries/file_handle_types.h"
#include "cseries/async_write_position.h"
#include "cseries/async_completion.h"
#include "saved_games/game_state_procs_types.h"
#include "saved_games/game_state_lock.h"
#include "cache/tag_resource_cache_thread_lock.h"
#include "camera/saved_film_director_internals.h"
#include "camera/saved_film_director_storage.h"
#include "game/player_mapping_types.h"
#include "memory/gameplay_tls_globals.h"
#include "saved_games/saved_film_globals.h"
#include "simulation/simulation_watcher_types.h"
#include "main/main_flag_state.h"
#include "networking/logic/life_cycle/life_cycle_globals_types.h"
#include "networking/session/network_session.h"
#include "interface/c_window_manager.h"
#include "networking/logic/life_cycle/life_cycle_handler_in_match_internals.h"
#include "simulation/simulation_abort.h"
struct s_game_state_file_handle
{
    void *value;
};
static_assert(sizeof(void *) != 4 || ((offsetof(c_simulation_watcher, m_initial_player_update) == 0x13f5)),
              "game_state_watcher_initial_player_offset");
struct game_state_header;
typedef void (*game_state_member_proc_t)(void *address);
static_assert(sizeof(s_game_state_header) == 0xf998, "s_game_state_header_size_check");
static_assert(sizeof(void *) != 4 || ((sizeof(s_game_state_memory_mapping) == 0x50)),
              "s_game_state_memory_mapping_size_check");

struct s_game_state_scratch_file
{
    s_file_reference reference;
    volatile unsigned char suppress_upload_debug;
    // Unreferenced tail of the stack scratch allocation; layout retained.
    char scratch_storage[0x198 - 0x111];
};
struct s_game_state_compression_buffer
{
    char header_copy[0x10000];
    c_game_state_compressor compressor;
};
class c_game_state_load_flags
{
public:
    __forceinline c_game_state_load_flags() : m_storage(0) {}
    __forceinline void set(long bit, bool value)
    {
        if (value)
            m_storage |= 1 << bit;
        else
            m_storage &= ~(1 << bit);
    }
    unsigned long m_storage;
};

long c_restricted_memory_callbacks::filter_base_offset(long offset)
{
    return offset;
}

unsigned int c_gamestate_nondeterministic_allocation_callbacks::filter_size_request(unsigned int size)
{
    unsigned int result = (size + 3) & ~3u;
    return result;
}

void c_gamestate_nondeterministic_allocation_callbacks::handle_allocation(const c_restricted_memory *memory,
                                                                          const char *name, const char *type,
                                                                          long member, void *address, unsigned int size)
{
    game_state_globals.allocation_checksum =
        crc_checksum_buffer(game_state_globals.allocation_checksum, &size, sizeof(size));
}

unsigned int c_gamestate_deterministic_allocation_callbacks::filter_size_request(unsigned int size)
{
    unsigned int result = (size + 3) & ~3u;
    return result;
}

void c_gamestate_deterministic_allocation_callbacks::handle_allocation(const c_restricted_memory *memory,
                                                                       const char *name, const char *type, long member,
                                                                       void *address, unsigned int size)
{
    game_state_globals.allocation_checksum =
        crc_checksum_buffer(game_state_globals.allocation_checksum, &size, sizeof(size));
}

c_gamestate_deterministic_allocation_callbacks g_gamestate_deterministic_allocation_callbacks;
c_gamestate_nondeterministic_allocation_callbacks g_gamestate_nondeterministic_allocation_callbacks;

static __forceinline void game_state_set_buffer_protection(void *address, long size, long offset)
{
    XPhysicalProtect(address, size + offset, 4);
}
void game_state_reset_mapping(long mapping)
{
    game_state_set_buffer_protection(g_game_state_async_file_state.address, g_game_state_async_file_state.size, 0);
}

void game_state_set_header_address(void *address)
{
    game_state_globals.current_state = (char *)address;
}

void game_state_allocate_buffer(void)
{
    game_state_globals.guard_page_size = 0;
    void *base = ::_physical_memory_malloc((memory_stage)1, (char const *)(0), 0xff0000, 0, (char const *)(0), -1);
    unsigned long random_value;
    transport_secure_random(sizeof(random_value), (unsigned char *)&random_value);
    char *aligned = (char *)base + ((random_value << 7) & 0xff80);
    long size = game_state_globals.guard_page_size;
    g_game_state_async_file_state.allocated = 1;
    g_game_state_async_file_state.address = base;
    g_game_state_async_file_state.size = 0xff0000;
    g_game_state_async_file_state.primary_buffer_capacity = 0xfe0000;
    g_game_state_async_file_state.save_buffer_size = k_game_state_file_size;
    g_game_state_async_file_state.primary_buffer_address = aligned;
    game_state_globals.game_state_buffer = aligned;
    memset(aligned, 0, size + 0xfe0000);
}

static __forceinline void game_state_initialize_scenario(s_game_state_scenario *scenario)
{
    scenario->state.flags = 1;
    scenario->state.active_designer_zone_mask = 0;
    scenario->state.touched_structure_bsp_mask = 0;
    scenario->state.active_cinematic_zone_mask = 0;
    scenario->state.touched_cinematic_zone_mask = 0;
    scenario->state.zone_set_index = -1;
}

static __forceinline s_game_state_header *game_state_current_header()
{
    return (s_game_state_header *)game_state_globals.current_state;
}

extern "C" char g_main_save_map_enabled;
static bool g_game_state_checkpoint_autosave_armed = false;
static bool g_game_state_autosave_rollback_pending = false;

static long game_state_count_options_players(const game_options *options)
{
    if (!options)
        return 0;
    long count = 0;
    for (long i = 0; i < 16; ++i)
    {
        if (options->players[i].valid)
            ++count;
    }
    return count;
}

static bool game_state_is_local_saveable_campaign(const game_options *options)
{
    if (!options || options->game_mode != 1 || options->game_playback)
        return false;
    if (game_is_cooperative() || game_is_predicted())
        return false;
    if (network_squad_session_get_peer_count() > 1)
        return false;
    const long player_count = game_state_count_options_players(options);
    const long max_coop_players = saved_game_files_get_max_coop_players();
    return player_count >= 1 && player_count <= max_coop_players;
}

static bool game_state_should_autosave_checkpoint(void)
{
    return g_main_save_map_enabled != 0 && tls_game_globals() != 0 &&
           game_state_is_local_saveable_campaign(&tls_game_globals()->options);
}

extern "C" void game_state_set_checkpoint_autosave_armed(bool armed)
{
    g_game_state_checkpoint_autosave_armed = armed;
}

extern "C" void game_state_delete_campaign_session_autosave(const game_options *options)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    saved_game_files_wait_for_async_autosave(-1);
    saved_game_files_delete_campaign_session_saved_game_state(options);
}

bool game_state_header_valid(s_game_state_header *header);

extern "C" bool game_state_write_live_snapshot_for_exit(void)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    saved_game_files_wait_for_async_autosave(-1);

    if (!game_in_progress())
        return false;
    game_globals_storage *game = tls_game_globals();
    if (game == 0 || game->lost || game->game_finished)
        return false;
    if (main_globals.revert_map || main_globals.reset_map)
        return false;
    if (tls_cinematic_globals() != 0 && tls_cinematic_globals()->in_progress)
        return false;

    unsigned char any_dead = 0;
    unsigned char all_dead = 0;
    players_death_status_calculate(&any_dead, &all_dead);
    if (all_dead != 0)
        return false;

    s_game_state_header *header = game_state_current_header();
    if (header == 0 || !game_state_header_valid(header))
        return false;

    s_scenario_game_state *state = &header->scenario.state;
    state->flags = 1;
    state->zone_set_index = global_zone_set_index;
    state->active_structure_bsp_mask = g_active_structure_bsp_mask;
    state->active_designer_zone_mask = g_active_designer_zone_mask;
    state->touched_structure_bsp_mask = g_touched_structure_bsp_mask;
    state->active_cinematic_zone_mask = g_active_cinematic_zone_mask;
    state->touched_cinematic_zone_mask = g_touched_cinematic_zone_mask;

    // lock_mode 0 runs all before-save procs (object broadphase, Havok, observer, training)
    // and refreshes the game-state hash in place before persisting.
    game_state_lock_and_halt_render_thread(0);
    saved_game_files_write_saved_game_state(
        (const game_state_header *)header,
        sizeof(s_game_state_header),
        game_state_globals.game_state_buffer,
        k_game_state_file_size);
    game_state_unlock_and_resume_render_thread(0);
    return true;
}

#if !defined(_XBOX) || defined(__clang__)
static void game_state_copy_ascii_w(const char *src, wchar_t *dst, long cap)
{
    if (!dst || cap <= 0) return;
    long i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) { dst[i] = (wchar_t)(unsigned char)src[i]; ++i; }
    }
    dst[i] = 0;
}

extern "C" bool game_state_write_manual_snapshot_to_library(wchar_t *status_out, long status_cap)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    saved_game_files_wait_for_async_autosave(-1);

    game_globals_storage *game = tls_game_globals();
    if (!game_in_progress() || !game || !game_state_is_local_saveable_campaign(&game->options)) {
        if (status_out && status_cap > 0)
            game_state_copy_ascii_w("Unavailable in online co-op.", status_out, status_cap);
        return false;
    }
    if (!game || game->options.game_mode != 1 || game->lost || game->game_finished ||
        main_globals.revert_map || main_globals.reset_map)
    {
        if (status_out && status_cap > 0)
            game_state_copy_ascii_w("Cannot save during level transition.", status_out, status_cap);
        return false;
    }

    // Manual saves always snapshot the exact live state unconditionally (even in combat,
    // airborne, shields down, or mid-cutscene), matching Save & Quit behavior.
    // Only fall back to the last in-memory checkpoint if every player is already dead.
    unsigned char any_dead = 0, all_dead = 0;
    players_death_status_calculate(&any_dead, &all_dead);
    bool can_snapshot_live = (all_dead == 0);

    if (can_snapshot_live) {
        s_game_state_header *header = game_state_current_header();
        if (header && game_state_header_valid(header)) {
            s_scenario_game_state *state = &header->scenario.state;
            state->flags = 1;
            state->zone_set_index = global_zone_set_index;
            state->active_structure_bsp_mask = g_active_structure_bsp_mask;
            state->active_designer_zone_mask = g_active_designer_zone_mask;
            state->touched_structure_bsp_mask = g_touched_structure_bsp_mask;
            state->active_cinematic_zone_mask = g_active_cinematic_zone_mask;
            state->touched_cinematic_zone_mask = g_touched_cinematic_zone_mask;

            const unsigned int ticks = (game_time_globals && game_time_globals->initialized)
                ? (unsigned int)game_time_globals->time : 0u;
            game_state_lock_and_halt_render_thread(0);
            bool ok = port_saved_games_compress_and_store(
                header, sizeof(s_game_state_header),
                game_state_globals.game_state_buffer, k_game_state_file_size,
                PORT_SAVE_KIND_MANUAL, 0, ticks, 0, 0);
            game_state_unlock_and_resume_render_thread(0);
            if (ok) {
                if (status_out && status_cap > 0)
                    game_state_copy_ascii_w("Manual save created (exact live position)!", status_out, status_cap);
                return true;
            }
        }
    }

    // Fallback when player is airborne / in danger / dead: safely store the last verified in-memory checkpoint.
    if (g_game_state_async_file_state.memory_save_address != 0 &&
        game_state_verify_hash((s_game_state_header *)g_game_state_async_file_state.memory_save_address, false))
    {
        // Stamp the checkpoint's own tick (last_time) so a subsequent Save & Quit at the current tick is not deduped away.
        const unsigned int ticks = (game_state_globals.last_time > 0)
            ? (unsigned int)game_state_globals.last_time : 0u;
        bool ok = port_saved_games_compress_and_store(
            g_game_state_async_file_state.memory_save_address, sizeof(s_game_state_header),
            g_game_state_async_file_state.memory_save_address, k_game_state_file_size,
            PORT_SAVE_KIND_MANUAL, 0, ticks, 0, 0);
        if (ok) {
            if (status_out && status_cap > 0)
                game_state_copy_ascii_w("Manual save created (last safe checkpoint)!", status_out, status_cap);
            return true;
        }
    }

    if (status_out && status_cap > 0)
        game_state_copy_ascii_w("Wait for a safe moment or checkpoint to save.", status_out, status_cap);
    return false;
}

extern "C" bool game_state_set_live_campaign_difficulty(long difficulty)
{
    if (difficulty < 0 || difficulty > 3)
        return false;
    game_globals_storage *game = tls_game_globals();
    if (!game || !game_state_is_local_saveable_campaign(&game->options))
        return false;
    game->options.campaign_difficulty = (short)difficulty;
    s_game_state_header *hdr = game_state_current_header();
    if (hdr)
        hdr->game_options.campaign_difficulty = (short)difficulty;
    network_squad_session_set_campaign_difficulty((e_campaign_difficulty_level)difficulty);
    return true;
}

extern "C" long game_state_get_live_campaign_difficulty(void)
{
    game_globals_storage *game = tls_game_globals();
    if (!game || game->options.game_mode != 1)
        return 1;
    long d = game->options.campaign_difficulty;
    return (d >= 0 && d <= 3) ? d : 1;
}

extern "C" void game_state_backup_before_map_reset(void)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    saved_game_files_wait_for_async_autosave(-1);

    game_globals_storage *game = tls_game_globals();
    if (!game_in_progress() || !game || !game_state_is_local_saveable_campaign(&game->options))
        return;
    if (game->lost || game->game_finished ||
        (tls_cinematic_globals() != 0 && tls_cinematic_globals()->in_progress))
        return;
    if (!game_time_globals || !game_time_globals->initialized || game_time_globals->time < 300)
        return;

    unsigned char any_dead = 0, all_dead = 0;
    players_death_status_calculate(&any_dead, &all_dead);
    if (all_dead != 0)
        return;

    s_game_state_header *header = game_state_current_header();
    if (!header || !game_state_header_valid(header))
        return;

    s_scenario_game_state *state = &header->scenario.state;
    state->flags = 1;
    state->zone_set_index = global_zone_set_index;
    state->active_structure_bsp_mask = g_active_structure_bsp_mask;
    state->active_designer_zone_mask = g_active_designer_zone_mask;
    state->touched_structure_bsp_mask = g_touched_structure_bsp_mask;
    state->active_cinematic_zone_mask = g_active_cinematic_zone_mask;
    state->touched_cinematic_zone_mask = g_touched_cinematic_zone_mask;

    const unsigned int ticks = (unsigned int)game_time_globals->time;
    game_state_lock_and_halt_render_thread(0);
    port_saved_games_compress_and_store(
        header, sizeof(s_game_state_header),
        game_state_globals.game_state_buffer, k_game_state_file_size,
        PORT_SAVE_KIND_CHECKPOINT, 0, ticks, 0, 0);
    game_state_unlock_and_resume_render_thread(0);
}
#endif

void game_state_initialize_for_new_map()
{
    game_state_reset_mapping(0);
    game_state_globals.initialized = true;
    game_state_globals.active = false;
    game_state_globals.pending = false;
    game_state_globals.index = 0;
    memset(game_state_globals.headers, 0, sizeof(game_state_globals.headers));
    game_state_globals.current_index = -1;
    memset(game_state_current_header(), 0, sizeof(s_game_state_header));
    game_state_initialize_scenario(&game_state_current_header()->scenario);
    game_state_current_header()->size = game_state_globals.header_size;
    csstrnzcpy(game_state_current_header()->scenario_name, g_cache_file_globals.header.scenario_path, 256);
    csstrnzcpy(game_state_current_header()->build, "11855.07.08.20.2317.halo3_ship", 32);
    game_state_current_header()->checksum =
        crc_checksum_buffer(-1, &g_cache_file_globals.header.digest.hashes[2], sizeof(s_network_http_request_hash));
    memcpy(&game_state_current_header()->game_options, &tls_game_globals()->options, sizeof(game_options));
    game_state_globals.loaded_from_persistent_storage = false;
    g_game_state_checkpoint_autosave_armed = false;
    g_game_state_autosave_rollback_pending = false;
}

void game_state_initialize_for_new_structure_bsp(unsigned long bsp_index)
{
    s_scenario_game_state *__restrict state = &game_state_current_header()->scenario.state;
    state->flags = 1;
    state->zone_set_index = global_zone_set_index;
    state->active_structure_bsp_mask = g_active_structure_bsp_mask;
    state->active_designer_zone_mask = g_active_designer_zone_mask;
    state->touched_structure_bsp_mask = g_touched_structure_bsp_mask;
    state->active_cinematic_zone_mask = g_active_cinematic_zone_mask;
    state->touched_cinematic_zone_mask = g_touched_cinematic_zone_mask;
}

void game_state_initialize_for_new_designer_zone_set(const s_game_non_bsp_zone_set *new_zone_set)
{
    s_scenario_game_state *__restrict state = &game_state_current_header()->scenario.state;
    state->flags = 1;
    state->zone_set_index = global_zone_set_index;
    state->active_structure_bsp_mask = g_active_structure_bsp_mask;
    state->active_designer_zone_mask = g_active_designer_zone_mask;
    state->touched_structure_bsp_mask = g_touched_structure_bsp_mask;
    state->active_cinematic_zone_mask = g_active_cinematic_zone_mask;
    state->touched_cinematic_zone_mask = g_touched_cinematic_zone_mask;
}

void game_state_initialize() {}

void game_state_dispose() {}

void game_state_dispose_from_old_map() {}

void game_state_dispose_from_old_structure_bsp(unsigned long structure_bsp_mask) {}

void game_state_dispose_from_old_designer_zone_set(const s_game_non_bsp_zone_set *old_zone_set) {}

void game_state_restore_internal(long game_state_index) {}

void game_state_save()
{
    main_set_idle_recursion(1);
    game_state_globals.count = 0;
    game_state_globals.last_time = game_time_globals->time;
    game_state_globals.pending = game_state_globals.active;
    game_state_globals.index = (game_state_globals.index + 1) % game_state_globals.size;
    game_state_lock_and_halt_render_thread(0x200);
    if (g_game_state_async_file_state.storage_mode != 1)
    {
        game_state_save_async(game_state_globals.index);
    }
    else
    {
        g_game_state_async_file_state.memory_save_valid = false;
        memcpy(g_game_state_async_file_state.memory_save_address, g_game_state_async_file_state.primary_buffer_address,
               g_game_state_async_file_state.save_buffer_size);
        g_game_state_async_file_state.memory_save_size = g_game_state_async_file_state.save_buffer_size;
        game_state_update_hash(0, g_game_state_async_file_state.memory_save_address);
        g_game_state_async_file_state.memory_save_valid = true;
    }
    game_state_unlock_and_resume_render_thread(0x200);
    game_state_globals.active = true;
    memcpy(&game_state_globals.headers[game_state_globals.index], game_state_globals.current_state,
           sizeof(game_state_globals.headers[0]));
    if (g_game_state_async_file_state.storage_mode == 1)
    {
        if (g_game_state_checkpoint_autosave_armed && g_game_state_async_file_state.memory_save_valid &&
            game_state_should_autosave_checkpoint())
        {
            saved_game_files_write_saved_game_state(
                (const game_state_header *)g_game_state_async_file_state.memory_save_address,
                sizeof(s_game_state_header), g_game_state_async_file_state.memory_save_address, k_game_state_file_size);
        }
        g_game_state_checkpoint_autosave_armed = false;
    }
    g_game_state_autosave_rollback_pending = false;
    main_time_reset();
    players_update_for_checkpoint();
    main_set_idle_recursion(0);
}

void game_state_prepare_for_revert()
{
    if (!game_campaign_is_multiplayer() && (tls_game_globals()->options.primary_skulls & 1u) != 0 &&
        game_state_should_autosave_checkpoint())
    {
        game_state_delete_campaign_session_autosave(&tls_game_globals()->options);
        return;
    }
    if (game_state_globals.active && game_state_globals.pending &&
        (float)(unsigned long)(game_time_globals->time - game_state_globals.last_time) *
                game_time_globals->tick_length <
            8.0f)
    {
        game_state_globals.count = game_state_globals.count + 1;
        if (game_state_globals.count < 5)
            return;
        game_state_globals.active = true;
        game_state_globals.pending = false;
        game_state_globals.index = (game_state_globals.index + 1) % game_state_globals.size;
        if (g_game_state_async_file_state.storage_mode != 1 && game_state_globals.size > 1)
            g_game_state_autosave_rollback_pending = true;
        return;
    }
    game_state_globals.count = 0;
}

// The image's 140 bytes at 0x96df48 are all zero.
extern "C"
{
    s_game_state_pending_request g_game_state_pending_request;
}

extern "C" void game_state_write_scratch_file(const char *name)
{
    long mode = 0;
    long authoritative = true;
    game_globals_storage *globals = tls_game_globals();
    signed char simulation = globals->options.simulation_type;
    if (simulation == 2 || simulation == 4)
        authoritative = false;
    unsigned char simulation_allowed = (unsigned char)authoritative;
    if (!simulation_allowed)
    {
        if ((unsigned long)(simulation - 4) <= 1)
            simulation_allowed = true;
        if (!simulation_allowed)
            goto no_simulation;
    }
    if (game_is_cooperative())
    {
    no_simulation:
        mode = 200;
    }
    else
    {
        if (game_in_progress())
            simulation_globals_get()->world->m_gamestate_flushed_outside_game_tick = true;
    }
    game_state_lock_and_halt_render_thread(mode);
    bool success = false;
    char *buffer = game_state_globals.game_state_buffer;
    s_game_state_scratch_file file;
    s_file_reference *reference = &file.reference;
    unsigned long error;
    file_create_parent_directories_if_not_present(reference);
    if (!file_exists(reference))
        file_create(reference);
    if (file_open(reference, 2, &error))
    {
        success = file_write(reference, k_game_state_file_size, buffer);
        file_close(reference);
    }
    game_state_unlock_and_resume_render_thread(mode);
    if (g_game_state_pending_request.armed != 0 && strncmp(g_game_state_pending_request.name, name, 128) == 0)
    {
        if (success != 0 && g_suppress_upload_debug == 0)
        {
            file.suppress_upload_debug = g_suppress_upload_debug;
            main_set_idle_recursion(1);
            main_set_idle_recursion(0);
        }
        g_game_state_pending_request.armed = 0;
    }
}

bool game_state_saved_game_header_valid(const game_state_header *header)
{
    bool valid = true;
    valid &= header->game_options.game_mode == 1;
    valid &= header->game_options.language >= 0 && header->game_options.language < 12;
    valid &= levels_get_campaign_map_index(header->game_options.campaign_id, header->game_options.map_id) != -1;
    valid &= header->game_options.campaign_difficulty >= 0 && header->game_options.campaign_difficulty < 4;
    valid &= header->game_options.campaign_insertion_point >= 0 && header->game_options.campaign_insertion_point < 4;
    valid &= header->game_options.campaign_metagame_scoring >= 0 && header->game_options.campaign_metagame_scoring < 3;
    return valid;
}

void game_state_update_hash(unsigned char clear_header, void *address)
{
    char *buffer;
    s_game_state_header *header;
    if (address == 0)
    {
        buffer = game_state_globals.game_state_buffer;
        header = game_state_current_header();
    }
    else
    {
        buffer = (char *)address;
        header = (s_game_state_header *)address;
    }
    if (clear_header != 0)
    {
        long *marks = (long *)&header->scenario.digest;
        marks[0] = -0x44444445;
        marks[1] = -0x44444445;
        marks[2] = -0x44444445;
        marks[3] = -0x44444445;
        marks[4] = -0x44444445;
    }
    else
    {
        transport_secure_random(20, header->scenario.hash_salt);
        game_state_digest_payload *payload = &header->scenario.digest_payload;
        payload->parts[0] = 0;
        payload->parts[1] = 0;
        payload->tail = 0;
        s_network_http_request_hash *hash = (s_network_http_request_hash *)payload;
        s_network_http_request_hash computed;
        if (security_calculate_hash(buffer, k_game_state_file_size, true, &computed))
        {
            *hash = computed;
        }
    }
}

bool game_state_header_valid(s_game_state_header *header)
{
    bool valid = false;
    if (shell_build_string_is_compatible(header->build) &&
        (unsigned long)header->size == (unsigned long)game_state_globals.header_size &&
        strlen(header->scenario_name) != 0)
    {
        char error[512];
        if (game_options_verify(&header->game_options, error, sizeof(error)))
        {
            valid = true;
        }
    }
    return valid;
}

bool game_state_header_matches(const s_game_state_header *current_header, s_game_state_header *file_header)
{
    bool matches = false;
    if (game_state_header_valid(file_header) &&
        strcmp(current_header->scenario_name, file_header->scenario_name) == 0 &&
        current_header->checksum == file_header->checksum &&
        game_options_match(&current_header->game_options, &file_header->game_options) &&
        scenario_game_states_match(&current_header->scenario.state, &file_header->scenario.state))
    {
        matches = true;
    }
    return matches;
}

extern "C" bool game_state_verify_hash(s_game_state_header *external_header, bool allow_sentinel)
{
    GetTickCount();
    bool valid = false;
    char *buffer;
    s_game_state_header *header;
    s_network_http_request_hash saved;
    s_network_http_request_hash actual;
    if (external_header == 0)
    {
        buffer = game_state_globals.game_state_buffer;
        header = (s_game_state_header *)game_state_globals.current_state;
    }
    else
    {
        buffer = (char *)external_header;
        header = external_header;
    }
    if (allow_sentinel)
    {
        memset(&saved, 0xbb, sizeof(saved));
        if (memcmp(&header->scenario.digest, &saved, sizeof(saved)) == 0)
            valid = true;
    }
    if (!valid)
    {
        game_state_digest_payload *digest = &header->scenario.digest_payload;
        memcpy(&saved, digest, sizeof(saved));
        memset(digest, 0, sizeof(saved));
        valid = text_group_verify_digest(buffer, k_game_state_file_size, true, &saved, &actual);
        memcpy(digest, &saved, sizeof(saved));
    }
    if (valid)
        GetTickCount();
    else if (external_header == 0)
        main_halt_and_display_errors();
    return valid;
}

void game_state_set_revert_time(long)
{
    game_state_globals.revert_time = game_time_globals->time;
    game_time_set_pause_reason(0, 2);
}

bool game_state_saved_game_matches_session(const game_state_header *header)
{
    if (!header || !game_state_is_local_saveable_campaign(&header->game_options))
        return false;
    const long saved_player_count = game_state_count_options_players(&header->game_options);
    long session_player_count = 0;
    if (user_interface_squad_exists())
    {
        long total = user_interface_squad_get_player_count();
        long local = user_interface_squad_get_local_player_count();
        if (total != local)
            return false;
        session_player_count = total;
    }
    else
    {
        session_player_count = game_state_count_options_players(&tls_game_globals()->options);
    }
    if (saved_player_count < 1 || saved_player_count != session_player_count)
        return false;

    bool result = false;
    e_campaign_id campaign_id;
    e_map_id map_id;
    if (network_life_cycle_session_get_map(&campaign_id, &map_id))
    {
        e_campaign_difficulty_level difficulty = user_interface_game_settings_get_campaign_difficulty();
        int cheater_result = ((int (*)(void))network_banhammer_find_cheaters_in_current_session)();
        int field_result = network_life_cycle_session_get_primary_skulls();
        int precache_result = network_life_cycle_session_get_global_map_precache_status();
        if (campaign_id == header->game_options.campaign_id && map_id == header->game_options.map_id)
        {
            if (difficulty == header->game_options.campaign_difficulty)
            {
                if ((short)cheater_result == header->game_options.campaign_insertion_point)
                {
                    if (field_result == header->game_options.primary_skulls)
                    {
                        if (precache_result == header->game_options.secondary_skulls)
                        {
                            result = true;
                        }
                    }
                }
            }
        }
    }
    return result;
}

bool game_state_read_game_options_from_persistent_storage_blocking(e_controller_index controller_index,
                                                                   game_options *options)
{
    bool result = false;
    s_game_state_header header;
    if (saved_game_files_get_game_state_options(controller_index, &header, sizeof(header)))
    {
        memcpy(options, &header.game_options, sizeof(*options));
        result = true;
    }
    return result;
}

// Compressed saves retain a 64 KiB header before the compressor stream.

extern "C" bool game_state_compress_current_state(s_game_state_compressed_buffer *context, long unused,
                                                  unsigned long flags, void **buffer_out, unsigned long *size_out)
{
    char *buffer = game_state_globals.game_state_buffer;
    game_state_lock_and_halt_render_thread(0);
    bool result = game_state_compress_buffer(context, flags, buffer, k_game_state_file_size, buffer_out, size_out);
    game_state_unlock_and_resume_render_thread(0);
    if (result)
        context->last = 3;
    return result;
}

extern "C" bool game_state_compress_buffer(s_game_state_compressed_buffer *context, unsigned long flags,
                                           const void *data, unsigned long data_size, void **__restrict buffer_out,
                                           unsigned long *size_out)
{
    bool result = false;
    e_zlib_compression_level compression_level;
    if (flags >= 1)
        compression_level = _zlib_compression_level_best;
    else
    {
        compression_level = (e_zlib_compression_level)_rotl(1, 0);
    }
    context->last = result;
    memset(context->compressed_buffer, 0, context->compressed_size);
    memcpy(context->compressed_buffer->header_copy, data, sizeof(context->compressed_buffer->header_copy));
    unsigned long compressed_size;
    if (!runtime_data_compress(data, data_size, &context->compressed_buffer->compressor, &compressed_size,
                               context->compressed_size - (long)sizeof(context->compressed_buffer->header_copy),
                               compression_level, context->buffer_size, context->buffer))
    {
        context->extra = 0;
        context->last = 4;
    }
    else
    {
        result = 1;
        context->extra = compressed_size + sizeof(context->compressed_buffer->header_copy);
    }
    if (result)
    {
        *buffer_out = context->compressed_buffer;
        *size_out = context->extra;
    }
    return result;
}

extern "C" unsigned char game_state_load_from_compressed_buffer(s_game_state_compressed_buffer *state, int p1, int p2,
                                                                int p3)
{
    bool loaded = false;
    s_game_state_header *header = (s_game_state_header *)state->compressed_buffer->header_copy;
    state->last = 2;
    if (state->extra <= (long)sizeof(state->compressed_buffer->header_copy))
        state->last = 9;
    else if (!game_state_header_valid(header))
        state->last = 6;
    else
    {
        bool valid = false;
        game_options_validate_variants(&header->game_options);
        if (!game_state_prepare_game_from_header(header, true, false, &valid))
            state->last = 7;
        else if (game_state_header_matches((const s_game_state_header *)game_state_globals.current_state, header))
        {
            unsigned long decompressed_size = 0;
            char *destination = game_state_globals.game_state_buffer;
            long saved_state = tls_game_globals()->options.game_playback;
            game_state_prepare_for_load(0);
            bool decompressed = state->compressed_buffer->compressor.game_state_decompress_buffer_and_load(
                (unsigned long)state->extra - sizeof(state->compressed_buffer->header_copy), destination,
                &decompressed_size, k_game_state_file_size, state->buffer_size, state->buffer);
            if (!decompressed)
                state->last = 5;
            else
                loaded = true;
            loaded &= game_state_verify_hash(0, false);
            game_globals_storage *game = tls_game_globals();
            bool in_progress = false;
            if (game && game->in_progress && !game->initializing && game->map_active)
                in_progress = true;
            if (in_progress && game_is_cooperative() && game->options.game_mode == 2)
                saved_film_update_state_checkpoint();
            tls_game_globals()->options.game_playback = (short)saved_state;
            tls_game_globals()->options.record_saved_film = false;
            game_state_call_before_load_procs();
            game_state_handle_after_load(0);
            game_state_handle_coop_load();
        }
        else
            state->last = 8;
    }
    if (loaded)
        state->last = 0;
    return loaded;
}

void c_game_state_compressor_listener::set_mode(long mode, s_game_state_buffer_description *description)
{
    if (mode == 1)
    {
        description->size = 0;
        description->type = 0;
        return;
    }
    description->type = 2;
    description->size = 0x400000;
}

static __forceinline s_game_state_memory_mapping *game_state_memory_mapping()
{
    return &g_game_state_async_file_state;
}

static __forceinline bool game_state_save_type_uses_mapping(long save_type)
{
    return save_type == 4 || save_type == 5 || save_type == 6;
}

static __forceinline bool game_state_save_type_loads_from_mapping(long save_type)
{
    return save_type == 3 || save_type == 5;
}

void c_game_state_save_listener::set_mode(long save_type, s_game_state_buffer_description *description)
{
    if (game_state_save_type_uses_mapping(save_type))
    {
        description->type = 2;
        description->size = game_state_memory_mapping()->save_buffer_size;
    }
    else
    {
        description->type = 0;
        description->size = 0;
    }
}

void c_game_state_load_listener::set_mode(long save_type, s_game_state_buffer_description *description)
{
    if (game_state_save_type_uses_mapping(save_type) || game_state_save_type_loads_from_mapping(save_type))
    {
        description->type = 2;
        description->size = game_state_memory_mapping()->save_buffer_size;
    }
    else
    {
        description->type = 0;
        description->size = 0;
    }
}

int game_state_compute_hash_async(void)
{
    game_state_update_hash(0, g_game_state_async_file_state.async_save_address);
    __lwsync();
    _InterlockedExchange(&g_game_state_async_file_state.hash_done.value, 1);
    return 1;
}

template <long k_maximum_count> const char *c_static_string<k_maximum_count>::print(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    _vsnprintf(m_string, k_maximum_count - 1, format, args);
    m_string[k_maximum_count - 1] = 0;
    return m_string;
}
template const char *c_static_string<1536>::print(const char *format, ...);

static __forceinline unsigned long data_decompressed_size(const void *buffer, unsigned long size)
{
    unsigned long result = 0;
    if (size >= 4)
        result = *(const unsigned long *)buffer;
    return result;
}
bool c_game_state_compressor::game_state_decompress_buffer_and_load(unsigned long buffer_size, void *destination,
                                                                    unsigned long *destination_size, long capacity,
                                                                    long scratch_size, void *scratch_buffer)
{
    bool success = false;
    s_memory_pool *pool =
        fixed_memory_pool_new("zlib pool", scratch_buffer, scratch_size, _memory_pool_callback_list_none);
    if (pool)
    {
        s_blam_zlib_memory memory;
        blam_zlib_initialize(pool, &memory);
        *destination_size = data_decompressed_size(((const void *)this), buffer_size);
        if (uncompress2((unsigned char *)destination, destination_size, (const unsigned char *)((const void *)this) + 4,
                        buffer_size, blam_zlib_malloc, blam_zlib_free, &memory) == 0)
            success = true;
        blam_zlib_dispose(&memory);
    }
    return success;
}

static __forceinline s_game_state_file_handle game_state4_file_handle(void *value)
{
    s_game_state_file_handle result = {value};
    return result;
}
static __forceinline s_file_handle game_state_make_file_handle(void *value)
{
    s_file_handle result = {value};
    return result;
}
void game_state_update_async_save(void *)
{
    bool finished = false;
    s_async_task task;
    switch (g_game_state_async_file_state.async_save_state)
    {
    case 2:
    {
        memset(&task, 0, sizeof(task));
        g_game_state_async_file_state.async_save_state = 3;
        __lwsync();
        _InterlockedExchange(&g_game_state_async_file_state.hash_done.value, 0);
        long result = ::async_task_add_ex(_async_priority_blocking_generic, &task, _async_category_saved_games,
                                          (e_async_completion (*)(s_async_task *))game_state_compute_hash_async,
                                          &g_game_state_async_file_state.hash_done, true);
        g_game_state_async_file_state.async_task_id = result;
        if (result == -1)
        {
            saved_game_files_cancel_async_autosave();
            finished = 1;
        }
        break;
    }
    case 3:
    {
        long sync_value = g_game_state_async_file_state.hash_done.value;
        __lwsync();
        if (sync_value == 0)
            break;
        long slot = g_game_state_async_file_state.save_slot;

        g_game_state_async_file_state.async_task_id = -1;
        c_write_position_flags flags;
        ((long (*)(s_game_state_file_handle, void *, long, unsigned long, c_write_position_flags, long, long, bool,
                   c_synchronized_long *, c_synchronized_long *))async_write_position_ex)(
            game_state4_file_handle(g_game_state_async_file_state.file_handles[slot]),
            g_game_state_async_file_state.async_save_address, g_game_state_async_file_state.save_buffer_size, 0, flags,
            8, 5, true, &g_game_state_async_file_state.bytes_written, &g_game_state_async_file_state.write_done);
        g_game_state_async_file_state.async_save_state = 4;
    }
    // fall through: the write just started may already be done
    case 4:
    {
        long pending = g_game_state_async_file_state.write_done.value;
        __lwsync();
        if (pending != 0)
        {
            long written = g_game_state_async_file_state.bytes_written.value;
            __lwsync();
            g_game_state_async_file_state.slot_valid[g_game_state_async_file_state.save_slot] =
                (g_game_state_async_file_state.save_buffer_size - written == 0);
            if (g_game_state_async_file_state.slot_valid[g_game_state_async_file_state.save_slot] &&
                saved_game_files_has_prepared_async_autosave())
            {
                if (saved_game_files_start_async_autosave_commit(g_game_state_async_file_state.async_save_address))
                {
                    g_game_state_async_file_state.async_save_state = 5;
                    break;
                }
            }
            else
            {
                saved_game_files_cancel_async_autosave();
            }
            finished = 1;
        }
        break;
    }
    case 5:
    {
        if (saved_game_files_is_async_autosave_commit_done())
        {
            saved_game_files_finish_async_autosave();
            finished = 1;
        }
        break;
    }
    default:
        finished = 1;
        break;
    }
    if (finished != 0)
    {
        ::game_state_call_after_load_procs(3, g_game_state_async_file_state.async_save_address);
        g_game_state_async_file_state.async_save_address = 0;
        g_game_state_async_file_state.async_save_state = 0;
    }
}

void c_game_state_save_listener::update(void *buffer)
{
    game_state_update_async_save(buffer);
}

void c_game_state_save_listener::dispose(void *buffer)
{
    game_state_wait_for_async_save(buffer);
}

void game_state_wait_for_async_save(void *buffer)
{
    while (g_game_state_async_file_state.async_save_address != 0)
    {
        game_state_update_async_save(buffer);
        if (g_game_state_async_file_state.async_save_address == 0)
            break;
        SwitchToThread();
    }
}

// PC build only: on Xbox the image holds the object's vtable word (0x3cb88) and nothing in
// this unit constructs it.
c_game_state_save_listener g_game_state_save_listener;

extern "C" void game_state_save_async(int p0)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    g_game_state_async_file_state.save_slot = p0;
    g_game_state_async_file_state.slot_valid[p0] = 0;
    const bool autosave = g_game_state_checkpoint_autosave_armed && game_state_should_autosave_checkpoint();
    g_game_state_checkpoint_autosave_armed = false;
    g_game_state_async_file_state.async_save_address = game_state_procs_try_and_get_slot(
        3, 2, g_game_state_async_file_state.save_buffer_size, &g_game_state_save_listener);
    if (g_game_state_async_file_state.async_save_address != 0)
    {
        g_game_state_async_file_state.async_save_state = 1;
        g_game_state_async_file_state.async_task_id = -1;
        __lwsync();
        _InterlockedExchange(&g_game_state_async_file_state.hash_done.value, 0);
        __lwsync();
        _InterlockedExchange(&g_game_state_async_file_state.write_done.value, 0);
        __lwsync();
        _InterlockedExchange(&g_game_state_async_file_state.bytes_written.value, 0);
        memcpy(g_game_state_async_file_state.async_save_address, g_game_state_async_file_state.primary_buffer_address,
               g_game_state_async_file_state.save_buffer_size);
        if (autosave)
            saved_game_files_prepare_async_autosave(
                (const game_state_header *)g_game_state_async_file_state.primary_buffer_address);
        else
            saved_game_files_cancel_async_autosave();
        g_game_state_async_file_state.async_save_state = 2;
        game_state_update_async_save(g_game_state_async_file_state.async_save_address);
        return;
    }
    game_state_update_hash(0, 0);
    c_synchronized_long done(0);
    c_synchronized_long bytes_written(0);
    c_write_position_flags flags;
    s_game_state_file_handle file = game_state4_file_handle(g_game_state_async_file_state.file_handles[p0]);
    async_write_position_ex(file.value, g_game_state_async_file_state.primary_buffer_address,
                            g_game_state_async_file_state.save_buffer_size, 0, flags, 8, 6, true, &bytes_written,
                            &done);
    async_block_until_done(&done, simple_yield_function, 1, 0, 0, 0);
    g_game_state_async_file_state.slot_valid[p0] =
        (bytes_written.peek() == g_game_state_async_file_state.save_buffer_size);
    if (g_game_state_async_file_state.slot_valid[p0] && autosave)
    {
        saved_game_files_write_saved_game_state(
            (const game_state_header *)g_game_state_async_file_state.primary_buffer_address,
            sizeof(s_game_state_header), g_game_state_async_file_state.primary_buffer_address, k_game_state_file_size);
    }
}

// PC build only: on Xbox both slots are the shared empty body at 0x5bec98 and the image
// holds the object's vtable word (0x3cb94).
void c_game_state_load_listener::update(void *buffer) {}

void c_game_state_load_listener::dispose(void *buffer) {}

c_game_state_load_listener g_game_state_load_listener;

extern "C" bool game_state_load_from_slot(long index, unsigned long flags)
{
    bool success = false;
    void *pending = g_game_state_async_file_state.async_save_address;
    if (pending != 0)
        game_state_wait_for_async_save(pending);
    if (g_game_state_async_file_state.slot_valid[index] != 0)
    {
        void *buffer = game_state_procs_try_and_get_slot(4, 2, g_game_state_async_file_state.save_buffer_size,
                                                         &g_game_state_load_listener);
        g_game_state_async_file_state.load_buffer_address = buffer;
        if (buffer == 0)
        {
            game_state_prepare_for_load(flags);
            main_set_idle_recursion(1);
        }
        c_synchronized_long done(0);
        c_synchronized_long bytes_read(0);
        async_read_position(g_game_state_async_file_state.file_handles[index],
                            buffer != 0 ? buffer : g_game_state_async_file_state.primary_buffer_address,
                            g_game_state_async_file_state.save_buffer_size, 0, 8, 9, &bytes_read, &done);
        async_block_until_done(&done, simple_yield_function, 0, 0, 0, 0);
        success = bytes_read.peek() == g_game_state_async_file_state.save_buffer_size;
        if (buffer != 0)
        {
            if (success)
            {
                success = game_state_verify_hash((s_game_state_header *)buffer, false) & success;
                if (success)
                {
                    game_state_prepare_for_load(flags);
                    memcpy(g_game_state_async_file_state.primary_buffer_address, buffer,
                           g_game_state_async_file_state.save_buffer_size);
                    game_state_call_before_load_procs();
                    game_state_handle_after_load(flags);
                }
            }
            game_state_call_after_load_procs(4, g_game_state_async_file_state.load_buffer_address);
            g_game_state_async_file_state.load_buffer_address = 0;
        }
        else
        {
            bool valid = game_state_verify_hash(0, false);
            success = valid & success;
            game_state_call_before_load_procs();
            game_state_handle_after_load(flags);
            main_set_idle_recursion(0);
        }
    }
    return success;
}

extern "C" void game_state_close_save_files(void)
{
    g_game_state_procs.entries[3].handler = 0;
    g_game_state_procs.entries[4].handler = 0;
    if (g_game_state_async_file_state.storage_mode != 1)
    {
        c_synchronized_long done(0);
        for (short i = 0; (unsigned short)i < 2; i++)
        {
            async_close_file(game_state_make_file_handle(g_game_state_async_file_state.file_handles[i]),
                             _async_category_saved_games, _async_priority_blocking_below_sound, &done);
            async_block_until_done(&done, simple_yield_function, 0, 0, 0, 0);
        }
        if (g_utility_drive_mounted != 0)
            XFlushUtilityDrive();
        g_game_state_async_file_state.slot_valid[2] = 0;
    }
    else if (g_game_state_async_file_state.memory_save_address != 0)
    {
        g_game_state_async_file_state.memory_save_address = 0;
    }
}

// Shipped-image .rdata word at 0x340a4: the 32767 bound game_results_clamp_high loads.
// Hosted in this TU (which never reads it): a same-TU visible initializer folds the clamp's
// .rdata load into `li r11, 32767` plus a stack spill; the load must survive.
const long k_game_results_maximum_statistic = 32767;

// The render fence id game_state_prepare_for_load blocks on; the image holds -1 (idle).
extern "C"
{
    volatile int g_game_state_render_fence = -1;
}

// The Xbox address aliases reach the same fence and shader allocation.
extern "C"
{
    s_contrail_layout g_contrail_export_layout = {g_game_state_render_fence, g_rasterizer_gpr_allocation};
    s_contrail_layout g_light_volume_gpu_layout = {g_game_state_render_fence, g_rasterizer_gpr_allocation};
    s_contrail_layout g_rasterizer_particle_submission_state = {g_game_state_render_fence, g_rasterizer_gpr_allocation};
}

// The image's five after-load handlers in slot order (0x74b13c..0x74b150).
extern "C"
{
    void (*g_game_state_load_callbacks[5])(long) = {havok_save_to_game_state, game_state_reset_mapping,
                                                    game_sound_clear, (void (*)(long))bink_playback_abort_movie,
                                                    simulation_prepare_to_load_saved_game};
}

extern "C" void game_state_prepare_for_load(int arg)
{
    int fence;
    long token;
    int *marks;
    g_game_state_shared_lock.render_thread_lock =
        ::_internal_halt_render_thread_and_lock_resources("..\\saved_games\\game_state_procs.cpp", 0x134);
    fence = g_game_state_render_fence;
    D3DDevice_IsFencePending(fence);
    D3DDevice_BlockOnFence(fence);
    g_game_state_shared_lock.lock.set(1);
    token = ::tag_resources_lock_game();
    for (short i = 0; (unsigned short)i < 5; ++i)
        g_game_state_load_callbacks[i](arg);
    ::tag_resources_unlock_game(token);
    _InterlockedExchange(&g_game_state_lock.value, 1);
    marks = (int *)&game_state_current_header()->scenario.digest;
    memset(marks, 0xdd, sizeof(game_state_current_header()->scenario.digest));
}

void game_state_shell_dispose(void)
{
    if (g_game_state_async_file_state.async_save_address != 0)
        game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
    saved_game_files_wait_for_async_autosave(-1);
    g_game_state_checkpoint_autosave_armed = false;
    g_game_state_autosave_rollback_pending = false;
    restricted_region_unlock_primary(0);
    restricted_region_unlock_primary(1);
    restricted_region_unlock_primary(2);
    restricted_region_unlock_primary(3);
    restricted_region_destroy(0);
    restricted_region_destroy(1);
    restricted_region_destroy(2);
    restricted_region_destroy(3);
    g_game_state_async_file_state.address = 0;
    g_game_state_async_file_state.size = 0;
    g_game_state_async_file_state.primary_buffer_address = 0;
    g_game_state_async_file_state.primary_buffer_capacity = 0;
    g_game_state_async_file_state.allocated = 0;
    ((c_allocation_base *)&g_runtime_state_allocation)->deallocate(game_state_globals.compressed.buffer);
    if (game_state_globals.compressed.compressed_buffer)
        ::game_state_call_after_load_procs(5, game_state_globals.compressed.compressed_buffer);
    g_game_state_procs.entries[5].handler = 0;
    game_state_globals.compressed.compressed_buffer = 0;
    game_state_globals.compressed.compressed_size = 0;
    game_state_globals.compressed.buffer = 0;
    game_state_globals.compressed.buffer_size = 0;
    game_state_globals.compressed.extra = 0;
    game_state_globals.compressed.active = false;
    game_state_globals.compressed.acquire_requested = false;
    game_state_globals.compressed.last = 0;
    game_state_close_save_files();
    memset(&game_state_globals, 0, sizeof(game_state_globals));
}

static __forceinline bool game_state_user_is_active(long user)
{
    bool result = false;
    if (user != -1)
        result = player_mapping_globals->player_indices[user] + 1 != 0;
    return result;
}
extern "C" void game_state_handle_coop_load(void)
{
    game_globals_storage *game_globals = tls_game_globals();
    if (game_in_progress() && game_is_cooperative())
    {
        if (game_globals->options.game_mode == 1)
            game_state_save();
        long lock = ::tag_resources_lock_game();
        if (game_is_cooperative())
            players_remap_cooperative_users(1);
        ::tag_resources_unlock_game(lock);
        memset(&g_saved_film_timer_globals.authored_camera_users, 0,
               sizeof(g_saved_film_timer_globals.authored_camera_users));
        for (long user = 0; user < 4; user++)
        {
            if (!game_state_user_is_active(user))
                continue;
            s_controllers *const &controllers = tls_director_globals();
            c_director *user_director = controllers->directors[user].get_director();
            if (user_director->get_type() == 1)
            {
                s_controllers *g = tls_director_globals();
                c_saved_film_director *director =
                    static_cast<c_saved_film_director *>(g->directors[user].get_director());
                director->m_adjusting_playback_speed = false;
                float f0 = -g_camera_globals.saved_film_revert_transition_time;
                g->transition = f0;
                g->transition_remaining = f0;
            }
        }
    }
}

static __forceinline unsigned char game_state_saved_file_valid(long index)
{
    unsigned char valid;
    if (g_game_state_async_file_state.storage_mode != 1)
    {
        if (g_game_state_async_file_state.async_save_address != 0)
            game_state_wait_for_async_save(g_game_state_async_file_state.async_save_address);
        valid = g_game_state_async_file_state.slot_valid[index];
    }
    else
    {
        valid = g_game_state_async_file_state.memory_save_valid;
    }
    return valid;
}
void game_state_revert(unsigned long flags)
{
    bool reverted = false;
    if (game_state_globals.active && game_state_saved_file_valid(game_state_globals.index))
    {
        s_game_state_header header;
        memcpy(&header, &game_state_globals.headers[game_state_globals.index], sizeof(header));
#if !defined(_XBOX) || defined(__clang__)
        // If campaign difficulty was changed live in the Pause Menu after the last checkpoint was saved,
        // game_options_match() would otherwise reject the checkpoint and force main_globals.reset_map = true
        // (restarting the entire mission!). Temporarily align live difficulty to the checkpoint header so the
        // revert succeeds cleanly, then re-apply the player's chosen live difficulty right after.
        bool restore_live_difficulty = false;
        short desired_live_difficulty = 1;
        game_globals_storage *live_game = tls_game_globals();
        if (live_game && game_state_is_local_saveable_campaign(&live_game->options) &&
            header.game_options.game_mode == 1 &&
            header.game_options.campaign_difficulty >= 0 && header.game_options.campaign_difficulty < 4 &&
            live_game->options.campaign_difficulty != header.game_options.campaign_difficulty)
        {
            restore_live_difficulty = true;
            desired_live_difficulty = live_game->options.campaign_difficulty;
            live_game->options.campaign_difficulty = header.game_options.campaign_difficulty;
            if (s_game_state_header *cur_hdr = game_state_current_header())
                cur_hdr->game_options.campaign_difficulty = header.game_options.campaign_difficulty;
        }
#endif
        if (game_state_header_valid(&header) && game_state_prepare_game_from_header(&header, true, false, 0) &&
            game_state_header_matches(game_state_current_header(), &header))
        {
            unsigned long base = (flags & 1) << 4;
            unsigned long load_flags = base | 32;
            bool second = ((flags >> 1) & 1) != 0;
            if (!second)
                load_flags = base & ~32u;
            bool loaded;
            if (g_game_state_async_file_state.storage_mode != 1)
            {
                loaded = game_state_load_from_slot(game_state_globals.index, load_flags);
            }
            else
            {
                bool success = false;
                if (g_game_state_async_file_state.memory_save_valid &&
                    game_state_verify_hash((s_game_state_header *)g_game_state_async_file_state.memory_save_address,
                                           false))
                {
                    game_state_prepare_for_load(load_flags);
                    memcpy(g_game_state_async_file_state.primary_buffer_address,
                           g_game_state_async_file_state.memory_save_address,
                           g_game_state_async_file_state.save_buffer_size);
                    game_state_call_before_load_procs();
                    game_state_handle_after_load(load_flags);
                    success = true;
                }
                loaded = success;
            }
            if (loaded && game_state_header_matches(game_state_current_header(), &header))
            {
                players_update_for_checkpoint();
                if (game_in_progress())
                    simulation_globals_get()->watcher->m_initial_player_update = true;
                reverted = true;
            }
        }
#if !defined(_XBOX) || defined(__clang__)
        if (restore_live_difficulty)
        {
            if (game_globals_storage *g = tls_game_globals())
                g->options.campaign_difficulty = desired_live_difficulty;
            if (s_game_state_header *cur_hdr = game_state_current_header())
                cur_hdr->game_options.campaign_difficulty = desired_live_difficulty;
            network_squad_session_set_campaign_difficulty((e_campaign_difficulty_level)desired_live_difficulty);
        }
#endif
    }
    if (!reverted)
    {
        main_globals.reset_map = true;
        main_globals.reset_map_parameter = false;
    }
    if (g_game_state_autosave_rollback_pending)
    {
        g_game_state_autosave_rollback_pending = false;
        if (reverted && main_globals.shutdown_requested == 0 && game_state_should_autosave_checkpoint())
        {
            game_state_lock_and_halt_render_thread(0);
            memcpy(&game_state_globals.headers[game_state_globals.index], game_state_current_header(),
                   sizeof(game_state_globals.headers[0]));
            saved_game_files_write_saved_game_state((const game_state_header *)game_state_current_header(),
                                                    sizeof(s_game_state_header), game_state_globals.game_state_buffer,
                                                    k_game_state_file_size);
            game_state_unlock_and_resume_render_thread(0);
        }
    }
}

extern "C" unsigned char game_state_prepare_game_from_header(s_game_state_header *header, bool keep_session,
                                                             bool change_game, bool *game_changed)
{
    unsigned char result = true;
    if (!keep_session)
    {
        if ((*network_life_cycle_globals_get()).manager.get_current_state() == 3)
            (*network_life_cycle_globals_get()).in_game.get_flags().bits |= 2;
        network_life_cycle_end();
    }
    header->game_options.game_simulation = 1;
    header->game_options.game_playback = 0;
    game_state_current_header()->game_options.game_simulation = 1;
    game_globals_storage *game = tls_game_globals();
    if (!(game_in_progress() && game_options_match(&game->options, &header->game_options)))
    {
        if (change_game)
        {
            if (game_changed)
                *game_changed = true;
            result = main_game_change_immediate(&header->game_options);
        }
        else
        {
            result = false;
        }
    }
    bool loaded = result && scenario_set_game_state(&header->scenario.state);
    if (loaded)
    {
        long zone_set = global_zone_set_index;
        unsigned long active_bsps = g_active_structure_bsp_mask;
        long non_bsp = g_active_designer_zone_mask;
        long touched = g_touched_structure_bsp_mask;
        long designer = g_active_cinematic_zone_mask;
        long cinematic = g_touched_cinematic_zone_mask;
        s_game_state_scenario *scenario = &game_state_current_header()->scenario;
        scenario->state.flags = 1;
        scenario->state.zone_set_index = zone_set;
        scenario->state.active_structure_bsp_mask = active_bsps;
        scenario->state.active_designer_zone_mask = non_bsp;
        scenario->state.touched_structure_bsp_mask = touched;
        scenario->state.active_cinematic_zone_mask = designer;
        scenario->state.touched_cinematic_zone_mask = cinematic;
    }
    return loaded;
}

void game_state_try_and_load_from_persistent_storage(e_controller_index controller_index)
{
    bool loaded = false;
    bool game_changed = false;
    s_game_state_header header;
    if (saved_game_files_get_game_state_options(controller_index, &header, sizeof(header)) &&
        game_state_header_valid(&header) && game_state_saved_game_matches_session((const game_state_header *)&header) &&
        game_state_prepare_game_from_header(&header, true, true, &game_changed) &&
        game_state_header_matches(game_state_current_header(), &header))
    {
        void *buffer = game_state_procs_try_and_get_slot(4, 2, g_game_state_async_file_state.save_buffer_size,
                                                         &g_game_state_load_listener);
        g_game_state_async_file_state.load_buffer_address = buffer;
        if (buffer != 0)
        {
            if (saved_game_files_get_saved_game_state_header(controller_index, (game_state_header *)buffer,
                                                             k_game_state_file_size) &&
                game_state_verify_hash((s_game_state_header *)buffer, false))
            {
                game_state_prepare_for_load(0x404);
                memcpy(game_state_globals.game_state_buffer, buffer, k_game_state_file_size);
                game_state_call_before_load_procs();
                game_state_handle_after_load(0x404);
                loaded = true;
            }
            game_state_call_after_load_procs(4, g_game_state_async_file_state.load_buffer_address);
            g_game_state_async_file_state.load_buffer_address = 0;
        }
        else
        {
            game_state_prepare_for_load(0x404);
            bool read_ok = saved_game_files_get_saved_game_state_header(
                controller_index, (game_state_header *)game_state_globals.game_state_buffer, k_game_state_file_size);
            bool valid = game_state_verify_hash(0, false);
            loaded = valid & read_ok;
            game_state_call_before_load_procs();
            game_state_handle_after_load(0x404);
        }
        if (loaded)
        {
            if (g_saved_film_timer_globals.film.get_mode() == 1)
                saved_film_notify_game_state_load();
            game_state_save();
            game_state_globals.loaded_from_persistent_storage = true;
        }
    }
    if (!loaded && game_changed)
        main_menu_launch();
}

extern "C" void game_state_process_pending_changes()
{
    if (main_game_globals.game_won)
    {
#ifdef HALO3_BOTS_ENABLED
        campaign_bot_record_win();
#endif
        bool metagame_blocks_change = false;
        if (g_campaing_metagame_globals != 0)
        {
            long flags = g_campaing_metagame_globals->flags;
            if ((flags & 2) != 0)
                metagame_blocks_change = ((unsigned long)flags >> 3) & 1;
        }
        if (metagame_blocks_change == 0)
        {
            if (game_is_cooperative())
            {
                c_gui_screen_widget *screen = g_window_manager.get_screen_by_name(_console_window, 0x100b9);
                if (screen != 0)
                    screen->transition_out_with_transition_type(0, _screen_transition_normal);
            }
            else
            {
                if (tls_game_globals() != 0 && game_state_is_local_saveable_campaign(&tls_game_globals()->options))
                {
                    game_state_delete_campaign_session_autosave(&tls_game_globals()->options);
                    port_saved_games_notify_mission_completed((int)tls_game_globals()->options.map_id);
                }
                bool advanced_to_next_level = false;
                if (simulation_starting_up() && tls_game_globals()->options.game_mode == 1)
                    advanced_to_next_level = main_game_goto_next_level();
                if (advanced_to_next_level == false)
                {
                    bool session_is_established = false;
                    c_network_session *session = 0;
                    bool local_peer_is_leader = false;
                    bool has_session = false;
                    bool in_range;
                    if ((*network_life_cycle_globals_get()).initialized)
                    {
                        long session_state =
                            (*network_life_cycle_globals_get()).manager.m_active_squad_session->m_local_state;
                        __assume(session_state >= 0 && session_state < 16);
                        if (session_state != 0)
                        {
                            session = (*network_life_cycle_globals_get()).manager.m_active_squad_session;
                            has_session = true;
                        }
                    }
                    if (has_session)
                    {
                        in_range =
                            (unsigned long)session->m_local_state >= 4 && (unsigned long)session->m_local_state < 10;
                        if (in_range)
                        {
                            session_is_established = true;
                            bool membership_has_local_leader = false;
                            if (session->m_session_membership.m_current_membership.update_number != -1)
                                membership_has_local_leader = session->m_session_membership.local_peer_index() ==
                                                              session->m_session_membership.leader_peer_index();
                            local_peer_is_leader = membership_has_local_leader;
                        }
                    }
                    if (!session_is_established || local_peer_is_leader)
                    {
                        if (!simulation_starting_up() || tls_game_globals()->options.game_mode != 3)
                            simulation_abort_immediate(_simulation_abort_reason_2);
                        if (user_interface_networking_set_pre_game_state() == false)
                            main_menu_launch();
                    }
                }
            }
            main_game_globals.game_won = false;
        }
    }
    if (main_game_globals.game_change_in_progress)
    {
        if (main_game_globals.game_unload_pending)
        {
            if (main_game_globals.status != 6)
                main_game_change_immediate(0);
        }
        else
        {
            main_game_change_immediate(&main_game_globals.options);
        }
        main_game_globals.game_change_in_progress = false;
        main_game_globals.game_unload_pending = false;
        main_game_globals.game_change_timer = 0;
    }
}

// The game state memory is carved into restricted sections, which back the four restricted regions.

// PC build only: on Xbox update() is the shared empty body at 0x5bec98 and the image holds
// the object's vtable word (0x3ae74).
void c_game_state_compressor_listener::update(void *buffer) {}

c_game_state_compressor_listener g_game_state_compressor_listener;

static __forceinline unsigned long game_state_crc_new(void)
{
    return 0xffffffff;
}

static __forceinline unsigned char *game_state_initialize_section(long section_index, unsigned char *starting_address,
                                                                  unsigned int size, long critical_section_id)
{
    g_restricted_section[section_index].initialize(starting_address, size, critical_section_id);
    return starting_address + size;
}

static __forceinline void game_state_restricted_region_create(long index, c_restricted_section *primary_section,
                                                              long critical_section_index,
                                                              c_restricted_memory_callbacks *callbacks)
{
    g_restricted_regions[index].initialize(index, primary_section, critical_section_index, callbacks);
}

static __forceinline void game_state_restricted_region_add_mirror(long index, c_restricted_section *mirror_section)
{
    g_restricted_regions[index].add_mirror(mirror_section);
}

void game_state_shell_initialize(void)
{
    g_game_state_shared_lock.lock.set(0);
    game_state_globals.allocation_checksum = game_state_crc_new();

    c_allocation_base *allocator = (c_allocation_base *)&g_runtime_state_allocation;

    game_state_globals.compressed.buffer = allocator->allocate(0x4b000, "game-state-compression-scratch");
    game_state_globals.compressed.buffer_size = 0x4b000;
    g_game_state_procs.entries[5].handler = &g_game_state_compressor_listener;
    game_state_globals.compressed.compressed_buffer = 0;
    game_state_globals.compressed.compressed_size = 0;
    game_state_globals.compressed.active = false;
    game_state_globals.compressed.acquire_requested = false;
    game_state_globals.compressed.last = 0;
    game_state_globals.compressed.extra = 0;

    if (g_utility_drive_mounted != 0)
    {
        g_game_state_async_file_state.storage_mode = 2;
        game_state_create_or_open_file();
    }
    else
    {
        g_game_state_async_file_state.storage_mode = 1;
        g_game_state_async_file_state.memory_save_address =
            _physical_memory_malloc((memory_stage)1, 0, k_game_state_file_size, 0, 0, -1);
    }
    g_game_state_procs.entries[3].handler = &g_game_state_save_listener;
    g_game_state_procs.entries[4].handler = &g_game_state_load_listener;

    unsigned char *address =
        game_state_initialize_section(0, (unsigned char *)game_state_globals.game_state_buffer, 0x10000, 8);
    address = game_state_initialize_section(1, address, 0x200000, 10);
    address = game_state_initialize_section(2, address, 0x1d0000, 12);
    address = game_state_initialize_section(3, address, 0x400000, 14);
    address = game_state_initialize_section(4, address, 0x400000, 15);
    game_state_initialize_section(5, address, 0x400000, 16);
    long buffer_count;
    if (g_utility_drive_mounted != 0)
        buffer_count = 2;
    else
        buffer_count = 1;
    game_state_globals.size = buffer_count;

    game_state_restricted_region_create(0, &g_restricted_section[0], 7,
                                        &g_gamestate_deterministic_allocation_callbacks);
    game_state_restricted_region_create(1, &g_restricted_section[1], 9,
                                        &g_gamestate_deterministic_allocation_callbacks);
    game_state_restricted_region_create(2, &g_restricted_section[2], 11,
                                        &g_gamestate_nondeterministic_allocation_callbacks);
    game_state_restricted_region_create(3, &g_restricted_section[3], 13,
                                        &g_gamestate_deterministic_allocation_callbacks);
    game_state_restricted_region_add_mirror(3, &g_restricted_section[4]);
    game_state_restricted_region_add_mirror(3, &g_restricted_section[5]);

    restricted_region_lock_primary(0);
    restricted_region_lock_primary(1);
    restricted_region_lock_primary(2);
    restricted_region_lock_primary(3);

    long header_member = g_restricted_regions[0].add_member("header", "game_state_header", sizeof(s_game_state_header),
                                                            0, game_state_set_header_address, 0, 0);
    game_state_globals.current_state = (char *)restricted_region_get_member_address(0, header_member);
    game_state_globals.shell_initialized = true;
}

c_synchronized_long g_game_state_unused_lock;
c_restricted_section g_restricted_section[7];
c_synchronized_long g_game_state_lock;
s_game_state_globals_storage game_state_globals;
extern "C"
{
    s_game_state_memory_mapping g_game_state_async_file_state;
}
