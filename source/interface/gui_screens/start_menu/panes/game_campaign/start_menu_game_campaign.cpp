#include "interface/gui_screens/start_menu/start_menu_string_ids.h"
#include "tag_files/string_ids.h"
#include "interface/gui_screen_widget_legacy.h"
#include "interface/marketplace_ui.h"
#include "interface/gui_screens/boot_betrayer/gui_screen_boot_betrayer.h"
#include "interface/gui_network_session_advertisement_types.h"
#include "memory/static_arrays.h"
#include "shell/shell.h"
#include "interface/gui_data.h"
#include <ppcintrinsics.h>
#include <math.h>
#include <stdlib.h>
#include "interface/user_interface_memory.h"
#include "interface/user_interface_session.h"
#include "networking/logic/network_session_interface.h"
#include "text/unicode.h"
#include "interface/user_interface_networking.h"
#include "interface/user_interface.h"
#include "saved_games/saved_game_files.h"
#include "saved_games/campaign_autosave.h"
#if !defined(_XBOX) || defined(__clang__)
#include "cseries/cseries.h"
#include "port_campaign_saves.h"
#include "interface/user_interface_data.h"
#include "interface/list_widget_definition.h"
#include "interface/c_gui_widget.h"
#include "interface/c_gui_text_widget.h"
#include "interface/user_interface_sound.h"
#include "interface/c_gui_list_widget.h"
#include "interface/c_gui_list_item_widget.h"
#include "interface/user_interface_utilities.h"
#include "text/ascii_wchar_conversion.h"
#include "tag_files/string_ids.h"
#include "tag_files/tag_groups.h"
#endif
#include "interface/gui_screens/start_menu/panes/settings/start_menu_settings.h"
#include "interface/user_interface_messages.h"
#include "interface/gui_screens/scoreboard/gui_screen_scoreboard.h"
#include "interface/gui_screens/start_menu/start_menu_pane_screen_widget.h"
#include "interface/c_gui_bitmap_widget.h"
#include "interface/gui_custom_bitmap_widget.h"
#include <new>
#include "saved_games/content_catalogue.h"
#include "saved_games/marketplace_asset_types.h"
#include "interface/ui_allocation_marker_types.h"
#include "interface/user_interface_allocation.h"
#include "simulation/simulation_queue_global_events.h"
enum e_network_session_class;
class c_game_tag_parser;
class c_gui_screen_widget;
#include "interface/game_tag_parser.h"
#include "interface/gui_screens/start_menu/panes/game_multiplayer/start_menu_game_multiplayer.h"
#include "interface/gui_screens/start_menu/panes/game_campaign/start_menu_game_campaign.h"
#include "interface/user_interface_window_manager.h"
#include "interface/gui_screens/start_menu/panes/hq_service_record/gui_start_menu_hq_service_record.h"
#include "interface/c_player_marketplace.h"
#include "interface/user_interface_objectives.h"
class c_dialog_result_message;
class c_gui_list_item_widget;
#include "interface/gui_widget.h"
#include "interface/c_gui_list_item_widget.h"
#include "interface/c_start_menu_item_gui_data.h"
#include "interface/controller_inline.h"
#include "interface/user_interface_device_selection.h"
#include "networking/logic/network_life_cycle.h"
#include "game/game.h"
#include "game/game_globals_storage.h"
#include "game/game_simulation_types.h"
#include "game/game_time_types.h"
#include "memory/tls_globals.h"
#include "saved_games/content_catalogue_types.h"
#include "saved_games/content_catalogue_externs.h"

struct s_start_menu_game_campaign_marketplace_binding
{
    e_controller_index controller_index;
    s_player_marketplace_user *check;
};

