#define BUGGIN_DRAW
#include "base.c"

cstr common_includes[] = {
    "./res/shaders/common.wgsl"
};

STRUCT(Instance)
{
    f32 pos[2];
    f32 scale[2];
    f32 rot;
    SpriteId sprite;
    f32 opacity;
    f32 _free;
    f32 tint[4];
};

typedef GenarrHandle SpriteHandle;

struct {
    bool initialized;
    SDL_Window* window;
    i32 width, height;
    Reni* reni;
    ReniSurface surface;

    VEKTOR(Instance) instances;
    ReniBuffer instance_buffer;

    f32 scaling;

    struct {
        ReniBindingLayout layout;
        ReniBinding binding;
        ReniBuffer buffer;
        struct {
            f32 width, height;
            f32 time;
        } data;
    } shader_data;

    struct {
        ReniTexture tex;
        ReniSampler sampler;
        ReniBuffer sprites_buffer;
        ReniBindingLayout layout;
        ReniBinding binding;
    } atlas;

    Font font;

    ReniShader shader;

    struct {
        Allocator* frame;
        Allocator* stable;
    } _mem;
} draw;

STRUCT(GPUSprite) {
    f32 uv0[2];
    f32 uv1[2];
    f32 size_px[2];
    f32 origin_px[2];
    u32 page;
    f32 _pad;
};

void draw_load_sprites(void)
{
    draw.atlas.tex = reni_create_texture(draw.reni, (ReniTextureConfig){
        .name = str("atlas"),
        .width = ATLAS_SIZE,
        .height = ATLAS_SIZE,
        .layers = ATLAS_PAGE_COUNT + 1,
        .format = ReniTextureFormat_RGBA8Unorm,
        .usage = ReniTextureUsage_CopyDst | ReniTextureUsage_TextureBinding
    });

    for (i32 i = 0; i < ATLAS_PAGE_COUNT; i++)
    {
        str path = mrw_format(draw._mem.frame, "./res/atlas/atlas_{}.png\0", i);
        u8Slice buf = read_file(path.start, draw._mem.frame);
        i32 w, h, c;
        stbi_uc* img = stbi_load_from_memory((u8*)buf.start, slice_size(buf), &w, &h, &c, 4);
        reni_texture_write_layer(draw.reni, draw.atlas.tex, (u8Slice)slice_to((u8*)img, w * h * 4), i);
        stbi_image_free(img);
    }

    draw.font = font_bake(draw.reni, draw.atlas.tex, ATLAS_PAGE_COUNT, draw._mem.frame);

    draw.atlas.layout = reni_create_binding_layout(draw.reni, (ReniBindingLayoutConfig) {
        .entries[0] = {
            .visibility = ReniShaderStage_Fragment,
            .sampler.type = ReniSamplerType_Filtering,
        },
        .entries[1] = {
            .visibility = ReniShaderStage_Fragment,
            .texture.type = ReniSampleType_Float,
            .texture.array = true
        },
        .entries[2] = {
            .visibility = ReniShaderStage_Vertex,
            .buffer.type = ReniBufferBindingType_ReadOnlyStorage,
        }
    });

    draw.atlas.sampler = reni_create_sampler(draw.reni, (ReniSamplerConfig){
        .name = str("atlas sampler"),
        .address = ReniSamplerAddressMode_ClampToEdge,
        .filter = ReniSamplerFilterMode_Linear
    });

    GPUSprite sprites_buffer[SPRITE_COUNT + FONT_N_CHARS] = { 0 };
    f32 half_texel = 0.5f / ATLAS_SIZE;
    array_for_each_i(sprites, i)
    {
        const SpriteInfo* s = &sprites[i];
        vec2s size = {{ s->w, s->h }};
        vec2s origin = {{ size.x * 0.5f - s->ox, s->oy - size.y * 0.5f }};
        GPUSprite out = {
            .uv0 = { s->u0 + half_texel, s->v0 - half_texel },
            .uv1 = { s->u1 - half_texel, s->v1 + half_texel },
            .size_px = { size.x, size.y },
            .origin_px = { origin.x, origin.y },
            .page = s->page,
        };
        sprites_buffer[i] = out;
    }

    for (i32 i = 0; i < FONT_N_CHARS; i++)
    {
        const Glyph* g = &draw.font.glyphs[i];
        sprites_buffer[SPRITE_COUNT + i] = (GPUSprite){
            .uv0 = { g->uv0[0], g->uv1[1] },
            .uv1 = { g->uv1[0], g->uv0[1] },
            .size_px = { g->size_px[0], g->size_px[1] },
            .origin_px = {
                g->size_px[0] * 0.5f + g->offset_px[0],
                -(g->size_px[1] * 0.5f + g->offset_px[1])
            },
            .page = ATLAS_PAGE_COUNT,
        };
    }

    draw.atlas.sprites_buffer = reni_create_buffer(draw.reni, (ReniBufferConfig){
        .name = str("sprites buffer"),
        .usage = ReniBufferUsage_CopyDst | ReniBufferUsage_Storage,
        .data = slice_to((u8*)sprites_buffer, sizeof(sprites_buffer))
    });

    draw.atlas.binding = reni_create_binding(draw.reni, (ReniBindingConfig) {
        .name = sstr("atlas bind group"),
        .layout = draw.atlas.layout,
        .entries[0].sampler = draw.atlas.sampler,
        .entries[1].texture = draw.atlas.tex,
        .entries[2].buffer.buffer = draw.atlas.sprites_buffer,
    });
}

