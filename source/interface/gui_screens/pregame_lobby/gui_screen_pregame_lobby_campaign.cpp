#include "game/game_types.h"
#include "interface/session_game_mode_types.h"
#include <stddef.h>
#include "shell/shell.h"
#include "game/player_types.h"
#include "interface/gui_widget_types.h"
#include "interface/gui_game_mode_types.h"
#include "memory/static_arrays.h"
#include <string.h>
#include "interface/gui_screens/scoreboard/gui_screen_scoreboard.h"
#include "interface/user_interface_memory.h"
#include "interface/user_interface_session.h"
#include "text/unicode.h"
#include "main/game_preferences.h"
#include "networking/logic/network_banhammer.h"
#include "interface/gui_screens/pregame_lobby/gui_screen_pregame_lobby_campaign.h"
#include "interface/c_controller.h"
#include "interface/c_gui_bitmap_widget.h"
#include "interface/user_interface_allocation.h"
#include "networking/logic/network_session_interface.h"
#include "networking/logic/network_life_cycle.h"
#include <new.h>
#include "interface/user_interface_messages.h"
#include "interface/c_gui_list_item_widget.h"
#include "interface/gui_data.h"
#include "interface/gui_screens/campaign/campaign_select_difficulty_message.h"
#include "interface/gui_screens/campaign/campaign_select_level_message.h"
#include "main/levels_globals.h"
#include "main/levels.h"
#include "interface/gui_selected_items_difficulty.h"
#include "interface/game_tag_parser.h"
#include "interface/gui_widget.h"
#include "interface/c_gui_screen_widget.h"
#include "interface/gui_screens/pregame_lobby/gui_screen_pregame_lobby.h"
#include "interface/gui_screen_pregame_campaign_dependencies.h"
#include <ppcintrinsics.h>
#include "multithreading/synchronized_value.h"
#include "interface/gui_pregame_setup_manager.h"
#include "saved_games/content_catalogue_types.h"
#include "saved_games/content_item_storage.h"
#include "interface/user_interface_clock.h"
#include "saved_games/campaign_autosave.h"
#if !defined(_XBOX) || defined(__clang__)
#include "port_campaign_saves.h"
#include "interface/user_interface_data.h"
#include "interface/list_widget_definition.h"
#include "interface/c_gui_widget.h"
#include "interface/c_gui_text_widget.h"
#include "interface/c_gui_list_widget.h"
#include "interface/c_gui_list_item_widget.h"
#include "interface/user_interface_utilities.h"
#include "interface/user_interface_session.h"
#include "networking/logic/network_session_game_setup.h"
#include "text/ascii_wchar_conversion.h"
#include "tag_files/string_ids.h"
#include "tag_files/tag_groups.h"
#endif

#if !defined(_XBOX) || defined(__clang__)
namespace {
static bool g_lobby_saved_games_focused = false;
static float g_mission_bar_x0 = 0.0f;
static float g_mission_bar_x1 = 0.0f;
static float g_mission_split_x = 0.0f;
static bool g_mission_split_ready = false;
static real_argb_color g_saved_focus_color = { 1.0f, 1.0f, 1.0f, 1.0f };

static c_gui_list_item_widget *get_lobby_list_item_at(c_gui_list_widget *list, long target_idx)
{
    if (!list) return 0;
    long idx = 0;
    for (c_gui_widget *c = list->get_children(); c; c = c->get_next()) {
        if (c->get_type() == _gui_list_item_widget) {
            if (idx == target_idx)
                return static_cast<c_gui_list_item_widget *>(c);
            ++idx;
        }
    }
    return 0;
}

static c_gui_text_widget *get_first_child_text_widget(c_gui_widget *parent)
{
    if (!parent) return 0;
    for (c_gui_widget *c = parent->get_children(); c; c = c->get_next()) {
        if (c->get_type() == _gui_text_widget)
            return static_cast<c_gui_text_widget *>(c);
    }
    return 0;
}

static void set_mission_highlight_x_range(c_gui_list_item_widget *mission_item, float x0, float x1)
{
    if (!mission_item) return;
    for (c_gui_widget *c = mission_item->get_children(); c; c = c->get_next()) {
        if (c->get_type() == _gui_bitmap_widget) {
            if (s_runtime_core_widget_definition *bc = c->get_core_definition()) {
                float w = bc->authored_bounds.x1 - bc->authored_bounds.x0;
                if (w > 80.0f) {
                    bc->authored_bounds.x0 = x0;
                    bc->authored_bounds.x1 = x1;
                    bc->current_bounds = bc->authored_bounds;
                    scale_and_position_rectangle_for_display_resolution(
                        _gui_bitmap_widget, &bc->current_bounds, (e_widget_anchoring)bc->unknown);
                }
            }
        }
    }
}
} // namespace

