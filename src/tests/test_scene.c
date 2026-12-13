#include "../Engine/gcl_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define test_process_id _getpid
#else
#include <unistd.h>
#define test_process_id getpid
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "Scene test failed at line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

static const char *valid_project_json =
    "{\n"
    "  \"project_name\": \"scene-test\",\n"
    "  \"custom\": {\"nested\": [1, true, null], \"binary_key\": \"\\u0000\"},\n"
    "  \"ecs\": {\n"
    "    \"schema_version\": 1,\n"
    "    \"entities\": [{\n"
    "      \"id\": \"crate-01\",\n"
    "      \"components\": {\n"
    "        \"transform\": {\n"
    "          \"position\": [1.25, 2, -3],\n"
    "          \"rotation_degrees\": [0, 90, 0],\n"
    "          \"scale\": [1, 1, 1]\n"
    "        },\n"
    "        \"static_model\": {\"asset\": \"assets/crate.obj\"}\n"
    "      }\n"
    "    }]\n"
    "  }\n"
    "}\n";

static int rejects_project(const char *json) {
    char error[256];
    GclScene *scene = gcl_scene_load_project_json(json, error, sizeof(error));
    if (scene) {
        gcl_scene_destroy(scene);
        fprintf(stderr, "expected project rejection, but loading succeeded\n");
        return 0;
    }
    if (!error[0]) {
        fprintf(stderr, "scene load failure must provide an error\n");
        return 0;
    }
    return 1;
}

