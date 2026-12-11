#define BUGGIN_SCENE
#include "base.c"

STRUCT(Scene) {
    GENARR(Entity) entities;
    EntityHandle root;
};

Entity* scene_get_entity(Scene* scene, EntityHandle handle) {
    return genarr_get(scene->entities, handle);
}

Entity* scene_root(Scene* scene) {
    return genarr_get(scene->entities, scene->root);
}

#define for_each_entity_children(e, val)\
    for (Entity* val = scene_get_entity((e)->scene, (e)->first_child); val; val = scene_get_entity((e)->scene, val->next_sibling))

void entity_set_hidden(Entity* entity, bool val) {
    if (val) entity_enable(entity, CT_Hidden);
    else     entity_disable(entity, CT_Hidden);
}

STRUCT(EntityIter) {
    GENARR_ITER_ALIAS(Entity, entity);
    Component include;
    Component any;
    Component exclude;
};

static bool entity_iter_match(EntityIter* iter, Component comps) {
    if (FLAG_HAS_ANY(comps, iter->exclude)) return false;
    if (iter->any && FLAG_HAS_ANY(comps, iter->any)) return true;
    return FLAG_HAS_ALL(comps, iter->include);
}

bool scene_next_entity(Scene* scene, EntityIter* iter) {
    FLAG_SET(iter->exclude, CT_Hidden);
    FLAG_CLEAR(iter->exclude, iter->include);
    while (genarr_next_valid(scene->entities, iter)) {
        if (entity_iter_match(iter, iter->entity->components)) return true;
    }
    return false;
}

EntityHandle scene_tree_successor(Scene* scene, EntityIter* iter, EntityHandle h) {
    Entity* e = scene_get_entity(scene, h);
    bool hidden = entity_has(e, CT_Hidden) && FLAG_HAS(iter->exclude, CT_Hidden);
    if (!hidden && e->first_child.valid) return e->first_child;

    mrw_loop {
        if (e->next_sibling.valid) return e->next_sibling;
        if (!e->parent.valid)      return (EntityHandle){ 0 };
        e = scene_get_entity(scene, e->parent);
    }
}

bool scene_tree_next_entity(Scene* scene, EntityIter* iter) {
    if (!iter->handle.valid) {
        FLAG_SET(iter->exclude, CT_Hidden);
        FLAG_CLEAR(iter->exclude, iter->include);
        iter->handle = scene->root;
    }

    iter->handle = scene_tree_successor(scene, iter, iter->handle);

    while (iter->handle.valid) {
        Entity* e = scene_get_entity(scene, iter->handle);
        if (entity_iter_match(iter, e->components)) {
            iter->entity = e;
            return true;
        }
        iter->handle = scene_tree_successor(scene, iter, iter->handle);
    }

    iter->handle = (EntityHandle){ 0 };
    iter->entity = nullptr;
    return false;
}

ENUM(EntityTransformUpdate, u8) {
    ETU_LOCAL,
    ETU_WORLD,
};

Transform transform_calculate_world(Transform parent, Transform local) {
    return (Transform) {
      .pos = vec2_add(parent.pos, vec2_rotate(vec2_mul(local.pos, parent.scale), parent.rot)),
      .rot = parent.rot + local.rot,
      .scale = vec2_mul(parent.scale, local.scale),
    };
}

Transform transform_calculate_local(Transform parent, Transform world) {
    return (Transform){
        .pos = vec2_rotate(vec2_div(vec2_sub(world.pos, parent.pos), parent.scale), -parent.rot),
        .rot = world.rot - parent.rot,
        .scale = vec2_div(world.scale, parent.scale),
    };
}

Transform entity_local_to_world(Entity* e, Transform local) {
    return (Transform) {
      .pos = vec2_add(e->world.pos, vec2_rotate(vec2_mul(local.pos, e->world.scale), e->world.rot)),
      .rot = e->world.rot + local.rot,
      .scale = vec2_mul(e->world.scale, local.scale),
    };
}

vec2s entity_local_to_world_pos(Entity* e, vec2s local) {
    return vec2_add(e->world.pos, vec2_rotate(vec2_mul(local, e->world.scale), e->world.rot));
}

void entity_transform_apply(Entity* entity, Entity* parent, EntityTransformUpdate update) {
    bool apply_parent = parent && entity_has(parent, CT_Transform);
    if (update == ETU_LOCAL)
    {
        entity->world = apply_parent ? transform_calculate_world(parent->world, entity->local) : entity->local;
        // entity->_matrix = mat4_from_transform(&entity->world);
    }
    else
    {
        entity->local = apply_parent ? transform_calculate_local(parent->world, entity->world) : entity->world;
    }

    for_each_entity_children(entity, child) {
        if (entity_has(child, CT_Hidden)) continue;
        entity_transform_apply(child, entity, ETU_LOCAL);
    }
}

