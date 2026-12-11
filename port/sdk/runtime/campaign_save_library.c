// port/sdk/runtime (all hosts): compressed Campaign Save Library on disk.
//
// Layout under <userdata>/campaign_saves/<slot_id>/:
//   header.bin  - raw game_state_header (~64 KB)
//   state.z     - zlib-compressed (or raw fallback) 0x7e0000 mmiof snapshot (~0.5 MB)
//   meta.ini    - key=value metadata written atomically LAST as the commit marker
//
// Zero libc headers (matches port_config.c / start_menu_settings.c): uses storage_host.h
// and kernel/time exports so Linux, macOS, Android, and Windows builds work identically.

#include "../include/port_campaign_saves.h"
#include "port_cpu.h"
#include "../kernel/storage.h"
#include "../kernel/storage_host.h"

extern long long PORT_MS_ABI _time64(long long *result);
extern void PORT_MS_ABI GetLocalTime(unsigned short *system_time);

#define SAVE_LIB_DIR_NAME "campaign_saves"
#define SAVE_LIB_META_MAX 4096u
#define SAVE_LIB_MAX_AUTO_PER_PARTY_MAP 8
#define SAVE_LIB_MAX_YOURS_PER_PARTY_MAP 10
#define SAVE_LIB_MAX_TOTAL_SAVES 90
#define SAVE_LIB_EARLY_MISSION_TICKS 300u
#define SAVE_LIB_DEEP_PROGRESS_TICKS 600u
#define SAVE_LIB_SCAN_MAX 256
#define SAVE_LIB_MIN_FREE_BYTES (32ull * 1024ull * 1024ull)
#define SAVE_LIB_ERROR_SUCCESS 0ul

static volatile char g_lib_lock;
static volatile unsigned int g_lib_generation = 1;
static unsigned int g_lib_seq = 0;

static char g_pending_id[PORT_CAMPAIGN_SAVE_ID_MAX];
static char g_midgame_load_id[PORT_CAMPAIGN_SAVE_ID_MAX];
// Protected by lib_lock(): avoids large stack allocations on async I/O worker threads.
static port_campaign_save_meta g_scan_buf[SAVE_LIB_SCAN_MAX];

static void lib_lock(void)
{
    while (__atomic_test_and_set(&g_lib_lock, __ATOMIC_ACQUIRE))
        port_cpu_relax();
}

static void lib_unlock(void)
{
    __atomic_clear(&g_lib_lock, __ATOMIC_RELEASE);
}

