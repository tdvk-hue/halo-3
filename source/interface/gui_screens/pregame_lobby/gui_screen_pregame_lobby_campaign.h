#ifndef INTERFACE_GUI_SCREENS_PREGAME_LOBBY_GUI_SCREEN_PREGAME_LOBBY_CAMPAIGN_H
#define INTERFACE_GUI_SCREENS_PREGAME_LOBBY_GUI_SCREEN_PREGAME_LOBBY_CAMPAIGN_H

#include "tag_files/string_id_defines.h"

#include "interface/gui_screens/pregame_lobby/gui_screen_pregame_lobby.h"
#include "game/player_types.h"
#include <string.h>

// String ids the campaign lobby screen uses, named after their cache string table entries.
enum e_pregame_lobby_campaign_string_id
{
    _pregame_lobby_campaign_string_level = STRING_ID(global, level),
    _pregame_lobby_campaign_string_difficulty = STRING_ID(global, difficulty),
    _pregame_lobby_campaign_string_target = STRING_ID(gui, target),
    _pregame_lobby_campaign_string_in_progress = STRING_ID(gui, in_progress),
    _pregame_lobby_campaign_string_pregame_selection_enumeration_in_progress_title =
        STRING_ID(gui, pregame_selection_enumeration_in_progress_title),
    _pregame_lobby_campaign_string_pregame_selection_enumeration_in_progress_message =
        STRING_ID(gui, pregame_selection_enumeration_in_progress_message),
    _pregame_lobby_campaign_string_lobby_list = STRING_ID(gui, lobby_list),
    _pregame_lobby_campaign_string_title_campaign = STRING_ID(gui, title_campaign),
    _pregame_lobby_campaign_string_header_campaign = STRING_ID(gui, header_campaign),
    _pregame_lobby_campaign_string_start_campaign_new = STRING_ID(gui, start_campaign_new),
    _pregame_lobby_campaign_string_start_campaign_resume = STRING_ID(gui, start_campaign_resume),
    _pregame_lobby_campaign_string_options_leader_campaign = STRING_ID(gui, options_leader_campaign),
    _pregame_lobby_campaign_string_options_member_campaign = STRING_ID(gui, options_member_campaign),
    _pregame_lobby_campaign_string_difficulty_image = STRING_ID(gui, difficulty_image),
};

struct s_gui_screen_pregame_lobby_campaign_players
{
    s_player_identifier identifiers[16];
};
class c_gui_screen_pregame_lobby_campaign : public c_gui_screen_pregame_lobby
{
public:
    __forceinline c_gui_screen_pregame_lobby_campaign(long name) :
        c_gui_screen_pregame_lobby(name), m_player_count(NONE)
    {
        memset(&m_players, 0, sizeof(m_players));
        m_saved_game_controller = _controller_index_none;
        m_loading_screen_time = 0;
    }
    virtual bool handle_controller_input_message(const c_controller_input_message *message);
    virtual void update(unsigned long milliseconds);
    virtual long get_lobby_header();
    virtual long get_lobby_title();
    virtual long get_start_status_text(bool is_leader);
    virtual long get_start_button_name();
    virtual long get_gui_game_mode();
    virtual void initialize();
    virtual bool handle_list_item_chosen(const c_controller_input_message *message, long list,
                                         c_gui_list_item_widget *list_item_widget, c_gui_data *data);
    virtual void initialize_datasource();
    virtual bool get_string_by_string_id(long id, c_static_wchar_string<1024> *text);
    long m_player_count;
    s_gui_screen_pregame_lobby_campaign_players m_players;
    e_controller_index m_saved_game_controller;
    unsigned long m_loading_screen_time;
};
static_assert(sizeof(void *) != 4 || sizeof(c_gui_screen_pregame_lobby_campaign) == 0x1b20,
              "pregame_lobby_campaign_size");

extern "C" bool parse_xml_lobby_campaign_map_name(void *context, wchar_t *output, long capacity);
extern "C" bool parse_xml_lobby_campaign_difficulty(void *context, wchar_t *output, long capacity);
extern "C" bool parse_xml_lobby_campaign_insertion_point(void *context, wchar_t *output, long capacity);

#endif // INTERFACE_GUI_SCREENS_PREGAME_LOBBY_GUI_SCREEN_PREGAME_LOBBY_CAMPAIGN_H