bool port_lobby_saved_games_is_focused(void)
{
    return g_lobby_saved_games_focused;
}

void port_lobby_saved_games_set_focused(bool focused)
{
    g_lobby_saved_games_focused = focused;
}
#endif

class c_message;
struct s_data_array;

long c_gui_screen_pregame_lobby_campaign::get_start_status_text(bool is_leader)
{
    return is_leader ? _pregame_lobby_campaign_string_options_leader_campaign
                     : _pregame_lobby_campaign_string_options_member_campaign;
}

long c_gui_screen_pregame_lobby_campaign::get_lobby_header()
{
    return _pregame_lobby_campaign_string_header_campaign;
}

long c_gui_screen_pregame_lobby_campaign::get_lobby_title()
{
    return _pregame_lobby_campaign_string_title_campaign;
}

long c_gui_screen_pregame_lobby_campaign::get_gui_game_mode()
{
    return _gui_game_mode_campaign;
}

void c_gui_screen_pregame_lobby_campaign::initialize()
{
    c_gui_screen_pregame_lobby::initialize();
    set_initial_focus(_pregame_lobby_campaign_string_lobby_list, 4);
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<lobby-campaign-level", this, parse_xml_lobby_campaign_map_name));
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<lobby-campaign-difficulty", this, parse_xml_lobby_campaign_difficulty));
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<lobby-campaign-insertion", this, parse_xml_lobby_campaign_insertion_point));
}

extern "C"
{
    bool parse_xml_lobby_campaign_map_name(void *context, wchar_t *output, long capacity)
    {
        c_static_wchar_string<1024> string;
        e_campaign_id campaign_id;
        e_map_id map_id;
        levels_map_datum level;

        if (network_life_cycle_session_get_map(&campaign_id, &map_id) &&
            levels_try_and_get_datum(g_level_globals.map_levels, map_id, (s_datum *)&level))
        {
            string.set(level.display_name);
        }
        string.copy_to(output, capacity);
        return true;
    }

    bool parse_xml_lobby_campaign_difficulty(void *context, wchar_t *output, long capacity)
    {
        c_static_wchar_string<1024> string;
        c_static_wchar_string<1024> title;
        c_static_wchar_string<1024> description;

        if (c_gui_difficulty_selected_item::find_title_and_description(
                user_interface_game_settings_get_campaign_difficulty(), &title, &description))
        {
            string.set(title.m_string);
        }
        string.copy_to(output, capacity);
        return true;
    }

    bool parse_xml_lobby_campaign_insertion_point(void *context, wchar_t *output, long capacity)
    {
        e_map_id map_id;
        e_campaign_id campaign_id;
        levels_insertion_datum list;
        bool result = false;

        if (network_life_cycle_session_get_map(&campaign_id, &map_id))
        {
            short index = (short)network_banhammer_find_cheaters_in_current_session();
            if (levels_try_and_get_insertion(map_id, &list) && index >= 0 && index < list.insertion_count)
            {
                ustrnzcpy(output, list.names[index], capacity);
                result = true;
            }
        }
        return result;
    }
}

