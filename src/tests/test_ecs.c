#include "../Engine/gcl_ecs.h"

#include <stdio.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "ECS test failed at line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

static GclTransform transform_at(float x) {
    GclTransform transform = { { x, 0.0f, 0.0f },
                               { 0.0f, 0.0f, 0.0f },
                               { 1.0f, 1.0f, 1.0f } };
    return transform;
}

int main(void) {
    GclEcsWorld *world = gcl_ecs_world_create();
    GclEntity first, second, reused, iter_entity;
    GclTransform first_transform = transform_at(12.0f);
    GclTransform second_transform = transform_at(24.0f);
    size_t i;
    int saw_first = 0;
    int saw_second = 0;

    CHECK(world != NULL);
    CHECK(gcl_ecs_entity_create(world, &first));
    CHECK(gcl_ecs_entity_create(world, &second));
    CHECK(gcl_ecs_entity_count(world) == 2);
    CHECK(gcl_ecs_transform_set(world, first, &first_transform));
    CHECK(gcl_ecs_transform_set(world, second, &second_transform));
    CHECK(gcl_ecs_transform_count(world) == 2);
    CHECK(gcl_ecs_transform_set(world, first, &second_transform));
    CHECK(gcl_ecs_transform_count(world) == 2);
    CHECK(gcl_ecs_transform_get(world, first)->position[0] == 24.0f);

    CHECK(gcl_ecs_entity_destroy(world, first));
    CHECK(!gcl_ecs_entity_is_alive(world, first));
    CHECK(gcl_ecs_transform_get(world, first) == NULL);
    CHECK(gcl_ecs_transform_count(world) == 1);
    CHECK(gcl_ecs_entity_create(world, &reused));
    CHECK(reused.index == first.index);
    CHECK(reused.generation != first.generation);
    CHECK(!gcl_ecs_entity_is_alive(world, first));

    for (i = 0; i < gcl_ecs_transform_count(world); ++i) {
        const GclTransform *transform = NULL;
        CHECK(gcl_ecs_transform_at(world, i, &iter_entity, &transform));
        if (iter_entity.index == second.index) {
            CHECK(transform->position[0] == 24.0f);
            saw_second = 1;
        }
        if (iter_entity.index == reused.index) saw_first = 1;
    }
    CHECK(saw_second);
    CHECK(!saw_first);

    CHECK(gcl_ecs_transform_remove(world, second));
    CHECK(!gcl_ecs_transform_remove(world, second));
    CHECK(gcl_ecs_transform_count(world) == 0);
    CHECK(gcl_ecs_entity_count(world) == 2);

    /* Stale handles must stay dead after their slot is reused. */
    CHECK(!gcl_ecs_entity_destroy(world, first));
    CHECK(!gcl_ecs_transform_set(world, first, &first_transform));
    CHECK(gcl_ecs_transform_get(world, reused) == NULL);
    CHECK(gcl_ecs_transform_set(world, reused, &first_transform));
    CHECK(gcl_ecs_transform_get(world, reused)->position[0] == 12.0f);

    {
        /* Swap-remove keeps the remaining dense entries' handles valid. */
        GclEntity third;
        GclTransform third_transform = transform_at(36.0f);
        int saw_third = 0, saw_second_again = 0, saw_reused_gone = 0;
        CHECK(gcl_ecs_entity_create(world, &third));
        CHECK(gcl_ecs_transform_set(world, second, &second_transform));
        CHECK(gcl_ecs_transform_set(world, third, &third_transform));
        CHECK(gcl_ecs_transform_count(world) == 3);
        CHECK(gcl_ecs_transform_remove(world, reused));
        CHECK(gcl_ecs_transform_count(world) == 2);
        CHECK(gcl_ecs_transform_get(world, reused) == NULL);
        CHECK(gcl_ecs_transform_get(world, second)->position[0] == 24.0f);
        CHECK(gcl_ecs_transform_get(world, third)->position[0] == 36.0f);
        for (i = 0; i < gcl_ecs_transform_count(world); ++i) {
            const GclTransform *transform = NULL;
            CHECK(gcl_ecs_transform_at(world, i, &iter_entity, &transform));
            CHECK(gcl_ecs_entity_is_alive(world, iter_entity));
            if (iter_entity.index == third.index &&
                iter_entity.generation == third.generation) {
                CHECK(transform->position[0] == 36.0f);
                saw_third = 1;
            }
            if (iter_entity.index == second.index &&
                iter_entity.generation == second.generation) {
                CHECK(transform->position[0] == 24.0f);
                saw_second_again = 1;
            }
            if (iter_entity.index == reused.index) saw_reused_gone = 1;
        }
        CHECK(saw_third);
        CHECK(saw_second_again);
        CHECK(!saw_reused_gone);
    }

    {
        /* Invalid inputs and out-of-range iteration fail cleanly. */
        GclEntity invalid = { UINT32_MAX, 0 };
        const GclTransform *transform = NULL;
        CHECK(!gcl_ecs_entity_is_alive(world, invalid));
        CHECK(!gcl_ecs_transform_set(world, invalid, &first_transform));
        CHECK(gcl_ecs_transform_get(world, invalid) == NULL);
        CHECK(!gcl_ecs_transform_remove(world, invalid));
        CHECK(!gcl_ecs_entity_create(NULL, &invalid));
        CHECK(!gcl_ecs_entity_create(world, NULL));
        CHECK(!gcl_ecs_transform_at(world, 9999, &iter_entity, &transform));
        CHECK(gcl_ecs_entity_count(NULL) == 0);
        CHECK(gcl_ecs_transform_count(NULL) == 0);
    }

    {
        /* Growth past the initial capacities keeps every entity usable. */
        enum { MANY = 256 };
        GclEntity many[MANY];
        size_t k;
        size_t before = gcl_ecs_entity_count(world);
        for (k = 0; k < MANY; ++k) {
            GclTransform t = transform_at((float)k);
            CHECK(gcl_ecs_entity_create(world, &many[k]));
            CHECK(gcl_ecs_transform_set(world, many[k], &t));
        }
        CHECK(gcl_ecs_entity_count(world) == before + MANY);
        CHECK(gcl_ecs_transform_get(world, many[0])->position[0] == 0.0f);
        CHECK(gcl_ecs_transform_get(world, many[MANY - 1])->position[0] ==
              (float)(MANY - 1));
        for (k = 0; k < MANY; ++k)
            CHECK(gcl_ecs_entity_destroy(world, many[k]));
        CHECK(gcl_ecs_entity_count(world) == before);
    }

    gcl_ecs_world_destroy(world);
    return 0;
}