bool parse_lobby_privacy(void *context, wchar_t *output, long capacity)
{
    bool copied;
    int max_players;
    int campaign_mode;
    int string_id;
    unsigned int copy_length;
    copied = false;
    if (user_interface_squad_exists())
    {
        c_static_wchar_string<1024> buffer;
        max_players = network_squad_session_get_maximum_player_count();
        if (::user_interface_squad_get_player_count() >= max_players)
        {
            string_id = _string_id_privacy_full;
        }
        else if (::network_squad_session_get_session_class() == 1)
        {
            string_id = _string_id_privacy_system_link;
        }
        else if (::network_squad_session_get_session_class() == 0)
        {
            string_id = _string_id_privacy_offline;
        }
        else if (user_interface_networking_get_closed())
        {
            string_id = _string_id_privacy_closed;
        }
        else
        {
            campaign_mode = user_interface_squad_get_join_mode();
            switch (campaign_mode)
            {
            case 0:
                string_id = _string_id_privacy_open_to_public;
                break;
            case 1:
                string_id = _string_id_privacy_open_to_friends;
                break;
            case 2:
                string_id = _string_id_privacy_invite_only;
                break;
            case 3:
                string_id = _string_id_privacy_closed;
                break;
            default:
                __assume(0);
            }
        }
        if (static_cast<c_gui_screen_widget *>(context)->get_string_by_string_id(string_id, &buffer))
        {
            copy_length = (unsigned int)capacity;
            if (copy_length > 0x400)
                copy_length = 0x400;
            ustrnzcpy(output, buffer.get_string(), copy_length);
            copied = true;
        }
    }
    return copied;
}

bool parse_xml_primary_mission_objectives(void *context, wchar_t *output, long capacity)
{
    c_static_wchar_string<256> text;
    user_interface_build_primary_objectives_text(&text);
    ustrnzcpy(output, text.get_string(), capacity);
    return *output != 0;
}

bool parse_xml_secondary_mission_objectives(void *context, wchar_t *output, long capacity)
{
    c_static_wchar_string<256> text;
    user_interface_build_secondary_objectives_text(&text);
    ustrnzcpy(output, text.get_string(), capacity);
    return *output != 0;
}

void c_start_menu_game_campaign::initialize()
{
    gui_screen_widget_initialize(this);
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<primary-objectives", this, parse_xml_primary_mission_objectives));
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<secondary-objectives", this, parse_xml_secondary_mission_objectives));
    add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy)
                            c_magic_string_game_tag_parser(L"<lobby-privacy", this, parse_lobby_privacy));
}

void c_start_menu_game_campaign::post_initialize()
{
    int driving_controller;
    c_controller_interface *controller_interface;
    driving_controller = (int)get_driving_controller();
    if ((unsigned int)driving_controller <= 3)
    {
        controller_interface = controller_get((e_controller_index)driving_controller);
        if (controller_interface->is_signed_in_to_machine() &&
            !content_catalogue_has_storage_device(
                &g_content_catalogue_globals.catalogues[controller_interface->get_controller_index()]) &&
            !controller_interface->is_guest() && !controller_interface->is_unsigned_in_user())
        {
            user_interface_show_device_selection_dialog((e_controller_index)driving_controller, m_name, m_screen_index);
        }
    }
    c_start_menu_pane_screen_widget::post_initialize();
    return;
}

