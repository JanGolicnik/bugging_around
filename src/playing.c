#define BUGGIN_PLAYING
#include "base.c"

#define DOT_SIZE 26.0f
#define CARDS_Y 400.0f
#define DESCRIPTION_WIDTH 500.0f
#define DESCRIPTION_HEIGHT 300.0f
#define SCROLL_PICKING 0.54f

void playing_hide_description(void)
{
    entity_enable(game_entity(game.playing.description.root), CT_Hidden);
    game.playing.description.target = (EntityHandle){ 0 };
}

void playing_toggle_description(EntityHandle target)
{
    if (entity_handle_eq(target, game.playing.description.target)) {
        playing_hide_description();
        return;
    }

    Entity* e = game_entity(target);
    game.playing.description.target = target;
    game_entity(game.playing.description.name)->text.s = e->description.name;
    game_entity(game.playing.description.text)->text.s = e->description.text;

    Entity* description = game_entity(game.playing.description.root);
    entity_disable(description, CT_Hidden);
    description->local.pos = vec2_xy(-DESCRIPTION_WIDTH * 0.5f - 40.0f, DESCRIPTION_HEIGHT * 0.5f + 40.0f);
    if (game.playing.state == PlayingState_Picking && !game.playing.picking.enemy_view && !game.save.run.picked)
        description->local.pos.y += CARDS_Y + sprite_size(SPRITE_ITEMBOX).y * 0.5f;
    entity_apply_local(description);
}

void playing_tick_description(void)
{
    EntityIter iter = { .include = CT_Description };
    while (scene_next_entity(&game.scene, &iter))
    {
        if (!entity_is_pressed(iter.entity)) continue;
        playing_toggle_description(iter.handle);
        return;
    }

    FingerId f = { 0 };
    if (is_finger_pressed(&f, .wh = vec2_xy(draw_width(), draw_height())) &&
        !entity_has(game_entity(game.playing.description.root), CT_Hidden))
    {
        finger_consume(f);
        playing_hide_description();
    }
}

void playing_tick_dpad(void)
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

void playing_tick_reels(void)
{
    if ((game.playing.fast_mode = is_finger_down(&game.playing.fast_mode_finger, .at = anchor_pos(game.playing.root.rm), .wh = vec2_xy(200.0f, draw_height()), .length = 0.5f)))
    {
        finger_consume(game.playing.fast_mode_finger);
    }
}

void playing_tick_ui(void)
{
    if (entity_is_pressed_c(game_entity(game.playing.pause_btn)))
    {
        game.playing.paused = !game.playing.paused;
    }

    if (game.playing.paused)
    {
        if (entity_is_pressed(game_entity(game.playing.pause.quit_btn)))
            game_transition(GameState_Menu);
        return;
    }

    if (game.playing.state != PlayingState_Picking)
    {
        playing_tick_dpad();
        playing_tick_description();
        playing_tick_reels();
    }
}

f32 playing_find_sim_mul(Scene* scene, f32 target_len, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng rng)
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

void playing_scroll_to(f32 y)
{
    Entity* scroll = game_entity(game.playing.scroll);
    scroll->anchor.y = y;
    tween_game_clear(game.playing.scroll);
    tween_game(game.playing.scroll, local.pos, vec2_mul(draw_size(), scroll->anchor), 0.4f, EASE_OUT, Tween_Local);
}

EntityHandle playing_create_button(EntityHandle parent, str label, vec2s pos, vec2s size, vec4s color)
{
    game_create_entity(CT_Transform | CT_Text, .name = label,
        .parent = parent,
        .local.pos = pos,
        .text = { .s = label, .align = TextAlign_Center, .layer = Layer_Ui }
    );
    return game_create_entity(CT_Transform | CT_Sprite, .name = str("btn"),
        .parent = parent,
        .local.pos = pos,
        .local.scale = vec2_div(size, sprite_size(SPRITE_PIXEL)),
        .sprite = { .id = SPRITE_PIXEL, .tint = color, .layer = Layer_Ui }
    );
}

void playing_create_upgrade_dots(EntityHandle parent, vec2s pos, UpgradeInfoId id)
{
    for (u32 i = Affinity_None + 1; i < Affinity_Count; i++)
    {
        if (!upgrades[id].affinities[i]) continue;
        sim_create_dot(&game.scene, parent, pos, DOT_SIZE, affinity_colors[i]);
        pos.x += DOT_SIZE;
    }
}

