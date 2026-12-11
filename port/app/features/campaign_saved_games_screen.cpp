// port/probe/extra: Campaign Save Manager bridge (zlib compression, party matching, native Saved Games browser).
// Reuses Halo 3's native campaign_select_level screen skin (scrollable list, 4K HD map banner preview,
// description panel, Conduit HD fonts, and native controller + mouse navigation).

#include <new>
#include "cseries/cseries.h"
#include <stdlib.h>
#include <string.h>

#include "port_campaign_saves.h"
#include "saved_games/campaign_autosave.h"
#include "saved_games/game_state.h"
#include "saved_games/game_state_header_types.h"
#include "saved_games/saved_game_files.h"
#include "saved_games/content_catalogue_types.h"
#include "game/game_options.h"
#include "game/game_globals_storage.h"
#include "game/game.h"
#include "main/levels.h"
#include "main/levels_globals.h"
#include "interface/user_interface_clock.h"
#include "interface/gui_screens/start_menu/start_menu_string_ids.h"
#include "networking/logic/network_session_game_setup.h"
#include "networking/logic/network_session_interface.h"
#include <stddef.h>
#include "interface/c_gui_widget.h"
#include "interface/gui_widget_hierarchy.h"
#include "interface/c_gui_screen_widget.h"
#include "interface/c_gui_list_widget.h"
#include "interface/c_gui_list_item_widget.h"
#include "interface/c_gui_text_widget.h"
#include "interface/c_gui_bitmap_widget.h"
#include "interface/gui_custom_bitmap_widget.h"
#include "interface/user_interface_data.h"
#include "interface/user_interface.h"
#include "interface/user_interface_utilities.h"
#include "interface/user_interface_memory.h"
#include "interface/user_interface_messages.h"
void user_interface_messaging_post(const c_message *message);
#include "interface/user_interface_session.h"
#include "interface/user_interface_networking.h"
#include "interface/user_interface_window_manager.h"
#include "interface/c_controller.h"
#include "interface/gui_screens/campaign/campaign_select_level_string_ids.h"
#include "tag_files/string_ids.h"
#include "text/unicode.h"
#include "text/ascii_wchar_conversion.h"
#include "zlib/zlib.h"

extern "C" {
bool saved_game_files_read_native_slot_raw(
    e_controller_index controller_index, long player_count,
    void *out_header, long header_size, void *out_state, long state_size);
bool game_state_write_manual_snapshot_to_library(wchar_t *status_out, long status_cap);
bool game_state_set_live_campaign_difficulty(long difficulty);
long game_state_get_live_campaign_difficulty(void);
}

namespace {

static const unsigned int k_state_raw_size = 0x7e0000u;
static const long k_saved_games_title_id = 0x72100040L;
static const long k_saved_games_empty_id = 0x72100041L;
static const long k_saved_games_desc_id  = 0x72100042L;

static bool g_opened_from_pause = false;
static bool g_imported_existing = false;

static void ascii_with_glyphs_to_wchar(const char *src, wchar_t *dst, long cap)
{
    if (!dst || cap <= 0) return;
    long i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            unsigned char c = (unsigned char)src[i];
            if (c == 0x01) dst[i] = (wchar_t)0xE102;      // Xbox X button
            else if (c == 0x02) dst[i] = (wchar_t)0xE103; // Xbox Y button
            else if (c == 0x03) dst[i] = (wchar_t)0xE104; // Xbox LB button
            else if (c == 0x04) dst[i] = (wchar_t)0xE105; // Xbox RB button
            else if (c == 0x05) dst[i] = (wchar_t)0xE100; // Xbox A button
            else dst[i] = (wchar_t)c;
            ++i;
        }
    }
    dst[i] = 0;
}

static bool gamertag_looks_like_guest(const char *name)
{
    if (!name || !name[0]) return false;
    size_t n = strlen(name);
    return n >= 3 && name[n - 3] == '(' && name[n - 2] >= '1' && name[n - 2] <= '3' && name[n - 1] == ')';
}

static void copy_wchar_to_ascii(const wchar_t *src, char *dst, unsigned int cap)
{
    if (!dst || cap == 0) return;
    unsigned int i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            unsigned short ch = (unsigned short)src[i];
            dst[i] = (ch >= 32 && ch < 127) ? (char)ch : '?';
            ++i;
        }
    }
    dst[i] = '\0';
}

static unsigned long long xuid_from_identifier(const s_player_identifier *id)
{
    if (!id) return 0ull;
    unsigned long long v = 0;
    memcpy(&v, id->data, sizeof(v));
    return v;
}

static int collect_current_party(
    unsigned long long xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS],
    unsigned char guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS],
    char names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX],
    bool *out_has_remote)
{
    memset(xuids, 0, sizeof(unsigned long long) * PORT_CAMPAIGN_SAVE_MAX_PLAYERS);
    memset(guests, 0, PORT_CAMPAIGN_SAVE_MAX_PLAYERS);
    memset(names, 0, PORT_CAMPAIGN_SAVE_MAX_PLAYERS * PORT_CAMPAIGN_SAVE_NAME_MAX);
    if (out_has_remote) *out_has_remote = false;

    int count = 0;
    if (user_interface_squad_exists()) {
        long total = user_interface_squad_get_player_count();
        long local = user_interface_squad_get_local_player_count();
        if (out_has_remote) *out_has_remote = (total > local);
        for (long i = 0; i < 16 && count < PORT_CAMPAIGN_SAVE_MAX_PLAYERS; ++i) {
            if (!user_interface_squad_is_player_valid(i)) continue;
            e_controller_index ctrl = user_interface_squad_get_controller_index(i);
            const s_player_identifier *pid = user_interface_squad_get_player_identifier(i);
            const s_player_configuration *cfg = user_interface_squad_get_player_data(i);
            bool is_guest = false;
            if ((unsigned long)ctrl < 4)
                is_guest = port_profile_user_is_guest((unsigned int)ctrl) != 0 || controller_get(ctrl)->is_guest();
            guests[count] = is_guest ? 1u : 0u;
            if (is_guest) {
                xuids[count] = 0ull;
                strncpy(names[count], "Guest", PORT_CAMPAIGN_SAVE_NAME_MAX - 1);
            } else {
                unsigned long long x = (cfg && cfg->client.xuid) ? cfg->client.xuid : xuid_from_identifier(pid);
                xuids[count] = x;
                if (cfg && cfg->client.name[0])
                    copy_wchar_to_ascii(cfg->client.name, names[count], PORT_CAMPAIGN_SAVE_NAME_MAX);
                else
                    csnzprintf(names[count], PORT_CAMPAIGN_SAVE_NAME_MAX, "Player %d", count + 1);
            }
            ++count;
        }
        return count;
    }

    for (long c = 0; c < 4 && count < PORT_CAMPAIGN_SAVE_MAX_PLAYERS; ++c) {
        c_controller_interface *ci = controller_get((e_controller_index)c);
        if (!ci || !ci->in_use()) continue;
        bool is_guest = port_profile_user_is_guest((unsigned int)c) != 0 || ci->is_guest();
        guests[count] = is_guest ? 1u : 0u;
        if (is_guest) {
            xuids[count] = 0ull;
            strncpy(names[count], "Guest", PORT_CAMPAIGN_SAVE_NAME_MAX - 1);
        } else {
            s_player_identifier pid;
            const s_player_identifier *p = ci->get_player_identifier(&pid);
            xuids[count] = xuid_from_identifier(p);
            const wchar_t *gt = ci->get_display_name();
            if (gt && gt[0])
                copy_wchar_to_ascii(gt, names[count], PORT_CAMPAIGN_SAVE_NAME_MAX);
            else
                csnzprintf(names[count], PORT_CAMPAIGN_SAVE_NAME_MAX, "Player %d", count + 1);
        }
        ++count;
    }
    return count;
}

