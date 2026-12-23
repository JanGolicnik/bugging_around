#define BUGGIN_HEADLESS
#include "base.c"

#define HEADLESS_COUNT(a) (sizeof(a) / sizeof((a)[0]))

STRUCT(HeadlessConfig)
{
    u32 n_runs;
    u32 seed;
    mrw_rng rng;
    str output;
};

STRUCT(BattleData)
{
    f32 length_seconds;
    f32 hp_diff; // (player.hp / player.max_hp) - (enemy.hp / enemy.max_hp)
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

Loadout headless_base_loadout(void)
{
    return (Loadout){ .bug = BugType_Stinkbug, .weapons = { WeaponType_Cannon1 } };
}

void headless_initial_upgrades(Loadout* loadout, HeadlessConfig* config)
{
    UpgradeInfoId chosen[3] = { 0 };
    for (u32 i = 0; i < 3; i++)
    {
        chosen[i] = loadout->upgrades[loadout->n_upgrades++] = stats_pick_upgrade(stats_pick_rarity(&config->rng), chosen, i, &config->rng);
    }
}

Loadout headless_loadout_for_battle(HeadlessConfig* config, u32 battle_i)
{
    Loadout loadout = headless_base_loadout();
    headless_initial_upgrades(&loadout, config);
    for (u32 i = 0; i < battle_i; i++)
        loadout.upgrades[loadout.n_upgrades++] = stats_pick_upgrade(stats_pick_rarity(&config->rng), loadout.upgrades, loadout.n_upgrades, &config->rng);
    return loadout;
}

void headless_print_stats(FILE* f, Stats* s)
{
    printfb(f, "%{");
    for (u32 i = 0; i < Stat_Count; i++)
    {
        if (i) printfb(f, ", ");
        printfb(f, "\"{}\": {}", _stat_names[i], s->v[i]);
    }
    printfb(f, "}");
}

void headless_print_side(FILE* f, Stats* stats, Loadout* loadout)
{
    printfb(f, "%{\"bug\": \"{}\", \"stats\": ", _bug_type_names[loadout->bug]);
    headless_print_stats(f, stats);

    printfb(f, ", \"weapons\": [");
    bool any = false;
    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        WeaponType w = loadout->weapons[i];
        if (w == WeaponType_None || w >= WeaponType_Count) continue;
        if (any) printfb(f, ", ");
        printfb(f, "\"{}\"", _weapon_type_names[w]);
        any = true;
    }

    printfb(f, "], \"upgrades\": [");
    for (u32 i = 0; i < loadout->n_upgrades; i++)
    {
        if (i) printfb(f, ", ");
        printfb(f, "\"{}\"", upgrades[loadout->upgrades[i]].name);
    }
    printfb(f, "]}");
}

void headless_run(HeadlessConfig config)
{
    config.rng = config.seed;

    Scene scene = scene_new(mem.stable);
    scene_root(&scene)->scene = &scene;
    EntityHandle arena = scene_create_entity(&scene, CT_Transform | CT_Sprite, .name = str("stump"),
        .sprite.id = SPRITE_STUMP
    );

    FILE* f = fopen(config.output.start, "wb");
    if (!f) mrw_abort("cannot open output.json");
    printfb(f, "%{\n\"seed\": {},\n\"runs\": [", config.seed);

    mrw_rng rng = config.rng;
    for (u32 run_i = 0; run_i < config.n_runs; run_i++)
    {
        RunData run = { 0 };
        Loadout player = headless_base_loadout();
        u32 wins = 0;
        i32 hp = 50;

        while (wins < 10 && hp > 0 && run.n_battles < HEADLESS_COUNT(run.battles))
        {
            u32 battle_i = run.n_battles++;
            if (battle_i == 0) headless_initial_upgrades(&player, &config);
            else player.upgrades[player.n_upgrades++] = stats_pick_upgrade(stats_pick_rarity(&config.rng), player.upgrades, player.n_upgrades, &config.rng);

            Loadout enemy = headless_loadout_for_battle(&config, battle_i);

            EntityHandle battle_root = scene_create_entity(&scene, CT_Transform, .name = str("battle"));

            Sim sim = sim_create(&scene, battle_root, player, enemy, arena, config.rng, &rng, 1.0f);
            sim.simulated = true;

            SimTickResult result = SimTickResult_None;
            while (result == SimTickResult_None)
            {
                mrw_bump_reset(&mem._frame);
                result = sim_tick(&sim, (SimInput){ 0 });
            }

            BattleData* battle = &run.battles[battle_i];
            battle->length_seconds = sim.time;
            battle->hp_diff = (sim.player.hp / sim.player.stats.max_hp) - (sim.enemy.hp / sim.enemy.stats.max_hp);
            battle->player.stats = sim.player.stats;
            battle->player.loadout = player;
            battle->enemy.stats = sim.enemy.stats;
            battle->enemy.loadout = enemy;

            if (battle->hp_diff > 0.0f) wins++;
            else hp -= (i32)enemy.n_upgrades * 2;

            scene_delete_entity(&scene, battle_root);
        }

        mrw_debug("n entities: {}", scene.entities.n_items);

        if (run_i != 0) printfb(f, ",");
        printfb(f, "\n  [");
        for (u32 battle_i = 0; battle_i < run.n_battles; battle_i++)
        {
            BattleData* b = &run.battles[battle_i];
            if (battle_i) printfb(f, ",");
            printfb(f, "\n    %{\"length_seconds\": {}, \"hp_diff\": {}, \"player\": ", b->length_seconds, b->hp_diff);
            headless_print_side(f, &b->player.stats, &b->player.loadout);
            printfb(f, ", \"enemy\": ");
            headless_print_side(f, &b->enemy.stats, &b->enemy.loadout);
            printfb(f, "}");
        }
        printfb(f, "\n  ]");
    }

    printfb(f, "\n]\n}\n");
    fclose(f);
}
