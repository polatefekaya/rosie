/* Implementation of single-axis damped harmonic spring motion. */
#include "physics.h"

void vox_spring_init(VoxSpring *s, double value, double stiffness, double damping) {
    s->value = value;
    s->velocity = 0.0;
    s->stiffness = stiffness;
    s->damping = damping;
}

void vox_spring_reset(VoxSpring *s, double value) {
    s->value = value;
    s->velocity = 0.0;
}

double vox_spring_step(VoxSpring *s, double target, double dt) {
    /* Hooke's law minus velocity damping: F = k*(target - x) - c*v */
    double force = s->stiffness * (target - s->value) - s->damping * s->velocity;
    s->velocity += force * dt;
    s->value += s->velocity * dt;
    return s->value;
}
