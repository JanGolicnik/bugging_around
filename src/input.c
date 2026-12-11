#define BUGGIN_INPUT
#include "base.c"

STRUCT(Finger)
{
    SDL_FingerID id;
    f32 x, y;
    f32 down_time;
    u64 consumed_at;
};

typedef GENARR_ITER_ALIAS(Finger, f) FingerIter;
typedef GenarrHandle FingerId;

struct {
    GENARR(Finger) fingers;
    RippleContext ripple;
} input;

STRUCT(FingerQuery)
{
    vec2s at;
    union {
        f32 radius;
        vec2s wh;
    };
    f32 length;
};

bool _finger_pressed_now(const Finger* f)
{
    return f->down_time == timer.game.time && f->consumed_at != timer.game.tick;
}

bool finger_in_area(const Finger* f, const FingerQuery* q)
{
    if (q->radius > 0.f)
    {
        f32 dx = f->x - q->at.x;
        f32 dy = f->y - q->at.y;
        return dx * dx + dy * dy < q->radius * q->radius;
    }
    if (vec2_len2(q->wh) > 0.0f)
    {
        return f->x > q->at.x - q->wh.x * 0.5f && f->x < q->at.x + q->wh.x * 0.5f
            && f->y > q->at.y - q->wh.y * 0.5f && f->y < q->at.y + q->wh.y * 0.5f;
    }
    return true;
}

void input_on_finger(SDL_FingerID id, f32 x, f32 y, bool down, bool motion)
{
    Finger* f = nullptr;
    FingerIter iter = { 0 };
    while (genarr_next_valid(input.fingers, &iter))
    {
        if (iter.f->id != id) continue;
        f = iter.f;
        break;
    }

    if (down) {
        if (!f) {
            FingerId h = genarr_add(input.fingers, (Finger){ .id = id });
            f = genarr_get(input.fingers, h);
        }
        f->down_time   = timer.game.time;
        f->consumed_at = UINT64_MAX;
        f->x = x; f->y = y;
        return;
    }

    if (!f) return;

    if (motion) {
        f->x = x;
        f->y = y;
        return;
    }

    genarr_remove(input.fingers, iter.handle);
}

void finger_consume(FingerId id)
{
    Finger* f = genarr_get(input.fingers, id);
    if (f) f->consumed_at = timer.game.tick;
}

bool _is_finger_pressed(FingerId* out, const FingerQuery* q)
{
    *out = (FingerId){ 0 };
    FingerIter it = { 0 };
    while (genarr_next_valid(input.fingers, &it))
    {
        if (!_finger_pressed_now(it.f) || !finger_in_area(it.f, q)) continue;
        *out = it.handle;
        return true;
    }
    return false;
}

bool _is_finger_down(FingerId* out, const FingerQuery* q)
{
    if (q->length == 0.0f)
    {
        if (out->valid && genarr_is(input.fingers, *out)) return true;
        return _is_finger_pressed(out, q);
    }

    if (out->valid)
    {
        Finger* f = genarr_get(input.fingers, *out);
        if (!f || !finger_in_area(f, q)) *out = (FingerId){ 0 };
    }
    if (!out->valid && !_is_finger_pressed(out, q)) return false;
    Finger* f = genarr_get(input.fingers, *out);
    return timer.game.time - f->down_time >= q->length;
}

#define is_finger_pressed(out, ...) _is_finger_pressed((out), &(FingerQuery){ __VA_ARGS__ })
#define is_finger_down(out, ...)    _is_finger_down((out),    &(FingerQuery){ __VA_ARGS__ })

bool is_any_finger_pressed(void)
{
    FingerIter it = { 0 };
    while (genarr_next_valid(input.fingers, &it))
        if (_finger_pressed_now(it.f)) return true;
    return false;
}

bool is_any_finger_down(void)
{
    FingerIter it = { 0 };
    return genarr_next_valid(input.fingers, &it);
}

bool finger_alive(FingerId id)
{
    return genarr_is(input.fingers, id);
}

vec2s finger_pos(FingerId id)
{
    Finger* f = genarr_get(input.fingers, id);
    if (!f) return VEC2_ZERO;
    return (vec2s){{ f->x, f->y }};
}
