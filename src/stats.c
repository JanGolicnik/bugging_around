#include "marrow/marrow.h"
#define BUGGIN_STATS
#include "base.c"

#define MAX_WEAPONS 8
#define MAX_UPGRADES 256

#define XStats X(fire_rate) X(damage) X(max_hp) X(armor) X(fire) X(poison) X(ice)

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

#define XUpgradeRarity X(Last) X(Common) X(Rare) X(Epic)

#define X(name) UpgradeRarity_##name,
ENUM(UpgradeRarity, u8) { XUpgradeRarity UpgradeRarity_Count };
#undef X

#define X(name) sstr(#name),
str _upgrade_rarity_names[UpgradeRarity_Count] = { XUpgradeRarity };
#undef X

#define XUpgradeTriggers X(None) X(OnFire) X(OnHit) X(OnWin) X(OnLose) X(OnDamaged)

#define X(name) UpgradeTrigger_##name,
ENUM(UpgradeTrigger, u8) { XUpgradeTriggers UpgradeTrigger_Count };
#undef X

#define X(name) sstr(#name),
static str _upgrade_trigger_names[UpgradeTrigger_Count] = { XUpgradeTriggers };
#undef X

#define XUpgradeKeys X(name) X(description) X(sprite) X(rarity) X(add) X(mul) X(apply) X(trigger) X(max_stacks) X(type)

#define X(k) _UpgradeKey_##k,
ENUM(_UpgradeKey, u8) { XUpgradeKeys _UpgradeKey_Count };
#undef X

#define X(k) sstr(#k),
static str _upgrade_key_names[_UpgradeKey_Count] = { XUpgradeKeys };
#undef X

u32 _upgrade_rarity_weight[UpgradeRarity_Count] = {
    [UpgradeRarity_Common] = 60,
    [UpgradeRarity_Rare]   = 30,
    [UpgradeRarity_Epic]   = 10,
};

#define XEffect X(poison) X(fire) X(ice)

#define X(name) Effect_##name,
ENUM(Effect, u8) { XEffect Effect_Count };
#undef X

#define X(name) sstr(#name),
str _effect_names[Effect_Count] = { XEffect };
#undef X

STRUCT(EffectInfo)
{
    u32 ticks;
    vec3s color;
};

EffectInfo effects[Effect_Count] = {
    {
        .ticks = 30,
        .color = {{ 1.0f, 0.0f, 1.0f }}
    },
    {
        .ticks = 120,
        .color = {{ 1.0f, 0.0f, 0.0f }}
    },
    {
        .ticks = 60,
        .color = {{ 0.0f, 0.0f, 1.0f }}
    },
};

STRUCT(UpgradeInfo)
{
    str name;
    str description;
    SpriteId sprite;
    UpgradeRarity rarity;
    Stats add;
    Stats mul;
    Effect apply;
    struct {
        UpgradeTrigger type;
        Stats add;
        Stats mul;
        Effect apply;
    } trigger;
    u32 max_stacks;
};

typedef u32 UpgradeInfoId;
UpgradeInfo upgrades[MAX_UPGRADES] = { 0 };
str _upgrade_names[MAX_UPGRADES] = { 0 };
u32 n_upgrades = 0;

#define XBugTypes X(Stinkbug) X(Ladybug) X(Centipede)

#define X(name) BugType_##name,
ENUM(BugType, u8) { XBugTypes BugType_Count };
#undef X

#define X(name) sstr(#name),
str _bug_type_names[] =  { XBugTypes };
#undef X

STRUCT(BugInfo)
{
    Stats base;
    u32 n_weapon_slots;
    f32 weapon_scale;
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
        .n_weapon_slots = 2,
        .weapon_scale = 1.0f,
        .body = SPRITE_STINKBUG, .leg = SPRITE_STINKBUG_LEG
    },
    [BugType_Ladybug]   = {
        .base = { .max_hp = 100.0f },
        .n_weapon_slots = 5,
        .weapon_scale = 0.75f,
        .body = SPRITE_LADYBUG, .leg = SPRITE_LADYBUG_LEG
    },
    [BugType_Centipede] = {
        .base = { .max_hp = 100.0f },
        .n_weapon_slots = 3,
        .weapon_scale = 1.0f,
        .body = SPRITE_CENTIPEDE, .leg = SPRITE_CENTIPEDE_LEG,
        .spine = { SPRITE_CENTIPEDE_BODY_SMALL, SPRITE_CENTIPEDE_BODY_BIG, SPRITE_CENTIPEDE_BODY_MEDIUM, SPRITE_CENTIPEDE_TAIL }
    },
};

