#define _GNU_SOURCE
// port/sdk/runtime: local-only Unix socket control channel (HALO3_CONTROL=1) and structured session logs.
//
// Commands (one newline-terminated line per connection -> one newline-terminated JSON line):
//   ping                 -> {"ok":true,"pid":...,"version":"..."}
//   state                -> {"ok":true,"pid":...,"version":"...","map_id":...,"map_name":"...",...}
//   frame [output_path]  -> captures next presented frame as raw PPM (atomic .tmp -> rename)
//   log-mark <text>      -> writes "port: mark: <text>" to halo3.log immediately
//   hs <script_name>     -> runs a named scenario script on the next simulation tick
//
// Safety: local user only (chmod 0600), non-blocking I/O with short deadlines, never blocks Present,
// no process-control or input-injection commands.
#include "port_control.h"
#include "port_runtime.h"
#include "../include/port_release_notes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) && !defined(__ANDROID__)

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define CTRL_MAX_CLIENTS 4
#define CTRL_CMD_CAP 512
#define CTRL_PATH_CAP 384
#define CTRL_HS_CAP 64
#define CTRL_DEADLINE_MS 3000LL

enum {
    CTRL_WAIT_CMD = 0,
    CTRL_WAIT_FRAME = 1,
    CTRL_WAIT_HS = 2
};

typedef struct {
    int fd;
    int state;
    char buf[CTRL_CMD_CAP];
    unsigned int len;
    long long deadline_ms;
} s_ctrl_client;

static struct {
    pthread_mutex_t lock;
    int lock_ready;
    int enabled;
    int listen_fd;
    int owns_socket;
    char sock_path[CTRL_PATH_CAP];
    char version[96];
    unsigned int frame_seq;

    s_ctrl_client clients[CTRL_MAX_CLIENTS];

    // Live game state snapshot
    int map_id;
    char map_name[128];
    int game_mode;
    int local_players;
    int insertion_point;
    int difficulty;
    int tick;
    int paused;
    int in_cutscene;
    int cutscene_scene;
    int cutscene_shot;
    unsigned int presented_frames;
    unsigned int width;
    unsigned int height;

    // In-flight frame request
    int frame_pending;
    int frame_client;
    char frame_path[CTRL_PATH_CAP];
    int frame_done;
    int frame_ok;
    unsigned int frame_w;
    unsigned int frame_h;
    unsigned int frame_num;

    // In-flight HaloScript request
    int hs_pending;
    int hs_client;
    char hs_script[CTRL_HS_CAP];
    int hs_done;
    int hs_ok;
    char hs_detail[96];
} g_ctrl = { .listen_fd = -1, .cutscene_scene = -1, .cutscene_shot = -1, .frame_client = -1, .hs_client = -1 };


// Resolve Linux socket calls through dlsym(RTLD_NEXT) so they never bind to
// the game's Xbox Winsock definitions in winsock_offline.cpp.
static struct {
    int resolved;
    int (*socket)(int, int, int);
    int (*bind)(int, const struct sockaddr *, socklen_t);
    int (*listen)(int, int);
    int (*accept)(int, struct sockaddr *, socklen_t *);
    int (*connect)(int, const struct sockaddr *, socklen_t);
    ssize_t (*send)(int, const void *, size_t, int);
    ssize_t (*recv)(int, void *, size_t, int);
} g_sock;