static unsigned int str_len(const char *s)
{
    unsigned int n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static void str_copy(char *dst, unsigned int cap, const char *src)
{
    if (!dst || cap == 0) return;
    unsigned int i = 0;
    if (src) {
        while (i + 1 < cap && src[i]) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

static int valid_save_id(const char *id)
{
    if (!id || !id[0]) return 0;
    unsigned int n = 0;
    for (; id[n]; ++n) {
        char c = id[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return 0;
        if (n + 1 >= PORT_CAMPAIGN_SAVE_ID_MAX) return 0;
    }
    return n > 0;
}

static int join_path2(char *out, unsigned int cap, const char *a, const char *b)
{
    unsigned int la = str_len(a), lb = str_len(b);
    if (la == 0 || lb == 0) return 0;
    int need_sep = (a[la - 1] != '/' && a[la - 1] != '\\');
    if (la + (unsigned int)need_sep + lb + 1 > cap) return 0;
    for (unsigned int i = 0; i < la; ++i) out[i] = a[i];
    unsigned int pos = la;
    if (need_sep) out[pos++] = PORT_HOST_SEPARATOR;
    for (unsigned int i = 0; i < lb; ++i) out[pos++] = b[i];
    out[pos] = '\0';
    return 1;
}

static int get_library_root(char root[PORT_STORAGE_PATH])
{
    // Derive <userdata>/campaign_saves from port_storage_data_file so HALO3_DATA overrides work too.
    char probe[PORT_STORAGE_PATH];
    if (!port_storage_data_file(SAVE_LIB_DIR_NAME "/.keep", probe))
        return 0;
    // Strip trailing "/.keep" or "\.keep"
    unsigned int len = str_len(probe);
    if (len < 6) return 0;
    probe[len - 6] = '\0';
    str_copy(root, PORT_STORAGE_PATH, probe);
    return 1;
}

static int get_entry_dir(const char *id, char dir[PORT_STORAGE_PATH])
{
    if (!valid_save_id(id)) return 0;
    char root[PORT_STORAGE_PATH];
    if (!get_library_root(root)) return 0;
    return join_path2(dir, PORT_STORAGE_PATH, root, id);
}

static unsigned int append_str(char *buf, unsigned int cap, unsigned int pos, const char *s)
{
    if (!s) return pos;
    while (*s && pos + 1 < cap)
        buf[pos++] = *s++;
    buf[pos] = '\0';
    return pos;
}

static unsigned int append_char(char *buf, unsigned int cap, unsigned int pos, char c)
{
    if (pos + 1 < cap) {
        buf[pos++] = c;
        buf[pos] = '\0';
    }
    return pos;
}

static unsigned int append_u64(char *buf, unsigned int cap, unsigned int pos, unsigned long long v)
{
    char tmp[24];
    unsigned int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10ull));
        v /= 10ull;
    } while (v != 0 && n < sizeof(tmp));
    while (n > 0)
        pos = append_char(buf, cap, pos, tmp[--n]);
    return pos;
}

static unsigned int append_i64(char *buf, unsigned int cap, unsigned int pos, long long v)
{
    if (v < 0) {
        pos = append_char(buf, cap, pos, '-');
        return append_u64(buf, cap, pos, (unsigned long long)(-(v + 1)) + 1ull);
    }
    return append_u64(buf, cap, pos, (unsigned long long)v);
}

static unsigned int append_hex64(char *buf, unsigned int cap, unsigned int pos, unsigned long long v)
{
    static const char k_hex[] = "0123456789abcdef";
    for (int shift = 60; shift >= 0; shift -= 4)
        pos = append_char(buf, cap, pos, k_hex[(v >> shift) & 0xfu]);
    return pos;
}

static unsigned int append_2d(char *buf, unsigned int cap, unsigned int pos, unsigned int v)
{
    pos = append_char(buf, cap, pos, (char)('0' + ((v / 10u) % 10u)));
    pos = append_char(buf, cap, pos, (char)('0' + (v % 10u)));
    return pos;
}

static unsigned int append_kv_i64(char *buf, unsigned int cap, unsigned int pos, const char *k, long long v)
{
    pos = append_str(buf, cap, pos, k);
    pos = append_char(buf, cap, pos, '=');
    pos = append_i64(buf, cap, pos, v);
    return append_char(buf, cap, pos, '\n');
}

static unsigned int append_kv_u64(char *buf, unsigned int cap, unsigned int pos, const char *k, unsigned long long v)
{
    pos = append_str(buf, cap, pos, k);
    pos = append_char(buf, cap, pos, '=');
    pos = append_u64(buf, cap, pos, v);
    return append_char(buf, cap, pos, '\n');
}

static unsigned int append_kv_hex64(char *buf, unsigned int cap, unsigned int pos, const char *k, unsigned long long v)
{
    pos = append_str(buf, cap, pos, k);
    pos = append_char(buf, cap, pos, '=');
    pos = append_hex64(buf, cap, pos, v);
    return append_char(buf, cap, pos, '\n');
}

static unsigned int append_kv_str(char *buf, unsigned int cap, unsigned int pos, const char *k, const char *v)
{
    pos = append_str(buf, cap, pos, k);
    pos = append_char(buf, cap, pos, '=');
    if (v) {
        while (*v && pos + 1 < cap) {
            char c = *v++;
            if (c == '\r' || c == '\n') c = ' ';
            buf[pos++] = c;
        }
    }
    return append_char(buf, cap, pos, '\n');
}

static long long parse_i64(const char *s)
{
    if (!s || !*s) return 0;
    int neg = 0;
    if (*s == '-') { neg = 1; ++s; }
    unsigned long long acc = 0;
    while (*s >= '0' && *s <= '9') {
        acc = acc * 10ull + (unsigned long long)(*s - '0');
        ++s;
    }
    return neg ? -(long long)acc : (long long)acc;
}

static unsigned long long parse_u64(const char *s)
{
    if (!s || !*s) return 0;
    unsigned long long acc = 0;
    while (*s >= '0' && *s <= '9') {
        acc = acc * 10ull + (unsigned long long)(*s - '0');
        ++s;
    }
    return acc;
}

static unsigned long long parse_hex64(const char *s)
{
    if (!s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    unsigned long long acc = 0;
    while (*s) {
        char c = *s++;
        unsigned int d;
        if (c >= '0' && c <= '9') d = (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned int)(c - 'A' + 10);
        else break;
        acc = (acc << 4) | d;
    }
    return acc;
}

unsigned long long PORT_MS_ABI port_campaign_saves_hash64(const void *data, unsigned int size)
{
    const unsigned char *p = (const unsigned char *)data;
    unsigned long long h = 14695981039346656037ull;
    for (unsigned int i = 0; i < size; ++i) {
        h ^= (unsigned long long)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static unsigned int serialize_meta(const port_campaign_save_meta *m, char *buf, unsigned int cap)
{
    unsigned int pos = 0;
    if (cap == 0) return 0;
    buf[0] = '\0';
    pos = append_kv_i64(buf, cap, pos, "version", 1);
    pos = append_kv_i64(buf, cap, pos, "timestamp", m->timestamp);
    pos = append_kv_u64(buf, cap, pos, "year", m->year);
    pos = append_kv_u64(buf, cap, pos, "month", m->month);
    pos = append_kv_u64(buf, cap, pos, "day", m->day);
    pos = append_kv_u64(buf, cap, pos, "hour", m->hour);
    pos = append_kv_u64(buf, cap, pos, "minute", m->minute);
    pos = append_kv_u64(buf, cap, pos, "second", m->second);
    pos = append_kv_u64(buf, cap, pos, "game_ticks", m->game_ticks);
    pos = append_kv_i64(buf, cap, pos, "campaign_id", m->campaign_id);
    pos = append_kv_i64(buf, cap, pos, "map_id", m->map_id);
    pos = append_kv_i64(buf, cap, pos, "difficulty", m->difficulty);
    pos = append_kv_i64(buf, cap, pos, "insertion_point", m->insertion_point);
    pos = append_kv_u64(buf, cap, pos, "primary_skulls", m->primary_skulls);
    pos = append_kv_u64(buf, cap, pos, "secondary_skulls", m->secondary_skulls);
    pos = append_kv_i64(buf, cap, pos, "player_count", m->player_count);
    pos = append_kv_i64(buf, cap, pos, "kind", m->kind);
    pos = append_kv_i64(buf, cap, pos, "pinned", m->pinned);
    pos = append_kv_i64(buf, cap, pos, "completed", m->completed);
    pos = append_kv_u64(buf, cap, pos, "map_checksum", m->map_checksum);
    pos = append_kv_hex64(buf, cap, pos, "header_hash", m->header_hash);
    pos = append_kv_u64(buf, cap, pos, "header_size", m->header_size);
    pos = append_kv_u64(buf, cap, pos, "state_size", m->state_size);
    pos = append_kv_u64(buf, cap, pos, "compressed_size", m->compressed_size);
    pos = append_kv_u64(buf, cap, pos, "state_compressed", m->state_compressed);
    for (int i = 0; i < PORT_CAMPAIGN_SAVE_MAX_PLAYERS; ++i) {
        char k[16];
        k[0] = 'x'; k[1] = 'u'; k[2] = 'i'; k[3] = 'd'; k[4] = (char)('0' + i); k[5] = '\0';
        pos = append_kv_hex64(buf, cap, pos, k, m->xuids[i]);
        k[0] = 'g'; k[1] = 'u'; k[2] = 'e'; k[3] = 's'; k[4] = 't'; k[5] = (char)('0' + i); k[6] = '\0';
        pos = append_kv_u64(buf, cap, pos, k, m->guests[i]);
        k[0] = 'n'; k[1] = 'a'; k[2] = 'm'; k[3] = 'e'; k[4] = (char)('0' + i); k[5] = '\0';
        pos = append_kv_str(buf, cap, pos, k, m->names[i]);
    }
    return pos;
}

static int parse_meta_text(const char *id, const char *text, unsigned int size, port_campaign_save_meta *m)
{
    __builtin_memset(m, 0, sizeof(*m));
    str_copy(m->id, sizeof(m->id), id);
    int version = 0;
    unsigned int i = 0;
    while (i < size) {
        char line[160];
        unsigned int n = 0;
        while (i < size && text[i] != '\n' && text[i] != '\r') {
            if (n + 1 < sizeof(line))
                line[n++] = text[i];
            ++i;
        }
        line[n] = '\0';
        while (i < size && (text[i] == '\n' || text[i] == '\r')) ++i;
        if (n == 0) continue;

        char *eq = 0;
        for (unsigned int j = 0; j < n; ++j) {
            if (line[j] == '=') { eq = &line[j]; break; }
        }
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;

        if (str_eq(k, "version")) version = (int)parse_i64(v);
        else if (str_eq(k, "timestamp")) m->timestamp = parse_i64(v);
        else if (str_eq(k, "year")) m->year = (unsigned short)parse_u64(v);
        else if (str_eq(k, "month")) m->month = (unsigned short)parse_u64(v);
        else if (str_eq(k, "day")) m->day = (unsigned short)parse_u64(v);
        else if (str_eq(k, "hour")) m->hour = (unsigned short)parse_u64(v);
        else if (str_eq(k, "minute")) m->minute = (unsigned short)parse_u64(v);
        else if (str_eq(k, "second")) m->second = (unsigned short)parse_u64(v);
        else if (str_eq(k, "game_ticks")) m->game_ticks = (unsigned int)parse_u64(v);
        else if (str_eq(k, "campaign_id")) m->campaign_id = (int)parse_i64(v);
        else if (str_eq(k, "map_id")) m->map_id = (int)parse_i64(v);
        else if (str_eq(k, "difficulty")) m->difficulty = (int)parse_i64(v);
        else if (str_eq(k, "insertion_point")) m->insertion_point = (int)parse_i64(v);
        else if (str_eq(k, "primary_skulls")) m->primary_skulls = (unsigned int)parse_u64(v);
        else if (str_eq(k, "secondary_skulls")) m->secondary_skulls = (unsigned int)parse_u64(v);
        else if (str_eq(k, "player_count")) m->player_count = (int)parse_i64(v);
        else if (str_eq(k, "kind")) m->kind = (int)parse_i64(v);
        else if (str_eq(k, "pinned")) m->pinned = (int)parse_i64(v);
        else if (str_eq(k, "completed")) m->completed = (int)parse_i64(v);
        else if (str_eq(k, "map_checksum")) m->map_checksum = (unsigned int)parse_u64(v);
        else if (str_eq(k, "header_hash")) m->header_hash = parse_hex64(v);
        else if (str_eq(k, "header_size")) m->header_size = (unsigned int)parse_u64(v);
        else if (str_eq(k, "state_size")) m->state_size = (unsigned int)parse_u64(v);
        else if (str_eq(k, "compressed_size")) m->compressed_size = (unsigned int)parse_u64(v);
        else if (str_eq(k, "state_compressed")) m->state_compressed = (unsigned int)parse_u64(v);
        else if (k[0] == 'x' && k[1] == 'u' && k[2] == 'i' && k[3] == 'd' && k[4] >= '0' && k[4] <= '3' && k[5] == '\0')
            m->xuids[k[4] - '0'] = parse_hex64(v);
        else if (k[0] == 'g' && k[1] == 'u' && k[2] == 'e' && k[3] == 's' && k[4] == 't' && k[5] >= '0' && k[5] <= '3' && k[6] == '\0')
            m->guests[k[5] - '0'] = (unsigned char)parse_u64(v);
        else if (k[0] == 'n' && k[1] == 'a' && k[2] == 'm' && k[3] == 'e' && k[4] >= '0' && k[4] <= '3' && k[5] == '\0')
            str_copy(m->names[k[4] - '0'], PORT_CAMPAIGN_SAVE_NAME_MAX, v);
    }
    if (m->second == 0 && m->timestamp > 0)
        m->second = (unsigned short)(m->timestamp % 60ll);
    return version == 1 && m->player_count >= 1 && m->player_count <= PORT_CAMPAIGN_SAVE_MAX_PLAYERS &&
           m->header_size > 0 && m->state_size > 0;
}

static int read_meta_unlocked(const char *id, port_campaign_save_meta *out)
{
    char dir[PORT_STORAGE_PATH];
    char meta_path[PORT_STORAGE_PATH];
    if (!get_entry_dir(id, dir) || !join_path2(meta_path, sizeof(meta_path), dir, "meta.ini"))
        return 0;
    char text[SAVE_LIB_META_MAX];
    unsigned int size = 0;
    if (port_host_read_file(meta_path, text, sizeof(text) - 1, &size) != SAVE_LIB_ERROR_SUCCESS || size == 0)
        return 0;
    text[size] = '\0';
    return parse_meta_text(id, text, size, out);
}

static int write_meta_unlocked(const port_campaign_save_meta *m)
{
    char dir[PORT_STORAGE_PATH];
    char meta_path[PORT_STORAGE_PATH];
    if (!get_entry_dir(m->id, dir) || !join_path2(meta_path, sizeof(meta_path), dir, "meta.ini"))
        return 0;
    char text[SAVE_LIB_META_MAX];
    unsigned int size = serialize_meta(m, text, sizeof(text));
    if (size == 0) return 0;
    return port_host_write_file_atomic(meta_path, text, size) == SAVE_LIB_ERROR_SUCCESS;
}

static int delete_entry_unlocked(const char *id)
{
    char dir[PORT_STORAGE_PATH];
    if (!get_entry_dir(id, dir)) return 0;
    port_host_empty_directory(dir);
    port_host_remove_directory(dir);
    if (str_eq(g_pending_id, id))
        g_pending_id[0] = '\0';
    if (str_eq(g_midgame_load_id, id))
        g_midgame_load_id[0] = '\0';
    return 1;
}

struct list_ctx {
    port_campaign_save_meta *items;
    int count;
    int cap;
};

static int visit_save_dir(void *context, const char *name, int is_directory)
{
    struct list_ctx *ctx = (struct list_ctx *)context;
    if (!is_directory || !valid_save_id(name))
        return 1;
    if (ctx->count >= ctx->cap)
        return 0;
    port_campaign_save_meta m;
    if (read_meta_unlocked(name, &m)) {
        ctx->items[ctx->count++] = m;
    }
    return 1;
}

static int str_cmp(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static int save_is_older(const port_campaign_save_meta *a, const port_campaign_save_meta *b)
{
    if (a->timestamp != b->timestamp)
        return a->timestamp < b->timestamp;
    return str_cmp(a->id, b->id) < 0;
}

static void sort_newest_first(port_campaign_save_meta *items, int count)
{
    for (int i = 1; i < count; ++i) {
        port_campaign_save_meta key = items[i];
        int j = i - 1;
        while (j >= 0 && save_is_older(&items[j], &key)) {
            items[j + 1] = items[j];
            --j;
        }
        items[j + 1] = key;
    }
}

static int scan_all_unlocked(void)
{
    char root[PORT_STORAGE_PATH];
    if (!get_library_root(root) || !port_host_directory_exists(root))
        return 0;
    struct list_ctx ctx;
    ctx.items = g_scan_buf;
    ctx.count = 0;
    ctx.cap = SAVE_LIB_SCAN_MAX;
    port_host_list_directory(root, visit_save_dir, &ctx);
    sort_newest_first(g_scan_buf, ctx.count);
    return ctx.count;
}

static int list_unlocked(port_campaign_save_meta *out, int max_count)
{
    if (!out || max_count <= 0) return 0;
    int total = scan_all_unlocked();
    int n = total < max_count ? total : max_count;
    for (int i = 0; i < n; ++i)
        out[i] = g_scan_buf[i];
    return n;
}

static int same_ordered_party(const port_campaign_save_meta *a, const port_campaign_save_meta *b)
{
    if (a->player_count != b->player_count) return 0;
    for (int i = 0; i < a->player_count; ++i) {
        if (a->guests[i] != b->guests[i]) return 0;
        if (!a->guests[i] && a->xuids[i] != b->xuids[i]) return 0;
    }
    return 1;
}

static int is_yours_save(const port_campaign_save_meta *m)
{
    return m && (m->kind == PORT_SAVE_KIND_MANUAL || m->pinned != 0);
}

static int prune_unlocked(void)
{
    int count = scan_all_unlocked();
    int deleted = 0;
    unsigned char protect_deep[SAVE_LIB_SCAN_MAX];
    for (int i = 0; i < count; ++i)
        protect_deep[i] = 0;

    // Protect the single deepest uncompleted AUTO checkpoint per (party, mission) whenever a
    // newer checkpoint has fewer game_ticks (e.g. after restarting a mission from the start),
    // so mission-start or restart autosaves can never evict deep mid/end-of-level progress.
    for (int i = 0; i < count; ++i) {
        if (!g_scan_buf[i].id[0] || is_yours_save(&g_scan_buf[i]) || g_scan_buf[i].completed)
            continue;
        int seen_earlier = 0;
        for (int j = 0; j < i; ++j) {
            if (!g_scan_buf[j].id[0] || is_yours_save(&g_scan_buf[j]) || g_scan_buf[j].completed)
                continue;
            if (g_scan_buf[j].map_id == g_scan_buf[i].map_id &&
                same_ordered_party(&g_scan_buf[j], &g_scan_buf[i]))
            {
                seen_earlier = 1;
                break;
            }
        }
        if (seen_earlier) continue;

        // i is the newest uncompleted AUTO save in this (party, mission) bucket.
        int deepest_idx = i;
        unsigned int deepest_ticks = g_scan_buf[i].game_ticks;
        for (int j = i + 1; j < count; ++j) {
            if (!g_scan_buf[j].id[0] || is_yours_save(&g_scan_buf[j]) || g_scan_buf[j].completed)
                continue;
            if (g_scan_buf[j].map_id == g_scan_buf[i].map_id &&
                same_ordered_party(&g_scan_buf[j], &g_scan_buf[i]))
            {
                if (g_scan_buf[j].game_ticks > deepest_ticks) {
                    deepest_ticks = g_scan_buf[j].game_ticks;
                    deepest_idx = j;
                }
            }
        }
        if (deepest_idx != i && deepest_ticks >= SAVE_LIB_DEEP_PROGRESS_TICKS)
            protect_deep[deepest_idx] = 1;
    }

    // 1. Per-(party, mission) bucket caps: newest 8 AUTO (reserving 1 slot for any protected
    // deepest uncompleted checkpoint) + newest 10 YOURS.
    for (int i = 0; i < count; ++i) {
        if (!g_scan_buf[i].id[0]) continue;
        if (protect_deep[i]) continue;
        const int yours = is_yours_save(&g_scan_buf[i]);
        int limit = yours ? SAVE_LIB_MAX_YOURS_PER_PARTY_MAP : SAVE_LIB_MAX_AUTO_PER_PARTY_MAP;
        if (!yours) {
            for (int k = 0; k < count; ++k) {
                if (protect_deep[k] &&
                    g_scan_buf[k].map_id == g_scan_buf[i].map_id &&
                    same_ordered_party(&g_scan_buf[k], &g_scan_buf[i]))
                {
                    --limit;
                    break;
                }
            }
        }
        int seen = 1;
        for (int j = 0; j < i; ++j) {
            if (!g_scan_buf[j].id[0] || protect_deep[j]) continue;
            if (is_yours_save(&g_scan_buf[j]) == yours &&
                g_scan_buf[j].map_id == g_scan_buf[i].map_id &&
                same_ordered_party(&g_scan_buf[j], &g_scan_buf[i]))
            {
                ++seen;
            }
        }
        if (seen > limit) {
            delete_entry_unlocked(g_scan_buf[i].id);
            g_scan_buf[i].id[0] = '\0';
            ++deleted;
        }
    }

    // 2. Global cap (90 total, below the 96-entry list buffer):
    // prune oldest non-protected AUTO first, then protected AUTO, then oldest YOURS.
    int remaining = 0;
    for (int i = 0; i < count; ++i)
        if (g_scan_buf[i].id[0]) ++remaining;

    for (int pass = 0; pass < 3 && remaining > SAVE_LIB_MAX_TOTAL_SAVES; ++pass) {
        for (int i = count - 1; i >= 0 && remaining > SAVE_LIB_MAX_TOTAL_SAVES; --i) {
            if (!g_scan_buf[i].id[0]) continue;
            if (pass == 0 && (is_yours_save(&g_scan_buf[i]) || protect_deep[i])) continue;
            if (pass == 1 && is_yours_save(&g_scan_buf[i])) continue;
            delete_entry_unlocked(g_scan_buf[i].id);
            g_scan_buf[i].id[0] = '\0';
            --remaining;
            ++deleted;
        }
    }
    return deleted;
}

int PORT_MS_ABI port_campaign_saves_write_entry(
    const port_campaign_save_meta *meta_in,
    const void *header_data, unsigned int header_size,
    const void *state_blob, unsigned int state_blob_size,
    char *out_id, unsigned int out_id_cap)
{
    if (!meta_in || !header_data || header_size == 0 || !state_blob || state_blob_size == 0)
        return 0;
    if (meta_in->player_count < 1 || meta_in->player_count > PORT_CAMPAIGN_SAVE_MAX_PLAYERS)
        return 0;

    char root[PORT_STORAGE_PATH];
    if (!get_library_root(root))
        return 0;
    if (port_host_make_directories(root) != SAVE_LIB_ERROR_SUCCESS)
        return 0;

    // Free space guard (require at least 32 MB free on target volume).
    unsigned long long total_bytes = 0, avail_bytes = 0;
    if (port_host_disk_space(root, &total_bytes, &avail_bytes) == SAVE_LIB_ERROR_SUCCESS &&
        avail_bytes < SAVE_LIB_MIN_FREE_BYTES)
    {
        return 0;
    }

    port_campaign_save_meta m = *meta_in;
    if (m.timestamp <= 0)
        m.timestamp = _time64(0);
    if (m.year == 0) {
        unsigned short st[8] = { 0 };
        GetLocalTime(st);
        m.year = st[0];
        m.month = st[1];
        m.day = st[3];
        m.hour = st[4];
        m.minute = st[5];
        m.second = st[6];
    }
    if (m.header_hash == 0)
        m.header_hash = port_campaign_saves_hash64(header_data, header_size);
    m.header_size = header_size;
    m.compressed_size = state_blob_size;

    lib_lock();

    // Dedup check:
    // 1) hash_match: full 64 KB header hash (matches true byte-identical copies such as P1+P2 mirror import).
    // 2) tick_match: same session (within 30 min), same party, map, tick, difficulty, skulls, and insertion point
    //    (prevents Pause Menu Save Game + Save & Quit from duplicating the same frozen moment without
    //     dropping saves after a live difficulty change or a replayed mission).
    int existing_count = scan_all_unlocked();
    for (int i = 0; i < existing_count; ++i) {
        long long dt = m.timestamp - g_scan_buf[i].timestamp;
        if (dt < 0) dt = -dt;
        int hash_match = (g_scan_buf[i].header_hash == m.header_hash && g_scan_buf[i].player_count == m.player_count);
        int tick_match = (m.game_ticks != 0 && g_scan_buf[i].game_ticks == m.game_ticks &&
                          g_scan_buf[i].map_id == m.map_id &&
                          g_scan_buf[i].difficulty == m.difficulty &&
                          g_scan_buf[i].insertion_point == m.insertion_point &&
                          g_scan_buf[i].primary_skulls == m.primary_skulls &&
                          g_scan_buf[i].secondary_skulls == m.secondary_skulls &&
                          dt <= 1800ll &&
                          same_ordered_party(&g_scan_buf[i], &m));
        if (hash_match || tick_match) {
            int changed = 0;
            int promoted_to_yours = 0;
            if (m.kind == PORT_SAVE_KIND_MANUAL && g_scan_buf[i].kind != PORT_SAVE_KIND_MANUAL) {
                if (!is_yours_save(&g_scan_buf[i]))
                    promoted_to_yours = 1;
                g_scan_buf[i].kind = PORT_SAVE_KIND_MANUAL;
                g_scan_buf[i].completed = 0;
                changed = 1;
            }
            if (m.kind == PORT_SAVE_KIND_LIVE_QUIT && g_scan_buf[i].kind == PORT_SAVE_KIND_CHECKPOINT) {
                g_scan_buf[i].kind = PORT_SAVE_KIND_LIVE_QUIT;
                changed = 1;
            }
            if (m.game_ticks != 0 && g_scan_buf[i].game_ticks == 0) {
                g_scan_buf[i].game_ticks = m.game_ticks;
                changed = 1;
            }
            char matched_id[PORT_CAMPAIGN_SAVE_ID_MAX];
            str_copy(matched_id, sizeof(matched_id), g_scan_buf[i].id);
            if (changed) {
                write_meta_unlocked(&g_scan_buf[i]);
                if (promoted_to_yours)
                    prune_unlocked();
                __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
            }
            if (out_id && out_id_cap > 0)
                str_copy(out_id, out_id_cap, matched_id);
            lib_unlock();
            return 1;
        }
    }

    // Generate clean monotonic slot ID: YYYYMMDD_HHMMSS_<pc>p_<seq>
    ++g_lib_seq;
    unsigned int p = 0;
    m.id[0] = '\0';
    p = append_u64(m.id, sizeof(m.id), p, m.year ? m.year : 2026u);
    p = append_2d(m.id, sizeof(m.id), p, m.month ? m.month : 1u);
    p = append_2d(m.id, sizeof(m.id), p, m.day ? m.day : 1u);
    p = append_char(m.id, sizeof(m.id), p, '_');
    p = append_2d(m.id, sizeof(m.id), p, m.hour);
    p = append_2d(m.id, sizeof(m.id), p, m.minute);
    p = append_char(m.id, sizeof(m.id), p, '_');
    p = append_2d(m.id, sizeof(m.id), p, m.second ? m.second : (unsigned int)(m.timestamp % 60ll >= 0 ? m.timestamp % 60ll : 0));
    p = append_char(m.id, sizeof(m.id), p, '_');
    p = append_u64(m.id, sizeof(m.id), p, (unsigned long long)m.player_count);
    p = append_str(m.id, sizeof(m.id), p, "p_");
    p = append_u64(m.id, sizeof(m.id), p, (unsigned long long)(g_lib_seq & 0xffffu));

    char dir[PORT_STORAGE_PATH];
    char hdr_path[PORT_STORAGE_PATH];
    char st_path[PORT_STORAGE_PATH];
    if (!get_entry_dir(m.id, dir) ||
        port_host_make_directories(dir) != SAVE_LIB_ERROR_SUCCESS ||
        !join_path2(hdr_path, sizeof(hdr_path), dir, "header.bin") ||
        !join_path2(st_path, sizeof(st_path), dir, "state.z"))
    {
        lib_unlock();
        return 0;
    }

    int ok = (port_host_write_file_atomic(hdr_path, header_data, header_size) == SAVE_LIB_ERROR_SUCCESS) &&
             (port_host_write_file_atomic(st_path, state_blob, state_blob_size) == SAVE_LIB_ERROR_SUCCESS) &&
             write_meta_unlocked(&m);
    if (!ok) {
        delete_entry_unlocked(m.id);
        lib_unlock();
        return 0;
    }

    // Coalesce rapid start-of-level checkpoints (e.g. ticks=1 and ticks=66 within 3 seconds of a
    // mission start/restart) so they never occupy more than a single AUTO slot.
    if (!is_yours_save(&m) && m.kind == PORT_SAVE_KIND_CHECKPOINT &&
        m.game_ticks > 0u && m.game_ticks < SAVE_LIB_EARLY_MISSION_TICKS)
    {
        for (int i = 0; i < existing_count; ++i) {
            if (!is_yours_save(&g_scan_buf[i]) &&
                g_scan_buf[i].kind == PORT_SAVE_KIND_CHECKPOINT &&
                g_scan_buf[i].game_ticks > 0u &&
                g_scan_buf[i].game_ticks < SAVE_LIB_EARLY_MISSION_TICKS &&
                g_scan_buf[i].map_id == m.map_id &&
                g_scan_buf[i].insertion_point == m.insertion_point &&
                g_scan_buf[i].difficulty == m.difficulty &&
                g_scan_buf[i].primary_skulls == m.primary_skulls &&
                g_scan_buf[i].secondary_skulls == m.secondary_skulls &&
                same_ordered_party(&g_scan_buf[i], &m))
            {
                delete_entry_unlocked(g_scan_buf[i].id);
            }
        }
    }

    prune_unlocked();
    __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
    if (out_id && out_id_cap > 0)
        str_copy(out_id, out_id_cap, m.id);
    lib_unlock();
    return 1;
}

int PORT_MS_ABI port_campaign_saves_list(port_campaign_save_meta *out, int max_count)
{
    lib_lock();
    int n = list_unlocked(out, max_count);
    lib_unlock();
    return n;
}

int PORT_MS_ABI port_campaign_saves_find(const char *id, port_campaign_save_meta *out)
{
    if (!valid_save_id(id) || !out) return 0;
    lib_lock();
    int ok = read_meta_unlocked(id, out);
    lib_unlock();
    return ok;
}

unsigned int PORT_MS_ABI port_campaign_saves_read_header(const char *id, void *out_header, unsigned int capacity)
{
    if (!valid_save_id(id) || !out_header || capacity == 0) return 0;
    char dir[PORT_STORAGE_PATH];
    char path[PORT_STORAGE_PATH];
    lib_lock();
    if (!get_entry_dir(id, dir) || !join_path2(path, sizeof(path), dir, "header.bin")) {
        lib_unlock();
        return 0;
    }
    unsigned int size = 0;
    unsigned long err = port_host_read_file(path, out_header, capacity, &size);
    lib_unlock();
    return err == SAVE_LIB_ERROR_SUCCESS ? size : 0;
}

unsigned int PORT_MS_ABI port_campaign_saves_read_state_blob(
    const char *id, void *out_blob, unsigned int capacity, int *out_compressed)
{
    if (!valid_save_id(id) || !out_blob || capacity == 0) return 0;
    char dir[PORT_STORAGE_PATH];
    char path[PORT_STORAGE_PATH];
    port_campaign_save_meta m;
    lib_lock();
    if (!read_meta_unlocked(id, &m) || !get_entry_dir(id, dir) ||
        !join_path2(path, sizeof(path), dir, "state.z"))
    {
        lib_unlock();
        return 0;
    }
    unsigned int size = 0;
    unsigned long err = port_host_read_file(path, out_blob, capacity, &size);
    lib_unlock();
    if (err != SAVE_LIB_ERROR_SUCCESS) return 0;
    if (out_compressed) *out_compressed = m.state_compressed ? 1 : 0;
    return size;
}

int PORT_MS_ABI port_campaign_saves_toggle_pin(const char *id)
{
    if (!valid_save_id(id)) return -1;
    port_campaign_save_meta m;
    lib_lock();
    if (!read_meta_unlocked(id, &m)) {
        lib_unlock();
        return -1;
    }
    m.pinned = m.pinned ? 0 : 1;
    int ok = write_meta_unlocked(&m);
    if (ok)
        __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
    lib_unlock();
    return ok ? m.pinned : -1;
}

int PORT_MS_ABI port_campaign_saves_delete(const char *id)
{
    if (!valid_save_id(id)) return 0;
    lib_lock();
    int ok = delete_entry_unlocked(id);
    if (ok)
        __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
    lib_unlock();
    return ok;
}

void PORT_MS_ABI port_campaign_saves_mark_party_completed(
    int map_id, int player_count, const unsigned long long *xuids, const unsigned char *guests)
{
    if (player_count < 1 || player_count > PORT_CAMPAIGN_SAVE_MAX_PLAYERS || !xuids || !guests)
        return;
    port_campaign_save_meta probe;
    __builtin_memset(&probe, 0, sizeof(probe));
    probe.player_count = player_count;
    for (int i = 0; i < player_count; ++i) {
        probe.xuids[i] = guests[i] ? 0ull : xuids[i];
        probe.guests[i] = guests[i] ? 1u : 0u;
    }
    lib_lock();
    int count = scan_all_unlocked();
    int changed = 0;
    for (int i = 0; i < count; ++i) {
        if (map_id != 0 && g_scan_buf[i].map_id != map_id)
            continue;
        if (!is_yours_save(&g_scan_buf[i]) && !g_scan_buf[i].completed && same_ordered_party(&g_scan_buf[i], &probe)) {
            g_scan_buf[i].completed = 1;
            write_meta_unlocked(&g_scan_buf[i]);
            changed = 1;
        }
    }
    if (changed)
        __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
    lib_unlock();
}

int PORT_MS_ABI port_campaign_saves_match_party(
    const port_campaign_save_meta *meta,
    int squad_count, const unsigned long long *squad_xuids, const unsigned char *squad_guests)
{
    if (!meta || squad_count < 1 || squad_count > PORT_CAMPAIGN_SAVE_MAX_PLAYERS || !squad_xuids || !squad_guests)
        return PORT_SAVE_MATCH_DIFF_COUNT;
    if (meta->player_count != squad_count)
        return PORT_SAVE_MATCH_DIFF_COUNT;

    int exact = 1;
    for (int i = 0; i < squad_count; ++i) {
        int mg = meta->guests[i] ? 1 : 0;
        int sg = squad_guests[i] ? 1 : 0;
        if (mg != sg || (!mg && meta->xuids[i] != squad_xuids[i])) {
            exact = 0;
            break;
        }
    }
    if (exact)
        return PORT_SAVE_MATCH_EXACT;

    // Check if same multiset of people in swapped seat order (Chief/Arbiter swapped).
    unsigned char used[PORT_CAMPAIGN_SAVE_MAX_PLAYERS] = { 0 };
    int all_found = 1;
    for (int i = 0; i < squad_count; ++i) {
        int sg = squad_guests[i] ? 1 : 0;
        int found = 0;
        for (int j = 0; j < squad_count; ++j) {
            if (used[j]) continue;
            int mg = meta->guests[j] ? 1 : 0;
            if (mg == sg && (mg || meta->xuids[j] == squad_xuids[i])) {
                used[j] = 1;
                found = 1;
                break;
            }
        }
        if (!found) {
            all_found = 0;
            break;
        }
    }
    return all_found ? PORT_SAVE_MATCH_SWAPPED : PORT_SAVE_MATCH_SAME_COUNT;
}

void PORT_MS_ABI port_campaign_saves_prune_all(void)
{
    lib_lock();
    if (prune_unlocked() > 0)
        __atomic_add_fetch(&g_lib_generation, 1u, __ATOMIC_RELEASE);
    lib_unlock();
}

int PORT_MS_ABI port_campaign_saves_find_best_for_party(
    int squad_count, const unsigned long long *squad_xuids, const unsigned char *squad_guests,
    port_campaign_save_meta *out)
{
    if (!out || squad_count < 1 || squad_count > PORT_CAMPAIGN_SAVE_MAX_PLAYERS)
        return 0;
    lib_lock();
    int count = scan_all_unlocked();
    // Prefer newest non-completed EXACT match first, then newest non-completed SWAPPED match.
    for (int pass = 0; pass < 2; ++pass) {
        int want = (pass == 0) ? PORT_SAVE_MATCH_EXACT : PORT_SAVE_MATCH_SWAPPED;
        for (int i = 0; i < count; ++i) {
            if (g_scan_buf[i].completed) continue;
            if (port_campaign_saves_match_party(&g_scan_buf[i], squad_count, squad_xuids, squad_guests) == want) {
                *out = g_scan_buf[i];
                lib_unlock();
                return 1;
            }
        }
    }
    lib_unlock();
    return 0;
}

static int is_yesterday_local(unsigned short y, unsigned short mo, unsigned short d,
                              unsigned short ny, unsigned short nmo, unsigned short nd)
{
    if (nd > 1)
        return y == ny && mo == nmo && d == (unsigned short)(nd - 1);
    static const unsigned char k_dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    unsigned short py = (nmo == 1) ? (unsigned short)(ny - 1) : ny;
    unsigned short pmo = (nmo == 1) ? 12u : (unsigned short)(nmo - 1);
    unsigned short pd = k_dim[pmo - 1];
    if (pmo == 2 && ((py % 4 == 0 && py % 100 != 0) || (py % 400 == 0)))
        pd = 29;
    return y == py && mo == pmo && d == pd;
}

void PORT_MS_ABI port_campaign_saves_format_time(
    const port_campaign_save_meta *meta, char *out, unsigned int cap)
{
    static const char *const k_months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!meta || meta->year == 0) {
        str_copy(out, cap, "Unknown date");
        return;
    }

    unsigned short now[8] = { 0 };
    GetLocalTime(now);
    unsigned int p = 0;
    if (meta->year == now[0] && meta->month == now[1] && meta->day == now[3]) {
        p = append_str(out, cap, p, "Today ");
    } else if (is_yesterday_local(meta->year, meta->month, meta->day, now[0], now[1], now[3])) {
        p = append_str(out, cap, p, "Yesterday ");
    } else {
        unsigned int m_idx = (meta->month >= 1 && meta->month <= 12) ? (unsigned int)(meta->month - 1) : 0u;
        p = append_str(out, cap, p, k_months[m_idx]);
        p = append_char(out, cap, p, ' ');
        p = append_u64(out, cap, p, meta->day);
        if (meta->year != now[0]) {
            p = append_char(out, cap, p, ' ');
            p = append_u64(out, cap, p, meta->year);
        }
        p = append_str(out, cap, p, ", ");
    }
    p = append_2d(out, cap, p, meta->hour);
    p = append_char(out, cap, p, ':');
    append_2d(out, cap, p, meta->minute);
}

void PORT_MS_ABI port_campaign_saves_format_time_short(
    const port_campaign_save_meta *meta, int include_seconds, char *out, unsigned int cap)
{
    static const char *const k_months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!meta || meta->year == 0) {
        str_copy(out, cap, "Unknown");
        return;
    }

    unsigned short now[8] = { 0 };
    GetLocalTime(now);
    unsigned int p = 0;
    if (meta->year == now[0] && meta->month == now[1] && meta->day == now[3]) {
        p = append_str(out, cap, p, "Today ");
    } else if (is_yesterday_local(meta->year, meta->month, meta->day, now[0], now[1], now[3])) {
        p = append_str(out, cap, p, "Yesterday ");
    } else {
        unsigned int m_idx = (meta->month >= 1 && meta->month <= 12) ? (unsigned int)(meta->month - 1) : 0u;
        p = append_str(out, cap, p, k_months[m_idx]);
        p = append_char(out, cap, p, ' ');
        p = append_u64(out, cap, p, meta->day);
        p = append_str(out, cap, p, "  ");
    }
    p = append_2d(out, cap, p, meta->hour);
    p = append_char(out, cap, p, ':');
    p = append_2d(out, cap, p, meta->minute);
    if (include_seconds) {
        unsigned short sec = meta->second;
        if (sec == 0 && meta->timestamp > 0)
            sec = (unsigned short)(meta->timestamp % 60ll);
        p = append_char(out, cap, p, ':');
        append_2d(out, cap, p, sec);
    }
}

void PORT_MS_ABI port_campaign_saves_set_pending(const char *id)
{
    lib_lock();
    if (valid_save_id(id))
        str_copy(g_pending_id, sizeof(g_pending_id), id);
    else
        g_pending_id[0] = '\0';
    lib_unlock();
}

void PORT_MS_ABI port_campaign_saves_clear_pending(void)
{
    lib_lock();
    g_pending_id[0] = '\0';
    lib_unlock();
}

int PORT_MS_ABI port_campaign_saves_has_pending(void)
{
    lib_lock();
    int has = g_pending_id[0] != '\0';
    lib_unlock();
    return has;
}

int PORT_MS_ABI port_campaign_saves_get_pending(char *out_id, unsigned int cap)
{
    lib_lock();
    int has = g_pending_id[0] != '\0';
    if (has && out_id && cap > 0)
        str_copy(out_id, cap, g_pending_id);
    else if (out_id && cap > 0)
        out_id[0] = '\0';
    lib_unlock();
    return has;
}

void PORT_MS_ABI port_campaign_saves_request_midgame_load(const char *id)
{
    lib_lock();
    if (valid_save_id(id))
        str_copy(g_midgame_load_id, sizeof(g_midgame_load_id), id);
    else
        g_midgame_load_id[0] = '\0';
    lib_unlock();
}

int PORT_MS_ABI port_campaign_saves_take_midgame_load(char *out_id, unsigned int cap)
{
    lib_lock();
    int has = g_midgame_load_id[0] != '\0';
    if (has && out_id && cap > 0)
        str_copy(out_id, cap, g_midgame_load_id);
    else if (out_id && cap > 0)
        out_id[0] = '\0';
    g_midgame_load_id[0] = '\0';
    lib_unlock();
    return has;
}

int PORT_MS_ABI port_campaign_saves_has_midgame_load(void)
{
    lib_lock();
    int has = g_midgame_load_id[0] != '\0';
    lib_unlock();
    return has;
}

unsigned int PORT_MS_ABI port_campaign_saves_generation(void)
{
    return __atomic_load_n(&g_lib_generation, __ATOMIC_ACQUIRE);
}