static bool populate_meta_from_header(
    const s_game_state_header_layout *hdr,
    unsigned int header_size,
    unsigned int state_size,
    int kind,
    int pinned,
    unsigned int game_ticks,
    port_campaign_save_meta *meta)
{
    if (!hdr || !meta || hdr->game_options.game_mode != 1 || hdr->game_options.game_playback)
        return false;
    memset(meta, 0, sizeof(*meta));
    meta->game_ticks = game_ticks;
    meta->campaign_id = (int)hdr->game_options.campaign_id;
    meta->map_id = (int)hdr->game_options.map_id;
    meta->difficulty = (int)hdr->game_options.campaign_difficulty;
    meta->insertion_point = (int)hdr->game_options.campaign_insertion_point;
    meta->primary_skulls = (unsigned int)hdr->game_options.primary_skulls;
    meta->secondary_skulls = (unsigned int)hdr->game_options.secondary_skulls;
    meta->kind = kind;
    meta->pinned = pinned ? 1 : 0;
    meta->map_checksum = (unsigned int)hdr->checksum;
    // Hash the full header (including state digest) so hash_match only triggers on true byte-identical copies
    // (e.g. P1+P2 mirror import); same-moment dedup across Pause Save Game / Save & Quit uses game_ticks.
    meta->header_hash = port_campaign_saves_hash64(hdr, header_size);
    meta->header_size = header_size;
    meta->state_size = state_size;

    int count = 0;
    for (int i = 0; i < 16 && count < PORT_CAMPAIGN_SAVE_MAX_PLAYERS; ++i) {
        const game_player_options &p = hdr->game_options.players[i];
        if (!p.valid || p.left_game) continue;
        char parsed_name[PORT_CAMPAIGN_SAVE_NAME_MAX];
        parsed_name[0] = '\0';
        if (p.configuration.client.name[0])
            copy_wchar_to_ascii(p.configuration.client.name, parsed_name, sizeof(parsed_name));
        unsigned long long x = p.configuration.client.xuid
            ? p.configuration.client.xuid
            : xuid_from_identifier(&p.player_identifier);
        // Note: client.guest byte in H3 header is signed-in/live status (1 for real profiles),
        // so only mark guest when XUID is empty or gamertag has Xbox "(1)"/"(2)"/"(3)" guest suffix.
        bool is_guest = (x == 0ull) || gamertag_looks_like_guest(parsed_name);
        meta->guests[count] = is_guest ? 1u : 0u;
        if (is_guest) {
            meta->xuids[count] = 0ull;
            strncpy(meta->names[count], parsed_name[0] ? parsed_name : "Guest", PORT_CAMPAIGN_SAVE_NAME_MAX - 1);
        } else {
            meta->xuids[count] = x;
            if (parsed_name[0])
                strncpy(meta->names[count], parsed_name, PORT_CAMPAIGN_SAVE_NAME_MAX - 1);
            else
                csnzprintf(meta->names[count], PORT_CAMPAIGN_SAVE_NAME_MAX, "Player %d", count + 1);
        }
        ++count;
    }
    if (count < 1) return false;
    meta->player_count = count;
    return true;
}

static bool lookup_map_name_ascii(int map_id, char *out, unsigned int cap)
{
    levels_map_datum level;
    if (g_level_globals.map_levels &&
        levels_try_and_get_datum(g_level_globals.map_levels, map_id, (s_datum *)&level) &&
        level.display_name[0])
    {
        copy_wchar_to_ascii(level.display_name, out, cap);
        return true;
    }
    switch (map_id) {
    case 3005: strncpy(out, "Arrival", cap - 1); out[cap - 1] = 0; return true;
    case 3010: strncpy(out, "Sierra 117", cap - 1); out[cap - 1] = 0; return true;
    case 3020: strncpy(out, "Crow's Nest", cap - 1); out[cap - 1] = 0; return true;
    case 3030: strncpy(out, "Tsavo Highway", cap - 1); out[cap - 1] = 0; return true;
    case 3040: strncpy(out, "The Storm", cap - 1); out[cap - 1] = 0; return true;
    case 3050: strncpy(out, "Floodgate", cap - 1); out[cap - 1] = 0; return true;
    case 3070: strncpy(out, "The Ark", cap - 1); out[cap - 1] = 0; return true;
    case 3100: strncpy(out, "The Covenant", cap - 1); out[cap - 1] = 0; return true;
    case 3120: strncpy(out, "Cortana", cap - 1); out[cap - 1] = 0; return true;
    case 3130: strncpy(out, "Halo", cap - 1); out[cap - 1] = 0; return true;
    default:
        csnzprintf(out, cap, "Mission %d", map_id);
        return false;
    }
}

static bool lookup_insertion_name_ascii(int map_id, int insertion_point, char *out, unsigned int cap)
{
    levels_insertion_datum list;
    if (levels_try_and_get_insertion(map_id, &list) &&
        insertion_point >= 0 && insertion_point < list.insertion_count &&
        list.names[insertion_point][0])
    {
        copy_wchar_to_ascii(list.names[insertion_point], out, cap);
        return true;
    }
    if (insertion_point <= 0)
        strncpy(out, "Mission Start", cap - 1);
    else if (insertion_point == 1)
        strncpy(out, "Rally Point Alpha", cap - 1);
    else if (insertion_point == 2)
        strncpy(out, "Rally Point Bravo", cap - 1);
    else
        csnzprintf(out, cap, "Rally Point %d", insertion_point);
    out[cap - 1] = '\0';
    return false;
}

static int count_bits(unsigned int v)
{
    int n = 0;
    while (v) { n += (int)(v & 1u); v >>= 1; }
    return n;
}

static bool save_is_auto(const port_campaign_save_meta &m)
{
    return m.kind != PORT_SAVE_KIND_MANUAL && m.pinned == 0;
}

static const char *save_kind_label(const port_campaign_save_meta &m)
{
    if (m.completed) return "Mission Complete";
    if (!save_is_auto(m)) return "Your Save";
    if (m.kind == PORT_SAVE_KIND_LIVE_QUIT) return "Save & Quit";
    return "Checkpoint";
}

static bool apply_save_options_to_session(const port_campaign_save_meta &m, bool load_checkpoint)
{
    if (!user_interface_squad_exists())
        return false;
    bool ok = user_interface_squad_set_map((e_campaign_id)m.campaign_id, (e_map_id)m.map_id) &&
              network_squad_session_set_campaign_difficulty((e_campaign_difficulty_level)m.difficulty) &&
              network_squad_session_set_primary_skulls((long)m.primary_skulls) &&
              network_squad_session_set_secondary_skulls((long)m.secondary_skulls) &&
              network_squad_session_set_campaign_insertion_point((short)m.insertion_point);
    if (!ok)
        return false;

    if (load_checkpoint) {
        port_campaign_saves_set_pending(m.id);
        e_controller_index active = _controller_index_0;
        for (long i = 0; i < 16; ++i) {
            if (user_interface_squad_is_player_valid(i)) {
                e_controller_index c = user_interface_squad_get_controller_index(i);
                if ((unsigned long)c < 4) { active = c; break; }
            }
        }
        __lwsync();
        _InterlockedExchange(&g_user_interface_globals.active_controller.value, (long)active);
    } else {
        port_campaign_saves_clear_pending();
        __lwsync();
        _InterlockedExchange(&g_user_interface_globals.active_controller.value, -1);
    }
    return true;
}