static int ctrl_resolve_sockets(void)
{
    if (g_sock.resolved)
        return 0;
#define CTRL_RESOLVE(name)                                                                                             \
    if ((*(void **)&g_sock.name = dlsym(RTLD_NEXT, #name)) == NULL)                                                    \
        return -1;
    CTRL_RESOLVE(socket)
    CTRL_RESOLVE(bind)
    CTRL_RESOLVE(listen)
    CTRL_RESOLVE(accept)
    CTRL_RESOLVE(connect)
    CTRL_RESOLVE(send)
    CTRL_RESOLVE(recv)
#undef CTRL_RESOLVE
    g_sock.resolved = 1;
    return 0;
}

static long long ctrl_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void ctrl_ensure_lock(void)
{
    if (!g_ctrl.lock_ready) {
        pthread_mutex_init(&g_ctrl.lock, NULL);
        g_ctrl.lock_ready = 1;
        for (int i = 0; i < CTRL_MAX_CLIENTS; i++)
            g_ctrl.clients[i].fd = -1;
    }
}

static const char *ctrl_version_string(void)
{
    if (g_ctrl.version[0] == 0) {
        const char *env = getenv("HALO3_BUILD_VERSION");
        const char *src = (env && env[0]) ? env : PORT_RELEASE_VERSION;
        snprintf(g_ctrl.version, sizeof(g_ctrl.version), "%s", src);
    }
    return g_ctrl.version;
}

static const char *ctrl_scenario_basename(const char *path)
{
    if (!path || !path[0])
        return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '\\' || *p == '/')
            base = p + 1;
    }
    return base;
}

static unsigned int ctrl_json_escape(char *dst, unsigned int cap, const char *src)
{
    if (cap == 0)
        return 0;
    unsigned int n = 0;
    if (!src)
        src = "";
    for (; *src && n + 6 < cap; src++) {
        unsigned char c = (unsigned char)*src;
        if (c == '"' || c == '\\') {
            dst[n++] = '\\';
            dst[n++] = (char)c;
        } else if (c == '\n') {
            dst[n++] = '\\';
            dst[n++] = 'n';
        } else if (c == '\r') {
            dst[n++] = '\\';
            dst[n++] = 'r';
        } else if (c == '\t') {
            dst[n++] = '\\';
            dst[n++] = 't';
        } else if (c < 0x20) {
            continue;
        } else {
            dst[n++] = (char)c;
        }
    }
    dst[n] = 0;
    return n;
}

static void ctrl_reply_and_close(int idx, const char *json_line)
{
    if (idx < 0 || idx >= CTRL_MAX_CLIENTS)
        return;
    int fd = g_ctrl.clients[idx].fd;
    if (fd >= 0) {
        size_t len = strlen(json_line);
        ssize_t ignored = g_sock.send(fd, json_line, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        (void)ignored;
        close(fd);
    }
    g_ctrl.clients[idx].fd = -1;
    g_ctrl.clients[idx].state = CTRL_WAIT_CMD;
    g_ctrl.clients[idx].len = 0;
    if (g_ctrl.frame_client == idx) {
        g_ctrl.frame_client = -1;
        g_ctrl.frame_pending = 0;
        g_ctrl.frame_done = 0;
    }
    if (g_ctrl.hs_client == idx) {
        g_ctrl.hs_client = -1;
        g_ctrl.hs_pending = 0;
        g_ctrl.hs_done = 0;
    }
}

static int ctrl_valid_output_path(const char *path)
{
    if (!path || path[0] != '/')
        return 0;
    size_t len = strlen(path);
    if (len < 2 || len >= CTRL_PATH_CAP - 8)
        return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x20 || c == 0x7f)
            return 0;
        if (path[i] == '.' && path[i + 1] == '.')
            return 0;
    }
    return 1;
}

static int ctrl_valid_script_name(const char *name)
{
    if (!name || !name[0])
        return 0;
    size_t len = strlen(name);
    if (len >= CTRL_HS_CAP)
        return 0;
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok)
            return 0;
    }
    return 1;
}

