/* Pure C17 Soulful Architectural Wild-Rose Aperture implementation.
 *
 * Applies classic animation craft (anticipation, follow-through, staging, autonomous attention,
 * sequential stroke drawing, and Apple-calibrated tactile springs zeta ~ 0.58..0.78) to a
 * 100% solid monolithic 5-blade Wild-Rose Aperture.
 */
#include "volly_mascot.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

static VollyPt2 pt_add(VollyPt2 a, VollyPt2 b) {
    return (VollyPt2){ .x = a.x + b.x, .y = a.y + b.y };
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

const char *volly_mascot_mood_name(VollyMascotMood mood) {
    switch (mood) {
        case VOLLY_MOOD_REST:      return "Calm Breath";
        case VOLLY_MOOD_GLANCE:    return "Curious Glance";
        case VOLLY_MOOD_STRETCH:   return "Blossom Stretch";
        case VOLLY_MOOD_BREEZE:    return "Breeze Ripple";
        case VOLLY_MOOD_WAKE_PERK: return "Hey Volly!";
        case VOLLY_MOOD_WHISPER:   return "Whisper Focus";
        case VOLLY_MOOD_SPEAKING:  return "Conversational";
        case VOLLY_MOOD_SURGE:     return "Emphatic Bloom";
        case VOLLY_MOOD_WAITING:   return "Waiting";
        case VOLLY_MOOD_ORBIT:     return "Thinking Orbit";
        case VOLLY_MOOD_EDIT:      return "Voice Edit";
        case VOLLY_MOOD_PAUSED:    return "Held";
        case VOLLY_MOOD_SENT:      return "Delivered";
        case VOLLY_MOOD_CANCELLED: return "Dismissed";
        case VOLLY_MOOD_ALERT:     return "Attention";
    }
    return "Ready";
}

/* Precision-engineered solid Wild-Rose Aperture Blade (72° sector, uniform negative-space channel). */
static void make_aperture_blade_targets(
    double ang, double iris_r, double outer_r, double spiral_twist, VollyPt2 opt_offset,
    VollyPt2 out_pts[VOLLY_PETAL_PTS]
) {
    double r_in  = iris_r;
    double r_mid = iris_r + (outer_r - iris_r) * 0.46;
    double r_hi  = iris_r + (outer_r - iris_r) * 0.86;
    double r_out = outer_r;

    double a0 = -0.34;
    double a1 =  0.22 + spiral_twist * 0.14;
    double a2 =  0.46 + spiral_twist * 0.40;
    double a3 =  0.10 + spiral_twist * 0.46;
    double a4 = -0.34 + spiral_twist * 0.36;
    double a5 = -0.44 + spiral_twist * 0.12;

    double radii[VOLLY_PETAL_PTS]  = { r_in * 1.06, r_in * 1.04, r_hi, r_out, r_hi * 0.96, r_mid };
    double angles[VOLLY_PETAL_PTS] = { a0, a1, a2, a3, a4, a5 };

    for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
        double a = ang + angles[k];
        VollyPt2 p = { cos(a) * radii[k], sin(a) * radii[k] };
        out_pts[k] = pt_add(p, opt_offset);
    }
}

/* Map the 6-point loop onto a crisp rounded capsule bar p0 -> p1 (or circular dot when p0 == p1!). */
static void make_bar_targets(VollyPt2 p0, VollyPt2 p1, double hw, VollyPt2 out_pts[VOLLY_PETAL_PTS]) {
    double dx  = p1.x - p0.x;
    double dy  = p1.y - p0.y;
    double len = hypot(dx, dy);
    if (len < 1e-4) {
        /* Degenerate bar -> perfect circular dot centered at p0 with radius hw! */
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
        if      (r < 0.40) act = 1; /* Curious Glance */
        else if (r < 0.72) act = 3; /* Breeze Ripple */
        else               act = 2; /* Blossom Stretch */
    }
    eng->idle_act     = act;
    eng->idle_act_age = 0.0;
    if (act == 1) {
        double a = next_rand01(&eng->rng) * 2.0 * M_PI;
        eng->glance_dx    = cos(a) * 0.11;
        eng->glance_dy    = sin(a) * 0.08;
        eng->idle_act_dur = 2.0 + next_rand01(&eng->rng) * 1.1;
    } else if (act == 2) {
        eng->idle_act_dur = 2.4;
    } else {
        eng->idle_act_dur = 1.65;
    }
    eng->idle_timer = 3.2 + next_rand01(&eng->rng) * 2.8;
}