bool c_gui_screen_pregame_lobby_campaign::handle_list_item_chosen(const c_controller_input_message *message, long list,
                                                                  c_gui_list_item_widget *chosen, c_gui_data *data)
{
    bool handled = false;
    if (list == _pregame_lobby_campaign_string_lobby_list)
    {
        long action = -1;
        if (data->get_string_id_value(chosen->get_element_handle(), _pregame_lobby_campaign_string_target, &action))
        {
            switch (action)
            {
            case _pregame_lobby_campaign_string_level:
            {
#if !defined(_XBOX) || defined(__clang__)
                if (port_lobby_saved_games_is_focused()) {
                    port_saved_games_open_from_lobby(
                        message->m_controller, get_render_window(), m_name, m_screen_index);
                    handled = true;
                    break;
                }
#endif
                e_campaign_id campaign_id = _campaign_id_pre_game_fallback;
                e_map_id map_id = _map_id_pre_game_fallback;
                network_life_cycle_session_get_map(&campaign_id, &map_id);
                c_load_campaign_select_level_screen_message *load =
                    (c_load_campaign_select_level_screen_message *)user_interface_malloc_tracked(
                        sizeof(c_load_campaign_select_level_screen_message), 0, 0);
                if (load)
                {
                    long name = m_name;
                    e_controller_index controller = message->m_controller;
                    e_window_index window = get_render_window();
                    new (load)
                        c_load_campaign_select_level_screen_message(controller, window, name, 1, campaign_id, map_id);
                    load->set_parent_screen_index(m_screen_index);
                    ::user_interface_messaging_post(load);
                }
                handled = true;
                break;
            }
            case PORT_SAVED_GAMES_LOBBY_ROW_ID:
            {
                port_saved_games_open_from_lobby(
                    message->m_controller, get_render_window(), m_name, m_screen_index);
                handled = true;
                break;
            }
            case _pregame_lobby_campaign_string_difficulty:
            {
                c_load_campaign_select_difficulty_screen_message *load =
                    (c_load_campaign_select_difficulty_screen_message *)user_interface_malloc_tracked(
                        sizeof(c_load_campaign_select_difficulty_screen_message), 0, 0);
                if (load)
                {
                    long name = m_name;
                    e_controller_index controller = message->m_controller;
                    e_campaign_difficulty_level difficulty = user_interface_game_settings_get_campaign_difficulty();
                    e_window_index window = get_render_window();
                    new (load) c_load_campaign_select_difficulty_screen_message(
                        controller, window, name, 2, _campaign_id_pre_game_fallback, _map_id_none, difficulty);
                    load->set_parent_screen_index(m_screen_index);
                    ::user_interface_messaging_post(load);
                }
                handled = true;
                break;
            }
            }
        }
    }
    if (!handled)
    {
        handled = c_gui_screen_pregame_lobby::handle_list_item_chosen(message, list, chosen, data);
    }
    return handled;
}

static __forceinline bool
gui_screen_pregame_lobby_campaign_controller_has_saved_game_state(e_controller_index controller)
{
    bool result = false;
    if (saved_game_files_get_personal_storage_content_item(controller, false) != -1)
        result = true;
    return result;
}

long c_gui_screen_pregame_lobby_campaign::get_start_button_name()
{
    bool resume = false;
    e_controller_index controller = user_interface_networking_get_saved_game_controller();
    const long max_coop_players = saved_game_files_get_max_coop_players();
    if ((unsigned long)controller <= 3 && m_player_count >= 1 && m_player_count <= max_coop_players &&
        user_interface_squad_get_local_player_count() == m_player_count)
    {
        resume = true;
    }
    return resume ? _pregame_lobby_campaign_string_start_campaign_resume
                  : _pregame_lobby_campaign_string_start_campaign_new;
}

static __forceinline unsigned long gui_screen_pregame_lobby_campaign_milliseconds()
{
    unsigned long result = g_user_interface_globals.milliseconds.peek();
    return result;
}

