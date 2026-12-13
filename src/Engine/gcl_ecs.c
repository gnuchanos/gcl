#include "gcl_ecs.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t generation;
    int alive;
} GclEntitySlot;

typedef struct {
    uint32_t entity_index;
    GclTransform value;
} GclTransformEntry;

struct GclEcsWorld {
    GclEntitySlot *slots;
    size_t slot_count;
    size_t slot_capacity;
    size_t entity_count;

    uint32_t *free_indices;
    size_t free_count;
    size_t free_capacity;

    uint32_t *transform_sparse;
    size_t transform_sparse_capacity;
    GclTransformEntry *transforms;
    size_t transform_count;
    size_t transform_capacity;
};

static int reserve_array(void **array, size_t element_size, size_t *capacity,
                         size_t required) {
    size_t next;
    void *grown;

    if (required <= *capacity) return 1;
    if (element_size == 0 || required > SIZE_MAX / element_size) return 0;

    next = *capacity ? *capacity : 16;
    while (next < required) {
        if (next > SIZE_MAX / 2) {
            next = required;
            break;
        }
        next *= 2;
    }
    if (next > SIZE_MAX / element_size) return 0;

    grown = realloc(*array, next * element_size);
    if (!grown) return 0;
    *array = grown;
    *capacity = next;
    return 1;
}

static int entity_valid(const GclEcsWorld *world, GclEntity entity) {
    return world && entity.generation != 0 &&
        (size_t)entity.index < world->slot_count &&
        world->slots[entity.index].alive &&
        world->slots[entity.index].generation == entity.generation;
}

static int transform_remove_index(GclEcsWorld *world, uint32_t entity_index) {
    uint32_t encoded = world->transform_sparse[entity_index];
    size_t index;
    size_t last;

    if (!encoded) return 0;
    index = (size_t)encoded - 1;
    last = world->transform_count - 1;
    if (index != last) {
        world->transforms[index] = world->transforms[last];
        world->transform_sparse[world->transforms[index].entity_index] =
            (uint32_t)(index + 1);
    }
    world->transform_count--;
    world->transform_sparse[entity_index] = 0;
    return 1;
}

GclEcsWorld *gcl_ecs_world_create(void) {
    return (GclEcsWorld *)calloc(1, sizeof(GclEcsWorld));
}

void gcl_ecs_world_destroy(GclEcsWorld *world) {
    if (!world) return;
    free(world->slots);
    free(world->free_indices);
    free(world->transform_sparse);
    free(world->transforms);
    free(world);
}

int gcl_ecs_entity_create(GclEcsWorld *world, GclEntity *out_entity) {
    uint32_t index;
    GclEntitySlot *slot;

    if (!world || !out_entity) return 0;
    if (world->free_count) {
        index = world->free_indices[--world->free_count];
    } else {
        if (world->slot_count > UINT32_MAX) return 0;
        index = (uint32_t)world->slot_count;
        if (!reserve_array((void **)&world->slots, sizeof(*world->slots),
                           &world->slot_capacity, world->slot_count + 1) ||
            !reserve_array((void **)&world->transform_sparse,
                           sizeof(*world->transform_sparse),
                           &world->transform_sparse_capacity,
                           world->slot_count + 1))
            return 0;
        world->slot_count++;
        world->transform_sparse[index] = 0;
        world->slots[index].generation = 1;
    }

    slot = &world->slots[index];
    if (!slot->generation) slot->generation = 1;
    slot->alive = 1;
    world->entity_count++;
    out_entity->index = index;
    out_entity->generation = slot->generation;
    return 1;
}

int gcl_ecs_entity_destroy(GclEcsWorld *world, GclEntity entity) {
    GclEntitySlot *slot;

    if (!entity_valid(world, entity) ||
        !reserve_array((void **)&world->free_indices,
                       sizeof(*world->free_indices), &world->free_capacity,
                       world->free_count + 1))
        return 0;

    transform_remove_index(world, entity.index);
    slot = &world->slots[entity.index];
    slot->alive = 0;
    slot->generation = slot->generation == UINT32_MAX
        ? 1 : slot->generation + 1;
    world->free_indices[world->free_count++] = entity.index;
    world->entity_count--;
    return 1;
}

int gcl_ecs_entity_is_alive(const GclEcsWorld *world, GclEntity entity) {
    return entity_valid(world, entity);
}

size_t gcl_ecs_entity_count(const GclEcsWorld *world) {
    return world ? world->entity_count : 0;
}

int gcl_ecs_transform_set(GclEcsWorld *world, GclEntity entity,
                          const GclTransform *transform) {
    uint32_t encoded;
    size_t index;

    if (!entity_valid(world, entity) || !transform ||
        !reserve_array((void **)&world->transform_sparse,
                       sizeof(*world->transform_sparse),
                       &world->transform_sparse_capacity,
                       (size_t)entity.index + 1))
        return 0;

    encoded = world->transform_sparse[entity.index];
    if (encoded) {
        index = (size_t)encoded - 1;
        world->transforms[index].value = *transform;
        return 1;
    }

    if (!reserve_array((void **)&world->transforms,
                       sizeof(*world->transforms), &world->transform_capacity,
                       world->transform_count + 1) ||
        world->transform_count >= UINT32_MAX)
        return 0;

    index = world->transform_count++;
    world->transforms[index].entity_index = entity.index;
    world->transforms[index].value = *transform;
    world->transform_sparse[entity.index] = (uint32_t)(index + 1);
    return 1;
}

int gcl_ecs_transform_remove(GclEcsWorld *world, GclEntity entity) {
    if (!entity_valid(world, entity) ||
        (size_t)entity.index >= world->transform_sparse_capacity)
        return 0;
    return transform_remove_index(world, entity.index);
}

const GclTransform *gcl_ecs_transform_get(const GclEcsWorld *world,
                                          GclEntity entity) {
    uint32_t encoded;

    if (!entity_valid(world, entity) ||
        (size_t)entity.index >= world->transform_sparse_capacity)
        return NULL;
    encoded = world->transform_sparse[entity.index];
    return encoded ? &world->transforms[(size_t)encoded - 1].value : NULL;
}

size_t gcl_ecs_transform_count(const GclEcsWorld *world) {
    return world ? world->transform_count : 0;
}

int gcl_ecs_transform_at(const GclEcsWorld *world, size_t dense_index,
                         GclEntity *out_entity,
                         const GclTransform **out_transform) {
    const GclTransformEntry *entry;

    if (!world || dense_index >= world->transform_count ||
        !out_entity || !out_transform)
        return 0;
    entry = &world->transforms[dense_index];
    out_entity->index = entry->entity_index;
    out_entity->generation = world->slots[entry->entity_index].generation;
    *out_transform = &entry->value;
    return 1;
}
