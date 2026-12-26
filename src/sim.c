#define BUGGIN_SIM
#include "base.c"

#define MAX_COLLISIONS 1024
#define MAX_SEGMENTS   10
#define MAX_LEGS       64
#define MAX_BARRELS    3

#define SIM_TICK_RATE 60
#define SIM_DT (1.0f / (f32)SIM_TICK_RATE)
#define SIM_DURATION 30.0f

#define BUG_SPEED       200.0f
#define BUG_TURN_SPEED  1.0f
#define BUG_STOP_RADIUS 200.0f
#define BULLET_SPEED    1000.0f

#define sim_cosmetic(...) do { if (!sim->simulated) { __VA_ARGS__; } } while(0)
#define tween_sim(...) _tween(&sim->tweens, __VA_ARGS__)

STRUCT(BugWeapon)
{
    EntityHandle entity;
    EntityHandle barrels[MAX_BARRELS];
    u32 n_barrels;

    Stats stats;
    f32 next_shot_at;
    u32 barrel_i;
};

STRUCT(BugEffect)
{
    u32 stacks;
    f32 counter;
};

STRUCT(BugUpgrade)
{
    u32 stacks;
    u32 last_tick;
};

STRUCT(Bug)
{
    Loadout loadout;

    EntityHandle entity;
    EntityHandle hpbar;
    EntityHandle hpbar_bar;
    EntityHandle body;
    EntityHandle segments[MAX_SEGMENTS];
    u32 n_segments;
    EntityHandle legs[MAX_LEGS];
    u32 n_legs;

    Stats stats, add, mul;
    f32 hp;
    f32 stunned_until;
    BugEffect effects[Effect_Count];
    BugUpgrade upgrades[MAX_UPGRADES];
    BugWeapon weapons[MAX_WEAPONS];
};

STRUCT(SimInput)
{
    vec2s move;
};

STRUCT(Collision)
{
    EntityHandle ha, hb;
    vec2s normal;
    f32 depth;
};

STRUCT(Sim) {
    Scene* scene;
    u64 ticks;
    f32 time;
    SimInput input;
    mrw_rng rng; // for important stuff
    mrw_rng* rng2; // for unimportant stuff
    f32 hp_mul;

    Tweens tweens;

    bool simulated;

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

Stats sim_apply_stats(Stats stats, Stats* add, Stats* mul)
{
    for (u32 k = 0; k < Stat_Count; k++) stats.v[k] = stat_apply(stats.v[k], add->v[k], mul->v[k]);
    return stats;
}

void sim_recalculate_stats(Sim* sim, Bug* bug)
{
    bug->add = (Stats){ 0 };
    bug->mul = (Stats){ 0 };
    for (u32 i = 0; i < bug->loadout.n_upgrades; i++) {
        UpgradeInfo* u = &upgrades[bug->loadout.upgrades[i]];
        f32 stacks = (f32)bug->upgrades[i].stacks;
        for (u32 k = 0; k < Stat_Count; k++) {
            bug->add.v[k] += u->add.v[k] + u->trigger.add.v[k] * stacks;
            bug->mul.v[k] += u->mul.v[k] + u->trigger.mul.v[k] * stacks;
        }
    }

    Stats base = bugs[bug->loadout.bug].base;
    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        base.armor += weapons[bug->loadout.weapons[i]].base.armor;
        base.max_hp += weapons[bug->loadout.weapons[i]].base.max_hp;
    }

    bug->stats = sim_apply_stats(base, &bug->add, &bug->mul);
    bug->stats.armor = fmaxf(bug->stats.armor, 0.0f);
    bug->stats.max_hp *= sim->hp_mul;
    bug->hp = fminf(bug->hp, bug->stats.max_hp);

    f32 weapon_mul = bugs[bug->loadout.bug].weapon_scale;
    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        BugWeapon* w = &bug->weapons[i];
        w->stats = sim_apply_stats(weapons[bug->loadout.weapons[i]].base, &bug->add, &bug->mul);
        w->stats.fire_rate = fmaxf(w->stats.fire_rate, 0.01f);
        w->stats.damage *= weapon_mul;
    }
}

