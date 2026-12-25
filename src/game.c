#define BUGGIN_GAME
#include "base.c"

ENUM(GameState, u8)
{
    GameState_None = 0,
    GameState_Loading,
    GameState_Menu,
    GameState_Playing,
};

ENUM(PlayingState, u16)
{
    PlayingState_Starting = 0,
    PlayingState_Picking,
    PlayingState_Battle,
};

#define XAnchors \
X(lt, -0.5f, 0.5f)  X(mt, 0.0f, 0.5f)  X(rt, 0.5f, 0.5f)\
X(lm, -0.5f, 0.0f)  X(rm, 0.5f, 0.0f)\
X(lb, -0.5f, -0.5f)  X(mb, 0.0f, -0.5f)  X(rb, 0.5f, -0.5f)

#define X(name, ...) EntityHandle name;
STRUCT(ScreenRoot)
{
    EntityHandle mm;
    XAnchors
};
#undef X

#define XSettings X(music, "Music") X(sfx, "Sfx") X(fast_mode, "Fast mode") X(cheats, "Cheats")

#define X(name, ...) Setting_##name,
ENUM(Setting, u8) { XSettings Setting_Count };
#undef X

#define X(name, label) sstr(label),
str _setting_names[Setting_Count] = { XSettings };
#undef X

struct {
    bool in_background;
    GameState state;
    GameState next_state;
    EntityHandle fade;

    Scene scene;

    mrw_rng rng; // za mau use

    struct {
        str path;
        mrw_rng seed;
        u32 n_runs;
        u32 n_wins;
        BugType bug;
        bool settings[Setting_Count];
        bool unlocked_bugs[BugType_Count];
        bool seen_upgrades[MAX_UPGRADES];
        bool seen_weapons[WeaponType_Count];
        struct {
            bool active;
            bool picking;
            u32 battle_index;
            u32 n_wins;
            mrw_rng rng;
            Loadout player;
        } run;
    } save;

    struct {
        ScreenRoot root;
        EntityHandle logo;
        EntityHandle metamorph;
        f32 start_time;
    } loading;

    struct {
        ScreenRoot root;
        EntityHandle pages;
        i32 page;
        struct {
            ScreenRoot root;
            EntityHandle cards[BugType_Count];
        } collection;
        struct {
            ScreenRoot root;
            EntityHandle play_btn;
            EntityHandle arena;
        } battle;
        struct {
            ScreenRoot root;
            EntityHandle panel;
            EntityHandle header;
            EntityHandle toggles[Setting_Count];
        } settings;
        struct {
            EntityHandle bg;
            EntityHandle selected;
            EntityHandle icons[3];
        } tabs;
        f32 dragging_start_x;
        f32 dragging_root_world_x;
        FingerId finger;
    } menu;

    struct {
        PlayingState state;
        bool paused;
        EntityHandle pause_btn;
        struct {
            EntityHandle root;
            EntityHandle quit_btn;
        } pause;
        Sim sim;

        ScreenRoot root;
        EntityHandle sim_root;
        struct {
            EntityHandle root;
            EntityHandle enemy_items[MAX_UPGRADES];
            u32 n_enemy_items;
            EntityHandle player_items[MAX_UPGRADES];
            u32 n_player_items;
        } arena;
        EntityHandle sim_timer;
        EntityHandle countdown;
        f32 tick_accum;
        bool fast_mode;
        FingerId fast_mode_finger;
        SimInput input;

        struct {
            EntityHandle root;
            bool weapons;
            struct {
                UpgradeInfoId id;
                WeaponType weapon;
                EntityHandle box;
                EntityHandle item;
                EntityHandle description;
            } o[3];
        } upgrades;

        f32 start_timer;
        Loadout enemy;

        struct
        {
            EntityHandle root;
            EntityHandle bg;
            EntityHandle pad;
            FingerId finger;
        } dpad;
    } playing;
} game;

#define game_entity(handle) scene_get_entity(&game.scene, (handle))
#define game_create_entity(...) scene_create_entity(&game.scene, __VA_ARGS__)
#define game_text(...) text(mrw_format(mem.frame, __VA_ARGS__))

vec2s anchor_pos(EntityHandle anchor)
{
    return game_entity(anchor)->world.pos;
}

void entity_set_size(Entity* e, vec2s size)
{
    e->local.scale = vec2_div(size, sprite_size(e->sprite.id));
    entity_apply_local(e);
}

EntityHandle game_create_anchor(str name, EntityHandle parent, vec2s anchor)
{
    return game_create_entity(CT_Transform | CT_Anchor, .name = name,
        .parent = parent,
        .anchor = anchor,
        .local.pos = vec2_mul(draw_size(), anchor)
    );
}

ScreenRoot game_create_screen_root(str name, EntityHandle parent, vec2s anchor)
{
    ScreenRoot root = { 0 };
    root.mm = game_create_anchor(name, parent, anchor);

#define X(n, x, y) root.n = game_create_anchor(str(#n), root.mm, vec2_xy(x, y));
    XAnchors
#undef X

    return root;
}

void game_tick_dpad(void)
{
    f32 dpad_radius = entity_sprite_size(game_entity(game.playing.dpad.bg)).x * .5f;
    Entity* pad = game_entity(game.playing.dpad.pad);
    if (is_finger_down(&game.playing.dpad.finger, .at = pad->world.pos, .radius = dpad_radius))
    {
        finger_consume(game.playing.dpad.finger);
        pad->world.pos = finger_pos(game.playing.dpad.finger);
        entity_apply_world(pad);
        if (vec2_norm(pad->local.pos) > dpad_radius)
        {
            pad->local.pos = vec2_scale(vec2_normalize(pad->local.pos), dpad_radius);
            entity_apply_local(pad);
        }
    }
    else if (is_finger_down(&game.playing.dpad.finger, .at = anchor_pos(game.playing.root.mb), .wh = vec2_xy(draw_width(), 1000.0f)))
    {
        finger_consume(game.playing.dpad.finger);
        Entity* dpad = game_entity(game.playing.dpad.root);
        dpad->world.pos = finger_pos(game.playing.dpad.finger);
        entity_apply_world(dpad);
        mrw_debug("halo");
    }
    else {
        Entity* dpad = game_entity(game.playing.dpad.root);
        dpad->local.pos = vec2_y(250.0f);
        entity_apply_local(dpad);

        pad->local.pos = VEC2_ZERO;
        entity_apply_local(pad);
    }

    game.playing.input.move = vec2_normalize(pad->local.pos);
}