int main(void) {
    char error[512];
    char path[160];
    char *updated;
    GclScene *scene;
    GclScene *reloaded;
    GclEntity entity;
    GclSceneSettings default_scene_settings;
    const GclTransform *transform;
    const char *stable_id;
    const char *asset;
    FILE *file;

    scene = gcl_scene_load_project_json(valid_project_json, error, sizeof(error));
    CHECK(scene != NULL);
    gcl_scene_settings_get(scene, &default_scene_settings);
    CHECK(default_scene_settings.skybox_asset[0] == '\0');
    CHECK(default_scene_settings.skybox_clouds_enabled == 1);
    CHECK(default_scene_settings.skybox_stars_enabled == 0);
    CHECK(default_scene_settings.skybox_day_cycle == GCL_SKYBOX_DAY);
    CHECK(default_scene_settings.skybox_day_length_seconds == 120.0f);
    CHECK(default_scene_settings.skybox_cloud_speed == 1.0f);
    CHECK(gcl_scene_entity_count(scene) == 1);
    CHECK(gcl_scene_entity_find(scene, "crate-01", &entity));
    CHECK(gcl_scene_entity_at(scene, 0, &stable_id, NULL, &transform, &asset));
    CHECK(strcmp(stable_id, "crate-01") == 0);
    CHECK(strcmp(asset, "assets/crate.obj") == 0);
    CHECK(transform->position[0] == 1.25f);
    CHECK(transform->position[1] == 2.0f);

    {
        const char *material_json =
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"hdr-cube\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"static_model\":{\"asset\":\"builtin/cube\"},"
            "\"mesh_material\":{\"base_color\":[0.25,0.5,0.75],"
            "\"metallic\":0.8,\"roughness\":0.2,"
            "\"emission_color\":[2,1,0.5],"
            "\"emission_strength\":3}}}]}}";
        GclScene *material_scene =
            gcl_scene_load_project_json(material_json, error, sizeof(error));
        GclScene *material_reload;
        GclEntity mesh_entity;
        GclMeshMaterial material;
        GclMeshMaterial invalid_material;
        char *serialized_material;
        char *reset_material_json;
        int has_override = 0;
        CHECK(material_scene != NULL);
        CHECK(gcl_scene_entity_find(material_scene, "hdr-cube", &mesh_entity));
        CHECK(gcl_scene_mesh_material_get(material_scene, mesh_entity,
            &material, &has_override, error, sizeof(error)));
        CHECK(has_override);
        CHECK(material.base_color[0] == 0.25f);
        CHECK(material.metallic == 0.8f);
        CHECK(material.roughness == 0.2f);
        CHECK(material.emission_color[0] == 2.0f);
        CHECK(material.emission_strength == 3.0f);
        CHECK(material.texture_asset[0] == '\0');
        snprintf(material.texture_asset, sizeof(material.texture_asset),
                 "%s", "assets/studio.hdr");
        snprintf(material.normal_texture_asset,
                 sizeof(material.normal_texture_asset), "%s",
                 "assets/normal.png");
        snprintf(material.metallic_texture_asset,
                 sizeof(material.metallic_texture_asset), "%s",
                 "assets/metallic.png");
        snprintf(material.roughness_texture_asset,
                 sizeof(material.roughness_texture_asset), "%s",
                 "assets/roughness.png");
        snprintf(material.emission_texture_asset,
                 sizeof(material.emission_texture_asset), "%s",
                 "assets/emission.hdr");
        snprintf(material.ao_texture_asset,
                 sizeof(material.ao_texture_asset), "%s",
                 "assets/ao.png");
        CHECK(gcl_scene_mesh_material_set(material_scene, mesh_entity,
            &material, error, sizeof(error)));
        serialized_material = gcl_scene_project_to_json(
            material_scene, material_json, error, sizeof(error));
        CHECK(serialized_material != NULL);
        material_reload = gcl_scene_load_project_json(
            serialized_material, error, sizeof(error));
        CHECK(material_reload != NULL);
        CHECK(gcl_scene_entity_find(material_reload, "hdr-cube", &mesh_entity));
        CHECK(gcl_scene_mesh_material_get(material_reload, mesh_entity,
            &material, &has_override, error, sizeof(error)));
        CHECK(has_override && material.emission_color[0] == 2.0f);
        CHECK(strcmp(material.texture_asset, "assets/studio.hdr") == 0);
        CHECK(strcmp(material.normal_texture_asset, "assets/normal.png") == 0);
        CHECK(strcmp(material.metallic_texture_asset,
                     "assets/metallic.png") == 0);
        CHECK(strcmp(material.roughness_texture_asset,
                     "assets/roughness.png") == 0);
        CHECK(strcmp(material.emission_texture_asset,
                     "assets/emission.hdr") == 0);
        CHECK(strcmp(material.ao_texture_asset, "assets/ao.png") == 0);
        material.metallic = 0.35f;
        CHECK(gcl_scene_mesh_material_set(material_reload, mesh_entity,
            &material, error, sizeof(error)));
        CHECK(gcl_scene_mesh_material_reset(material_reload, mesh_entity,
            error, sizeof(error)));
        CHECK(gcl_scene_mesh_material_get(material_reload, mesh_entity,
            &material, &has_override, error, sizeof(error)));
        CHECK(!has_override && material.base_color[0] == 1.0f);
        CHECK(material.texture_asset[0] == '\0');
        CHECK(material.normal_texture_asset[0] == '\0');
        reset_material_json = gcl_scene_project_to_json(
            material_reload, serialized_material, error, sizeof(error));
        CHECK(reset_material_json != NULL);
        CHECK(strstr(reset_material_json, "\"mesh_material\"") == NULL);
        invalid_material = material;
        snprintf(invalid_material.texture_asset,
                 sizeof(invalid_material.texture_asset), "%s",
                 "textures/outside.png");
        CHECK(!gcl_scene_mesh_material_set(material_reload, mesh_entity,
            &invalid_material, error, sizeof(error)));
        invalid_material = material;
        invalid_material.metallic = 2.0f;
        error[0] = '\0';
        CHECK(!gcl_scene_mesh_material_set(material_reload, mesh_entity,
            &invalid_material, error, sizeof(error)));
        CHECK(error[0] != '\0');
        gcl_scene_destroy(material_reload);
        gcl_scene_destroy(material_scene);
        free(reset_material_json);
        free(serialized_material);
    }

    {
        const char *audio_json =
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"ambient-audio\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"audio_source\":{"
            "\"asset\":\"assets/ambient.ogg\",\"volume\":0.65,"
            "\"loop\":true}}}]}}";
        GclScene *audio_scene = gcl_scene_load_project_json(
            audio_json, error, sizeof(error));
        GclScene *audio_reload;
        GclAudioSource source;
        GclEntity audio_entity;
        int has_source = 0;
        char *audio_serialized;
        CHECK(audio_scene != NULL);
        CHECK(gcl_scene_entity_find(audio_scene, "ambient-audio",
                                    &audio_entity));
        CHECK(gcl_scene_audio_source_get(audio_scene, audio_entity, &source,
            &has_source, error, sizeof(error)));
        CHECK(has_source);
        CHECK(strcmp(source.asset, "assets/ambient.ogg") == 0);
        CHECK(source.volume == 0.65f && source.loop == 1);
        audio_serialized = gcl_scene_project_to_json(
            audio_scene, audio_json, error, sizeof(error));
        CHECK(audio_serialized != NULL);
        audio_reload = gcl_scene_load_project_json(
            audio_serialized, error, sizeof(error));
        CHECK(audio_reload != NULL);
        CHECK(gcl_scene_entity_find(audio_reload, "ambient-audio",
                                    &audio_entity));
        CHECK(gcl_scene_audio_source_get(audio_reload, audio_entity, &source,
            &has_source, error, sizeof(error)));
        CHECK(has_source && source.volume == 0.65f && source.loop == 1);
        CHECK(rejects_project(
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"bad-audio\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"audio_source\":{"
            "\"asset\":\"../outside.ogg\"}}}]}}"));
        CHECK(rejects_project(
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"external-audio\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"audio_source\":{"
            "\"asset\":\"sounds/outside.ogg\"}}}]}}"));
        source.volume = 1.1f;
        CHECK(!gcl_scene_audio_source_set(audio_reload, audio_entity,
            &source, error, sizeof(error)));
        CHECK(error[0] != '\0');
        gcl_scene_destroy(audio_reload);
        gcl_scene_destroy(audio_scene);
        free(audio_serialized);
    }

    {
        const char *terrain_json =
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"terrain-main\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"terrain\":{\"source\":\"obj\","
            "\"source_obj\":\"assets/terrain.obj\"}}}]}}";
        GclScene *terrain_scene = gcl_scene_load_project_json(
            terrain_json, error, sizeof(error));
        GclScene *terrain_reload;
        GclScene *generated_reload;
        GclTerrain terrain = { 0 };
        GclEntity terrain_entity;
        GclEntity terrain_api_entity;
        GclTransform terrain_transform = {
            { 0.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f }
        };
        const char *render_asset = NULL;
        char *terrain_serialized;
        char *generated_serialized;
        int has_terrain = 0;
        CHECK(terrain_scene != NULL);
        CHECK(gcl_scene_entity_find(terrain_scene, "terrain-main",
                                    &terrain_entity));
        CHECK(gcl_scene_terrain_get(terrain_scene, terrain_entity, &terrain,
            &has_terrain, error, sizeof(error)));
        CHECK(has_terrain);
        CHECK(terrain.source == GCL_TERRAIN_SOURCE_OBJ);
        CHECK(strcmp(terrain.source_obj, "assets/terrain.obj") == 0);
        CHECK(gcl_scene_render_asset_get(terrain_scene, terrain_entity,
                                         &render_asset));
        CHECK(strcmp(render_asset, "assets/terrain.obj") == 0);
        terrain_serialized = gcl_scene_project_to_json(
            terrain_scene, terrain_json, error, sizeof(error));
        CHECK(terrain_serialized != NULL);
        terrain_reload = gcl_scene_load_project_json(
            terrain_serialized, error, sizeof(error));
        CHECK(terrain_reload != NULL);
        CHECK(gcl_scene_entity_find(terrain_reload, "terrain-main",
                                    &terrain_entity));
        CHECK(gcl_scene_terrain_get(terrain_reload, terrain_entity, &terrain,
            &has_terrain, error, sizeof(error)));
        CHECK(has_terrain &&
              terrain.source == GCL_TERRAIN_SOURCE_OBJ &&
              strcmp(terrain.source_obj, "assets/terrain.obj") == 0);
        CHECK(rejects_project(
            "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
            "\"id\":\"bad-terrain\",\"components\":{\"transform\":{"
            "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
            "\"scale\":[1,1,1]},\"terrain\":{"
            "\"source_obj\":\"assets/terrain.glb\"}}}]}}"));
        CHECK(gcl_scene_entity_create(terrain_reload, "terrain-api",
            &terrain_transform, NULL, &terrain_api_entity,
            error, sizeof(error)));
        snprintf(terrain.source_obj, sizeof(terrain.source_obj), "%s",
                 "assets/api-terrain.obj");
        terrain.source = GCL_TERRAIN_SOURCE_OBJ;
        CHECK(gcl_scene_terrain_set(terrain_reload, terrain_api_entity,
                                    &terrain, error, sizeof(error)));
        CHECK(gcl_scene_render_asset_get(terrain_reload, terrain_api_entity,
                                         &render_asset));
        CHECK(strcmp(render_asset, "assets/api-terrain.obj") == 0);
        CHECK(!gcl_scene_static_model_set(terrain_reload, terrain_api_entity,
            "assets/overlap.obj", error, sizeof(error)));
        terrain.source = GCL_TERRAIN_SOURCE_GENERATE;
        terrain.source_obj[0] = '\0';
        terrain.size = 80.0f;
        terrain.height_scale = 2.5f;
        terrain.seed = 42;
        CHECK(gcl_scene_terrain_set(terrain_reload, terrain_api_entity,
                                    &terrain, error, sizeof(error)));
        CHECK(gcl_scene_render_asset_get(terrain_reload, terrain_api_entity,
                                         &render_asset));
        CHECK(render_asset != NULL &&
              strncmp(render_asset, "builtin/terrain", 15) == 0);
        generated_serialized = gcl_scene_project_to_json(
            terrain_reload, terrain_json, error, sizeof(error));
        CHECK(generated_serialized != NULL);
        generated_reload = gcl_scene_load_project_json(
            generated_serialized, error, sizeof(error));
        CHECK(generated_reload != NULL);
        CHECK(gcl_scene_entity_find(generated_reload, "terrain-api",
                                    &terrain_api_entity));
        CHECK(gcl_scene_terrain_get(generated_reload, terrain_api_entity,
            &terrain, &has_terrain, error, sizeof(error)));
        CHECK(has_terrain &&
              terrain.source == GCL_TERRAIN_SOURCE_GENERATE);
        CHECK(terrain.source_obj[0] == '\0');
        CHECK(terrain.size > 79.9f && terrain.size < 80.1f);
        CHECK(terrain.height_scale > 2.49f && terrain.height_scale < 2.51f);
        CHECK(terrain.seed == 42);
        gcl_scene_destroy(generated_reload);
        free(generated_serialized);
        terrain.source = GCL_TERRAIN_SOURCE_GENERATE;
        terrain.source_obj[0] = '\0';
        terrain.size = 1.0f;
        CHECK(!gcl_scene_terrain_set(terrain_reload, terrain_api_entity,
                                    &terrain, error, sizeof(error)));
        terrain.size = 80.0f;
        terrain.source = GCL_TERRAIN_SOURCE_NONE;
        CHECK(gcl_scene_terrain_set(terrain_reload, terrain_entity, &terrain,
                                    error, sizeof(error)));
        CHECK(gcl_scene_terrain_get(terrain_reload, terrain_entity, &terrain,
            &has_terrain, error, sizeof(error)));
        CHECK(!has_terrain);
        CHECK(gcl_scene_render_asset_get(terrain_reload, terrain_entity,
                                         &render_asset));
        CHECK(render_asset == NULL);
        gcl_scene_destroy(terrain_reload);
        gcl_scene_destroy(terrain_scene);
        free(terrain_serialized);
    }

    {
        GclTransform moved = {
            { 10.0f, 20.0f, 30.0f },
            { 0.0f, 45.0f, 0.0f },
            { 2.0f, 2.0f, 2.0f }
        };
        CHECK(gcl_scene_transform_set(scene, entity, &moved));
    }
    updated = gcl_scene_project_to_json(scene, valid_project_json,
                                        error, sizeof(error));
    CHECK(updated != NULL);
    CHECK(strstr(updated, "\"project_name\": \"scene-test\"") != NULL);
    CHECK(strstr(updated,
        "\"custom\": {\"nested\": [1, true, null], \"binary_key\": \"\\u0000\"}") != NULL);
    reloaded = gcl_scene_load_project_json(updated, error, sizeof(error));
    CHECK(reloaded != NULL);
    CHECK(gcl_scene_entity_find(reloaded, "crate-01", &entity));
    CHECK(gcl_scene_entity_at(reloaded, 0, NULL, NULL, &transform, &asset));
    CHECK(transform->position[0] == 10.0f);
    CHECK(transform->rotation_degrees[1] == 45.0f);
    CHECK(strcmp(asset, "assets/crate.obj") == 0);
    gcl_scene_destroy(reloaded);
    free(updated);

    {
        GclEntity original;
        GclEntity created;
        GclEntity other;
        GclEntity player_entity;
        const GclTransform *player_transform;
        GclTransform added_transform = {
            { 4.0f, 5.0f, 6.0f },
            { 0.0f, 15.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f }
        };
        GclTransform invalid_transform = {
            { NAN, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f }
        };
        CHECK(gcl_scene_entity_find(scene, "crate-01", &original));
        CHECK(gcl_scene_entity_create(scene, "player-01", &added_transform,
            "assets/player.glb", &created, error, sizeof(error)));
        CHECK(gcl_scene_entity_count(scene) == 2);
        CHECK(!gcl_scene_fps_player_find(scene, NULL, NULL));
        CHECK(gcl_scene_fps_player_set(scene, created, 1,
                                       error, sizeof(error)));
        CHECK(gcl_scene_fps_player_find(scene, &player_entity,
                                        &player_transform));
        CHECK(player_entity.index == created.index);
        CHECK(player_transform->position[0] == 4.0f);
        CHECK(gcl_scene_entity_create(scene, "other-01", &added_transform,
            NULL, &other, error, sizeof(error)));
        CHECK(!gcl_scene_fps_player_set(scene, other, 1,
                                        error, sizeof(error)));
        CHECK(error[0] != '\0');
        CHECK(gcl_scene_entity_destroy(scene, other, error, sizeof(error)));
        CHECK(!gcl_scene_entity_create(scene, "player-01", &added_transform,
            NULL, &entity, error, sizeof(error)));
        CHECK(error[0] != '\0');
        CHECK(!gcl_scene_entity_create(scene, "bad-path", &added_transform,
            "../escape.obj", &entity, error, sizeof(error)));
        CHECK(error[0] != '\0');
        CHECK(!gcl_scene_entity_create(scene, "bad-transform",
            &invalid_transform, NULL, &entity, error, sizeof(error)));
        CHECK(error[0] != '\0');
        CHECK(gcl_scene_static_model_set(scene, created, NULL,
                                         error, sizeof(error)));
        CHECK(gcl_scene_static_model_set(scene, created,
            "assets/player-v2.glb", error, sizeof(error)));
        CHECK(!gcl_scene_static_model_set(scene, created,
            "models/outside.obj", error, sizeof(error)));
        CHECK(!gcl_scene_static_model_set(scene, created, "../escape.obj",
                                          error, sizeof(error)));
        CHECK(error[0] != '\0');
        CHECK(gcl_scene_entity_destroy(scene, original, error, sizeof(error)));
        CHECK(gcl_scene_entity_count(scene) == 1);
        CHECK(!gcl_scene_entity_find(scene, "crate-01", &entity));
        CHECK(!gcl_scene_transform_set(scene, original, &added_transform));
        CHECK(!gcl_scene_entity_destroy(scene, original, error, sizeof(error)));
        CHECK(error[0] != '\0');

        updated = gcl_scene_project_to_json(scene, valid_project_json,
                                            error, sizeof(error));
        CHECK(updated != NULL);
        reloaded = gcl_scene_load_project_json(updated, error, sizeof(error));
        CHECK(reloaded != NULL);
        CHECK(gcl_scene_entity_count(reloaded) == 1);
        CHECK(gcl_scene_entity_find(reloaded, "player-01", &entity));
        CHECK(gcl_scene_fps_player_find(reloaded, &player_entity,
                                        &player_transform));
        CHECK(player_transform->position[0] == 4.0f);
        CHECK(gcl_scene_entity_at(reloaded, 0, NULL, NULL, &transform, &asset));
        CHECK(transform->position[0] == 4.0f);
        CHECK(strcmp(asset, "assets/player-v2.glb") == 0);
        gcl_scene_destroy(reloaded);
        free(updated);
    }

    reloaded = gcl_scene_load_project_json(
        "{\"project_name\":\"legacy\",\"other\":{\"keep\":true}}",
        error, sizeof(error));
    CHECK(reloaded != NULL);
    CHECK(gcl_scene_entity_count(reloaded) == 0);
    updated = gcl_scene_project_to_json(
        reloaded, "{\"project_name\":\"legacy\",\"other\":{\"keep\":true}}",
        error, sizeof(error));
    CHECK(updated != NULL);
    CHECK(strstr(updated, "\"other\":{\"keep\":true}") != NULL);
    CHECK(strstr(updated, "\"ecs\":{\"schema_version\":1,\"entities\":[]}") != NULL);
    gcl_scene_destroy(reloaded);
    free(updated);

    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":2,\"entities\":[]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":[]},"
        "\"ecs\":{\"schema_version\":1,\"entities\":[]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
        "\"id\":\"bad-vector\",\"components\":{\"transform\":{"
        "\"position\":[0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]}}}]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":["
        "{\"id\":\"same\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]}}},"
        "{\"id\":\"same\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]}}}]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":["
        "{\"id\":\"player-a\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]},\"fps_player\":{}}},"
        "{\"id\":\"player-b\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]},\"fps_player\":{}}}]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
        "\"id\":\"player\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]},\"fps_player\":{\"speed\":2}}}]}}"));
    CHECK(rejects_project(
        "{\"ecs\":{\"schema_version\":1,\"entities\":[{"
        "\"id\":\"bad-path\",\"components\":{\"transform\":{"
        "\"position\":[0,0,0],\"rotation_degrees\":[0,0,0],"
        "\"scale\":[1,1,1]},\"static_model\":{\"asset\":\"../escape.obj\"}}}]}}"));
    CHECK(rejects_project("{\"ecs\":{\"schema_version\":1,\"entities\":[]}"));

    {
        const char *lighting_json =
            "{\"engine_settings\":{\"schema_version\":1,"
            "\"exposure\":1.75,\"ambient_intensity\":0.35,"
            "\"directional_direction\":[-0.5,-1,-0.25],"
            "\"directional_color\":[1,0.9,0.8],"
            "\"directional_intensity\":2.5,\"shadows_enabled\":true,"
            "\"tone_mapping\":\"aces\",\"point_lights\":[{"
            "\"position\":[2,3,4],\"color\":[1,0.5,0.25],"
            "\"intensity\":6,\"range\":12}],"
            "\"skybox_asset\":\"assets/studio.hdr\","
            "\"skybox_clouds_enabled\":false,"
            "\"skybox_stars_enabled\":true,"
            "\"skybox_day_cycle\":10,"
            "\"skybox_day_length_seconds\":90,"
            "\"skybox_cloud_speed\":2.25}}";
        GclGameSettings game_settings;
        GclSceneSettings scene_settings;
        GclSceneSettings invalid_scene_settings;
        GclGameSettings invalid_game_settings;
        char serialized_scene[2048];
        size_t serialized_length;
        gcl_scene_destroy(scene);
        scene = NULL;
        scene = gcl_scene_load_project_json(lighting_json, error, sizeof(error));
        CHECK(scene != NULL);
        gcl_scene_game_settings_get(scene, &game_settings);
        gcl_scene_settings_get(scene, &scene_settings);
        CHECK(game_settings.lock_60_fps == 1);
        CHECK(game_settings.render_width == 1280);
        CHECK(scene_settings.exposure == 1.75f);
        CHECK(scene_settings.ambient_intensity == 0.35f);
        CHECK(scene_settings.shadows_enabled == 1);
        CHECK(scene_settings.tone_mapping == GCL_TONE_MAPPING_ACES);
        CHECK(scene_settings.point_light_count == 1);
        CHECK(scene_settings.point_lights[0].position[2] == 4.0f);
        CHECK(scene_settings.point_lights[0].intensity == 6.0f);
        CHECK(strcmp(scene_settings.skybox_asset, "assets/studio.hdr") == 0);
        CHECK(scene_settings.skybox_clouds_enabled == 0);
        CHECK(scene_settings.skybox_stars_enabled == 1);
        CHECK(scene_settings.skybox_day_cycle == GCL_SKYBOX_CYCLE);
        CHECK(scene_settings.skybox_day_length_seconds == 90.0f);
        CHECK(scene_settings.skybox_cloud_speed == 2.25f);
        invalid_scene_settings = scene_settings;
        invalid_scene_settings.skybox_stars_enabled = 2;
        CHECK(!gcl_scene_settings_set(scene, &invalid_scene_settings,
                                      error, sizeof(error)));
        CHECK(error[0] != '\0');
        invalid_scene_settings = scene_settings;
        invalid_scene_settings.skybox_cloud_speed = 6.0f;
        CHECK(!gcl_scene_settings_set(scene, &invalid_scene_settings,
                                      error, sizeof(error)));
        CHECK(error[0] != '\0');
        game_settings.lock_60_fps = 0;
        CHECK(gcl_scene_game_settings_set(scene, &game_settings,
                                          error, sizeof(error)));
        updated = gcl_scene_project_to_json(scene, lighting_json,
                                            error, sizeof(error));
        CHECK(updated != NULL);
        CHECK(strstr(updated, "\"game_settings\":") != NULL);
        CHECK(strstr(updated, "\"lock_60_fps\":false") != NULL);
        CHECK(strstr(updated, "\"scene_settings\":") != NULL);
        CHECK(strstr(updated, "\"engine_settings\":") == NULL);
        reloaded = gcl_scene_load_project_json(updated, error, sizeof(error));
        CHECK(reloaded != NULL);
        gcl_scene_game_settings_get(reloaded, &game_settings);
        gcl_scene_settings_get(reloaded, &scene_settings);
        CHECK(game_settings.lock_60_fps == 0);
        CHECK(game_settings.render_width == 1280);
        CHECK(scene_settings.exposure == 1.75f);
        CHECK(scene_settings.point_light_count == 1);
        CHECK(scene_settings.point_lights[0].range == 12.0f);
        CHECK(strcmp(scene_settings.skybox_asset, "assets/studio.hdr") == 0);
        CHECK(scene_settings.skybox_clouds_enabled == 0);
        CHECK(scene_settings.skybox_stars_enabled == 1);
        CHECK(scene_settings.skybox_day_cycle == GCL_SKYBOX_CYCLE);
        CHECK(scene_settings.skybox_day_length_seconds == 90.0f);
        CHECK(scene_settings.skybox_cloud_speed == 2.25f);
        invalid_game_settings = game_settings;
        invalid_game_settings.render_width = 0;
        CHECK(!gcl_scene_game_settings_set(reloaded, &invalid_game_settings,
                                           error, sizeof(error)));
        CHECK(error[0] != '\0');
        invalid_game_settings = game_settings;
        invalid_game_settings.lock_60_fps = 2;
        CHECK(!gcl_scene_game_settings_set(reloaded, &invalid_game_settings,
                                           error, sizeof(error)));
        CHECK(error[0] != '\0');
        gcl_scene_destroy(reloaded);
        reloaded = NULL;

        snprintf(path, sizeof(path),
                 "_temp/tests/scene-settings-%ld.gclscene",
                 (long)test_process_id());
        file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fputs("{}", file) >= 0);
        CHECK(fclose(file) == 0);
        game_settings.render_width = 1920;
        CHECK(gcl_scene_game_settings_set(scene, &game_settings,
                                          error, sizeof(error)));
        CHECK(gcl_scene_save_project_file(scene, path, error, sizeof(error)));
        file = fopen(path, "rb");
        CHECK(file != NULL);
        serialized_length = fread(serialized_scene, 1,
                                  sizeof(serialized_scene) - 1, file);
        CHECK(!ferror(file));
        CHECK(fclose(file) == 0);
        serialized_scene[serialized_length] = '\0';
        CHECK(strstr(serialized_scene, "\"scene_settings\":") != NULL);
        CHECK(strstr(serialized_scene, "\"game_settings\":") == NULL);
        CHECK(strstr(serialized_scene, "\"engine_settings\":") == NULL);
        reloaded = gcl_scene_load_project_file(path, error, sizeof(error));
        CHECK(reloaded != NULL);
        gcl_scene_game_settings_get(reloaded, &game_settings);
        gcl_scene_settings_get(reloaded, &scene_settings);
        CHECK(game_settings.render_width == 1280);
        CHECK(scene_settings.exposure == 1.75f);
        gcl_scene_destroy(reloaded);
        reloaded = NULL;
        CHECK(remove(path) == 0);

        free(updated);
        updated = NULL;
        gcl_scene_settings_get(scene, &scene_settings);
        {
            GclSceneSettings invalid_settings = scene_settings;
            snprintf(invalid_settings.skybox_asset,
                     sizeof(invalid_settings.skybox_asset), "%s",
                     "textures/outside.hdr");
            CHECK(!gcl_scene_settings_set(scene, &invalid_settings,
                error, sizeof(error)));
        }
        scene_settings.point_light_count = GCL_SCENE_MAX_POINT_LIGHTS;
        {
            size_t light_index;
            for (light_index = 0;
                 light_index < scene_settings.point_light_count; ++light_index) {
                GclScenePointLight *light =
                    &scene_settings.point_lights[light_index];
                light->position[0] = (float)light_index;
                light->position[1] = 2.0f;
                light->position[2] = 3.0f;
                light->color[0] = light->color[1] = light->color[2] = 1.0f;
                light->intensity = 4.0f;
                light->range = 10.0f;
            }
        }
        CHECK(gcl_scene_settings_set(scene, &scene_settings,
                                    error, sizeof(error)));
        updated = gcl_scene_project_to_json(scene, lighting_json,
                                            error, sizeof(error));
        CHECK(updated != NULL);
        reloaded = gcl_scene_load_project_json(updated, error, sizeof(error));
        CHECK(reloaded != NULL);
        gcl_scene_settings_get(reloaded, &scene_settings);
        CHECK(scene_settings.point_light_count == GCL_SCENE_MAX_POINT_LIGHTS);
        CHECK(scene_settings.point_lights[
            GCL_SCENE_MAX_POINT_LIGHTS - 1].position[0] ==
            (float)(GCL_SCENE_MAX_POINT_LIGHTS - 1));
        gcl_scene_destroy(reloaded);
        reloaded = NULL;
        scene_settings.point_light_count = GCL_SCENE_MAX_POINT_LIGHTS + 1;
        error[0] = '\0';
        CHECK(!gcl_scene_settings_set(scene, &scene_settings,
                                     error, sizeof(error)));
        CHECK(error[0] != '\0');

        free(updated);
    }

    snprintf(path, sizeof(path), "_temp/tests/scene-roundtrip-%ld.gcdata",
             (long)test_process_id());
    file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fwrite(valid_project_json, 1, strlen(valid_project_json), file) ==
          strlen(valid_project_json));
    CHECK(fclose(file) == 0);
    reloaded = gcl_scene_load_project_file(path, error, sizeof(error));
    CHECK(reloaded != NULL);
    CHECK(gcl_scene_save_project_file(reloaded, path, error, sizeof(error)));
    gcl_scene_destroy(reloaded);
    reloaded = gcl_scene_load_project_file(path, error, sizeof(error));
    CHECK(reloaded != NULL);
    CHECK(gcl_scene_entity_count(reloaded) == 1);
    gcl_scene_destroy(reloaded);
    CHECK(remove(path) == 0);

    {
        GclScene *button_scene = gcl_scene_load_project_json(
            valid_project_json, error, sizeof(error));
        GclUiButton button;
        CHECK(button_scene != NULL);
        CHECK(gcl_scene_entity_find(button_scene, "crate-01", &entity));
        memset(&button, 0, sizeof(button));
        button.width = 160.0f;
        button.height = 48.0f;
        button.font_size = 20;
        button.text_color = 0xFFFFFFFFu;
        snprintf(button.text, sizeof(button.text), "%s", "Go");
        button.on_press_action = GCL_UI_BUTTON_ACTION_CALL_GCSF;
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "scripts/menu.gcsf");
        CHECK(gcl_scene_ui_button_set(button_scene, entity, &button,
                                      error, sizeof(error)));
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "scripts/menu.gcsf\"; rm -rf ~; echo \"");
        CHECK(!gcl_scene_ui_button_set(button_scene, entity, &button,
                                       error, sizeof(error)));
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "../outside.gcsf");
        CHECK(!gcl_scene_ui_button_set(button_scene, entity, &button,
                                       error, sizeof(error)));
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "/abs/menu.gcsf");
        CHECK(!gcl_scene_ui_button_set(button_scene, entity, &button,
                                       error, sizeof(error)));
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "$(reboot).gcsf");
        CHECK(!gcl_scene_ui_button_set(button_scene, entity, &button,
                                       error, sizeof(error)));
        button.on_press_action = GCL_UI_BUTTON_ACTION_CHANGE_SCENE;
        snprintf(button.on_press_target, sizeof(button.on_press_target),
                 "%s", "Level 2");
        CHECK(gcl_scene_ui_button_set(button_scene, entity, &button,
                                      error, sizeof(error)));
        gcl_scene_destroy(button_scene);
    }

    {
        GclScene *api_scene = gcl_scene_load_project_json(
            valid_project_json, error, sizeof(error));
        GclEntity api_entity;
        GclEntity other_entity;
        GclTransform identity;
        CHECK(api_scene != NULL);
        CHECK(gcl_scene_entity_find(api_scene, "crate-01", &api_entity));

        /* Visibility */
        CHECK(gcl_scene_entity_visible(api_scene, api_entity) == 1);
        CHECK(gcl_scene_entity_visible_set(api_scene, api_entity, 0,
                                           error, sizeof(error)));
        CHECK(gcl_scene_entity_visible(api_scene, api_entity) == 0);
        CHECK(!gcl_scene_entity_visible_set(api_scene, api_entity, 2,
                                            error, sizeof(error)));
        CHECK(gcl_scene_entity_visible(api_scene, api_entity) == 0);
        CHECK(gcl_scene_entity_visible_set(api_scene, api_entity, 1,
                                           error, sizeof(error)));

        /* Rename */
        memset(&identity, 0, sizeof(identity));
        identity.scale[0] = identity.scale[1] = identity.scale[2] = 1.0f;
        CHECK(gcl_scene_entity_create(api_scene, "other-02", &identity,
                                      NULL, &other_entity,
                                      error, sizeof(error)));
        CHECK(gcl_scene_entity_rename(api_scene, api_entity, "crate-02",
                                      error, sizeof(error)));
        CHECK(gcl_scene_entity_find(api_scene, "crate-02", &api_entity));
        CHECK(!gcl_scene_entity_find(api_scene, "crate-01", &api_entity));
        CHECK(gcl_scene_entity_rename(api_scene, api_entity, "crate-02",
                                      error, sizeof(error)));
        CHECK(!gcl_scene_entity_rename(api_scene, other_entity, "crate-02",
                                       error, sizeof(error)));
        CHECK(!gcl_scene_entity_rename(api_scene, other_entity, "",
                                       error, sizeof(error)));

        /* UI image set/get/remove */
        {
            GclUiImage image;
            GclUiImage out_image;
            int has_image = 0;
            memset(&image, 0, sizeof(image));
            image.x = 10.0f;
            image.y = 20.0f;
            image.width = 64.0f;
            image.height = 32.0f;
            image.anchor = 4;
            image.tint = 0xFF112233u;
            image.scale = 2.0f;
            snprintf(image.asset, sizeof(image.asset), "%s",
                     "assets/icon.png");
            CHECK(gcl_scene_ui_image_set(api_scene, api_entity, &image,
                                         error, sizeof(error)));
            CHECK(gcl_scene_ui_image_get(api_scene, api_entity, &out_image,
                                         &has_image, error, sizeof(error)));
            CHECK(has_image == 1);
            CHECK(out_image.x == 10.0f && out_image.y == 20.0f);
            CHECK(out_image.width == 64.0f && out_image.height == 32.0f);
            CHECK(out_image.scale == 2.0f);
            CHECK(strcmp(out_image.asset, "assets/icon.png") == 0);
            image.scale = 0.0f;
            CHECK(!gcl_scene_ui_image_set(api_scene, api_entity, &image,
                                          error, sizeof(error)));
            image.scale = 2.0f;
            snprintf(image.asset, sizeof(image.asset), "%s", "../x.png");
            CHECK(!gcl_scene_ui_image_set(api_scene, api_entity, &image,
                                          error, sizeof(error)));
            snprintf(image.asset, sizeof(image.asset), "%s",
                     "assets/icon.png");
            image.width = 0.0f;
            CHECK(!gcl_scene_ui_image_set(api_scene, api_entity, &image,
                                          error, sizeof(error)));
            image.width = 64.0f;
            CHECK(gcl_scene_ui_image_remove(api_scene, api_entity,
                                            error, sizeof(error)));
            has_image = 1;
            CHECK(gcl_scene_ui_image_get(api_scene, api_entity, &out_image,
                                         &has_image, error, sizeof(error)));
            CHECK(has_image == 0);
            /* Restore for the JSON round-trip below. */
            CHECK(gcl_scene_ui_image_set(api_scene, api_entity, &image,
                                         error, sizeof(error)));
        }

        /* Button remove */
        {
            GclUiButton button;
            int has_button = 0;
            memset(&button, 0, sizeof(button));
            button.width = 80.0f;
            button.height = 40.0f;
            button.font_size = 16;
            CHECK(gcl_scene_ui_button_set(api_scene, api_entity, &button,
                                          error, sizeof(error)));
            CHECK(gcl_scene_ui_button_remove(api_scene, api_entity,
                                             error, sizeof(error)));
            CHECK(gcl_scene_ui_button_get(api_scene, api_entity, NULL,
                                          &has_button,
                                          error, sizeof(error)));
            CHECK(has_button == 0);
        }

        /* Water set/get (needs an entity without static_model/terrain) */
        {
            GclWater water;
            GclWater out_water;
            int has_water = 0;
            memset(&water, 0, sizeof(water));
            snprintf(water.asset, sizeof(water.asset), "%s",
                     "assets/water.png");
            water.alpha = 0.5f;
            water.reflection = 0.25f;
            water.refraction = 0.75f;
            water.fresnel = 2.0f;
            water.wave_strength = 1.0f;
            water.wave_speed = 2.0f;
            water.wave_scale = 1.0f;
            water.foam = 0.5f;
            water.physics_enabled = 1;
            water.density = 1.0f;
            water.buoyancy = 1.0f;
            water.drag = 2.0f;
            water.swim_speed = 5.0f;
            CHECK(gcl_scene_water_set(api_scene, other_entity, &water,
                                      error, sizeof(error)));
            CHECK(gcl_scene_water_get(api_scene, other_entity, &out_water,
                                      &has_water, error, sizeof(error)));
            CHECK(has_water == 1);
            CHECK(out_water.alpha == 0.5f);
            CHECK(out_water.physics_enabled == 1);
            CHECK(out_water.swim_speed == 5.0f);
            water.alpha = 2.0f;
            CHECK(!gcl_scene_water_set(api_scene, other_entity, &water,
                                       error, sizeof(error)));
            water.alpha = 0.5f;
            /* api_entity still has a static model: water must be refused. */
            CHECK(!gcl_scene_water_set(api_scene, api_entity, &water,
                                       error, sizeof(error)));
        }

        CHECK(gcl_scene_entity_visible_set(api_scene, api_entity, 0,
                                           error, sizeof(error)));
        {
            char *api_json = gcl_scene_project_to_json(
                api_scene, valid_project_json, error, sizeof(error));
            GclScene *api_reloaded;
            GclUiImage out_image;
            GclWater out_water;
            int has_image = 0, has_water = 0;
            CHECK(api_json != NULL);
            api_reloaded = gcl_scene_load_project_json(
                api_json, error, sizeof(error));
            CHECK(api_reloaded != NULL);
            CHECK(gcl_scene_entity_find(api_reloaded, "crate-02",
                                        &api_entity));
            CHECK(gcl_scene_entity_visible(api_reloaded, api_entity) == 0);
            CHECK(gcl_scene_ui_image_get(api_reloaded, api_entity,
                                         &out_image, &has_image,
                                         error, sizeof(error)));
            CHECK(has_image == 1);
            CHECK(out_image.scale == 2.0f);
            CHECK(strcmp(out_image.asset, "assets/icon.png") == 0);
            CHECK(gcl_scene_entity_find(api_reloaded, "other-02",
                                        &other_entity));
            CHECK(gcl_scene_water_get(api_reloaded, other_entity,
                                      &out_water, &has_water,
                                      error, sizeof(error)));
            CHECK(has_water == 1);
            CHECK(out_water.alpha == 0.5f);
            CHECK(out_water.physics_enabled == 1);
            gcl_scene_destroy(api_reloaded);
            free(api_json);
        }
        gcl_scene_destroy(api_scene);
    }

    {
        GclScene *fps_scene = gcl_scene_load_project_json(
            valid_project_json, error, sizeof(error));
        GclEntity fps_entity;
        GclFpsPlayerSettings settings;
        CHECK(fps_scene != NULL);
        CHECK(gcl_scene_entity_find(fps_scene, "crate-01", &fps_entity));

        /* No FPS Player component yet: defaults, setters refuse. */
        CHECK(gcl_scene_fps_player_enabled(fps_scene, fps_entity) == 0);
        CHECK(gcl_scene_fps_player_camera_get(fps_scene, fps_entity) ==
              GCL_FPS_CAMERA_DEFAULT);
        gcl_scene_fps_player_settings_get(fps_scene, fps_entity, &settings);
        CHECK(settings.walk_speed == 5.0f);
        CHECK(settings.gravity == 9.8f);
        CHECK(settings.height == 1.8f);
        CHECK(!gcl_scene_fps_player_enabled_set(fps_scene, fps_entity, 1,
                                                error, sizeof(error)));
        CHECK(!gcl_scene_fps_player_camera_set(
            fps_scene, fps_entity, GCL_FPS_CAMERA_FIRST_PERSON,
            error, sizeof(error)));
        settings.walk_speed = 6.0f;
        CHECK(!gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                 &settings,
                                                 error, sizeof(error)));

        CHECK(gcl_scene_fps_player_set(fps_scene, fps_entity, 1,
                                       error, sizeof(error)));
        CHECK(gcl_scene_fps_player_enabled(fps_scene, fps_entity) == 1);
        CHECK(gcl_scene_fps_player_camera_get(fps_scene, fps_entity) ==
              GCL_FPS_CAMERA_FIRST_PERSON);

        CHECK(gcl_scene_fps_player_camera_set(
            fps_scene, fps_entity, GCL_FPS_CAMERA_ACTION_3D,
            error, sizeof(error)));
        CHECK(gcl_scene_fps_player_camera_get(fps_scene, fps_entity) ==
              GCL_FPS_CAMERA_ACTION_3D);
        CHECK(!gcl_scene_fps_player_camera_set(fps_scene, fps_entity, 3,
                                               error, sizeof(error)));
        CHECK(!gcl_scene_fps_player_camera_set(fps_scene, fps_entity, -1,
                                               error, sizeof(error)));
        CHECK(gcl_scene_fps_player_camera_get(fps_scene, fps_entity) ==
              GCL_FPS_CAMERA_ACTION_3D);

        /* Disabled component still exists but is not the active player. */
        CHECK(gcl_scene_fps_player_enabled_set(fps_scene, fps_entity, 0,
                                               error, sizeof(error)));
        CHECK(gcl_scene_fps_player_enabled(fps_scene, fps_entity) == 0);
        CHECK(gcl_scene_fps_player_component_find(fps_scene, &fps_entity,
                                                  NULL));
        CHECK(!gcl_scene_fps_player_find(fps_scene, &fps_entity, NULL));
        CHECK(gcl_scene_entity_find(fps_scene, "crate-01", &fps_entity));
        CHECK(gcl_scene_fps_player_enabled_set(fps_scene, fps_entity, 1,
                                               error, sizeof(error)));
        CHECK(!gcl_scene_fps_player_enabled_set(fps_scene, fps_entity, 2,
                                                error, sizeof(error)));
        CHECK(gcl_scene_fps_player_find(fps_scene, &fps_entity, NULL));
        CHECK(gcl_scene_entity_find(fps_scene, "crate-01", &fps_entity));

        /* Settings set/get and range validation */
        settings.walk_speed = 6.0f;
        settings.sprint_speed = 12.0f;
        settings.crouch_speed = 3.0f;
        settings.jump_speed = 7.0f;
        settings.gravity = 12.0f;
        settings.height = 2.2f;
        CHECK(gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                &settings,
                                                error, sizeof(error)));
        gcl_scene_fps_player_settings_get(fps_scene, fps_entity, &settings);
        CHECK(settings.sprint_speed == 12.0f);
        CHECK(settings.height == 2.2f);
        settings.walk_speed = -1.0f;
        CHECK(!gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                 &settings,
                                                 error, sizeof(error)));
        settings.walk_speed = 6.0f;
        settings.height = 0.1f;
        CHECK(!gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                 &settings,
                                                 error, sizeof(error)));
        settings.height = 2.2f;
        settings.gravity = 100.0f;
        CHECK(!gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                 &settings,
                                                 error, sizeof(error)));
        settings.gravity = 12.0f;
        CHECK(gcl_scene_fps_player_settings_set(fps_scene, fps_entity,
                                                &settings,
                                                error, sizeof(error)));

        {
            char *fps_json = gcl_scene_project_to_json(
                fps_scene, valid_project_json, error, sizeof(error));
            GclScene *fps_reloaded;
            GclFpsPlayerSettings loaded;
            CHECK(fps_json != NULL);
            fps_reloaded = gcl_scene_load_project_json(
                fps_json, error, sizeof(error));
            CHECK(fps_reloaded != NULL);
            CHECK(gcl_scene_entity_find(fps_reloaded, "crate-01",
                                        &fps_entity));
            CHECK(gcl_scene_fps_player_enabled(fps_reloaded, fps_entity) == 1);
            CHECK(gcl_scene_fps_player_camera_get(fps_reloaded, fps_entity) ==
                  GCL_FPS_CAMERA_ACTION_3D);
            gcl_scene_fps_player_settings_get(fps_reloaded, fps_entity,
                                              &loaded);
            CHECK(loaded.walk_speed == 6.0f);
            CHECK(loaded.gravity == 12.0f);
            gcl_scene_destroy(fps_reloaded);
            free(fps_json);
        }
        gcl_scene_destroy(fps_scene);
    }

    gcl_scene_destroy(scene);
    return 0;
}