void sim_recalculate(Sim* sim)
{
    sim_recalculate_stats(sim, &sim->player);
    sim_recalculate_stats(sim, &sim->enemy);
}

void bug_trigger(Sim* sim, Bug* bug, UpgradeTrigger type)
{
    bool any_triggered = false;
    for (u32 i = 0; i < bug->loadout.n_upgrades; i++)
    {
        UpgradeInfo* u = &upgrades[bug->loadout.upgrades[i]];
        if (u->trigger.type != type) continue;
        if (u->max_stacks && bug->upgrades[i].stacks >= u->max_stacks) continue;
        bug->upgrades[i].stacks++;
        bug->upgrades[i].last_tick = sim->ticks;
        any_triggered = true;
    }

    if (any_triggered)
        sim_recalculate_stats(sim, bug);
}

void sim_spawn_legs(Sim* sim, Bug* bug, EntityHandle parent, SpriteId parent_sprite)
{
    if (sim->simulated) return;
    SpriteId leg_sprite = bugs[bug->loadout.bug].leg;
    SpriteInfo* info = &sprites[parent_sprite];
    for (u32 i = 0; i < info->n_tags && bug->n_legs < MAX_LEGS; i++)
    {
        SpriteTagInfo* t = &sprite_tags[info->tags_i + i];
        if (t->tag != SpriteTag_leg_left && t->tag != SpriteTag_leg_right) continue;

        f32 flip = t->tag == SpriteTag_leg_left ? -1.0f : 1.0f;
        EntityHandle joint = scene_create_entity(sim->scene, CT_Transform, .name = str("leg_joint"),
            .parent = parent,
            .local = { .pos = t->pos, .rot = t->rot, .scale = (vec2s){{ 1.0f, flip }} }
        );
        bug->legs[bug->n_legs++] = scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Leg, .name = str("leg"),
            .parent = joint,
            .sprite = { .id = leg_sprite, .layer = Layer_BugsLegs }
        );
    }
}

EntityHandle sim_create_dot(Scene* scene, EntityHandle parent, vec2s pos, f32 size, vec4s color)
{
    return scene_create_entity(scene, CT_Transform | CT_Sprite, .name = str("dot"),
        .parent = parent,
        .world = { .pos = pos, .scale = vec2_splat(size / sprite_size(SPRITE_BULLET).x) },
        .sprite = { .id = SPRITE_BULLET, .tint = color }
    );
}

void sim_create_weapon_dots(Scene* scene, EntityHandle parent, vec2s pos, Loadout* l, WeaponType type)
{
    const f32 size = 26.0f;
    for (u32 i = 0; i < WeaponType_Count; i++)
    {
        WeaponInfo* info = &weapons[i];
        if (info->variant_of != weapon_base(type)) continue;

        u32 n = loadout_affinity_count(l, info->affinity);
        for (u32 j = 0; j < info->affinity_count; j++)
        {
            f32 x = ((f32)j - (info->affinity_count - 1) * 0.5f) * size;
            sim_create_dot(scene, parent, vec2_add(pos, vec2_x(x)), size, j < n ? affinity_colors[info->affinity] : COLOR_GRAY);
        }
        pos.y -= size;
    }
}

