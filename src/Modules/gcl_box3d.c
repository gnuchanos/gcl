/* GCL bridge for the MIT-licensed Box3D C17 physics engine. */
#include "gcl_module.h"
#include <box3d/box3d.h>
#include <raylib.h>
#include <errno.h>
#include <stdlib.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#define GCL_BOX3D_MAX_BODIES 512
#define GCL_BOX3D_SIZE 0.70f

static b3WorldId g_world;
static b3BodyId g_bodies[GCL_BOX3D_MAX_BODIES];
static int g_body_count;
static int g_initialized;

static int arg_float(int argc, const char **argv, int index, float *out) {
    if (!out || !argv || index < 0 || argc <= index || !argv[index]) return 0;
    errno = 0;
    char *end = NULL;
    double v = strtod(argv[index], &end);
    if (errno || end == argv[index] || *end != '\0' || v != v || v > 1.0e7 || v < -1.0e7) return 0;
    *out = (float)v;
    return 1;
}

static void destroy_world(void) {
    if (g_initialized) b3DestroyWorld(g_world);
    g_initialized = 0;
    g_body_count = 0;
}

static double fn_init(int argc, const char **argv) {
    (void)argc; (void)argv;
    destroy_world();
    b3WorldDef world_def = b3DefaultWorldDef();
    world_def.gravity = (b3Vec3){0.0f, -18.0f, 0.0f};
    world_def.enableSleep = true;
    world_def.enableContinuous = true;
    long worker_count = 1;
#ifndef _WIN32
    long cpu_count = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpu_count > 1) worker_count = cpu_count > 4 ? 4 : cpu_count;
#endif
    world_def.workerCount = (uint32_t)worker_count;
    g_world = b3CreateWorld(&world_def);
    if (B3_IS_NULL(g_world)) return 0.0;
    g_initialized = 1;

    b3BodyDef floor_def = b3DefaultBodyDef();
    floor_def.position = (b3Pos){0.0f, -0.25f, 0.0f};
    b3BodyId floor = b3CreateBody(g_world, &floor_def);
    b3ShapeDef floor_shape_def = b3DefaultShapeDef();
    b3BoxHull floor_hull = b3MakeBoxHull(10.0f, 0.25f, 10.0f);
    b3CreateHullShape(floor, &floor_shape_def, &floor_hull.base);
    return 1.0;
}

static double fn_reset(int argc, const char **argv) {
    (void)argc; (void)argv;
    return fn_init(0, NULL);
}

static double fn_add_box(int argc, const char **argv) {
    if (!g_initialized || g_body_count >= GCL_BOX3D_MAX_BODIES || argc < 3 || !argv) return 0.0;
    float x, y, z, vx = 0.0f, vy = 0.0f, vz = 0.0f;
    if (!arg_float(argc, argv, 0, &x) || !arg_float(argc, argv, 1, &y) || !arg_float(argc, argv, 2, &z)) return 0.0;
    if (argc > 3 && !arg_float(argc, argv, 3, &vx)) return 0.0;
    if (argc > 4 && !arg_float(argc, argv, 4, &vy)) return 0.0;
    if (argc > 5 && !arg_float(argc, argv, 5, &vz)) return 0.0;
    b3BodyDef body_def = b3DefaultBodyDef();
    body_def.type = b3_dynamicBody;
    body_def.position = (b3Pos){x, y, z};
    body_def.linearVelocity = (b3Vec3){vx, vy, vz};
    b3BodyId body = b3CreateBody(g_world, &body_def);
    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.enableContactEvents = true;
    b3BoxHull hull = b3MakeCubeHull(GCL_BOX3D_SIZE * 0.5f);
    b3CreateHullShape(body, &shape_def, &hull.base);
    g_bodies[g_body_count++] = body;
    return (double)g_body_count;
}

static double fn_step(int argc, const char **argv) {
    float dt;
    if (!g_initialized || !arg_float(argc, argv, 0, &dt) || dt <= 0.0f || dt > 0.1f) return 0.0;
    b3World_Step(g_world, dt, 4);
    b3ContactEvents events = b3World_GetContactEvents(g_world);
    return (double)(events.beginCount + events.endCount + events.hitCount);
}

static double fn_draw_boxes(int argc, const char **argv) {
    (void)argc; (void)argv;
    if (!g_initialized) return 0.0;
    Vector3 size = {GCL_BOX3D_SIZE, GCL_BOX3D_SIZE, GCL_BOX3D_SIZE};
    Color blue = {65, 174, 228, 255};
    Color amber = {242, 166, 74, 255};
    for (int i = 0; i < g_body_count; ++i) {
        b3Pos p = b3Body_GetPosition(g_bodies[i]);
        DrawCubeV((Vector3){p.x, p.y, p.z}, size, (i % 5 == 0) ? amber : blue);
    }
    return (double)g_body_count;
}

static double fn_body_count(int argc, const char **argv) { (void)argc; (void)argv; return (double)g_body_count; }
static double fn_contact_count(int argc, const char **argv) {
    (void)argc; (void)argv;
    if (!g_initialized) return 0.0;
    return (double)b3World_GetCounters(g_world).contactCount;
}
static double fn_tree_height(int argc, const char **argv) {
    (void)argc; (void)argv;
    if (!g_initialized) return 0.0;
    return (double)b3World_GetCounters(g_world).treeHeight;
}
static double fn_worker_count(int argc, const char **argv) {
    (void)argc; (void)argv;
    return g_initialized ? (double)b3World_GetWorkerCount(g_world) : 0.0;
}

static const GclNativeEntry g_entries[] = {
    {"Init", fn_init}, {"Reset", fn_reset}, {"AddBox", fn_add_box},
    {"Step", fn_step}, {"DrawBoxes", fn_draw_boxes}, {"BodyCount", fn_body_count},
    {"ContactCount", fn_contact_count},
    {"TreeHeight", fn_tree_height}, {"WorkerCount", fn_worker_count}
};

GCL_EXPORT const GclNativeEntry *gcl_box3d_get_functions(int *count) {
    if (count) *count = (int)(sizeof(g_entries) / sizeof(g_entries[0]));
    return g_entries;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((destructor)) static void gcl_box3d_shutdown(void) { destroy_world(); }
#endif