void draw_init_shaders(void)
{
    draw.shader_data.layout = reni_create_binding_layout(draw.reni, (ReniBindingLayoutConfig) { .entries[0] = {
        .visibility = ReniShaderStage_Vertex | ReniShaderStage_Fragment,
        .buffer.type = ReniBufferBindingType_Uniform,
    }});

    draw.shader_data.buffer = reni_create_buffer(draw.reni, (ReniBufferConfig){
        .name = sstr("shader data buffer"),
        .usage = ReniBufferUsage_CopyDst | ReniBufferUsage_Uniform
    });

    draw.shader_data.binding = reni_create_binding(draw.reni, (ReniBindingConfig) {
        .name = sstr("shader data"),
        .layout = draw.shader_data.layout,
        .entries[0].buffer.buffer = draw.shader_data.buffer
    });

    draw.shader = reni_create_shader(draw.reni, (ReniShaderConfig){
        .name = sstr("sprite shader"),
        .source.file = {
            .path = "./res/shaders/sprite.wgsl",
            .includes = array_slice(common_includes)
        },
        .layouts = { draw.shader_data.layout, draw.atlas.layout },
        .vertex = {
            .entry = sstr("vs_main"),
            .buffers[0] = {
                .instance = true,
                .stride = sizeof(Instance),
                .attributes[0] = {
                    .location = 0,
                    .offset = offsetof(Instance, pos),
                    .format = ReniVertexFormat_Float32x2,
                },
                .attributes[1] = {
                    .location = 1,
                    .offset = offsetof(Instance, scale),
                    .format = ReniVertexFormat_Float32x2,
                },
                .attributes[2] = {
                    .location = 2,
                    .offset = offsetof(Instance, rot),
                    .format = ReniVertexFormat_Float32,
                },
                .attributes[3] = {
                    .location = 3,
                    .offset = offsetof(Instance, sprite),
                    .format = ReniVertexFormat_Uint32,
                },
                .attributes[4] = {
                    .location = 4,
                    .offset = offsetof(Instance, opacity),
                    .format = ReniVertexFormat_Float32,
                },
                .attributes[5] = {
                    .location = 5,
                    .offset = offsetof(Instance, tint),
                    .format = ReniVertexFormat_Float32x4,
                },
            },
        },
        .fragment = {
            .entry = sstr("fs_main"),
            .targets[0] = {
                .format = reni_surface_get_format(draw.reni, draw.surface),
                .blend_state = {
                    .color = RENI_BLEND_STATE_BLEND,
                    .alpha = RENI_BLEND_STATE_OVERWRITE
                }
            }
        }
    });
}

static void on_reni_init(Reni* reni, void* _)
{
    draw.reni = reni;
    draw.surface = reni_create_surface(draw.reni, (ReniSurfaceConfig){ .window = draw.window });

    draw_load_sprites();
    draw_init_shaders();

    draw.instance_buffer = reni_create_buffer(draw.reni, (ReniBufferConfig) {  .usage = ReniBufferUsage_CopyDst | ReniBufferUsage_Vertex });

    input.ripple = ripple_initialize(draw._mem.frame, draw._mem.stable, (RippleBackendRendererConfig){ .reni = draw.reni });
    ripple_make_active_context(&input.ripple);
}

static void on_reni_error(str msg)
{
    mrw_abort("wgpu error: {}", msg);
}

