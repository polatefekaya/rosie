/* Pure C17 Soulful Architectural Wild-Rose Aperture — Playful Soul v2.
 *
 * Combines 100% solid monolithic 5-blade vector craft (Pentagram / Apple SF Symbol grade) with
 * Pixar "Luxo Jr." character acting: area-preserving squash-and-stretch, crisp single/double
 * aperture blinks, curious ear-perk head tilts, eager "hand-raise" vocal petals with affectionate
 * neighbor lean, joyful 72-degree celebratory surge twirls, peek-left/right thinking pauses,
 * proud Sent bounce, and real-time voice-reactive Edit scribbling.
 */
#include "volly_mascot.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Canonical refined editorial botanical palette (zero neon AI slop). */
static const double kPaletteRgb[VOLLY_MPAL_COUNT][3] = {
    [VOLLY_MPAL_ROSE]  = { 0.89, 0.34, 0.43 }, /* Wild Rose Crimson */
    [VOLLY_MPAL_GOLD]  = { 0.94, 0.72, 0.28 }, /* Voice Edit warm gold */
    [VOLLY_MPAL_CHALK] = { 0.95, 0.96, 0.98 }, /* Paused crisp chalk */
    [VOLLY_MPAL_SAGE]  = { 0.36, 0.78, 0.62 }, /* Sent fresh sage */
    [VOLLY_MPAL_AMBER] = { 0.95, 0.56, 0.26 }, /* Alert crisp amber */
};

static double mclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static double next_rand01(uint32_t *st) {
    uint32_t x = *st ? *st : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *st = x;
    return (double)(x & 0x00FFFFFFu) / (double)0x01000000u;
}

/* Apply area-preserving squash-and-stretch, playful head-tilt, uniform scale & offset around origin. */
static VollyPt2 apply_acting_xform(VollyPt2 p, double scale, double squash, double tilt, VollyPt2 offset) {
    double sx = scale * (1.0 - squash);
    double sy = scale * (1.0 + squash);
    double x  = p.x * sx;
    double y  = p.y * sy;
    if (fabs(tilt) > 1e-5) {
        double c = cos(tilt), s = sin(tilt);
        double rx = x * c - y * s;
        double ry = x * s + y * c;
        x = rx;
        y = ry;
    }
    return (VollyPt2){ .x = x + offset.x, .y = y + offset.y };
}

static void sp2_init(VollySpring2D *s, VollyPt2 p, double k, double d) {
    volly_spring_init(&s->x, p.x, k, d);
    volly_spring_init(&s->y, p.y, k, d);
}

static void sp2_snap(VollySpring2D *s, VollyPt2 p) {
    volly_spring_reset(&s->x, p.x);
    volly_spring_reset(&s->y, p.y);
}

static VollyPt2 sp2_step(VollySpring2D *s, VollyPt2 target, double dt) {
    return (VollyPt2){
        .x = volly_spring_step(&s->x, target.x, dt),
        .y = volly_spring_step(&s->y, target.y, dt),
    };
}

static int state_palette_slot(VollyMascotState st) {
    switch (st) {
        case VOLLY_MASCOT_EDITING:   return VOLLY_MPAL_GOLD;
        case VOLLY_MASCOT_PAUSED:    return VOLLY_MPAL_CHALK;
        case VOLLY_MASCOT_SENT:      return VOLLY_MPAL_SAGE;
        case VOLLY_MASCOT_ALERT:     return VOLLY_MPAL_AMBER;
        case VOLLY_MASCOT_IDLE:
        case VOLLY_MASCOT_LISTENING:
        case VOLLY_MASCOT_POLISHING:
        case VOLLY_MASCOT_CANCELLED:
        default:                     return VOLLY_MPAL_ROSE;
    }
}

const char *volly_mascot_mood_name(VollyMascotMood mood) {
    switch (mood) {
        case VOLLY_MOOD_REST:      return "Calm Breath";
        case VOLLY_MOOD_BLINK:     return "Aperture Blink";
        case VOLLY_MOOD_GLANCE:    return "Curious Glance";
        case VOLLY_MOOD_STRETCH:   return "Blossom Stretch";
        case VOLLY_MOOD_BREEZE:    return "Breeze Ripple";
        case VOLLY_MOOD_WAKE_PERK: return "Hey Volly!";
        case VOLLY_MOOD_WHISPER:   return "Whisper Curl";
        case VOLLY_MOOD_SPEAKING:  return "Conversational";
        case VOLLY_MOOD_RAPID:     return "Playful Flow";
        case VOLLY_MOOD_SURGE:     return "Joyful Twirl";
        case VOLLY_MOOD_WAITING:   return "Waiting";
        case VOLLY_MOOD_PEEKING:   return "Peeking Around";
        case VOLLY_MOOD_ORBIT:     return "Thinking Twirl";
        case VOLLY_MOOD_EDIT:      return "Voice Edit";
        case VOLLY_MOOD_SCRIBBLE:  return "Scribbling";
        case VOLLY_MOOD_PAUSED:    return "Tiptoe Pause";
        case VOLLY_MOOD_SENT:      return "Delivered!";
        case VOLLY_MOOD_CANCELLED: return "Dismissed";
        case VOLLY_MOOD_ALERT:     return "Attention";
    }
    return "Ready";
}

/* Real-time 5-band vocal Goertzel harmonic filterbank + ZCR brightness (pure C17, zero heap). */
void volly_mascot_analyze_pcm(
    const float           *samples,
    size_t                 count,
    int                    sample_rate,
    double                 sensitivity,
    VollyMascotAudioFrame *out
) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!samples || count == 0) return;

    double sr   = (sample_rate > 1000) ? (double)sample_rate : 16000.0;
    double sens = (sensitivity > 0.1)  ? sensitivity : 1.0;

    size_t n = count;
    const float *p = samples;
    if (n > 512) {
        p = samples + (count - 512);
        n = 512;
    }

    double sum_sq = 0.0;
    double pk     = 0.0;
    size_t zcr    = 0;
    float  prev   = p[0];
    for (size_t i = 0; i < n; i++) {
        double v = (double)p[i];
        sum_sq += v * v;
        double a = fabs(v);
        if (a > pk) pk = a;
        if (i > 0 && ((p[i] >= 0.0f && prev < 0.0f) || (p[i] < 0.0f && prev >= 0.0f))) {
            zcr++;
        }
        prev = p[i];
    }

    double rms = sqrt(sum_sq / (double)n);
    out->voice_level = mclamp(pow(rms * 11.5 * sens, 0.72), 0.0, 1.0);
    out->voice_peak  = mclamp(pow(pk  * 3.9  * sens, 0.72), 0.0, 1.0);

    double zcr_rate   = (n > 1) ? ((double)zcr / (double)(n - 1)) : 0.0;
    double bright_raw = mclamp((zcr_rate - 0.04) / 0.34, 0.0, 1.0);
    out->voice_brightness = (out->voice_level > 0.03) ? bright_raw : 0.0;

    static const double kBandHz[VOLLY_ROSE_PETALS]   = { 190.0, 460.0, 960.0, 1950.0, 3700.0 };
    static const double kBandGain[VOLLY_ROSE_PETALS] = {  18.0,  16.0,  19.0,   24.0,   32.0 };
    double inv_n    = 1.0 / (double)n;
    double win_step = (n > 1) ? (2.0 * M_PI / (double)(n - 1)) : 0.0;

    for (int b = 0; b < VOLLY_ROSE_PETALS; b++) {
        double omega = 2.0 * M_PI * kBandHz[b] / sr;
        double coeff = 2.0 * cos(omega);
        double s1 = 0.0, s2 = 0.0;
        for (size_t i = 0; i < n; i++) {
            double w  = 0.5 * (1.0 - cos(win_step * (double)i));
            double s0 = (double)p[i] * w + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        double mag   = (power > 0.0) ? (sqrt(power) * inv_n * 2.0) : 0.0;
        out->band_energy[b] = mclamp(pow(mag * kBandGain[b] * sens, 0.72), 0.0, 1.0);
    }
}

