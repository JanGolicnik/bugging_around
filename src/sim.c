#define BUGGIN_SIM
#include "base.c"

#define MAX_COLLISIONS 1024

STRUCT(SimInput)
{
    vec2s move;
};

STRUCT(Collision)
{
    Entity* a, *b;
    EntityHandle ha, hb;
    vec2s normal;
    f32 depth;
};

struct {
    Scene* scene;

    SimInput input;

    EntityHandle root;
    EntityHandle stinkbug;
    EntityHandle enemy;
    u32 enemy_hits;
    f32 next_shot_at;
    f32 dead_at;

    Collision collisions[MAX_COLLISIONS];
    u32 n_collisions;
} sim;

void sim_tick_turrets(void)
{
    Entity* enemy = scene_get_entity(sim.scene, sim.enemy);
    if (!enemy) return;
    bool fire = timer.sim.time >= sim.next_shot_at;
    if (fire) sim.next_shot_at = timer.sim.time + 1.0f;

    EntityIter iter = { .include = CT_Turret };
    while (scene_next_entity(sim.scene, &iter))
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
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Bullet | CT_Collision, .name = str("bullet"),
                .parent = sim.root,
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
        while (scene_next_entity(sim.scene, &iter))
        {
            Entity* e = iter.entity;
            e->world.pos = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_Y, e->world.rot), -SIM_DT * 1000));
            entity_apply_world(e);
            if (n_out < 16 && (fabsf(e->world.pos.x) > draw_width() || fabsf(e->world.pos.y) > draw_height()))
            {
                out[n_out++] = iter.handle;
            }
        }
        for (u32 i = 0; i < n_out; i++) scene_delete_entity(sim.scene, out[i]);
    }
}

void sim_tick_bugs(void)
{
    const f32 Radius = 200.0f;
    EntityIter iter = { .include = CT_Bug };
    while (scene_next_entity(sim.scene, &iter))
    {
        Entity* e = iter.entity;
        Entity* sprite = entity_first_child_with(e, CT_Sprite);
        bool player = entity_handle_eq(iter.handle, sim.stinkbug);

        if (player)
        {
            e->bug.target = vec2_norm2(sim.input.move) > 0.001f
                ? vec2_add(e->world.pos, vec2_scale(sim.input.move, Radius * 2.0f))
                : e->world.pos;
        }

        e->bug.moving = vec2_distance(e->bug.target, e->world.pos) > Radius;

        if (e->bug.moving)
        {
            vec2s dir = vec2_normalize(vec2_sub(e->bug.target, e->world.pos));
            e->world.rot = atan2(dir.y, dir.x);
            e->world.pos = vec2_add(e->world.pos, vec2_scale(dir, 200.0f * SIM_DT));
            entity_apply_world(e);

            sprite->local.rot = sin(timer.sim.time * 10.0f) * 0.1;
            entity_apply_local(sprite);
        }
        else
        {
            sprite->local.rot += -sprite->local.rot * (1.0f - exp(-10.0f * SIM_DT));
            entity_apply_local(sprite);

            if (!player && e->bug.next_target_at < timer.sim.time)
            {
                e->bug.target = (vec2s){{ mrw_random_f32(-0.4f, 0.4f) * draw_width(), mrw_random_f32(-0.3f, 0.3f) * draw_height() }};
                e->bug.next_target_at = timer.sim.time + mrw_random_f32(1.0f, 5.0f);
            }
        }
    }

    {
        EntityIter iter = { .include = CT_Leg };
        while (scene_next_entity(sim.scene, &iter))
        {
            Entity* leg = iter.entity;
            Entity* bug = scene_get_entity(sim.scene, leg->owner);
            if (bug->bug.moving)
            {
                leg->local.rot = sin(timer.sim.time * 30.0f) * 0.1f;
            }
            else
            {
                leg->local.rot += -leg->local.rot * (1.0f - exp(-10.0f * SIM_DT));
            }
            entity_apply_local(leg);
        }
    }
}

