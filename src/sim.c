#include "marrow/marrow.h"
#define BUGGIN_SIM
#include "base.c"

#define MAX_COLLISIONS 1024

#define SIM_TICK_RATE 60
#define SIM_DT (1.0f / (f32)SIM_TICK_RATE)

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

STRUCT(Sim) {
    Scene* scene;
    u64 ticks;
    f32 time;
    SimInput input;
    mrw_rng* rng;

    bool skip_ai;

    EntityHandle root;
    EntityHandle arena;

    Bug player;
    Bug enemy;

    Collision collisions[MAX_COLLISIONS];
    u32 n_collisions;
};

Bug* sim_bug_from_handle(Sim* sim, EntityHandle handle)
{
    if (entity_handle_eq(handle, sim->player.entity)) return &sim->player;
    if (entity_handle_eq(handle, sim->enemy.entity)) return &sim->enemy;
    return nullptr;
}

void bug_recalculate(Bug* bug)
{
    bug->stats = bugs[bug->loadout.bug].base;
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
            bug->stats.v[k] = stat_apply(base->v[k], bug->add.v[k], bug->mul.v[k]);
        }
        bug->stats.armor = fmaxf(bug->stats.armor, 0.0f);
        bug->hp = fminf(bug->hp, bug->stats.max_hp);
    }

    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        WeaponType type = bug->loadout.weapons[i];
        Stats* base = &weapons[type].base;
        bug->weapons[i].stats = *base;
        for (u32 k = 0; k < Stat_Count; k++)
        {
            bug->weapons[i].stats.v[k] = stat_apply(base->v[k], bug->add.v[k], bug->mul.v[k]);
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

void sim_tick_turrets(Sim* sim)
{
    for (u32 side = 0; side < 2; side++)
    {
        Bug* bug = side == 0 ? &sim->player : &sim->enemy;
        Bug* other = side == 0 ? &sim->enemy : &sim->player;
        Entity* target = scene_get_entity(sim->scene, other->entity);
        if (!target) continue;

        for (u32 i = 0; i < MAX_WEAPONS; i++)
        {
            Entity* e = scene_get_entity(sim->scene, bug->weapons[i].entity);
            if (!e) continue;

            vec2s dir = vec2_normalize(vec2_sub(target->world.pos, e->world.pos));
            e->world.rot = atan2(dir.y, dir.x);
            entity_apply_world(e);

            if (sim->time < bug->weapons[i].next_shot_at) continue;

            f32 interval = 1.0f / bug->weapons[i].stats.fire_rate;
            f32 next = bug->weapons[i].next_shot_at + interval;
            bug->weapons[i].next_shot_at = next > sim->time ? next : sim->time + interval;

            EntityHandle barrel_h = bug->weapons[i].barrels[bug->weapons[i].barrel_i++ % bug->weapons[i].n_barrels];
            Entity* barrel = scene_get_entity(sim->scene, barrel_h);
            if (!barrel) continue;
            tween_sim(barrel_h, local.pos.x, -20.0f, interval / 4.0f, EASE_OUT_BACK, Tween_Local | Tween_Bounce, .repeat = 1);
            SpriteTagInfo* t = sprite_get_tag(barrel->sprite.id, SpriteTag_muzzle);
            Transform world = entity_local_to_world(barrel, (Transform){ .pos = t->pos, .rot = t->rot, .scale = VEC2_ONE });
            scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Bullet | CT_Collision, .name = str("bullet"),
                .parent = sim->root,
                .owner = barrel->owner,
                .world = world,
                .sprite.id = SPRITE_BULLET,
                .sprite.layer = Layer_Bullet,
                .collision = collision_from_sprite(SPRITE_BULLET, CollisionGroup_Bullet),
                .bullet.damage = bug->weapons[i].stats.damage,
            );
            bug_trigger(bug, UpgradeTrigger_OnFire);
        }
    }

    {
        EntityIter iter = { .include = CT_Bullet };
        while (scene_next_entity(sim->scene, &iter))
        {
            Entity* e = iter.entity;
            e->world.pos = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_Y, e->world.rot), -SIM_DT * 1000));
            entity_apply_world(e);
            if (!sim->skip_ai)
            {
                if ((fabsf(e->world.pos.x) > draw_width() || fabsf(e->world.pos.y) > draw_height()))
                {
                    scene_delete_entity(sim->scene, iter.handle);
                }
            }
        }
    }
}

