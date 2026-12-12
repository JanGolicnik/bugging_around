#include "marrow/alloc.h"
#include "marrow/marrow.h"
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

struct {
    bool in_background;
    GameState state;

    Scene scenes[MAX_SCENES];
    u32 n_scenes;
    Scene* scene;

    EntityHandle anchors[9];

    mrw_rng rng;

    struct {
        EntityHandle logo;
        EntityHandle metamorph;
        f32 start_time;
    } loading;

    struct {
        EntityHandle root;
        EntityHandle play_btn;
    } menu;

    struct {
        PlayingState state;
        Sim sim;

        EntityHandle root;
        EntityHandle sim_root;
        EntityHandle stump;
        EntityHandle sim_timer;
        EntityHandle countdown;
        f32 tick_accum;
        bool fast_mode;
        FingerId fast_mode_finger;
        SimInput input;

        struct {
            EntityHandle root;
            struct {
                UpgradeInfoId id;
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

vec2s game_anchor(Anchor a)
{
    return scene_get_entity(game.scene, game.anchors[a])->world.pos;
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
    else if (is_finger_down(&game.playing.dpad.finger, .at = game_anchor(Anchor_mb), .wh = vec2_xy(draw_width(), 1000.0f)))
    {
        finger_consume(game.playing.dpad.finger);
        Entity* dpad = scene_get_entity(game.scene, game.playing.dpad.root);
        dpad->world.pos = finger_pos(game.playing.dpad.finger);
        entity_apply_world(dpad);
    }
    else {
        pad->local.pos = VEC2_ZERO;
        entity_apply_local(pad);
    }

    game.playing.input.move = vec2_normalize(pad->local.pos);
}

void game_tick_reels(void)
{
    if ((game.playing.fast_mode = is_finger_down(&game.playing.fast_mode_finger, .at = game_anchor(Anchor_rm), .wh = vec2_xy(200.0f, draw_height()), .length = 0.5f)))
    {
        finger_consume(game.playing.fast_mode_finger);
    }
}

void game_playing_tick_ui(void)
{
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

void game_fade_in(f32 delay)
{
    EntityHandle fade = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_PIXEL,
        .sprite.tint = COLOR_BLACK,
        .parent = game.anchors[Anchor_mm],
        .world.scale = vec2_splat(10000.0f)
    );

    tween_game(fade, sprite.opacity, 0.0f, 1.0f, EASE_OUT, Tween_Delete, .delay = delay);
}

void game_init_loading(void)
{
    game.state = GameState_Loading;

    game.loading.logo = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_BUGGIN____AROUND,
        .parent = game.anchors[Anchor_mm],
        .world.pos.y = 400.0f,
        .world.scale = VEC2_ONE,
    );

    game.loading.metamorph = scene_create_entity(game.scene, CT_Transform | CT_Sprite,
        .sprite.id = SPRITE_THE_METAMORPH,
        .parent = game.anchors[Anchor_mm],
        .world.pos.y = -400.0f,
        .world.scale = VEC2_ONE,
    );

    tween_game(game.loading.logo, world.scale, ((vec2s){{ 1.1f, 1.1f }}), 1.0f, EASE_OUT_ELASTIC, Tween_Bounce | Tween_World, .repeat = -1);

    game_fade_in(2.0f);

    game.loading.start_time = timer.game.time;
}

void game_init_menu(void)
{
    game.state = GameState_Menu;
}

f32 game_find_sim_mul(Scene* scene, f32 target_len, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng rng)
{
    f32 mul = 1.0f;
    for (u32 attempt = 0; attempt < 8; attempt++) {
        mrw_rng r = rng;
        EntityHandle root = scene_create_entity(scene, CT_Transform, .name = str("uhh"));
        Sim sim = sim_create(scene, root, player, enemy, arena, &r, mul);

        SimTickResult res = SimTickResult_None;
        while (res == SimTickResult_None) res = sim_tick(&sim, (SimInput){ 0 });
        scene_delete_entity(scene, root);

        if (res != SimTickResult_Timeout && fabsf(sim.time - target_len) <= 2.0f) break;
        mul *= target_len / sim.time;
        mrw_debug("finding sim mul attempt {} took {}, mul: {}", attempt, target_len, mul);
    }
    return mul;
}

void game_playing_set_state(PlayingState state)
{
    game.playing.state = state;
    switch (state)
    {
        case PlayingState_Starting: {
            game.playing.enemy = (Loadout)
            {
                .bug = BugType_Ladybug,
                .weapons[0] = WeaponType_Cannon2,
            };

            f32 mul = game_find_sim_mul(game.scene, 20.0f, game.playing.player, game.playing.enemy, game.playing.stump, game.rng);

            if (game.playing.sim_root.valid) scene_delete_entity(game.scene, game.playing.sim_root);
            game.playing.sim_root = scene_create_entity(game.scene, CT_Transform, .parent = game.playing.root, .name = str("sim"));
            game.playing.sim = sim_create(game.scene, game.playing.sim_root, game.playing.player, game.playing.enemy, game.playing.stump, &game.rng, mul);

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

            for (u32 i = 0; i < 3; i++)
            {
                Entity* item = scene_get_entity(game.scene, game.playing.upgrades.o[i].item);
                UpgradeInfoId id = stats_pick_upgrade(stats_pick_rarity(&game.rng), &game.rng);
                game.playing.upgrades.o[i].id = id;
                item->sprite.id = SPRITE_ITEM1;
            }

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

    game.playing.root = scene_create_entity(game.scene, CT_Transform, .name = str("playing"), .parent = game.anchors[Anchor_mm]);

    {
        game.playing.stump = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("stump"),
            .parent = game.playing.root,
            .sprite = { .id = SPRITE_STUMP, .layer = Layer_Background2 }
        );

        for (u32 i = 0; i < sprites[SPRITE_STUMP].n_tags; i++)
        {
            SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STUMP].tags_i + i];
            if (t->tag != SpriteTag_leg) continue;
            scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("stump_leg"),
                .parent = game.playing.stump,
                .sprite.id = SPRITE_STUMP_LEG,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .sprite.layer = Layer_Background1
            );
        }
    }

