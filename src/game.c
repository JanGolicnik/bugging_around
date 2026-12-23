#define BUGGIN_GAME
#include "base.c"

#define MAX_SCENES 10

ENUM(GameState, u8)
{
    GameState_Loading = 0,
    GameState_Menu,
    GameState_Playing,
};

ENUM(PlayingState, u16)
{
    PlayingState_Starting = 0,
    PlayingState_Picking,
    PlayingState_Battle,
};

STRUCT(ScreenRoot)
{
    EntityHandle root;
    EntityHandle anchors[9];
};

struct {
    bool in_background;
    GameState state;

    Scene scenes[MAX_SCENES];
    u32 n_scenes;
    Scene* scene;

    mrw_rng rng; // za mau use

    struct {
        ScreenRoot screen;
        EntityHandle logo;
        EntityHandle metamorph;
        f32 start_time;
    } loading;

    struct {
        EntityHandle root;
        struct {
            ScreenRoot screen;
        } collection;
        struct {
            ScreenRoot screen;
            EntityHandle play_btn;
            EntityHandle arena;
        } battle;
        struct {
            ScreenRoot screen;
        } settings;
        f32 dragging_start_x;
        f32 dragging_root_world_x;
        FingerId finger;
    } menu;

    struct {
        PlayingState state;
        bool paused;
        EntityHandle pause_btn;
        EntityHandle paused_text;
        struct {
            mrw_rng run; // first_start_time + run index, more bit stable cez saving
            mrw_rng battle; // kopiran iz run
        } rng;
        Sim sim;

        u32 battle_index;

        ScreenRoot screen;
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
        Loadout player;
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

Scene* game_new_scene(void)
{
    if (game.n_scenes >= MAX_SCENES) mrw_abort("max number of scenes reached");
    Scene *scene = &game.scenes[game.n_scenes++];
    *scene = scene_new(mem.stable);
    return scene;
}

#define XAnchors \
X(Anchor_lt, -0.5f, 0.5f),  X(Anchor_mt , 0.0f, 0.5f),  X(Anchor_rt , 0.5f, 0.5f),\
X(Anchor_lm, -0.5f, 0.0f),  X(Anchor_mm , 0.0f, 0.0f),  X(Anchor_rm , 0.5f, 0.0f),\
X(Anchor_lb, -0.5f, -0.5f),  X(Anchor_mb , 0.0f, -0.5f),  X(Anchor_rb , 0.5f, -0.5f),

#define X(name, ...) {{ __VA_ARGS__ }}
vec2s _anchors[9] = { XAnchors };
#undef X

#define X(name, ...) sstr(#name)
str _anchor_names[9] = { XAnchors };
#undef X

#define X(name, ...) name
typedef enum { XAnchors } Anchor;
#undef X

#define game_text(...) text(mrw_format(mem.frame, __VA_ARGS__))

vec2s game_anchor(ScreenRoot* screen, Anchor a)
{
    return scene_get_entity(game.scene, screen->anchors[a])->world.pos;
}

ScreenRoot game_create_screen_root(str name, EntityHandle parent, vec2s anchor)
{
    ScreenRoot screen = { 0 };
    screen.root = scene_create_entity(game.scene, CT_Transform | CT_Anchor, .name = name,
        .parent = parent,
        .anchor = anchor,
        .local.pos = vec2_mul(draw_size(), anchor)
    );

    array_for_each_i(_anchors, i)
    {
        screen.anchors[i] = scene_create_entity(game.scene, CT_Transform | CT_Anchor, .name = _anchor_names[i],
            .parent = screen.root,
            .anchor = _anchors[i],
            .local.pos = vec2_mul(draw_size(), _anchors[i])
        );
    }

    return screen;
}

void game_tick_dpad(void)
{
    f32 dpad_radius = entity_sprite_size(scene_get_entity(game.scene, game.playing.dpad.bg)).x * .5f;
    Entity* pad = scene_get_entity(game.scene, game.playing.dpad.pad);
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
    else if (is_finger_down(&game.playing.dpad.finger, .at = game_anchor(&game.playing.screen, Anchor_mb), .wh = vec2_xy(draw_width(), 1000.0f)))
    {
        finger_consume(game.playing.dpad.finger);
        Entity* dpad = scene_get_entity(game.scene, game.playing.dpad.root);
        dpad->world.pos = finger_pos(game.playing.dpad.finger);
        entity_apply_world(dpad);
        mrw_debug("halo");
    }
    else {
        Entity* dpad = scene_get_entity(game.scene, game.playing.dpad.root);
        dpad->local.pos = vec2_y(250.0f);
        entity_apply_local(dpad);

        pad->local.pos = VEC2_ZERO;
        entity_apply_local(pad);
    }

    game.playing.input.move = vec2_normalize(pad->local.pos);
}

void game_tick_reels(void)
{
    if ((game.playing.fast_mode = is_finger_down(&game.playing.fast_mode_finger, .at = game_anchor(&game.playing.screen, Anchor_rm), .wh = vec2_xy(200.0f, draw_height()), .length = 0.5f)))
    {
        finger_consume(game.playing.fast_mode_finger);
    }
}

void game_playing_tick_ui(void)
{
    {
        Entity* pause_btn = scene_get_entity(game.scene, game.playing.pause_btn);
        FingerId f = { 0 };
        if (is_finger_down(&f, .at = pause_btn->world.pos, .radius = entity_sprite_size(pause_btn).x))
        {
            finger_consume(f);

            game.playing.paused = !game.playing.paused;
        }
    }

    if (game.playing.paused)
        return;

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

void game_fade_in(f32 len, f32 delay)
{
    EntityHandle fade = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite = {.id = SPRITE_PIXEL, .tint = COLOR_BLACK, .layer = Layer_Fade },
        .world.scale = vec2_splat(10000.0f)
    );

    tween_game(fade, sprite.opacity, 0.0f, len, EASE_OUT, Tween_Delete, .delay = delay);
}

void game_fade_out(f32 len, f32 delay)
{
    EntityHandle fade = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite = { .id = SPRITE_PIXEL, .tint = COLOR_BLACK, .opacity = 0.01f, .layer = Layer_Fade },
        .world.scale = vec2_splat(10000.0f)
    );

