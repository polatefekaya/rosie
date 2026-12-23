/* Pure C17 damped harmonic spring physics for organic 144 Hz UI motion. */
#ifndef ROSIE_CORE_PHYSICS_H
#define ROSIE_CORE_PHYSICS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double value;
    double velocity;
    double stiffness;
    double damping;
} RosieSpring;

/* Initialize a spring with a starting value and physical constants. */
void rosie_spring_init(RosieSpring *s, double value, double stiffness, double damping);

/* Reset position and zero velocity (used when starting a fresh session). */
void rosie_spring_reset(RosieSpring *s, double value);

/* Advance the spring by dt seconds toward target and return the new value. */
double rosie_spring_step(RosieSpring *s, double target, double dt);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PHYSICS_H */