static void ctrl_handle_command(int idx, char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t'))
        line[--n] = 0;

    char reply[1024];
    char esc1[256];
    char esc2[512];

    if (strcmp(line, "ping") == 0) {
        ctrl_json_escape(esc1, sizeof(esc1), ctrl_version_string());
        snprintf(reply, sizeof(reply), "{\"ok\":true,\"pid\":%d,\"version\":\"%s\"}\n", (int)getpid(), esc1);
        ctrl_reply_and_close(idx, reply);
        return;
    }

    if (strcmp(line, "state") == 0) {
        ctrl_json_escape(esc1, sizeof(esc1), ctrl_version_string());
        ctrl_json_escape(esc2, sizeof(esc2), g_ctrl.map_name);
        snprintf(reply, sizeof(reply),
                 "{\"ok\":true,\"pid\":%d,\"version\":\"%s\",\"map_id\":%d,\"map_name\":\"%s\","
                 "\"game_mode\":%d,\"players\":%d,\"insertion_point\":%d,\"difficulty\":%d,"
                 "\"tick\":%d,\"paused\":%s,\"in_cutscene\":%s,\"cutscene_scene\":%d,"
                 "\"cutscene_shot\":%d,\"presented_frames\":%u,\"width\":%u,\"height\":%u}\n",
                 (int)getpid(), esc1, g_ctrl.map_id, esc2, g_ctrl.game_mode, g_ctrl.local_players,
                 g_ctrl.insertion_point, g_ctrl.difficulty, g_ctrl.tick,
                 g_ctrl.paused ? "true" : "false", g_ctrl.in_cutscene ? "true" : "false",
                 g_ctrl.cutscene_scene, g_ctrl.cutscene_shot, g_ctrl.presented_frames,
                 g_ctrl.width, g_ctrl.height);
        ctrl_reply_and_close(idx, reply);
        return;
    }

    if (strncmp(line, "log-mark", 8) == 0 && (line[8] == 0 || line[8] == ' ' || line[8] == '\t')) {
        const char *text = line + 8;
        while (*text == ' ' || *text == '\t')
            text++;
        char clean[220];
        unsigned int ci = 0;
        for (; *text && ci + 1 < sizeof(clean); text++) {
            unsigned char c = (unsigned char)*text;
            clean[ci++] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
        }
        clean[ci] = 0;
        char log_line[256];
        snprintf(log_line, sizeof(log_line), "port: mark: %s\n", clean[0] ? clean : "(mark)");
        port_write_error(log_line);
        ctrl_json_escape(esc1, sizeof(esc1), clean[0] ? clean : "(mark)");
        snprintf(reply, sizeof(reply), "{\"ok\":true,\"mark\":\"%s\",\"frame\":%u,\"tick\":%d}\n",
                 esc1, g_ctrl.presented_frames, g_ctrl.tick);
        ctrl_reply_and_close(idx, reply);
        return;
    }

    if (strcmp(line, "frame") == 0 || strncmp(line, "frame ", 6) == 0) {
        if (g_ctrl.frame_client >= 0) {
            ctrl_reply_and_close(idx, "{\"ok\":false,\"error\":\"frame capture already in progress\"}\n");
            return;
        }
        const char *arg = line[5] == ' ' ? line + 6 : "";
        while (*arg == ' ' || *arg == '\t')
            arg++;
        char path[CTRL_PATH_CAP];
        if (arg[0] != 0) {
            if (!ctrl_valid_output_path(arg)) {
                ctrl_reply_and_close(idx, "{\"ok\":false,\"error\":\"invalid output path\"}\n");
                return;
            }
            snprintf(path, sizeof(path), "%s", arg);
        } else {
            const char *run = getenv("XDG_RUNTIME_DIR");
            const char *dir = (run && run[0] == '/') ? run : "/tmp";
            g_ctrl.frame_seq++;
            snprintf(path, sizeof(path), "%s/halo3-frame-%d-%u.ppm", dir, (int)getpid(), g_ctrl.frame_seq);
        }
        snprintf(g_ctrl.frame_path, sizeof(g_ctrl.frame_path), "%s", path);
        g_ctrl.frame_pending = 1;
        g_ctrl.frame_done = 0;
        g_ctrl.frame_client = idx;
        g_ctrl.clients[idx].state = CTRL_WAIT_FRAME;
        g_ctrl.clients[idx].deadline_ms = ctrl_now_ms() + CTRL_DEADLINE_MS;
        return;
    }

    if (strncmp(line, "hs ", 3) == 0) {
        const char *script = line + 3;
        while (*script == ' ' || *script == '\t')
            script++;
        if (!ctrl_valid_script_name(script)) {
            ctrl_reply_and_close(idx, "{\"ok\":false,\"error\":\"invalid script name\"}\n");
            return;
        }
        if (g_ctrl.hs_client >= 0) {
            ctrl_reply_and_close(idx, "{\"ok\":false,\"error\":\"another hs command is already pending\"}\n");
            return;
        }
        snprintf(g_ctrl.hs_script, sizeof(g_ctrl.hs_script), "%s", script);
        g_ctrl.hs_pending = 1;
        g_ctrl.hs_done = 0;
        g_ctrl.hs_ok = 0;
        g_ctrl.hs_detail[0] = 0;
        g_ctrl.hs_client = idx;
        g_ctrl.clients[idx].state = CTRL_WAIT_HS;
        g_ctrl.clients[idx].deadline_ms = ctrl_now_ms() + CTRL_DEADLINE_MS;
        return;
    }

    ctrl_reply_and_close(idx, "{\"ok\":false,\"error\":\"unknown command\",\"commands\":[\"ping\",\"state\",\"frame\",\"log-mark\",\"hs\"]}\n");
}

