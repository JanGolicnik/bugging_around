#include "atlas.h"
#include "marrow/marrow.h"
#define BUGGIN_GAME
#include "base.c"

#define MAX_SCENES 10
#define MAX_COLLISIONS 1024

STRUCT(Collision)
{
    Entity* a, *b;
    EntityHandle ha, hb;
    vec2s normal;
    f32 depth;
};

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
        EntityHandle root;
        EntityHandle stinkbug;
        EntityHandle enemy;
        EntityHandle stump;
        u32 enemy_hits;
        f32 next_shot_at;
        f32 dead_at;

        struct
        {
            EntityHandle root;
            EntityHandle bg;
            EntityHandle pad;
            FingerId finger;
        } dpad;
    } playing;

    Collision collisions[MAX_COLLISIONS];
    u32 n_collisions;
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

void game_tick_turrets(void)
{
    Entity* enemy = scene_get_entity(game.scene, game.playing.enemy);
    if (!enemy) return;
    bool fire = timer.time >= game.playing.next_shot_at;
    if (fire) game.playing.next_shot_at = timer.time + 1.0f;

    EntityIter iter = { .include = CT_Turret };
    while (scene_next_entity(game.scene, &iter))
    {
        Entity* e = iter.entity;
        vec2s dir = vec2_normalize(vec2_sub(enemy->world.pos, e->world.pos));
        e->world.rot = atan2(dir.y, dir.x);
        entity_apply_world(e);

        if (fire)
        {
            Entity* barrel = entity_first_child_with(e, CT_Barrel);
            SpriteTagInfo* t = sprite_get_tag(barrel->sprite.id, SpriteTag_barrel);
            Transform world = entity_local_to_world(barrel, (Transform){ .pos = t->pos, .rot = t->rot, .scale = VEC2_ONE });
            scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Bullet | CT_Collision, .name = str("bullet"),
                .parent = game.playing.root,
                .owner = barrel->owner,
                .world = world,
                .sprite.id = SPRITE_BULLET,
                .sprite.layer = Layer_Debug,
                .collision = collision_from_sprite(SPRITE_BULLET, CollisionGroup_Bullet),
            );
        }
    }

    {
        EntityHandle out[16];
        u32 n_out = 0;
        EntityIter iter = { .include = CT_Bullet };
        while (scene_next_entity(game.scene, &iter))
        {
            Entity* e = iter.entity;
            e->world.pos = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_Y, e->world.rot), -timer.dt * 1000));
            entity_apply_world(e);
            if (n_out < 16 && (fabsf(e->world.pos.x) > draw_width() || fabsf(e->world.pos.y) > draw_height()))
            {
                out[n_out++] = iter.handle;
            }
        }
        for (u32 i = 0; i < n_out; i++) scene_delete_entity(game.scene, out[i]);
    }
}

void game_tick_bugs(void)
{
    const f32 Radius = 200.0f;
    EntityIter iter = { .include = CT_Bug };
    while (scene_next_entity(game.scene, &iter))
    {
        Entity* e = iter.entity;
        Entity* sprite = entity_first_child_with(e, CT_Sprite);
        bool player = entity_handle_eq(iter.handle, game.playing.stinkbug);

        if (player)
        {
            e->bug.target = vec2_norm2(input.dpad_dir) > 0.001f
                ? vec2_add(e->world.pos, vec2_scale(input.dpad_dir, Radius * 2.0f))
                : e->world.pos;
        }

        e->bug.moving = vec2_distance(e->bug.target, e->world.pos) > Radius;

        if (e->bug.moving)
        {
            vec2s dir = vec2_normalize(vec2_sub(e->bug.target, e->world.pos));
            e->world.rot = atan2(dir.y, dir.x);
            e->world.pos = vec2_add(e->world.pos, vec2_scale(dir, 200.0f * timer.dt));
            entity_apply_world(e);

            sprite->local.rot = sin(timer.time * 10.0f) * 0.1;
            entity_apply_local(sprite);
        }
        else
        {
            sprite->local.rot += -sprite->local.rot * (1.0f - exp(-10.0f * timer.dt));
            entity_apply_local(sprite);

            if (!player && e->bug.next_target_at < timer.time)
            {
                e->bug.target = (vec2s){{ mrw_random_f32(-0.4f, 0.4f) * draw_width(), mrw_random_f32(-0.3f, 0.3f) * draw_height() }};
                e->bug.next_target_at = timer.time + mrw_random_f32(1.0f, 5.0f);
            }
        }
    }

    {
        EntityIter iter = { .include = CT_Leg };
        while (scene_next_entity(game.scene, &iter))
        {
            Entity* leg = iter.entity;
            Entity* bug = scene_get_entity(game.scene, leg->owner);
            if (bug->bug.moving)
            {
                leg->local.rot = sin(timer.time * 30.0f) * 0.1f;
            }
            else
            {
                leg->local.rot += -leg->local.rot * (1.0f - exp(-10.0f * timer.dt));
            }
            entity_apply_local(leg);
        }
    }
}

