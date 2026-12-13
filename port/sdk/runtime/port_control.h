// port/sdk/runtime: local-only diagnostic control channel and structured session logging.
//
// Off unless HALO3_CONTROL=1 (or HALO3_CONTROL_SOCKET=<path>). Listens on a 0600 Unix domain socket
// ($XDG_RUNTIME_DIR/halo3-control.sock by default) polled non-blockingly on Present, so it never
// blocks a frame. All functions called from game code (source/, port/app/features/) use PORT_MS_ABI
// and fixed-width int/unsigned int parameters (never long, which differs between Win64 and Linux64).
#ifndef PORT_RUNTIME_CONTROL_H
#define PORT_RUNTIME_CONTROL_H

#include "port_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// Host-side lifecycle (entry_linux.c)
void port_control_log_build(void);
void port_control_init(void);
void port_control_shutdown(void);

// Host-side Present hook (vulkan_device.cpp, render thread)
void port_control_poll_present(unsigned int presented_frames, unsigned int width, unsigned int height);
int port_control_frame_pending(char *out_path, unsigned int out_cap);
void port_control_frame_complete(int ok, unsigned int width, unsigned int height, unsigned int frame_num);

// Game-side hooks (Win64 MS ABI; safe to call from source/ and port/app/features/)
void PORT_MS_ABI port_control_log_map_start(int map_id, const char *scenario_path, int game_mode,
                                            int local_players, int insertion_point, int difficulty);
void PORT_MS_ABI port_control_update_frame(int tick, int paused, int in_cutscene,
                                           int cutscene_scene, int cutscene_shot);
void PORT_MS_ABI port_control_log_cutscene_start(int scene, int shot, int tick, unsigned int frame_num);
void PORT_MS_ABI port_control_log_cutscene_end(int scene, unsigned int frames, unsigned int blended,
                                               unsigned int cut_snaps, unsigned int unblended,
                                               unsigned int duration_ms);
int PORT_MS_ABI port_control_take_hs(char *out_script, unsigned int out_cap);
void PORT_MS_ABI port_control_complete_hs(int ok, const char *detail);

#ifdef __cplusplus
}
#endif

#endif // PORT_RUNTIME_CONTROL_H