// 2-step Mission -> Saves datasource feeding Halo 3's campaign_select_level list widget.
// Step 1 (_level_missions): missions with saves (in campaign order) for the active SOLO / CO-OP tab.
// Step 2 (_level_saves): saves for the chosen mission (newest first), with date & time on the left rows.
class c_saved_games_datasource : public c_gui_ordered_data
{
public:
    enum e_tab {
        _tab_solo = 0,
        _tab_coop = 1,
    };

    enum e_level {
        _level_missions = 0,
        _level_saves = 1,
    };

    struct s_mission_group {
        int map_id;
        int save_count;
        port_campaign_save_meta latest;
        int latest_match;
    };

    static const int k_max_missions = 24;

    c_saved_games_datasource()
        : m_level(_level_missions),
          m_tab(_tab_solo),
          m_tab_initialized(false),
          m_selected_map_id(0),
          m_mission_count(0),
          m_default_mission_index(0),
          m_other_tab_count(0),
          m_save_count(0),
          m_confirm_delete_index(-1),
          m_generation(0),
          m_party_count(1),
          m_has_remote(false)
    {
        memset(m_missions, 0, sizeof(m_missions));
        memset(m_saves, 0, sizeof(m_saves));
        memset(m_save_matches, 0, sizeof(m_save_matches));
        memset(m_show_seconds, 0, sizeof(m_show_seconds));
        memset(m_party_xuids, 0, sizeof(m_party_xuids));
        memset(m_party_guests, 0, sizeof(m_party_guests));
        memset(m_party_names, 0, sizeof(m_party_names));
    }

    static bool matches_tab(const port_campaign_save_meta &m, int tab)
    {
        return (tab == _tab_solo) ? (m.player_count == 1) : (m.player_count > 1);
    }

    void refresh()
    {
        m_party_count = collect_current_party(m_party_xuids, m_party_guests, m_party_names, &m_has_remote);

        static port_campaign_save_meta raw[PORT_CAMPAIGN_SAVE_MAX_LIST];
        int raw_count = port_campaign_saves_list(raw, PORT_CAMPAIGN_SAVE_MAX_LIST);

        int solo_count = 0, coop_count = 0;
        for (int i = 0; i < raw_count; ++i) {
            if (raw[i].player_count == 1) ++solo_count;
            else ++coop_count;
        }

        if (!m_tab_initialized) {
            m_tab = (m_party_count > 1) ? _tab_coop : _tab_solo;
            if (m_tab == _tab_coop && coop_count == 0 && solo_count > 0)
                m_tab = _tab_solo;
            else if (m_tab == _tab_solo && solo_count == 0 && coop_count > 0)
                m_tab = _tab_coop;
            m_tab_initialized = true;
        }

        m_other_tab_count = (m_tab == _tab_solo) ? coop_count : solo_count;

        // Build Step 1 mission groups for active tab (raw is already sorted newest-first).
        m_mission_count = 0;
        for (int i = 0; i < raw_count; ++i) {
            if (!matches_tab(raw[i], m_tab)) continue;
            int found = -1;
            for (int g = 0; g < m_mission_count; ++g) {
                if (m_missions[g].map_id == raw[i].map_id) {
                    found = g;
                    break;
                }
            }
            if (found >= 0) {
                ++m_missions[found].save_count;
            } else if (m_mission_count < k_max_missions) {
                s_mission_group &grp = m_missions[m_mission_count++];
                grp.map_id = raw[i].map_id;
                grp.save_count = 1;
                grp.latest = raw[i];
                grp.latest_match = port_campaign_saves_match_party(&raw[i], m_party_count, m_party_xuids, m_party_guests);
            }
        }

        // Sort missions in Halo 3 campaign order (map_id ascending: 3005 Arrival -> 3130 Halo).
        for (int i = 1; i < m_mission_count; ++i) {
            s_mission_group key = m_missions[i];
            int j = i - 1;
            while (j >= 0 && m_missions[j].map_id > key.map_id) {
                m_missions[j + 1] = m_missions[j];
                --j;
            }
            m_missions[j + 1] = key;
        }

        // Default cursor in Step 1 sits on the mission with the newest save.
        m_default_mission_index = 0;
        long long newest_ts = -1;
        for (int i = 0; i < m_mission_count; ++i) {
            if (m_missions[i].latest.timestamp > newest_ts) {
                newest_ts = m_missions[i].latest.timestamp;
                m_default_mission_index = i;
            }
        }

        // Build Step 2 save list for the chosen mission (newest first).
        m_save_count = 0;
        if (m_level == _level_saves) {
            for (int i = 0; i < raw_count && m_save_count < PORT_CAMPAIGN_SAVE_MAX_LIST; ++i) {
                if (!matches_tab(raw[i], m_tab)) continue;
                if (raw[i].map_id != m_selected_map_id) continue;
                m_saves[m_save_count] = raw[i];
                m_save_matches[m_save_count] = port_campaign_saves_match_party(
                    &raw[i], m_party_count, m_party_xuids, m_party_guests);
                m_show_seconds[m_save_count] = false;
                ++m_save_count;
            }
            // Add :SS only on rows that share the exact same minute with another save in this mission.
            for (int i = 0; i < m_save_count; ++i) {
                for (int j = i + 1; j < m_save_count; ++j) {
                    if (m_saves[i].year == m_saves[j].year &&
                        m_saves[i].month == m_saves[j].month &&
                        m_saves[i].day == m_saves[j].day &&
                        m_saves[i].hour == m_saves[j].hour &&
                        m_saves[i].minute == m_saves[j].minute)
                    {
                        m_show_seconds[i] = true;
                        m_show_seconds[j] = true;
                    }
                }
            }
        }

        m_generation = port_campaign_saves_generation();
    }

    int find_mission_index(int map_id) const
    {
        for (int i = 0; i < m_mission_count; ++i) {
            if (m_missions[i].map_id == map_id)
                return i;
        }
        return m_default_mission_index;
    }

    int active_count() const
    {
        return (m_level == _level_missions) ? m_mission_count : m_save_count;
    }

    long get_current_item_count_internal() override
    {
        int n = active_count();
        return n > 0 ? n : 1; // Always 1 row so empty state renders cleanly without focus crash.
    }

    void get_column_names(long *columns, long *count) override
    {
        columns[0] = _string_id_title;
        columns[1] = _string_id_description;
        *count = 2;
    }

    bool get_string_id_value(long element, long column, long *value) override
    {
        if (column == _string_id_image_name) {
            *value = _campaign_select_level_string_level_image;
            return true;
        }
        return false;
    }

    bool get_integer_value(long element, long column, long *value) override
    {
        if (column == _string_id_image_index) {
            const port_campaign_save_meta *m = preview_meta_at(element);
            if (m) {
                *value = m->map_id;
                return true;
            }
        }
        return false;
    }

