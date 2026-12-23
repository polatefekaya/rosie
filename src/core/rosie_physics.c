/* Pure C17 implementation of single-axis damped harmonic spring motion. */
#include "rosie_physics.h"

void rosie_spring_init(RosieSpring *s, double value, double stiffness, double damping) {
    s->value     = value;
    s->velocity  = 0.0;
    s->stiffness = stiffness;
    s->damping   = damping;
}

void rosie_spring_reset(RosieSpring *s, double value) {
    s->value    = value;
    s->velocity = 0.0;
}

double rosie_spring_step(RosieSpring *s, double target, double dt) {
    /* Hooke's law minus velocity damping: F = k*(target - x) - c*v */
    double force = s->stiffness * (target - s->value) - s->damping * s->velocity;
    s->velocity += force * dt;
    s->value    += s->velocity * dt;
    return s->value;
}