    tween_game(fade, sprite.opacity, 1.0f, len, EASE_OUT, Tween_Delete, .delay = delay);
}

void game_init_loading(void)
{
    game.state = GameState_Loading;

    game.loading.screen = game_create_screen_root(str("loading"), game.scene->root, VEC2_ZERO);

    game.loading.logo = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_BUGGIN____AROUND,
        .parent = game.loading.screen.anchors[Anchor_mm],
        .world.pos.y = 400.0f,
        .world.scale = VEC2_ONE,
    );

    game.loading.metamorph = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_THE_METAMORPH,
        .parent = game.loading.screen.anchors[Anchor_mm],
        .world.pos.y = -400.0f,
        .world.scale = VEC2_ONE,
    );

    tween_game(game.loading.logo, world.scale, ((vec2s){{ 1.1f, 1.1f }}), 1.0f, EASE_OUT_ELASTIC, Tween_Bounce | Tween_World, .repeat = -1);

    game_fade_in(1.0f, 1.0f);
    game_fade_out(0.5f, 3.5f);

    game.loading.start_time = timer.game.time;
}

void game_init_menu(void)
{
    game.state = GameState_Menu;

    game.menu.root = scene_create_entity(game.scene, CT_Transform, .name = sstr("menu"));
    game.menu.collection.screen = game_create_screen_root(str("collection"), game.menu.root, vec2_x(-1.0f));
    game.menu.battle.screen = game_create_screen_root(str("battle"), game.menu.root, VEC2_ZERO);
    game.menu.settings.screen = game_create_screen_root(str("settings"), game.menu.root, vec2_x(1.0f));

    game.menu.battle.arena = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("arena"),
        .parent = game.menu.battle.screen.root,
        .sprite = { .id = SPRITE_ARENA },
    );

    scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("arena"),
        .parent = game.menu.settings.screen.root,
        .sprite = { .id = SPRITE_ARENA },
    );

    scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("arena"),
        .parent = game.menu.collection.screen.root,
        .sprite = { .id = SPRITE_ARENA },
    );

    game.menu.battle.play_btn = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("play_btn"),
        .parent = game.menu.battle.screen.anchors[Anchor_mb],
        .sprite = { .id = SPRITE_ENTER },
        .local = { .pos.y = sprite_size(SPRITE_ENTER).y, .scale = VEC2_ONE }
    );

    game_fade_in(0.5f, 0.0f);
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
    Loadout l = { .bug = BugType_Ladybug };//(BugType)mrw_random_u32_to(rng, (u32)BugType_Count) };

    u32 picks = battle_i + 1;
    u32 weapon_picks = picks / 3;

    u32 n_weapons = min(1 + weapon_picks, bugs[l.bug].n_weapon_slots);
    for (u32 i = 0; i < n_weapons; i++)
        l.weapons[i] = (WeaponType)(WeaponType_None + 1 + mrw_random_u32_to(rng, WeaponType_Count - 1));

    u32 n_upgrades = picks - weapon_picks;
    for (u32 i = 0; i < n_upgrades; i++)
        l.upgrades[l.n_upgrades++] = stats_pick_upgrade(stats_pick_rarity(rng), l.upgrades, l.n_upgrades, rng);

    return l;
}