void game_tick_reels(void)
{
    if ((game.playing.fast_mode = is_finger_down(&game.playing.fast_mode_finger, .at = anchor_pos(game.playing.root.rm), .wh = vec2_xy(200.0f, draw_height()), .length = 0.5f)))
    {
        finger_consume(game.playing.fast_mode_finger);
    }
}

void game_fade_in(EntityHandle parent, f32 len, f32 delay)
{
    EntityHandle fade = game_create_entity(CT_Transform | CT_Sprite,
        .sprite = {.id = SPRITE_PIXEL, .tint = COLOR_BLACK, .layer = Layer_Fade },
        .parent = parent,
        .world.scale = vec2_splat(10000.0f)
    );

    tween_game(fade, sprite.opacity, 0.0f, len, EASE_OUT, Tween_Delete, .delay = delay);
}

EntityHandle game_fade_out(EntityHandle parent, f32 len, f32 delay)
{
    EntityHandle fade = game_create_entity(CT_Transform | CT_Sprite,
        .sprite = { .id = SPRITE_PIXEL, .tint = COLOR_BLACK, .opacity = 0.01f, .layer = Layer_Fade },
        .parent = parent,
        .world.scale = vec2_splat(10000.0f)
    );

    tween_game(fade, sprite.opacity, 1.0f, len, EASE_OUT, Tween_Delete, .delay = delay);
    return fade;
}

void game_transition(GameState state)
{
    game.next_state = state;
    game.fade = game_fade_out(game.scene.root, 0.5f, 0.0f);
}

void game_playing_tick_ui(void)
{
    {
        Entity* pause_btn = game_entity(game.playing.pause_btn);
        FingerId f = { 0 };
        if (is_finger_down(&f, .at = pause_btn->world.pos, .radius = entity_sprite_size(pause_btn).x))
        {
            finger_consume(f);

            game.playing.paused = !game.playing.paused;
        }
    }

    if (game.playing.paused)
    {
        Entity* quit_btn = game_entity(game.playing.pause.quit_btn);
        FingerId f;
        if (is_finger_pressed(&f, .at = quit_btn->world.pos, .wh = entity_sprite_size(quit_btn)))
            game_transition(GameState_Menu);
        return;
    }

    switch (game.playing.state)
    {
        case PlayingState_Starting:
        {
            game_tick_dpad();
            game_tick_reels();
        } break;

        case PlayingState_Picking:
        {
        } break;

        case PlayingState_Battle:
        {
            game_tick_dpad();
            game_tick_reels();
        } break;
    }
}

void game_init_loading(void)
{
    game.loading.root = game_create_screen_root(str("loading"), game.scene.root, VEC2_ZERO);

    game.loading.logo = game_create_entity(CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_BUGGIN____AROUND,
        .parent = game.loading.root.mm,
        .world.pos.y = 400.0f,
        .world.scale = VEC2_ONE,
    );

    game.loading.metamorph = game_create_entity(CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_THE_METAMORPH,
        .parent = game.loading.root.mm,
        .world.pos.y = -400.0f,
        .world.scale = VEC2_ONE,
    );

    tween_game(game.loading.logo, world.scale, ((vec2s){{ 1.1f, 1.1f }}), 1.0f, EASE_OUT_ELASTIC, Tween_Bounce | Tween_World, .repeat = -1);

    game_fade_in(game.loading.root.mm, 1.0f, 1.0f);

    game.loading.start_time = timer.game.time;
}

void game_init_menu_collection(void)
{
    for (i32 i = 0; i < BugType_Count; i++)
    {
        EntityHandle column = game_create_anchor(str("column"), game.menu.collection.root.mm, vec2_xy((i - 1) / 3.0f, 0.5f));

        EntityHandle card = game.menu.collection.cards[i] = game_create_entity(CT_Transform | CT_Sprite, .name = str("card"),
            .parent = column,
            .sprite = { .id = SPRITE_BUG_BORDER, .layer = Layer_Background1 },
            .local.pos.y = -544.0f
        );
        game_create_entity(CT_Transform | CT_Sprite, .name = str("bug"),
            .parent = card,
            .sprite = { .id = game.save.unlocked_bugs[i] ? bugs[i].body : SPRITE_HIDDEN_BUG, .layer = Layer_Background2 },
            .local.rot = game.save.unlocked_bugs[i] ? GLM_PI_2f : 0.0f
        );

        EntityHandle hidden_card = game_create_entity(CT_Transform | CT_Sprite, .name = str("hidden_card"),
            .parent = column,
            .sprite = { .id = SPRITE_BUG_BORDER, .layer = Layer_Background1 },
            .local.pos.y = -1062.0f
        );
        game_create_entity(CT_Transform | CT_Sprite, .name = str("hidden_bug"),
            .parent = hidden_card,
            .sprite = { .id = SPRITE_HIDDEN_BUG, .layer = Layer_Background2 }
        );
    }
}