void port_control_log_build(void)
{
    ctrl_ensure_lock();
    struct timespec ts;
    struct tm tm_now;
    char stamp[32] = "unknown";
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0 && localtime_r(&ts.tv_sec, &tm_now) != NULL)
        strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%S", &tm_now);
    char line[256];
    snprintf(line, sizeof(line), "port: build: %s (pid %d, started %s)\n",
             ctrl_version_string(), (int)getpid(), stamp);
    port_write_error(line);
}

void port_control_init(void)
{
    ctrl_ensure_lock();
    const char *env_on = getenv("HALO3_CONTROL");
    const char *env_sock = getenv("HALO3_CONTROL_SOCKET");
    const int want = (env_on && env_on[0] == '1' && env_on[1] == 0) || (env_sock && env_sock[0] != 0);
    if (!want)
        return;
    if (ctrl_resolve_sockets() != 0) {
        port_write_error("port: control: failed to resolve host socket symbols; disabled\n");
        return;
    }

    char path[CTRL_PATH_CAP];
    if (env_sock && env_sock[0] != 0) {
        snprintf(path, sizeof(path), "%s", env_sock);
    } else {
        const char *run = getenv("XDG_RUNTIME_DIR");
        if (run && run[0] == '/')
            snprintf(path, sizeof(path), "%s/halo3-control.sock", run);
        else
            snprintf(path, sizeof(path), "/tmp/halo3-control-%u.sock", (unsigned int)getuid());
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        port_write_error("port: control: socket path too long; disabled\n");
        return;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);

    // Check if an existing socket is live; only unlink stale ones.
    struct stat st;
    if (lstat(path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            port_write_error("port: control: path exists and is not a socket; disabled\n");
            return;
        }
        int probe = g_sock.socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (probe >= 0) {
            int rc = g_sock.connect(probe, (struct sockaddr *)&addr, sizeof(addr));
            int err = errno;
            close(probe);
            if (rc == 0 || err == EINPROGRESS || err == EAGAIN) {
                port_write_error("port: control: another instance already owns the socket; disabled\n");
                return;
            }
        }
        unlink(path);
    }

    int fd = g_sock.socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return;

    mode_t old_mask = umask(0177);
    int bound = g_sock.bind(fd, (struct sockaddr *)&addr, sizeof(addr));
    umask(old_mask);
    if (bound != 0) {
        close(fd);
        return;
    }
    chmod(path, 0600);
    if (g_sock.listen(fd, 8) != 0) {
        close(fd);
        unlink(path);
        return;
    }

    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.listen_fd = fd;
    g_ctrl.owns_socket = 1;
    snprintf(g_ctrl.sock_path, sizeof(g_ctrl.sock_path), "%s", path);
    g_ctrl.enabled = 1;
    pthread_mutex_unlock(&g_ctrl.lock);

    char msg[512];
    snprintf(msg, sizeof(msg), "port: control: listening on %s\n", path);
    port_write_error(msg);
}