#if !defined(_XBOX) || defined(__clang__)
namespace {

static wchar_t g_pause_save_status[160] = { 0 };
static unsigned long g_pause_last_update_ms = 0;
static unsigned long g_pause_save_fail_until_ms = 0;
static long g_pause_saved_tick = -1;
static long g_pause_saved_map_id = 0;

static bool start_menu_campaign_saved_at_current_tick()
{
    game_globals_storage *g = tls_game_globals();
    const long cur_tick = (game_time_globals && game_time_globals->initialized) ? game_time_globals->time : -1;
    const long cur_map = g ? g->options.map_id : 0;
    return cur_tick >= 0 && cur_tick == g_pause_saved_tick && cur_map == g_pause_saved_map_id;
}

enum {
    k_virtual_diff = -1,
    k_virtual_save = -2,
};

// Reorders Pause Menu rows cleanly so DIFFICULTY and SAVE GAME sit right above SAVE AND QUIT (always last):
//   REVERT TO LAST SAVE
//   RESTART MISSION
//   DIFFICULTY: < NORMAL >
//   SAVE GAME
//   SAVE AND QUIT
class c_pc_start_menu_campaign_data : public c_gui_tag_datasource
{
public:
    explicit c_pc_start_menu_campaign_data(const c_gui_tag_datasource &source) :
        c_gui_tag_datasource(source),
        m_native_count(c_gui_tag_datasource::get_current_item_count_internal()),
        m_display_group(NONE),
        m_total_count(0)
    {
        for (long i = 0; i < m_native_count; ++i) {
            long name = NONE;
            if (c_gui_tag_datasource::get_string_id_value(i, _start_menu_string_name, &name) &&
                name == _start_menu_string_resume)
            {
                c_gui_tag_datasource::get_string_id_value(i, 0x10012, &m_display_group);
                break;
            }
        }

        // First: non-quit native items (Resume, Revert to Last Save, Restart Mission, etc.)
        for (long i = 0; i < m_native_count && m_total_count < 16; ++i) {
            long name = NONE;
            c_gui_tag_datasource::get_string_id_value(i, _start_menu_string_name, &name);
            if (name == _start_menu_string_save_and_quit || name == _start_menu_string_leave_game)
                continue;
            m_map[m_total_count++] = i;
        }
        // Middle: live Difficulty (Left/Right) + manual Save Game
        if (m_total_count < 16) m_map[m_total_count++] = k_virtual_diff;
        if (m_total_count < 16) m_map[m_total_count++] = k_virtual_save;
        // Bottom: Save and Quit / Leave Game always last where Quit belongs
        for (long i = 0; i < m_native_count && m_total_count < 16; ++i) {
            long name = NONE;
            c_gui_tag_datasource::get_string_id_value(i, _start_menu_string_name, &name);
            if (name == _start_menu_string_save_and_quit || name == _start_menu_string_leave_game)
                m_map[m_total_count++] = i;
        }
    }

    virtual long get_current_item_count_internal()
    {
        return m_total_count;
    }

    virtual bool get_string_id_value(long element, long column, long *value)
    {
        if (element < 0 || element >= m_total_count)
            return false;
        const long mapped = m_map[element];
        if (mapped >= 0)
            return c_gui_tag_datasource::get_string_id_value(mapped, column, value);

        const long id = (mapped == k_virtual_diff) ? PORT_SAVED_GAMES_PAUSE_DIFF_ID : PORT_SAVED_GAMES_PAUSE_SAVE_ID;
        const long desc = (mapped == k_virtual_diff) ? PORT_SAVED_GAMES_PAUSE_DIFF_DESC_ID : PORT_SAVED_GAMES_PAUSE_SAVE_DESC_ID;
        if (column == _start_menu_string_name || column == _start_menu_string_display_name) {
            *value = id;
            return true;
        }
        if (column == 0x10012 && m_display_group != NONE) {
            *value = m_display_group;
            return true;
        }
        if (column == _start_menu_string_description) {
            *value = desc;
            return true;
        }
        return false;
    }

    virtual bool get_integer_value(long element, long column, long *value)
    {
        if (element < 0 || element >= m_total_count)
            return false;
        const long mapped = m_map[element];
        if (mapped >= 0)
            return c_gui_tag_datasource::get_integer_value(mapped, column, value);
        return false;
    }