void game_init_menu_settings(void)
{
    ScreenRoot* root = &game.menu.settings.root;

    game.menu.settings.panel = game_create_entity(CT_Transform | CT_Sprite, .name = str("panel"),
        .parent = root->mm,
        .sprite = { .id = SPRITE_PIXEL, .tint = RGB(0.93f, 0.93f, 0.93f), .layer = Layer_Background1 },
        .local.pos.y = -82.0f
    );

    game.menu.settings.header = game_create_entity(CT_Transform | CT_Sprite, .name = str("header"),
        .parent = root->mt,
        .sprite = { .id = SPRITE_PIXEL, .tint = RGB(0.85f, 0.85f, 0.85f), .layer = Layer_Background1 },
        .local.pos.y = -406.0f
    );

    game_create_entity(CT_Transform | CT_Sprite, .name = str("title"),
        .parent = root->mt,
        .sprite = { .id = SPRITE_SETTINGS, .layer = Layer_Background2 },
        .local.pos.y = -406.0f
    );

    for (u32 i = 0; i < Setting_Count; i++)
    {
        f32 y = -672.0f - i * 262.0f;

        game_create_entity(CT_Transform | CT_Text, .name = str("label"),
            .parent = root->lt,
            .text = { .s = _setting_names[i], .size = 142.0f, .tint = RGB(0.23f, 0.28f, 0.34f), .layer = Layer_Background2 },
            .local.pos = vec2_xy(178.0f, y - 27.0f)
        );

        game.menu.settings.toggles[i] = game_create_entity(CT_Transform | CT_Sprite, .name = str("toggle"),
            .parent = root->rt,
            .sprite = { .id = SPRITE_SETTINGS_OFF, .layer = Layer_Background2 },
            .local.pos = vec2_xy(-226.0f, y)
        );
    }
}

void game_init_menu_tabs(void)
{
    game.menu.tabs.bg = game_create_entity(CT_Transform | CT_Sprite, .name = str("tab_bg"),
        .parent = game.menu.root.mb,
        .sprite = { .id = SPRITE_TAB_BG, .layer = Layer_TabBar },
        .local.pos.y = 126.0f
    );

    game.menu.tabs.selected = game_create_entity(CT_Transform | CT_Sprite, .name = str("tab_selected"),
        .parent = game.menu.root.mb,
        .sprite = { .id = SPRITE_TAB_SELECTED_BG, .layer = Layer_TabSelected },
        .local.pos.y = 126.0f
    );

    SpriteId icons[3] = { SPRITE_HIDDEN_BUG, SPRITE_TAB_BATTLE, SPRITE_TAB_SETTINGS };
    array_for_each_i(icons, i)
    {
        EntityHandle tab = game_create_anchor(str("tab"), game.menu.root.mm, vec2_xy(((i32)i - 1) / 3.0f, -0.5f));
        game.menu.tabs.icons[i] = game_create_entity(CT_Transform | CT_Sprite, .name = str("tab_icon"),
            .parent = tab,
            .sprite = { .id = icons[i], .layer = Layer_Ui },
            .local.pos.y = 175.0f
        );
    }
}

void game_init_menu(void)
{
    game.menu.root = game_create_screen_root(str("menu"), game.scene.root, VEC2_ZERO);
    game.menu.pages = game_create_entity(CT_Transform, .name = str("pages"), .parent = game.menu.root.mm);
    game.menu.collection.root = game_create_screen_root(str("collection"), game.menu.pages, vec2_x(-1.0f));
    game.menu.battle.root = game_create_screen_root(str("battle"), game.menu.pages, VEC2_ZERO);
    game.menu.settings.root = game_create_screen_root(str("settings"), game.menu.pages, vec2_x(1.0f));

    game.menu.battle.arena = game_create_entity(CT_Transform | CT_Sprite, .name = str("arena"),
        .parent = game.menu.battle.root.mm,
        .sprite.id = SPRITE_ARENA,
        .local.pos.y = 139.0f
    );

    game.menu.battle.play_btn = game_create_entity(CT_Transform | CT_Sprite, .name = str("play_btn"),
        .parent = game.menu.battle.root.mm,
        .sprite.id = SPRITE_ENTER,
        .local.pos.y = -538.0f
    );

    game_init_menu_collection();
    game_init_menu_settings();
    game_init_menu_tabs();

    game_create_entity(CT_Transform | CT_Sprite, .name = str("background"),
        .parent = game.menu.root.mm,
        .sprite = { .id = SPRITE_PIXEL, .tint = RGB(1.0f, 0.80f, 0.51f) },
        .local.scale = vec2_splat(10000.0f)
    );
}

f32 game_find_sim_mul(Scene* scene, f32 target_len, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng rng)
{
    f32 mul = 1.0f;
    for (u32 attempt = 0; attempt < 8; attempt++) {
        EntityHandle root = scene_create_entity(scene, CT_Transform, .name = str("uhh"));
        Sim sim = sim_create(scene, root, player, enemy, arena, rng, &game.rng, mul);
        sim.simulated = true;

        SimTickResult res = SimTickResult_None;
        while (res == SimTickResult_None) res = sim_tick(&sim, (SimInput){ 0 });
        scene_delete_entity(scene, root);

        if (res != SimTickResult_Timeout && fabsf(sim.time - target_len) <= 2.0f) break;
        mul *= target_len / sim.time;
        mrw_debug("finding sim mul attempt {} took {}, mul: {}", attempt, sim.time, mul);
    }
    return mul;
}

i32 game_loadout_free_weapon_slot(Loadout* l)
{
    for (u32 i = 0; i < bugs[l->bug].n_weapon_slots; i++)
        if (l->weapons[i] == WeaponType_None) return (i32)i;
    return -1;
}

Loadout game_loadout_for_battle(mrw_rng* rng, u32 battle_i)
{
    Loadout l = { .bug = (BugType)mrw_random_u32_to(rng, (u32)BugType_Count) };

    u32 picks = battle_i + 1;
    u32 weapon_picks = picks / 3;

    u32 n_weapons = min(1 + weapon_picks, bugs[l.bug].n_weapon_slots);
    for (u32 i = 0; i < n_weapons; i++)
        l.weapons[i] = (WeaponType)(WeaponType_None + 1 + mrw_random_u32_to(rng, WeaponType_Count - 1));

    u32 n_upgrades = picks - (n_weapons - 1);
    for (u32 i = 0; i < n_upgrades; i++)
        l.upgrades[l.n_upgrades++] = stats_pick_upgrade(stats_pick_rarity(rng), l.upgrades, l.n_upgrades, rng);

    return l;
}

