#include "atlas.h"
#define BUGGIN_SIM
#include "base.c"

#define MAX_COLLISIONS 1024
#define MAX_WEAPONS 8
#define MAX_UPGRADES 64

#define XStats X(fire_rate) X(damage) X(max_hp) X(armor)

#define X(name) Stat_##name,
ENUM(Stat, u8) { XStats Stat_Count };
#undef X

#define X(name) sstr(#name),
str _stat_names[Stat_Count] = { XStats };
#undef X

#define X(name) f32 name;
STRUCT(Stats)
{
    union {
        struct { XStats };
        f32 v[Stat_Count];
    };
};
#undef X

ENUM(UpgradeTrigger, u8)
{
    UpgradeTrigger_None,
    UpgradeTrigger_OnFire,
    UpgradeTrigger_OnHit,
    UpgradeTrigger_OnKill,
    UpgradeTrigger_OnDamaged,
};

STRUCT(UpgradeInfo)
{
    str name;
    Stats add;
    Stats mul;
    struct {
        UpgradeTrigger type;
        Stats add;
        Stats mul;
    } trigger;
    u32 max_stacks;
};

typedef u32 UpgradeInfoId;
UpgradeInfo upgrades[] = {
    {
        .name = sstr("upgrade1"),
        .mul.fire_rate = 1,
    },
    {
        .name = sstr("upgrade2"),
        .mul.fire_rate = 10,
    }
};

ENUM(BugType, u8)
{
    BugType_Stinkbug,
    BugType_Ladybug,
    BugType_Centipede,
    BugType_Count,
};
STRUCT(BugInfo)
{
    Stats base;
    u32 n_weapon_slots;
    SpriteId body;
    SpriteId leg;
    struct {
        SpriteId small;
        SpriteId big;
        SpriteId medium;
        SpriteId tail;
    } spine;
};
BugInfo bugs[BugType_Count] = {
    [BugType_Stinkbug]  = {
        .base = { .max_hp = 100.0f },
        .body = SPRITE_STINKBUG, .leg = SPRITE_STINKBUG_LEG
    },
    [BugType_Ladybug]   = {
        .base = { .max_hp = 100.0f },
        .body = SPRITE_LADYBUG, .leg = SPRITE_LADYBUG_LEG
    },
    [BugType_Centipede] = {
        .base = { .max_hp = 100.0f },
        .body = SPRITE_CENTIPEDE, .leg = SPRITE_CENTIPEDE_LEG,
        .spine = { SPRITE_CENTIPEDE_BODY_SMALL, SPRITE_CENTIPEDE_BODY_BIG, SPRITE_CENTIPEDE_BODY_MEDIUM, SPRITE_CENTIPEDE_TAIL }
    },
};

ENUM(WeaponType, u8)
{
    WeaponType_None = 0,
    WeaponType_Cannon1,
    WeaponType_Cannon2,
    WeaponType_Count,
};
STRUCT(WeaponInfo)
{
    Stats base;
    SpriteId sprite;
    SpriteId barrel;
};
WeaponInfo weapons[WeaponType_Count] = {
    [WeaponType_Cannon1] = { .base = { .fire_rate = 1.0f, .damage = 3.0f }, .sprite = SPRITE_CANNON1, .barrel = SPRITE_CANNON1_BARREL },
    [WeaponType_Cannon2] = { .base = { .fire_rate = 2.0f, .damage = 1.5f  }, .sprite = SPRITE_CANNON2, .barrel = SPRITE_CANNON2_BARREL },
};

STRUCT(Loadout)
{
    BugType bug;
    UpgradeInfoId upgrades[MAX_UPGRADES];
    u32 n_upgrades;
    WeaponType weapons[MAX_WEAPONS];
};

STRUCT(Bug)
{
    Loadout loadout;

    EntityHandle entity;
    Stats stats, add, mul;
    f32 hp;
    struct { u32 stacks; } upgrades[MAX_UPGRADES];
    struct {
        EntityHandle entity;
        EntityHandle barrels[8];
        u32 n_barrels;

        Stats stats;
        f32 next_shot_at;
        u32 barrel_i;
    } weapons[MAX_WEAPONS];
};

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
    mrw_rng _rng;
    mrw_rng* rng;

    EntityHandle root;
    EntityHandle arena;

    Bug player;
    Bug enemy;

    Collision collisions[MAX_COLLISIONS];
    u32 n_collisions;
} sim;

