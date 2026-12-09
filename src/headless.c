#define BUGGIN_HEADLESS
#include "base.c"

STRUCT(HeadlessConfig)
{
    u32 max_ticks;
    u32 n_runs;
    u32 seed;
};

STRUCT(BattleData)
{
    bool win;
    f32 length;
    u32 hp_diff; // (player.hp / player.max_hp) - (enemy.hp / enemy.max_hp)
    struct {
        Stats stats;
        Loadout loadout;
    } player, enemy;
};

STRUCT(RunData)
{
    u32 n_battles;
    BattleData battles[30];
};

void headless_initial_upgrades(Loadout* loadout, HeadlessConfig* config)
{
    return;
}

Loadout headless_loadout_for_battle(HeadlessConfig* config, u32 i)
{
    return;
}

void headless_run(HeadlessConfig config)
{
    RunData* runs = mrw_alloc_n(mem.stable, RunData, config.n_runs);
    for (u32 run_i = 0; run_i < config.n_runs; run_i++)
    {
        RunData* run_data = runs[run_i];
        Loadout player = { .base = BugType_Stinkbug };
        pick_initial_upgrades(&player, &config);
        u32 wins = 0;
        i32 hp = 50;
        while (wins < 10 && hp > 0)
        {
            Loadout enemy = headless_loadout_for_battle(&config, runs->n_battles);

            Sim sim = sim_create(scene, root, player, enemy, arena, rng);
            SimTickResult res = SimTickResult_None;
            while (res == SimTickResult_None && timer.sim.tick < config.max_ticks)
            {
                mrw_bump_reset(&mem._frame);
                sim_tick(&sim, (SimInput){ 0 });
                if (res == SimTickResult_Win || res == SimTickResult_Lose)
                {
                }
            }
            if (SimTickResult_Win) win++;
            else hp -= enemy.n_upgrades;
            // save battle
        }
        // save run
    }
}
