/* Compatibility bridge to pure-C17 core/rosie_physics.h. */
#ifndef ROSIE_PHYSICS_H
#define ROSIE_PHYSICS_H

#include "core/rosie_physics.h"

typedef RosieSpring VoxSpring;

#define vox_spring_init  rosie_spring_init
#define vox_spring_reset rosie_spring_reset
#define vox_spring_step  rosie_spring_step

#endif /* ROSIE_PHYSICS_H */