static __forceinline bool gui_screen_pregame_lobby_campaign_content_ready(const c_content_catalogue *catalogue)
{
    return ((catalogue->m_flags.value >> 1) & 1) != 0;
}
#pragma function(memcpy)
void c_gui_screen_pregame_lobby_campaign::update(unsigned long milliseconds)
{
    e_controller_index controller = _controller_index_none;
    c_gui_screen_pregame_lobby::update(milliseconds);
    if (user_interface_squad_exists() && user_interface_get_session_game_mode() == _session_game_mode_pregame)
    {
        c_gui_bitmap_widget *difficulty = static_cast<c_gui_bitmap_widget *>(
            get_child_widget(_gui_bitmap_widget, _pregame_lobby_campaign_string_difficulty_image));
        if (difficulty)
            difficulty->set_sprite_frame(user_interface_game_settings_get_campaign_difficulty());
        long player_count = user_interface_squad_get_player_count();
        s_gui_screen_pregame_lobby_campaign_players players = {};
        for (long player_index = 0; player_index < 16; ++player_index)
        {
            if (user_interface_squad_is_player_valid(player_index))
            {
                const s_player_identifier *identifier = user_interface_squad_get_player_identifier(player_index);
                players.identifiers[player_index] = *identifier;
            }
        }
#if !defined(_XBOX) || defined(__clang__)
        if (c_gui_text_widget *saved_btn = static_cast<c_gui_text_widget *>(
                get_child_widget(_gui_text_widget, PORT_SAVED_GAMES_LOBBY_ROW_ID))) {
            const bool leader_ok = network_life_cycle_squad_local_peer_is_leader() &&
                                   !user_interface_squad_in_or_after_countdown();
            saved_btn->set_visible(leader_ok);

            c_gui_list_widget *list = get_child_list_widget(_pregame_lobby_campaign_string_lobby_list);
            c_gui_list_item_widget *mission_item = get_lobby_list_item_at(list, 2);
            const bool on_mission = leader_ok && mission_item != 0 && (get_focused_widget() == mission_item);
            if (!on_mission)
                g_lobby_saved_games_focused = false;

            const bool saved_active = on_mission && g_lobby_saved_games_focused;
            if (g_mission_split_ready && mission_item) {
                if (saved_active)
                    set_mission_highlight_x_range(mission_item, g_mission_split_x + 2.0f, g_mission_bar_x1);
                else
                    set_mission_highlight_x_range(mission_item, g_mission_bar_x0, g_mission_split_x - 2.0f);
            }

            // Sample exact live unfocused text color from a non-focused sibling row so SAVED GAMES and
            // unfocused MISSION match Halo 3's exact blue-grey tint to the bit.
            c_gui_list_item_widget *ref_item = get_lobby_list_item_at(list, (get_focused_widget() == get_lobby_list_item_at(list, 3)) ? 0 : 3);
            c_gui_text_widget *ref_txt = get_first_child_text_widget(ref_item);
            c_gui_text_widget *mission_txt = get_first_child_text_widget(mission_item);
            if (saved_active) {
                saved_btn->definition.color = g_saved_focus_color;
                saved_btn->m_animated_state.color.alpha = 1.0f;
                saved_btn->m_animated_state.color.red = 1.0f;
                saved_btn->m_animated_state.color.green = 1.0f;
                saved_btn->m_animated_state.color.blue = 1.0f;
                if (mission_txt && ref_txt) {
                    mission_txt->m_animated_state.color = ref_txt->m_animated_state.color;
                }
            } else if (ref_txt) {
                saved_btn->definition.color = ref_txt->definition.color;
                saved_btn->m_animated_state.color = ref_txt->m_animated_state.color;
            }
        }
        char midgame_id[PORT_CAMPAIGN_SAVE_ID_MAX];
        if (!user_interface_squad_in_or_after_countdown() &&
            port_campaign_saves_take_midgame_load(midgame_id, sizeof(midgame_id)))
        {
            port_campaign_save_meta m;
            if (port_campaign_saves_find(midgame_id, &m) && m.player_count == player_count) {
                user_interface_squad_set_map((e_campaign_id)m.campaign_id, (e_map_id)m.map_id);
                network_squad_session_set_campaign_difficulty((e_campaign_difficulty_level)m.difficulty);
                network_squad_session_set_primary_skulls((long)m.primary_skulls);
                network_squad_session_set_secondary_skulls((long)m.secondary_skulls);
                network_squad_session_set_campaign_insertion_point((short)m.insertion_point);
                port_campaign_saves_set_pending(m.id);
                e_controller_index active = _controller_index_0;
                for (long pi = 0; pi < 16; ++pi) {
                    if (user_interface_squad_is_player_valid(pi)) {
                        e_controller_index c = user_interface_squad_get_controller_index(pi);
                        if ((unsigned long)c < 4) { active = c; break; }
                    }
                }
                __lwsync();
                _InterlockedExchange(&g_user_interface_globals.active_controller.value, (long)active);
                user_interface_squad_start_countdown_timer(active, 0, 0);
            }
        }
#endif
        if (m_player_count != -1 &&
            (player_count != m_player_count || memcmp(&players, &m_players, sizeof(players)) != 0))
        {
            const long max_coop_players = saved_game_files_get_max_coop_players();
            if (player_count >= 1 && player_count <= max_coop_players &&
                user_interface_squad_get_local_player_count() == player_count)
            {
                global_preferences_get_mode_setup(&g_pregame_setup_manager, 0);
#if !defined(_XBOX) || defined(__clang__)
                port_saved_games_on_lobby_party_changed();
#endif
                controller = user_interface_networking_get_saved_game_controller();
                if (controller == _controller_index_none)
                {
                    m_saved_game_controller = _controller_index_none;
                    __lwsync();
                    _InterlockedExchange(&g_user_interface_globals.active_controller.value, -1);
                }
            }
            else
            {
#if !defined(_XBOX) || defined(__clang__)
                port_campaign_saves_clear_pending();
#endif
                m_saved_game_controller = _controller_index_none;
                __lwsync();
                _InterlockedExchange(&g_user_interface_globals.active_controller.value, -1);
            }
        }
        m_player_count = player_count;
        memcpy(&m_players, &players, sizeof(m_players));
    }
    bool loading = false;
    bool was_loading = m_loading_screen_time != 0;
    if ((unsigned long)controller <= 3)
        m_saved_game_controller = controller;
    long saved_controller = m_saved_game_controller;
    if (m_saved_game_controller >= 0 && saved_controller < 4)
    {
        const c_content_catalogue *catalogue = &g_content_catalogue_globals.catalogues[saved_controller];
        if (content_catalogue_has_storage_device(catalogue))
        {
            if (gui_screen_pregame_lobby_campaign_content_ready(catalogue))
            {
                user_interface_initialize_coop_game_settings(this, (e_controller_index)saved_controller);
                m_saved_game_controller = _controller_index_none;
            }
            else
                loading = true;
        }
    }
    if (loading)
    {
        if (!was_loading)
        {
            e_controller_index loading_controller = m_saved_game_controller;
            void *memory = user_interface_malloc_tracked(sizeof(c_load_in_progress_screen_message), 0, 0);
            if (memory)
            {
                c_load_in_progress_screen_message *message = new (memory) c_load_in_progress_screen_message(
                    loading_controller, get_render_window(),
                    _pregame_lobby_campaign_string_pregame_selection_enumeration_in_progress_title,
                    _pregame_lobby_campaign_string_pregame_selection_enumeration_in_progress_message);
                if (message)
                {
                    message->m_parent_screen_index = m_screen_index;
                    ::user_interface_messaging_post((c_message const *)message);
                    m_loading_screen_time = gui_screen_pregame_lobby_campaign_milliseconds();
                }
            }
            __lwsync();
            _InterlockedExchange(&g_user_interface_globals.active_controller.value, -1);
        }
    }
    else if (was_loading)
    {
        c_gui_screen_widget *screen = static_cast<c_gui_screen_widget *>(
            get_child_widget(_gui_screen_widget, _pregame_lobby_campaign_string_in_progress));
        if (screen && !screen->transitioning_out() &&
            gui_screen_pregame_lobby_campaign_milliseconds() - m_loading_screen_time >= 3000)
        {
            screen->transition_out_with_transition_type(0, _screen_transition_normal);
            m_loading_screen_time = 0;
        }
    }
}