#define XWeaponTypes X(None) X(Cannon1) X(Cannon2)

#define X(name) WeaponType_##name,
ENUM(WeaponType, u8) { XWeaponTypes WeaponType_Count };
#undef X

#define X(name) sstr(#name),
str _weapon_type_names[] = { XWeaponTypes };
#undef X

STRUCT(WeaponInfo)
{
    str name;
    str description;
    Stats base;
    SpriteId sprite;
    SpriteId barrel;
};
WeaponInfo weapons[WeaponType_Count] = {
    [WeaponType_Cannon1] = {
        .name = sstr("cannon 1"),
        .description = sstr("regular hguy"),
        .base = { .fire_rate = 1.0f, .damage = 3.0f },
        .sprite = SPRITE_CANNON1,
        .barrel = SPRITE_CANNON1_BARREL
    },
    [WeaponType_Cannon2] = {
        .name = sstr("cannon 2"),
        .description = sstr("fast guy"),
        .base = { .fire_rate = 2.0f, .damage = 1.5f  },
        .sprite = SPRITE_CANNON2,
        .barrel = SPRITE_CANNON2_BARREL
    },
};

STRUCT(Loadout)
{
    BugType bug;
    UpgradeInfoId upgrades[MAX_UPGRADES];
    u32 n_upgrades;
    WeaponType weapons[MAX_WEAPONS];
};

u32 _name_index(str s, str* names, u32 count)
{
    u32 i = 0;
    while (i < count && str_cmp(s, names[i]) != 0) i++;
    return i;
}

f32 _json_f32(JsonValue v)
{
    return v.type == JSON_FLOAT ? v.decimal : (f32)v.integer;
}

void _upgrade_parse_stats(JsonObject obj, Stats* out)
{
    for (JsonObject c = json_first(obj); c.val.type; c = json_next(c))
    {
        out->v[_name_index(c.label, _stat_names, Stat_Count)] = _json_f32(c.val);
    }
}

void _upgrade_parse_trigger(JsonObject obj, UpgradeInfo* u)
{
    for (JsonObject c = json_first(obj); c.val.type; c = json_next(c))
    {
        switch (_name_index(c.label, _upgrade_key_names, _UpgradeKey_Count))
        {
            case _UpgradeKey_type: u->trigger.type = (UpgradeTrigger)_name_index(c.val.string, _upgrade_trigger_names, UpgradeTrigger_Count); break;
            case _UpgradeKey_add: _upgrade_parse_stats(c, &u->trigger.add); break;
            case _UpgradeKey_mul: _upgrade_parse_stats(c, &u->trigger.mul); break;
            case _UpgradeKey_apply: u->trigger.apply = (UpgradeRarity)_name_index(c.val.string, _effect_names, Effect_Count); break;
            default: break;
        }
    }
}

f32 stat_apply(f32 base, f32 add, f32 mul)
{
    return (base + add) * fmaxf(0.0f, 1.0f + mul);
}

