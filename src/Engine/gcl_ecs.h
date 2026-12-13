#ifndef GCL_ECS_H
#define GCL_ECS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t index;
    uint32_t generation;
} GclEntity;

typedef struct {
    float position[3];
    float rotation_degrees[3];
    float scale[3];
} GclTransform;

typedef struct GclEcsWorld GclEcsWorld;

GclEcsWorld *gcl_ecs_world_create(void);
void gcl_ecs_world_destroy(GclEcsWorld *world);

int gcl_ecs_entity_create(GclEcsWorld *world, GclEntity *out_entity);
int gcl_ecs_entity_destroy(GclEcsWorld *world, GclEntity entity);
int gcl_ecs_entity_is_alive(const GclEcsWorld *world, GclEntity entity);
size_t gcl_ecs_entity_count(const GclEcsWorld *world);

int gcl_ecs_transform_set(GclEcsWorld *world, GclEntity entity,
                          const GclTransform *transform);
int gcl_ecs_transform_remove(GclEcsWorld *world, GclEntity entity);
const GclTransform *gcl_ecs_transform_get(const GclEcsWorld *world,
                                          GclEntity entity);
size_t gcl_ecs_transform_count(const GclEcsWorld *world);
int gcl_ecs_transform_at(const GclEcsWorld *world, size_t dense_index,
                         GclEntity *out_entity,
                         const GclTransform **out_transform);

#endif