void c_gui_screen_pregame_lobby_campaign::initialize_datasource()
{
    c_gui_screen_pregame_lobby::initialize_datasource();
    port_saved_games_import_existing_once();

    // Place a clean OEM "SAVED GAMES" cell on the right half of the MISSION row (item index 2),
    // keeping the 5-row stock Campaign Lobby layout & START GAME position completely untouched.
    c_gui_list_widget *list = get_child_list_widget(_pregame_lobby_campaign_string_lobby_list);
    c_gui_text_widget *tmpl = static_cast<c_gui_text_widget *>(
        get_child_widget(_gui_text_widget, _pregame_lobby_string_advanced_options));
    if (!list || !tmpl)
        return;

    c_gui_list_item_widget *mission_item = 0;
    long idx = 0;
    for (c_gui_widget *c = list->get_children(); c; c = c->get_next())
    {
        if (c->get_type() == _gui_list_item_widget)
        {
            if (idx == 2)
            {
                mission_item = static_cast<c_gui_list_item_widget *>(c);
                break;
            }
            ++idx;
        }
    }
    if (!mission_item)
        return;

    c_gui_text_widget *mission_txt = 0;
    float bar_x0 = 0.0f, bar_x1 = 0.0f;
    bool have_bar = false;
    for (c_gui_widget *c = mission_item->get_children(); c; c = c->get_next())
    {
        if (c->get_type() == _gui_text_widget && !mission_txt)
        {
            mission_txt = static_cast<c_gui_text_widget *>(c);
        }
        else if (c->get_type() == _gui_bitmap_widget)
        {
            if (s_runtime_core_widget_definition *bc = c->get_core_definition())
            {
                float w = bc->authored_bounds.x1 - bc->authored_bounds.x0;
                if (!have_bar || w > (bar_x1 - bar_x0))
                {
                    bar_x0 = bc->authored_bounds.x0;
                    bar_x1 = bc->authored_bounds.x1;
                    have_bar = true;
                }
            }
        }
    }
    if (!mission_txt)
        return;

    const real_rectangle2d &mb = mission_txt->definition.core.authored_bounds;
    if (!have_bar || (bar_x1 - bar_x0) < (mb.x1 - mb.x0))
    {
        bar_x0 = mb.x0;
        bar_x1 = mb.x1;
    }

    g_lobby_saved_games_focused = false;
    g_mission_bar_x0 = bar_x0;
    g_mission_bar_x1 = bar_x1;
    g_mission_split_x = bar_x0 + (bar_x1 - bar_x0) * 0.56f;
    g_mission_split_ready = true;
    g_saved_focus_color = tmpl->definition.color;

    set_mission_highlight_x_range(mission_item, g_mission_bar_x0, g_mission_split_x - 2.0f);
    mission_txt->definition.core.authored_bounds.x1 = g_mission_split_x - 6.0f;
    mission_txt->definition.core.current_bounds = mission_txt->definition.core.authored_bounds;
    scale_and_position_rectangle_for_display_resolution(
        _gui_text_widget, &mission_txt->definition.core.current_bounds,
        (e_widget_anchoring)mission_txt->definition.core.unknown);

    s_runtime_text_widget_definition def = mission_txt->definition;
    def.core.name = PORT_SAVED_GAMES_LOBBY_ROW_ID;
    def.core.flags = (def.core.flags & ~0x100) | 0x80;
    def.string_list = NONE;
    def.color = mission_txt->definition.color;
    def.core.animation_definition_index = tmpl->definition.core.animation_definition_index;
    def.core.authored_bounds.x0 = g_mission_split_x + 12.0f;
    def.core.authored_bounds.x1 = bar_x1 - 8.0f;
    def.core.authored_bounds.y0 = mb.y0;
    def.core.authored_bounds.y1 = mb.y1;
    def.core.current_bounds = def.core.authored_bounds;

    c_gui_text_widget *btn = create_text_widget(&def);
    if (btn)
    {
        btn->definition = def;
        gui_widget_append_child(this, btn);
        btn->initialize((const struct s_text_widget_block *)0);
        btn->set_text(L"SAVED GAMES");
    }
}

bool c_gui_screen_pregame_lobby_campaign::get_string_by_string_id(long id, c_static_wchar_string<1024> *text)
{
    if (text && id == PORT_SAVED_GAMES_LOBBY_ROW_ID)
    {
        ascii_string_to_wchar_string("SAVED GAMES", text->m_string, 1024, 0);
        return true;
    }
    return c_gui_screen_pregame_lobby::get_string_by_string_id(id, text);
}