void volly_mascot_init(VollyMascotEngine *eng, uint32_t seed) {
    if (!eng) return;
    memset(eng, 0, sizeof(*eng));
    eng->rng        = seed ? seed : 0x6D2B79F5u;
    eng->idle_timer = 2.4; /* first subtle living idle gesture arrives gently after 2.4 s */

    volly_spring_init(&eng->bloom_s,  0.22, 175.0, 19.5);
    volly_spring_init(&eng->polish_s, 0.00, 160.0, 19.0);
    volly_spring_init(&eng->edit_s,   0.00, 210.0, 21.0);
    volly_spring_init(&eng->pause_s,  0.00, 210.0, 22.0);
    volly_spring_init(&eng->sent_s,   0.00, 220.0, 21.0);
    volly_spring_init(&eng->cancel_s, 0.00, 220.0, 22.0);
    volly_spring_init(&eng->alert_s,  0.00, 220.0, 21.0);

    sp2_init(&eng->lean_s, (VollyPt2){0.0, 0.0}, 110.0, 15.5);
    volly_spring_init(&eng->shake_x_s, 0.0, 460.0, 19.0); /* crisp damped head-shake on Cancel */
    volly_spring_init(&eng->hop_y_s,   0.0, 320.0, 18.0); /* crisp vertical alert / wake poise */

    /* Apple-calibrated tactile per-vertex springs (zeta ~ 0.58..0.78: supple, intentional, zero Jell-O!) */
    static const double kStiff[VOLLY_PETAL_PTS] = { 260.0, 235.0, 178.0, 192.0, 174.0, 220.0 };
    static const double kDamp[VOLLY_PETAL_PTS]  = {  24.5,  21.5,  15.6,  16.2,  15.4,  20.2 };

    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        double stg = 1.0 + 0.055 * (double)i;
        VollyPetalSoftBody *pr = &eng->petals[i];
        for (int k = 0; k < VOLLY_PETAL_PTS; k++) {
            sp2_init(&pr->pts[k], (VollyPt2){0.0, 0.0}, kStiff[k] * stg, kDamp[k] * (0.97 + 0.015 * (double)i));
        }
        sp2_init(&pr->bar_p0, (VollyPt2){0.0, 0.0}, 225.0 * stg, 20.5);
        sp2_init(&pr->bar_p1, (VollyPt2){0.0, 0.0}, 198.0 * stg, 18.2);
        volly_spring_init(&pr->bar_radius, 0.062, 210.0, 21.0);
        volly_spring_init(&pr->alpha,      1.0,   185.0 * stg, 21.0);
        volly_spring_init(&pr->glyph_mode, 0.0,   200.0,       21.0);
        volly_spring_init(&pr->emphasis,   0.0,   210.0,       20.0);
    }
}