Bug* sim_bug_from_handle(EntityHandle handle)
{
    if (entity_handle_eq(handle, sim.player.entity)) return &sim.player;
    if (entity_handle_eq(handle, sim.enemy.entity)) return &sim.enemy;
    return nullptr;
}

f32 bug_stat_apply(f32 base, f32 add, f32 mul)
{
    return (base + add) * fmaxf(0.0f, 1.0f + mul);
}

void bug_recalculate(Bug* bug)
{
    bug->add = (Stats){ 0 };
    bug->mul = (Stats){ 0 };

    for (u32 i = 0; i < bug->loadout.n_upgrades; i++)
    {
        UpgradeInfo* u = &upgrades[bug->loadout.upgrades[i]];
        f32 stacks = (f32)bug->upgrades[i].stacks;
        for (u32 k = 0; k < Stat_Count; k++)
        {
            bug->add.v[k] += u->add.v[k] + u->trigger.add.v[k] * stacks;
            bug->mul.v[k] += u->mul.v[k] + u->trigger.mul.v[k] * stacks;
        }
    }

    {
        Stats* base = &bugs[bug->loadout.bug].base;
        for (u32 k = 0; k < Stat_Count; k++)
        {
            bug->stats.v[k] = bug_stat_apply(base->v[k], bug->add.v[k], bug->mul.v[k]);
        }
        bug->stats.armor = fmaxf(bug->stats.armor, 0.0f);
        bug->hp = fminf(bug->hp, bug->stats.max_hp);
    }

    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        WeaponType type = bug->loadout.weapons[i];
        if (type >= WeaponType_Count) type = WeaponType_None;
        Stats* base = &weapons[type].base;
        for (u32 k = 0; k < Stat_Count; k++)
        {
            bug->weapons[i].stats.v[k] = bug_stat_apply(base->v[k], bug->add.v[k], bug->mul.v[k]);
        }
        bug->weapons[i].stats.fire_rate = fmaxf(bug->weapons[i].stats.fire_rate, 0.01f);
    }
}


void bug_trigger(Bug* bug, UpgradeTrigger type)
{
    for (u32 i = 0; i < bug->loadout.n_upgrades; i++)
    {
        UpgradeInfo* u = &upgrades[bug->loadout.upgrades[i]];
        if (u->trigger.type != type) continue;
        if (u->max_stacks && bug->upgrades[i].stacks >= u->max_stacks) continue;
        bug->upgrades[i].stacks++;
    }

    bug_recalculate(bug);
}

