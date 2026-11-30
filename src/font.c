#define BUGGIN_FONT
#include "base.c"

#define FONT_FIRST_CHAR 32
#define FONT_N_CHARS 96
#define FONT_BASE_SIZE 64.0f

STRUCT(Glyph)
{
    f32 uv0[2];
    f32 uv1[2];
    f32 size_px[2];
    f32 offset_px[2];
    f32 advance;
};

STRUCT(Font) {
    Glyph glyphs[FONT_N_CHARS];
    f32 ascent, descent, line_gap;
};

static Font font_bake(Reni* reni, ReniTexture texture, u32 layer, Allocator* frame)
{
    Font font = { 0 };

    u8Slice file = read_file("./res/roboto.ttf", frame);

    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, file.start, stbtt_GetFontOffsetForIndex(file.start, 0)))
        mrw_abort("failed loading font");

    f32 scale = stbtt_ScaleForPixelHeight(&info, FONT_BASE_SIZE);

    i32 ascent, descent, line_gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
    font.ascent = ascent * scale;
    font.descent = descent * scale;
    font.line_gap = line_gap * scale;

    u8* sdfs[FONT_N_CHARS] = { 0 };
    stbrp_rect rects[FONT_N_CHARS] = { 0 };
    i32 n_rects = 0;
    for (i32 i = 0; i < FONT_N_CHARS; i++)
    {
        i32 cp = FONT_FIRST_CHAR + i;
        Glyph* g = &font.glyphs[i];
        *g = (Glyph){ 0 };

        i32 advance, lsb;
        stbtt_GetCodepointHMetrics(&info, cp, &advance, &lsb);
        g->advance = advance * scale;

        i32 w, h, ox, oy;
        sdfs[i] = stbtt_GetCodepointSDF(&info, scale, cp, 8, 128, (f32)128 / 8, &w, &h, &ox, &oy);
        if (!sdfs[i]) continue;

        g->size_px[0] = (f32)w;
        g->size_px[1] = (f32)h;
        g->offset_px[0] = (f32)ox;
        g->offset_px[1] = (f32)oy;

        rects[n_rects++] = (stbrp_rect){ .id = i, .w = w + 1, .h = h + 1 };
    }

    stbrp_node* nodes = mrw_alloc_n(frame, stbrp_node, ATLAS_SIZE);
    stbrp_context ctx;
    stbrp_init_target(&ctx, ATLAS_SIZE, ATLAS_SIZE, nodes, ATLAS_SIZE);
    if (!stbrp_pack_rects(&ctx, rects, n_rects))
        mrw_abort("font does not fit into atlas");

    usize layer_size = (usize)ATLAS_SIZE * ATLAS_SIZE * 4;
    u8* data = mrw_alloc_n(frame, u8, layer_size);
    memset(data, 0, layer_size);

    for (i32 r = 0; r < n_rects; r++)
    {
        const stbrp_rect* rect = &rects[r];
        Glyph* g = &font.glyphs[rect->id];
        const u8* sdf = sdfs[rect->id];
        i32 w = (i32)g->size_px[0];
        i32 h = (i32)g->size_px[1];

        for (i32 y = 0; y < h; y++)
        {
            for (i32 x = 0; x < w; x++)
            {
                u8 d = sdf[y * w + x];
                u8* px = &data[((usize)(rect->y + y) * ATLAS_SIZE + rect->x + x) * 4];
                px[0] = px[1] = px[2] = px[3] = d;
            }
        }

        g->uv0[0] = (f32)rect->x / ATLAS_SIZE;
        g->uv0[1] = (f32)rect->y / ATLAS_SIZE;
        g->uv1[0] = (f32)(rect->x + w) / ATLAS_SIZE;
        g->uv1[1] = (f32)(rect->y + h) / ATLAS_SIZE;
    }

    for (i32 i = 0; i < FONT_N_CHARS; i++)
        stbtt_FreeSDF(sdfs[i], info.userdata);

    reni_texture_write_layer(reni, texture, (u8Slice)slice_to(data, layer_size), layer);
    return font;
}