void sim_spawn_weapons(Sim* sim, Bug* bug)
{
    u32 slot = 0;
    for (u32 s = 0; s <= bug->n_segments; s++)
    {
        EntityHandle parent = s == 0 ? bug->body : bug->segments[bug->n_segments - s];
        SpriteInfo* parent_info = &sprites[scene_get_entity(sim->scene, parent)->sprite.id];
        for (u32 i = 0; i < parent_info->n_tags && slot < MAX_WEAPONS; i++)
        {
            SpriteTagInfo* mount = &sprite_tags[parent_info->tags_i + i];
            if (mount->tag != SpriteTag_turret) continue;

            BugWeapon* w = &bug->weapons[slot];
            WeaponType type = bug->loadout.weapons[slot++];
            if (type == WeaponType_None || type >= WeaponType_Count) continue;

            WeaponInfo* info = &weapons[type];
            w->entity = scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Turret | CT_Description, .name = str("turret"),
                .parent = parent,
                .description = { .name = info->name, .text = info->description },
                .local.pos = mount->pos,
                .local.rot = mount->rot,
                .local.scale = vec2_splat(bugs[bug->loadout.bug].weapon_scale),
                .sprite.id = info->sprite,
                .sprite.tint = info->tint,
                .sprite.layer = Layer_Turrets,
            );

            SpriteInfo* turret = &sprites[info->sprite];
            for (u32 j = 0; j < turret->n_tags && w->n_barrels < MAX_BARRELS; j++)
            {
                SpriteTagInfo* t = &sprite_tags[turret->tags_i + j];
                if (t->tag != SpriteTag_barrel) continue;
                w->barrels[w->n_barrels++] = scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Barrel, .name = str("barrel"),
                    .parent = w->entity,
                    .local.pos = t->pos,
                    .local.rot = t->rot,
                    .sprite.id = info->barrel,
                    .sprite.layer = Layer_Barrels,
                );
            }

            vec2s dots_pos = vec2_sub(scene_get_entity(sim->scene, w->entity)->world.pos, vec2_y(40.0f));
            EntityHandle dots = scene_create_entity(sim->scene, CT_Transform, .name = str("weapon_dots"),
                .parent = parent,
                .world = { .pos = dots_pos, .scale = VEC2_ONE },
                .sprite.layer = Layer_Hpbar2
            );
            sim_create_weapon_dots(sim->scene, dots, dots_pos, &bug->loadout, type);
        }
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
    bug.body = scene_create_entity(sim->scene, CT_Transform | CT_Sprite, .name = str("sprite"),
        .parent = bug.entity,
        .sprite = { .id = info->body, .layer = Layer_BugsBodies }
    );
    sim_spawn_legs(sim, &bug, bug.body, info->body);

    SpriteInfo* body_info = &sprites[info->body];
    for (u32 i = 0; i < body_info->n_tags && bug.n_segments < MAX_SEGMENTS; i++)
    {
        SpriteId sprite;
        switch (sprite_tags[body_info->tags_i + i].tag)
        {
            case SpriteTag_spine_small:  sprite = info->spine.small;  break;
            case SpriteTag_spine_medium: sprite = info->spine.medium; break;
            case SpriteTag_spine_big:    sprite = info->spine.big;    break;
            case SpriteTag_spine_tail:   sprite = info->spine.tail;   break;
            default: continue;
        }

        EntityHandle segment = bug.segments[bug.n_segments++] = scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Link | CT_Collision, .name = str("body"),
            .parent = sim->root, .owner = bug.entity,
            .sprite = { .id = sprite, .layer = Layer_BugsBodies },
            .collision = collision_from_sprite(sprite, CollisionGroup_Bug),
        );
        sim_spawn_legs(sim, &bug, segment, sprite);
    }

    for (u32 i = bug.n_segments; i-- > 0;)
    {
        bool last = i == bug.n_segments - 1;
        Entity* e = scene_get_entity(sim->scene, bug.segments[i]);
        e->link.follow = last ? bug.entity : bug.segments[i + 1];
        SpriteId follow_sprite = last ? info->body : scene_get_entity(sim->scene, e->link.follow)->sprite.id;
        e->link.dist = vec2_norm(sprite_get_tag(follow_sprite, SpriteTag_follow)->pos) * 0.85f;

        Entity* follow = scene_get_entity(sim->scene, e->link.follow);
        e->world.rot = follow->world.rot + 0.9f;
        e->world.pos = vec2_sub(follow->world.pos, vec2_rotate(vec2_x(e->link.dist), e->world.rot));
        entity_apply_world(e);
    }

    {
        bug.hpbar = scene_create_entity(sim->scene, CT_Transform | CT_Sprite, .name = sstr("hpbar"),
            .parent = sim->root,
            .world = { .pos = vec2_sub(pos, vec2_y(100.0f)), .scale = VEC2_ONE },
            .sprite.id = SPRITE_HPBAR_BORDER,
            .sprite.layer = Layer_Hpbar2
        );
        bug.hpbar_bar = scene_create_entity(sim->scene, CT_Transform | CT_Sprite, .name = sstr("hpbar_bar"),
            .parent = bug.hpbar,
            .local.pos = sprite_get_tag_pos(SPRITE_HPBAR_BORDER, SpriteTag_hpbar),
            .local.scale = VEC2_ONE,
            .sprite.id = SPRITE_HPBAR,
            .sprite.layer = Layer_Hpbar
        );
        scene_create_entity(sim->scene, CT_Transform | CT_Sprite, .name = sstr("hpbar_bg"),
            .parent = bug.hpbar,
            .sprite.id = SPRITE_HPBAR_BACKGROUND,
            .sprite.layer = Layer_Hpbar
        );
    }

    sim_spawn_weapons(sim, &bug);
    sim_recalculate_stats(sim, &bug);
    bug.hp = bug.stats.max_hp;
    return bug;
}