void playing_create_items(Loadout* l, SpriteTag tag, EntityHandle* items)
{
    SpriteInfo* info = &sprites[SPRITE_STUMP];
    u32 n = 0;
    for (u32 i = 0; i < info->n_tags && n < l->n_upgrades; i++)
    {
        SpriteTagInfo* t = &sprite_tags[info->tags_i + i];
        if (t->tag != tag) continue;

        UpgradeInfo* upgrade = &upgrades[l->upgrades[n]];
        items[n] = game_create_entity(CT_Transform | CT_Sprite | CT_Description, .name = str("item"),
            .parent = game.playing.items.root,
            .description = { .name = upgrade->name, .text = upgrade->description },
            .sprite = { .id = SPRITE_ITEM1, .layer = Layer_Background2 },
            .local = { .pos = t->pos, .rot = t->rot }
        );
        vec2s corner = vec2_add(game_entity(items[n])->world.pos, vec2_xy(-40.0f, 35.0f));
        playing_create_upgrade_dots(game.playing.items.root, corner, l->upgrades[n]);
        n++;
    }
}

void playing_show_items(void)
{
    playing_hide_description();
    game_delete_entity(game.playing.items.root);
    game.playing.items.root = game_create_entity(CT_Transform, .name = str("items"), .parent = game.playing.arena, .sprite.layer = Layer_Hpbar2);
    playing_create_items(&game.save.run.player, SpriteTag_player_item_spawn, game.playing.items.player);
    playing_create_items(&game.playing.enemy, SpriteTag_enemy_item_spawn, game.playing.items.enemy);
}

bool playing_is_weapon_round(Loadout* l, u32 battle_i)
{
    return battle_i % 3 == 2 && loadout_free_weapon_slot(l) >= 0;
}

Loadout playing_rival_loadout(u32 rival_i, u32 battle_i)
{
    mrw_rng seed = game.save.run.seed;
    mrw_rng rng = 0;
    for (u32 i = 0; i <= rival_i; i++) rng = pcg_hash(&seed);

    Affinity rival_affinity = Affinity_None + 1 + (game.save.run.seed / BugType_Count + rival_i) % (Affinity_Count - 1);
    Loadout l = { .bug = (game.save.run.seed + rival_i) % BugType_Count };
    loadout_add_weapon(&l, stats_pick_weapon((WeaponTypeSlice){ 0 }, &rng));

    for (u32 i = 0; i <= battle_i; i++)
    {
        if (playing_is_weapon_round(&l, i))
        {
            loadout_add_weapon(&l, stats_pick_weapon((WeaponTypeSlice){ 0 }, &rng));
            continue;
        }
        Affinity affinity = mrw_random_s(&rng) < 0.6f ? rival_affinity : Affinity_None;
        loadout_add_upgrade(&l, stats_pick_upgrade(stats_pick_rarity(&rng), affinity, l.upgrades, l.n_upgrades, &rng));
    }

    return l;
}

Bug playing_create_preview(EntityHandle root, f32 rot, f32 scale, Loadout loadout)
{
    Sim sim = { .scene = &game.scene, .root = root, .hp_mul = 1.0f };
    Bug bug = sim_spawn_bug(&sim, loadout, game_entity(root)->world.pos, rot);
    entity_enable(game_entity(bug.hpbar), CT_Hidden);

    Entity* e = game_entity(root);
    e->local.scale = vec2_splat(scale);
    entity_apply_local(e);
    return bug;
}

void playing_roll_options(mrw_rng rng)
{
    Loadout* player = &game.save.run.player;
    game.playing.picking.weapons = playing_is_weapon_round(player, game.save.run.battle_index);
    game.playing.picking.n_options = game.playing.picking.weapons ? 2 : 3;

    WeaponType prev_weapons[3] = { 0 };
    Loadout prev = *player;
    for (u32 i = 0; i < game.playing.picking.n_options; i++)
    {
        if (game.playing.picking.weapons)
        {
            WeaponType weapon = stats_pick_weapon((WeaponTypeSlice)slice_to(prev_weapons, i), &rng);
            game.playing.picking.o[i].weapon = prev_weapons[i] = weapon;
            game.save.seen_weapons[weapon] = true;
        }
        else
        {
            UpgradeInfoId id = stats_pick_upgrade(stats_pick_rarity(&rng), Affinity_None, prev.upgrades, prev.n_upgrades, &rng);
            game.playing.picking.o[i].id = prev.upgrades[prev.n_upgrades++] = id;
            game.save.seen_upgrades[id] = true;
        }
    }
}

