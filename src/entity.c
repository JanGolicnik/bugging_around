#define BUGGIN_ENTITY
#include "base.c"

ENUM(Component, u16) {
    CT_Transform = BIT(0),
    CT_Hidden = BIT(1),
    CT_Sprite = BIT(2),
    CT_Text = BIT(3),
    CT_Collision = BIT(4),
    CT_Ui = BIT(5),
    CT_Bug = BIT(6),
    CT_BugLegs = BIT(7),
    CT_Leg = BIT(8),
    CT_Link = BIT(9),
    CT_Turret = BIT(10),
    CT_Bullet = BIT(11),
    CT_Barrel = BIT(12),
    CT_Anchor = BIT(13),
    CT_Description = BIT(14),
};

ENUM(TextAlign, u16)
{
    TextAlign_Left,
    TextAlign_Center,
    TextAlign_Right,
};
f32 text_align[] = {0.0f, 0.5f, 1.0f};

typedef struct Scene Scene;

typedef GenarrHandle EntityHandle;

STRUCT(Transform)
{
    vec2s pos;
    vec2s scale;
    f32   rot;
};

ENUM(Layer, u16) {
    Layer_Default = 0,
    Layer_Background1,
    Layer_Background2,
    Layer_BugsLegs,
    Layer_BugsBodies,
    Layer_BugsHead,
    Layer_Bullet,
    Layer_Barrels,
    Layer_Turrets,
    Layer_Hpbar,
    Layer_Hpbar2,
    Layer_TabBar,
    Layer_TabSelected,
    Layer_Ui,
    Layer_Description,
    Layer_Pause,
    Layer_Fade,
    Layer_Debug,
    Layer_Count
};

#define XCollisionGroups \
X(World)\
X(Bug, X2(Bug) X2(World) X2(Arena))\
X(Bullet, X2(Bug) X2(World))\
X(Arena)

#define X(name, ...) CollisionGroup_##name,
ENUM(CollisionGroup, u16) {
    XCollisionGroups
    CollisionGroup_Count,
};
#undef X

#define X(name, ...) [CollisionGroup_##name] = __VA_ARGS__ 0,
#define X2(a) BIT(CollisionGroup_##a) |
CollisionGroup collision_table[] = { XCollisionGroups };
#undef X
#undef X2

STRUCT(CollisionC)
{
    vec2s pos;
    f32 radius;
    bool fixed;
    CollisionGroup group;
};

typedef struct Entity Entity;

#define TEXT_SSO_SIZE (sizeof(str) - 1)

#define SpriteTextHeader vec4s tint; f32 opacity; Layer layer

STRUCT(SpriteC)
{
    SpriteTextHeader;
    SpriteId id;
};

STRUCT(TextC)
{
    SpriteTextHeader;
    f32 size;
    TextAlign align;
    bool sso;
    union {
        str s;
        char buf[TEXT_SSO_SIZE];
    };
};

STRUCT(Entity) {
    str name;
    Scene* scene;
    bool self_owned;
    EntityHandle owner;
    EntityHandle parent, first_child, next_sibling;

    Component components;

    Transform local, world;

    union {
        SpriteC sprite;
        TextC text;
    };

    CollisionC collision;

    vec2s anchor;

    struct {
        vec2s target;
        f32 next_target_at;
        bool moving;
    } bug;

    struct {
        EntityHandle follow;
        f32 dist;
    } link;

    struct {
        f32 damage, poison, fire, ice;
    } bullet;

    struct {
        str name, text;
    } description;
};

void entity_enable(Entity* entity, Component components) {
    FLAG_SET(entity->components, components);
}

void entity_disable(Entity* entity, Component components) {
    FLAG_CLEAR(entity->components, components);
}

bool entity_has(Entity* entity, Component components) {
    return FLAG_HAS_ALL(entity->components, components);
}

bool entity_has_any(Entity* entity, Component components) {
    return FLAG_HAS_ANY(entity->components, components);
}

vec2s sprite_size(SpriteId id)
{
    return (vec2s){{ sprites[id].w, sprites[id].h }};
}

vec2s entity_sprite_size(Entity* e)
{
    return vec2_mul(sprite_size(e->sprite.id), e->world.scale);
}

SpriteTagInfo* sprite_get_tag(SpriteId sprite, SpriteTag tag)
{
    const SpriteInfo* s = &sprites[sprite];
    for (u32 i = 0; i < s->n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[s->tags_i + i];
        if (t->tag == tag)
            return (SpriteTagInfo*)t;
    }
    return nullptr;
}

vec2s sprite_get_tag_pos(SpriteId id, SpriteTag tag)
{
    const SpriteInfo* s = &sprites[id];
    for (u32 i = 0; s->n_tags; i++)
    {
        const SpriteTagInfo* t = &sprite_tags[s->tags_i + i];
        if (t->tag == tag) return t->pos;
    }
    return (vec2s){ 0 };
}

CollisionC collision_from_sprite(SpriteId id, CollisionGroup group)
{
    SpriteTagInfo* tag = sprite_get_tag(id, SpriteTag_collision);
    if (!tag) return (CollisionC){ 0 };
    return (CollisionC){ .radius = tag->radius, .pos = tag->pos, .group = group };
}

bool entity_has_swap(Entity** a, Entity** b, Component ca)
{
    if (entity_has(*a, ca)) return true;
    if (entity_has(*b, ca)) {
        Entity* tmp = *a; *a = *b; *b = tmp;
        return true;
    }
    return false;
}

void entity_set_text_sso(Entity* e, str s) {
    u32 len = slice_size(s);
    if (len >= TEXT_SSO_SIZE) mrw_abort("doesnt fit in sso");
    buf_copy(e->text.buf, s.start, len);
    e->text.buf[len] = 0;
    e->text.sso = true;
}

str entity_get_text(Entity* e) {
    return e->text.sso ? str(e->text.buf) : e->text.s;
}

bool entity_is_pressed_c(Entity* e)
{
    if (!e) return false;
    FingerId f;
    vec2s size = entity_sprite_size(e);
    if (!is_finger_pressed(&f, .at = e->world.pos, .radius = min(size.x, size.y))) return false;
    finger_consume(f);
    return true;
}

bool entity_is_pressed(Entity* e)
{
    FingerId f;
    if (!e || !is_finger_pressed(&f, .at = e->world.pos, .wh = entity_sprite_size(e))) return false;
    finger_consume(f);
    return true;
}