void sim_tick_turrets(void)
{
    for (u32 side = 0; side < 2; side++)
    {
        Bug* bug = side == 0 ? &sim.player : &sim.enemy;
        Bug* other = side == 0 ? &sim.enemy : &sim.player;
        Entity* target = scene_get_entity(sim.scene, other->entity);
        if (!target) continue;

        for (u32 i = 0; i < MAX_WEAPONS; i++)
        {
            Entity* e = scene_get_entity(sim.scene, bug->weapons[i].entity);
            if (!e) continue;

            vec2s dir = vec2_normalize(vec2_sub(target->world.pos, e->world.pos));
            e->world.rot = atan2(dir.y, dir.x);
            entity_apply_world(e);

            if (timer.sim.time < bug->weapons[i].next_shot_at) continue;

            f32 interval = 1.0f / bug->weapons[i].stats.fire_rate;
            f32 next = bug->weapons[i].next_shot_at + interval;
            bug->weapons[i].next_shot_at = next > timer.sim.time ? next : timer.sim.time + interval;

            EntityHandle barrel_h = bug->weapons[i].barrels[bug->weapons[i].barrel_i++ % bug->weapons[i].n_barrels];
            Entity* barrel = scene_get_entity(sim.scene, barrel_h);
            if (!barrel) continue;
            tween_sim(barrel_h, local.pos.x, -20.0f, interval / 4.0f, EASE_OUT_BACK, Tween_Local | Tween_Bounce, .bounce = 1);
            SpriteTagInfo* t = sprite_get_tag(barrel->sprite.id, SpriteTag_muzzle);
            Transform world = entity_local_to_world(barrel, (Transform){ .pos = t->pos, .rot = t->rot, .scale = VEC2_ONE });
            scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Bullet | CT_Collision, .name = str("bullet"),
                .parent = sim.root,
                .owner = barrel->owner,
                .world = world,
                .sprite.id = SPRITE_BULLET,
                .sprite.layer = Layer_Debug,
                .collision = collision_from_sprite(SPRITE_BULLET, CollisionGroup_Bullet),
                .bullet.damage = bug->weapons[i].stats.damage,
            );
            bug_trigger(bug, UpgradeTrigger_OnFire);
        }
    }

    {
        EntityIter iter = { .include = CT_Bullet };
        while (scene_next_entity(sim.scene, &iter))
        {
            Entity* e = iter.entity;
            e->world.pos = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_Y, e->world.rot), -SIM_DT * 1000));
            entity_apply_world(e);
            if ((fabsf(e->world.pos.x) > draw_width() || fabsf(e->world.pos.y) > draw_height()))
            {
                scene_delete_entity(sim.scene, iter.handle);
            }
        }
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
        bool player = entity_handle_eq(iter.handle, sim.player.entity);

        if (player)
        {
            f32 strength = vec2_norm(sim.input.move);
            if (strength > 0.1f)
            {
                f32 want = vec2_angle(sim.input.move);
                f32 diff = remainderf(want - e->world.rot, TAU);
                f32 step = 1.0f * fminf(strength, 1.0f) * SIM_DT;
                e->world.rot += fmaxf(-step, fminf(diff, step));
                e->world.rot = remainderf(e->world.rot, TAU);
            }
            e->bug.target = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_X, e->world.rot), 1000.0f));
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
                e->bug.target = (vec2s){{ mrw_random_f32_s(sim.rng, -0.4f, 0.4f) * draw_width(), mrw_random_f32_s(sim.rng, -0.3f, 0.3f) * draw_height() }};
                e->bug.next_target_at = timer.sim.time + mrw_random_f32_s(sim.rng, 1.0f, 5.0f);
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

void sim_spawn_weapons(Bug* bug, EntityHandle body, SpriteId body_sprite)
{
    u32 slot = 0;
    for (u32 i = 0; i < sprites[body_sprite].n_tags && slot < MAX_WEAPONS; i++)
    {
        SpriteTagInfo* t = &sprite_tags[sprites[body_sprite].tags_i + i];
        if (t->tag != SpriteTag_turret) continue;

        u32 s = slot++;
        WeaponType type = bug->loadout.weapons[s];
        if (type == WeaponType_None || type >= WeaponType_Count) continue;

        WeaponInfo* w = &weapons[type];

        EntityHandle turret = scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Turret, .name = str("turret"),
            .parent = body,
            .local.pos = t->pos,
            .local.rot = t->rot,
            .sprite.id = w->sprite,
            .sprite.layer = Layer_Turrets,
        );
        for (u32 j = 0; j < sprites[w->sprite].n_tags; j++)
        {
            SpriteTagInfo* t = &sprite_tags[sprites[w->sprite].tags_i + j];
            if (t->tag != SpriteTag_barrel) continue;
            bug->weapons[s].barrels[bug->weapons[s].n_barrels++] =
                scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Barrel, .name = str("barrel"),
                    .parent = turret,
                    .local.pos = t->pos,
                    .local.rot = t->rot,
                    .sprite.id = w->barrel,
                    .sprite.layer = Layer_Barrels,
                );
        }
        bug->weapons[s].entity = turret;
    }
}

EntityHandle sim_spawn_stinkbug(Bug* bug)
{
}

