#ifndef GCL_SCENE_H
#define GCL_SCENE_H

#include "gcl_ecs.h"

#include <stddef.h>

typedef struct GclScene GclScene;

#define GCL_SCENE_MAX_POINT_LIGHTS 32
#define GCL_SCENE_MATERIAL_TEXTURE_CAPACITY 4096
#define GCL_SCENE_AUDIO_ASSET_CAPACITY 4096

typedef struct {
    float position[3];
    float color[3];
    float intensity;
    float range;
} GclScenePointLight;

typedef struct {
    float base_color[3];
    float metallic;
    float roughness;
    float emission_color[3];
    float emission_strength;
    char texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char normal_texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char metallic_texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char roughness_texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char emission_texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char ao_texture_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
} GclMeshMaterial;

typedef struct {
    char asset[GCL_SCENE_AUDIO_ASSET_CAPACITY];
    float volume;
    int loop;
} GclAudioSource;

/* Anchor values for 2D UI nodes. */
enum {
    GCL_UI_ANCHOR_TOP_LEFT     = 0,
    GCL_UI_ANCHOR_TOP_CENTER   = 1,
    GCL_UI_ANCHOR_TOP_RIGHT    = 2,
    GCL_UI_ANCHOR_MID_LEFT     = 3,
    GCL_UI_ANCHOR_MID_CENTER   = 4,
    GCL_UI_ANCHOR_MID_RIGHT    = 5,
    GCL_UI_ANCHOR_BOT_LEFT     = 6,
    GCL_UI_ANCHOR_BOT_CENTER   = 7,
    GCL_UI_ANCHOR_BOT_RIGHT    = 8,
    GCL_UI_ANCHOR_COUNT        = 9
};

/* Button on_press actions */
enum {
    GCL_UI_BUTTON_ACTION_NONE         = 0,
    GCL_UI_BUTTON_ACTION_CALL_GCSF    = 1,  /* on_press_target = .gcsf path   */
    GCL_UI_BUTTON_ACTION_CHANGE_SCENE = 2,  /* on_press_target = scene name   */
    GCL_UI_BUTTON_ACTION_COUNT        = 3
};

/*
 * Button — a 2D UI element rendered on the canvas.
 *
 * Position is in canvas pixels (before render-resolution scaling).
 * anchor controls which corner/edge the position is relative to.
 * Colors are RGBA packed as R | G<<8 | B<<16 | A<<24  (same as Raylib Color).
 */
typedef struct {
    float x, y;           /* canvas-space position                     */
    float width, height;  /* canvas-space size                         */
    int   anchor;         /* GCL_UI_ANCHOR_* value                     */
    unsigned int normal_color;    /* background color when idle          */
    unsigned int hover_color;     /* background color on hover           */
    unsigned int pressed_color;   /* background color when pressed       */
    unsigned int text_color;      /* label text color                    */
    int   font_size;              /* label font size in canvas pixels    */
    char  text[128];              /* button label                        */
    /* Signal */
    int   on_press_action;        /* GCL_UI_BUTTON_ACTION_*              */
    char  on_press_target[256];   /* .gcsf path or scene name            */
} GclUiButton;

/*
 * Image — a 2D UI element that draws a texture on the canvas.
 *
 * tint is RGBA packed. scale is a uniform multiplier applied to width/height.
 */
typedef struct {
    float x, y;           /* canvas-space position                     */
    float width, height;  /* canvas-space size (before scale)          */
    int   anchor;         /* GCL_UI_ANCHOR_* value                     */
    unsigned int tint;    /* RGBA packed color tint                    */
    float scale;          /* uniform scale multiplier (default 1.0)    */
    char  asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY]; /* texture asset */
} GclUiImage;

typedef struct {
    char asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    float alpha, reflection, refraction, fresnel;
    float wave_strength, wave_speed, wave_scale, foam;
    int physics_enabled;
    float density, buoyancy, drag, swim_speed;
} GclWater;

typedef struct {
    float walk_speed;
    float sprint_speed;
    float crouch_speed;
    float jump_speed;
    float gravity;
    float height;
} GclFpsPlayerSettings;