Sim sim_create(Scene* scene, EntityHandle root, Loadout player, Loadout enemy, EntityHandle arena, mrw_rng battle_rng, mrw_rng* whatever_rng, f32 hp_multiplier)
{
    Sim sim = { .scene = scene, .rng = battle_rng, .rng2 = whatever_rng, .root = root, .arena = arena, .hp_mul = hp_multiplier };
    Entity* a = scene_get_entity(scene, arena);
    Transform ps = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_player));
    Transform es = entity_get_tag_world_transform(a, sprite_get_tag(a->sprite.id, SpriteTag_spawn_enemy));
    sim.player = sim_spawn_bug(&sim, player, ps.pos, ps.rot);
    sim.enemy  = sim_spawn_bug(&sim, enemy,  es.pos, es.rot);
    return sim;
}

void sim_dmg_text(Sim* sim, vec2s pos, str text, vec4s color)
{
    EntityHandle dmg = scene_create_entity(sim->scene, CT_Transform | CT_Text, .name = str("dmg"),
        .parent = sim->root,
        .world = { .pos = pos, .scale = VEC2_ONE },
        .text.layer = Layer_Hpbar2,
        .text.tint = color
    );
    entity_set_text_sso(scene_get_entity(sim->scene, dmg), text);
    tween_sim(dmg, sprite.opacity, 0.0f, 0.5f, EASE_IN);
    tween_sim(dmg, world.pos.y, 100.0f, 0.6f, EASE_OUT, .flags = Tween_Delete | Tween_Relative);
}

void sim_apply_effects(Sim* sim, Bug* bug)
{
    vec2s pos = scene_get_entity(sim->scene, bug->entity)->world.pos;
    if (bug->effects[Effect_ice].stacks >= 5)
    {
        bug->stunned_until = fmaxf(bug->stunned_until, sim->time + 0.5f);
        bug->effects[Effect_ice].stacks = 0;
        sim_cosmetic(sim_dmg_text(sim, pos, str("stunned!"), COLOR_ICE));
    }

    if (bug->effects[Effect_poison].stacks && sim->ticks % effects[Effect_poison].ticks == 0)
    {
        f32 damage = 2.0f * (f32)bug->effects[Effect_poison].stacks;
        bug->hp -= damage;
        sim_cosmetic(sim_dmg_text(sim, pos, mrw_format(mem.frame, "{.1f}", damage), COLOR_PURPLE));
    }

    if (bug->effects[Effect_fire].stacks && sim->ticks % effects[Effect_fire].ticks == 0)
    {
        f32 damage = bug->effects[Effect_fire].counter * 0.1f;
        bug->hp -= damage;
        bug->effects[Effect_fire].counter = 0.0f;
        sim_cosmetic(sim_dmg_text(sim, pos, mrw_format(mem.frame, "{.1f}", damage), COLOR_FIRE));
    }
}