void playing_create_card(EntityHandle parent, u32 i)
{
    bool weapon = game.playing.picking.weapons;
    WeaponType type = game.playing.picking.o[i].weapon;
    UpgradeInfoId id = game.playing.picking.o[i].id;

    EntityHandle box = game.playing.picking.o[i].box = game_create_entity(CT_Transform | CT_Sprite, .name = str("card"),
        .parent = parent,
        .local.pos.x = ((f32)i - (game.playing.picking.n_options - 1) * 0.5f) * draw_width() / 3.0f,
        .sprite = { .id = SPRITE_ITEMBOX, .layer = Layer_Ui }
    );
    game_create_entity(CT_Transform | CT_Sprite, .name = str("card_item"),
        .parent = box,
        .sprite.id = weapon ? weapons[type].sprite : SPRITE_ITEM1
    );
    game_create_entity(CT_Transform | CT_Text, .name = str("card_name"),
        .parent = box,
        .local.pos = vec2_xy(-150.0f, -220.0f),
        .text = { .s = weapon ? weapons[type].name : upgrades[id].name, .size = 48.0f }
    );
    game_create_entity(CT_Transform | CT_Text, .name = str("card_description"),
        .parent = box,
        .local.pos = vec2_xy(-150.0f, -270.0f),
        .text = { .s = weapon ? weapons[type].description : upgrades[id].description, .size = 40.0f }
    );

    vec2s pos = game_entity(box)->world.pos;
    if (weapon) sim_create_weapon_dots(&game.scene, box, vec2_sub(pos, vec2_y(90.0f)), &game.save.run.player, type);
    else        playing_create_upgrade_dots(box, vec2_add(pos, vec2_xy(-125.0f, 125.0f)), id);
}

void playing_show_picking(void)
{
    playing_show_items();

    game_delete_entity(game.playing.picking.root);
    EntityHandle root = game.playing.picking.root = game_create_entity(CT_Transform, .name = str("picking"), .parent = game.playing.scroll);

    EntityHandle middle = game_create_anchor(str("middle"), root, vec2_y(-SCROLL_PICKING));
    EntityHandle player = game_create_entity(CT_Transform, .name = str("player_preview"), .parent = middle, .sprite.layer = Layer_Hpbar2);
    game.playing.picking.player = playing_create_preview(player, GLM_PI_2f, 1.5f, game.save.run.player);

    SpriteTagInfo* spawn = sprite_get_tag(SPRITE_STUMP, SpriteTag_spawn_enemy);
    EntityHandle enemy = game_create_entity(CT_Transform, .name = str("enemy_preview"), .parent = root, .sprite.layer = Layer_Hpbar2, .local.pos = spawn->pos);
    game.playing.picking.enemy = playing_create_preview(enemy, spawn->rot, 1.0f, game.playing.enemy);

    if (!game.playing.picking.enemy_view)
        game.playing.picking.enemy_btn = playing_create_button(root, str("Enemy"), vec2_y(-428.0f), vec2_xy(320.0f, 130.0f), COLOR_RED);

    EntityHandle bottom = game_create_anchor(str("bottom"), root, vec2_y(-SCROLL_PICKING - 0.5f));
    EntityHandle options = game_create_entity(CT_Transform, .name = str("options"), .parent = bottom, .local.pos.y = CARDS_Y);
    if (game.save.run.picked) {
        game.playing.picking.fight_btn = playing_create_button(options, str("Fight"), VEC2_ZERO, vec2_xy(500.0f, 180.0f), COLOR_GREEN);
    }
    else  {
        for (u32 i = 0; i < game.playing.picking.n_options; i++)
            playing_create_card(options, i);
    }
}