    bool get_text_value(long element, long column, c_static_wchar_string<1024> *value) override
    {
        if (!value) return false;
        if (column != _string_id_title && column != _string_id_name && column != 0x10010)
            return false;

        if (m_level == _level_missions) {
            if (m_mission_count <= 0) {
                ascii_string_to_wchar_string(
                    (m_tab == _tab_solo) ? "No Solo Saves" : "No Co-op Saves",
                    value->m_string, 1024, 0);
                return true;
            }
            if (element < 0 || element >= m_mission_count) return false;
            char map_name[64];
            lookup_map_name_ascii(m_missions[element].map_id, map_name, sizeof(map_name));
            ascii_string_to_wchar_string(map_name, value->m_string, 1024, 0);
            return true;
        }

        // Step 2: Saves for selected mission — date & time on the LEFT rows!
        if (m_save_count <= 0) {
            ascii_string_to_wchar_string("No Saves", value->m_string, 1024, 0);
            return true;
        }
        if (element < 0 || element >= m_save_count) return false;

        if (element == m_confirm_delete_index) {
            ascii_with_glyphs_to_wchar("\x02 AGAIN TO DELETE", value->m_string, 1024);
            return true;
        }

        const port_campaign_save_meta &m = m_saves[element];
        char when[32], line[64];
        port_campaign_saves_format_time_short(&m, m_show_seconds[element] ? 1 : 0, when, sizeof(when));
        if (save_is_auto(m))
            csnzprintf(line, sizeof(line), m_show_seconds[element] ? "%s AUTO" : "%s  AUTO", when);
        else
            csnzprintf(line, sizeof(line), "%s", when);
        ascii_string_to_wchar_string(line, value->m_string, 1024, 0);
        return true;
    }

    const s_mission_group *mission_at(long element) const
    {
        return (m_level == _level_missions && element >= 0 && element < m_mission_count)
            ? &m_missions[element] : nullptr;
    }

    const port_campaign_save_meta *save_at(long element) const
    {
        return (m_level == _level_saves && element >= 0 && element < m_save_count)
            ? &m_saves[element] : nullptr;
    }

    const port_campaign_save_meta *preview_meta_at(long element) const
    {
        if (m_level == _level_missions) {
            const s_mission_group *g = mission_at(element);
            return g ? &g->latest : nullptr;
        }
        return save_at(element);
    }

    int save_match_at(long element) const
    {
        return (m_level == _level_saves && element >= 0 && element < m_save_count)
            ? m_save_matches[element] : PORT_SAVE_MATCH_DIFF_COUNT;
    }

    int m_level;
    int m_tab;
    bool m_tab_initialized;
    int m_selected_map_id;
    s_mission_group m_missions[k_max_missions];
    int m_mission_count;
    int m_default_mission_index;
    int m_other_tab_count;
    port_campaign_save_meta m_saves[PORT_CAMPAIGN_SAVE_MAX_LIST];
    int m_save_matches[PORT_CAMPAIGN_SAVE_MAX_LIST];
    bool m_show_seconds[PORT_CAMPAIGN_SAVE_MAX_LIST];
    int m_save_count;
    long m_confirm_delete_index;
    unsigned int m_generation;
    int m_party_count;
    bool m_has_remote;
    unsigned long long m_party_xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    unsigned char m_party_guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    char m_party_names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX];
};

class c_campaign_saved_games_screen : public c_gui_screen_widget
{
public:
    explicit c_campaign_saved_games_screen(long name)
        : c_gui_screen_widget(name), m_data(nullptr), m_list(nullptr),
          m_from_pause(g_opened_from_pause), m_confirm_mismatch_index(-1), m_last_focused(-1),
          m_visible_rows(10), m_last_update_ms(0), m_drill_guard_until_ms(0)
    {
        m_notice[0] = '\0';
        g_opened_from_pause = false;
    }

    void reload_assets() override
    {
        m_core_definition.name = _string_id_campaign_select_level;
        c_gui_screen_widget::reload_assets();
        m_name = PORT_SAVED_GAMES_SCREEN_ID;
    }

    c_gui_bitmap_widget *create_bitmap_widget(const s_runtime_bitmap_widget_definition *definition) override
    {
        if (definition->name == _campaign_select_level_string_level_image) {
            void *memory = user_interface_malloc_tracked(sizeof(c_gui_custom_bitmap_widget), 0, 0);
            return memory ? new (memory) c_gui_custom_bitmap_widget() : nullptr;
        }
        void *memory = user_interface_malloc_tracked(sizeof(c_gui_bitmap_widget), 0, 0);
        return memory ? new (memory) c_gui_bitmap_widget() : nullptr;
    }