void sim_tick_bug(Sim* sim, Bug* bug)
{
    if (sim->time < bug->stunned_until) return;

    Entity* e = scene_get_entity(sim->scene, bug->entity);
    Entity* sprite = scene_get_entity(sim->scene, bug->body);
    if (!e || !sprite) return;

    bool player = bug == &sim->player;
    const f32 settle = 1.0f - expf(-10.0f * SIM_DT);

    if (player)
    {
        f32 strength = vec2_norm(sim->input.move);
        if (strength > 0.1f)
        {
            f32 diff = remainderf(vec2_angle(sim->input.move) - e->world.rot, TAU);
            f32 step = fminf(strength, 1.0f) * BUG_TURN_SPEED * SIM_DT;
            e->world.rot = remainderf(e->world.rot + fmaxf(-step, fminf(diff, step)), TAU);
        }
        e->bug.target = vec2_add(e->world.pos, vec2_scale(vec2_rotate(VEC2_X, e->world.rot), 1000.0f));
    }

    e->bug.moving = vec2_distance(e->bug.target, e->world.pos) > BUG_STOP_RADIUS;

    if (e->bug.moving)
    {
        vec2s dir = vec2_normalize(vec2_sub(e->bug.target, e->world.pos));
        e->world.rot = atan2f(dir.y, dir.x);
        e->world.pos = vec2_add(e->world.pos, vec2_scale(dir, BUG_SPEED * SIM_DT));
        entity_apply_world(e);

        sprite->local.rot = sinf(sim->time * 10.0f) * 0.1f;
    }
    else
    {
        sprite->local.rot -= sprite->local.rot * settle;

        if (!player && e->bug.next_target_at < sim->time)
        {
            f32 x = mrw_random_f32_s(&sim->rng, -0.4f, 0.4f) * draw_width();
            f32 y = mrw_random_f32_s(&sim->rng, -0.3f, 0.3f) * draw_height();
            e->bug.target = (vec2s){{ x, y }};
            e->bug.next_target_at = sim->time + mrw_random_f32_s(&sim->rng, 1.0f, 5.0f);
        }
    }
    entity_apply_local(sprite);

    for (u32 i = 0; i < bug->n_legs; i++)
    {
        Entity* leg = scene_get_entity(sim->scene, bug->legs[i]);
        if (!leg) continue;

        if (e->bug.moving) leg->local.rot = sinf(sim->time * 30.0f) * 0.1f;
        else               leg->local.rot -= leg->local.rot * settle;
        entity_apply_local(leg);
    }
}

void sim_tick_weapons(Sim* sim, Bug* bug, Bug* other)
{
    if (sim->time < bug->stunned_until) return;

    for (u32 i = 0; i < MAX_WEAPONS; i++)
    {
        BugWeapon* w = &bug->weapons[i];
        Entity* target = scene_get_entity(sim->scene, other->entity);
        Entity* turret = scene_get_entity(sim->scene, w->entity);
        if (!target || !turret) continue;

        vec2s to_target = vec2_sub(target->world.pos, turret->world.pos);
        turret->world.rot = atan2f(to_target.y, to_target.x);
        entity_apply_world(turret);

        if (sim->time < w->next_shot_at || w->n_barrels == 0) continue;

        f32 interval = 1.0f / w->stats.fire_rate;
        f32 next = w->next_shot_at + interval;
        w->next_shot_at = next > sim->time ? next : sim->time + interval;

        EntityHandle barrel_h = w->barrels[w->barrel_i++ % w->n_barrels];
        Entity* barrel = scene_get_entity(sim->scene, barrel_h);
        if (!barrel) continue;

        tween_sim(barrel_h, local.pos.x, -20.0f, interval / 4.0f, EASE_OUT_BACK, Tween_Local | Tween_Bounce, .repeat = 1);

        SpriteTagInfo* muzzle = sprite_get_tag(barrel->sprite.id, SpriteTag_muzzle);
        EntityHandle owner = barrel->owner;
        Transform world = entity_local_to_world(barrel, (Transform){ .pos = muzzle->pos, .rot = muzzle->rot, .scale = VEC2_ONE });
        scene_create_entity(sim->scene, CT_Transform | CT_Sprite | CT_Bullet | CT_Collision, .name = str("bullet"),
            .parent = sim->root,
            .owner = owner,
            .world = world,
            .sprite.id = SPRITE_BULLET,
            .sprite.layer = Layer_Bullet,
            .collision = collision_from_sprite(SPRITE_BULLET, CollisionGroup_Bullet),
            .bullet = { .damage = w->stats.damage, .poison = w->stats.poison, .fire = w->stats.fire, .ice = w->stats.ice },
        );
        bug_trigger(sim, bug, UpgradeTrigger_OnFire);
    }
}