void port_control_shutdown(void)
{
    if (!g_ctrl.lock_ready)
        return;
    pthread_mutex_lock(&g_ctrl.lock);
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        if (g_ctrl.clients[i].fd >= 0) {
            close(g_ctrl.clients[i].fd);
            g_ctrl.clients[i].fd = -1;
        }
    }
    if (g_ctrl.listen_fd >= 0) {
        close(g_ctrl.listen_fd);
        g_ctrl.listen_fd = -1;
    }
    if (g_ctrl.owns_socket && g_ctrl.sock_path[0]) {
        unlink(g_ctrl.sock_path);
        g_ctrl.owns_socket = 0;
    }
    g_ctrl.enabled = 0;
    pthread_mutex_unlock(&g_ctrl.lock);
}

void port_control_poll_present(unsigned int presented_frames, unsigned int width, unsigned int height)
{
    if (!g_ctrl.enabled)
        return;
    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.presented_frames = presented_frames;
    if (width > 0 && height > 0) {
        g_ctrl.width = width;
        g_ctrl.height = height;
    }
    const long long now = ctrl_now_ms();

    // Deliver finished frame / hs responses first.
    if (g_ctrl.frame_done && g_ctrl.frame_client >= 0) {
        char esc[512];
        char reply[768];
        if (g_ctrl.frame_ok) {
            ctrl_json_escape(esc, sizeof(esc), g_ctrl.frame_path);
            snprintf(reply, sizeof(reply),
                     "{\"ok\":true,\"path\":\"%s\",\"width\":%u,\"height\":%u,\"frame\":%u}\n",
                     esc, g_ctrl.frame_w, g_ctrl.frame_h, g_ctrl.frame_num);
        } else {
            snprintf(reply, sizeof(reply), "{\"ok\":false,\"error\":\"frame readback or write failed\"}\n");
        }
        g_ctrl.frame_done = 0;
        ctrl_reply_and_close(g_ctrl.frame_client, reply);
    }

    if (g_ctrl.hs_done && g_ctrl.hs_client >= 0) {
        char esc1[128], esc2[192], reply[512];
        ctrl_json_escape(esc1, sizeof(esc1), g_ctrl.hs_script);
        ctrl_json_escape(esc2, sizeof(esc2), g_ctrl.hs_detail);
        if (g_ctrl.hs_ok) {
            snprintf(reply, sizeof(reply), "{\"ok\":true,\"script\":\"%s\",\"detail\":\"%s\"}\n", esc1, esc2);
        } else {
            snprintf(reply, sizeof(reply), "{\"ok\":false,\"script\":\"%s\",\"error\":\"%s\"}\n", esc1, esc2);
        }
        g_ctrl.hs_done = 0;
        ctrl_reply_and_close(g_ctrl.hs_client, reply);
    }

    // Accept pending clients without blocking.
    while (g_ctrl.listen_fd >= 0) {
        int cfd = g_sock.accept(g_ctrl.listen_fd, NULL, NULL);
        if (cfd < 0)
            break;
        int flags = fcntl(cfd, F_GETFL, 0);
        if (flags >= 0)
            fcntl(cfd, F_SETFL, flags | O_NONBLOCK);
        fcntl(cfd, F_SETFD, FD_CLOEXEC);
        int slot = -1;
        for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
            if (g_ctrl.clients[i].fd < 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            const char *busy = "{\"ok\":false,\"error\":\"too many control clients\"}\n";
            ssize_t ignored = g_sock.send(cfd, busy, strlen(busy), MSG_NOSIGNAL | MSG_DONTWAIT);
            (void)ignored;
            close(cfd);
        } else {
            g_ctrl.clients[slot].fd = cfd;
            g_ctrl.clients[slot].state = CTRL_WAIT_CMD;
            g_ctrl.clients[slot].len = 0;
            g_ctrl.clients[slot].deadline_ms = now + CTRL_DEADLINE_MS;
        }
    }

    // Read commands / expire timeouts.
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        s_ctrl_client *cl = &g_ctrl.clients[i];
        if (cl->fd < 0)
            continue;
        if (now >= cl->deadline_ms) {
            ctrl_reply_and_close(i, "{\"ok\":false,\"error\":\"timeout\"}\n");
            continue;
        }
        if (cl->state != CTRL_WAIT_CMD)
            continue;
        ssize_t got = g_sock.recv(cl->fd, cl->buf + cl->len, sizeof(cl->buf) - 1 - cl->len, MSG_DONTWAIT);
        if (got > 0) {
            cl->len += (unsigned int)got;
            cl->buf[cl->len] = 0;
            char *nl = strchr(cl->buf, '\n');
            if (nl != NULL) {
                *nl = 0;
                ctrl_handle_command(i, cl->buf);
            } else if (cl->len + 1 >= sizeof(cl->buf)) {
                ctrl_reply_and_close(i, "{\"ok\":false,\"error\":\"command too long\"}\n");
            }
        } else if (got == 0) {
            if (cl->len > 0) {
                cl->buf[cl->len] = 0;
                ctrl_handle_command(i, cl->buf);
            } else {
                ctrl_reply_and_close(i, "{\"ok\":false,\"error\":\"empty command\"}\n");
            }
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            close(cl->fd);
            cl->fd = -1;
        }
    }
    pthread_mutex_unlock(&g_ctrl.lock);
}

