/* SP1 Marble Maze overlay (dic101/puck-lab#18).
 * Hosts vendored Tilt-a-tron Marble Maze behind tat_shim inside an LVGL
 * fullscreen overlay with 40px top/bottom HUD bars and a 368x368 circular
 * playfield at y=40..407. */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LVGL task only. */
void sp1_maze_open(void);
void sp1_pindrop_open(void);
void sp1_echo_open(void);
void sp1_jump_open(void);
void sp1_breakout_open(void);
void sp1_maze_close(void);
void sp1_maze_poll_exit(void);

/* Safe from any task (atomics). */
bool sp1_maze_is_open(void);
bool sp1_maze_keep_awake(void);
void sp1_maze_request_exit(void);
void sp1_maze_pwr_click(void);

#ifdef __cplusplus
}
#endif