EntityHandle sim_spawn_stinkbug(vec2s pos)
{
    EntityHandle h = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("stinkbug"),
        .parent = sim.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .collision = collision_from_sprite(SPRITE_STINKBUG, CollisionGroup_Bug),
    );
    EntityHandle body = scene_create_entity(sim.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_STINKBUG,
        .sprite.layer = Layer_BugsBodies
    );
    for (u32 i = 0; i < sprites[SPRITE_STINKBUG].n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_STINKBUG].tags_i + i];
        if (t->tag == SpriteTag_leg_left || t->tag == SpriteTag_leg_right)
        {
            EntityHandle joint = scene_create_entity(sim.scene, CT_Transform, .name = str("leg_joint"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
            );
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                .parent = joint,
                .sprite.id = SPRITE_STINKBUG_LEG,
                .sprite.layer = Layer_BugsLegs,
            );
        }
        else if (t->tag == SpriteTag_turret)
        {
            EntityHandle turret = scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Turret, .name = str("cannon !!"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .sprite.id = SPRITE_CANNON1,
                .sprite.layer = Layer_Turrets,
            );
            SpriteTagInfo* t = sprite_get_tag(SPRITE_CANNON1, SpriteTag_turret);
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Barrel, .name = str("barrel"),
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

EntityHandle sim_spawn_ladybug(vec2s pos)
{
    EntityHandle h = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("ladybug"),
        .parent = sim.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .collision = collision_from_sprite(SPRITE_LADYBUG, CollisionGroup_Bug),
    );
    EntityHandle body = scene_create_entity(sim.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_LADYBUG,
        .sprite.layer = Layer_BugsBodies
    );
    for (u32 i = 0; i < sprites[SPRITE_LADYBUG].n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[sprites[SPRITE_LADYBUG].tags_i + i];
        if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
        EntityHandle joint = scene_create_entity(sim.scene, CT_Transform, .name = str("leg_joint"),
            .parent = body,
            .local.pos = t->pos,
            .local.rot = t->rot,
            .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
        );
        scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
            .parent = joint,
            .sprite.id = SPRITE_LADYBUG_LEG,
            .sprite.layer = Layer_BugsLegs,
        );
    }
    return h;
}

EntityHandle sim_spawn_centipede(vec2s pos)
{
    EntityHandle h = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("centipede"),
        .parent = sim.root,
        .self_owned = true,
        .local.pos = pos,
        .local.scale = VEC2_ONE,
        .sprite.id = SPRITE_CENTIPEDE,
        .collision = collision_from_sprite(SPRITE_CENTIPEDE, CollisionGroup_Bug)
    );
    scene_create_entity(sim.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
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
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Link | CT_Collision, .name = str("body"),
                .parent = sim.root,
                .owner = h,
                .local.pos = pos,
                .sprite.id = sprite,
                .sprite.layer = Layer_BugsBodies,
            );

        for (u32 j = 0; j < sprites[sprite].n_tags; j++)
        {
            const SpriteTagInfo* t = &sprite_tags[sprites[sprite].tags_i + j];
            if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
            EntityHandle joint = scene_create_entity(sim.scene, CT_Transform, .name = str("leg_joint"),
                .parent = body,
                .local.pos = t->pos,
                .local.rot = t->rot,
                .local.scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }}
            );
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                .parent = joint,
                .sprite.id = SPRITE_CENTIPEDE_LEG,
                .sprite.layer = Layer_BugsLegs,
            );
        }
    }

    for (u32 i = 0; i < n_segments; i++)
    {
        Entity* e = scene_get_entity(sim.scene, segments[i]);
        e->link.follow = i == (n_segments - 1) ? h : segments[i + 1];
        Entity* follow = scene_get_entity(sim.scene, e->link.follow);
        e->link.dist = vec2_norm(sprite_get_tag(follow->sprite.id, SpriteTag_follow)->pos) * 0.85f;
        e->collision = collision_from_sprite(e->sprite.id, CollisionGroup_Bug);
    }
    return h;
}