void game_picking_pick_upgrades(mrw_rng* rng)
{
    game.playing.upgrades.weapons = (game.save.run.battle_index % 3 == 2) && (game_loadout_free_weapon_slot(&game.save.run.player) >= 0);

    if (game.playing.upgrades.weapons)
    {
        WeaponType prev[2] = { 0 };
        for (u32 i = 0; i < 2; i++)
        {
            Entity* box = game_entity(game.playing.upgrades.o[i].box);
            box->local.pos.x = i == 0 ? 200.0f : -200.0f;
            entity_apply_local(box);

            Entity* item = game_entity(game.playing.upgrades.o[i].item);
            WeaponType id = stats_pick_weapon((WeaponTypeSlice)slice_to(prev, i), rng);
            prev[i] = game.playing.upgrades.o[i].weapon = id;
            game.save.seen_weapons[id] = true;
            item->sprite.id = weapons[id].sprite;
        }

        entity_enable(game_entity(game.playing.upgrades.o[2].box), CT_Hidden);
    }
    else
    {
        for (i32 i = 0; i < 3; i++)
        {
            Entity* box = game_entity(game.playing.upgrades.o[i].box);
            entity_disable(box, CT_Hidden);
            box->local.pos.x = (i - 1) * 350.0f;
            entity_apply_local(box);

            Entity* item = game_entity(game.playing.upgrades.o[i].item);
            game.playing.upgrades.o[i].id = stats_pick_upgrade(stats_pick_rarity(rng), game.save.run.player.upgrades, game.save.run.player.n_upgrades, rng);
            game.save.seen_upgrades[game.playing.upgrades.o[i].id] = true;
            item->sprite.id = SPRITE_ITEM1;
        }
    }
}

void game_playing_show_items(void)
{
    for (u32 i = 0; i < game.save.run.player.n_upgrades; i++)
    {
        game_entity(game.playing.arena.player_items[i])->sprite.id = SPRITE_ITEM1;
    }

    for (u32 i = 0; i < game.playing.enemy.n_upgrades; i++)
    {
        game_entity(game.playing.arena.enemy_items[i])->sprite.id = SPRITE_ITEM1;
    }
}

void game_save_bool_array(FILE* f, cstr key, bool* flags, str* names, u32 count)
{
    printfb(f, "\"{}\": [", key);
    bool any = false;
    for (u32 i = 0; i < count; i++)
    {
        if (!flags[i]) continue;
        if (any) printfb(f, ", ");
        printfb(f, "\"{}\"", names[i]);
        any = true;
    }
    printfb(f, "],\n");
}

void game_save_loadout(FILE* f, Loadout* l)
{
    printfb(f, "%{\"bug\": \"{}\", \"upgrades\": [", _bug_type_names[l->bug]);
    for (u32 i = 0; i < l->n_upgrades; i++)
    {
        if (i) printfb(f, ", ");
        printfb(f, "\"{}\"", _upgrade_names[l->upgrades[i]]);
    }
    printfb(f, "], \"weapons\": [");
    for (u32 i = 0; i < MAX_WEAPONS && l->weapons[i] != WeaponType_None; i++)
    {
        if (i) printfb(f, ", ");
        printfb(f, "\"{}\"", _weapon_type_names[l->weapons[i]]);
    }
    printfb(f, "]}");
}

void game_save(void)
{
    mrw_debug("SAVING");
    FILE* f = fopen(game.save.path.start, "wb");

    printfb(f, "%{\n\"seed\": {},\n\"n_runs\": {},\n\"n_wins\": {},\n", (i32)game.save.seed, game.save.n_runs, game.save.n_wins);
    printfb(f, "\"bug\": \"{}\",\n", _bug_type_names[game.save.bug]);
    game_save_bool_array(f, "settings", game.save.settings, _setting_names, Setting_Count);
    game_save_bool_array(f, "unlocked_bugs", game.save.unlocked_bugs, _bug_type_names, BugType_Count);
    game_save_bool_array(f, "seen_upgrades", game.save.seen_upgrades, _upgrade_names, n_upgrades);
    game_save_bool_array(f, "seen_weapons", game.save.seen_weapons, _weapon_type_names, WeaponType_Count);

    printfb(f, "\"run\": %{\n\"active\": {},\n\"picking\": {},\n", (i32)game.save.run.active, (i32)game.save.run.picking);
    printfb(f, "\"battle_index\": {},\n\"rng\": {},\n\"player\": ", game.save.run.battle_index, (i32)game.save.run.rng);
    game_save_loadout(f, &game.save.run.player);
    printfb(f, "\n}\n}\n");

    fclose(f);
}

void game_playing_set_state(PlayingState state)
{
    game.playing.state = state;

    mrw_rng rng = game.save.run.rng;
    game.playing.enemy = game_loadout_for_battle(&rng, game.save.run.battle_index);

    switch (state)
    {
        case PlayingState_Starting: {
            game.save.run.picking = false;

            game_playing_show_items();

            if (game.playing.sim_root.valid) scene_delete_entity(&game.scene, game.playing.sim_root);
            game.playing.sim_root = game_create_entity(CT_Transform, .parent = game.playing.root.mm, .name = str("sim"));

            f32 mul = game_find_sim_mul(&game.scene, 20.0f, game.save.run.player, game.playing.enemy, game.playing.arena.root, rng);

            game.playing.sim = sim_create(
                &game.scene,
                game.playing.sim_root,
                game.save.run.player,
                game.playing.enemy,
                game.playing.arena.root,
                rng,
                &game.rng,
                mul
            );

            entity_disable(game_entity(game.playing.dpad.root), CT_Hidden);

            Entity* countdown = game_entity(game.playing.countdown);
            countdown->text.size = FONT_SIZE * 10.0f;
            entity_disable(countdown, CT_Hidden);
            game.playing.start_timer = 3.0f;
            tween_game(game.playing.countdown, text.size, FONT_SIZE, 1.0f, EASE_IN, Tween_World, .repeat = 3);
        } break;
        case PlayingState_Picking: {
            game.save.run.picking = true;

            entity_enable(game_entity(game.playing.dpad.root), CT_Hidden);
            entity_disable(game_entity(game.playing.upgrades.root), CT_Hidden);

            game_picking_pick_upgrades(&rng);
            game_playing_show_items();
            // show enemy somewher

            Entity* root = game_entity(game.playing.upgrades.root);
            root->local.pos.y = 0;
            entity_apply_local(root);
        } break;
        case PlayingState_Battle: {
            game.playing.tick_accum = 0.0f;
            game.playing.input = (SimInput){ 0 };
            entity_disable(game_entity(game.playing.sim_timer), CT_Hidden);
        } break;
    }

    game_save();
}