/* Precision-engineered solid Wild-Rose Aperture Blade (72-deg sector, clean negative-space channel). */
static void make_aperture_blade_targets(
    double ang, double iris_r, double outer_r, double spiral_twist, double fullness,
    double scale, double squash, double tilt, VollyPt2 offset,
    VollyPt2 out_pts[VOLLY_PETAL_PTS]
) {
    double r_in  = fmax(0.03, iris_r);
    double r_out = fmax(r_in + 0.14, outer_r);
    double r_mid = r_in + (r_out - r_in) * 0.46;
    double r_hi  = r_in + (r_out - r_in) * 0.86;
    double fw    = mclamp(fullness, -0.07, 0.07);

    double a0 = -0.34;
    double a1 =  0.22 + spiral_twist * 0.14 + fw * 0.25;
    double a2 =  0.46 + spiral_twist * 0.40 + fw;
    double a3 =  0.10 + spiral_twist * 0.46;
    double a4 = -0.34 + spiral_twist * 0.36 - fw;
    double a5 = -0.44 + spiral_twist * 0.12 - fw * 0.25;

    double radii[VOLLY_PETAL_PTS]  = { r_in * 1.06, r_in * 1.04, r_hi, r_out, r_hi * 0.96, r_mid };
    double angles[VOLLY_PETAL_PTS] = { a0, a1, a2, a3, a4, a5 };

    for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
        double a = ang + angles[k];
        VollyPt2 p = { cos(a) * radii[k], sin(a) * radii[k] };
        out_pts[k] = apply_acting_xform(p, scale, squash, tilt, offset);
    }
}

/* Map the 6-point loop onto a crisp rounded capsule bar p0 -> p1 (or circular dot when p0 == p1!). */
static void make_bar_targets(VollyPt2 p0, VollyPt2 p1, double hw, VollyPt2 out_pts[VOLLY_PETAL_PTS]) {
    double dx  = p1.x - p0.x;
    double dy  = p1.y - p0.y;
    double len = hypot(dx, dy);
    if (len < 1e-4) {
        for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
            double a = (double)k * (2.0 * M_PI / (double)VOLLY_PETAL_PTS);
            out_pts[k] = (VollyPt2){ p0.x + cos(a) * hw, p0.y + sin(a) * hw };
        }
        return;
    }
    double ux = dx / len, uy = dy / len;
    double nx =  uy,      ny = -ux;

    out_pts[0] = (VollyPt2){ p0.x - ux * (hw * 0.85),       p0.y - uy * (hw * 0.85) };
    out_pts[1] = (VollyPt2){ p0.x + dx * 0.05 + nx * hw,    p0.y + dy * 0.05 + ny * hw };
    out_pts[2] = (VollyPt2){ p0.x + dx * 0.95 + nx * hw,    p0.y + dy * 0.95 + ny * hw };
    out_pts[3] = (VollyPt2){ p1.x + ux * (hw * 0.85),       p1.y + uy * (hw * 0.85) };
    out_pts[4] = (VollyPt2){ p0.x + dx * 0.95 - nx * hw,    p0.y + dy * 0.95 - ny * hw };
    out_pts[5] = (VollyPt2){ p0.x + dx * 0.05 - nx * hw,    p0.y + dy * 0.05 - ny * hw };
}

static void start_next_idle_behavior(VollyMascotEngine *eng, int forced_act) {
    int act = forced_act;
    if (act <= 0) {
        double r = next_rand01(&eng->rng);
        if      (r < 0.42) act = 1; /* Curious Glance */
        else if (r < 0.74) act = 3; /* Breeze Ripple */
        else               act = 2; /* Blossom Stretch */
    }
    eng->idle_act     = act;
    eng->idle_act_age = 0.0;
    if (act == 1) {
        double a = next_rand01(&eng->rng) * 2.0 * M_PI;
        eng->glance_dx    = cos(a) * 0.115;
        eng->glance_dy    = sin(a) * 0.080;
        eng->idle_act_dur = 2.0 + next_rand01(&eng->rng) * 1.0;
    } else if (act == 2) {
        eng->idle_act_dur = 2.3;
    } else {
        eng->idle_act_dur = 1.6;
    }
    eng->idle_timer = 2.8 + next_rand01(&eng->rng) * 2.4;
}

/* Step 5 identical critically-damped palette springs -> sum == 1.0 identically (ZERO white flash!). */
static void step_palette_colors(VollyMascotEngine *eng, VollyMascotState st, double dt, VollyMascotPose *out) {
    int target_pal = state_palette_slot(st);
    if (!eng->initialized) {
        for (int c = 0; c < VOLLY_MPAL_COUNT; c++) {
            volly_spring_reset(&eng->color_w_s[c], (c == target_pal) ? 1.0 : 0.0);
        }
    }
    double w_sum = 0.0;
    for (int c = 0; c < VOLLY_MPAL_COUNT; c++) {
        double w = mclamp(volly_spring_step(&eng->color_w_s[c], (c == target_pal) ? 1.0 : 0.0, dt), 0.0, 1.0);
        out->color_w[c] = w;
        w_sum += w;
    }
    if (w_sum > 1e-6) {
        for (int c = 0; c < VOLLY_MPAL_COUNT; c++) out->color_w[c] /= w_sum;
    } else {
        out->color_w[target_pal] = 1.0;
    }
    for (int ch = 0; ch < 3; ch++) {
        double acc = 0.0;
        for (int c = 0; c < VOLLY_MPAL_COUNT; c++) acc += out->color_w[c] * kPaletteRgb[c][ch];
        out->accent_rgb[ch] = mclamp(acc, 0.0, 1.0);
    }
}