void sim_tick_bugs(Sim* sim)
{
    const f32 Radius = 200.0f;
    EntityIter iter = { .include = CT_Bug };
    while (scene_next_entity(sim->scene, &iter))
    {
        Entity* e = iter.entity;
        Entity* sprite = entity_first_child_with(e, CT_Sprite);
        bool player = entity_handle_eq(iter.handle, sim->player.entity);

        if (player)
        {
            f32 strength = vec2_norm(sim->input.move);
            if (strength > 0.1f)
            {
                f32 want = vec2_angle(sim->input.move);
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

            sprite->local.rot = sin(sim->time * 10.0f) * 0.1;
            entity_apply_local(sprite);
        }
        else
        {
            sprite->local.rot += -sprite->local.rot * (1.0f - exp(-10.0f * SIM_DT));
            entity_apply_local(sprite);

            if (!player && e->bug.next_target_at < sim->time)
            {
                e->bug.target = (vec2s){{ mrw_random_f32_s(sim->rng, -0.4f, 0.4f) * draw_width(), mrw_random_f32_s(sim->rng, -0.3f, 0.3f) * draw_height() }};
                e->bug.next_target_at = sim->time + mrw_random_f32_s(sim->rng, 1.0f, 5.0f);
            }
        }
    }

    {
        EntityIter iter = { .include = CT_Leg };
        while (scene_next_entity(sim->scene, &iter))
        {
            Entity* leg = iter.entity;
            Entity* bug = scene_get_entity(sim->scene, leg->owner);
            if (bug->bug.moving)
            {
                leg->local.rot = sin(sim->time * 30.0f) * 0.1f;
            }
            else
            {
                leg->local.rot += -leg->local.rot * (1.0f - exp(-10.0f * SIM_DT));
            }
            entity_apply_local(leg);
        }
    }
}

void sim_spawn_weapons(Scene* scene, Bug* bug, EntityHandle body, SpriteId body_sprite)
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

        EntityHandle turret = scene_create_entity(scene, CT_Transform | CT_Sprite | CT_Turret, .name = str("turret"),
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
                scene_create_entity(scene, CT_Transform | CT_Sprite | CT_Barrel, .name = str("barrel"),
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

Bug sim_spawn_bug(Sim* sim, Loadout loadout, vec2s pos, f32 rot)
{
    BugInfo* info = &bugs[loadout.bug];
    Bug bug = { .loadout = loadout };
    bug.entity = scene_create_entity(sim->scene, CT_Transform | CT_Bug | CT_Collision, .name = str("stinkbug"),
        .parent = sim->root, .self_owned = true,
        .world = { .pos = pos, .rot = rot, .scale = VEC2_ONE },
        .collision = collision_from_sprite(info->body, CollisionGroup_Bug),
    );

    EntityHandle body = scene_create_entity(sim->scene, CT_Transform | CT_Sprite, .name = str("sprite"),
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
            EntityHandle joint = scene_create_entity(sim->scene, CT_Transform, .name = str("leg_joint"),
                .parent = body,
                .local = { .pos = t->pos, .rot = t->rot, .scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }} }
            );
            scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                .parent = joint,
                .sprite.id = info->leg,
                .sprite.layer = Layer_BugsLegs,
            );
        }
        if (t->tag == SpriteTag_spine_small || t->tag == SpriteTag_spine_big || t->tag == SpriteTag_spine_medium || t->tag == SpriteTag_spine_tail)
        {
            SpriteId sprite = info->spine.small;
            switch(t->tag) {
                case SpriteTag_spine_big: sprite = info->spine.big; break;
                case SpriteTag_spine_medium: sprite = info->spine.medium; break;
                case SpriteTag_spine_tail: sprite = info->spine.tail; break;
                default: break;
            }

            EntityHandle body = segments[n_segments++] =
                scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Link | CT_Collision, .name = str("body"),
                    .parent = sim->root, .owner = bug.entity,
                    .sprite = { .id = sprite, .layer = Layer_BugsBodies }
                );

            for (u32 j = 0; j < sprites[sprite].n_tags; j++)
            {
                const SpriteTagInfo* t = &sprite_tags[sprites[sprite].tags_i + j];
                if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;
                EntityHandle joint = scene_create_entity(sim->scene, CT_Transform, .name = str("leg_joint"),
                    .parent = body,
                    .local = { .pos = t->pos, .rot = t->rot, .scale = (vec2s){{ 1.0f, t->tag == SpriteTag_leg_left ? -1.0f : 1.0f }} }
                );
                scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
                    .parent = joint,
                    .sprite = { .id = info->leg, .layer = Layer_BugsLegs }
                );
            }
        }
    }

    for (u32 i = 0; i < n_segments; i++)
    {
        Entity* e = scene_get_entity(sim->scene, segments[i]);
        e->link.follow = i == (n_segments - 1) ? bug.entity : segments[i + 1];
        Entity* follow = scene_get_entity(sim->scene, e->link.follow);
        e->link.dist = vec2_norm(sprite_get_tag(follow->sprite.id, SpriteTag_follow)->pos) * 0.85f;
        e->collision = collision_from_sprite(e->sprite.id, CollisionGroup_Bug);
    }

    sim_spawn_weapons(sim->scene, &bug, body, info->body);
    bug_recalculate(&bug);
    bug.hp = bug.stats.max_hp;
    return bug;
}

