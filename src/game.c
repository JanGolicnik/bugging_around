#define BUGGIN_GAME
#include "base.c"

#define MAX_SCENES 10

ENUM(GameState, u16)
{
    GameState_Loading = 0,
    GameState_Menu,
    GameState_Playing,
};

struct {
    bool in_background;
    GameState state;

    struct {
        BumpAllocator _frame;
        Allocator* frame;
        Allocator* stable;
    } mem;

    Scene scenes[MAX_SCENES];
    u32 n_scenes;
    Scene* scene;

    EntityHandle anchors[9];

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
        EntityHandle stump;
        f32 tick_accum;

        struct
        {
            EntityHandle root;
            EntityHandle bg;
            EntityHandle pad;
            FingerId finger;
        } dpad;

        SimInput input;
    } playing;
} game;

Scene* game_new_scene(void)
{
    if (game.n_scenes >= MAX_SCENES) mrw_abort("max number of scenes reached");
    Scene *scene = &game.scenes[game.n_scenes++];
    *scene = scene_new(game.mem.stable);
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

#define game_text(...) text(mrw_format(game.mem.frame, __VA_ARGS__))

void game_tick_ui(void)
{
    f32 dpad_radius = entity_sprite_size(scene_get_entity(game.scene, game.playing.dpad.bg)).x * .5f;
    Entity* pad = scene_get_entity(game.scene, game.playing.dpad.pad);
    if (is_finger_down_at(pad->world.pos.x, pad->world.pos.y, dpad_radius, &game.playing.dpad.finger))
    {
        pad->world.pos = finger_pos(game.playing.dpad.finger);
        entity_apply_world(pad);
        if (vec2_norm(pad->local.pos) > dpad_radius)
        {
            pad->local.pos = vec2_scale(vec2_normalize(pad->local.pos), dpad_radius);
            entity_apply_local(pad);
        }
    }
    else
    {
        pad->local.pos = VEC2_ZERO;
        entity_apply_local(pad);
    }

    game.playing.input.move = vec2_normalize(pad->local.pos);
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

    tween_game(game.loading.logo, world.scale, ((vec2s){{ 1.1f, 1.1f }}), 1.0f, EASE_OUT_ELASTIC, Tween_Bounce | Tween_World);

    game_fade_in(2.0f);

    game.loading.start_time = timer.game.time;
}

void game_init_menu(void)
{
    game.state = GameState_Menu;
}

void game_init_playing(void)
{
    game.state = GameState_Playing;

    sim_init(game.scene, game.anchors[Anchor_mm]);
//
//     EntityHandle leaves = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("leaves"),
//         .parent = sim.root,
//         .local.pos = scene_get_entity(game.scene, game.anchors[Anchor_mt])->world.pos,
//         .sprite.id = SPRITE_LEAVES,
//         .sprite.layer = Layer_Debug
//     );
//     for (u32 i = 0; i < sprites[SPRITE_LEAVES].n_tags; i++)
//     {
//         SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_LEAVES].tags_i + i];
//         if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
//         scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("leaf"),
//             .parent = leaves,
//             .sprite.id = SPRITE_LEAF,
//             .local.pos = t->pos,
//             .local.rot = t->rot,
//             .local.scale = (vec2s){{ t->tag == SpriteTag_leg_left ? 1.0f : 1.0f, -1.0f }}
//         );
//     }

    game.playing.stump = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("stump"),
        .parent = sim.root,
        .sprite.id = SPRITE_STUMP,
        .sprite.layer = Layer_Background2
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

    game.playing.dpad.root = scene_create_entity(game.scene, CT_Transform, .name = str("dpad"),
        .parent = game.anchors[Anchor_lb],
        .local.pos = vec2_adds(vec2_scale(sprite_size(SPRITE_DPAD_BG), 0.5f), 50.0f),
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

//     EntityHandle tes2 = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("woah"),
//         .sprite.text = str("HELLO"),
//         .sprite.layer = Layer_Debug,
//         .sprite.text_size = 128.0f
//     );
//     tween_game(tes2, sprite.text_size, FONT_BASE_SIZE * 10.0f, 1.0f, EASE_INOUT, .flags = Tween_Loop);
//
//     EntityHandle tes = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("woah2"),
//         .sprite.text = str("jaz\nsem\njan"),
//         .sprite.layer = Layer_Debug,
//         .sprite.tint = RGBA(1.0, 0.0, 0.0, 0.0),
//         .world.pos.y = 256.0f,
//         .world.scale = VEC2_ONE,
//     );
//     tween_game(tes, sprite.tint.a, 1.0f, .1f, EASE_INOUT, .flags = Tween_Loop);
}

void game_tick_loading(void)
{
    if (is_any_finger_down() || timer.game.time - game.loading.start_time > 4.0f)
    {
        scene_delete_entity(game.scene, game.loading.logo);
        scene_delete_entity(game.scene, game.loading.metamorph);
        memset(&game.loading, 0, sizeof(game.loading));
        game_init_menu();
    }
}

void game_tick_menu(void)
{
    game_init_playing();
}

void game_tick_playing(void)
{
    game_tick_ui();

    game.playing.tick_accum += timer.game.dt;
    i32 n_ticks = min(100, game.playing.tick_accum / SIM_DT);
    while (n_ticks-- > 0)
    {
        sim_tick(game.playing.input);
        game.playing.tick_accum -= SIM_DT;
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

    timer.game.tick++;
}

void game_update(void)
{
    if (game.in_background || !draw_is_ready()  || !audio_is_ready()) return;

    mrw_bump_reset(&game.mem._frame);

    draw.scaling = 2.0f;
    draw_set_size(1179 / 2, 2556 /2);

    time_update_game();
    tweens_update(&tweens.game, game.scene, timer.game.dt);

    RIPPLE( FORM( .width = FROM_CHILD, .height = FROM_CHILD), RECT( .color = RIPPLE_RGBA(0x2e2e2ebf), .radiusBR = .15f ) )
    {
        game_text("fps: {}", timer.game.avg_fps);
        if (button(str("print tree"))) scene_print_tree(scene_root(game.scene), 0);

        game_tick();
    }

    draw_scene(game.scene, timer.game.time);
}

void game_destroy(void)
{
    return;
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
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE: {
            vec2s size = draw_size();

            bool down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            bool motion = e->type == SDL_EVENT_MOUSE_MOTION;
            ripple_on_mouse_event(&input.ripple, (RippleMouseEvent) {
                .type = motion ? RippleEventType_MouseMove : (down ? RippleEventType_MousePress : RippleEventType_MouseRelease), .button = 0,
                .x = e->motion.x, .y = e->motion.y
            });

            input_on_finger(1, e->motion.x * draw.scaling - size.x * 0.5f, size.y * 0.5f - e->motion.y * draw.scaling, down, motion);
        } break;

        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            i32 w, h; SDL_GetWindowSizeInPixels(draw.window, &w, &h);
            input_on_finger(e->tfinger.fingerID, (e->tfinger.x - 0.5f) * w, (e->tfinger.y - 0.5f) * h, e->type == SDL_EVENT_FINGER_DOWN, e->type == SDL_EVENT_FINGER_MOTION);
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
    game.mem.stable = nullptr;
    game.mem._frame = (BumpAllocator){ MRW_BUMP_IMPL };
    game.mem.frame = (Allocator*)&game.mem._frame;

    game.scene = game_new_scene();

    array_for_each_i(_anchors, i) {
        game.anchors[i] = scene_create_entity(game.scene, CT_Transform, .name = _anchor_names[i]);
    }

    game_init_loading();
    // game_init_playing();

    return true;
}
