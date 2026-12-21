/* Pure C17 implementation of single-axis damped harmonic spring motion. */
#include "volly_physics.h"

void volly_spring_init(VollySpring *s, double value, double stiffness, double damping) {
    s->value     = value;
    s->velocity  = 0.0;
    s->stiffness = stiffness;
    s->damping   = damping;
}

void volly_spring_reset(VollySpring *s, double value) {
    s->value    = value;
    s->velocity = 0.0;
}

double volly_spring_step(VollySpring *s, double target, double dt) {
    /* Hooke's law minus velocity damping: F = k*(target - x) - c*v */
    double force = s->stiffness * (target - s->value) - s->damping * s->velocity;
    s->velocity += force * dt;
    s->value    += s->velocity * dt;
    return s->value;
}