    void initialize_datasource() override
    {
        c_gui_screen_widget::initialize_datasource();
        port_saved_games_import_existing_once();

        void *storage = user_interface_malloc_tracked(sizeof(c_saved_games_datasource), nullptr, 0);
        if (!storage) return;
        m_data = new (storage) c_saved_games_datasource();
        m_data->initialize(_campaign_select_level_string_level);
        m_data->refresh();
        add_datasource(m_data);

        m_list = (c_gui_list_widget *)get_child_widget(_gui_list_widget, _campaign_select_level_string_level);
        if (m_list)
            m_list->m_datasource_name = _campaign_select_level_string_level;

        // Hide the unused insertion-point list, level-locked padlock overlay on top of the map banner,
        // medal icons, and SOLO/CO-OP boxes at the bottom of the right card.
        if (c_gui_widget *ins = get_child_widget(_gui_list_widget, _campaign_select_level_string_insertion_point))
            ins->set_visible(false);
        if (c_gui_widget *locked = get_child_widget(_gui_bitmap_widget, _campaign_select_level_string_level_locked))
            locked->set_visible(false);
        if (c_gui_widget *locked_txt = get_child_widget(_gui_text_widget, _campaign_select_level_string_level_locked))
            locked_txt->set_visible(false);

        c_gui_widget *desc_w = get_child_widget(_gui_text_widget, _string_id_description);
        c_gui_widget *map_w  = get_child_widget(_gui_bitmap_widget, _campaign_select_level_string_level_image);
        float card_x0 = 560.0f, desc_y0 = 260.0f, max_card_y1 = 560.0f;
        float footer_y0 = 632.0f;
        if (map_w && map_w->get_core_definition())
            card_x0 = map_w->get_core_definition()->authored_bounds.x0 - 20.0f;
        if (desc_w && desc_w->get_core_definition()) {
            desc_y0 = desc_w->get_core_definition()->authored_bounds.y0;
            max_card_y1 = desc_w->get_core_definition()->authored_bounds.y1;
        }

        // Walk screen widgets to:
        // 1) hide stock medal / solo-coop card sub-widgets and expand description bounds,
        // 2) find the top edge of the footer button-key bar so list rows never overlap it.
        struct s_layout_walk {
            c_gui_widget *desc_w;
            c_gui_widget *map_w;
            c_gui_widget *list_w;
            float card_x0;
            float desc_y0;
            float *max_card_y1;
            float *footer_y0;
            void run(c_gui_widget *parent, bool in_button_key) const {
                for (c_gui_widget *w = parent->get_children(); w; w = w->get_next()) {
                    if (w == desc_w || w == map_w || w == list_w) continue;
                    if (w->get_name() == _string_id_title) continue;
                    const bool is_bk = in_button_key || (w->get_type() == _gui_button_key_widget);
                    if (is_bk) {
                        if (s_runtime_core_widget_definition *c = w->get_core_definition()) {
                            if (c->authored_bounds.y0 >= 560.0f && c->authored_bounds.y0 < *footer_y0)
                                *footer_y0 = c->authored_bounds.y0;
                        }
                        run(w, true);
                        continue;
                    }
                    if (w->get_type() == _gui_group_widget) {
                        run(w, false);
                        continue;
                    }
                    if (s_runtime_core_widget_definition *c = w->get_core_definition()) {
                        const float x0 = c->authored_bounds.x0;
                        const float y0 = c->authored_bounds.y0;
                        const float y1 = c->authored_bounds.y1;
                        const float h  = y1 - y0;
                        if (x0 >= card_x0 && y0 >= desc_y0 - 4.0f && y1 <= 635.0f && h < 220.0f) {
                            w->set_visible(false);
                            if (y1 > *max_card_y1) *max_card_y1 = y1;
                        }
                    }
                }
            }
        } walker = { desc_w, map_w, (c_gui_widget *)m_list, card_x0, desc_y0, &max_card_y1, &footer_y0 };
        walker.run(this, false);

        // Trim list row widgets: cap at 10 visible rows (fits all 10 Halo 3 missions cleanly)
        // and remove any row whose bottom edge is within 8 px of the footer bar.
        if (m_list) {
            const int k_max_visible_rows = 10;
            const float safe_bottom = footer_y0 - 8.0f;
            int kept = 0;
            float last_kept_y1 = 0.0f;
            c_gui_widget *child = m_list->get_children();
            while (child) {
                c_gui_widget *next = child->get_next();
                if (child->get_type() == _gui_list_item_widget) {
                    float y1 = 0.0f;
                    if (s_runtime_core_widget_definition *c = child->get_core_definition())
                        y1 = c->authored_bounds.y1;
                    bool keep = (kept == 0) || (kept < k_max_visible_rows && (y1 <= 0.0f || y1 <= safe_bottom));
                    if (keep) {
                        ++kept;
                        if (y1 > last_kept_y1) last_kept_y1 = y1;
                    } else {
                        gui_widget_remove_child(m_list, child);
                        child->dispose();
                        child->~c_gui_widget();
                        user_interface_free(child);
                    }
                }
                child = next;
            }
            if (kept > 0)
                m_visible_rows = kept;
            // Reposition the bottom scroll arrow right below the last kept row so it stays above the footer.
            if (m_list->m_more_items_following_indicator && last_kept_y1 > 0.0f) {
                if (s_runtime_core_widget_definition *ic = m_list->m_more_items_following_indicator->get_core_definition()) {
                    const float ih = ic->authored_bounds.y1 - ic->authored_bounds.y0;
                    if (ic->authored_bounds.y0 > last_kept_y1 + 2.0f) {
                        ic->authored_bounds.y0 = last_kept_y1 + 2.0f;
                        ic->authored_bounds.y1 = ic->authored_bounds.y0 + ih;
                        ic->current_bounds = ic->authored_bounds;
                        scale_and_position_rectangle_for_display_resolution(
                            _gui_bitmap_widget, &ic->current_bounds, (e_widget_anchoring)ic->unknown);
                    }
                }
            }
        }

        // Expand description text widget cleanly down into the freed SOLO/CO-OP space.
        if (desc_w && desc_w->get_core_definition() && max_card_y1 > desc_w->get_core_definition()->authored_bounds.y1) {
            s_runtime_core_widget_definition *dc = desc_w->get_core_definition();
            dc->authored_bounds.y1 = max_card_y1;
            dc->current_bounds = dc->authored_bounds;
            scale_and_position_rectangle_for_display_resolution(
                _gui_text_widget, &dc->current_bounds, (e_widget_anchoring)dc->unknown);
        }

        if (auto *title = (c_gui_text_widget *)get_child_widget(_gui_text_widget, _string_id_title)) {
            title->definition.string_list = k_saved_games_title_id;
            title->definition.core.flags |= 0x40;
        }
    }

    void post_initialize() override
    {
        c_gui_screen_widget::post_initialize();
        if (m_list && m_data) {
            m_list->m_scroll_position = 0;
            transfer_focus_to_list(m_list, m_data->m_default_mission_index, false, false);
        }
    }

    bool get_string_by_string_id(long id, c_static_wchar_string<1024> *out) override
    {
        if (!out) return false;
        if (id == k_saved_games_title_id) {
            char buf[96];
            format_title(buf, sizeof(buf));
            ascii_string_to_wchar_string(buf, out->m_string, 1024, 0);
            return true;
        }
        if (m_data && id == k_saved_games_empty_id) {
            return m_data->get_text_value(0, _string_id_name, out);
        }
        if (m_data && id >= 0x72110000L && id < 0x72110000L + PORT_CAMPAIGN_SAVE_MAX_LIST) {
            return m_data->get_text_value(id - 0x72110000L, _string_id_name, out);
        }
        return c_gui_screen_widget::get_string_by_string_id(id, out);
    }

    void update(unsigned long milliseconds) override
    {
        m_last_update_ms = milliseconds;
        c_gui_screen_widget::update(milliseconds);
        if (!m_data || !m_list) return;

        if (m_data->m_generation != port_campaign_saves_generation())
            m_data->refresh();

        long focused = m_list->get_focused_element_handle();
        if (focused != m_last_focused) {
            m_last_focused = focused;
            m_data->m_confirm_delete_index = -1;
            m_confirm_mismatch_index = -1;
            m_notice[0] = '\0';
        }

        const port_campaign_save_meta *m = m_data->preview_meta_at(focused);

        // Update 4K HD Map Banner preview!
        if (auto *map = (c_gui_custom_bitmap_widget *)get_child_widget(_gui_bitmap_widget, _campaign_select_level_string_level_image)) {
            if (m) {
                map->set_visible(true);
                map->set_map_image(_custom_map_image_type_small, (e_map_id)m->map_id, true);
            } else {
                map->set_visible(false);
            }
        }

        // Update screen title.
        if (auto *title = (c_gui_text_widget *)get_child_widget(_gui_text_widget, _string_id_title)) {
            char tbuf[96];
            format_title(tbuf, sizeof(tbuf));
            wchar_t wt[96];
            ascii_string_to_wchar_string(tbuf, wt, 96, 0);
            title->set_text(wt);
        }

        // Update right-side preview card (uses |n newlines and native Xbox button glyphs).
        if (auto *desc = (c_gui_text_widget *)get_child_widget(_gui_text_widget, _string_id_description)) {
            char body[768];
            format_details(focused, body, sizeof(body));
            wchar_t wbody[768];
            ascii_with_glyphs_to_wchar(body, wbody, 768);
            desc->set_text(wbody);
        }
    }