int port_control_frame_pending(char *out_path, unsigned int out_cap)
{
    if (!g_ctrl.enabled)
        return 0;
    pthread_mutex_lock(&g_ctrl.lock);
    int pending = g_ctrl.frame_pending;
    if (pending && out_path && out_cap > 0)
        snprintf(out_path, out_cap, "%s", g_ctrl.frame_path);
    pthread_mutex_unlock(&g_ctrl.lock);
    return pending;
}

void port_control_frame_complete(int ok, unsigned int width, unsigned int height, unsigned int frame_num)
{
    if (!g_ctrl.enabled)
        return;
    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.frame_pending = 0;
    g_ctrl.frame_done = 1;
    g_ctrl.frame_ok = ok;
    g_ctrl.frame_w = width;
    g_ctrl.frame_h = height;
    g_ctrl.frame_num = frame_num;
    // Reply right away if client is still waiting, so callers get ~1-frame latency without waiting for next Present!
    if (g_ctrl.frame_client >= 0) {
        char esc[512];
        char reply[768];
        if (ok) {
            ctrl_json_escape(esc, sizeof(esc), g_ctrl.frame_path);
            snprintf(reply, sizeof(reply),
                     "{\"ok\":true,\"path\":\"%s\",\"width\":%u,\"height\":%u,\"frame\":%u}\n",
                     esc, width, height, frame_num);
        } else {
            snprintf(reply, sizeof(reply), "{\"ok\":false,\"error\":\"frame readback or write failed\"}\n");
        }
        g_ctrl.frame_done = 0;
        ctrl_reply_and_close(g_ctrl.frame_client, reply);
    }
    pthread_mutex_unlock(&g_ctrl.lock);
}

void PORT_MS_ABI port_control_log_map_start(int map_id, const char *scenario_path, int game_mode,
                                            int local_players, int insertion_point, int difficulty)
{
    ctrl_ensure_lock();
    const char *base = ctrl_scenario_basename(scenario_path);
    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.map_id = map_id;
    snprintf(g_ctrl.map_name, sizeof(g_ctrl.map_name), "%s", base);
    g_ctrl.game_mode = game_mode;
    g_ctrl.local_players = local_players;
    g_ctrl.insertion_point = insertion_point;
    g_ctrl.difficulty = difficulty;
    pthread_mutex_unlock(&g_ctrl.lock);

    char line[256];
    snprintf(line, sizeof(line),
             "port: map: %s id=%d mode=%d players=%d insertion=%d difficulty=%d\n",
             base[0] ? base : "unknown", map_id, game_mode, local_players, insertion_point, difficulty);
    port_write_error(line);
}

void PORT_MS_ABI port_control_update_frame(int tick, int paused, int in_cutscene,
                                           int cutscene_scene, int cutscene_shot)
{
    if (!g_ctrl.lock_ready)
        return;
    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.tick = tick;
    g_ctrl.paused = paused ? 1 : 0;
    g_ctrl.in_cutscene = in_cutscene ? 1 : 0;
    g_ctrl.cutscene_scene = cutscene_scene;
    g_ctrl.cutscene_shot = cutscene_shot;
    pthread_mutex_unlock(&g_ctrl.lock);
}