void game_init_playing(void)
{
    game.save.run.active = true;
    game.playing.root = game_create_screen_root(str("playing"), game.scene.root, VEC2_ZERO);

    game.playing.pause_btn = game_create_entity(CT_Transform | CT_Sprite, .name = str("pause_btn"),
        .parent = game.playing.root.rt,
        .sprite = { .id = SPRITE_CANNON3, .layer = Layer_Ui },
        .local.pos = vec2_negate(sprite_size(SPRITE_CANNON3)),
        .local.scale = VEC2_ONE
    );

    game.playing.pause.root = game_create_entity(CT_Transform | CT_Hidden, .name = str("pause"), .parent = game.playing.root.mm);
    game_create_entity(CT_Transform | CT_Text, .name = str("pause_title"),
        .parent = game.playing.pause.root,
        .local.pos.y = 130.0f,
        .text = { .s = str("Paused"), .size = FONT_SIZE * 2.5f, .align = TextAlign_Center, .tint = RGB(0.23f, 0.28f, 0.34f), .layer = Layer_Pause }
    );
    game_create_entity(CT_Transform | CT_Text, .name = str("quit_text"),
        .parent = game.playing.pause.root,
        .local.pos.y = -130.0f,
        .text = { .s = str("Quit"), .size = FONT_SIZE * 1.5f, .align = TextAlign_Center, .layer = Layer_Pause }
    );
    game.playing.pause.quit_btn = game_create_entity(CT_Transform | CT_Sprite, .name = str("quit_btn"),
        .parent = game.playing.pause.root,
        .sprite = { .id = SPRITE_PIXEL, .tint = COLOR_RED, .layer = Layer_Pause },
        .local.pos.y = -130.0f
    );
    entity_set_size(game_entity(game.playing.pause.quit_btn), vec2_xy(500.0f, 180.0f));
    EntityHandle pause_bg = game_create_entity(CT_Transform | CT_Sprite, .name = str("pause_bg"),
        .parent = game.playing.pause.root,
        .sprite = { .id = SPRITE_PIXEL, .tint = RGB(0.93f, 0.93f, 0.93f), .layer = Layer_Pause }
    );
    entity_set_size(game_entity(pause_bg), vec2_xy(800.0f, 600.0f));

    {
        game.playing.arena.root = game_create_entity(CT_Transform | CT_Sprite, .name = str("stump"),
            .parent = game.playing.root.mm,
            .sprite = { .id = SPRITE_STUMP, .layer = Layer_Background2 }
        );

        for (u32 i = 0; i < sprites[SPRITE_STUMP].n_tags; i++)
        {
            SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STUMP].tags_i + i];
            if (t->tag == SpriteTag_leg) {
                game_create_entity(CT_Transform | CT_Sprite, .name = str("stump_leg"),
                    .parent = game.playing.arena.root,
                    .sprite.id = SPRITE_STUMP_LEG,
                    .local.pos = t->pos,
                    .local.rot = t->rot,
                    .sprite.layer = Layer_Background1
                );
            }
            else if (t->tag == SpriteTag_enemy_item_spawn)
            {
                game.playing.arena.enemy_items[game.playing.arena.n_enemy_items++] = game_create_entity(CT_Transform | CT_Sprite, .name = sstr("enemy_item_spawn"),
                    .parent = game.playing.arena.root,
                    .local = { .pos = t->pos, .rot = t->rot }
                );
            }
            else if (t->tag == SpriteTag_player_item_spawn)
            {
                game.playing.arena.player_items[game.playing.arena.n_player_items++] = game_create_entity(CT_Transform | CT_Sprite, .name = sstr("player_item_spawn"),
                    .parent = game.playing.arena.root,
                    .local = { .pos = t->pos, .rot = t->rot }
                );
            }
        }
    }

    {
        game.playing.dpad.root = game_create_entity(CT_Transform, .name = str("dpad"),
            .parent = game.playing.root.mb,
            .sprite.layer = Layer_Ui,
            .local = { .pos = vec2_y(250.0f), .scale = VEC2_ONE }
        );

        game.playing.dpad.bg = game_create_entity(CT_Transform | CT_Sprite, .name = str("dpad_bg"),
            .parent = game.playing.dpad.root,
            .sprite.id = SPRITE_DPAD_BG
        );
        game.playing.dpad.pad = game_create_entity(CT_Transform | CT_Sprite, .name = str("dpad_pad"),
            .parent = game.playing.dpad.root,
            .sprite.id = SPRITE_DPAD_PAD
        );
    }

    game.playing.upgrades.root = game_create_entity(CT_Transform | CT_Hidden, .name = str("upgrades"),
        .parent = game.playing.root.mm,
        .world.pos.y = -draw_height() - 500,
        .world.scale = VEC2_ONE
    );

    for (i32 i = 0; i < 3; i++)
    {
        EntityHandle box = game.playing.upgrades.o[i].box = game_create_entity(CT_Transform | CT_Sprite, .name = str("upgrade"),
            .parent = game.playing.upgrades.root,
            .sprite.id = SPRITE_ITEMBOX,
            .sprite.layer = Layer_Ui,
            .local.pos.x = (i - 1) * 350
        );
        game.playing.upgrades.o[i].item = game_create_entity(CT_Transform | CT_Sprite, .name = str("upgrade_item"),
            .parent = box,
            .local.pos = sprite_get_tag_pos(SPRITE_ITEMBOX, SpriteTag_item)
        );
        game.playing.upgrades.o[i].description = game_create_entity(CT_Transform | CT_Text, .name = str("upgrade_description"),
            .parent = box,
            .local.pos = sprite_get_tag_pos(SPRITE_ITEMBOX, SpriteTag_description)
        );
    }

    game.playing.sim_timer = game_create_entity(CT_Transform | CT_Text, .name = str("sim_timer"),
        .parent = game.playing.root.mt,
        .local.pos.y = -200.0f,
        .local.scale = VEC2_ONE,
        .text.size = FONT_SIZE * 2.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Ui
    );

    game.playing.countdown = game_create_entity(CT_Transform | CT_Text | CT_Hidden, .name = str("countdown"),
        .parent = game.playing.root.mm,
        .text.size = FONT_SIZE * 4.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Ui
    );

    game_playing_set_state(game.save.run.picking ? PlayingState_Picking : PlayingState_Starting);
}