/* Advance single or double aperture blink; returns closure factor [0..1]. */
static double step_blink_envelope(VollyMascotEngine *eng, bool can_auto_blink, double play_scale, double dt) {
    if (can_auto_blink && !eng->blink_active && play_scale > 0.2) {
        eng->blink_timer -= dt;
        if (eng->blink_timer <= 0.0) {
            bool dbl = (next_rand01(&eng->rng) < 0.38);
            volly_mascot_trigger_blink(eng, dbl);
            eng->blink_timer = 3.8 + next_rand01(&eng->rng) * 3.4;
        }
    }
    if (!eng->blink_active) return 0.0;

    eng->blink_age += dt;
    const double dur1 = 0.115;
    const double gap  = 0.075;
    const double dur2 = 0.110;

    if (eng->blink_age < dur1) {
        return pow(sin((eng->blink_age / dur1) * M_PI), 0.85);
    }
    if (eng->blink_double) {
        double t2 = eng->blink_age - (dur1 + gap);
        if (t2 < 0.0) return 0.0;
        if (t2 < dur2) return pow(sin((t2 / dur2) * M_PI), 0.85);
    }
    eng->blink_active = false;
    return 0.0;
}

void volly_mascot_init(VollyMascotEngine *eng, uint32_t seed) {
    if (!eng) return;
    memset(eng, 0, sizeof(*eng));
    eng->rng            = seed ? seed : 0x6D2B79F5u;
    eng->idle_timer     = 2.2;
    eng->blink_timer    = 2.6;
    eng->wave_age       = 10.0;
    eng->eager_age      = 10.0;
    eng->last_onset_age = 1.0;

    for (int c = 0; c < VOLLY_MPAL_COUNT; c++) {
        volly_spring_init(&eng->color_w_s[c], (c == VOLLY_MPAL_ROSE) ? 1.0 : 0.0, 175.0, 26.5);
    }

    volly_spring_init(&eng->bloom_s,  0.22, 185.0, 19.8);
    volly_spring_init(&eng->polish_s, 0.00, 160.0, 19.0);
    volly_spring_init(&eng->edit_s,   0.00, 210.0, 21.0);
    volly_spring_init(&eng->pause_s,  0.00, 210.0, 22.0);
    volly_spring_init(&eng->sent_s,   0.00, 220.0, 21.0);
    volly_spring_init(&eng->cancel_s, 0.00, 220.0, 22.0);
    volly_spring_init(&eng->alert_s,  0.00, 220.0, 21.0);

    sp2_init(&eng->lean_s, (VollyPt2){0.0, 0.0}, 120.0, 15.6);
    volly_spring_init(&eng->shake_x_s,   0.0, 460.0, 19.0);
    volly_spring_init(&eng->hop_y_s,     0.0, 310.0, 17.8);
    volly_spring_init(&eng->squash_s,    0.0, 290.0, 20.5); /* area-preserving squash/stretch */
    volly_spring_init(&eng->tilt_s,      0.0, 145.0, 16.5); /* curious head tilt */
    volly_spring_init(&eng->twirl_s,     0.0, 135.0, 17.5); /* exact 72-deg celebratory twirl */
    volly_spring_init(&eng->rot_boost_s, 0.0,  95.0, 16.5);

    /* Apple-calibrated tactile per-vertex springs (zeta ~ 0.56..0.78: supple, lively, zero Jell-O!) */
    static const double kStiff[VOLLY_PETAL_PTS] = { 265.0, 240.0, 185.0, 200.0, 182.0, 225.0 };
    static const double kDamp[VOLLY_PETAL_PTS]  = {  24.8,  21.8,  15.8,  16.4,  15.6,  20.4 };

    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        double stg = 1.0 + 0.052 * (double)i;
        VollyPetalSoftBody *pr = &eng->petals[i];
        for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
            sp2_init(&pr->pts[k], (VollyPt2){0.0, 0.0}, kStiff[k] * stg, kDamp[k] * (0.97 + 0.015 * (double)i));
        }
        sp2_init(&pr->bar_p0, (VollyPt2){0.0, 0.0}, 225.0 * stg, 20.5);
        sp2_init(&pr->bar_p1, (VollyPt2){0.0, 0.0}, 198.0 * stg, 18.2);
        volly_spring_init(&pr->bar_radius, 0.062, 210.0, 21.0);
        volly_spring_init(&pr->alpha,      1.0,   185.0 * stg, 21.0);
        volly_spring_init(&pr->glyph_mode, 0.0,   200.0,       21.0);
        volly_spring_init(&pr->emphasis,   0.0,   220.0,       19.5);
    }
}

void volly_mascot_jiggle_kick(VollyMascotEngine *eng, double strength) {
    if (!eng) return;
    double s = strength * 0.60;
    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        double ang = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle + eng->twirl_s.value;
        double ux = cos(ang), uy = sin(ang);
        double nx =  uy,      ny = -ux;
        eng->petals[i].pts[3].x.velocity += ux * (1.45 * s);
        eng->petals[i].pts[3].y.velocity += uy * (1.45 * s);
        eng->petals[i].pts[2].x.velocity += (ux * 0.90 + nx * 0.65) * s;
        eng->petals[i].pts[2].y.velocity += (uy * 0.90 + ny * 0.65) * s;
        eng->petals[i].pts[4].x.velocity += (ux * 0.90 - nx * 0.65) * s;
        eng->petals[i].pts[4].y.velocity += (uy * 0.90 - ny * 0.65) * s;
    }
}

void volly_mascot_trigger_wake(VollyMascotEngine *eng) {
    if (!eng) return;
    eng->wake_active = true;
    eng->wake_age    = 0.0;
    eng->idle_act    = 0;
    eng->blink_active = false;
    /* Brief anticipation squish down before popping happily upward! */
    eng->squash_s.velocity    -= 1.9;
    eng->hop_y_s.velocity     += 0.65;
    eng->rot_boost_s.velocity += 2.4;
}

void volly_mascot_trigger_blink(VollyMascotEngine *eng, bool double_blink) {
    if (!eng) return;
    eng->blink_active = true;
    eng->blink_double = double_blink;
    eng->blink_age    = 0.0;
}

