#ifndef UDONGE_GAME_H
#define UDONGE_GAME_H

#include "input.h"

#define UDONGE_DATA_DIR "ux0:data/Interspecies Cave"

int  game_init(void);
void game_set_no_data(int folder_ok);
void game_log_boot(int have_data, int folder_ok);
void game_update(const Input *in, float dt);
int  game_uses_wall_clock(void);
void game_draw(void);
/* Flush the buffered preview log (no-ops in the release build). */
void game_log_flush(void);
void game_log_service(int idle_us);
/* Preview-build frame-time capture; a no-op in the release build. */
void game_perf_sample(float work_ms, float frame_ms);
int  game_wants_exit(void);

#endif