void game_init_state(GameState state)
{
    switch (game.state) {
        case GameState_Loading:
            scene_delete_entity(&game.scene, game.loading.root.mm);
            buf_set(&game.loading, 0, sizeof(game.loading));
            break;
        case GameState_Menu:
            scene_delete_entity(&game.scene, game.menu.root.mm);
            buf_set(&game.menu, 0, sizeof(game.menu));
            break;
        case GameState_Playing:
            game.save.run.active = false;
            scene_delete_entity(&game.scene, game.playing.root.mm);
            buf_set(&game.playing, 0, sizeof(game.playing));
            break;
    }

    game.state = state;

    switch (state)
    {
        case GameState_Loading: game_init_loading(); break;
        case GameState_Menu:    game_init_menu();    break;
        case GameState_Playing: game_init_playing(); break;
    }
}

void game_tick_loading(void)
{
    if (is_any_finger_down() || timer.game.time - game.loading.start_time > 3.5f)
    {
        game_transition(game.save.run.active ? GameState_Playing : GameState_Menu);
    }
}

void game_tick_menu_collection(void)
{
    for (u32 i = 0; i < BugType_Count; i++)
    {
        Entity* card = game_entity(game.menu.collection.cards[i]);
        FingerId f;
        if (game.save.unlocked_bugs[i] && is_finger_pressed(&f, .at = card->world.pos, .wh = sprite_size(SPRITE_BUG_BORDER)))
        {
            finger_consume(f);
            game.save.bug = i;
        }
        card->sprite.id = game.save.bug == i ? SPRITE_BUG_BORDER_ACTIVE : SPRITE_BUG_BORDER;
    }
}

void game_apply_settings(void)
{
    audio_layer_set_volume(AudioLayer_Music, game.save.settings[Setting_music] ? 1.0f : 0.0f);
    audio_layer_set_volume(AudioLayer_Sfx, game.save.settings[Setting_sfx] ? 1.0f : 0.0f);
    audio_layer_set_volume(AudioLayer_Ui, game.save.settings[Setting_sfx] ? 1.0f : 0.0f);
}

void game_tick_menu_settings(void)
{
    entity_set_size(game_entity(game.menu.settings.panel), vec2_xy(draw_width() - 104.0f, draw_height() - 862.0f));
    entity_set_size(game_entity(game.menu.settings.header), vec2_xy(draw_width() - 104.0f, 214.0f));

    for (u32 i = 0; i < Setting_Count; i++)
    {
        Entity* toggle = game_entity(game.menu.settings.toggles[i]);
        FingerId f;
        if (is_finger_pressed(&f, .at = toggle->world.pos, .wh = entity_sprite_size(toggle)))
        {
            finger_consume(f);
            game.save.settings[i] = !game.save.settings[i];
        }
        toggle->sprite.id = game.save.settings[i] ? SPRITE_SETTINGS_ON : SPRITE_SETTINGS_OFF;
    }
}

void game_tick_menu_tabs(void)
{
    f32 tab_width = draw_width() / 3.0f;

    entity_set_size(game_entity(game.menu.tabs.bg), vec2_xy(draw_width(), 251.0f));

    Entity* selected = game_entity(game.menu.tabs.selected);
    selected->local.pos.x = game_entity(game.menu.pages)->world.pos.x / -3.0f;
    entity_set_size(selected, vec2_xy(tab_width, 252.0f));

    array_for_each_i(game.menu.tabs.icons, i)
    {
        Entity* icon = game_entity(game.menu.tabs.icons[i]);
        FingerId f;
        if (is_finger_pressed(&f, .at = icon->world.pos, .wh = vec2_xy(tab_width, 350.0f)))
        {
            finger_consume(f);
            game.menu.page = (i32)i - 1;
        }
    }
}

void game_tick_menu(void)
{
    game_tick_menu_collection();
    game_tick_menu_settings();
    game_tick_menu_tabs();

    Entity* pages = game_entity(game.menu.pages);
    Entity* play_btn = game_entity(game.menu.battle.play_btn);
    FingerId f = { 0 };
    f32 w = draw_width();
    if (is_finger_down(&f, .at = play_btn->world.pos, .wh = sprite_size(play_btn->sprite.id)))
    {
        finger_consume(f);

        buf_set(&game.save.run, 0, sizeof(game.save.run));
        game.save.run.picking = true;
        game.save.run.rng = game.save.seed + game.save.n_runs++;
        game.save.run.player = (Loadout) { .bug = game.save.bug, .weapons = { WeaponType_Cannon1 } };

        game_transition(GameState_Playing);
    }
    else if (is_finger_down(&game.menu.finger, .wh = vec2_xy(draw_width(), draw_height())))
    {
        finger_consume(game.menu.finger);
        f32 finger_x = finger_pos(game.menu.finger).x;
        if (game.menu.dragging_start_x == 0.0f)
        {
            game.menu.dragging_start_x = pages->world.pos.x - finger_x;
        }
        else
        {
            pages->world.pos.x = clamp(finger_x + game.menu.dragging_start_x, -w, w);
            game.menu.page = -(i32)roundf(pages->world.pos.x / w);
            entity_apply_world(pages);
        }
    }
    else
    {
        game.menu.dragging_start_x = 0.0f;
        f32 target = -game.menu.page * w;
        pages->world.pos.x += (target - pages->world.pos.x) * (1.0f - expf(-timer.game.dt * 10.0f));
        entity_apply_world(pages);
    }
}