    virtual bool get_text_value(long element, long column, c_static_wchar_string<1024> *value)
    {
        if (element < 0 || element >= m_total_count)
            return false;
        const long mapped = m_map[element];
        if (mapped >= 0)
            return c_gui_tag_datasource::get_text_value(mapped, column, value);
        return false;
    }

private:
    long m_native_count;
    long m_display_group;
    long m_total_count;
    long m_map[16];
};

static void start_menu_campaign_extend_slots(c_gui_list_widget *list, long needed_extra)
{
    const s_tag_block &slots = list->m_definition.list_items;
    long base_count = slots.count;
    if (base_count < 2 || list->m_definition.skin_index == NONE)
        return;
    long cur_count = list->get_item_count(true);
    long target_count = (base_count + needed_extra > 6) ? 6 : (base_count + needed_extra);
    const s_list_item_widget_block *rows = (const s_list_item_widget_block *)slots.address;
    const s_gui_skin_definition *skin = (const s_gui_skin_definition *)tag_get('skn3', list->m_definition.skin_index);
    while (cur_count < target_count) {
        s_list_item_widget_block extra = rows[base_count - 1];
        long step = (cur_count - base_count) + 1;
        for (int i = 0; i < 2; ++i) {
            short pitch = extra.core.bounds[i].top - rows[base_count - 2].core.bounds[i].top;
            extra.core.bounds[i].top += (short)(pitch * step);
            extra.core.bounds[i].bottom += (short)(pitch * step);
        }
        c_gui_list_item_widget *item = list->get_parent_screen()->create_list_item_widget(&extra);
        if (!item) break;
        gui_widget_append_child(list, item);
        item->set_list_item_index(cur_count);
        item->initialize(&extra);
        item->create_and_add_children_from_skin_definition(
            skin, item->m_definition.animation_definition_index, (short)item->get_core_definition()->font);
        ++cur_count;
    }
}

static void start_menu_campaign_set_item_label(c_gui_list_item_widget *item, const wchar_t *text)
{
    if (!item || !text) return;
    for (c_gui_widget *c = item->get_children(); c; c = c->get_next()) {
        if (c->get_type() == _gui_text_widget) {
            static_cast<c_gui_text_widget *>(c)->set_text(text);
            break;
        }
    }
}

static c_gui_list_item_widget *start_menu_campaign_find_item_by_choice(c_start_menu_game_campaign *screen, long target_choice)
{
    if (!screen) return 0;
    c_gui_list_widget *list = screen->get_child_list_widget(_start_menu_string_start_menu_items);
    if (!list) return 0;
    c_gui_data *data = list->get_data();
    if (!data) return 0;
    for (c_gui_widget *c = list->get_children(); c; c = c->get_next()) {
        if (c->get_type() == _gui_list_item_widget) {
            c_gui_list_item_widget *item = static_cast<c_gui_list_item_widget *>(c);
            long choice = -1;
            if (data->get_string_id_value(item->get_element_handle(), _start_menu_string_name, &choice) &&
                choice == target_choice)
                return item;
        }
    }
    return 0;
}

} // namespace

bool c_start_menu_game_campaign::get_string_by_string_id(long id, c_static_wchar_string<1024> *text)
{
    if (!text) return false;
    if (id == PORT_SAVED_GAMES_PAUSE_DIFF_ID) {
        char buf[64];
        csnzprintf(buf, sizeof(buf), "DIFFICULTY:  < %s >", port_saved_games_difficulty_label(port_saved_games_get_live_difficulty()));
        ascii_string_to_wchar_string(buf, text->m_string, 1024, 0);
        return true;
    }
    if (id == PORT_SAVED_GAMES_PAUSE_DIFF_DESC_ID) {
        ascii_string_to_wchar_string("Use Left / Right to change Campaign Difficulty live.", text->m_string, 1024, 0);
        return true;
    }
    if (id == PORT_SAVED_GAMES_PAUSE_SAVE_ID) {
        if (start_menu_campaign_saved_at_current_tick())
            ascii_string_to_wchar_string("GAME SAVED", text->m_string, 1024, 0);
        else if (g_pause_save_fail_until_ms != 0)
            ascii_string_to_wchar_string("CAN'T SAVE NOW", text->m_string, 1024, 0);
        else
            ascii_string_to_wchar_string("SAVE GAME", text->m_string, 1024, 0);
        return true;
    }
    if (id == PORT_SAVED_GAMES_PAUSE_SAVE_DESC_ID) {
        if (g_pause_save_status[0])
            ustrnzcpy(text->m_string, g_pause_save_status, 1024);
        else
            ascii_string_to_wchar_string("Create a protected manual save slot without quitting.", text->m_string, 1024, 0);
        return true;
    }
    return c_start_menu_pane_screen_widget::get_string_by_string_id(id, text);
}

static bool start_menu_campaign_difficulty_row_focused(c_start_menu_game_campaign *screen, c_gui_list_item_widget **out_item)
{
    if (out_item) *out_item = 0;
    if (!screen) return false;
    c_gui_list_widget *list = screen->get_child_list_widget(_start_menu_string_start_menu_items);
    c_gui_widget *focused = screen->get_focused_widget();
    if (!list || !focused || focused->get_type() != _gui_list_item_widget || focused->get_parent() != list)
        return false;
    c_gui_list_item_widget *item = static_cast<c_gui_list_item_widget *>(focused);
    c_gui_data *data = list->get_data();
    long choice = -1;
    if (!data || !data->get_string_id_value(item->get_element_handle(), _start_menu_string_name, &choice))
        return false;
    if (choice != PORT_SAVED_GAMES_PAUSE_DIFF_ID)
        return false;
    if (out_item) *out_item = item;
    return true;
}

