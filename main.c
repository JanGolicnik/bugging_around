#include <unistd.h>
#include "marrow/marrow.h"
#include "src/base.c"

struct {
  bool headless;
  Headlessheadless_config headless_config;
} args;

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    const char* base = SDL_GetBasePath();
    if (base && chdir(base) != 0) mrw_debug("change base dir failed");

    for (i32 i = 1; i < argc; i++)
    {
        char* next = argv[i + 1];
        if (c_str_eq(argv[i], "--headless")) { args.headless = true; }
        else if (c_str_eq(argv[i], "--ticks")) { args.headless_config.ticks = str_parse_i32(str(next)); i++; }
        else if (c_str_eq(argv[i], "--n_runs")) { args.headless_config.n_runs = str_parse_i32(str(next)); i++; }
        else if (c_str_eq(argv[i], "--seed")) { args.headless_config.seed = str_parse_i32(str(next)); i++; }
    }

    bool success = true;
    if (success) success |= mem_init();
    if (success) upgrades_load(mem.stable);

    if (args.headless)
    {
        headless_run(args.headless_config);
        return SDL_APP_SUCCESS;
    }

    if (success) success |= game_init();
    if (success) success |= audio_init(mem.stable);
    if (success) success |= draw_init(mem.stable, mem.frame);
    return success ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* e)
{
    if (args.headless) return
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