void game_tick_playing(void)
{
    game_playing_tick_ui();

    Entity* pause = game_entity(game.playing.pause.root);
    if (game.playing.paused) {
        entity_disable(pause, CT_Hidden);
        return;
    }
    entity_enable(pause, CT_Hidden);

    tweens_update(&tweens.game, &game.scene, timer.game.dt);

    switch (game.playing.state)
    {
        case PlayingState_Starting:
        {
            game.playing.start_timer -= timer.game.dt;
            Entity* countdown = game_entity(game.playing.countdown);
            countdown->text.s = mrw_format(mem.frame, "{}", ((i32)game.playing.start_timer + 1));
            if (game.playing.start_timer <= 0.0f)
            {
                entity_enable(countdown, CT_Hidden);
                game_playing_set_state(PlayingState_Battle);
            }
        } break;

        case PlayingState_Picking:
        {
            for (u32 i = 0; i < 3; i++)
            {
                Entity* box = game_entity(game.playing.upgrades.o[i].box);
                if (entity_has(box, CT_Hidden)) continue;

                Entity* description = game_entity(game.playing.upgrades.o[i].description);
                if (game.playing.upgrades.weapons)
                {
                    WeaponType w = game.playing.upgrades.o[i].weapon;
                    description->text.s = mrw_format(mem.frame, "{}\n{}", weapons[w].name, weapons[w].description);
                }
                else
                {
                    UpgradeInfo* upgrade = &upgrades[game.playing.upgrades.o[i].id];
                    description->text.s = mrw_format(mem.frame, "{}\n{}", upgrade->name, upgrade->description);
                }

                FingerId f;
                if (!is_finger_pressed(&f, .at = box->world.pos, .wh = entity_sprite_size(box)))
                    continue;

                if (game.playing.upgrades.weapons)
                    game.save.run.player.weapons[game_loadout_free_weapon_slot(&game.save.run.player)] = game.playing.upgrades.o[i].weapon;
                else
                    game.save.run.player.upgrades[game.save.run.player.n_upgrades++] = game.playing.upgrades.o[i].id;

                Entity* root = game_entity(game.playing.upgrades.root);
                entity_enable(root, CT_Hidden);
                game_playing_set_state(PlayingState_Starting);
                break;
            }
        } break;

        case PlayingState_Battle:
        {
            game.playing.tick_accum = min(game.playing.tick_accum + timer.game.dt, 10 * SIM_DT);
            while (game.playing.tick_accum >= SIM_DT) {
                game.playing.tick_accum -= SIM_DT;
                u32 tick_rate = game.playing.fast_mode ? 10 : 1;
                SimTickResult res = 0;
                for (u32 i = 0; i < tick_rate; i++)
                {
                    res = sim_tick(&game.playing.sim, game.playing.input);
                    if (res != SimTickResult_None) break;
                    Entity* timer = game_entity(game.playing.sim_timer);
                    timer->text.s = mrw_format(mem.frame, "{}", (i32)(30.0f - game.playing.sim.time));

                    for (u32 j = 0; j < game.save.run.player.n_upgrades; j++)
                    {
                        if (game.playing.sim.player.upgrades[j].last_tick != game.playing.sim.ticks) continue;
                        EntityHandle h = game.playing.arena.player_items[j];
                        game_entity(h)->local.scale = VEC2_ONE;
                        tween_game_clear(h);
                        tween_game(h, local.scale, (vec2_xy(2.0f, 2.0f)), .1f, EASE_LINEAR, Tween_Local | Tween_Bounce, .repeat = 1);
                    }

                    for (u32 j = 0; j < game.playing.enemy.n_upgrades; j++)
                    {
                        if (game.playing.sim.enemy.upgrades[j].last_tick != game.playing.sim.ticks) continue;
                        EntityHandle h = game.playing.arena.enemy_items[j];
                        game_entity(h)->local.scale = VEC2_ONE;
                        tween_game_clear(h);
                        tween_game(h, local.scale, (vec2_xy(2.0f, 2.0f)), .1f, EASE_LINEAR, Tween_Local | Tween_Bounce, .repeat = 1);
                    }
                }

                if (res != SimTickResult_None)
                {
                    entity_enable(game_entity(game.playing.sim_timer), CT_Hidden);
                    if (res == SimTickResult_Win) game.save.run.n_wins++;
                    game.save.run.battle_index++;

                    if (game.save.run.n_wins >= 10 || game.save.run.battle_index >= 15) {
                        game_transition(GameState_Menu);
                        break;
                    }

                    game.save.run.rng = pcg_hash(&game.save.run.rng);
                    game_playing_set_state(PlayingState_Picking);
                    break;
                }
            }
        } break;
    }
}

void game_tick(void)
{
    game_apply_settings();

    if (game.next_state)
    {
        tweens_update(&tweens.game, &game.scene, timer.game.dt);
        if (!game_entity(game.fade))
        {
            game_init_state(game.next_state);
            game.next_state = GameState_None;
            game_fade_in(game.scene.root, 0.5f, 0.0f);
        }
        return;
    }

    switch(game.state)
    {
        case GameState_Loading:
            tweens_update(&tweens.game, &game.scene, timer.game.dt);
            game_tick_loading();
            break;
        case GameState_Menu:
            tweens_update(&tweens.game, &game.scene, timer.game.dt);
            game_tick_menu();
            break;
        case GameState_Playing:
            game_tick_playing();
            break;
    }
}

void game_update(void)
{
    if (game.in_background || !draw_is_ready()  || !audio_is_ready()) return;

    mrw_bump_reset(&mem._frame);

    draw.scaling = 2.0f;
    draw_set_size(1179 / 2, 2556 /2);

    RIPPLE( FORM( .width = FROM_CHILD, .height = FROM_CHILD), RECT( .color = RIPPLE_RGBA(0x2e2e2ebf), .radiusBR = .15f ) )
    {
        game_text("fps: {}", timer.game.avg_fps);
        if (button(str("print tree"))) scene_print_tree(scene_root(&game.scene), 0);

        game_tick();
    }

    draw_scene(&game.scene, timer.game.time);

    time_update_game();
}

void game_load_bool_array(JsonObject json, bool* flags, str* names, u32 count)
{
    for (JsonObject c = json_first(json); c.val.type; c = json_next(c))
    {
        u32 i = _name_index(c.val.string, names, count);
        if (i < count) flags[i] = true;
    }
}