void playing_set_state(PlayingState state)
{
    game.playing.state = state;

    mrw_rng rng = game.save.run.rng;
    u32 battle_i = game.save.run.battle_index;
    game.playing.enemy = playing_rival_loadout(battle_i % 3, battle_i);

    switch (state)
    {
        case PlayingState_Starting: {
            game.save.run.picking = false;

            game_delete_entity(game.playing.picking.root);
            game_delete_entity(game.playing.sim_root);
            playing_show_items();

            Entity* scroll = game_entity(game.playing.scroll);
            vec2s scroll_pos = scroll->local.pos;
            scroll->local.pos = VEC2_ZERO;
            entity_apply_local(scroll);

            f32 mul = playing_find_sim_mul(&game.scene, 20.0f, game.save.run.player, game.playing.enemy, game.playing.arena, rng);

            game.playing.sim_root = game_create_entity(CT_Transform, .parent = game.playing.scroll, .name = str("sim"));
            game.playing.sim = sim_create(
                &game.scene,
                game.playing.sim_root,
                game.save.run.player,
                game.playing.enemy,
                game.playing.arena,
                rng,
                &game.rng,
                mul
            );

            scroll = game_entity(game.playing.scroll);
            scroll->local.pos = scroll_pos;
            entity_apply_local(scroll);
            playing_scroll_to(0.0f);

            entity_disable(game_entity(game.playing.dpad.root), CT_Hidden);

            Entity* countdown = game_entity(game.playing.countdown);
            countdown->text.size = FONT_SIZE * 10.0f;
            entity_disable(countdown, CT_Hidden);
            game.playing.start_timer = 3.0f;
            tween_game(game.playing.countdown, text.size, FONT_SIZE, 1.0f, EASE_IN, Tween_World, .repeat = 3);
        } break;
        case PlayingState_Picking: {
            game.save.run.picking = true;

            game_delete_entity(game.playing.sim_root);
            entity_enable(game_entity(game.playing.dpad.root), CT_Hidden);

            playing_roll_options(rng);
            playing_show_picking();
            playing_scroll_to(SCROLL_PICKING);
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
        .local.scale = vec2_div(vec2_xy(500.0f, 180.0f), sprite_size(SPRITE_PIXEL)),
        .local.pos.y = -130.0f
    );
    game_create_entity(CT_Transform | CT_Sprite, .name = str("pause_bg"),
        .parent = game.playing.pause.root,
        .sprite = { .id = SPRITE_PIXEL, .tint = RGB(0.93f, 0.93f, 0.93f), .layer = Layer_Pause },
        .local.scale = vec2_div(vec2_xy(800.0f, 600.0f), sprite_size(SPRITE_PIXEL)),
    );

    game.playing.scroll = game_create_anchor(str("scroll"), game.playing.root.mm, VEC2_ZERO);

    game.playing.arena = game_create_entity(CT_Transform | CT_Sprite, .name = str("stump"),
        .parent = game.playing.scroll,
        .sprite = { .id = SPRITE_STUMP, .layer = Layer_Background2 }
    );

    for (u32 i = 0; i < sprites[SPRITE_STUMP].n_tags; i++)
    {
        SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STUMP].tags_i + i];
        if (t->tag != SpriteTag_leg) continue;
        game_create_entity(CT_Transform | CT_Sprite, .name = str("stump_leg"),
            .parent = game.playing.arena,
            .sprite.id = SPRITE_STUMP_LEG,
            .local.pos = t->pos,
            .local.rot = t->rot,
            .sprite.layer = Layer_Background1
        );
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

    game.playing.description.root = game_create_entity(CT_Transform | CT_Hidden, .name = str("description"), .parent = game.playing.root.rb, .sprite.layer = Layer_Description);
    game.playing.description.name = game_create_entity(CT_Transform | CT_Text, .name = str("description_name"),
        .parent = game.playing.description.root,
        .local.pos = vec2_xy(-220.0f, 70.0f),
        .text = { .size = 56.0f, .tint = COLOR_BLACK }
    );
    game.playing.description.text = game_create_entity(CT_Transform | CT_Text, .name = str("description_description"),
        .parent = game.playing.description.root,
        .local.pos = vec2_xy(-220.0f, 10.0f),
        .text = { .size = 44.0f, .tint = COLOR_BLACK }
    );
    game_create_entity(CT_Transform | CT_Sprite, .name = str("description_bg"),
        .parent = game.playing.description.root,
        .sprite = { .id = SPRITE_PIXEL },
        .local.scale = vec2_div(vec2_xy(DESCRIPTION_WIDTH, DESCRIPTION_HEIGHT), sprite_size(SPRITE_PIXEL))
    );

    game.playing.sim_timer = game_create_entity(CT_Transform | CT_Text, .name = str("sim_timer"),
        .parent = game.playing.root.mt,
        .local.pos.y = -200.0f,
        .local.scale = VEC2_ONE,
        .text = { .size = FONT_SIZE * 2.0f, .align = TextAlign_Center, .layer = Layer_Ui }
    );

    game.playing.winloss = game_create_entity(CT_Transform | CT_Text, .name = str("losses"),
        .parent = game.playing.root.lt,
        .local.pos = vec2_xy(50.0f, -140.0f),
        .text.layer = Layer_Ui
    );

    game.playing.countdown = game_create_entity(CT_Transform | CT_Text | CT_Hidden, .name = str("countdown"),
        .parent = game.playing.root.mm,
        .text.size = FONT_SIZE * 4.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Ui
    );

    playing_set_state(game.save.run.picking ? PlayingState_Picking : PlayingState_Starting);
}