void PORT_MS_ABI port_control_log_cutscene_start(int scene, int shot, int tick, unsigned int frame_num)
{
    char line[160];
    snprintf(line, sizeof(line), "port: cutscene: start scene=%d shot=%d tick=%d frame=%u\n",
             scene, shot, tick, frame_num);
    port_write_error(line);
}

void PORT_MS_ABI port_control_log_cutscene_end(int scene, unsigned int frames, unsigned int blended,
                                               unsigned int cut_snaps, unsigned int unblended,
                                               unsigned int duration_ms)
{
    char line[224];
    snprintf(line, sizeof(line),
             "port: cutscene: end scene=%d frames=%u blended=%u cut_snaps=%u unblended=%u duration_ms=%u\n",
             scene, frames, blended, cut_snaps, unblended, duration_ms);
    port_write_error(line);
}

int PORT_MS_ABI port_control_take_hs(char *out_script, unsigned int out_cap)
{
    if (!g_ctrl.enabled)
        return 0;
    pthread_mutex_lock(&g_ctrl.lock);
    int pending = g_ctrl.hs_pending;
    if (pending) {
        g_ctrl.hs_pending = 0;
        if (out_script && out_cap > 0)
            snprintf(out_script, out_cap, "%s", g_ctrl.hs_script);
    }
    pthread_mutex_unlock(&g_ctrl.lock);
    return pending;
}

void PORT_MS_ABI port_control_complete_hs(int ok, const char *detail)
{
    if (!g_ctrl.enabled)
        return;
    pthread_mutex_lock(&g_ctrl.lock);
    g_ctrl.hs_done = 1;
    g_ctrl.hs_ok = ok ? 1 : 0;
    snprintf(g_ctrl.hs_detail, sizeof(g_ctrl.hs_detail), "%s", detail ? detail : "");
    pthread_mutex_unlock(&g_ctrl.lock);
}

#else

void port_control_log_build(void) {}
void port_control_init(void) {}
void port_control_shutdown(void) {}
void port_control_poll_present(unsigned int presented_frames, unsigned int width, unsigned int height)
{
    (void)presented_frames; (void)width; (void)height;
}
int port_control_frame_pending(char *out_path, unsigned int out_cap)
{
    (void)out_path; (void)out_cap;
    return 0;
}
void port_control_frame_complete(int ok, unsigned int width, unsigned int height, unsigned int frame_num)
{
    (void)ok; (void)width; (void)height; (void)frame_num;
}
void PORT_MS_ABI port_control_log_map_start(int map_id, const char *scenario_path, int game_mode,
                                            int local_players, int insertion_point, int difficulty)
{
    (void)map_id; (void)scenario_path; (void)game_mode;
    (void)local_players; (void)insertion_point; (void)difficulty;
}
void PORT_MS_ABI port_control_update_frame(int tick, int paused, int in_cutscene,
                                           int cutscene_scene, int cutscene_shot)
{
    (void)tick; (void)paused; (void)in_cutscene; (void)cutscene_scene; (void)cutscene_shot;
}
void PORT_MS_ABI port_control_log_cutscene_start(int scene, int shot, int tick, unsigned int frame_num)
{
    (void)scene; (void)shot; (void)tick; (void)frame_num;
}
void PORT_MS_ABI port_control_log_cutscene_end(int scene, unsigned int frames, unsigned int blended,
                                               unsigned int cut_snaps, unsigned int unblended,
                                               unsigned int duration_ms)
{
    (void)scene; (void)frames; (void)blended; (void)cut_snaps; (void)unblended; (void)duration_ms;
}
int PORT_MS_ABI port_control_take_hs(char *out_script, unsigned int out_cap)
{
    (void)out_script; (void)out_cap;
    return 0;
}
void PORT_MS_ABI port_control_complete_hs(int ok, const char *detail)
{
    (void)ok; (void)detail;
}

#endif