    bool handle_list_item_chosen(
        const c_controller_input_message *message, long list_name,
        c_gui_list_item_widget *item, c_gui_data *) override
    {
        if (!m_data || !item || list_name != _campaign_select_level_string_level)
            return false;
        long idx = item->get_element_handle();

        // Step 1: Drill into the selected mission's saves!
        if (m_data->m_level == c_saved_games_datasource::_level_missions) {
            const c_saved_games_datasource::s_mission_group *grp = m_data->mission_at(idx);
            if (!grp) return true;
            m_data->m_level = c_saved_games_datasource::_level_saves;
            m_data->m_selected_map_id = grp->map_id;
            m_data->m_confirm_delete_index = -1;
            m_confirm_mismatch_index = -1;
            m_notice[0] = '\0';
            m_data->refresh();
            m_list->m_scroll_position = 0;
            m_last_focused = 0;
            m_drill_guard_until_ms = m_last_update_ms + 300u;
            transfer_focus_to_list(m_list, 0, false, false);
            return true;
        }

        // Ignore accidental double-click immediately after drilling into Step 2.
        if (m_drill_guard_until_ms != 0 && (long)(m_last_update_ms - m_drill_guard_until_ms) < 0)
            return true;
        m_drill_guard_until_ms = 0;

        // Step 2: Select / load the chosen save!
        const port_campaign_save_meta *m = m_data->save_at(idx);
        if (!m) return true;
        m_data->m_confirm_delete_index = -1;

        if (m_data->m_has_remote) {
            csnzprintf(m_notice, sizeof(m_notice), "Local-only while remote players are in squad.");
            return true;
        }
        const long max_coop = saved_game_files_get_max_coop_players();
        if (m->player_count > max_coop) {
            csnzprintf(m_notice, sizeof(m_notice), "Enable 4-Player Co-op in Gameplay Settings for %dP saves.", m->player_count);
            return true;
        }

        int match = m_data->save_match_at(idx);
        if (match == PORT_SAVE_MATCH_DIFF_COUNT) {
            if (m_from_pause) {
                csnzprintf(m_notice, sizeof(m_notice), "Needs %d %s to load. Quit to lobby to change party.",
                    m->player_count, m->player_count == 1 ? "player" : "players");
                return true;
            }
            if (m_confirm_mismatch_index != idx) {
                m_confirm_mismatch_index = idx;
                csnzprintf(m_notice, sizeof(m_notice),
                    "Needs %d %s to resume. Press \x05 again to start from rally point with current party.",
                    m->player_count, m->player_count == 1 ? "player" : "players");
                return true;
            }
            // Confirmed: start from mission insertion point with current party without deleting the save.
            m_confirm_mismatch_index = -1;
            m_notice[0] = '\0';
            apply_save_options_to_session(*m, false);
            transition_out_with_transition_type(0, _screen_transition_normal);
            return true;
        }

        // Player count matches!
        if (m_from_pause) {
            port_campaign_saves_request_midgame_load(m->id);
            g_window_manager.m_fade_in = 1;
            g_window_manager.m_fade_held = 1;
            transition_out_with_transition_type(0, _screen_transition_normal);
            if (c_gui_screen_widget *sm = g_window_manager.get_screen_by_name(_console_window, _start_menu_string_start_menu))
                sm->transition_out_with_transition_type(0, _screen_transition_normal);
            return true;
        }

        apply_save_options_to_session(*m, true);
        (void)message;
        transition_out_with_transition_type(0, _screen_transition_normal);
        return true;
    }

    bool handle_controller_input_message(const c_controller_input_message *message) override
    {
        if (!message || !m_data || !m_list)
            return c_gui_screen_widget::handle_controller_input_message(message);

        // Step 1: LB / RB (and Left / Right) switch SOLO <-> CO-OP.
        if (m_data->m_level == c_saved_games_datasource::_level_missions) {
            bool switch_tab = (message->m_event_type == _event_type_tab_left ||
                               message->m_event_type == _event_type_tab_right) ||
                              (message->m_event_type == _event_type_button_press &&
                               ((int)message->m_component == 4 || (int)message->m_component == 5));
            if (switch_tab) {
                m_data->m_tab = (m_data->m_tab == c_saved_games_datasource::_tab_solo)
                    ? c_saved_games_datasource::_tab_coop
                    : c_saved_games_datasource::_tab_solo;
                m_data->m_confirm_delete_index = -1;
                m_confirm_mismatch_index = -1;
                m_notice[0] = '\0';
                m_data->refresh();
                m_list->m_scroll_position = 0;
                transfer_focus_to_list(m_list, m_data->m_default_mission_index, false, false);
                return true;
            }
        }

        if (message->m_event_type == _event_type_button_press) {
            // B in Step 2: return cleanly to Step 1 with cursor back on this mission.
            if (message->m_component == _controller_component_button_b &&
                m_data->m_level == c_saved_games_datasource::_level_saves)
            {
                m_data->m_level = c_saved_games_datasource::_level_missions;
                m_data->m_confirm_delete_index = -1;
                m_confirm_mismatch_index = -1;
                m_notice[0] = '\0';
                m_data->refresh();
                int restore_idx = m_data->find_mission_index(m_data->m_selected_map_id);
                m_list->m_scroll_position = 0;
                transfer_focus_to_list(m_list, restore_idx, false, false);
                return true;
            }

            // Y in Step 2: inline two-press delete confirmation on the row label itself.
            if (message->m_component == _controller_component_button_y &&
                m_data->m_level == c_saved_games_datasource::_level_saves)
            {
                long focused = m_list->get_focused_element_handle();
                const port_campaign_save_meta *m = m_data->save_at(focused);
                if (!m) return true;

                if (m_data->m_confirm_delete_index != focused) {
                    m_data->m_confirm_delete_index = focused;
                    return true;
                }

                char del_id[PORT_CAMPAIGN_SAVE_ID_MAX];
                strncpy(del_id, m->id, sizeof(del_id) - 1);
                del_id[sizeof(del_id) - 1] = '\0';
                m_data->m_confirm_delete_index = -1;
                m_confirm_mismatch_index = -1;
                m_notice[0] = '\0';
                port_campaign_saves_delete(del_id);
                ++g_saved_game_personal_storage_generation;
                m_data->refresh();

                if (m_data->m_save_count <= 0) {
                    // Mission now empty: return to Step 1 on newest remaining mission.
                    m_data->m_level = c_saved_games_datasource::_level_missions;
                    m_data->refresh();
                    m_list->m_scroll_position = 0;
                    transfer_focus_to_list(m_list, m_data->m_default_mission_index, false, false);
                } else {
                    long next_idx = focused >= m_data->m_save_count ? (m_data->m_save_count - 1) : focused;
                    long max_scroll = m_data->m_save_count - m_visible_rows;
                    if (max_scroll < 0) max_scroll = 0;
                    if (m_list->m_scroll_position > max_scroll)
                        m_list->m_scroll_position = max_scroll;
                    if (m_list->m_scroll_position > next_idx)
                        m_list->m_scroll_position = next_idx;
                    m_last_focused = next_idx;
                    transfer_focus_to_list(m_list, next_idx, false, false);
                }
                return true;
            }
        }

        return c_gui_screen_widget::handle_controller_input_message(message);
    }

private:
    void format_title(char *out, unsigned int cap) const
    {
        const char *tab = (!m_data || m_data->m_tab == c_saved_games_datasource::_tab_solo) ? "SOLO" : "CO-OP";
        if (m_data && m_data->m_level == c_saved_games_datasource::_level_saves) {
            char map_name[64];
            lookup_map_name_ascii(m_data->m_selected_map_id, map_name, sizeof(map_name));
            csnzprintf(out, cap, "%s  -  %s", map_name, tab);
        } else {
            csnzprintf(out, cap, "SAVED GAMES  -  %s", tab);
        }
    }