Loadout game_load_loadout(JsonObject json)
{
    Loadout l = { .bug = _name_index(json_find(json, str("bug")).val.string, _bug_type_names, BugType_Count) };

    for (JsonObject c = json_first(json_find(json, str("upgrades"))); c.val.type; c = json_next(c))
    {
        u32 i = _name_index(c.val.string, _upgrade_names, n_upgrades);
        if (i < n_upgrades) l.upgrades[l.n_upgrades++] = i;
    }

    u32 n_weapons = 0;
    for (JsonObject c = json_first(json_find(json, str("weapons"))); c.val.type; c = json_next(c))
    {
        u32 i = _name_index(c.val.string, _weapon_type_names, WeaponType_Count);
        if (i < WeaponType_Count) l.weapons[n_weapons++] = i;
    }

    return l;
}

void game_load(void)
{
    mrw_debug("LOADING");
    u8Slice file = read_file(game.save.path.start, mem.frame);
    JsonObject json = json_parse((str)slice((char*)file.start, (char*)file.end));

    game.save.seed = json_find(json, str("seed")).val.integer;
    game.save.n_runs = json_find(json, str("n_runs")).val.integer;
    game.save.n_wins = json_find(json, str("n_wins")).val.integer;
    game.save.bug = _name_index(json_find(json, str("bug")).val.string, _bug_type_names, BugType_Count);
    game_load_bool_array(json_find(json, str("settings")), game.save.settings, _setting_names, Setting_Count);
    game_load_bool_array(json_find(json, str("unlocked_bugs")), game.save.unlocked_bugs, _bug_type_names, BugType_Count);
    game_load_bool_array(json_find(json, str("seen_upgrades")), game.save.seen_upgrades, _upgrade_names, n_upgrades);
    game_load_bool_array(json_find(json, str("seen_weapons")), game.save.seen_weapons, _weapon_type_names, WeaponType_Count);

    JsonObject run = json_find(json, str("run"));
    game.save.run.active = json_find(run, str("active")).val.integer;
    game.save.run.picking = json_find(run, str("picking")).val.integer;
    game.save.run.battle_index = json_find(run, str("battle_index")).val.integer;
    game.save.run.rng = json_find(run, str("rng")).val.integer;
    game.save.run.player = game_load_loadout(json_find(run, str("player")));
}

void game_destroy(void)
{
    game_save();
}

static vec2s window_to_draw(f32 x, f32 y)
{
    vec2s size = draw_size();
    return (vec2s){{ x * draw.scaling - size.x * 0.5f, size.y * 0.5f - y * draw.scaling }};
}

SDL_AppResult game_on_event(SDL_Event* e)
{
    switch (e->type) {
        case SDL_EVENT_QUIT: return SDL_APP_SUCCESS;
        case SDL_EVENT_WILL_ENTER_BACKGROUND: {
            game.in_background = true;
            game_save();
            if (draw.surface.h.valid)
                reni_release_surface(draw.reni, draw.surface);
            draw.surface = (ReniSurface){ 0 };
            audio_suspend();
        } break;
        case SDL_EVENT_DID_ENTER_FOREGROUND: {
            game.in_background = false;
            audio_resume();
        } break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            bool down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            ripple_on_mouse_event(&input.ripple, (RippleMouseEvent){
                .type = down ? RippleEventType_MousePress : RippleEventType_MouseRelease,
                .button = 0, .x = e->button.x, .y = e->button.y
            });
            if (e->button.which == SDL_TOUCH_MOUSEID) break;
            vec2s p = window_to_draw(e->button.x, e->button.y);
            input_on_finger(1, p.x, p.y, down, false);
        } break;

        case SDL_EVENT_MOUSE_MOTION: {
            ripple_on_mouse_event(&input.ripple, (RippleMouseEvent){
                .type = RippleEventType_MouseMove,
                .button = 0, .x = e->motion.x, .y = e->motion.y
            });
            if (e->motion.which == SDL_TOUCH_MOUSEID) break;
            vec2s p = window_to_draw(e->motion.x, e->motion.y);
            input_on_finger(1, p.x, p.y, false, true);
        } break;

        case SDL_EVENT_WINDOW_MOUSE_LEAVE: {
            f32 mx, my;
            if (SDL_GetMouseState(&mx, &my) & SDL_BUTTON_LMASK)
            {
                ripple_on_mouse_event(&input.ripple, (RippleMouseEvent){
                    .type = RippleEventType_MouseRelease,
                    .button = 0, .x = mx, .y = my
                });
            }
            input_on_finger(1, 0.f, 0.f, false, false);
        } break;

        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            vec2s size = draw_size();
            input_on_finger(e->tfinger.fingerID,
                (e->tfinger.x - 0.5f) * size.x,
                (0.5f - e->tfinger.y) * size.y,
                e->type == SDL_EVENT_FINGER_DOWN,
                e->type == SDL_EVENT_FINGER_MOTION);
        } break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {

        } break;

        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
            f32 w = (f32)e->window.data1 * draw.scaling;
            f32 h = (f32)e->window.data2 * draw.scaling;
            EntityIter iter = { .include = CT_Anchor };
            while (scene_next_entity(&game.scene, &iter))
            {
                Entity* entity = iter.entity;
                entity->local.pos = (vec2s){{ w * entity->anchor.x, h * entity->anchor.y }};
                entity_apply_local(entity);
            }
        } break;

        default: break;
    }
    return SDL_APP_CONTINUE;
}

void game_init_save(void)
{
    SDL_Time now;
    SDL_GetCurrentTime(&now);
    game.save.seed = (mrw_rng)now;

    game.save.settings[Setting_music] = true;
    game.save.settings[Setting_sfx] = true;

    array_for_each_i(game.save.unlocked_bugs, i) game.save.unlocked_bugs[i] = true;
}

bool game_init(void)
{
    game.scene = scene_new(mem.stable);
    scene_root(&game.scene)->scene = &game.scene;

    char* dir = SDL_GetPrefPath(nullptr, "buggin");
    game.save.path = mrw_format(mem.frame, "{}save.json\0", dir);
    SDL_free(dir);
    fopen(game.save.path.start, "r") ? game_load() : game_init_save();

    game_init_state(GameState_Loading);

    time_update_game();

    return true;
}