void game_picking_pick_upgrades(void)
{
    game.playing.upgrades.weapons = (game.playing.battle_index % 3 == 2) && (game_loadout_free_weapon_slot(&game.playing.player) >= 0);
    game.playing.enemy = game_loadout_for_battle(&game.playing.rng.run, game.playing.battle_index);

    for (u32 i = 0; i < game.playing.enemy.n_upgrades; i++)
    {
        Entity* e = scene_get_entity(game.scene, game.playing.arena.enemy_items[i]);
        e->sprite.id = SPRITE_ITEM1;
    }

    if (game.playing.upgrades.weapons)
    {
        WeaponType prev[2] = { 0 };
        for (u32 i = 0; i < 2; i++)
        {
            Entity* box = scene_get_entity(game.scene, game.playing.upgrades.o[i].box);
            box->local.pos.x = i == 0 ? 200.0f : -200.0f;
            entity_apply_local(box);

            Entity* item = scene_get_entity(game.scene, game.playing.upgrades.o[i].item);
            WeaponType id = stats_pick_weapon((WeaponTypeSlice)slice_to(prev, i), &game.playing.rng.run);
            prev[i] = game.playing.upgrades.o[i].weapon = id;
            item->sprite.id = weapons[id].sprite;
        }

        entity_enable(scene_get_entity(game.scene, game.playing.upgrades.o[2].box), CT_Hidden);
    }
    else
    {
        for (i32 i = 0; i < 3; i++)
        {
            Entity* box = scene_get_entity(game.scene, game.playing.upgrades.o[i].box);
            entity_disable(box, CT_Hidden);
            box->local.pos.x = (i - 1) * 350.0f;
            entity_apply_local(box);

            Entity* item = scene_get_entity(game.scene, game.playing.upgrades.o[i].item);
            game.playing.upgrades.o[i].id =stats_pick_upgrade(stats_pick_rarity(&game.playing.rng.run), game.playing.player.upgrades, game.playing.player.n_upgrades, &game.playing.rng.run);
            item->sprite.id = SPRITE_ITEM1;
        }
    }
}