    void format_details(long focused, char *out, unsigned int cap) const
    {
        if (!m_data) {
            out[0] = '\0';
            return;
        }

        // Step 1: Mission summary card.
        if (m_data->m_level == c_saved_games_datasource::_level_missions) {
            const c_saved_games_datasource::s_mission_group *grp = m_data->mission_at(focused);
            if (!grp) {
                if (m_data->m_other_tab_count > 0) {
                    csnzprintf(out, cap,
                        "No %s saves yet.|n|n\x03 \x04  Switch to %s",
                        (m_data->m_tab == c_saved_games_datasource::_tab_solo) ? "solo" : "co-op",
                        (m_data->m_tab == c_saved_games_datasource::_tab_solo) ? "Co-op" : "Solo");
                } else {
                    csnzprintf(out, cap, "Checkpoints and manual saves appear here automatically.");
                }
                return;
            }

            char map_name[64], ins_name[64], when[48];
            lookup_map_name_ascii(grp->map_id, map_name, sizeof(map_name));
            lookup_insertion_name_ascii(grp->map_id, grp->latest.insertion_point, ins_name, sizeof(ins_name));
            port_campaign_saves_format_time(&grp->latest, when, sizeof(when));

            if (m_data->m_other_tab_count > 0) {
                csnzprintf(out, cap,
                    "%s|n"
                    "%d %s - latest %s|n"
                    "%s - %s|n|n"
                    "\x03 \x04  Solo / Co-op",
                    map_name,
                    grp->save_count, grp->save_count == 1 ? "save" : "saves", when,
                    ins_name, port_saved_games_difficulty_label(grp->latest.difficulty));
            } else {
                csnzprintf(out, cap,
                    "%s|n"
                    "%d %s - latest %s|n"
                    "%s - %s",
                    map_name,
                    grp->save_count, grp->save_count == 1 ? "save" : "saves", when,
                    ins_name, port_saved_games_difficulty_label(grp->latest.difficulty));
            }
            return;
        }

        // Step 2: Individual save card (clean OEM layout: no MB size, no "Ready to resume" noise).
        const port_campaign_save_meta *m = m_data->save_at(focused);
        if (!m) {
            out[0] = '\0';
            return;
        }

        char map_name[64], ins_name[64], when[48];
        lookup_map_name_ascii(m->map_id, map_name, sizeof(map_name));
        lookup_insertion_name_ascii(m->map_id, m->insertion_point, ins_name, sizeof(ins_name));
        port_campaign_saves_format_time(m, when, sizeof(when));

        const int skulls = count_bits(m->primary_skulls) + count_bits(m->secondary_skulls);
        const long max_coop = saved_game_files_get_max_coop_players();
        const int match = m_data->save_match_at(focused);

        char party[160];
        party[0] = '\0';
        if (m->player_count > 1 || (m->player_count == 1 && match != PORT_SAVE_MATCH_EXACT && m->names[0][0])) {
            size_t p = 0;
            for (int i = 0; i < m->player_count; ++i) {
                const char *nm = m->names[i][0] ? m->names[i] : (m->guests[i] ? "Guest" : "Player");
                csnzprintf(party + p, (unsigned int)(sizeof(party) - p), "%s%s", i > 0 ? ", " : "", nm);
                p = strlen(party);
                if (p + 1 >= sizeof(party)) break;
            }
        }

        char status[224];
        status[0] = '\0';
        if (m_notice[0]) {
            strncpy(status, m_notice, sizeof(status) - 1);
            status[sizeof(status) - 1] = '\0';
        } else if (m_data->m_has_remote) {
            csnzprintf(status, sizeof(status), "Local-only while remote players are in squad");
        } else if (m->player_count > max_coop) {
            csnzprintf(status, sizeof(status), "Enable 4-Player Co-op in Gameplay Settings");
        } else if (match == PORT_SAVE_MATCH_DIFF_COUNT) {
            csnzprintf(status, sizeof(status), "Needs %d %s to load",
                m->player_count, m->player_count == 1 ? "player" : "players");
        } else if (match == PORT_SAVE_MATCH_SWAPPED) {
            csnzprintf(status, sizeof(status), "Seats swapped (Chief / Arbiter)");
        }

        size_t pos = 0;
        out[0] = '\0';
        csnzprintf(out + pos, (unsigned int)(cap - pos),
            "%s - %s|n"
            "%s|n"
            "%s - %s",
            map_name, port_saved_games_difficulty_label(m->difficulty),
            ins_name,
            when, save_kind_label(*m));
        pos = strlen(out);

        if (party[0] && pos + 4 < cap) {
            csnzprintf(out + pos, (unsigned int)(cap - pos), "|n%s", party);
            pos = strlen(out);
        }
        if (skulls > 0 && pos + 4 < cap) {
            csnzprintf(out + pos, (unsigned int)(cap - pos), "|n%d %s", skulls, skulls == 1 ? "Skull" : "Skulls");
            pos = strlen(out);
        }
        if (status[0] && pos + 6 < cap) {
            csnzprintf(out + pos, (unsigned int)(cap - pos), "|n|n%s", status);
            pos = strlen(out);
        }
        if (pos + 16 < cap) {
            csnzprintf(out + pos, (unsigned int)(cap - pos), "|n|n\x02 Delete");
        }
    }

    c_saved_games_datasource *m_data;
    c_gui_list_widget *m_list;
    bool m_from_pause;
    long m_confirm_mismatch_index;
    long m_last_focused;
    int m_visible_rows;
    unsigned long m_last_update_ms;
    unsigned long m_drill_guard_until_ms;
    char m_notice[224];
};

} // namespace

// ---------------------------------------------------------------------------
// Public C++ bridge exports declared in port_campaign_saves.h
// ---------------------------------------------------------------------------

c_gui_screen_widget *port_allocate_saved_games_screen(long name)
{
    void *storage = user_interface_malloc_tracked(sizeof(c_campaign_saved_games_screen), nullptr, 0);
    return storage ? new (storage) c_campaign_saved_games_screen(name) : nullptr;
}

static void open_saved_games_screen(long controller, long window, long parent_name, long parent_index, bool from_pause)
{
    g_opened_from_pause = from_pause;
    void *mem = user_interface_malloc_tracked(sizeof(c_load_screen_message), nullptr, 0);
    if (!mem) return;
    auto *msg = new (mem) c_load_screen_message(
        PORT_SAVED_GAMES_SCREEN_ID, (e_controller_index)controller, (e_window_index)window, parent_name);
    msg->set_parent_screen_index(parent_index);
    user_interface_messaging_post(msg);
}

void port_saved_games_open_from_lobby(long controller, long window, long parent_screen_name, long parent_screen_index)
{
    open_saved_games_screen(controller, window, parent_screen_name, parent_screen_index, false);
}

void port_saved_games_open_from_pause(long controller, long window, long parent_screen_name, long parent_screen_index)
{
    open_saved_games_screen(controller, window, parent_screen_name, parent_screen_index, true);
}

const char *port_saved_games_difficulty_label(long difficulty)
{
    switch (difficulty) {
    case 0: return "Easy";
    case 1: return "Normal";
    case 2: return "Heroic";
    case 3: return "Legendary";
    default: return "Normal";
    }
}