void sim_tick_bullets(Sim* sim)
{
    EntityIter iter = { .include = CT_Bullet };
    while (scene_next_entity(sim->scene, &iter))
    {
        Entity* e = iter.entity;
        vec2s dir = vec2_rotate(VEC2_Y, e->world.rot);
        e->world.pos = vec2_add(e->world.pos, vec2_scale(dir, -BULLET_SPEED * SIM_DT));
        entity_apply_world(e);
    }
}

void sim_tick_segments(Sim* sim, Bug* bug)
{
    for (u32 i = bug->n_segments; i-- > 0;)
    {
        Entity* e = scene_get_entity(sim->scene, bug->segments[i]);
        if (!e) continue;
        Entity* follow = scene_get_entity(sim->scene, e->link.follow);
        if (!follow) continue;

        vec2s diff = vec2_sub(e->world.pos, follow->world.pos);
        f32 len = vec2_len(diff);
        if (len <= e->link.dist) continue;

        e->world.pos = vec2_add(follow->world.pos, vec2_scale(diff, e->link.dist / len));
        e->world.rot = atan2f(-diff.y, -diff.x);
        entity_apply_world(e);
    }
}

void sim_on_bullet_hit(Sim* sim, Entity* bullet, EntityHandle bullet_h, Entity* hit)
{
    if (!entity_has(bullet, CT_Bullet)) return;
    if (hit->collision.group != CollisionGroup_Bug || entity_handle_eq(bullet->owner, hit->owner)) return;

    f32 damage = bullet->bullet.damage;
    if (damage <= 0.0f) return;

    Bug* shooter = sim_bug_from_handle(sim, bullet->owner);
    Bug* target = sim_bug_from_handle(sim, hit->owner);
    if (target)
    {
        target->hp -= damage * (100.0f / (100.0f + target->stats.armor));
        if (bullet->bullet.poison) target->effects[Effect_poison].stacks += 1;
        if (bullet->bullet.fire) target->effects[Effect_fire].stacks += 1;
        if (bullet->bullet.ice) target->effects[Effect_ice].stacks += 1;
        if (target->effects[Effect_fire].stacks) target->effects[Effect_fire].counter += damage;
        if (shooter) bug_trigger(sim, shooter, UpgradeTrigger_OnHit);
        bug_trigger(sim, target, UpgradeTrigger_OnDamaged);
    }

    entity_disable(bullet, CT_Bullet | CT_Collision);
    tween_sim(bullet_h, sprite.opacity, 0.0f, 0.1f, EASE_OUT, .flags = Tween_Delete);

    sim_dmg_text(sim, bullet->world.pos, mrw_format(mem.frame, "{.1f}", damage), COLOR_WHITE);
}

void sim_tick_collisions(Sim* sim)
{
    sim->n_collisions = 0;

    EntityIter iter = { .include = CT_Collision | CT_Transform };
    while (sim->n_collisions < MAX_COLLISIONS && scene_next_entity(sim->scene, &iter))
    {
        Entity* a = iter.entity;
        CollisionC* ca = &a->collision;
        vec2s a_pos = entity_local_to_world_pos(a, ca->pos);

        EntityIter iter2 = iter;
        while (sim->n_collisions < MAX_COLLISIONS && scene_next_entity(sim->scene, &iter2))
        {
            Entity* b = iter2.entity;
            CollisionC* cb = &b->collision;
            bool can_collide = FLAG_HAS(collision_table[ca->group], BIT(cb->group)) || FLAG_HAS(collision_table[cb->group], BIT(ca->group));
            if (!can_collide || entity_handle_eq(a->owner, b->owner)) continue;

            vec2s a_to_b = vec2_sub(entity_local_to_world_pos(b, cb->pos), a_pos);
            f32 radius = ca->radius + cb->radius;
            f32 dist2 = vec2_len2(a_to_b);
            if (dist2 >= radius * radius) continue;

            f32 dist = sqrtf(dist2);
            sim->collisions[sim->n_collisions++] = (Collision){
                .ha = iter.handle, .hb = iter2.handle,
                .depth = radius - dist,
                .normal = dist > 1e-6f ? vec2_scale(a_to_b, 1.0f / dist) : (vec2s){ .x = 1.0f, .y = 0.0f },
            };
        }
    }

    for (u32 i = 0; i < sim->n_collisions; i++)
    {
        Collision* c = &sim->collisions[i];
        Entity* a = scene_get_entity(sim->scene, c->ha);
        Entity* b = scene_get_entity(sim->scene, c->hb);
        if (a->collision.group == CollisionGroup_Bullet) { sim_on_bullet_hit(sim, a, c->ha, b); continue; }
        if (b->collision.group == CollisionGroup_Bullet) { sim_on_bullet_hit(sim, b, c->hb, a); continue; }

        bool fixed_a = a->collision.fixed;
        bool fixed_b = b->collision.fixed;
        if (fixed_a && fixed_b) continue;

        f32 t = fixed_a ? 0.0f : (fixed_b ? 1.0f : 0.5f);
        a->world.pos = vec2_sub(a->world.pos, vec2_scale(c->normal, c->depth * t));
        b->world.pos = vec2_add(b->world.pos, vec2_scale(c->normal, c->depth * (1.0f - t)));
        entity_apply_world(a);
        entity_apply_world(b);
    }
}

