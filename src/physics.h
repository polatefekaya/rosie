/* Compatibility bridge to pure-C17 core/volly_physics.h. */
#ifndef VOLLY_PHYSICS_H
#define VOLLY_PHYSICS_H

#include "core/volly_physics.h"

typedef VollySpring VoxSpring;

#define vox_spring_init  volly_spring_init
#define vox_spring_reset volly_spring_reset
#define vox_spring_step  volly_spring_step

#endif /* VOLLY_PHYSICS_H */