void entity_apply_local(Entity* entity) {
    entity_transform_apply(entity, scene_get_entity(entity->scene, entity->parent), ETU_LOCAL);
}

void entity_apply_world(Entity* entity) {
    entity_transform_apply(entity, scene_get_entity(entity->scene, entity->parent), ETU_WORLD);
}

EntityHandle _scene_create_entity(Scene* scene, EntityHandle handle) {
    Entity* entity = scene_get_entity(scene, handle);
    entity->scene = scene;

    if (entity->self_owned) entity->owner = handle;

    if (!entity->parent.valid) entity->parent = scene->root;

    if (entity->parent.valid)
    {
        Entity* parent = scene_get_entity(scene, entity->parent);
        entity->next_sibling = parent->first_child;
        parent->first_child = handle;

        if (entity->sprite.layer == Layer_Default)
            entity->sprite.layer = parent->sprite.layer;

        if (!entity->owner.valid)
        {
            entity->owner = parent->owner;
        }
    }

    if (entity_has(entity, CT_Transform))
    {
        if (vec2_len2(entity->world.scale) == 0.0f)
        {
            if (vec2_len2(entity->local.scale) == 0.0f) entity->local.scale = VEC2_ONE;
            entity_apply_local(entity);
        }
        else
        {
            entity_apply_world(entity);
        }
    }

    if (entity_has_any(entity, CT_Sprite | CT_Text))
    {
        if (entity->text.size == 0.0f) entity->text.size = FONT_BASE_SIZE;
        if (entity->sprite.opacity == 0.0f) entity->sprite.opacity = 1.0f;
    }

    return handle;
}

#define scene_create_entity(_scene, _comps, ...)\
    _scene_create_entity((_scene), genarr_add((_scene)->entities, (Entity){ .components = (_comps), __VA_ARGS__ }))

bool entity_handle_eq(EntityHandle a, EntityHandle b)
{
    return a.valid && b.valid && a.i == b.i && a.gen == b.gen;
}

void scene_delete_entity(Scene* scene, EntityHandle handle)
{
    Entity* e = scene_get_entity(scene, handle);

    EntityHandle child = e->first_child;
    while (child.valid)
    {
        Entity* c = scene_get_entity(scene, child);
        EntityHandle next = c->next_sibling;
        scene_delete_entity(scene, child);
        child = next;
    }

    if (e->parent.valid)
    {
        Entity* p = scene_get_entity(scene, e->parent);
        if (entity_handle_eq(p->first_child, handle))
        {
            p->first_child = e->next_sibling;
        }
        else
        {
            Entity* prev = scene_get_entity(scene, p->first_child);
            while (!entity_handle_eq(prev->next_sibling, handle))
                prev = scene_get_entity(scene, prev->next_sibling);
            prev->next_sibling = e->next_sibling;
        }
    }

    genarr_remove(scene->entities, handle);
}

Entity* entity_first_child(Entity* e)
{
    for_each_entity_children(e, child) return child;
    return nullptr;
}

Entity* entity_first_child_with(Entity* e, Component c)
{
    for_each_entity_children(e, child)
    {
        if (entity_has(child, c))
        {
            return child;
        }
    }
    return nullptr;
}

cstr indents[] = { "   ", "        ", "            ", "                ", "                    ", "                        ", "                                ", "                                    ", "                                    " };
void scene_print_tree(Entity* e, u32 indent)
{
   printout("{}{}", indents[indent], e->name);
   if (e->owner.valid)
   {
       printout("|{}|", scene_get_entity(e->scene, e->owner)->name);
   }
   if (entity_has(e, CT_Transform))
   {
       printout("(x:{.1f} y:{.1f} w:{.1f} h:{.1f})", e->world.pos.x, e->world.pos.y, e->world.scale.x, e->world.scale.y);
   }
   printout("\n");

   for_each_entity_children(e, child)
   {
       scene_print_tree(child, indent + 1);
   }
}

Scene scene_new(Allocator* stable)
{
    Scene scene = { 0 };
    genarr_init(scene.entities, 200, stable);
    scene.root = scene_create_entity(&scene, 0, .name = str("root"));
    return scene;
}

Entity* entity_owner(Entity* e)
{
    Entity *o = scene_get_entity(e->scene, e->owner);
    return o ? o : e;
}

Transform entity_get_tag_world_transform(Entity* e, SpriteTagInfo* t)
{
    return entity_local_to_world(e, (Transform){ .pos = t->pos, .rot = t->rot, .scale = VEC2_ONE });
}
