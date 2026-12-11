// port/sdk/include: compressed Campaign Save Library + native Saved Games UI hooks.
// Works across Linux, macOS, Android, and Windows (pure PORT_MS_ABI C API).
#ifndef PORT_CAMPAIGN_SAVES_H
#define PORT_CAMPAIGN_SAVES_H

#include "../runtime/port_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_CAMPAIGN_SAVE_ID_MAX 64
#define PORT_CAMPAIGN_SAVE_MAX_LIST 96
#define PORT_CAMPAIGN_SAVE_MAX_PLAYERS 4
#define PORT_CAMPAIGN_SAVE_NAME_MAX 24

// Custom native UI screen & synthetic list-row IDs.
#define PORT_SAVED_GAMES_SCREEN_ID     0x72100000L
#define PORT_SAVED_GAMES_LOBBY_ROW_ID  0x72100010L
#define PORT_SAVED_GAMES_LOBBY_DESC_ID 0x72100011L
#define PORT_SAVED_GAMES_PAUSE_DIFF_ID 0x72100020L
#define PORT_SAVED_GAMES_PAUSE_SAVE_ID 0x72100021L
#define PORT_SAVED_GAMES_PAUSE_LOAD_ID 0x72100022L
#define PORT_SAVED_GAMES_PAUSE_DIFF_DESC_ID 0x72100023L
#define PORT_SAVED_GAMES_PAUSE_SAVE_DESC_ID 0x72100024L
#define PORT_SAVED_GAMES_PAUSE_LOAD_DESC_ID 0x72100025L

enum port_campaign_save_kind {
    PORT_SAVE_KIND_CHECKPOINT = 0,
    PORT_SAVE_KIND_LIVE_QUIT  = 1,
    PORT_SAVE_KIND_MANUAL     = 2,
    PORT_SAVE_KIND_IMPORTED   = 3,
};

enum port_campaign_save_match {
    PORT_SAVE_MATCH_DIFF_COUNT = 0, // Different player count (e.g. 2P save viewed while solo)
    PORT_SAVE_MATCH_SAME_COUNT = 1, // Same player count, different partner(s)
    PORT_SAVE_MATCH_SWAPPED    = 2, // Same players in different seat order (Chief/Arbiter swapped)
    PORT_SAVE_MATCH_EXACT      = 3, // Exact ordered party match
};