void upgrades_load(Allocator* a)
{
    u8Slice file = read_file("./res/upgrades.json", a);
    str json = slice((char*)file.start, (char*)file.end);
    JsonObject root = json_parse(json);
    for (JsonObject e = json_first(root); e.val.type; e = json_next(e))
    {
        UpgradeInfo* info = &upgrades[n_upgrades++];
        for (JsonObject c = json_first(e); c.val.type; c = json_next(c))
        {
            switch (_name_index(c.label, _upgrade_key_names, _UpgradeKey_Count))
            {
                case _UpgradeKey_name:        info->name = _upgrade_names[n_upgrades - 1] = c.val.string; break;
                case _UpgradeKey_description: info->description = c.val.string; break;
                // case _UpgradeKey_sprite:      info->sprite = (SpriteId)_name_index(c.val.string, _sprite_names, SPRITE_COUNT);; break;
                case _UpgradeKey_rarity:      info->rarity = (UpgradeRarity)_name_index(c.val.string, _upgrade_rarity_names, UpgradeRarity_Count); break;
                case _UpgradeKey_add:         _upgrade_parse_stats(c, &info->add); break;
                case _UpgradeKey_mul:         _upgrade_parse_stats(c, &info->mul); break;
                case _UpgradeKey_apply:       info->apply = (UpgradeRarity)_name_index(c.val.string, _effect_names, Effect_Count); break;
                case _UpgradeKey_trigger:     _upgrade_parse_trigger(c, info); break;
                case _UpgradeKey_max_stacks:  info->max_stacks = (u32)c.val.integer; break;
                default: break;
            }
        }

        if (slice_size(info->description) == 0)
        {
            char* buf = mrw_alloc_n(a, char, 1024);
            str s = info->description = (str)slice_to(buf, 1024);
            for (u32 i = 0; i < Stat_Count; i++)
            {
                if (info->add.v[i] <= 0.0f) continue;
                s.start += print(s.start, slice_size(s), "+{.1f} {}\n", info->add.v[i], _stat_names[i]);
            }
            for (u32 i = 0; i < Stat_Count; i++)
            {
                if (info->mul.v[i] <= 0.0f) continue;
                s.start += print(s.start, slice_size(s), "+{.1f}%% {}\n", info->mul.v[i] * 100.0f, _stat_names[i]);
            }
            for (u32 i = 0; i < Stat_Count; i++)
            {
                if (info->add.v[i] >= 0.0f) continue;
                s.start += print(s.start, slice_size(s), "{.1f} {}\n", info->add.v[i], _stat_names[i]);
            }
            for (u32 i = 0; i < Stat_Count; i++)
            {
                if (info->mul.v[i] >= 0.0f) continue;
                s.start += print(s.start, slice_size(s), "{.1f}%% {}\n", info->mul.v[i] * 100.0f, _stat_names[i]);
            }
            info->description.end = s.start;
        }
    }
}

UpgradeRarity stats_pick_rarity(mrw_rng* rng)
{
    u32 total = 0;
    for (u32 r = UpgradeRarity_Common; r < UpgradeRarity_Count; r++) total += _upgrade_rarity_weight[r];

    u32 roll = mrw_random_u32_to(rng, total);
    for (u32 rarity = UpgradeRarity_Common; rarity < UpgradeRarity_Count; rarity++)
    {
        if (roll < _upgrade_rarity_weight[rarity]) return rarity;
        roll -= _upgrade_rarity_weight[rarity];
    }
    return UpgradeRarity_Last;
}

WeaponType stats_pick_weapon(WeaponTypeSlice prev, mrw_rng* rng)
{
    u32 n = mrw_random_u32_to(rng, WeaponType_Count - 1 - slice_count(prev));
    mrw_debug_val(n);
    mrw_debug_val(slice_count(prev));
    for (u32 i = WeaponType_None + 1; i < WeaponType_Count; i++) {
        bool found = false;
        for (u32 j = 0; j < slice_count(prev) && !found; j++) found = i == slice_at(prev, j);
        if (found) continue;
        if (n-- == 0) return i;
    }
    return WeaponType_None;
}

UpgradeInfoId stats_pick_upgrade(UpgradeRarity rarity, UpgradeInfoId* prev, u32 n_prev, mrw_rng* rng)
{
    u32 n = 0;
    for (UpgradeInfoId id = 0; id < n_upgrades; id++) {
        bool found = false;
        for (u32 i = 0; i < n_prev && !found; i++) found = id == prev[i];
        if (found) continue;
        n += upgrades[id].rarity == rarity ? 1 : 0;
    }

    if (n == 0) return 0;

    n = mrw_random_u32_to(rng, n);
    for (UpgradeInfoId id = 0; id < n_upgrades; id++) {
        bool found = false;
        for (u32 i = 0; i < n_prev && !found; i++) found = id == prev[i];
        if (found) continue;
        if (upgrades[id].rarity == rarity && n-- == 0)
            return id;
    }

    mrw_abort("shouldnt happen");
    return 0;
}