typedef struct {
    int source;
    char source_obj[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    float size;
    float height_scale;
    int seed;
} GclTerrain;

enum {
    GCL_TERRAIN_SOURCE_NONE = -1,
    GCL_TERRAIN_SOURCE_GENERATE = 0,
    GCL_TERRAIN_SOURCE_OBJ = 1
};

typedef struct {
    int ui_font_size;
    int lock_60_fps;
    int theme;
    int window_width;
    int window_height;
    int render_width;
    int render_height;
    char loading_title[128];
    char loading_background_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    char loading_tip[256];
} GclGameSettings;

enum {
    GCL_SKYBOX_NIGHT = 0,
    GCL_SKYBOX_DAY,
    GCL_SKYBOX_MORNING,
    GCL_SKYBOX_NOON,
    GCL_SKYBOX_EVENING,
    GCL_SKYBOX_MIDNIGHT,
    GCL_SKYBOX_DAWN,
    GCL_SKYBOX_SUNSET,
    GCL_SKYBOX_SUNRISE,
    GCL_SKYBOX_TWILIGHT,
    GCL_SKYBOX_CYCLE,
    GCL_SKYBOX_MODE_COUNT
};

typedef struct {
    float exposure;
    float ambient_intensity;
    float directional_direction[3];
    float directional_color[3];
    float directional_intensity;
    int shadows_enabled;
    int tone_mapping;
    size_t point_light_count;
    GclScenePointLight point_lights[GCL_SCENE_MAX_POINT_LIGHTS];
    char skybox_asset[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    int skybox_clouds_enabled;
    int skybox_stars_enabled;
    int skybox_day_cycle;
    float skybox_day_length_seconds;
    float skybox_cloud_speed;
} GclSceneSettings;

enum {
    GCL_PROJECT_THEME_DARK = 0,
    GCL_PROJECT_THEME_PURPLE = 1,
    GCL_PROJECT_THEME_ORANGE = 2,
    GCL_PROJECT_THEME_BLUE = 3
};

enum {
    GCL_TONE_MAPPING_REINHARD = 0,
    GCL_TONE_MAPPING_ACES = 1
};

enum {
    GCL_FPS_CAMERA_DEFAULT = 0,
    GCL_FPS_CAMERA_FIRST_PERSON = 1,
    GCL_FPS_CAMERA_ACTION_3D = 2
};

GclScene *gcl_scene_load_project_json(const char *project_json,
                                     char *error, size_t error_capacity);
GclScene *gcl_scene_load_project_file(const char *path,
                                      char *error, size_t error_capacity);
void gcl_scene_destroy(GclScene *scene);
void gcl_scene_game_settings_get(const GclScene *scene,
                                 GclGameSettings *out_settings);
int gcl_scene_game_settings_set(GclScene *scene,
                                const GclGameSettings *settings,
                                char *error, size_t error_capacity);
void gcl_scene_settings_get(const GclScene *scene,
                            GclSceneSettings *out_settings);
int gcl_scene_settings_set(GclScene *scene,
                           const GclSceneSettings *settings,
                           char *error, size_t error_capacity);

size_t gcl_scene_entity_count(const GclScene *scene);
int gcl_scene_entity_create(GclScene *scene, const char *stable_id,
                            const GclTransform *transform,
                            const char *static_model_asset,
                            GclEntity *out_entity,
                            char *error, size_t error_capacity);
int gcl_scene_entity_destroy(GclScene *scene, GclEntity entity,
                             char *error, size_t error_capacity);
int gcl_scene_fps_player_find(const GclScene *scene, GclEntity *out_entity,
                              const GclTransform **out_transform);
int gcl_scene_fps_player_component_find(const GclScene *scene,
                                        GclEntity *out_entity,
                                        const GclTransform **out_transform);
int gcl_scene_fps_player_enabled(const GclScene *scene, GclEntity entity);
int gcl_scene_fps_player_enabled_set(GclScene *scene, GclEntity entity,
                                     int enabled, char *error,
                                     size_t error_capacity);
int gcl_scene_fps_player_camera_get(const GclScene *scene, GclEntity entity);
int gcl_scene_fps_player_camera_set(GclScene *scene, GclEntity entity,
                                    int camera_mode, char *error,
                                    size_t error_capacity);
void gcl_scene_fps_player_settings_get(const GclScene *scene,
                                       GclEntity entity,
                                       GclFpsPlayerSettings *out_settings);
int gcl_scene_fps_player_settings_set(GclScene *scene,GclEntity entity,
                                      const GclFpsPlayerSettings *settings,
                                      char *error,size_t error_capacity);
int gcl_scene_fps_player_set(GclScene *scene, GclEntity entity, int enabled,
                             char *error, size_t error_capacity);
int gcl_scene_entity_find(const GclScene *scene, const char *stable_id,
                          GclEntity *out_entity);
int gcl_scene_entity_rename(GclScene *scene, GclEntity entity,
                            const char *stable_id,
                            char *error, size_t error_capacity);
int gcl_scene_entity_visible(const GclScene *scene, GclEntity entity);
int gcl_scene_entity_visible_set(GclScene *scene, GclEntity entity,
                                 int visible,
                                 char *error, size_t error_capacity);
int gcl_scene_entity_at(const GclScene *scene, size_t index,
                        const char **out_stable_id, GclEntity *out_entity,
                        const GclTransform **out_transform,
                        const char **out_static_model_asset);
int gcl_scene_render_asset_get(const GclScene *scene, GclEntity entity,
                               const char **out_asset);
int gcl_scene_transform_set(GclScene *scene, GclEntity entity,
                            const GclTransform *transform);
/* Pass NULL to remove the static_model component. */
int gcl_scene_static_model_set(GclScene *scene, GclEntity entity,
                               const char *asset,
                               char *error, size_t error_capacity);
int gcl_scene_mesh_material_get(const GclScene *scene, GclEntity entity,
                                GclMeshMaterial *out_material,
                                int *out_has_override,
                                char *error, size_t error_capacity);
int gcl_scene_mesh_material_set(GclScene *scene, GclEntity entity,
                                const GclMeshMaterial *material,
                                char *error, size_t error_capacity);
int gcl_scene_mesh_material_reset(GclScene *scene, GclEntity entity,
                                  char *error, size_t error_capacity);
int gcl_scene_audio_source_get(const GclScene *scene, GclEntity entity,
                               GclAudioSource *out_source,
                               int *out_has_source,
                               char *error, size_t error_capacity);
int gcl_scene_audio_source_set(GclScene *scene, GclEntity entity,
                               const GclAudioSource *source,
                               char *error, size_t error_capacity);
int gcl_scene_terrain_get(const GclScene *scene, GclEntity entity,
                          GclTerrain *out_terrain, int *out_has_terrain,
                          char *error, size_t error_capacity);
int gcl_scene_terrain_set(GclScene *scene, GclEntity entity,
                          const GclTerrain *terrain,
                          char *error, size_t error_capacity);
int gcl_scene_water_get(const GclScene *scene, GclEntity entity,
                        GclWater *out_water, int *out_has_water,
                        char *error, size_t error_capacity);
int gcl_scene_water_set(GclScene *scene, GclEntity entity,
                        const GclWater *water,
                        char *error, size_t error_capacity);

/* 2D UI components -------------------------------------------------------- */
int gcl_scene_ui_button_get(const GclScene *scene, GclEntity entity,
                             GclUiButton *out_button, int *out_has_button,
                             char *error, size_t error_capacity);
int gcl_scene_ui_button_set(GclScene *scene, GclEntity entity,
                             const GclUiButton *button,
                             char *error, size_t error_capacity);
int gcl_scene_ui_button_remove(GclScene *scene, GclEntity entity,
                                char *error, size_t error_capacity);

int gcl_scene_ui_image_get(const GclScene *scene, GclEntity entity,
                            GclUiImage *out_image, int *out_has_image,
                            char *error, size_t error_capacity);
int gcl_scene_ui_image_set(GclScene *scene, GclEntity entity,
                            const GclUiImage *image,
                            char *error, size_t error_capacity);
int gcl_scene_ui_image_remove(GclScene *scene, GclEntity entity,
                               char *error, size_t error_capacity);

char *gcl_scene_project_to_json(const GclScene *scene,
                                const char *existing_project_json,
                                char *error, size_t error_capacity);
int gcl_scene_save_project_file(const GclScene *scene, const char *path,
                                char *error, size_t error_capacity);

#endif