void game_playing_set_state(PlayingState state)
{
    game.playing.state = state;
    switch (state)
    {
        case PlayingState_Starting: {
            if (game.playing.sim_root.valid) scene_delete_entity(game.scene, game.playing.sim_root);
            game.playing.sim_root = scene_create_entity(game.scene, CT_Transform, .parent = game.playing.screen.anchors[Anchor_mm], .name = str("sim"));

            game.playing.rng.battle = game.playing.rng.run;
            f32 mul = game_find_sim_mul(game.scene, 20.0f, game.playing.player, game.playing.enemy, game.playing.arena.root, game.playing.rng.battle);

            game.playing.sim = sim_create(
                game.scene,
                game.playing.sim_root,
                game.playing.player,
                game.playing.enemy,
                game.playing.arena.root,
                game.playing.rng.battle,
                &game.rng,
                mul
            );

            entity_disable(scene_get_entity(game.scene, game.playing.dpad.root), CT_Hidden);

            Entity* countdown = scene_get_entity(game.scene, game.playing.countdown);
            countdown->text.size = FONT_SIZE * 10.0f;
            entity_disable(countdown, CT_Hidden);
            game.playing.start_timer = 3.0f;
            tween_game(game.playing.countdown, text.size, FONT_SIZE, 1.0f, EASE_IN, Tween_World, .repeat = 3);
        } break;
        case PlayingState_Picking: {
            entity_enable(scene_get_entity(game.scene, game.playing.dpad.root), CT_Hidden);
            entity_disable(scene_get_entity(game.scene, game.playing.upgrades.root), CT_Hidden);

            game_picking_pick_upgrades();
            // show enemy somewher

            game.playing.battle_index += 1;

            Entity* root = scene_get_entity(game.scene, game.playing.upgrades.root);
            root->local.pos.y = 0;
            entity_apply_local(root);
        } break;
        case PlayingState_Battle: {
            game.playing.tick_accum = 0.0f;
            game.playing.input = (SimInput){ 0 };
            entity_disable(scene_get_entity(game.scene, game.playing.sim_timer), CT_Hidden);
        } break;
    }
}

void game_init_playing(void)
{
    game.state = GameState_Playing;

    game.playing.screen = game_create_screen_root(str("playing"), game.scene->root, VEC2_ZERO);

    game.playing.pause_btn = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("pause_btn"),
        .parent = game.playing.screen.anchors[Anchor_rt],
        .sprite = { .id = SPRITE_CANNON3, .layer = Layer_Ui },
        .local.pos = vec2_negate(sprite_size(SPRITE_CANNON3)),
        .local.scale = VEC2_ONE
    );

    game.playing.paused_text = scene_create_entity(game.scene, CT_Transform | CT_Text | CT_Hidden, .name = str("paused_text"),
        .parent = game.playing.screen.anchors[Anchor_mm],
        .text.size = FONT_SIZE * 4.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Ui
    );
    entity_set_text_sso(scene_get_entity(game.scene, game.playing.paused_text), str("Paused"));

    {
        game.playing.arena.root = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("stump"),
            .parent = game.playing.screen.anchors[Anchor_mm],
            .sprite = { .id = SPRITE_STUMP, .layer = Layer_Background2 }
        );

        for (u32 i = 0; i < sprites[SPRITE_STUMP].n_tags; i++)
        {
            SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STUMP].tags_i + i];
            if (t->tag == SpriteTag_leg) {
                scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("stump_leg"),
                    .parent = game.playing.arena.root,
                    .sprite.id = SPRITE_STUMP_LEG,
                    .local.pos = t->pos,
                    .local.rot = t->rot,
                    .sprite.layer = Layer_Background1
                );
            }
            else if (t->tag == SpriteTag_enemy_item_spawn)
            {
                game.playing.arena.enemy_items[game.playing.arena.n_enemy_items++] = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("enemy_item_spawn"),
                    .parent = game.playing.arena.root,
                    .local = { .pos = t->pos, .rot = t->rot }
                );
            }
            else if (t->tag == SpriteTag_player_item_spawn)
            {
                game.playing.arena.player_items[game.playing.arena.n_player_items++] = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = sstr("player_item_spawn"),
                    .parent = game.playing.arena.root,
                    .local = { .pos = t->pos, .rot = t->rot }
                );
            }
        }
    }

    {
        game.playing.dpad.root = scene_create_entity(game.scene, CT_Transform, .name = str("dpad"),
            .parent = game.playing.screen.anchors[Anchor_mb],
            .sprite.layer = Layer_Ui,
            .local = { .pos = vec2_y(250.0f), .scale = VEC2_ONE }
        );

        game.playing.dpad.bg = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("dpad_bg"),
            .parent = game.playing.dpad.root,
            .sprite.id = SPRITE_DPAD_BG
        );
        game.playing.dpad.pad = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("dpad_pad"),
            .parent = game.playing.dpad.root,
            .sprite.id = SPRITE_DPAD_PAD
        );
    }

    game.playing.upgrades.root = scene_create_entity(game.scene, CT_Transform | CT_Hidden, .name = str("upgrades"),
        .parent = game.playing.screen.anchors[Anchor_mm],
        .world.pos.y = -draw_height() - 500,
        .world.scale = VEC2_ONE
    );

    for (i32 i = 0; i < 3; i++)
    {
        EntityHandle box = game.playing.upgrades.o[i].box = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("upgrade"),
            .parent = game.playing.upgrades.root,
            .sprite.id = SPRITE_ITEMBOX,
            .sprite.layer = Layer_Ui,
            .local.pos.x = (i - 1) * 350
        );
        game.playing.upgrades.o[i].item = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("upgrade_item"),
            .parent = box,
            .local.pos = sprite_get_tag_pos(SPRITE_ITEMBOX, SpriteTag_item)
        );
        game.playing.upgrades.o[i].description = scene_create_entity(game.scene, CT_Transform | CT_Text, .name = str("upgrade_description"),
            .parent = box,
            .local.pos = sprite_get_tag_pos(SPRITE_ITEMBOX, SpriteTag_description)
        );
    }

    game.playing.sim_timer = scene_create_entity(game.scene, CT_Transform | CT_Text, .name = str("sim_timer"),
        .parent = game.playing.screen.anchors[Anchor_mt],
        .local.pos.y = -200.0f,
        .local.scale = VEC2_ONE,
        .text.size = FONT_SIZE * 2.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Ui
    );

    game.playing.countdown = scene_create_entity(game.scene, CT_Transform | CT_Text | CT_Hidden, .name = str("countdown"),
        .parent = game.playing.screen.anchors[Anchor_mm],
        .text.size = FONT_SIZE * 4.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Debug
    );

    game.playing.player = (Loadout) { .bug = BugType_Stinkbug, .weapons = { WeaponType_Cannon1 } };

    game.playing.battle_index = 0;

    game_playing_set_state(PlayingState_Picking);
}