void sim_tick_arena(Sim* sim)
{
    Entity* arena = scene_get_entity(sim->scene, sim->arena);
    SpriteTagInfo* tag = sprite_get_tag(arena->sprite.id, SpriteTag_collision);
    vec2s center = entity_get_tag_world_transform(arena, tag).pos;
    f32 arena_radius = tag->radius;

    EntityIter iter = { .include = CT_Collision | CT_Transform };
    while (scene_next_entity(sim->scene, &iter))
    {
        Entity* e = iter.entity;
        CollisionC* c = &e->collision;

        if (entity_has(e, CT_Bullet) && vec2_distance(center, e->world.pos) > arena_radius)
        {
            scene_delete_entity(sim->scene, iter.handle);
            continue;
        }

        if (c->fixed || !FLAG_HAS(collision_table[c->group], BIT(CollisionGroup_Arena))) continue;

        vec2s to_center = vec2_sub(center, entity_local_to_world_pos(e, c->pos));
        f32 max_dist = arena_radius - c->radius;
        f32 dist2 = vec2_len2(to_center);
        if (dist2 < max_dist * max_dist) continue;

        f32 dist = sqrtf(dist2);
        if (dist < 1e-6f) continue;

        e->world.pos = vec2_add(e->world.pos, vec2_scale(to_center, (dist - max_dist) / dist));
        entity_apply_world(e);
    }
}

void sim_tick_healthbars(Sim* sim, Bug* bug)
{
    Entity* bar2 = scene_get_entity(sim->scene, bug->hpbar);
    bar2->world.pos = vec2_sub(scene_get_entity(sim->scene, bug->entity)->world.pos, vec2_y(100.0f));
    entity_apply_world(bar2);

    Entity* bar = scene_get_entity(sim->scene, bug->hpbar_bar);
    bar->local.scale.x = max(bug->hp / bug->stats.max_hp, 0.0f);
    entity_apply_local(bar);
    if (bug == &sim->player) bar->sprite.tint = COLOR_GREEN;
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
    sim->time = SIM_DT * (f32)sim->ticks;
    sim->input = input;
    if (sim->time > SIM_DURATION) return SimTickResult_Timeout;

    tweens_update(&sim->tweens, sim->scene, SIM_DT);

    sim_apply_effects(sim, &sim->player);
    sim_apply_effects(sim, &sim->enemy);

    sim_cosmetic(
        sim_tick_bug(sim, &sim->player);
        sim_tick_bug(sim, &sim->enemy);
    );

    sim_tick_weapons(sim, &sim->player, &sim->enemy);
    sim_tick_weapons(sim, &sim->enemy, &sim->player);
    sim_tick_bullets(sim);
    sim_tick_segments(sim, &sim->player);
    sim_tick_segments(sim, &sim->enemy);
    sim_tick_collisions(sim);
    sim_tick_arena(sim);
    sim_tick_healthbars(sim, &sim->player);
    sim_tick_healthbars(sim, &sim->enemy);

    if (sim->enemy.hp <= 0.0f)  return SimTickResult_Win;
    if (sim->player.hp <= 0.0f) return SimTickResult_Lose;
    return SimTickResult_None;
}