EntityHandle spawn_stinkbug(vec2s pos)
{
    EntityHandle h = scene_create_entity(game.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("stinkbug"),
        .parent = game.playing.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .collision = collision_from_sprite(SPRITE_STINKBUG, CollisionGroup_Bug),
    );
    EntityHandle body = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_STINKBUG,
        .sprite.layer = Layer_BugsBodies
    );
    for (u32 i = 0; i < sprites[SPRITE_STINKBUG].n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STINKBUG].tags_i + i];
        if (t->tag == SpriteTag_leg_left || t->tag == SpriteTag_leg_right)
        {
            EntityHandle joint = scene_create_entity(game.scene, CT_Transform, .name = str("leg_joint"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
            );
            scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                .parent = joint,
                .sprite.id = SPRITE_STINKBUG_LEG,
                .sprite.layer = Layer_BugsLegs,
            );
        }
        else if (t->tag == SpriteTag_turret)
        {
            EntityHandle turret = scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Turret, .name = str("cannon !!"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .sprite.id = SPRITE_CANNON1,
                .sprite.layer = Layer_Turrets,
            );
            SpriteTagInfo* t = sprite_get_tag(SPRITE_CANNON1, SpriteTag_turret);
            scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Barrel, .name = str("barrel"),
                .parent = turret,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .sprite.id = SPRITE_CANNON1_BARREL,
                .sprite.layer = Layer_Barrels,
            );
        }
    }
    return h;
}

EntityHandle spawn_ladybug(vec2s pos)
{
    EntityHandle h = scene_create_entity(game.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("ladybug"),
        .parent = game.playing.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .collision = collision_from_sprite(SPRITE_LADYBUG, CollisionGroup_Bug),
    );
    EntityHandle body = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_LADYBUG,
        .sprite.layer = Layer_BugsBodies
    );
    for (u32 i = 0; i < sprites[SPRITE_LADYBUG].n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_LADYBUG].tags_i + i];
        if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
        EntityHandle joint = scene_create_entity(game.scene, CT_Transform, .name = str("leg_joint"),
            .parent = body,
            .local.pos = t->pos,
            .local.rot = t->rot,
            .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
        );
        scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
            .parent = joint,
            .sprite.id = SPRITE_LADYBUG_LEG,
            .sprite.layer = Layer_BugsLegs,
        );
    }
    return h;
}

EntityHandle spawn_centipede(vec2s pos)
{
    EntityHandle h = scene_create_entity(game.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("centipede"),
        .parent = game.playing.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .sprite.id = SPRITE_CENTIPEDE,
        .collision = collision_from_sprite(SPRITE_CENTIPEDE, CollisionGroup_Bug)
    );
    scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_CENTIPEDE,
        .sprite.layer = Layer_BugsHead,
    );

    u32 n_segments = 0;
    EntityHandle segments[10] = { 0 };
    for (i32 i = sprites[SPRITE_CENTIPEDE].n_tags - 1; i >= 0; i--)
    {
        const SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_CENTIPEDE].tags_i + i];
        SpriteId sprite = SPRITE_COUNT;
        if (t->tag == SpriteTag_spine_small) sprite = SPRITE_CENTIPEDE_BODY_SMALL;
        else if (t->tag == SpriteTag_spine_big) sprite = SPRITE_CENTIPEDE_BODY_BIG;
        else if (t->tag == SpriteTag_spine_medium) sprite = SPRITE_CENTIPEDE_BODY_MEDIUM;
        else if (t->tag == SpriteTag_spine_tail) sprite = SPRITE_CENTIPEDE_TAIL;
        else continue;

        EntityHandle body = segments[n_segments++] =
            scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Link | CT_Collision, .name = str("body"),
                .parent = game.playing.root,
                .owner = h,
                .local.pos = pos,
                .sprite.id = sprite,
                .sprite.layer = Layer_BugsBodies,
            );

        for (u32 j = 0; j < sprites[sprite].n_tags; j++)
        {
            const SpriteTagInfo* t = &sprite_tags[sprites[sprite].tags_i + j];
            if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
            EntityHandle joint = scene_create_entity(game.scene, CT_Transform, .name = str("leg_joint"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
            );
            scene_create_entity(game.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                .parent = joint,
                .sprite.id = SPRITE_CENTIPEDE_LEG,
                .sprite.layer = Layer_BugsLegs,
            );
        }
    }

    for (u32 i = 0; i < n_segments; i++)
    {
        Entity* e = scene_get_entity(game.scene, segments[i]);
        e->link.follow = i == (n_segments - 1) ? h : segments[i + 1];
        Entity* follow = scene_get_entity(game.scene, e->link.follow);
        e->link.dist = vec2_norm(sprite_get_tag(follow->sprite.id, SpriteTag_follow)->pos) * 0.85f;
        e->collision = collision_from_sprite(e->sprite.id, CollisionGroup_Bug);
    }
    return h;
}