typedef struct port_campaign_save_meta {
    char id[PORT_CAMPAIGN_SAVE_ID_MAX];
    long long timestamp;            // Unix seconds (_time64)
    unsigned short year;            // Local wall-clock date/time captured at save time
    unsigned short month;           // 1..12
    unsigned short day;             // 1..31
    unsigned short hour;            // 0..23
    unsigned short minute;          // 0..59
    unsigned short second;          // 0..59
    unsigned int game_ticks;        // Simulation tick at save time (0 for legacy/imported)
    int campaign_id;
    int map_id;
    int difficulty;                 // 0=Easy, 1=Normal, 2=Heroic, 3=Legendary
    int insertion_point;
    unsigned int primary_skulls;
    unsigned int secondary_skulls;
    int player_count;               // 1..4
    int kind;                       // enum port_campaign_save_kind
    int pinned;                     // legacy pin flag; treated as YOURS bucket (capped at 5 per party+mission)
    int completed;                  // 1 if mission was subsequently completed
    unsigned int map_checksum;      // header->checksum for build/map compatibility check
    unsigned long long header_hash; // 64-bit FNV-1a of game_state_header for dedup
    unsigned int header_size;       // raw header bytes (sizeof(game_state_header))
    unsigned int state_size;        // raw state bytes (0x7e0000)
    unsigned int compressed_size;   // bytes of state.z on disk
    unsigned int state_compressed;  // 1 if state.z is zlib-compressed, 0 if raw
    unsigned long long xuids[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    unsigned char guests[PORT_CAMPAIGN_SAVE_MAX_PLAYERS];
    char names[PORT_CAMPAIGN_SAVE_MAX_PLAYERS][PORT_CAMPAIGN_SAVE_NAME_MAX];
} port_campaign_save_meta;

// Writes a new entry into <userdata>/campaign_saves/<id>/ atomically (header.bin, state.z, then meta.ini last).
// Deduplicates by (party, map_id, game_ticks) and header_hash, coalesces early start-of-level
// autosaves, protects deepest uncompleted progress, enforces per-(party, map) retention
// (8 AUTO + 10 YOURS) and global cap (90), and checks free disk space.
// Returns 1 on success (writing chosen id to out_id if non-null), 0 on failure.
int PORT_MS_ABI port_campaign_saves_write_entry(
    const port_campaign_save_meta *meta,
    const void *header_data, unsigned int header_size,
    const void *state_blob, unsigned int state_blob_size,
    char *out_id, unsigned int out_id_cap);

// Lists valid saves sorted newest-first. Returns count written (up to max_count).
int PORT_MS_ABI port_campaign_saves_list(port_campaign_save_meta *out, int max_count);

// Finds a single save's metadata by ID. Returns 1 if found.
int PORT_MS_ABI port_campaign_saves_find(const char *id, port_campaign_save_meta *out);

// Reads raw header.bin into out_header. Returns bytes read, or 0 on error.
unsigned int PORT_MS_ABI port_campaign_saves_read_header(const char *id, void *out_header, unsigned int capacity);

// Reads state.z (compressed or raw) into out_blob. Sets *out_compressed (1=zlib, 0=raw).
// Returns bytes read, or 0 on error.
unsigned int PORT_MS_ABI port_campaign_saves_read_state_blob(
    const char *id, void *out_blob, unsigned int capacity, int *out_compressed);

// Toggles pinned flag on an entry (rewrites meta.ini atomically). Returns new pinned value (0/1), or -1 on error.
int PORT_MS_ABI port_campaign_saves_toggle_pin(const char *id);

// Deletes an entry directory cleanly. Returns 1 if deleted.
int PORT_MS_ABI port_campaign_saves_delete(const char *id);

// Marks AUTO saves matching the given ordered party and mission (map_id) as completed=1.
void PORT_MS_ABI port_campaign_saves_mark_party_completed(
    int map_id, int player_count, const unsigned long long *xuids, const unsigned char *guests);

// Computes match level between a save and the current local squad party.
int PORT_MS_ABI port_campaign_saves_match_party(
    const port_campaign_save_meta *meta,
    int squad_count, const unsigned long long *squad_xuids, const unsigned char *squad_guests);

// Finds the newest non-completed save matching the given ordered party (exact match first, then swapped).
// Returns 1 if found.
int PORT_MS_ABI port_campaign_saves_find_best_for_party(
    int squad_count, const unsigned long long *squad_xuids, const unsigned char *squad_guests,
    port_campaign_save_meta *out);

// Enforces per-(party, map) retention (2 AUTO + 5 YOURS) and global cap (60) across existing saves.
void PORT_MS_ABI port_campaign_saves_prune_all(void);

// Formats a friendly local date/time string ("Today 16:43", "Yesterday 20:03", "Dec 5, 20:03").
void PORT_MS_ABI port_campaign_saves_format_time(
    const port_campaign_save_meta *meta, char *out, unsigned int cap);

// Formats a compact local date/time string for left list rows ("Today 17:51", "Yesterday 21:04", "Dec 6  21:04").
// When include_seconds is non-zero, appends ":SS" to disambiguate saves within the same minute.
void PORT_MS_ABI port_campaign_saves_format_time_short(
    const port_campaign_save_meta *meta, int include_seconds, char *out, unsigned int cap);

// Pending library save redirection (so Halo 3 reads directly from the library on launch without copying 8 MB).
void PORT_MS_ABI port_campaign_saves_set_pending(const char *id);
void PORT_MS_ABI port_campaign_saves_clear_pending(void);
int PORT_MS_ABI port_campaign_saves_has_pending(void);
int PORT_MS_ABI port_campaign_saves_get_pending(char *out_id, unsigned int cap);

// Mid-game load handoff: set in Pause Menu -> exit to Campaign Lobby -> lobby auto-launches that save.
void PORT_MS_ABI port_campaign_saves_request_midgame_load(const char *id);
int PORT_MS_ABI port_campaign_saves_take_midgame_load(char *out_id, unsigned int cap);
int PORT_MS_ABI port_campaign_saves_has_midgame_load(void);

// Library generation counter (incremented on every write/pin/delete so UI caches refresh automatically).
unsigned int PORT_MS_ABI port_campaign_saves_generation(void);

// 64-bit FNV-1a helper for header deduplication.
unsigned long long PORT_MS_ABI port_campaign_saves_hash64(const void *data, unsigned int size);

#ifdef __cplusplus
}

// C++ hooks implemented in port/probe/extra/campaign_saved_games_screen.cpp and tu/blamlibxbox/.
class c_gui_screen_widget;
c_gui_screen_widget *port_allocate_saved_games_screen(long name);
inline bool port_saved_games_is_screen(long name) { return name == PORT_SAVED_GAMES_SCREEN_ID; }
bool port_lobby_saved_games_is_focused(void);
void port_lobby_saved_games_set_focused(bool focused);
void port_saved_games_open_from_lobby(long controller, long window, long parent_screen_name, long parent_screen_index);
void port_saved_games_open_from_pause(long controller, long window, long parent_screen_name, long parent_screen_index);
void port_saved_games_format_lobby_summary(wchar_t *out, long cap);
void port_saved_games_on_lobby_party_changed(void);
bool port_saved_games_try_auto_select_party_save(void);
bool port_saved_games_compress_and_store(
    const void *header, unsigned int header_size,
    const void *state_buf, unsigned int state_size,
    int kind, int pinned, unsigned int game_ticks,
    char *out_id, unsigned int out_id_cap);
bool port_saved_games_read_and_inflate(const char *id, void *out_state, unsigned int state_capacity);
void port_saved_games_import_existing_once(void);
bool port_saved_games_write_manual_in_game(wchar_t *status_out, long status_cap);
bool port_saved_games_set_live_difficulty(long difficulty);
long port_saved_games_get_live_difficulty(void);
const char *port_saved_games_difficulty_label(long difficulty);
void port_saved_games_notify_mission_completed(int map_id);
#endif

#endif // PORT_CAMPAIGN_SAVES_H