bool draw_init(Allocator* stable, Allocator* frame)
{
    draw.initialized = true;
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef SDL_PLATFORM_APPLE
    flags |= SDL_WINDOW_METAL;
#endif
    draw._mem.frame = frame;
    draw._mem.stable = stable;

    draw.window = SDL_CreateWindow("buggin around", 1280, 720, flags);
    if (!draw.window)  mrw_abort("failed to create window");

    draw.reni = reni_create_reni((ReniConfig){
        .allocator = stable,
        .frame_allocator = frame,
        .init_callback = on_reni_init,
        .init_callback_data = nullptr,
        .error_callback = on_reni_error,
    });

    vektor_init(draw.instances, 1024, stable);

    draw.scaling = 1.0f;

    return true;
}

void draw_set_fullscreen(void)
{
    SDL_SetWindowFullscreen(draw.window, true);
}

void draw_set_size(u32 w, u32 h)
{
    SDL_SetWindowFullscreen(draw.window, false);
    SDL_SetWindowSize(draw.window, w, h);
}

f32 draw_width(void) { return draw.width * draw.scaling; }
f32 draw_height(void) { return draw.height * draw.scaling; }
vec2s draw_size(void) { return (vec2s){{ draw_width(), draw_height() }}; }

u8 draw_text_next_char(str text, u32* i)
{
    u32 len = slice_size(text);
    while (*i < len) {
        u8 ch = (u8)text.start[(*i)++];
        if (ch == '\\' && slice_at_or(text, *i, 0) == 'n') {
            (*i)++; return '\n';
        }
        if (ch == '\n' ||
            (ch >= FONT_FIRST_CHAR && ch < FONT_FIRST_CHAR + FONT_N_CHARS)) return ch;
    }
    return 0;
}

bool draw_char_has_glyph(u8 c)
{
    return draw.font.glyphs[c - FONT_FIRST_CHAR].size_px[0] > 0.0f;
}

u32 draw_text_n_sprites(str text)
{
    u32 n = 0, i = 0;
    for (u8 ch = 0; (ch = draw_text_next_char(text, &i));) n += ch != '\n' && draw_char_has_glyph(ch);
    return n;
}

void shift_instances(InstanceSlice s, f32 dx, f32 dy)
{
    if (dx == 0.0f && dy == 0.0f) return;
    slice_for_each(s, instance, Instance)
    {
        instance->pos[0] += dx;
        instance->pos[1] += dy;
    }
}