/* Build target coordinates for the 5 glyph states (Sent ✓, Pause ||, Cancel ×, Edit Stylus, Alert !). */
static void build_glyph_blade(
    const VollyMascotEngine *eng, VollyMascotState st, int i, double lvl, double play_scale,
    double scale, double squash, double tilt, VollyPt2 base_offset,
    VollyPt2 tgt_pts[VOLLY_PETAL_PTS], VollyPt2 *tb0, VollyPt2 *tb1,
    double *t_br, double *t_alpha, double *t_glyph
) {
    *t_glyph = 1.0;
    *t_alpha = 0.0;
    *t_br    = 0.062;
    VollyPt2 p0 = { 0.0, 0.0 }, p1 = { 0.0, 0.0 };

    if (st == VOLLY_MASCOT_SENT) {
        bool arm2_go = (eng->state_age >= 0.055);
        if (i == 0) {
            p0 = (VollyPt2){ -0.46, -0.02 };
            p1 = (VollyPt2){ -0.14,  0.30 };
            *t_br = 0.062; *t_alpha = 1.0;
        } else if (i == 1) {
            p0 = (VollyPt2){ -0.14,  0.30 };
            p1 = arm2_go ? (VollyPt2){ 0.48, -0.34 } : (VollyPt2){ -0.10, 0.26 };
            *t_br = 0.062; *t_alpha = 1.0;
        } else {
            p0 = p1 = (VollyPt2){ -0.14, 0.30 };
        }
    } else if (st == VOLLY_MASCOT_PAUSED) {
        /* Calm floating "Tiptoe Shhh" alternating breath on the two || bars */
        double hold = (0.020 + 0.012 * play_scale) * sin(eng->anim_time * 2.0);
        if (i == 0) {
            p0 = (VollyPt2){ -0.22, -0.34 - hold };
            p1 = (VollyPt2){ -0.22,  0.34 - hold };
            *t_br = 0.076; *t_alpha = 1.0;
        } else if (i == 1) {
            p0 = (VollyPt2){  0.22, -0.34 + hold };
            p1 = (VollyPt2){  0.22,  0.34 + hold };
            *t_br = 0.076; *t_alpha = 1.0;
        }
    } else if (st == VOLLY_MASCOT_CANCELLED) {
        if (i == 0) {
            p0 = (VollyPt2){ -0.35, -0.35 };
            p1 = (VollyPt2){  0.35,  0.35 };
            *t_br = 0.060; *t_alpha = 1.0;
        } else if (i == 1) {
            p0 = (VollyPt2){ -0.35,  0.35 };
            p1 = (VollyPt2){  0.35, -0.35 };
            *t_br = 0.060; *t_alpha = 1.0;
        }
    } else if (st == VOLLY_MASCOT_EDITING) {
        /* Real-time voice-reactive scribbling stylus nib + breathing baseline! */
        double active = mclamp((lvl - 0.04) * 2.4, 0.0, 1.0) * (0.45 + 0.55 * play_scale);
        double sx     = (1.0 - active) * (0.035 * sin(eng->anim_time * 3.0))
                      + active * (0.23 * sin(eng->scribble_phase * 0.52) + 0.055 * sin(eng->scribble_phase * 1.9));
        double sy     = -active * (0.055 * fabs(sin(eng->scribble_phase * 1.35)) * (0.4 + 0.6 * lvl));
        double top_sw = active * (0.065 * cos(eng->scribble_phase * 0.52));
        if (i == 0) {
            p0 = (VollyPt2){ -0.20 + sx,          0.16 + sy };
            p1 = (VollyPt2){  0.32 + sx + top_sw, -0.40 + sy };
            *t_br = 0.066; *t_alpha = 1.0;
        } else if (i == 1) {
            double bw = 0.41 + 0.05 * active * lvl;
            p0 = (VollyPt2){ -bw, 0.36 };
            p1 = (VollyPt2){  bw, 0.36 };
            *t_br = 0.056; *t_alpha = 1.0;
        }
    } else { /* VOLLY_MASCOT_ALERT */
        if (i == 0) {
            p0 = (VollyPt2){ 0.0, -0.42 };
            p1 = (VollyPt2){ 0.0,  0.08 };
            *t_br = 0.072; *t_alpha = 1.0;
        } else if (i == 1) {
            p0 = p1 = (VollyPt2){ 0.0, 0.36 };
            *t_br = 0.078; *t_alpha = 1.0;
        }
    }

    *tb0 = apply_acting_xform(p0, scale, squash, tilt, base_offset);
    *tb1 = apply_acting_xform(p1, scale, squash, tilt, base_offset);
    if (*t_alpha > 0.5) {
        make_bar_targets(*tb0, *tb1, *t_br * scale, tgt_pts);
    } else {
        for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = *tb0;
    }
}

