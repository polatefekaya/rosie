/* Pure C17 damped harmonic spring physics for organic 144 Hz UI motion. */
#ifndef VOLLY_CORE_PHYSICS_H
#define VOLLY_CORE_PHYSICS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double value;
    double velocity;
    double stiffness;
    double damping;
} VollySpring;

/* Initialize a spring with a starting value and physical constants. */
void volly_spring_init(VollySpring *s, double value, double stiffness, double damping);

/* Reset position and zero velocity (used when starting a fresh session). */
void volly_spring_reset(VollySpring *s, double value);

/* Advance the spring by dt seconds toward target and return the new value. */
double volly_spring_step(VollySpring *s, double target, double dt);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_PHYSICS_H */