bool c_start_menu_game_campaign::controller_event_should_go_to_parent(const c_controller_input_message *message)
{
    if (message && (message->m_event_type == 2 || message->m_event_type == 4) &&
        start_menu_campaign_difficulty_row_focused(this, 0))
        return false;
    return true;
}

bool c_start_menu_game_campaign::handle_controller_input_message(const c_controller_input_message *message)
{
    c_gui_list_item_widget *item = 0;
    if (message && (message->m_event_type == 2 || message->m_event_type == 4) &&
        start_menu_campaign_difficulty_row_focused(this, &item))
    {
        const long cur = port_saved_games_get_live_difficulty();
        const long dir = (message->m_event_type == 4) ? 1 : -1;
        const long next = (cur + dir + 4) % 4;
        if (port_saved_games_set_live_difficulty(next)) {
            ::user_interface_play_sound(_ui_sound_horizontal_navigation, m_core_definition.sound_override_index);
            c_static_wchar_string<1024> label;
            if (get_string_by_string_id(PORT_SAVED_GAMES_PAUSE_DIFF_ID, &label))
                start_menu_campaign_set_item_label(item, label.m_string);
            // Difficulty changed while paused: allow saving again with the new difficulty.
            if (g_pause_saved_tick >= 0) {
                g_pause_saved_tick = -1;
                if (c_gui_list_item_widget *save_item = start_menu_campaign_find_item_by_choice(this, PORT_SAVED_GAMES_PAUSE_SAVE_ID))
                    start_menu_campaign_set_item_label(save_item, L"SAVE GAME");
            }
        }
        return true;
    }
    return c_start_menu_pane_screen_widget::handle_controller_input_message(message);
}
#endif

void c_start_menu_game_campaign::initialize_datasource()
{
    c_start_menu_pane_screen_widget::initialize_datasource();
    long datasource_count = m_datasource_count;
    long datasource_index = 0;
    if (datasource_count > 0)
    {
        c_gui_data **datasource = m_datasource;
        do
        {
            if ((*datasource)->get_name() == STRING_ID(gui, sidebar_items))
            {
                c_start_menu_item_gui_data *item = (c_start_menu_item_gui_data *)m_datasource[datasource_index];
                if (item != 0)
                {
                    item->clear_disabled_elements();
                    // Directly launched offline Campaign has no hosted squad.
                    const bool local_campaign = tls_game_globals()->options.game_simulation == _game_simulation_local;
                    if (!local_campaign && !network_life_cycle_is_squad_host())
                    {
                        item->set_disabled_element(0x29c, 0x11f);
                        item->set_disabled_element(0x29c, 0x120);
                    }
                    else
                    {
                        game_globals_storage *globals = tls_game_globals();
                        if (globals->options.game_mode == 1 && !game_campaign_is_multiplayer() &&
                            (((unsigned int)(globals->options.game_mode == 1 ? globals->options.primary_skulls : 0) &
                              1u) != 0))
                            item->set_disabled_element(0x29c, 0x11f);
                    }
                    const long max_coop_players = saved_game_files_get_max_coop_players();
                    const long total_players =
                        user_interface_squad_exists() ? user_interface_squad_get_player_count() : 1;
                    const long local_players =
                        user_interface_squad_exists() ? user_interface_squad_get_local_player_count() : 1;
                    const bool allow_save_and_quit =
                        !user_interface_squad_exists() ||
                        (total_players >= 1 && total_players <= max_coop_players && local_players == total_players);
                    if (!allow_save_and_quit)
                        item->set_disabled_element(0x29c, 0x121);
                    else
                        item->set_disabled_element(0x29c, 0x106);
                    if (!network_life_cycle_squad_local_peer_is_leader())
                        item->set_disabled_element(0x29c, STRING_ID(gui_dialog, in_game_change_network_privacy));
                    if (network_squad_session_get_session_class() != 2 || game_campaign_is_multiplayer())
                        item->set_disabled_element(0x29c, STRING_ID(gui_dialog, in_game_change_network_privacy));
                    g_pause_save_status[0] = 0;
                    g_pause_save_fail_until_ms = 0;
                    if (allow_save_and_quit)
                    {
                        c_gui_list_widget *list = get_child_list_widget(_start_menu_string_start_menu_items);
                        void *memory = user_interface_malloc_tracked(sizeof(c_pc_start_menu_campaign_data), 0, 0);
                        if (list && memory)
                        {
                            c_gui_tag_datasource *orig = (c_gui_tag_datasource *)m_datasource[datasource_index];
                            m_datasource[datasource_index] = new (memory) c_pc_start_menu_campaign_data(*orig);
                            orig->dispose();
                            orig->~c_gui_tag_datasource();
                            user_interface_free(orig);
                            start_menu_campaign_extend_slots(list, 2);
                        }
                    }
                }
                break;
            }
            datasource_index++;
            datasource++;
        } while (datasource_index < datasource_count);
    }
}