void game_tick_loading(void)
{
    if (is_any_finger_down() || timer.game.time - game.loading.start_time > 4.0f)
    {
        scene_delete_entity(game.scene, game.loading.screen.root);
        buf_set(&game.loading, 0, sizeof(game.loading));
        game_init_menu();
    }
}

void game_tick_menu(void)
{
    Entity* root = scene_get_entity(game.scene, game.menu.root);
    Entity* play_btn = scene_get_entity(game.scene, game.menu.battle.play_btn);
    FingerId f = { 0 };
    f32 w = draw_width() * 0.5f;
    if (is_finger_down(&f, .at = play_btn->world.pos, .wh = sprite_size(play_btn->sprite.id)))
    {
        finger_consume(f);
        game_init_playing();
    }
    else if (is_finger_down(&game.menu.finger, .wh = vec2_xy(draw_width(), draw_height())))
    {
        finger_consume(game.menu.finger);
        f32 finger_x = finger_pos(game.menu.finger).x;
        if (game.menu.dragging_start_x == 0.0f)
        {
            game.menu.dragging_start_x = root->world.pos.x - finger_x;
        }
        else
        {
            root->world.pos.x = clamp(finger_x + game.menu.dragging_start_x, -w * 2.0f, w * 2.0f);
            entity_apply_world(root);
        }
    }
    else
    {
        game.menu.dragging_start_x = 0.0f;
        f32 target = 0.0f;
        if (root->world.pos.x < -w)     target = w * -2.0f;
        else if (root->world.pos.x > w) target = w * 2.0f;
        root->world.pos.x += (target - root->world.pos.x) * (1.0f - expf(-timer.game.dt * 10.0f));
        entity_apply_world(root);
    }
}