bool port_saved_games_compress_and_store(
    const void *header, unsigned int header_size,
    const void *state_buf, unsigned int state_size,
    int kind, int pinned, unsigned int game_ticks,
    char *out_id, unsigned int out_id_cap)
{
    if (!header || !state_buf || header_size < sizeof(s_game_state_header_layout) || state_size < k_state_raw_size)
        return false;

    const auto *hdr = (const s_game_state_header_layout *)header;
    // Respect Iron skull: don't build rolling checkpoint history when Iron is enabled (except explicit manual saves).
    if (!pinned && kind == PORT_SAVE_KIND_CHECKPOINT && ((unsigned int)hdr->game_options.primary_skulls & 1u) != 0)
        return false;

    port_campaign_save_meta meta;
    if (!populate_meta_from_header(hdr, header_size, state_size, kind, pinned, game_ticks, &meta))
        return false;

    // Compress the 7.88 MiB mmiof buffer with zlib level 1 (~0.53 MiB in ~9 ms).
    unsigned int out_cap = state_size + (state_size >> 8) + 64u;
    unsigned char *comp = (unsigned char *)malloc(out_cap);
    const void *blob = state_buf;
    unsigned int blob_size = state_size;
    meta.state_compressed = 0;

    if (comp) {
        z_stream strm;
        memset(&strm, 0, sizeof(strm));
        if (z_deflateInit2_(&strm, 1, Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION, (int)sizeof(strm)) == Z_OK) {
            strm.next_in = (Bytef *)state_buf;
            strm.avail_in = state_size;
            strm.next_out = comp;
            strm.avail_out = out_cap;
            int rc = z_deflate(&strm, Z_FINISH);
            unsigned int written = (unsigned int)strm.total_out;
            z_deflateEnd(&strm);
            if (rc == Z_STREAM_END && written > 0 && written < state_size) {
                blob = comp;
                blob_size = written;
                meta.state_compressed = 1;
            }
        }
    }

    int ok = port_campaign_saves_write_entry(&meta, header, header_size, blob, blob_size, out_id, out_id_cap);
    if (comp) free(comp);
    return ok != 0;
}

bool port_saved_games_read_and_inflate(const char *id, void *out_state, unsigned int state_capacity)
{
    if (!id || !id[0] || !out_state || state_capacity < k_state_raw_size)
        return false;

    unsigned int blob_cap = k_state_raw_size + 65536u;
    unsigned char *blob = (unsigned char *)malloc(blob_cap);
    if (!blob) return false;

    int is_compressed = 1;
    unsigned int blob_size = port_campaign_saves_read_state_blob(id, blob, blob_cap, &is_compressed);
    if (blob_size == 0) {
        free(blob);
        return false;
    }

    bool ok = false;
    if (!is_compressed) {
        if (blob_size >= k_state_raw_size) {
            memcpy(out_state, blob, k_state_raw_size);
            ok = true;
        }
    } else {
        z_stream strm;
        memset(&strm, 0, sizeof(strm));
        if (z_inflateInit2_(&strm, MAX_WBITS, ZLIB_VERSION, (int)sizeof(strm)) == Z_OK) {
            strm.next_in = blob;
            strm.avail_in = blob_size;
            strm.next_out = (Bytef *)out_state;
            strm.avail_out = state_capacity;
            int rc = z_inflate(&strm, Z_FINISH);
            unsigned int produced = (unsigned int)strm.total_out;
            z_inflateEnd(&strm);
            ok = (rc == Z_STREAM_END && produced == k_state_raw_size);
        }
    }

    free(blob);
    return ok;
}

void port_saved_games_import_existing_once(void)
{
    if (g_imported_existing)
        return;
    g_imported_existing = true;

    const long max_coop = saved_game_files_get_max_coop_players();
    unsigned char *hdr = (unsigned char *)malloc(0x10000);
    unsigned char *state = (unsigned char *)malloc(k_state_raw_size);
    if (!hdr || !state) {
        if (hdr) free(hdr);
        if (state) free(state);
        return;
    }

    for (long c = 0; c < 4; ++c) {
        if (!saved_game_files_controller_can_persist(c)) continue;
        for (long pc = 1; pc <= max_coop; ++pc) {
            if (saved_game_files_read_native_slot_raw((e_controller_index)c, pc, hdr, 0xf998, state, (long)k_state_raw_size)) {
                port_saved_games_compress_and_store(hdr, 0xf998, state, k_state_raw_size, PORT_SAVE_KIND_IMPORTED, 0, 0u, nullptr, 0);
            }
        }
    }

    free(hdr);
    free(state);
    // Apply per-(party, mission) retention (2 AUTO + 5 YOURS, 60 total) once on startup.
    port_campaign_saves_prune_all();
}

void port_saved_games_format_lobby_summary(wchar_t *out, long cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    port_saved_games_import_existing_once();

    port_campaign_save_meta m;
    bool have = false;
    char pending_id[PORT_CAMPAIGN_SAVE_ID_MAX];
    if (port_campaign_saves_get_pending(pending_id, sizeof(pending_id)))
        have = port_campaign_saves_find(pending_id, &m) != 0;

    if (!have) {
        unsigned long long xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
        unsigned char guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
        char names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX];
        bool has_remote = false;
        int pc = collect_current_party(xuids, guests, names, &has_remote);
        if (!has_remote && pc >= 1)
            have = port_campaign_saves_find_best_for_party(pc, xuids, guests, &m) != 0;
    }

    char buf[192];
    if (have) {
        char map_name[48], when[40];
        lookup_map_name_ascii(m.map_id, map_name, sizeof(map_name));
        port_campaign_saves_format_time(&m, when, sizeof(when));
        csnzprintf(buf, sizeof(buf), "Active Save: %s (%s, %dP, %s)",
            map_name, port_saved_games_difficulty_label(m.difficulty), m.player_count, when);
    } else {
        csnzprintf(buf, sizeof(buf), "Browse solo & co-op saves in Saved Games");
    }
    ascii_string_to_wchar_string(buf, out, cap, 0);
}

bool port_saved_games_try_auto_select_party_save(void)
{
    port_saved_games_import_existing_once();
    unsigned long long xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    unsigned char guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    char names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX];
    bool has_remote = false;
    int pc = collect_current_party(xuids, guests, names, &has_remote);
    if (has_remote || pc < 1) {
        port_campaign_saves_clear_pending();
        return false;
    }
    port_campaign_save_meta best;
    if (port_campaign_saves_find_best_for_party(pc, xuids, guests, &best)) {
        return apply_save_options_to_session(best, true);
    }
    port_campaign_saves_clear_pending();
    return false;
}

void port_saved_games_on_lobby_party_changed(void)
{
    port_campaign_saves_clear_pending();
    port_saved_games_try_auto_select_party_save();
}

void port_saved_games_notify_mission_completed(int map_id)
{
    unsigned long long xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    unsigned char guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    char names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX];
    bool has_remote = false;
    int pc = collect_current_party(xuids, guests, names, &has_remote);
    if (!has_remote && pc >= 1)
        port_campaign_saves_mark_party_completed(map_id, pc, xuids, guests);
}

bool port_saved_games_write_manual_in_game(wchar_t *status_out, long status_cap)
{
    return game_state_write_manual_snapshot_to_library(status_out, status_cap);
}

bool port_saved_games_set_live_difficulty(long difficulty)
{
    return game_state_set_live_campaign_difficulty(difficulty);
}

long port_saved_games_get_live_difficulty(void)
{
    return game_state_get_live_campaign_difficulty();
}