void c_start_menu_game_campaign::update(unsigned long current_milliseconds)
{
    c_start_menu_pane_screen_widget::update(current_milliseconds);
    c_gui_custom_bitmap_widget *map_bitmap =
        (c_gui_custom_bitmap_widget *)get_child_widget(_gui_bitmap_widget, _string_id_map_image);
    bool show_widget;
    if (game_time_globals->initialized)
    {
        show_widget = (bool)((game_time_globals->flags >> 2) & 1);
    }
    else
    {
        show_widget = false;
    }
    c_gui_widget *widget = get_child_widget(_gui_group_widget, 0x341);
    if (widget)
    {
        widget->set_visible(show_widget);
    }
    if (map_bitmap)
    {
        game_globals_storage *globals = tls_game_globals();
        bool in_game = globals && (globals->initializing || globals->map_active);
        if (in_game)
        {
            map_bitmap->set_map_image(_custom_map_image_type_normal, globals->options.map_id, true);
        }
    }
    g_pause_last_update_ms = current_milliseconds;
    if (g_pause_save_fail_until_ms != 0 && (long)(current_milliseconds - g_pause_save_fail_until_ms) >= 0)
    {
        g_pause_save_fail_until_ms = 0;
        g_pause_save_status[0] = 0;
        if (!start_menu_campaign_saved_at_current_tick())
        {
            if (c_gui_list_item_widget *save_item = start_menu_campaign_find_item_by_choice(this, PORT_SAVED_GAMES_PAUSE_SAVE_ID))
                start_menu_campaign_set_item_label(save_item, L"SAVE GAME");
        }
    }
}

bool c_start_menu_game_campaign::handle_dialog_result(const c_dialog_result_message *message)
{
    bool handled = c_start_menu_game_multiplayer::handle_leave_game_response(this, message);
    if (!handled)
    {
        switch (message->get_dialog_name())
        {
        case _start_menu_string_in_campaign_save_and_quit:
        case _start_menu_string_in_coop_end_game:
            if (message->get_dialog_result() == 0)
            {
                c_window_manager *manager = &g_window_manager;
                manager->m_fade_in = 1;
                manager->m_fade_held = 1;
                close_start_menu();
            }
            handled = true;
            break;
        case _start_menu_string_in_campaign_revert_to_last_save:
            if (message->get_dialog_result() == 0)
            {
                ::simulation_queue_game_global_event_insert(_simulation_queue_game_global_event_main_revert_map);
                close_start_menu();
            }
            handled = true;
            break;
        case _start_menu_string_in_campaign_restart_level:
            if (message->get_dialog_result() == 0)
            {
                ::simulation_queue_game_global_event_insert(_simulation_queue_game_global_event_main_save_map);
                close_start_menu();
            }
            handled = true;
            break;
        case _start_menu_string_lobby_privacy:
        {
            long advertisement = user_interface_networking_get_session_advertisement();
            switch ((unsigned long)message->get_dialog_result())
            {
            case 0:
                advertisement = 0;
                break;
            case 1:
                advertisement = 1;
                break;
            case 2:
                advertisement = 2;
                break;
            }
            user_interface_networking_set_session_advertisement(advertisement);
            handled = true;
            break;
        }
        default:
            break;
        }
    }
    if (!handled)
    {
        handled = false;
        if (message->get_dialog_name() == _start_menu_string_device_selection)
        {
            if (message->get_dialog_result() == 0)
                content_catalogue_display_device_selection_guide_interface(message->get_controller());
            handled = true;
        }
    }
    return handled;
}