void volly_mascot_jiggle_kick(VollyMascotEngine *eng, double strength) {
    if (!eng) return;
    double s = strength * 0.60;
    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        double ang = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle;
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
    if (eng->last_state == VOLLY_MASCOT_IDLE && !eng->wake_active) {
        /* In Idle lab testing, Space triggers the Wake anticipation-and-bloom perk-up! */
        eng->wake_active = true;
        eng->wake_age    = 0.0;
        eng->idle_act    = 0;
        eng->hop_y_s.velocity -= 0.95;
    } else {
        eng->wake_active = true;
        eng->wake_age    = 0.0;
        eng->hop_y_s.velocity -= 0.85;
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

    VollyMascotInput def = { .state = VOLLY_MASCOT_IDLE };
    const VollyMascotInput *inp = in ? in : &def;
    eng->anim_time += dt;

    if (inp->wake_pulse) {
        volly_mascot_trigger_wake(eng);
    }

    /* Detect state transitions for tailored Disney-principle micro-gestures! */
    if (eng->initialized && inp->state != eng->last_state) {
        VollyMascotState prev = eng->last_state;
        eng->state_age = 0.0;

        if (inp->state == VOLLY_MASCOT_LISTENING && prev == VOLLY_MASCOT_IDLE) {
            /* Entering Listening from Idle -> automatic Wake anticipation + crisp alert unfurl! */
            eng->wake_active = true;
            eng->wake_age    = 0.0;
        } else if (inp->state == VOLLY_MASCOT_CANCELLED) {
            /* Subtle tactile "no" head-shake recoil */
            eng->shake_x_s.velocity += 2.6;
        } else if (inp->state == VOLLY_MASCOT_ALERT) {
            /* Crisp vertical alert bounce */
            eng->hop_y_s.velocity -= 2.1;
        } else if (inp->state == VOLLY_MASCOT_SENT) {
            /* Small upward lift as the checkmark sweeps home */
            eng->hop_y_s.velocity -= 1.05;
        } else {
            volly_mascot_jiggle_kick(eng, 0.45);
        }
    } else {
        eng->state_age += dt;
    }
    eng->last_state = inp->state;

    /* Advance Wake anticipation-and-bloom envelope (0..0.07s inhale tuck -> 0.07..0.55s proud unfurl!) */
    double wake_bloom_delta = 0.0;
    double wake_twist_delta = 0.0;
    if (eng->wake_active) {
        eng->wake_age += dt;
        if (eng->wake_age < 0.075) {
            /* Brief anticipation inhale before springing open! */
            double u = eng->wake_age / 0.075;
            wake_bloom_delta = -0.18 * sin(u * M_PI);
            wake_twist_delta =  0.22 * u;
        } else if (eng->wake_age < 0.58) {
            double u = (eng->wake_age - 0.075) / 0.505;
            wake_bloom_delta =  0.42 * sin((1.0 - u) * M_PI * 0.5);
            wake_twist_delta = -0.24 * (1.0 - u);
        } else {
            eng->wake_active = false;
        }
    }

    double lvl  = mclamp(inp->voice_level, 0.0, 1.0);
    double peak = mclamp(inp->voice_peak,  0.0, 1.0);

    /* Track speech momentum & pause-wait during Listening */
    if (inp->state == VOLLY_MASCOT_LISTENING) {
        if (lvl > 0.07 || peak > 0.14) {
            eng->silence_age = 0.0;
            eng->speech_heat = mclamp(eng->speech_heat + dt * 3.8, 0.0, 1.0);
        } else {
            eng->silence_age += dt;
            eng->speech_heat = mclamp(eng->speech_heat - dt * 1.1, 0.0, 1.0);
        }
    } else {
        eng->silence_age = 0.0;
        eng->speech_heat = mclamp(eng->speech_heat - dt * 2.5, 0.0, 1.0);
    }

    /* Subtle tactile onset impulse into blade outer crowns on clear syllables */
    double onset = peak - eng->prev_peak;
    eng->prev_peak = peak * 0.72 + eng->prev_peak * 0.28;
    if (eng->initialized && inp->state == VOLLY_MASCOT_LISTENING && onset > 0.10) {
        for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
            double b   = mclamp(inp->band_energy[i], 0.0, 1.0);
            double imp = onset * (0.45 + 0.85 * b);
            double ang = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle;
            double ux = cos(ang), uy = sin(ang);
            eng->petals[i].pts[3].x.velocity += ux * imp * 1.10;
            eng->petals[i].pts[3].y.velocity += uy * imp * 1.10;
            eng->petals[i].pts[2].x.velocity += ux * imp * 0.70;
            eng->petals[i].pts[2].y.velocity += uy * imp * 0.70;
            eng->petals[i].pts[4].x.velocity += ux * imp * 0.70;
            eng->petals[i].pts[4].y.velocity += uy * imp * 0.70;
        }
    }

    /* Autonomous Idle Choreography Scheduler */
    VollyPt2 tgt_lean = { 0.0, 0.0 };
    double idle_stretch = 0.0;
    double breeze_pos   = -10.0;
    VollyMascotMood mood = VOLLY_MOOD_REST;

    if (inp->state == VOLLY_MASCOT_IDLE) {
        if (eng->wake_active) {
            mood = VOLLY_MOOD_WAKE_PERK;
        } else if (eng->idle_act > 0) {
            eng->idle_act_age += dt;
            double u = mclamp(eng->idle_act_age / eng->idle_act_dur, 0.0, 1.0);
            if (eng->idle_act == 1) {
                /* Curious Glance: smoothly lean toward a point, hold briefly, return gracefully */
                double env = sin(u * M_PI);
                tgt_lean.x = eng->glance_dx * env;
                tgt_lean.y = eng->glance_dy * env;
                mood = VOLLY_MOOD_GLANCE;
            } else if (eng->idle_act == 2) {
                /* Blossom Stretch: slow proud unfurl, brief poise, calm settle */
                idle_stretch = 0.42 * pow(sin(u * M_PI), 1.3);
                mood = VOLLY_MOOD_STRETCH;
            } else {
                /* Breeze Ripple: sequential 5-blade gentle wave */
                breeze_pos = u * 6.5 - 0.75;
                mood = VOLLY_MOOD_BREEZE;
            }
            if (u >= 1.0) {
                eng->idle_act = 0;
            }
        } else {
            eng->idle_timer -= dt;
            if (eng->idle_timer <= 0.0) {
                start_next_idle_behavior(eng, 0);
            }
            mood = VOLLY_MOOD_REST;
        }
    } else if (inp->state == VOLLY_MASCOT_LISTENING) {
        if (eng->wake_active) {
            mood = VOLLY_MOOD_WAKE_PERK;
        } else if (eng->silence_age > 0.85) {
            /* Expectant Pause-Wait: subtle gentle attentive tilt while waiting for user's next phrase */
            tgt_lean.x = 0.045 * sin(eng->anim_time * 1.35);
            tgt_lean.y = -0.025 * cos(eng->anim_time * 1.35);
            mood = VOLLY_MOOD_WAITING;
        } else if (lvl > 0.68 || peak > 0.82) {
            mood = VOLLY_MOOD_SURGE;
        } else if (lvl > 0.16) {
            mood = VOLLY_MOOD_SPEAKING;
        } else {
            mood = VOLLY_MOOD_WHISPER;
        }
    } else if (inp->state == VOLLY_MASCOT_POLISHING) {
        mood = VOLLY_MOOD_ORBIT;
    } else if (inp->state == VOLLY_MASCOT_EDITING) {
        mood = VOLLY_MOOD_EDIT;
    } else if (inp->state == VOLLY_MASCOT_PAUSED) {
        mood = VOLLY_MOOD_PAUSED;
    } else if (inp->state == VOLLY_MASCOT_SENT) {
        mood = VOLLY_MOOD_SENT;
    } else if (inp->state == VOLLY_MASCOT_CANCELLED) {
        mood = VOLLY_MOOD_CANCELLED;
    } else if (inp->state == VOLLY_MASCOT_ALERT) {
        mood = VOLLY_MOOD_ALERT;
    }

    VollyPt2 cur_lean = sp2_step(&eng->lean_s, tgt_lean, dt);
    double   shake_x  = volly_spring_step(&eng->shake_x_s, 0.0, dt);
    double   hop_y    = volly_spring_step(&eng->hop_y_s,   0.0, dt);

    /* State bloom target */
    double t_bloom = 0.0;
    if (inp->state == VOLLY_MASCOT_IDLE) {
        t_bloom = 0.20 + 0.035 * sin(eng->anim_time * 1.35) + idle_stretch + wake_bloom_delta;
    } else if (inp->state == VOLLY_MASCOT_LISTENING) {
        if (mood == VOLLY_MOOD_WAITING) {
            t_bloom = 0.36 + 0.04 * sin(eng->anim_time * 2.1);
        } else if (mood == VOLLY_MOOD_WHISPER) {
            t_bloom = 0.42 + 0.28 * lvl;
        } else {
            t_bloom = 0.50 + 0.52 * lvl;
        }
        t_bloom += wake_bloom_delta;
    } else if (inp->state == VOLLY_MASCOT_POLISHING) {
        /* Rhythmic breathing chronograph pulse (gently inhales & exhales while orbiting!) */
        t_bloom = 0.34 + 0.08 * sin(eng->anim_time * 3.8);
    }

    double bloom  = mclamp(volly_spring_step(&eng->bloom_s,  t_bloom, dt), 0.0, 1.20);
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

    /* Variable rhythmic angular velocity (subtle acceleration-glide wave in Polishing!) */
    double polish_cadence = 1.65 + 0.65 * sin(eng->anim_time * 3.8);
    double rot_vel = is_glyph ? 0.0
        : (0.03 + 0.14 * idle_stretch + 0.36 * lvl + polish_cadence * polish + (eng->wake_active ? 1.1 : 0.0));
    eng->rot_angle   += dt * rot_vel;
    eng->pulse_phase += dt * (2.2 + 3.0 * polish);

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

    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        VollyPt2 tgt_pts[VOLLY_PETAL_PTS];
        VollyPt2 tb0 = base_offset;
        VollyPt2 tb1 = base_offset;
        double   t_br    = 0.062;
        double   t_alpha = 1.0;
        double   t_glyph = 0.0;
        double   t_emph  = 0.0;

        if (inp->state == VOLLY_MASCOT_SENT) {
            /* SEQUENTIAL PEN-STROKE CHECKMARK:
             *  - First 50 ms: short left arm lands swiftly into the corner vertex; right arm waits at corner!
             *  - After 50 ms: long right arm sweeps crisply up-right like a real fountain pen stroke!
             */
            bool arm2_go = (eng->state_age >= 0.055);
            if (i == 0) {
                tb0 = pt_add((VollyPt2){ -0.46, -0.02 }, base_offset);
                tb1 = pt_add((VollyPt2){ -0.14,  0.30 }, base_offset);
                t_br = 0.062; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else if (i == 1) {
                tb0 = pt_add((VollyPt2){ -0.14,  0.30 }, base_offset);
                tb1 = arm2_go ? pt_add((VollyPt2){ 0.48, -0.34 }, base_offset)
                              : pt_add((VollyPt2){ -0.10, 0.26 }, base_offset);
                t_br = 0.062; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else {
                tb0 = pt_add((VollyPt2){ -0.14, 0.30 }, base_offset);
                tb1 = tb0;
                for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = tb0;
                t_alpha = 0.0; t_glyph = 1.0;
            }
        } else if (inp->state == VOLLY_MASCOT_PAUSED) {
            /* Held-breath minimal pause bars || (subtle calm 1.2 Hz poise so it feels alive!) */
            double hold = 0.022 * sin(eng->anim_time * 1.9);
            if (i == 0) {
                tb0 = pt_add((VollyPt2){ -0.22, -0.34 - hold }, base_offset);
                tb1 = pt_add((VollyPt2){ -0.22,  0.34 + hold }, base_offset);
                t_br = 0.076; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else if (i == 1) {
                tb0 = pt_add((VollyPt2){  0.22, -0.34 + hold }, base_offset);
                tb1 = pt_add((VollyPt2){  0.22,  0.34 - hold }, base_offset);
                t_br = 0.076; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else {
                for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = base_offset;
                t_alpha = 0.0; t_glyph = 1.0;
            }
        } else if (inp->state == VOLLY_MASCOT_CANCELLED) {
            if (i == 0) {
                tb0 = pt_add((VollyPt2){ -0.35, -0.35 }, base_offset);
                tb1 = pt_add((VollyPt2){  0.35,  0.35 }, base_offset);
                t_br = 0.060; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else if (i == 1) {
                tb0 = pt_add((VollyPt2){ -0.35,  0.35 }, base_offset);
                tb1 = pt_add((VollyPt2){  0.35, -0.35 }, base_offset);
                t_br = 0.060; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else {
                for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = base_offset;
                t_alpha = 0.0; t_glyph = 1.0;
            }
        } else if (inp->state == VOLLY_MASCOT_EDITING) {
            /* Voice Edit: architectural diagonal editorial stylus stroke + subtle writing baseline! */
            double sway = 0.035 * sin(eng->anim_time * 3.2);
            if (i == 0) {
                /* Diagonal stylus shaft hovering gently as if poised to rewrite */
                tb0 = pt_add((VollyPt2){ -0.22 + sway,  0.14 }, base_offset);
                tb1 = pt_add((VollyPt2){  0.34 + sway, -0.42 }, base_offset);
                t_br = 0.066; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else if (i == 1) {
                /* Crisp editorial underline / baseline beneath the nib */
                tb0 = pt_add((VollyPt2){ -0.42,  0.36 }, base_offset);
                tb1 = pt_add((VollyPt2){  0.42,  0.36 }, base_offset);
                t_br = 0.056; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else {
                for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = base_offset;
                t_alpha = 0.0; t_glyph = 1.0;
            }
        } else if (inp->state == VOLLY_MASCOT_ALERT) {
            /* Crisp rounded exclamation mark ! (upper bar + circular dot right below) */
            if (i == 0) {
                tb0 = pt_add((VollyPt2){ 0.0, -0.42 }, base_offset);
                tb1 = pt_add((VollyPt2){ 0.0,  0.08 }, base_offset);
                t_br = 0.072; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else if (i == 1) {
                tb0 = pt_add((VollyPt2){ 0.0,  0.36 }, base_offset);
                tb1 = tb0; /* degenerate bar -> perfect circular dot! */
                t_br = 0.078; t_glyph = 1.0; t_alpha = 1.0;
                make_bar_targets(tb0, tb1, t_br, tgt_pts);
            } else {
                for (int k = 0; k < VOLLY_PETAL_PTS; k++) tgt_pts[k] = base_offset;
                t_alpha = 0.0; t_glyph = 1.0;
            }
        } else {
            double band = (inp->state == VOLLY_MASCOT_LISTENING) ? mclamp(inp->band_energy[i], 0.0, 1.0) : 0.0;
            double ang  = -M_PI * 0.5 + (double)i * (2.0 * M_PI / 5.0) + eng->rot_angle;

            /* Curious Glance directional opening: blades facing the glance open slightly wider! */
            double glance_boost = 0.0;
            if (hypot(cur_lean.x, cur_lean.y) > 0.005) {
                double dot = cos(ang) * cur_lean.x + sin(ang) * cur_lean.y;
                glance_boost = dot * 0.75;
            }

            /* Breeze Ripple sequential lift across blades 0 -> 4 */
            double breeze_lift = 0.0;
            if (breeze_pos > -5.0) {
                double d = fabs((double)i - breeze_pos);
                if (d < 1.25) breeze_lift = cos(d * (M_PI * 0.5 / 1.25));
            }

            double iris_r  = 0.17 + 0.14 * bloom + 0.045 * band + 0.03 * breeze_lift;
            double outer_r = 0.66 + 0.24 * bloom + 0.11 * band + 0.075 * breeze_lift + glance_boost;
            double twist   = 0.58 - 0.22 * bloom + 0.26 * polish + wake_twist_delta - 0.10 * breeze_lift;

            make_aperture_blade_targets(ang, iris_r, outer_r, twist, base_offset, tgt_pts);
            tb0 = tgt_pts[0];
            tb1 = tgt_pts[3];

            double phase_d = fmod((double)i - eng->pulse_phase, 5.0);
            if (phase_d < 0.0) phase_d += 5.0;
            if (phase_d > 2.5) phase_d = 5.0 - phase_d;
            double p_wave = polish * mclamp(1.0 - phase_d * 0.68, 0.0, 1.0);
            t_emph = mclamp(p_wave + 0.55 * band + 0.70 * breeze_lift + (eng->wake_active ? 0.5 : 0.0), 0.0, 1.0);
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