EntityHandle sim_spawn_ladybug(Bug* bug)
{
    EntityHandle h = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("ladybug"),
        .parent = sim.root,
        .self_owned = true,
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
    sim_spawn_weapons(bug, body, SPRITE_LADYBUG);
    return h;
}

EntityHandle sim_spawn_centipede(Bug* bug)
{
    EntityHandle h = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("centipede"),
        .parent = sim.root,
        .self_owned = true,
        .collision = collision_from_sprite(SPRITE_CENTIPEDE, CollisionGroup_Bug)
    );
    EntityHandle head = scene_create_entity(sim.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = h,
        .sprite.id = SPRITE_CENTIPEDE,
        .sprite.layer = Layer_BugsHead,
    );

    sim_spawn_weapons(bug, head, SPRITE_CENTIPEDE);
    return h;
}

Bug sim_spawn_bug(Loadout loadout, vec2s pos, f32 rot)
{
    Bug bug = { .loadout = loadout };
    BugInfo* info = &bugs[loadout.bug];
    {
        bug.entity = scene_create_entity(sim.scene, CT_Transform | CT_Bug | CT_Collision, .name = str("stinkbug"),
            .parent = sim.root, .self_owned = true,
            .collision = collision_from_sprite(info->body, CollisionGroup_Bug),
        );
        EntityHandle body = scene_create_entity(sim.scene, CT_Transform | CT_Sprite, .name = str("sprite"),
            .parent = bug.entity,
            .sprite = { .id = info->body, .layer = Layer_BugsBodies }
        );

        u32 n_segments = 0;
        EntityHandle segments[10] = { 0 };

        SpriteInfo* body_info = &sprites[info->body];
        for (u32 i = 0; i < body_info->n_tags; i++)
        {
            SpriteTagInfo* t = &sprite_tags[body_info->tags_i + i];
            if (t->tag == SpriteTag_leg_left || t->tag == SpriteTag_leg_right) {
                EntityHandle joint = scene_create_entity(sim.scene, CT_Transform, .name = str("leg_joint"),
                    .parent = body,
                    .local = { .pos = t->pos, .rot = t->rot, .scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }} }
                );
                scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                    .parent = joint,
                    .sprite.id = info->leg,
                    .sprite.layer = Layer_BugsLegs,
                );
            }
            if (t->tag == SpriteTag_spine_small || t->tag == SpriteTag_spine_big || t->tag == SpriteTag_spine_medium || t->tag == SpriteTag_spine_tail)
            {
                SpriteId sprite = 0;
                switch(t->tag) {
                    case SpriteTag_spine_small: sprite = SPRITE_CENTIPEDE_BODY_SMALL; break;
                    case SpriteTag_spine_big: sprite = SPRITE_CENTIPEDE_BODY_BIG; break;
                    case SpriteTag_spine_medium: sprite = SPRITE_CENTIPEDE_BODY_MEDIUM; break;
                    case SpriteTag_spine_tail: sprite = SPRITE_CENTIPEDE_TAIL; break;
                }

                EntityHandle body = segments[n_segments++] =
                    scene_create_entity(sim.scene, CT_Transform | CT_Sprite | CT_Link | CT_Collision, .name = str("body"),
                        .parent = sim.root, .owner = h,
                        .sprite = { .id = sprite, .layer = Layer_BugsBodies }
                    );
            }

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
        }

        for (u32 i = 0; i < n_segments; i++)
        {
            Entity* e = scene_get_entity(sim.scene, segments[i]);
            e->link.follow = i == (n_segments - 1) ? h : segments[i + 1];
            Entity* follow = scene_get_entity(sim.scene, e->link.follow);
            e->link.dist = vec2_norm(sprite_get_tag(follow->sprite.id, SpriteTag_follow)->pos) * 0.85f;
            e->collision = collision_from_sprite(e->sprite.id, CollisionGroup_Bug);
        }
        sim_spawn_weapons(bug, body, info->body);
    }

    switch(loadout.bug)
    {
        case BugType_Stinkbug: bug.entity = sim_spawn_stinkbug(&bug); break;
        case BugType_Ladybug: bug.entity = sim_spawn_ladybug(&bug); break;
        case BugType_Centipede: bug.entity = sim_spawn_centipede(&bug); break;
        default: break;
    }

    Entity* e = scene_get_entity(sim.scene, bug.entity);
    e->world.pos = pos;
    e->world.rot = rot;
    entity_apply_world(e);

    bug_recalculate(&bug);
    bug.hp = bug.stats.max_hp;
    return bug;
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
            if (!FLAG_HAS(collision_table[ca->group], BIT(cb->group)) && !FLAG_HAS(collision_table[cb->group], BIT(ca->group))) continue;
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
                if (b->collision.group == CollisionGroup_Bug && !entity_handle_eq(a->owner, b->owner) && a->bullet.damage > 0.0f)
                {
                    Bug* shooter = sim_bug_from_handle(a->owner);
                    Bug* target = sim_bug_from_handle(b->owner);
                    if (target)
                    {
                        target->hp -= a->bullet.damage * 100.0f / (100.0f + target->stats.armor);
                        bug_trigger(shooter, UpgradeTrigger_OnHit);
                        bug_trigger(target, UpgradeTrigger_OnDamaged);
                    }
                    entity_disable(a, CT_Bullet | CT_Collision);
                    tween_sim(a == c.a ? c.ha : c.hb, sprite.opacity, 0.0f, 0.1f, EASE_OUT, .flags = Tween_Delete);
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

    // limit to arena
    {
        Entity* arena = scene_get_entity(sim.scene, sim.arena);
        SpriteTagInfo* arena_info = sprite_get_tag(arena->sprite.id, SpriteTag_collision);
        vec2s arena_pos = entity_get_tag_world_transform(arena, arena_info).pos;
        f32 arena_radius = arena_info->radius;
        EntityIter iter = { .include = CT_Collision | CT_Transform };
        while (scene_next_entity(sim.scene, &iter))
        {
            Entity* e = iter.entity;
            CollisionC* ca = &e->collision;

            if (ca->fixed || !FLAG_HAS(collision_table[ca->group], BIT(CollisionGroup_Arena))) continue;

            vec2s pos = entity_local_to_world_pos(e, e->collision.pos);

            f32 radius = arena_radius - ca->radius;
            vec2s to = vec2_sub(arena_pos, pos);
            f32 dist2 = vec2_norm2(to);
            if (dist2 < radius * radius) continue;

            f32 dist = sqrtf(dist2);
            vec2s normal = vec2_scale(to, 1.0f / dist);
            f32 depth = radius - dist;

            e->world.pos = vec2_sub(e->world.pos, vec2_scale(normal, depth));
            entity_apply_world(e);
        }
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

void sim_init(Scene* scene, EntityHandle root, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng rng)
{
    buf_set(&sim, 0, sizeof(sim));
    sim.scene = scene;
    sim._rng = rng;
    sim.rng = &sim._rng;
    sim.root = root;
    sim.arena = arena;
    Entity* a = scene_get_entity(scene, arena);
    Transform player_spawnpoint = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_player));
    Transform enemy_spawnpoint = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_enemy));
    sim.player = sim_spawn_bug(player, player_spawnpoint.pos, player_spawnpoint.rot);
    sim.enemy = sim_spawn_bug(enemy, enemy_spawnpoint.pos, enemy_spawnpoint.rot);
}

ENUM(SimTickResult, u8)
{
    SimTickResult_None,
    SimTickResult_Win,
    SimTickResult_Lose,
};

SimTickResult sim_tick(SimInput input)
{
    time_update_sim();
    tweens_update(&tweens.sim, sim.scene, SIM_DT);

    sim.input = input;

    bug_recalculate(&sim.player);
    bug_recalculate(&sim.enemy);

    sim_tick_bugs();
    sim_tick_turrets();
    sim_tick_links();
    sim_tick_collisions();

    if (sim.enemy.hp <= 0.0f)
    {
        return SimTickResult_Win;
    }

    if (sim.player.hp <= 0.0f)
    {
        return SimTickResult_Lose;
    }

    return SimTickResult_None;
}