void c_gui_start_menu_hq_service_record::initialize()
{
    gui_screen_widget_initialize(this);
    this->add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy) c_magic_string_game_tag_parser(
        L"<bnet-pro-button", this, parse_xml_look_sensitivity));
    this->add_game_tag_parser(new (0, 0, _ui_allocation_marker_dummy)
                                  c_magic_string_game_tag_parser(L"<bnet-pro-message", this, parse_xml_look_centering));
}

static __forceinline s_start_menu_game_campaign_marketplace_binding
start_menu_game_campaign_bind_marketplace(e_controller_index controller_index)
{
    s_start_menu_game_campaign_marketplace_binding binding;
    binding.controller_index = controller_index;
    binding.check = &g_player_marketplace_users[controller_index];
    return binding;
}

bool c_gui_start_menu_hq_service_record::handle_list_item_chosen(const c_controller_input_message *message, long list,
                                                                 c_gui_list_item_widget *item, c_gui_data *data)
{
    bool handled = false;
    if (list == _start_menu_string_start_menu_items)
    {
        long value = -1;
        const bool &has_value = data->get_string_id_value(item->get_element_handle(), _start_menu_string_name, &value);
        if (has_value)
        {
            switch (value)
            {
            case _start_menu_string_marketplace:
            {
                e_controller_index controller = this->get_any_responding_controller();
                marketplace_show_ui(controller, 0, 0, -1);
                break;
            }
            case _start_menu_string_file_share_bungie:
                if (get_alpha_is_external_beta())
                    handled = true;
                break;
            case _start_menu_string_bnet_pro:
            {
                const s_start_menu_game_campaign_marketplace_binding &binding =
                    start_menu_game_campaign_bind_marketplace(this->get_any_responding_controller());
                binding.check->controller_index = binding.controller_index;
                s_player_marketplace_user *user = binding.check;
                if (user->pending)
                {
                    if (!user->consume_pending)
                        marketplace_consume_assets(user, user->offer_id);
                    else
#if defined(__clang__)
                        marketplace_consume_assets(user, 0);
#else
                        marketplace_consume_assets((s_player_marketplace_user *)_rotl((unsigned long)user, 32), 0);
#endif
                }
                break;
            }
            }
        }
    }
    if (!handled)
        handled = c_start_menu_pane_screen_widget::handle_list_item_chosen(message, list, item, data);
    return handled;
}

