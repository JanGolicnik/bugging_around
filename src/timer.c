#define BUGGIN_TIMER
#include "base.c"

struct {
    struct {
        u64 tick;
        f32 time;
        f32 dt;
        f32 dt_accum;
        u32 dt_n_samples;

        f32 avg_fps;
    } game;
} timer;

void time_update_game(void)
{
    f32 now = (f32)SDL_GetTicksNS() / 1000000000.0f;
    timer.game.dt = now - timer.game.time;
    timer.game.dt_accum += timer.game.dt;
    timer.game.dt_n_samples += 1;
    if (timer.game.dt_accum > 1.0f) {
        timer.game.avg_fps = (f32)timer.game.dt_n_samples / timer.game.dt_accum;
        timer.game.dt_n_samples = 0;
        timer.game.dt_accum -= 1.0f;
    }
    timer.game.time = now;
    timer.game.tick++;
}