void sim_on_bullet_collision(Sim* sim, vec2s pos, Entity* bullet, Entity* e, EntityHandle handle)
{
    if (e->collision.group != CollisionGroup_Bug || entity_handle_eq(bullet->owner, e->owner) || bullet->bullet.damage <= 0.0f)
    {
        return;
    }

    Bug* shooter = sim_bug_from_handle(sim, bullet->owner);
    Bug* target = sim_bug_from_handle(sim, e->owner);
    if (target)
    {
        target->hp -= bullet->bullet.damage;
        if (shooter) bug_trigger(shooter, UpgradeTrigger_OnHit);
        bug_trigger(target, UpgradeTrigger_OnDamaged);
    }

    entity_disable(bullet, CT_Bullet | CT_Collision);
    tween_sim(handle, sprite.opacity, 0.0f, 0.1f, EASE_OUT, .flags = Tween_Delete);

    EntityHandle dmg = scene_create_entity(sim->scene, CT_Transform | CT_Text, .name = str("dmg"),
        .parent = sim->root,
        .world.pos = pos,
        .world.scale = VEC2_ONE,
        .sprite.layer = Layer_Debug
    );
    Entity* dmg_e = scene_get_entity(sim->scene, dmg);
    entity_set_text_sso(dmg_e, mrw_format(mem.frame, "{.1f}", (f32)bullet->bullet.damage));
    tween_sim(dmg, sprite.opacity, 0.0f, 0.5f, EASE_IN);
    tween_sim(dmg, world.pos.y, 100.0f, 0.6f, EASE_OUT, .flags = Tween_Delete | Tween_Relative);
}