void sim_tick_collisions(void)
{
    sim.n_collisions = 0;

    EntityIter iter = { .include = CT_Collision | CT_Transform };
    while (scene_next_entity(sim.scene, &iter) && sim.n_collisions < MAX_COLLISIONS)
    {
        Entity* a = iter.entity;
        CollisionC* ca = &a->collision;
        vec2s a_pos = entity_local_to_world_pos(a, a->collision.pos);

        EntityIter iter2 = iter;
        while (scene_next_entity(sim.scene, &iter2) && sim.n_collisions < MAX_COLLISIONS)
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
            sim.collisions[sim.n_collisions++] = (Collision){
                .a = a, .b = b,
                .ha = iter.handle, .hb = iter2.handle,
                .depth = radius - dist,
                .normal = (dist > 1e-6f) ? vec2_scale(aTob, 1.0f / dist) : (vec2s){ .x = 1.0f, .y = 0.0f }
            };
        }
    }

    for (u32 i = 0; i < sim.n_collisions; i++)
    {
        Collision c = sim.collisions[i];

        {
            Entity *a = c.a;
            Entity *b = c.b;
            if (entity_has_swap(&a, &b, CT_Bullet))
            {
                if (b->collision.group == CollisionGroup_Bug && !entity_handle_eq(a->owner, b->owner))
                {
                    tween_sim(a == c.a ? c.ha : c.hb, sprite.opacity, 0.0f, 0.1f, EASE_OUT, .flags = Tween_Delete);
                    a->owner = b->owner;
                    sim.enemy_hits++;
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

void sim_tick_links(void)
{
    EntityIter iter = { .include = CT_Link };
    while (scene_next_entity(sim.scene, &iter))
    {
        Entity* e = iter.entity;
        vec2s target = scene_get_entity(sim.scene, e->link.follow)->world.pos;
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

void sim_init(Scene* scene, EntityHandle parent)
{
    sim.scene = scene;

    sim.root = scene_create_entity(sim.scene, CT_Transform, .name = str("playing"),
        .parent = parent,
    );

    sim.stinkbug = sim_spawn_stinkbug((vec2s){{ 0.0f, -0.35f * draw_height() }});
    vec2s enemy_pos = {{ 0.0f, 0.25f * draw_height() }};
    sim.enemy = mrw_random_f32(0.0f, 1.0f) < 0.5f ? sim_spawn_ladybug(enemy_pos) : sim_spawn_centipede(enemy_pos);
}

void sim_tick(SimInput input)
{
    time_update_sim();
    tweens_update(&tweens.sim, sim.scene, SIM_DT);

    sim.input = input;

    if (sim.dead_at > 0.0f)
    {
        f32 t = timer.sim.time - sim.dead_at;
        if (t >= 3.0f && !sim.enemy.valid)
        {
            Entity* sb = scene_get_entity(sim.scene, sim.stinkbug);
            sb->local.pos = (vec2s){{ 0.0f, -0.2f * draw_height() }};
            entity_apply_local(sb);

            vec2s enemy_pos = {{ 0.0f, 0.15f * draw_height() }};
            sim.enemy = mrw_random_f32(0.0f, 1.0f) < 0.5f ? sim_spawn_ladybug(enemy_pos) : sim_spawn_centipede(enemy_pos);

            tween_sim(sim.root, world.pos, VEC2_ZERO, 2.0f, EASE_INOUT, Tween_World);
        }
        if (t >= 5.0f) sim.dead_at = 0.0f;
        return;
    }

    sim_tick_bugs();
    sim_tick_turrets();
    sim_tick_links();
    sim_tick_collisions();

    if (sim.enemy_hits >= 10)
    {
        {
            EntityHandle dead[16];
            u32 n_dead = 0;
            EntityIter iter = { .include = CT_Link };
            while (scene_next_entity(sim.scene, &iter)) dead[n_dead++] = iter.handle;
            for (u32 i = 0; i < n_dead; i++) scene_delete_entity(sim.scene, dead[i]);
        }
        {
            EntityHandle dead[100];
            u32 n_dead = 0;
            EntityIter iter = { .include = CT_Bullet };
            while (scene_next_entity(sim.scene, &iter)) dead[n_dead++] = iter.handle;
            for (u32 i = 0; i < n_dead; i++) scene_delete_entity(sim.scene, dead[i]);
        }
        scene_delete_entity(sim.scene, sim.enemy);

        sim.enemy = (EntityHandle){ 0 };
        sim.enemy_hits = 0;
        sim.dead_at = timer.sim.time;
        tween_sim(sim.root, world.pos, ((vec2s){{ 0.0f, draw_height() }}), 2.0f, EASE_INOUT, Tween_World);
    }
}
