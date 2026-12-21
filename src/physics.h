/* Damped harmonic spring physics for smooth, organic UI motion. */
#ifndef VOXGLOW_PHYSICS_H
#define VOXGLOW_PHYSICS_H

typedef struct {
    double value;
    double velocity;
    double stiffness;
    double damping;
} VoxSpring;

/* Initialize a spring with a starting value and physical constants. */
void vox_spring_init(VoxSpring *s, double value, double stiffness, double damping);

/* Reset position and zero velocity (used when starting a fresh recording). */
void vox_spring_reset(VoxSpring *s, double value);

/* Advance the spring by dt seconds toward target and return the new value. */
double vox_spring_step(VoxSpring *s, double target, double dt);

#endif /* VOXGLOW_PHYSICS_H */