void game_tick_playing(void)
{
    game_playing_tick_ui();

    Entity* paused_text = scene_get_entity(game.scene, game.playing.paused_text);
    if (game.playing.paused) {
        entity_disable(paused_text, CT_Hidden);
        return;
    }
    entity_enable(paused_text, CT_Hidden);

    tweens_update(&tweens.game, game.scene, timer.game.dt);

    switch (game.playing.state)
    {
        case PlayingState_Starting:
        {
            game.playing.start_timer -= timer.game.dt;
            Entity* countdown = scene_get_entity(game.scene, game.playing.countdown);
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
                Entity* box = scene_get_entity(game.scene, game.playing.upgrades.o[i].box);
                if (entity_has(box, CT_Hidden)) continue;

                Entity* description = scene_get_entity(game.scene, game.playing.upgrades.o[i].description);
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
                    game.playing.player.weapons[game_loadout_free_weapon_slot(&game.playing.player)] = game.playing.upgrades.o[i].weapon;
                else
                    game.playing.player.upgrades[game.playing.player.n_upgrades++] = game.playing.upgrades.o[i].id;

                Entity* root = scene_get_entity(game.scene, game.playing.upgrades.root);
                entity_enable(root, CT_Hidden);
                game_playing_set_state(PlayingState_Starting);
                break;
            }

            for (u32 i = 0; i < game.playing.player.n_upgrades; i++)
            {
                Entity* e = scene_get_entity(game.scene, game.playing.arena.player_items[i]);
                e->sprite.id = SPRITE_ITEM1;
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
                    Entity* timer = scene_get_entity(game.scene, game.playing.sim_timer);
                    timer->text.s = mrw_format(mem.frame, "{}", (i32)(30.0f - game.playing.sim.time));

                    for (u32 j = 0; j < game.playing.player.n_upgrades; j++)
                    {
                        if (game.playing.sim.player.upgrades[j].last_tick != game.playing.sim.ticks) continue;
                        EntityHandle h = game.playing.arena.player_items[j];
                        scene_get_entity(game.scene, h)->local.scale = VEC2_ONE;
                        tween_game_clear(h);
                        tween_game(h, local.scale, (vec2_xy(2.0f, 2.0f)), .1f, EASE_LINEAR, Tween_Local | Tween_Bounce, .repeat = 1);
                    }

                    for (u32 j = 0; j < game.playing.enemy.n_upgrades; j++)
                    {
                        if (game.playing.sim.enemy.upgrades[j].last_tick != game.playing.sim.ticks) continue;
                        EntityHandle h = game.playing.arena.enemy_items[j];
                        scene_get_entity(game.scene, h)->local.scale = VEC2_ONE;
                        tween_game_clear(h);
                        tween_game(h, local.scale, (vec2_xy(2.0f, 2.0f)), .1f, EASE_LINEAR, Tween_Local | Tween_Bounce, .repeat = 1);
                    }
                }

                if (res != SimTickResult_None)
                {
                    entity_enable(scene_get_entity(game.scene, game.playing.sim_timer), CT_Hidden);
                    game_playing_set_state(PlayingState_Picking);
                    break;
                }
            }
        } break;
    }
}

void game_tick(void)
{
    switch(game.state)
    {
        case GameState_Loading:
            tweens_update(&tweens.game, game.scene, timer.game.dt);
            game_tick_loading();
            break;
        case GameState_Menu:
            tweens_update(&tweens.game, game.scene, timer.game.dt);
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
        if (button(str("print tree"))) scene_print_tree(scene_root(game.scene), 0);

        game_tick();
    }

    draw_scene(game.scene, timer.game.time);

    time_update_game();
}

void game_destroy(void)
{
    return;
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

        case SDL_EVENT_WINDOW_RESIZED: {
            f32 w = (f32)e->window.data1 * draw.scaling;
            f32 h = (f32)e->window.data2 * draw.scaling;
            EntityIter iter = { .include = CT_Anchor };
            while (scene_next_entity(game.scene, &iter))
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

bool game_init(void)
{
    game.scene = game_new_scene();

    game_init_loading();
    //game_init_playing();

    time_update_game();

    return true;
}
