#include <unistd.h>
#include "marrow/marrow.h"
#include "src/base.c"

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    const char* base = SDL_GetBasePath();
    if (base && chdir(base) != 0) mrw_debug("change base dir failed");

    bool success = true;
    if (success) success |= mem_init();
    if (success) upgrades_load(mem.stable);

    if (success) success |= game_init();
    if (success) success |= audio_init(mem.stable);
    if (success) success |= draw_init(mem.stable, mem.frame);
    return success ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* e)
{
    return game_on_event(e);
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    game_update();
    audio_tick();
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
    draw_destroy();
    game_destroy();
}