    {
        game.playing.dpad.root = scene_create_entity(game.scene, CT_Transform, .name = str("dpad"),
            .parent = game.anchors[Anchor_mb],
            .sprite.layer = Layer_Ui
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
        .parent = game.anchors[Anchor_mm],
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
        .parent = game.anchors[Anchor_mt],
        .local.pos.y = -200.0f,
        .local.scale = VEC2_ONE,
        .text.size = FONT_SIZE * 2.0f,
        .text.align = TextAlign_Center
    );

    game.playing.countdown = scene_create_entity(game.scene, CT_Transform | CT_Text | CT_Hidden, .name = str("countdown"),
        .parent = game.anchors[Anchor_mm],
        .text.size = FONT_SIZE * 4.0f,
        .text.align = TextAlign_Center,
        .text.layer = Layer_Debug
    );

    game.playing.player = (Loadout) { .bug = BugType_Stinkbug, .weapons = { WeaponType_Cannon1 } };

    game_playing_set_state(PlayingState_Starting);
}

void game_tick_loading(void)
{
    if (is_any_finger_down() || timer.game.time - game.loading.start_time > 4.0f)
    {
        scene_delete_entity(game.scene, game.loading.logo);
        scene_delete_entity(game.scene, game.loading.metamorph);
        buf_set(&game.loading, 0, sizeof(game.loading));
        game_init_menu();
    }
}

void game_tick_menu(void)
{
    game_init_playing();
}

void game_tick_playing(void)
{
    game_playing_tick_ui();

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
                UpgradeInfo* upgrade = &upgrades[game.playing.upgrades.o[i].id];
                Entity* description = scene_get_entity(game.scene, game.playing.upgrades.o[i].description);
                description->text.s = mrw_format(mem.frame, "{}\n{}", upgrade->name, upgrade->description);

                Entity* u = scene_get_entity(game.scene, game.playing.upgrades.o[i].box);
                FingerId f;
                if (!is_finger_pressed(&f, .at = u->world.pos, .wh = entity_sprite_size(u))) continue;
                game.playing.player.upgrades[game.playing.player.n_upgrades++] = game.playing.upgrades.o[i].id;

                Entity* root = scene_get_entity(game.scene, game.playing.upgrades.root);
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
                    Entity* timer = scene_get_entity(game.scene, game.playing.sim_timer);
                    timer->text.s = mrw_format(mem.frame, "{}\n{} - {}", (i32)(30.0f - game.playing.sim.time), (i32)game.playing.sim.player.hp, (i32)game.playing.sim.enemy.hp);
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
            game_tick_loading();
            break;
        case GameState_Menu:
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

    tweens_update(&tweens.game, game.scene, timer.game.dt);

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
            array_for_each_i(game.anchors, i)
            {
                Entity* anchor = scene_get_entity(game.scene, game.anchors[i]);
                anchor->world.pos = (vec2s){{ w * _anchors[i].x, h * _anchors[i].y }};
                entity_apply_world(anchor);
            }
        } break;

        default: break;
    }
    return SDL_APP_CONTINUE;
}

bool game_init(void)
{
    game.scene = game_new_scene();

    array_for_each_i(_anchors, i) {
        game.anchors[i] = scene_create_entity(game.scene, CT_Transform, .name = _anchor_names[i]);
    }

    // game_init_loading();
    game_init_playing();

    time_update_game();

    return true;
}