void playing_tick_picking(void)
{
    Loadout* player = &game.save.run.player;
    BugWeapon* turrets = game.playing.picking.player.weapons;
    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        if (player->weapons[i] == WeaponType_None) continue;
        WeaponType next = loadout_next_variant(player, player->weapons[i]);
        if (next == player->weapons[i]) continue;
        if (!entity_handle_eq(turrets[i].entity, game.playing.description.target)) continue;

        if (entity_is_pressed(game_entity(turrets[i].entity))) {
            player->weapons[i] = next;
            playing_show_picking();
            playing_toggle_description(turrets[i].entity);
            return;
        }
    }

    playing_tick_description();

    if (entity_is_pressed(game_entity(game.playing.picking.fight_btn)))
    {
        playing_set_state(PlayingState_Starting);
        return;
    }

    if ((is_any_finger_pressed() && game.playing.picking.enemy_view) ||
        entity_is_pressed(game_entity(game.playing.picking.enemy_btn)))
    {
        game.playing.picking.enemy_view = !game.playing.picking.enemy_view;
        playing_show_picking();
        playing_scroll_to(game.playing.picking.enemy_view ? 0.5f - sprite_size(SPRITE_STUMP).y * 0.5f / draw_height() : SCROLL_PICKING);
        return;
    }

    if (game.save.run.picked) return;

    for (u32 i = 0; i < game.playing.picking.n_options; i++)
    {
        if (!entity_is_pressed(game_entity(game.playing.picking.o[i].box))) continue;

        if (game.playing.picking.weapons) loadout_add_weapon(player, game.playing.picking.o[i].weapon);
        else                              loadout_add_upgrade(player, game.playing.picking.o[i].id);

        game.save.run.picked = true;
        playing_show_picking();
        return;
    }
}

void playing_tick_items(Bug* bug, EntityHandle* items)
{
    for (u32 i = 0; i < bug->loadout.n_upgrades; i++)
    {
        if (bug->upgrades[i].last_tick != game.playing.sim.ticks) continue;
        game_entity(items[i])->local.scale = VEC2_ONE;
        tween_game_clear(items[i]);
        tween_game(items[i], local.scale, (vec2_splat(2.0f)), .1f, EASE_LINEAR, Tween_Local | Tween_Bounce, .repeat = 1);
    }
}

void game_tick_playing(void)
{
    playing_tick_ui();

    Entity* pause = game_entity(game.playing.pause.root);
    if (game.playing.paused) {
        entity_disable(pause, CT_Hidden);
        return;
    }
    entity_enable(pause, CT_Hidden);

    tweens_update(&tweens.game, &game.scene, timer.game.dt);

    entity_set_text_sso(game_entity(game.playing.winloss), mrw_format(mem.frame, "{}/{}", game.save.run.n_wins, game.save.run.battle_index - game.save.run.n_wins));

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
                playing_set_state(PlayingState_Battle);
            }
        } break;

        case PlayingState_Picking:
        {
            playing_tick_picking();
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
                    game_entity(game.playing.sim_timer)->text.s = mrw_format(mem.frame, "{}", (i32)(30.0f - game.playing.sim.time));

                    playing_tick_items(&game.playing.sim.player, game.playing.items.player);
                    playing_tick_items(&game.playing.sim.enemy, game.playing.items.enemy);

                    if (res != SimTickResult_None)
                    {
                        entity_enable(game_entity(game.playing.sim_timer), CT_Hidden);
                        if (res == SimTickResult_Win) game.save.run.n_wins++;
                        game.save.run.battle_index++;
                        game.save.run.picked = false;

                        if (game.save.run.n_wins >= 10 || game.save.run.battle_index - game.save.run.n_wins >= 5) {
                            game_transition(GameState_Menu);
                            return;
                        }

                        game.save.run.rng = pcg_hash(&game.save.run.rng);
                        playing_set_state(PlayingState_Picking);
                        return;
                    }
                }
            }
        } break;
    }
}