#define game_text(...) text(mrw_format(game.mem.frame, __VA_ARGS__))

void game_tick_collisions(void)
{
    game.n_collisions = 0;

    EntityIter iter = { .include = CT_Collision | CT_Transform };
    while (scene_next_entity(game.scene, &iter) && game.n_collisions < MAX_COLLISIONS)
    {
        Entity* a = iter.entity;
        CollisionC* ca = &a->collision;
        vec2s a_pos = entity_local_to_world_pos(a, a->collision.pos);

        EntityIter iter2 = iter;
        while (scene_next_entity(game.scene, &iter2) && game.n_collisions < MAX_COLLISIONS)
        {
            Entity* b = iter2.entity;
            CollisionC* cb = &b->collision;
            if (!FLAG_HAS(collision_table[ca->group], cb->group) && !FLAG_HAS(collision_table[cb->group], ca->group)) continue;
            if (entity_handle_eq(a->owner, b->owner)) continue;

            vec2s b_pos = entity_local_to_world_pos(b, cb->pos);

            f32 radius = ca->radius + cb->radius;
            vec2s aTob = vec2_sub(b_pos, a_pos);
            f32 dist2 = vec2_norm2(aTob);
            if (dist2 >= radius * radius) continue;

            f32 dist = sqrtf(dist2);
            game.collisions[game.n_collisions++] = (Collision){
                .a = a, .b = b,
                .ha = iter.handle, .hb = iter2.handle,
                .depth = radius - dist,
                .normal = (dist > 1e-6f) ? vec2_scale(aTob, 1.0f / dist) : (vec2s){ .x = 1.0f, .y = 0.0f }
            };
        }
    }

    for (u32 i = 0; i < game.n_collisions; i++)
    {
        Collision c = game.collisions[i];

        {
            Entity *a = c.a;
            Entity *b = c.b;
            if (entity_has_swap(&a, &b, CT_Bullet))
            {
                if (b->collision.group == CollisionGroup_Bug && !entity_handle_eq(a->owner, b->owner))
                {
                    tween(a == c.a ? c.ha : c.hb, sprite.opacity, 0.0f, 0.1f, EASE_OUT, .flags = Tween_Delete);
                    a->owner = b->owner;
                    game.playing.enemy_hits++;
                }
                continue;
            }
        }

        if (c.a->collision.fixed && c.b->collision.fixed) continue;
        f32 t = c.a->collision.fixed ? 0.0f : (c.b->collision.fixed ? 1.0f : 0.5f);
        c.a->world.pos = vec2_sub(c.a->world.pos, vec2_scale(c.normal, c.depth * t));
        c.b->world.pos = vec2_add(c.b->world.pos, vec2_scale(c.normal, c.depth * (1.0f - t)));
        entity_apply_world(c.a);
        entity_apply_world(c.b);
    }
}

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

    input.dpad_dir = vec2_normalize(pad->local.pos);
}