bool c_start_menu_game_campaign::handle_list_item_chosen(const c_controller_input_message *message, long list,
                                                         c_gui_list_item_widget *item, c_gui_data *data)
{
    bool handled = false;
    if (list == _start_menu_string_start_menu_items)
    {
        long choice = -1;
        if (data->get_string_id_value(item->get_element_handle(), _start_menu_string_name, &choice))
        {
            switch (choice)
            {
            case _start_menu_string_restart_level:
            {
                void *memory = user_interface_malloc_tracked(sizeof(c_load_dialog_screen_message), 0, 0);
                c_load_dialog_screen_message *dialog =
                    memory
                        ? new (memory)
                              c_load_dialog_screen_message(message->get_controller(), get_render_window(), get_name(),
                                                           _start_menu_string_in_campaign_restart_level, get_name())
                        : 0;
                if (dialog)
                    ::user_interface_messaging_post(dialog);
                handled = true;
                break;
            }
            case _start_menu_string_revert_to_last_save:
            {
                void *memory = user_interface_malloc_tracked(sizeof(c_load_dialog_screen_message), 0, 0);
                c_load_dialog_screen_message *dialog =
                    memory ? new (memory) c_load_dialog_screen_message(
                                 message->get_controller(), get_render_window(), get_name(),
                                 _start_menu_string_in_campaign_revert_to_last_save, get_name())
                           : 0;
                if (dialog)
                    ::user_interface_messaging_post(dialog);
                handled = true;
                break;
            }
            case _start_menu_string_leave_game:
            {
                void *memory = user_interface_malloc_tracked(sizeof(c_load_dialog_screen_message), 0, 0);
                c_load_dialog_screen_message *dialog =
                    memory ? new (memory) c_load_dialog_screen_message(message->get_controller(), get_render_window(),
                                                                       get_name(), _start_menu_string_in_coop_end_game,
                                                                       get_name())
                           : 0;
                if (dialog)
                    ::user_interface_messaging_post(dialog);
                handled = true;
                break;
            }
            case _start_menu_string_save_and_quit:
            {
                void *memory = user_interface_malloc_tracked(sizeof(c_load_dialog_screen_message), 0, 0);
                c_load_dialog_screen_message *dialog =
                    memory
                        ? new (memory)
                              c_load_dialog_screen_message(message->get_controller(), get_render_window(), get_name(),
                                                           _start_menu_string_in_campaign_save_and_quit, get_name())
                        : 0;
                if (dialog)
                    ::user_interface_messaging_post(dialog);
                handled = true;
                break;
            }
            case _start_menu_string_resume:
                close_start_menu();
                handled = true;
                break;
#if !defined(_XBOX) || defined(__clang__)
            case PORT_SAVED_GAMES_PAUSE_DIFF_ID:
            {
                // Browsed with Left / Right instead of clicking to cycle.
                handled = true;
                break;
            }
            case PORT_SAVED_GAMES_PAUSE_SAVE_ID:
            {
                if (start_menu_campaign_saved_at_current_tick()) {
                    // Game is frozen while paused — already saved at this simulation tick.
                    ::user_interface_play_sound(_ui_sound_error, m_core_definition.sound_override_index);
                    handled = true;
                    break;
                }
                const bool ok = port_saved_games_write_manual_in_game(g_pause_save_status, 160);
                if (ok) {
                    game_globals_storage *g = tls_game_globals();
                    g_pause_saved_tick = (game_time_globals && game_time_globals->initialized) ? game_time_globals->time : 0;
                    g_pause_saved_map_id = g ? g->options.map_id : 0;
                    g_pause_save_fail_until_ms = 0;
                    ::user_interface_play_sound(_ui_sound_party_up, m_core_definition.sound_override_index);
                    start_menu_campaign_set_item_label(item, L"GAME SAVED");
                } else {
                    g_pause_save_fail_until_ms = (g_pause_last_update_ms ? g_pause_last_update_ms : 1u) + 2000u;
                    ::user_interface_play_sound(_ui_sound_error, m_core_definition.sound_override_index);
                    start_menu_campaign_set_item_label(item, L"CAN'T SAVE NOW");
                }
                handled = true;
                break;
            }
#endif
            case _start_menu_string_lobby_privacy:
            {
                void *memory = user_interface_malloc_tracked(sizeof(c_load_dialog_screen_message), 0, 0);
                c_load_dialog_screen_message *dialog =
                    memory ? new (memory)
                                 c_load_dialog_screen_message(message->get_controller(), get_render_window(),
                                                              get_name(), _start_menu_string_lobby_privacy, get_name())
                           : 0;
                if (dialog)
                {
                    dialog->set_parent_screen_index(get_screen_index());
                    ::user_interface_messaging_post(dialog);
                }
                handled = true;
                break;
            }
            }
        }
    }
    if (!handled)
        handled = c_start_menu_pane_screen_widget::handle_list_item_chosen(message, list, item, data);
    return handled;
}

c_gui_bitmap_widget *
c_start_menu_game_campaign::create_bitmap_widget(const s_runtime_bitmap_widget_definition *definition)
{
    if (definition->name == _string_id_map_image)
        return new (0, 0, _ui_allocation_marker_dummy) c_gui_custom_bitmap_widget();
    return new (0, 0, _ui_allocation_marker_dummy) c_gui_bitmap_widget();
}
