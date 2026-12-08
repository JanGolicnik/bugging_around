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