void game_tick_links(void)
{
    EntityIter iter = { .include = CT_Link };
    while (scene_next_entity(game.scene, &iter))
    {
        Entity* e = iter.entity;
        vec2s target = scene_get_entity(game.scene, e->link.follow)->world.pos;
        vec2s diff = vec2_sub(e->world.pos, target);
        f32 len = vec2_len(diff);

        if (len > e->link.dist)
        {
            float k = e->link.dist / len;
            e->world.pos.x = target.x + diff.x * k;
            e->world.pos.y = target.y + diff.y * k;
            e->world.rot   = atan2f(-diff.y, -diff.x);
        }

        entity_apply_world(e);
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

    tween(fade, sprite.opacity, 0.0f, 1.0f, EASE_OUT, Tween_Delete, .delay = delay);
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

    tween(game.loading.logo, world.scale, ((vec2s){{ 1.1f, 1.1f }}), 1.0f, EASE_OUT_ELASTIC, Tween_Bounce | Tween_World);

    game_fade_in(2.0f);

    game.loading.start_time = timer.time;
}

void game_init_menu(void)
{
    game.state = GameState_Menu;
}

void game_init_playing(void)
{
    game.state = GameState_Playing;

    game.playing.root = scene_create_entity(game.scene, CT_Transform, .name = str("playing"),
        .parent = game.anchors[Anchor_mm],
    );

    game.playing.stinkbug = spawn_stinkbug((vec2s){{ 0.0f, -0.35f * draw_height() }});
    vec2s enemy_pos = {{ 0.0f, 0.25f * draw_height() }};
    game.playing.enemy = mrw_random_f32(0.0f, 1.0f) < 0.5f ? spawn_ladybug(enemy_pos) : spawn_centipede(enemy_pos);
//
//     EntityHandle leaves = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("leaves"),
//         .parent = game.playing.root,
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
        .parent = game.playing.root,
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
//     tween(tes2, sprite.text_size, FONT_BASE_SIZE * 10.0f, 1.0f, EASE_INOUT, .flags = Tween_Loop);
//
//     EntityHandle tes = scene_create_entity(game.scene, CT_Transform | CT_Sprite, .name = str("woah2"),
//         .sprite.text = str("jaz\nsem\njan"),
//         .sprite.layer = Layer_Debug,
//         .sprite.tint = RGBA(1.0, 0.0, 0.0, 0.0),
//         .world.pos.y = 256.0f,
//         .world.scale = VEC2_ONE,
//     );
//     tween(tes, sprite.tint.a, 1.0f, .1f, EASE_INOUT, .flags = Tween_Loop);
}

void game_tick_loading(void)
{
    if (is_any_finger_down() || timer.time - game.loading.start_time > 4.0f)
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

    if (game.playing.dead_at > 0.0f)
    {
        f32 t = timer.time - game.playing.dead_at;
        if (t >= 3.0f && !game.playing.enemy.valid)
        {
            Entity* sb = scene_get_entity(game.scene, game.playing.stinkbug);
            sb->local.pos = (vec2s){{ 0.0f, -0.2f * draw_height() }};
            entity_apply_local(sb);

            vec2s enemy_pos = {{ 0.0f, 0.15f * draw_height() }};
            game.playing.enemy = mrw_random_f32(0.0f, 1.0f) < 0.5f ? spawn_ladybug(enemy_pos) : spawn_centipede(enemy_pos);

            tween(game.playing.root, world.pos, VEC2_ZERO, 2.0f, EASE_INOUT, Tween_World);
        }
        if (t >= 5.0f) game.playing.dead_at = 0.0f;
        return;
    }

    game_tick_bugs();
    game_tick_turrets();
    game_tick_links();
    game_tick_collisions();

    if (game.playing.enemy_hits >= 10)
    {
        {
            EntityHandle dead[16];
            u32 n_dead = 0;
            EntityIter iter = { .include = CT_Link };
            while (scene_next_entity(game.scene, &iter)) dead[n_dead++] = iter.handle;
            for (u32 i = 0; i < n_dead; i++) scene_delete_entity(game.scene, dead[i]);
        }
        {
            EntityHandle dead[100];
            u32 n_dead = 0;
            EntityIter iter = { .include = CT_Bullet };
            while (scene_next_entity(game.scene, &iter)) dead[n_dead++] = iter.handle;
            for (u32 i = 0; i < n_dead; i++) scene_delete_entity(game.scene, dead[i]);
        }
        scene_delete_entity(game.scene, game.playing.enemy);

        game.playing.enemy = (EntityHandle){ 0 };
        game.playing.enemy_hits = 0;
        game.playing.dead_at = timer.time;
        tween(game.playing.root, world.pos, ((vec2s){{ 0.0f, draw_height() }}), 2.0f, EASE_INOUT, Tween_World);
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

    timer.tick++;
}

void game_update(void)
{
    if (game.in_background || !draw_is_ready()  || !audio_is_ready()) return;

    mrw_bump_reset(&game.mem._frame);

    draw.scaling = 2.0f;
    draw_set_size(1179 / 2, 2556 /2);

    time_update();

    tweens_update(game.scene, timer.dt);

    RIPPLE( FORM( .width = FROM_CHILD, .height = FROM_CHILD), RECT( .color = RIPPLE_RGBA(0x2e2e2ebf), .radiusBR = .15f ) )
    {
        game_text("fps: {}", timer.avg_fps);
        if (button(str("print tree"))) scene_print_tree(scene_root(game.scene), 0);

        game_tick();
    }

    draw_scene(game.scene, timer.time);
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