void volly_mascot_step(
    VollyMascotEngine      *eng,
    const VollyMascotInput *in,
    double                  dt,
    VollyMascotPose        *out
) {
    if (!eng || !out) return;
    memset(out, 0, sizeof(*out));

    if (dt < 0.0005) dt = 0.0005;
    if (dt > 0.033)  dt = 0.033;

    VollyMascotInput def = { .state = VOLLY_MASCOT_IDLE, .personality = VOLLY_PERSONALITY_PLAYFUL };
    const VollyMascotInput *inp = in ? in : &def;
    double play_scale = (inp->personality == VOLLY_PERSONALITY_CALM) ? 0.32 : 1.0;
    eng->anim_time += dt;

    if (inp->wake_pulse)  volly_mascot_trigger_wake(eng);
    if (inp->blink_pulse) volly_mascot_trigger_blink(eng, false);

    /* State transition micro-gestures */
    if (eng->initialized && inp->state != eng->last_state) {
        VollyMascotState prev = eng->last_state;
        eng->state_age       = 0.0;
        eng->sent_celebrated = false;

        if (inp->state == VOLLY_MASCOT_LISTENING && prev == VOLLY_MASCOT_IDLE) {
            volly_mascot_trigger_wake(eng);
        } else if (inp->state == VOLLY_MASCOT_CANCELLED) {
            eng->shake_x_s.velocity += 2.7;
            eng->squash_s.velocity  -= 1.3 * play_scale;
        } else if (inp->state == VOLLY_MASCOT_ALERT) {
            eng->hop_y_s.velocity  -= 2.2;
            eng->squash_s.velocity += 2.1 * play_scale;
        } else if (inp->state == VOLLY_MASCOT_SENT) {
            eng->hop_y_s.velocity  -= 0.95;
            eng->squash_s.velocity -= 1.2 * play_scale; /* tiny anticipation before stroke! */
        } else {
            volly_mascot_jiggle_kick(eng, 0.45);
        }
    } else {
        eng->state_age += dt;
    }
    eng->last_state = inp->state;

    /* One-shot proud celebratory bounce & cheeky 4-deg tilt right as Sent ✓ finishes drawing! */
    if (inp->state == VOLLY_MASCOT_SENT && !eng->sent_celebrated && eng->state_age >= 0.16) {
        eng->sent_celebrated    = true;
        eng->hop_y_s.velocity  -= 1.05 * play_scale;
        eng->squash_s.velocity += 1.75 * play_scale;
        eng->tilt_s.velocity   += 1.15 * play_scale;
    }

    /* Direct zero-white-flash color-weight interpolation */
    step_palette_colors(eng, inp->state, dt, out);

    /* Wake anticipation-squish -> joyful pop-bloom envelope */
    double wake_bloom_delta = 0.0;
    double wake_twist_delta = 0.0;
    double wake_squash_tgt  = 0.0;
    if (eng->wake_active) {
        eng->wake_age += dt;
        if (eng->wake_age < 0.072) {
            double u = eng->wake_age / 0.072;
            wake_bloom_delta = -0.20 * sin(u * M_PI);
            wake_twist_delta =  0.24 * u;
            wake_squash_tgt  = -0.14 * sin(u * M_PI) * play_scale;
        } else if (eng->wake_age < 0.56) {
            double u = (eng->wake_age - 0.072) / 0.488;
            if (u < 0.08 && eng->hop_y_s.velocity > -0.5) {
                eng->hop_y_s.velocity  -= 1.65 * play_scale;
                eng->squash_s.velocity += 2.20 * play_scale;
            }
            wake_bloom_delta =  0.44 * sin((1.0 - u) * M_PI * 0.5);
            wake_twist_delta = -0.24 * (1.0 - u);
        } else {
            eng->wake_active = false;
        }
    }

    /* Acoustic envelope followers (shared by Listening & Voice Edit scribbling!) */
    double raw_lvl = mclamp(inp->voice_level,      0.0, 1.0);
    double peak    = mclamp(inp->voice_peak,       0.0, 1.0);
    double bright  = mclamp(inp->voice_brightness, 0.0, 1.0);

    double atk = 1.0 - exp(-dt * 28.0);
    double rel = 1.0 - exp(-dt * 7.5);
    eng->smooth_level  += (raw_lvl - eng->smooth_level) * ((raw_lvl > eng->smooth_level) ? atk : rel);
    eng->smooth_bright += (bright  - eng->smooth_bright) * (1.0 - exp(-dt * 12.0));
    double lvl = eng->smooth_level;

    /* 5-band spectral balance & dominant blade */
    double band_sum = 0.0, band_weighted = 0.0;
    int dom_blade = 0;
    double dom_val = -1.0;
    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        double b = mclamp(inp->band_energy[i], 0.0, 1.0);
        band_sum      += b;
        band_weighted += b * ((double)i - 2.0) * 0.5;
        if (b > dom_val) { dom_val = b; dom_blade = i; }
    }
    double spectral_tilt = (band_sum > 0.08) ? mclamp(band_weighted / band_sum, -1.0, 1.0) : 0.0;

    /* Advance acoustic clocks & cadence tracker */
    eng->last_onset_age += dt;
    eng->wave_age       += dt;
    eng->eager_age      += dt;
    if (eng->surge_cooldown > 0.0) eng->surge_cooldown -= dt;
    if (eng->last_onset_age > 0.28) {
        eng->syllable_rate *= exp(-dt * 2.2);
    }

    double onset = peak - eng->prev_peak;
    eng->prev_peak = peak * 0.70 + eng->prev_peak * 0.30;

    if (inp->state == VOLLY_MASCOT_EDITING && lvl > 0.04) {
        eng->scribble_phase += dt * (8.5 + 10.5 * lvl);
    }

    if (inp->state == VOLLY_MASCOT_LISTENING) {
        bool voice_present = (raw_lvl > 0.035 || peak > 0.085);
        if (voice_present) {
            /* Delighted Resume Perk after a thinking pause! */
            if (eng->was_waiting && eng->silence_age > 0.72) {
                eng->hop_y_s.velocity     -= 1.35 * play_scale;
                eng->squash_s.velocity    += 2.40 * play_scale;
                eng->rot_boost_s.velocity += 1.60;
                eng->blink_active  = false;
                eng->wave_origin   = dom_blade;
                eng->wave_age      = 0.0;
                eng->wave_strength = mclamp(0.50 + 0.50 * raw_lvl, 0.50, 1.0);
                eng->eager_blade   = dom_blade;
                eng->eager_age     = 0.0;
                eng->eager_amp     = 0.90;
            }
            eng->was_waiting     = false;
            eng->silence_age     = 0.0;
            eng->wait_ripple_age = 0.0;
            eng->speech_heat     = mclamp(eng->speech_heat + dt * 4.2, 0.0, 1.0);
        } else {
            eng->silence_age += dt;
            eng->speech_heat  = mclamp(eng->speech_heat - dt * 1.15, 0.0, 1.0);
            if (eng->silence_age > 0.72) {
                eng->was_waiting = true;
                eng->wait_ripple_age += dt;
            }
        }

        /* Crisp syllable-onset: travelling wave + eager hand-raise petal + joyful micro-hop + 72-deg surge twirl! */
        if (eng->initialized && onset > 0.055 && eng->last_onset_age > 0.075 && (raw_lvl > 0.04 || peak > 0.12)) {
            double inst_hz = mclamp(1.0 / fmax(eng->last_onset_age, 0.12), 0.5, 7.5);
            eng->syllable_rate  = eng->syllable_rate * 0.58 + inst_hz * 0.42;
            eng->last_onset_age = 0.0;

            int active_b = (dom_val > 0.06) ? dom_blade : ((eng->wave_origin + 1) % VOLLY_ROSE_PETALS);
            eng->wave_origin   = active_b;
            eng->wave_age      = 0.0;
            eng->wave_strength = mclamp(0.36 + onset * 2.2 + 0.35 * raw_lvl, 0.32, 1.0);

            /* Eager "hand-raise" petal pops out to greet the syllable! */
            eng->eager_blade = active_b;
            eng->eager_age   = 0.0;
            eng->eager_amp   = mclamp(0.45 + 0.55 * raw_lvl + 0.8 * onset, 0.40, 1.0);

            /* Playful upward rhythmic bob & tiny stretch on clear words */
            double beat = mclamp(onset * 2.4 + 0.35 * raw_lvl, 0.0, 1.0);
            eng->hop_y_s.velocity  -= 0.62 * beat * play_scale;
            eng->squash_s.velocity += 0.95 * beat * play_scale;

            /* Joyful exact 72-degree (2*PI/5) celebratory twirl on loud vocal emphasis! */
            if ((raw_lvl > 0.62 || peak > 0.80) && eng->surge_cooldown <= 0.0 && play_scale > 0.5) {
                eng->twirl_target   += (2.0 * M_PI / 5.0);
                eng->surge_cooldown  = 0.95;
                eng->hop_y_s.velocity  -= 1.10 * play_scale;
                eng->squash_s.velocity += 1.65 * play_scale;
            } else if (onset > 0.16 || peak > 0.72) {
                eng->rot_boost_s.velocity += 1.15 + 1.40 * peak;
            }

            for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
                double b   = mclamp(inp->band_energy[i], 0.0, 1.0);
                double imp = onset * (0.42 + 0.95 * b);
                double ang = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle + eng->twirl_s.value;
                double ux  = cos(ang), uy = sin(ang);
                double nx  =  uy,      ny = -ux;
                eng->petals[i].pts[3].x.velocity += ux * imp * 1.15;
                eng->petals[i].pts[3].y.velocity += uy * imp * 1.15;
                eng->petals[i].pts[2].x.velocity += (ux * 0.72 + nx * 0.28) * imp;
                eng->petals[i].pts[2].y.velocity += (uy * 0.72 + ny * 0.28) * imp;
                eng->petals[i].pts[4].x.velocity += (ux * 0.72 - nx * 0.28) * imp;
                eng->petals[i].pts[4].y.velocity += (uy * 0.72 - ny * 0.28) * imp;
            }
        }
    } else {
        eng->silence_age     = 0.0;
        eng->wait_ripple_age = 0.0;
        eng->was_waiting     = false;
        eng->speech_heat     = mclamp(eng->speech_heat - dt * 2.5, 0.0, 1.0);
    }

    double cadence_hz = 2.4 + mclamp(eng->syllable_rate, 0.0, 6.5) * 0.95;
    eng->cadence_phase += dt * (2.0 * M_PI * cadence_hz * (0.25 + 0.75 * eng->speech_heat));

    /* Autonomous Aperture Blink in Idle or Thinking-Pause Waiting */
    bool can_blink = (inp->state == VOLLY_MASCOT_IDLE && !eng->wake_active) ||
                     (inp->state == VOLLY_MASCOT_LISTENING && eng->silence_age > 1.8 && !eng->wake_active);
    double blink_close = step_blink_envelope(eng, can_blink, play_scale, dt);

    /* Autonomous Idle & Playful Listening Character Acting */
    VollyPt2 tgt_lean   = { 0.0, 0.0 };
    double   tgt_tilt   = 0.0;
    double   tgt_squash = wake_squash_tgt - 0.13 * blink_close * play_scale;
    double   acting_sc  = 1.0;
    double   ear_perk   = 0.0;
    double   idle_stretch = 0.0;
    double   breeze_pos   = -10.0;
    double   rapid_mix    = 0.0;
    double   whisper_mix  = 0.0;
    VollyMascotMood mood  = VOLLY_MOOD_REST;

    if (inp->state == VOLLY_MASCOT_IDLE) {
        if (eng->wake_active) {
            mood = VOLLY_MOOD_WAKE_PERK;
            ear_perk = 0.75 * play_scale;
        } else if (blink_close > 0.08) {
            mood = VOLLY_MOOD_BLINK;
        } else if (eng->idle_act > 0) {
            eng->idle_act_age += dt;
            double u = mclamp(eng->idle_act_age / eng->idle_act_dur, 0.0, 1.0);
            if (eng->idle_act == 1) {
                double env = sin(u * M_PI);
                tgt_lean.x = eng->glance_dx * env;
                tgt_lean.y = eng->glance_dy * env;
                tgt_tilt   = (eng->glance_dx * 1.15) * env * play_scale;
                ear_perk   = 0.55 * env * play_scale;
                mood = VOLLY_MOOD_GLANCE;
            } else if (eng->idle_act == 2) {
                idle_stretch = 0.42 * pow(sin(u * M_PI), 1.3);
                tgt_squash  += 0.08 * sin(u * M_PI) * play_scale;
                mood = VOLLY_MOOD_STRETCH;
            } else {
                breeze_pos = u * 6.5 - 0.75;
                mood = VOLLY_MOOD_BREEZE;
            }
            if (u >= 1.0) eng->idle_act = 0;
        } else {
            eng->idle_timer -= dt;
            if (eng->idle_timer <= 0.0) start_next_idle_behavior(eng, 0);
            mood = VOLLY_MOOD_REST;
        }
    } else if (inp->state == VOLLY_MASCOT_LISTENING) {
        if (eng->wake_active) {
            mood     = VOLLY_MOOD_WAKE_PERK;
            ear_perk = 0.85 * play_scale;
        } else if (eng->silence_age > 0.72) {
            /* 3-Stage Cute Thinking-Pause Story:
             *  - 0.72..2.6s : curious tilted head + asymmetric upper-blade ear-perk
             *  - 2.6..5.0s  : soft aperture blink + gentle humming clockwise petal ripple
             *  - > 5.0s     : playful peek-left ... pause ... peek-right look-around! */
            if (eng->silence_age > 5.0) {
                double pt = eng->silence_age - 5.0;
                double look = sin(pt * 1.15);
                double shaped = (look >= 0.0 ? 1.0 : -1.0) * pow(fabs(look), 0.75);
                tgt_lean.x = 0.105 * shaped * play_scale;
                tgt_lean.y = -0.025 * fabs(shaped);
                tgt_tilt   = 0.15 * shaped * play_scale;
                ear_perk   = 0.70 * play_scale;
                mood       = (blink_close > 0.12) ? VOLLY_MOOD_BLINK : VOLLY_MOOD_PEEKING;
            } else {
                double sw  = sin(eng->anim_time * 1.45);
                tgt_lean.x = 0.045 * sw;
                tgt_lean.y = -0.022 * cos(eng->anim_time * 1.45);
                tgt_tilt   = (0.12 + 0.04 * sw) * play_scale; /* sweet curious head-tilt! */
                ear_perk   = 0.65 * play_scale;
                mood       = (blink_close > 0.12) ? VOLLY_MOOD_BLINK : VOLLY_MOOD_WAITING;
            }
            if (eng->silence_age > 2.4) {
                double cyc = fmod(eng->wait_ripple_age, 2.35);
                if (cyc < 1.15) breeze_pos = (cyc / 1.15) * 6.0 - 0.5;
            }
        } else if (lvl > 0.62 || peak > 0.80) {
            /* Joyful Emphatic Bloom + 72-deg celebratory twirl! */
            tgt_lean.x = spectral_tilt * 0.045;
            tgt_lean.y = -0.038 * lvl;
            tgt_tilt   = spectral_tilt * 0.09 * play_scale;
            tgt_squash += 0.055 * lvl * play_scale;
            mood = VOLLY_MOOD_SURGE;
        } else if (eng->syllable_rate > 3.5 && lvl > 0.18) {
            /* Playful Flow: lively alternating bounce + musical sway */
            rapid_mix  = mclamp((eng->syllable_rate - 3.0) / 2.2, 0.0, 1.0);
            tgt_lean.x = spectral_tilt * 0.050 + 0.026 * sin(eng->cadence_phase * 0.5) * play_scale;
            tgt_lean.y = 0.022 * sin(eng->cadence_phase) * play_scale;
            tgt_tilt   = 0.11 * sin(eng->cadence_phase * 0.5) * play_scale;
            mood = VOLLY_MOOD_RAPID;
        } else if (lvl > 0.18) {
            /* Conversational Flow: musical sway + attentive micro-nod */
            tgt_lean.x = spectral_tilt * 0.046;
            tgt_lean.y = 0.018 * sin(eng->cadence_phase * 0.65) * play_scale - 0.012 * lvl;
            tgt_tilt   = (spectral_tilt * 0.08 + 0.05 * sin(eng->cadence_phase * 0.5)) * play_scale;
            mood = VOLLY_MOOD_SPEAKING;
        } else {
            /* Bashful Whisper Curl: leans gently down/closer, tucks slightly smaller, perks ears to hear! */
            whisper_mix = 1.0;
            acting_sc   = 1.0 - 0.07 * play_scale;
            ear_perk    = 0.60 * play_scale;
            tgt_lean.x  = spectral_tilt * 0.025 + 0.020 * play_scale;
            tgt_lean.y  = 0.032 * play_scale;
            tgt_tilt    = 0.11 * play_scale;
            mood = VOLLY_MOOD_WHISPER;
        }
    } else if (inp->state == VOLLY_MASCOT_POLISHING) {
        mood = VOLLY_MOOD_ORBIT;
    } else if (inp->state == VOLLY_MASCOT_EDITING) {
        mood = (lvl > 0.05) ? VOLLY_MOOD_SCRIBBLE : VOLLY_MOOD_EDIT;
    } else if (inp->state == VOLLY_MASCOT_PAUSED) {
        mood = VOLLY_MOOD_PAUSED;
    } else if (inp->state == VOLLY_MASCOT_SENT) {
        /* Subtle 4-deg cheeky celebratory tilt once stroke finishes */
        if (eng->sent_celebrated) tgt_tilt = 0.065 * play_scale;
        mood = VOLLY_MOOD_SENT;
    } else if (inp->state == VOLLY_MASCOT_CANCELLED) {
        /* Brief shy tuck on Cancel */
        if (eng->state_age < 0.22) acting_sc = 1.0 - 0.09 * sin((eng->state_age / 0.22) * M_PI) * play_scale;
        mood = VOLLY_MOOD_CANCELLED;
    } else if (inp->state == VOLLY_MASCOT_ALERT) {
        mood = VOLLY_MOOD_ALERT;
    }

    VollyPt2 cur_lean  = sp2_step(&eng->lean_s, tgt_lean, dt);
    double   shake_x   = volly_spring_step(&eng->shake_x_s,   0.0, dt);
    double   hop_y     = volly_spring_step(&eng->hop_y_s,     0.0, dt);
    double   squash    = mclamp(volly_spring_step(&eng->squash_s, tgt_squash, dt), -0.22, 0.22);
    double   tilt      = mclamp(volly_spring_step(&eng->tilt_s,   tgt_tilt,   dt), -0.26, 0.26);
    double   twirl     = volly_spring_step(&eng->twirl_s, eng->twirl_target, dt);
    double   rot_boost = mclamp(volly_spring_step(&eng->rot_boost_s, 0.0, dt), -0.5, 3.2);

    /* State bloom target */
    double t_bloom = 0.0;
    if (inp->state == VOLLY_MASCOT_IDLE) {
        t_bloom = 0.20 + 0.035 * sin(eng->anim_time * 1.35) + idle_stretch + wake_bloom_delta;
    } else if (inp->state == VOLLY_MASCOT_LISTENING) {
        if (mood == VOLLY_MOOD_WAITING || mood == VOLLY_MOOD_PEEKING) {
            t_bloom = 0.34 + 0.045 * sin(eng->anim_time * 2.15);
        } else if (mood == VOLLY_MOOD_WHISPER) {
            t_bloom = 0.34 + 0.28 * lvl;
        } else if (mood == VOLLY_MOOD_SURGE) {
            t_bloom = 0.62 + 0.52 * lvl;
        } else {
            t_bloom = 0.48 + 0.56 * lvl + 0.06 * rapid_mix;
        }
        t_bloom += wake_bloom_delta;
    } else if (inp->state == VOLLY_MASCOT_POLISHING) {
        /* Catch-and-release "Thinking Twirl" breath */
        t_bloom = 0.33 + 0.10 * sin(eng->anim_time * 3.4);
    }

    double bloom  = mclamp(volly_spring_step(&eng->bloom_s,  t_bloom, dt), 0.0, 1.24);
    double polish = mclamp(volly_spring_step(&eng->polish_s, inp->state == VOLLY_MASCOT_POLISHING ? 1.0 : 0.0, dt), 0.0, 1.0);
    double edit_m = mclamp(volly_spring_step(&eng->edit_s,   inp->state == VOLLY_MASCOT_EDITING   ? 1.0 : 0.0, dt), 0.0, 1.0);
    double paused = mclamp(volly_spring_step(&eng->pause_s,  inp->state == VOLLY_MASCOT_PAUSED    ? 1.0 : 0.0, dt), 0.0, 1.0);
    double sent   = mclamp(volly_spring_step(&eng->sent_s,   inp->state == VOLLY_MASCOT_SENT      ? 1.0 : 0.0, dt), 0.0, 1.0);
    double cancel = mclamp(volly_spring_step(&eng->cancel_s, inp->state == VOLLY_MASCOT_CANCELLED ? 1.0 : 0.0, dt), 0.0, 1.0);
    double alert  = mclamp(volly_spring_step(&eng->alert_s,  inp->state == VOLLY_MASCOT_ALERT     ? 1.0 : 0.0, dt), 0.0, 1.0);

    bool is_glyph = (inp->state == VOLLY_MASCOT_EDITING ||
                     inp->state == VOLLY_MASCOT_PAUSED  ||
                     inp->state == VOLLY_MASCOT_SENT    ||
                     inp->state == VOLLY_MASCOT_CANCELLED ||
                     inp->state == VOLLY_MASCOT_ALERT);

    /* Catch-and-release playful Polishing spin + voice-driven Listening glide */
    double polish_cadence = 0.85 + 1.55 * pow(0.5 + 0.5 * sin(eng->anim_time * 3.4), 1.6);
    double listen_spin    = (inp->state == VOLLY_MASCOT_LISTENING)
        ? (0.07 + 0.38 * lvl + 0.36 * rapid_mix + 0.55 * fmax(0.0, rot_boost))
        : 0.0;
    double rot_vel = is_glyph ? 0.0
        : (0.03 + 0.14 * idle_stretch + listen_spin + polish_cadence * polish + (eng->wake_active ? 1.15 : 0.0));
    eng->rot_angle   += dt * rot_vel;
    eng->pulse_phase += dt * (2.2 + 3.0 * polish + 2.0 * whisper_mix);

    out->state        = inp->state;
    out->mood         = mood;
    out->anim_time    = eng->anim_time;
    out->bloom_open   = bloom;
    out->polish_morph = polish;
    out->edit_morph   = edit_m;
    out->pause_morph  = paused;
    out->sent_morph   = sent;
    out->cancel_morph = cancel;
    out->alert_morph  = alert;

    VollyPt2 base_offset = {
        .x = cur_lean.x + shake_x,
        .y = cur_lean.y + hop_y + 0.03 * (1.0 - polish) * (!is_glyph ? 1.0 : 0.0),
    };

    /* Eager "hand-raise" petal envelope (fast eager pop, soft affectionate settle) */
    double eager_env = 0.0;
    if (inp->state == VOLLY_MASCOT_LISTENING && eng->eager_age < 0.38 && eng->eager_amp > 0.01) {
        double u = eng->eager_age / 0.38;
        eager_env = eng->eager_amp * pow(sin(u * M_PI), 0.65) * (1.0 - 0.30 * u) * play_scale;
    }

    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        VollyPt2 tgt_pts[VOLLY_PETAL_PTS];
        VollyPt2 tb0 = base_offset;
        VollyPt2 tb1 = base_offset;
        double   t_br    = 0.062;
        double   t_alpha = 1.0;
        double   t_glyph = 0.0;
        double   t_emph  = 0.0;

        if (is_glyph) {
            build_glyph_blade(
                eng, inp->state, i, lvl, play_scale,
                acting_sc, squash * 0.65, tilt, base_offset,
                tgt_pts, &tb0, &tb1, &t_br, &t_alpha, &t_glyph
            );
        } else {
            bool   is_listen = (inp->state == VOLLY_MASCOT_LISTENING);
            double band = is_listen ? mclamp(inp->band_energy[i], 0.0, 1.0) : 0.0;
            double ang  = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle + twirl;

            /* 1. Travelling clockwise syllable-onset wave (~38 ms hop per blade) */
            double syl_wave = 0.0;
            if (is_listen && eng->wave_age < 0.44 && eng->wave_strength > 0.01) {
                int hop = (i - eng->wave_origin + VOLLY_ROSE_PETALS) % VOLLY_ROSE_PETALS;
                double t_blade = eng->wave_age - (double)hop * 0.038;
                if (t_blade > 0.0 && t_blade < 0.22) {
                    syl_wave = eng->wave_strength * sin((t_blade / 0.22) * M_PI) * (1.0 - 0.14 * (double)hop);
                }
            }

            /* 2. Eager "hand-raise" petal + affectionate lean from its two neighbors! */
            double eager_reach = 0.0;
            double eager_lean  = 0.0;
            if (eager_env > 0.01) {
                int rel_i = (i - eng->eager_blade + VOLLY_ROSE_PETALS) % VOLLY_ROSE_PETALS;
                if (rel_i == 0)      eager_reach =  0.145 * eager_env;
                else if (rel_i == 1) eager_lean  = -0.055 * eager_env;
                else if (rel_i == 4) eager_lean  =  0.055 * eager_env;
            }

            /* 3. Playful Flow alternating even/odd harmonic counter-bounce */
            double cadence_bob = 0.0;
            if (is_listen && rapid_mix > 0.01) {
                double parity = (i % 2 == 0) ? 1.0 : -1.0;
                cadence_bob = rapid_mix * parity * 0.062 * sin(eng->cadence_phase) * (0.5 + 0.5 * play_scale);
            }

            /* 4. Bashful Whisper gentle sequential flutter */
            double whisper_wave = 0.0;
            if (is_listen && whisper_mix > 0.01) {
                double ph = fmod((double)i - eng->pulse_phase * 0.65, 5.0);
                if (ph < 0.0) ph += 5.0;
                if (ph > 2.5) ph = 5.0 - ph;
                whisper_wave = whisper_mix * (0.28 + 0.72 * lvl) * mclamp(1.0 - ph * 0.72, 0.0, 1.0);
            }

            /* 5. Asymmetric upper-blade "Ear-Perk" (top blades perk gently taller when curious/listening!) */
            double ear_lift = 0.0;
            if (ear_perk > 0.01) {
                double up_align = fmax(0.0, -sin(ang)); /* +1 straight up, 0 horizontal/down */
                ear_lift = 0.085 * ear_perk * up_align;
            }

            /* 6. Directional lean opening + Breeze Ripple */
            double glance_boost = 0.0;
            if (hypot(cur_lean.x, cur_lean.y) > 0.005) {
                glance_boost = (cos(ang) * cur_lean.x + sin(ang) * cur_lean.y) * 0.72;
            }
            double breeze_lift = 0.0;
            if (breeze_pos > -5.0) {
                double d = fabs((double)i - breeze_pos);
                if (d < 1.25) breeze_lift = cos(d * (M_PI * 0.5 / 1.25));
            }

            double ang_flex = (is_listen
                ? (0.050 * (band - 0.30) + 0.055 * syl_wave + eager_lean - 0.030 * cadence_bob)
                : (0.035 * breeze_lift));
            double blade_ang = ang + mclamp(ang_flex, -0.105, 0.105);

            double bright_bias = is_listen ? (eng->smooth_bright - 0.42) : 0.0;
            double iris_r  = 0.17 + 0.145 * bloom + 0.055 * band + 0.032 * syl_wave + 0.030 * breeze_lift
                           - 0.032 * whisper_mix;
            double outer_r = 0.66 + 0.245 * bloom + 0.140 * band + 0.085 * syl_wave + eager_reach
                           + cadence_bob + 0.045 * whisper_wave + ear_lift + 0.075 * breeze_lift + glance_boost;
            double twist   = 0.58 - 0.23 * bloom + 0.26 * polish + wake_twist_delta
                           + 0.16 * bright_bias - 0.12 * syl_wave - 0.10 * breeze_lift
                           + 0.08 * (band - 0.35);
            double fullness = is_listen
                ? (0.042 * (band - 0.25) + 0.042 * syl_wave + 0.030 * eager_reach / 0.145 - 0.036 * bright_bias - 0.025 * whisper_mix)
                : (0.025 * breeze_lift);

            /* Aperture Blink: all 5 blades smoothly tuck shut into a cozy bud and pop back open! */
            if (blink_close > 0.005) {
                iris_r  *= (1.0 - 0.78 * blink_close);
                outer_r *= (1.0 - 0.22 * blink_close);
                twist   +=  0.34 * blink_close;
            }

            make_aperture_blade_targets(
                blade_ang, iris_r, outer_r, twist, fullness,
                acting_sc, squash, tilt, base_offset, tgt_pts
            );
            tb0 = tgt_pts[0];
            tb1 = tgt_pts[3];

            double phase_d = fmod((double)i - eng->pulse_phase, 5.0);
            if (phase_d < 0.0) phase_d += 5.0;
            if (phase_d > 2.5) phase_d = 5.0 - phase_d;
            double p_wave = polish * mclamp(1.0 - phase_d * 0.68, 0.0, 1.0);
            t_emph = mclamp(
                p_wave + 0.55 * band + 0.68 * syl_wave + 0.65 * (eager_reach / 0.145)
                + 0.55 * whisper_wave + 0.70 * breeze_lift + (eng->wake_active ? 0.55 : 0.0),
                0.0, 1.0
            );
        }

        VollyPetalSoftBody *pr = &eng->petals[i];
        if (!eng->initialized) {
            for (int k = 0; k < VOLLY_PETAL_PTS; k++) sp2_snap(&pr->pts[k], tgt_pts[k]);
            sp2_snap(&pr->bar_p0, tb0);
            sp2_snap(&pr->bar_p1, tb1);
            volly_spring_reset(&pr->bar_radius, t_br);
            volly_spring_reset(&pr->alpha,      t_alpha);
            volly_spring_reset(&pr->glyph_mode, t_glyph);
            volly_spring_reset(&pr->emphasis,   t_emph);
        }

        for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
            out->petals[i].pts[k] = sp2_step(&pr->pts[k], tgt_pts[k], dt);
        }
        out->petals[i].bar_p0     = sp2_step(&pr->bar_p0, tb0, dt);
        out->petals[i].bar_p1     = sp2_step(&pr->bar_p1, tb1, dt);
        out->petals[i].bar_radius = mclamp(volly_spring_step(&pr->bar_radius, t_br,    dt), 0.02, 0.14);
        out->petals[i].alpha      = mclamp(volly_spring_step(&pr->alpha,      t_alpha, dt), 0.0,  1.0);
        out->petals[i].glyph_mode = mclamp(volly_spring_step(&pr->glyph_mode, t_glyph, dt), 0.0,  1.0);
        out->petals[i].emphasis   = mclamp(volly_spring_step(&pr->emphasis,   t_emph,  dt), 0.0,  1.0);
    }

    eng->initialized = true;
}
