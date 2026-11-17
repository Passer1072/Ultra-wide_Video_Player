#include "anim.h"
#include "animcode.h"

f32 anim_ease(UwEase e, f32 t) {
    t = uw_saturate(t);
    switch (e) {
    case UW_EASE_IN: return t * t * t;
    case UW_EASE_OUT: { f32 u = 1 - t; return 1 - u * u * u; }
    case UW_EASE_IN_OUT: return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
    case UW_EASE_HOLD: return t < 1 ? 0 : 1;
    default: return t;
    }
}

static f32 ease_out_back(f32 t) {
    const f32 c1 = 1.20158f, c3 = c1 + 1;
    f32 u = t - 1;
    return 1 + c3 * u * u * u + c1 * u * u;
}

f32 anim_key_value(const UwKey *keys, f64 t, f32 fallback) {
    size_t n = uw_vec_len(keys);
    if (!n) return fallback;
    if (t <= keys[0].t) return keys[0].v;
    if (t >= keys[n - 1].t) return keys[n - 1].v;
    for (size_t i = 0; i + 1 < n; i++) {
        if (t >= keys[i].t && t <= keys[i + 1].t) {
            f64 span = keys[i + 1].t - keys[i].t;
            f32 u = span > 1e-9 ? (f32)((t - keys[i].t) / span) : 1.0f;
            return uw_lerpf(keys[i].v, keys[i + 1].v, anim_ease(keys[i].ease, u));
        }
    }
    return fallback;
}

static void apply_entrance(UwAnimIn a, f32 p, bool exiting, const UwLayer *l, LayerEval *o) {
    /* p: 0 = hidden state, 1 = settled */
    f32 e = exiting ? anim_ease(UW_EASE_IN, p) : ease_out_back(uw_saturate(p));
    f32 eo = exiting ? p : anim_ease(UW_EASE_OUT, p);
    f32 dist = 90.0f;
    switch (a) {
    case UW_IN_FADE: o->opacity *= eo; break;
    case UW_IN_SLIDE_UP: o->y += (1 - e) * dist; o->opacity *= eo; break;
    case UW_IN_SLIDE_DOWN: o->y -= (1 - e) * dist; o->opacity *= eo; break;
    case UW_IN_SLIDE_LEFT: o->x += (1 - e) * dist * 1.5f; o->opacity *= eo; break;
    case UW_IN_SLIDE_RIGHT: o->x -= (1 - e) * dist * 1.5f; o->opacity *= eo; break;
    case UW_IN_ZOOM: o->scale *= 0.55f + 0.45f * e; o->opacity *= eo; break;
    case UW_IN_TYPEWRITER:
        if (l->type == UW_LAYER_TEXT) o->reveal = UW_MIN(o->reveal < 0 ? 1.0f : o->reveal, p);
        else o->opacity *= eo;
        break;
    case UW_IN_BLUR: o->blur = UW_MAX(o->blur, 1 - eo); o->opacity *= eo; o->scale *= 1.0f + 0.06f * (1 - eo); break;
    default: break;
    }
}

static f64 g_free_t = -1;
void anim_set_free_time(f64 t) { g_free_t = t; }
f64  anim_free_time(f64 timeline_t) { return g_free_t >= 0 ? g_free_t : timeline_t; }

void anim_eval(const UwProject *p, const UwLayer *l, f64 t, i64 iteration, LayerEval *o) {
    memset(o, 0, sizeof *o);
    o->reveal = -1;
    o->shine = -1;
    o->x = l->x;
    o->y = l->y;
    o->scale = l->scale;
    o->rotation = l->rotation;
    o->opacity = l->opacity;
    if (!l->visible) return;
    f64 s, e;
    project_layer_range(p, l, &s, &e);
    bool whole = !l->anchor_clip[0] && l->end <= l->start;
    if (!whole && (t < s || t >= e)) return;
    o->visible = true;
    f64 local = t - s;
    o->local_t = local;

    /* keyframes override base values (times relative to layer start) */
    if (l->keys[UW_PROP_X]) o->x = anim_key_value(l->keys[UW_PROP_X], local, o->x);
    if (l->keys[UW_PROP_Y]) o->y = anim_key_value(l->keys[UW_PROP_Y], local, o->y);
    if (l->keys[UW_PROP_SCALE]) o->scale = anim_key_value(l->keys[UW_PROP_SCALE], local, o->scale);
    if (l->keys[UW_PROP_ROTATION]) o->rotation = anim_key_value(l->keys[UW_PROP_ROTATION], local, o->rotation);
    if (l->keys[UW_PROP_OPACITY]) o->opacity = anim_key_value(l->keys[UW_PROP_OPACITY], local, o->opacity);

    /* entrance (whole-timeline layers: only on the first pass) */
    if (l->anim_in != UW_IN_NONE && l->in_dur > 0.01f && (!whole || iteration == 0) && local < l->in_dur) {
        f32 pr = (f32)(local / l->in_dur);
        if (l->anim_in == UW_IN_TYPEWRITER) pr = (f32)(local / l->in_dur);
        apply_entrance(l->anim_in, pr, false, l, o);
    }
    if (l->anim_in == UW_IN_TYPEWRITER && l->type == UW_LAYER_TEXT && o->reveal < 0 && (!whole || iteration == 0) && local < l->in_dur)
        o->reveal = (f32)(local / l->in_dur);
    /* exit */
    if (!whole && l->anim_out != UW_IN_NONE && l->out_dur > 0.01f) {
        f64 rem = e - t;
        if (rem < l->out_dur) apply_entrance(l->anim_out, (f32)(rem / l->out_dur), true, l, o);
    }
    /* loops (absolute time keeps motion continuous across clip boundaries) */
    /* phases in double precision on the free clock: smooth for days of kiosk playback, no jump at video loops */
    f64 sp = l->loop_speed, am = l->loop_amount, ft = anim_free_time(t);
    switch (l->loop) {
    case UW_LOOP_FLOAT: o->y += (f32)(sin(ft * sp * 1.3) * am * 24.0); break;
    case UW_LOOP_BREATHE: o->scale *= (f32)(1.0 + sin(ft * sp * 1.6) * am * 0.06); break;
    case UW_LOOP_PULSE: o->opacity *= (f32)(1.0 - am * 0.45 * (0.5 + 0.5 * sin(ft * sp * 2.2))); break;
    case UW_LOOP_SWAY: o->rotation += (f32)(sin(ft * sp * 1.1) * am * 5.0); break;
    case UW_LOOP_ROTATE: o->rotation += (f32)fmod(ft * sp * 36.0 * (0.2 + am), 360.0); break;
    case UW_LOOP_MARQUEE: o->marquee = (f32)fmod(ft * sp * 140.0, 1e6); break;
    case UW_LOOP_SHINE: {
        f64 period = 3.2 / UW_MAX(sp, 0.05);
        o->shine = (f32)(fmod(ft, period) / period * 1.6 - 0.3);
        break;
    }
    default: break;
    }
    if (l->anim_code) animcode_apply(l->anim_code, l, t, ft, iteration, o);      /* the layer's own animation code, last */
    o->opacity = uw_saturate(o->opacity);
}