void draw_scene(Scene* scene, f32 time)
{
    if (!draw.surface.h.valid)
    {
        draw.surface = reni_create_surface(draw.reni, (ReniSurfaceConfig){ .window = draw.window });
    }

    SDL_GetWindowSizeInPixels(draw.window, &draw.width, &draw.height);
    ReniTexture target = reni_surface_acquire(draw.reni, draw.surface, (ReniSurfaceState){ .width = (u32)draw.width, .height = (u32)draw.height });
    if (!target.h.valid) return;

    draw.shader_data.data.width = (f32)draw.width * draw.scaling;
    draw.shader_data.data.height = (f32)draw.height * draw.scaling;
    draw.shader_data.data.time = time;
    reni_buffer_write(draw.reni, draw.shader_data.buffer, slice_u8_one(&draw.shader_data.data), 0);

    reni_begin(draw.reni);

    ReniRenderpass pass = reni_create_renderpass(draw.reni, (ReniRenderpassConfig){
        .name = str("sprite pass"),
        .targets[0] = {
            .texture = target,
            .clear = true,
            .clear_value = { 233.0f / 255.0f, 173.0f / 255.0f, 120.0f / 255.0f, 1.0 }
        },
    });

    { // draw sprites and shit
        vektor_clear(draw.instances);

        u32 n_sprites_per_layer[Layer_Count] = { 0 };
        {
            EntityIter iter = { .any = CT_Sprite | CT_Text};
            while (scene_tree_next_entity(scene, &iter))
            {
                Entity* e = iter.entity;
                str text = entity_get_text(e);
                n_sprites_per_layer[e->sprite.layer] += entity_has(e, CT_Text) ? draw_text_n_sprites(text) : (e->sprite.id ? 1 : 0);
            }
        }
        u32 layer_offset[Layer_Count] = { 0 };
        u32 offset = 0;
        for (u32 i = 0; i < Layer_Count; i++)
        {
            layer_offset[i] = offset;
            offset += n_sprites_per_layer[i];
        }
        buf_set(n_sprites_per_layer, 0, array_size(n_sprites_per_layer));
        vektor_ensure(draw.instances, offset);
        draw.instances.n_items = offset;
        EntityIter iter = { .any = CT_Sprite | CT_Text };
        while (scene_tree_next_entity(scene, &iter))
        {
            Entity* e = iter.entity;
            Instance base = (Instance) {
                .pos = { e->world.pos.x, e->world.pos.y },
                .scale = { e->world.scale.x, e->world.scale.y },
                .rot = e->world.rot,
                .sprite = e->sprite.id,
                .opacity = e->sprite.opacity,
                .tint = { e->sprite.tint.r, e->sprite.tint.g, e->sprite.tint.b, e->sprite.tint.a },
            };

            u32 layer = layer_offset[e->sprite.layer];
            u32* count = &n_sprites_per_layer[e->sprite.layer];
            Instance* out = draw.instances.items + layer;
            if (entity_has(e, CT_Text))
            {
                str text = entity_get_text(e);
                f32 text_scale = e->text.size / FONT_BASE_SIZE;
                base.scale[0] *= text_scale; base.scale[1] *= text_scale;
                f32 line_height = (draw.font.ascent - draw.font.descent + draw.font.line_gap) * text_scale;
                f32 align = text_align[e->text.align];

                vec2s o  = e->world.pos;
                vec2s ex = vec2_sub(entity_local_to_world_pos(e, (vec2s){{ 1.0f, 0.0f }}), o);
                vec2s ey = vec2_sub(entity_local_to_world_pos(e, (vec2s){{ 0.0f, 1.0f }}), o);

                u32 text_i = *count;
                u32 line_i = *count;
                u32 n_lines = 1;
                vec2s pos = {{ 0.0f, 0.0f }};
                u32 i = 0;
                u8 ch;
                while ((ch = draw_text_next_char(text, &i)))
                {
                    if (ch == '\n')
                    {
                        f32 shift = -pos.x * align;
                        shift_instances((InstanceSlice)slice_range(out, line_i, *count), shift * ex.x, shift * ex.y);
                        line_i = *count;
                        n_lines++;
                        pos.x = 0.0f;
                        pos.y -= line_height;
                        continue;
                    }

                    if (draw_char_has_glyph(ch))
                    {
                        base.pos[0] = o.x + pos.x * ex.x + pos.y * ey.x;
                        base.pos[1] = o.y + pos.x * ex.y + pos.y * ey.y;
                        base.sprite = (SpriteId)(SPRITE_COUNT + (ch - FONT_FIRST_CHAR));
                        out[(*count)++] = base;
                    }
                    pos.x += draw.font.glyphs[ch - FONT_FIRST_CHAR].advance * text_scale;
                }

                f32 shift = -pos.x * align;
                shift_instances((InstanceSlice)slice_range(out, line_i, *count), shift * ex.x, shift * ex.y);

                if (e->text.align == TextAlign_Center)
                {
                    f32 dy = ((f32)(n_lines - 1) * line_height - (draw.font.ascent + draw.font.descent) * text_scale) * 0.5f;
                    shift_instances((InstanceSlice)slice_range(out, text_i, *count), dy * ey.x, dy * ey.y);
                }
            }
            else if (e->sprite.id != SPRITE_NONE)
            {
                out[(*count)++] = base;
            }
        }
        reni_buffer_write(draw.reni, draw.instance_buffer, slice_vektor_u8(draw.instances), 0);

        if (draw.instances.n_items > 0)
        {
            reni_renderpass_set_shader(draw.reni, pass, draw.shader);
            reni_renderpass_set_binding(draw.reni, pass, 0, draw.shader_data.binding);
            reni_renderpass_set_binding(draw.reni, pass, 1, draw.atlas.binding);
            reni_renderpass_draw(draw.reni, pass, (ReniDrawConfig) {
                .n_vertices = 6,
                .n_instances = draw.instances.n_items,
                .vertices = draw.instance_buffer
            });
        }
    }

    reni_submit_renderpass(draw.reni, pass);
    ripple_submit(&input.ripple, draw.width, draw.height, (RippleRenderData) { .reni = draw.reni, .surface = target });
    reni_end(draw.reni);
}

bool draw_is_ready(void)
{
    return draw.reni && reni_is_ready(draw.reni);
}

void draw_destroy(void)
{
    if (draw.surface.h.valid) reni_release_surface(draw.reni, draw.surface);
    SDL_DestroyWindow(draw.window);
}