void sim_tick_collisions(Sim* sim)
{
    sim->n_collisions = 0;

    EntityIter iter = { .include = CT_Collision | CT_Transform };
    while (scene_next_entity(sim->scene, &iter) && sim->n_collisions < MAX_COLLISIONS)
    {
        Entity* a = iter.entity;
        CollisionC* ca = &a->collision;
        vec2s a_pos = entity_local_to_world_pos(a, a->collision.pos);

        EntityIter iter2 = iter;
        while (scene_next_entity(sim->scene, &iter2) && sim->n_collisions < MAX_COLLISIONS)
        {
            Entity* b = iter2.entity;
            CollisionC* cb = &b->collision;
            if (!FLAG_HAS(collision_table[ca->group], BIT(cb->group)) && !FLAG_HAS(collision_table[cb->group], BIT(ca->group))) continue;
            if (entity_handle_eq(a->owner, b->owner)) continue;

            vec2s b_pos = entity_local_to_world_pos(b, cb->pos);

            f32 radius = ca->radius + cb->radius;
            vec2s aTob = vec2_sub(b_pos, a_pos);
            f32 dist2 = vec2_len2(aTob);
            if (dist2 >= radius * radius) continue;

            f32 dist = sqrtf(dist2);
            sim->collisions[sim->n_collisions++] = (Collision){
                .a = a, .b = b,
                .ha = iter.handle, .hb = iter2.handle,
                .depth = radius - dist,
                .normal = (dist > 1e-6f) ? vec2_scale(aTob, 1.0f / dist) : (vec2s){ .x = 1.0f, .y = 0.0f }
            };
        }
    }

    for (u32 i = 0; i < sim->n_collisions; i++)
    {
        Collision c = sim->collisions[i];

        Entity *a = c.a; Entity *b = c.b;
        if (entity_has_swap(&a, &b, CT_Bullet))
        {
            sim_on_bullet_collision(sim, vec2_add(c.b->world.pos, vec2_scale(c.normal, c.depth)), a, b, a == c.a ? c.ha : c.hb);
            continue;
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
        Entity* arena = scene_get_entity(sim->scene, sim->arena);
        SpriteTagInfo* arena_info = sprite_get_tag(arena->sprite.id, SpriteTag_collision);
        vec2s arena_pos = entity_get_tag_world_transform(arena, arena_info).pos;
        f32 arena_radius = arena_info->radius;
        EntityIter iter = { .include = CT_Collision | CT_Transform };
        while (scene_next_entity(sim->scene, &iter))
        {
            Entity* e = iter.entity;
            CollisionC* ca = &e->collision;

            if (entity_has(e, CT_Bullet) && vec2_distance(arena_pos, e->world.pos) > arena_radius)
            {
                scene_delete_entity(sim->scene, iter.handle);
                continue;
            }

            if (ca->fixed || !FLAG_HAS(collision_table[ca->group], BIT(CollisionGroup_Arena))) continue;

            vec2s pos = entity_local_to_world_pos(e, e->collision.pos);

            f32 radius = arena_radius - ca->radius;
            vec2s to = vec2_sub(arena_pos, pos);
            f32 dist2 = vec2_len2(to);
            if (dist2 < radius * radius) continue;

            f32 dist = sqrtf(dist2);
            vec2s normal = vec2_scale(to, 1.0f / dist);
            f32 depth = radius - dist;

            e->world.pos = vec2_sub(e->world.pos, vec2_scale(normal, depth));
            entity_apply_world(e);
        }
    }
}

void sim_tick_links(Sim* sim)
{
    EntityIter iter = { .include = CT_Link };
    while (scene_next_entity(sim->scene, &iter))
    {
        Entity* e = iter.entity;
        vec2s target = scene_get_entity(sim->scene, e->link.follow)->world.pos;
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

Sim sim_create(Scene* scene, EntityHandle root, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng* rng)
{
    Sim sim = { .scene = scene, .rng = rng, .root = root, .arena = arena };
    Entity* a = scene_get_entity(scene, arena);
    Transform ps = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_player));
    Transform es = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_enemy));
    sim.player = sim_spawn_bug(&sim, player, ps.pos, ps.rot);
    sim.enemy  = sim_spawn_bug(&sim, enemy,  es.pos, es.rot);
    return sim;
}

ENUM(SimTickResult, u8)
{
    SimTickResult_None,
    SimTickResult_Win,
    SimTickResult_Lose,
    SimTickResult_Timeout,
};

SimTickResult sim_tick(Sim* sim, SimInput input)
{
    sim->ticks++;
    sim->time = SIM_DT * sim->ticks;
    sim->input = input;
    if (sim->time > 30.0f) return SimTickResult_Timeout;

    tweens_update(&tweens.sim, sim->scene, SIM_DT);

    bug_recalculate(&sim->player);
    bug_recalculate(&sim->enemy);

    if (!sim->skip_ai) sim_tick_bugs(sim);
    sim_tick_turrets(sim);
    sim_tick_links(sim);
    sim_tick_collisions(sim);

    if (sim->enemy.hp <= 0.0f)  return SimTickResult_Win;
    if (sim->player.hp <= 0.0f) return SimTickResult_Lose;
    return SimTickResult_None;
}
