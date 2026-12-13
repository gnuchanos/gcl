#include "gcl_scene.h"
#include "gcl_engine_ui.h"

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include "../Modules/gcl_sky_shared.h"
#include "../Modules/gcl_water_shader.h"
#include "../Modules/gcl_underwater_shader.h"

#include <float.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char *gcl_engine_native_dialog(int save, const char *initial_dir,
                                      int *dialog_available);

#ifdef _WIN32
#include <direct.h>
#define NOMINMAX
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define GCL_ENGINE_PATH_CAPACITY 4096
#define GCL_ENGINE_MAX_SCENES 64

typedef struct {
    GclEngineSceneTab tab;
    char path[GCL_ENGINE_PATH_CAPACITY];
    GclScene *scene;
} SceneDocument;

typedef struct {
    char *path;
    Model model;
    Matrix base_transform;
} ModelEntry;

typedef struct {
    char *path;
    Texture2D texture;
    int hdr_float;
} TextureEntry;

typedef struct {
    ModelEntry *entries;
    size_t count;
    size_t capacity;
    TextureEntry *textures;
    size_t texture_count;
    size_t texture_capacity;
    Shader outline_shader;
    int outline_thickness_location;
    Shader skybox_shader;
    int skybox_environment_enabled_location;
    int skybox_environment_hdr_location;
    int skybox_forward_location;
    int skybox_right_location;
    int skybox_up_location;
    int skybox_scale_location;
    int skybox_aspect_location;
    int skybox_exposure_location;
    int skybox_tone_mapping_location;
    int skybox_top_location;
    int skybox_horizon_location;
    int skybox_bottom_location;
    int skybox_sun_direction_location;
    int skybox_sun_color_location;
    int skybox_sun_params_location;
    int skybox_cloud_color_location;
    int skybox_cloud_shade_location;
    int skybox_cloud_params_location;
    int skybox_star_color_location;
    int skybox_star_params_location;
    int skybox_sky_params_location;
    int skybox_band_params_location;
    Shader lighting_shader;
    Shader water_shader;
    Shader underwater_shader;
    int underwater_res_location;
    int underwater_time_location;
    int underwater_shallow_location;
    int underwater_deep_location;
    int underwater_submerge_location;
    int underwater_camera_position_location;
    int underwater_camera_forward_location;
    int underwater_camera_right_location;
    int underwater_camera_up_location;
    int underwater_tan_half_location;
    int underwater_aspect_location;
    int underwater_surface_location;
    int underwater_amplitude_location;
    int underwater_frequency_location;
    int underwater_speed_location;
    int underwater_flip_location;
    int water_time_location;
    int water_view_position_location;
    int water_shallow_location;
    int water_deep_location;
    int water_wave_location;
    int water_surface_location;
    int water_foam_location;
    int water_environment_location;
    int water_has_environment_location;
    int water_environment_hdr_location;
    int water_environment_exposure_location;
    int water_environment_tone_mapping_location;
    int model_matrix_location;
    int normal_matrix_location;
    int camera_position_location;
    int ambient_intensity_location;
    int directional_direction_location;
    int directional_color_location;
    int directional_intensity_location;
    int exposure_location;
    int tone_mapping_location;
    int point_count_location;
    int point_positions_location;
    int point_colors_location;
    int point_intensities_location;
    int point_ranges_location;
    int material_base_color_location;
    int material_metallic_location;
    int material_roughness_location;
    int material_emission_color_location;
    int material_emission_strength_location;
    int material_has_normal_map_location;
    int material_has_metallic_map_location;
    int material_has_roughness_map_location;
    int material_has_emission_map_location;
    int material_has_ao_map_location;
} ModelCache;

static Matrix transform_matrix(const GclTransform *transform);
static int resolve_asset_path(const char *project_root,const char *asset,
                              char *out,size_t capacity);
static TextureEntry *texture_cache_load(ModelCache *cache,const char *path);
static float engine_sky_clamp01(float value);
static float engine_sky_star_visibility(float night);
static void engine_sky_colors(int preset,float day,float dawn,float top[3],
                              float horizon[3],float bottom[3],float sun[3]);

typedef struct {
    Vector3 target;
    float yaw;
    float pitch;
    float distance;
} EditorCamera;

typedef struct {
    GclTransform transform;
    float height;
    int controls_enabled;
    int camera_mode;
    float vertical_velocity;
    int grounded;
    int swimming;
    int water_present;
    float water_surface;
    float water_submerge;
    GclWater water;
    GclFpsPlayerSettings settings;
} FpsPlayer;

typedef struct {
    Music *tracks;
    size_t count;
    int audio_device_open;
} SceneAudioRuntime;

#define GCL_FPS_PLAYER_HEIGHT 1.8f
#define GCL_FPS_PLAYER_SPEED 5.0f
#define GCL_FPS_PLAYER_GRAVITY 9.8f
#define GCL_FPS_PLAYER_JUMP_SPEED 6.0f
#define GCL_FPS_PLAYER_RADIUS 0.3f
#define GCL_FPS_PLAYER_STEP_HEIGHT 0.4f
#define GCL_FPS_PLAYER_WALKABLE_NORMAL_Y 0.7071f

static const char selection_outline_vertex_shader[] =
    "#version 120\n"
    "attribute vec3 vertexPosition;\n"
    "attribute vec3 vertexNormal;\n"
    "uniform mat4 mvp;\n"
    "uniform float outlineThickness;\n"
    "void main() {\n"
    "    vec4 clipPosition = mvp*vec4(vertexPosition, 1.0);\n"
    "    vec3 normal = vertexNormal;\n"
    "    float normalLength = length(normal);\n"
    "    if (normalLength < 0.0001) normal = vec3(0.0, 1.0, 0.0);\n"
    "    else normal /= normalLength;\n"
    "    vec4 clipNormal = mvp*vec4(vertexPosition + normal, 1.0);\n"
    "    vec2 direction = vec2(0.0, 1.0);\n"
    "    if (abs(clipNormal.w) > 0.00001 && abs(clipPosition.w) > 0.00001)\n"
    "        direction = clipNormal.xy/clipNormal.w -\n"
    "                    clipPosition.xy/clipPosition.w;\n"
    "    float directionLength = length(direction);\n"
    "    if (directionLength > 0.00001) direction /= directionLength;\n"
    "    else direction = vec2(0.0, 1.0);\n"
    "    clipPosition.xy += direction*outlineThickness*clipPosition.w;\n"
    "    gl_Position = clipPosition;\n"
    "}\n";

static const char selection_outline_fragment_shader[] =
    "#version 120\n"
    "uniform vec4 colDiffuse;\n"
    "void main() {\n"
    "    if (gl_FrontFacing) discard;\n"
    "    gl_FragColor = colDiffuse;\n"
    "}\n";

static const char lighting_vertex_shader[] =
    "#version 120\n"
    "attribute vec3 vertexPosition;\n"
    "attribute vec2 vertexTexCoord;\n"
    "attribute vec3 vertexNormal;\n"
    "uniform mat4 mvp;\n"
    "uniform mat4 matModel;\n"
    "uniform mat4 matNormal;\n"
    "varying vec3 fragPosition;\n"
    "varying vec3 fragNormal;\n"
    "varying vec2 fragTexCoord;\n"
    "void main() {\n"
    "    vec4 worldPosition = matModel*vec4(vertexPosition, 1.0);\n"
    "    fragPosition = worldPosition.xyz;\n"
    "    fragNormal = mat3(matNormal)*vertexNormal;\n"
    "    fragTexCoord = vertexTexCoord;\n"
    "    gl_Position = mvp*vec4(vertexPosition, 1.0);\n"
    "}\n";

static const char lighting_fragment_shader[] =
    "#version 120\n"
    "#define MAX_POINT_LIGHTS 32\n"
    "uniform sampler2D texture0;\n"
    "uniform sampler2D texture1;\n"
    "uniform sampler2D texture2;\n"
    "uniform sampler2D texture3;\n"
    "uniform sampler2D texture4;\n"
    "uniform sampler2D texture5;\n"
    "uniform vec4 colDiffuse;\n"
    "uniform vec3 cameraPosition;\n"
    "uniform float ambientIntensity;\n"
    "uniform vec3 directionalDirection;\n"
    "uniform vec3 directionalColor;\n"
    "uniform float directionalIntensity;\n"
    "uniform float exposure;\n"
    "uniform int toneMapping;\n"
    "uniform int pointCount;\n"
    "uniform vec3 pointPositions[MAX_POINT_LIGHTS];\n"
    "uniform vec3 pointColors[MAX_POINT_LIGHTS];\n"
    "uniform float pointIntensities[MAX_POINT_LIGHTS];\n"
    "uniform float pointRanges[MAX_POINT_LIGHTS];\n"
    "uniform vec3 materialBaseColor;\n"
    "uniform float materialMetallic;\n"
    "uniform float materialRoughness;\n"
    "uniform vec3 materialEmissionColor;\n"
    "uniform float materialEmissionStrength;\n"
    "uniform int hasNormalMap;\n"
    "uniform int hasMetallicMap;\n"
    "uniform int hasRoughnessMap;\n"
    "uniform int hasEmissionMap;\n"
    "uniform int hasOcclusionMap;\n"
    "varying vec3 fragPosition;\n"
    "varying vec3 fragNormal;\n"
    "varying vec2 fragTexCoord;\n"
    "vec3 aces(vec3 x) {\n"
    "    return clamp((x*(2.51*x + 0.03))/(x*(2.43*x + 0.59) + 0.14),"
    "                 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec4 texel = texture2D(texture0, fragTexCoord)*colDiffuse;\n"
    "    vec3 n = normalize(fragNormal);\n"
    "    if (hasNormalMap != 0) {\n"
    "        vec3 dp1 = dFdx(fragPosition);\n"
    "        vec3 dp2 = dFdy(fragPosition);\n"
    "        vec2 duv1 = dFdx(fragTexCoord);\n"
    "        vec2 duv2 = dFdy(fragTexCoord);\n"
    "        vec3 tangent = normalize(dp1*duv2.y - dp2*duv1.y);\n"
    "        vec3 bitangent = normalize(-dp1*duv2.x + dp2*duv1.x);\n"
    "        vec3 mappedNormal = texture2D(texture2, fragTexCoord).xyz*2.0 - 1.0;\n"
    "        n = normalize(mat3(tangent, bitangent, n)*mappedNormal);\n"
    "    }\n"
    "    vec3 viewDirection = normalize(cameraPosition - fragPosition);\n"
    "    vec3 base = texel.rgb*materialBaseColor;\n"
    "    float metallicMap = hasMetallicMap != 0 ? texture2D(texture1, fragTexCoord).r : 1.0;\n"
    "    float roughnessMap = hasRoughnessMap != 0 ? texture2D(texture3, fragTexCoord).r : 1.0;\n"
    "    float metallic = clamp(materialMetallic*metallicMap, 0.0, 1.0);\n"
    "    float roughness = clamp(materialRoughness*roughnessMap, 0.04, 1.0);\n"
    "    float specularPower = mix(128.0, 4.0, roughness);\n"
    "    vec3 diffuseColor = base*(1.0 - metallic);\n"
    "    vec3 specularColor = mix(vec3(0.04), base, metallic);\n"
    "    float occlusion = hasOcclusionMap != 0 ? texture2D(texture4, fragTexCoord).r : 1.0;\n"
    "    vec3 color = diffuseColor*ambientIntensity*occlusion;\n"
    "    vec3 sunDirection = normalize(-directionalDirection);\n"
    "    float sunDiffuse = max(dot(n, sunDirection), 0.0);\n"
    "    vec3 sunHalf = normalize(sunDirection + viewDirection);\n"
    "    float sunSpecular = pow(max(dot(n, sunHalf), 0.0),"
    "                            specularPower)*(1.0 - roughness*0.5);\n"
    "    color += (diffuseColor*sunDiffuse + specularColor*sunSpecular)*"
    "             directionalColor*directionalIntensity;\n"
    "    for (int i = 0; i < MAX_POINT_LIGHTS; ++i) {\n"
    "        if (i >= pointCount) break;\n"
    "        vec3 delta = pointPositions[i] - fragPosition;\n"
    "        float distanceToLight = length(delta);\n"
    "        float range = max(pointRanges[i], 0.001);\n"
    "        float attenuation = max(1.0 - distanceToLight/range, 0.0);\n"
    "        attenuation *= attenuation;\n"
    "        vec3 lightDirection = normalize(delta);\n"
    "        float diffuse = max(dot(n, lightDirection), 0.0);\n"
    "        vec3 halfDirection = normalize(lightDirection + viewDirection);\n"
    "        float specular = pow(max(dot(n, halfDirection), 0.0),"
    "                             specularPower)*(1.0 - roughness*0.5);\n"
    "        color += (diffuseColor*diffuse + specularColor*specular)*pointColors[i]*"
    "                 pointIntensities[i]*attenuation;\n"
    "    }\n"
    "    vec3 emissionMap = hasEmissionMap != 0 ? texture2D(texture5, fragTexCoord).rgb : vec3(1.0);\n"
    "    color += materialEmissionColor*emissionMap*materialEmissionStrength;\n"
    "    color *= exposure;\n"
    "    if (toneMapping == 0) color = color/(vec3(1.0) + color);\n"
    "    else color = aces(color);\n"
    "    gl_FragColor = vec4(color, texel.a);\n"
    "}\n";

static const char skybox_vertex_shader[] =
    "#version 120\n"
    "attribute vec3 vertexPosition;\n"
    "uniform mat4 mvp;\n"
    "varying vec2 screenUv;\n"
    "void main() {\n"
    "    vec4 clipPosition = mvp*vec4(vertexPosition, 1.0);\n"
    "    screenUv = vec2(clipPosition.x/clipPosition.w*0.5 + 0.5,\n"
    "                    0.5 - clipPosition.y/clipPosition.w*0.5);\n"
    "    gl_Position = clipPosition;\n"
    "}\n";

static const char skybox_fragment_shader[] =
    "#version 120\n"
    "uniform sampler2D texture0;\n"
    "uniform int hasEnvironmentMap;\n"
    "uniform int environmentIsHDR;\n"
    "uniform vec3 cameraForward;\n"
    "uniform vec3 cameraRight;\n"
    "uniform vec3 cameraUp;\n"
    "uniform float cameraScale;\n"
    "uniform float screenAspect;\n"
    "uniform float exposure;\n"
    "uniform int toneMapping;\n"
    "varying vec2 screenUv;\n"
    GCL_SKY_FULL
    "vec3 aces(vec3 x) {\n"
    "    return clamp((x*(2.51*x + 0.03))/(x*(2.43*x + 0.59) + 0.14),"
    "                 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec2 screen = screenUv*2.0 - 1.0;\n"
    "    vec3 direction = normalize(cameraForward +"
    "        cameraRight*screen.x*screenAspect*cameraScale -"
    "        cameraUp*screen.y*cameraScale);\n"
    "    vec2 uv = vec2(atan(direction.x, -direction.z)*0.15915494 + 0.5,"
    "                  0.5 - asin(clamp(direction.y, -1.0, 1.0))*0.31830989);\n"
    "    vec3 color;\n"
    "    if (hasEnvironmentMap != 0) {\n"
    "        color = texture2D(texture0, uv).rgb*exposure;\n"
    "        if (environmentIsHDR != 0) {\n"
    "            if (toneMapping == 0) color = color/(vec3(1.0) + color);\n"
    "            else color = aces(color);\n"
    "        }\n"
    "    } else {\n"
    "        color = gclSkyColor(direction);\n"
    "    }\n"
    "    gl_FragColor = vec4(color, 1.0);\n"
    "}\n";

static int model_cache_init_outline_shader(ModelCache *cache) {
    cache->outline_shader = LoadShaderFromMemory(
        selection_outline_vertex_shader,
        selection_outline_fragment_shader);
    if (!IsShaderValid(cache->outline_shader)) {
        if (cache->outline_shader.locs) UnloadShader(cache->outline_shader);
        cache->outline_shader = (Shader){ 0 };
        return 0;
    }
    cache->outline_thickness_location =
        GetShaderLocation(cache->outline_shader, "outlineThickness");
    if (cache->outline_thickness_location < 0) {
        UnloadShader(cache->outline_shader);
        cache->outline_shader = (Shader){ 0 };
        return 0;
    }
    return 1;
}

static int model_cache_init_skybox_shader(ModelCache *cache) {
    cache->skybox_shader = LoadShaderFromMemory(
        skybox_vertex_shader, skybox_fragment_shader);
    if (!IsShaderValid(cache->skybox_shader)) {
        if (cache->skybox_shader.locs) UnloadShader(cache->skybox_shader);
        cache->skybox_shader = (Shader){ 0 };
        return 0;
    }
    cache->skybox_environment_enabled_location = GetShaderLocation(
        cache->skybox_shader, "hasEnvironmentMap");
    cache->skybox_environment_hdr_location = GetShaderLocation(
        cache->skybox_shader, "environmentIsHDR");
    cache->skybox_forward_location = GetShaderLocation(
        cache->skybox_shader, "cameraForward");
    cache->skybox_right_location = GetShaderLocation(
        cache->skybox_shader, "cameraRight");
    cache->skybox_up_location = GetShaderLocation(
        cache->skybox_shader, "cameraUp");
    cache->skybox_scale_location = GetShaderLocation(
        cache->skybox_shader, "cameraScale");
    cache->skybox_aspect_location = GetShaderLocation(
        cache->skybox_shader, "screenAspect");
    cache->skybox_exposure_location = GetShaderLocation(
        cache->skybox_shader, "exposure");
    cache->skybox_tone_mapping_location = GetShaderLocation(
        cache->skybox_shader, "toneMapping");
    cache->skybox_top_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_TOP);
    cache->skybox_horizon_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_HORIZON);
    cache->skybox_bottom_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_BOTTOM);
    cache->skybox_sun_direction_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_SUN_DIR);
    cache->skybox_sun_color_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_SUN_COLOR);
    cache->skybox_sun_params_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_SUN_PARAMS);
    cache->skybox_cloud_color_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_CLOUD_LIT);
    cache->skybox_cloud_shade_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_CLOUD_DARK);
    cache->skybox_cloud_params_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_CLOUD_P);
    cache->skybox_star_color_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_STAR_COLOR);
    cache->skybox_star_params_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_STAR_P);
    cache->skybox_sky_params_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_SKY_P);
    cache->skybox_band_params_location = GetShaderLocation(
        cache->skybox_shader, SKY_U_BAND_P);
    if (cache->skybox_environment_enabled_location < 0 ||
        cache->skybox_environment_hdr_location < 0 ||
        cache->skybox_forward_location < 0 ||
        cache->skybox_right_location < 0 ||
        cache->skybox_up_location < 0 ||
        cache->skybox_scale_location < 0 ||
        cache->skybox_aspect_location < 0 ||
        cache->skybox_exposure_location < 0 ||
        cache->skybox_tone_mapping_location < 0 ||
        cache->skybox_top_location < 0 ||
        cache->skybox_horizon_location < 0 ||
        cache->skybox_bottom_location < 0 ||
        cache->skybox_sun_direction_location < 0 ||
        cache->skybox_sun_color_location < 0 ||
        cache->skybox_sun_params_location < 0 ||
        cache->skybox_cloud_color_location < 0 ||
        cache->skybox_cloud_shade_location < 0 ||
        cache->skybox_cloud_params_location < 0 ||
        cache->skybox_star_color_location < 0 ||
        cache->skybox_star_params_location < 0 ||
        cache->skybox_sky_params_location < 0 ||
        cache->skybox_band_params_location < 0) {
        UnloadShader(cache->skybox_shader);
        cache->skybox_shader = (Shader){ 0 };
        return 0;
    }
    return 1;
}

static int model_cache_init_lighting_shader(ModelCache *cache) {
    cache->lighting_shader = LoadShaderFromMemory(
        lighting_vertex_shader, lighting_fragment_shader);
    if (!IsShaderValid(cache->lighting_shader)) {
        if (cache->lighting_shader.locs) UnloadShader(cache->lighting_shader);
        cache->lighting_shader = (Shader){ 0 };
        return 0;
    }
#define GCL_SHADER_LOCATION(field, name) \
    cache->field = GetShaderLocation(cache->lighting_shader, name)
    GCL_SHADER_LOCATION(model_matrix_location, "matModel");
    GCL_SHADER_LOCATION(normal_matrix_location, "matNormal");
    GCL_SHADER_LOCATION(camera_position_location, "cameraPosition");
    GCL_SHADER_LOCATION(ambient_intensity_location, "ambientIntensity");
    GCL_SHADER_LOCATION(directional_direction_location, "directionalDirection");
    GCL_SHADER_LOCATION(directional_color_location, "directionalColor");
    GCL_SHADER_LOCATION(directional_intensity_location, "directionalIntensity");
    GCL_SHADER_LOCATION(exposure_location, "exposure");
    GCL_SHADER_LOCATION(tone_mapping_location, "toneMapping");
    GCL_SHADER_LOCATION(point_count_location, "pointCount");
    GCL_SHADER_LOCATION(point_positions_location, "pointPositions[0]");
    GCL_SHADER_LOCATION(point_colors_location, "pointColors[0]");
    GCL_SHADER_LOCATION(point_intensities_location, "pointIntensities[0]");
    GCL_SHADER_LOCATION(point_ranges_location, "pointRanges[0]");
    GCL_SHADER_LOCATION(material_base_color_location, "materialBaseColor");
    GCL_SHADER_LOCATION(material_metallic_location, "materialMetallic");
    GCL_SHADER_LOCATION(material_roughness_location, "materialRoughness");
    GCL_SHADER_LOCATION(material_emission_color_location,
                        "materialEmissionColor");
    GCL_SHADER_LOCATION(material_emission_strength_location,
                        "materialEmissionStrength");
    GCL_SHADER_LOCATION(material_has_normal_map_location, "hasNormalMap");
    GCL_SHADER_LOCATION(material_has_metallic_map_location,
                        "hasMetallicMap");
    GCL_SHADER_LOCATION(material_has_roughness_map_location,
                        "hasRoughnessMap");
    GCL_SHADER_LOCATION(material_has_emission_map_location,
                        "hasEmissionMap");
    GCL_SHADER_LOCATION(material_has_ao_map_location, "hasOcclusionMap");
    cache->lighting_shader.locs[SHADER_LOC_MAP_METALNESS] =
        GetShaderLocation(cache->lighting_shader, "texture1");
    cache->lighting_shader.locs[SHADER_LOC_MAP_NORMAL] =
        GetShaderLocation(cache->lighting_shader, "texture2");
    cache->lighting_shader.locs[SHADER_LOC_MAP_ROUGHNESS] =
        GetShaderLocation(cache->lighting_shader, "texture3");
    cache->lighting_shader.locs[SHADER_LOC_MAP_OCCLUSION] =
        GetShaderLocation(cache->lighting_shader, "texture4");
    cache->lighting_shader.locs[SHADER_LOC_MAP_EMISSION] =
        GetShaderLocation(cache->lighting_shader, "texture5");
#undef GCL_SHADER_LOCATION
    if (cache->model_matrix_location < 0 ||
        cache->normal_matrix_location < 0 ||
        cache->camera_position_location < 0 ||
        cache->ambient_intensity_location < 0 ||
        cache->directional_direction_location < 0 ||
        cache->directional_color_location < 0 ||
        cache->directional_intensity_location < 0 ||
        cache->exposure_location < 0 || cache->tone_mapping_location < 0 ||
        cache->point_count_location < 0 ||
        cache->point_positions_location < 0 ||
        cache->point_colors_location < 0 ||
        cache->point_intensities_location < 0 ||
        cache->point_ranges_location < 0 ||
        cache->material_base_color_location < 0 ||
        cache->material_metallic_location < 0 ||
        cache->material_roughness_location < 0 ||
        cache->material_emission_color_location < 0 ||
        cache->material_emission_strength_location < 0 ||
        cache->material_has_normal_map_location < 0 ||
        cache->material_has_metallic_map_location < 0 ||
        cache->material_has_roughness_map_location < 0 ||
        cache->material_has_emission_map_location < 0 ||
        cache->material_has_ao_map_location < 0 ||
        cache->lighting_shader.locs[SHADER_LOC_MAP_METALNESS] < 0 ||
        cache->lighting_shader.locs[SHADER_LOC_MAP_NORMAL] < 0 ||
        cache->lighting_shader.locs[SHADER_LOC_MAP_ROUGHNESS] < 0 ||
        cache->lighting_shader.locs[SHADER_LOC_MAP_OCCLUSION] < 0 ||
        cache->lighting_shader.locs[SHADER_LOC_MAP_EMISSION] < 0) {
        UnloadShader(cache->lighting_shader);
        cache->lighting_shader = (Shader){ 0 };
        return 0;
    }
    return 1;
}

static int model_cache_init_water_shader(ModelCache *cache) {
    static const char vs[] = "#version 120\n" WATER_VERTEX_SRC;
    static const char fs[] = "#version 120\n" WATER_FRAGMENT_SRC;
    cache->water_shader = LoadShaderFromMemory(vs, fs);
    if (!IsShaderValid(cache->water_shader)) return 0;
    cache->water_shader.locs[SHADER_LOC_MATRIX_MVP] =
        GetShaderLocation(cache->water_shader, "mvp");
    cache->water_shader.locs[SHADER_LOC_MATRIX_MODEL] =
        GetShaderLocation(cache->water_shader, "matModel");
    cache->water_time_location = GetShaderLocation(cache->water_shader, WATER_U_TIME);
    cache->water_view_position_location = GetShaderLocation(cache->water_shader, WATER_U_VIEWPOS);
    cache->water_shallow_location = GetShaderLocation(cache->water_shader, WATER_U_SHALLOW);
    cache->water_deep_location = GetShaderLocation(cache->water_shader, WATER_U_DEEP);
    cache->water_wave_location = GetShaderLocation(cache->water_shader, WATER_U_WAVE);
    cache->water_surface_location = GetShaderLocation(cache->water_shader, WATER_U_SURF);
    cache->water_foam_location = GetShaderLocation(cache->water_shader, WATER_U_FOAM);
    cache->water_environment_location=GetShaderLocation(cache->water_shader,WATER_U_ENVIRONMENT);
    /* DrawMesh binds material map 0 on texture unit 0. Keep the skybox
       environment sampler there instead of relying on the optional BRDF
       material slot (unit 10), which is unavailable on some GL drivers. */
    cache->water_shader.locs[SHADER_LOC_MAP_DIFFUSE]=
        cache->water_environment_location;
    cache->water_has_environment_location=GetShaderLocation(cache->water_shader,WATER_U_HAS_ENVIRONMENT);
    cache->water_environment_hdr_location=GetShaderLocation(cache->water_shader,WATER_U_ENVIRONMENT_HDR);
    cache->water_environment_exposure_location=GetShaderLocation(cache->water_shader,WATER_U_EXPOSURE);
    cache->water_environment_tone_mapping_location=GetShaderLocation(cache->water_shader,WATER_U_TONE_MAPPING);
    return cache->water_time_location >= 0 && cache->water_view_position_location >= 0 &&
        cache->water_shallow_location >= 0 && cache->water_deep_location >= 0 &&
        cache->water_wave_location >= 0 && cache->water_surface_location >= 0 &&
        cache->water_foam_location >= 0&&cache->water_environment_location>=0&&
        cache->water_has_environment_location>=0&&cache->water_environment_hdr_location>=0&&
        cache->water_environment_exposure_location>=0&&
        cache->water_environment_tone_mapping_location>=0;
}

static int model_cache_init_underwater_shader(ModelCache *cache) {
    static const char vs[] = "#version 120\n" UNDERWATER_VERTEX_SRC;
    static const char fs[] = "#version 120\n" UNDERWATER_FRAGMENT_SRC;
    cache->underwater_shader=LoadShaderFromMemory(vs,fs);
    if(!IsShaderValid(cache->underwater_shader))return 0;
    cache->underwater_shader.locs[SHADER_LOC_MATRIX_MVP]=
        GetShaderLocation(cache->underwater_shader,"mvp");
#define UW_LOC(field,name) cache->field=GetShaderLocation(cache->underwater_shader,name)
    UW_LOC(underwater_res_location,UW_U_RES);
    UW_LOC(underwater_time_location,UW_U_TIME);
    UW_LOC(underwater_shallow_location,UW_U_SHALLOW);
    UW_LOC(underwater_deep_location,UW_U_DEEP);
    UW_LOC(underwater_submerge_location,UW_U_SUBMERGE);
    UW_LOC(underwater_camera_position_location,UW_U_CAMPOS);
    UW_LOC(underwater_camera_forward_location,UW_U_CAMFWD);
    UW_LOC(underwater_camera_right_location,UW_U_CAMRIGHT);
    UW_LOC(underwater_camera_up_location,UW_U_CAMUP);
    UW_LOC(underwater_tan_half_location,UW_U_TANHALF);
    UW_LOC(underwater_aspect_location,UW_U_ASPECT);
    UW_LOC(underwater_surface_location,UW_U_SURFACEY);
    UW_LOC(underwater_amplitude_location,UW_U_AMP);
    UW_LOC(underwater_frequency_location,UW_U_FREQ);
    UW_LOC(underwater_speed_location,UW_U_SPEED);
    UW_LOC(underwater_flip_location,UW_U_FLIP);
#undef UW_LOC
    if(cache->underwater_res_location<0||cache->underwater_time_location<0||
       cache->underwater_shallow_location<0||cache->underwater_deep_location<0||
       cache->underwater_submerge_location<0||
       cache->underwater_camera_position_location<0||
       cache->underwater_camera_forward_location<0||
       cache->underwater_camera_right_location<0||
       cache->underwater_camera_up_location<0||
       cache->underwater_tan_half_location<0||
       cache->underwater_aspect_location<0||cache->underwater_surface_location<0||
       cache->underwater_amplitude_location<0||
       cache->underwater_frequency_location<0||cache->underwater_speed_location<0||
       cache->underwater_flip_location<0){
        UnloadShader(cache->underwater_shader);
        cache->underwater_shader=(Shader){0};
        return 0;
    }
    return 1;
}

static void model_cache_clear_assets(ModelCache *cache) {
    size_t i;
    if (!cache) return;
    for (i = 0; i < cache->count; ++i) {
        UnloadModel(cache->entries[i].model);
        free(cache->entries[i].path);
    }
    for (i = 0; i < cache->texture_count; ++i) {
        UnloadTexture(cache->textures[i].texture);
        free(cache->textures[i].path);
    }
    free(cache->entries);
    free(cache->textures);
    cache->entries = NULL;
    cache->count = 0;
    cache->capacity = 0;
    cache->textures = NULL;
    cache->texture_count = 0;
    cache->texture_capacity = 0;
}

static void model_cache_destroy(ModelCache *cache) {
    if (!cache) return;
    model_cache_clear_assets(cache);
    if (IsShaderValid(cache->outline_shader))
        UnloadShader(cache->outline_shader);
    if (IsShaderValid(cache->skybox_shader))
        UnloadShader(cache->skybox_shader);
    if (IsShaderValid(cache->lighting_shader))
        UnloadShader(cache->lighting_shader);
    if (IsShaderValid(cache->water_shader))
        UnloadShader(cache->water_shader);
    if (IsShaderValid(cache->underwater_shader))
        UnloadShader(cache->underwater_shader);
    memset(cache, 0, sizeof(*cache));
}

static int draw_water_model(ModelCache *cache,const char *root,
                            const ModelEntry *entry,
                            const GclTransform *transform,const GclWater *water,
                            Vector3 camera_position,const GclSceneSettings *scene) {
    Model instance=entry->model;
    float time=(float)GetTime();
    float wave[4]={0.16f*water->wave_strength,
        (float)(2.0*PI/4.0)*water->wave_scale,water->wave_speed,
        0.55f*water->wave_strength};
    float surface[4]={water->alpha,water->reflection,water->refraction,water->fresnel};
    float foam[4]={water->foam,0.10f,0.0f,0.0f};
    float shallow[3]={0.16f,0.42f,0.50f},deep[3]={0.03f,0.12f,0.22f};
    float top[3],horizon[3],bottom[3],sun_color[3],sun_dir[3];
    float sun_params[4],cloud_color[3],cloud_shade[3],cloud_params[4];
    float star_color[3],star_params[4],sky_params[4],band_params[4];
    float phase,elevation,day,dawn,night,star_visibility,cloud_time;
    float phase_elevation[GCL_SKYBOX_MODE_COUNT]={
        0.0f,0.5f,0.28f,0.5f,0.72f,0.0f,0.26f,0.74f,0.26f,0.78f,0.5f};
    TextureEntry *environment=NULL;
    char environment_path[GCL_ENGINE_PATH_CAPACITY];
    int has_environment=0,environment_hdr=0,tone_mapping=scene->tone_mapping;
    int i;
    if(!IsShaderValid(cache->water_shader))return 0;
    if(scene->skybox_day_cycle==GCL_SKYBOX_CYCLE)
        phase=fmodf(0.5f+time/scene->skybox_day_length_seconds,1.0f);
    else phase=phase_elevation[scene->skybox_day_cycle];
    elevation=-cosf(phase*2.0f*(float)PI);
    day=engine_sky_clamp01((elevation+0.22f)/(0.35f+0.22f));
    dawn=engine_sky_clamp01(1.0f-fabsf(elevation)/0.35f);
    night=1.0f-day;
    star_visibility=engine_sky_star_visibility(night);
    cloud_time=fmodf(time*scene->skybox_cloud_speed,1000.0f);
    engine_sky_colors(scene->skybox_day_cycle,day,dawn,top,horizon,bottom,sun_color);
    memcpy(cloud_color,horizon,sizeof(cloud_color));
    memcpy(cloud_shade,bottom,sizeof(cloud_shade));
    memcpy(star_color,sun_color,sizeof(star_color));
    {
        float azimuth=(90.0f+(phase-0.25f)*360.0f)*(float)PI/180.0f;
        float elevation_radians=elevation*(float)PI*0.5f;
        sun_dir[0]=sinf(azimuth)*cosf(elevation_radians);
        sun_dir[1]=sinf(elevation_radians);
        sun_dir[2]=cosf(azimuth)*cosf(elevation_radians);
    }
    sun_params[0]=cosf(1.4f*(float)PI/360.0f);
    sun_params[1]=cosf(2.8f*(float)PI/180.0f);
    sun_params[2]=0.45f;sun_params[3]=night;
    cloud_params[0]=0.42f;cloud_params[1]=0.22f;cloud_params[2]=3.0f;
    cloud_params[3]=scene->skybox_clouds_enabled?0.45f:0.0f;
    star_params[0]=time;star_params[1]=60.0f;
    star_params[2]=scene->skybox_stars_enabled?star_visibility:0.0f;
    star_params[3]=2.0f;
    sky_params[0]=phase*1000.0f;sky_params[1]=1.0f;
    sky_params[2]=cloud_time;sky_params[3]=0.30f;
    band_params[0]=scene->skybox_stars_enabled?0.55f:0.0f;
    band_params[1]=26.0f;band_params[2]=0.0f;band_params[3]=0.22f;
    if(scene->skybox_asset[0]&&
       resolve_asset_path(root,scene->skybox_asset,environment_path,
                          sizeof(environment_path)))
        environment=texture_cache_load(cache,environment_path);
    if(environment){has_environment=1;environment_hdr=environment->hdr_float;}
    instance.transform=MatrixMultiply(entry->base_transform,transform_matrix(transform));
    SetShaderValue(cache->water_shader,cache->water_time_location,&time,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->water_shader,cache->water_view_position_location,&camera_position,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->water_shader,cache->water_shallow_location,shallow,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->water_shader,cache->water_deep_location,deep,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->water_shader,cache->water_wave_location,wave,SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->water_shader,cache->water_surface_location,surface,SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->water_shader,cache->water_foam_location,foam,SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->water_shader,cache->water_has_environment_location,
                   &has_environment,SHADER_UNIFORM_INT);
    SetShaderValue(cache->water_shader,cache->water_environment_hdr_location,
                   &environment_hdr,SHADER_UNIFORM_INT);
    SetShaderValue(cache->water_shader,cache->water_environment_exposure_location,
                   &scene->exposure,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->water_shader,cache->water_environment_tone_mapping_location,
                   &tone_mapping,SHADER_UNIFORM_INT);
#define WATER_SKY(name,value,type) SetShaderValue(cache->water_shader,GetShaderLocation(cache->water_shader,name),value,type)
    WATER_SKY(SKY_U_TOP,top,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_HORIZON,horizon,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_BOTTOM,bottom,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_SUN_DIR,sun_dir,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_SUN_COLOR,sun_color,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_SUN_PARAMS,sun_params,SHADER_UNIFORM_VEC4);
    WATER_SKY(SKY_U_CLOUD_LIT,cloud_color,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_CLOUD_DARK,cloud_shade,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_CLOUD_P,cloud_params,SHADER_UNIFORM_VEC4);
    WATER_SKY(SKY_U_STAR_COLOR,star_color,SHADER_UNIFORM_VEC3);
    WATER_SKY(SKY_U_STAR_P,star_params,SHADER_UNIFORM_VEC4);
    WATER_SKY(SKY_U_SKY_P,sky_params,SHADER_UNIFORM_VEC4);
    WATER_SKY(SKY_U_BAND_P,band_params,SHADER_UNIFORM_VEC4);
#undef WATER_SKY
    rlDrawRenderBatchActive();
    BeginBlendMode(BLEND_ALPHA);
    rlDisableBackfaceCulling();
    for(i=0;i<instance.meshCount;i++){
        int material_index=instance.meshMaterial[i];
        if(material_index<0||material_index>=instance.materialCount)continue;
        Material material=instance.materials[material_index];
        material.shader=cache->water_shader;
        material.maps[MATERIAL_MAP_DIFFUSE].color=WHITE;
        if(environment)
            material.maps[MATERIAL_MAP_DIFFUSE].texture=environment->texture;
        DrawMesh(instance.meshes[i],material,instance.transform);
    }
    rlEnableBackfaceCulling();
    EndBlendMode();
    return 1;
}

static int project_directory(const char *project_file, char *out,
                             size_t capacity) {
    const char *forward;
    const char *backward;
    const char *separator;
    size_t length;
    if (!project_file || !project_file[0] || !out || capacity == 0) return 0;
    forward = strrchr(project_file, '/');
    backward = strrchr(project_file, '\\');
    separator = forward;
    if (!separator || (backward && backward > separator)) separator = backward;
    if (!separator) {
        if (capacity < 2) return 0;
        out[0] = '.';
        out[1] = '\0';
        return 1;
    }
    length = (size_t)(separator - project_file);
    if (length == 0) length = 1;
    if (length + 1 > capacity) return 0;
    memcpy(out, project_file, length);
    out[length] = '\0';
    return 1;
}

static int is_builtin_model_asset(const char *asset) {
    return asset &&
        (strcmp(asset, "builtin/cube") == 0 ||
         strcmp(asset, "builtin/sphere") == 0 ||
         strcmp(asset, "builtin/cylinder") == 0 ||
         strcmp(asset, "builtin/plane") == 0 ||
         strcmp(asset, "builtin/cone") == 0 ||
         strcmp(asset, "builtin/terrain") == 0 ||
         strncmp(asset, "builtin/terrain:", 16) == 0);
}

static int resolve_asset_path(const char *project_root, const char *asset,
                              char *out, size_t capacity) {
    int length;
    if (!project_root || !asset || !asset[0] || !out || capacity == 0) return 0;
    if (is_builtin_model_asset(asset)) {
        length = snprintf(out, capacity, "%s", asset);
        return length >= 0 && (size_t)length < capacity;
    }
    length = snprintf(out, capacity, "%s/%s", project_root, asset);
    return length >= 0 && (size_t)length < capacity;
}

static void stop_scene_audio(SceneAudioRuntime *runtime) {
    size_t i;
    if (!runtime) return;
    for (i = 0; i < runtime->count; ++i) {
        if (IsMusicValid(runtime->tracks[i])) {
            StopMusicStream(runtime->tracks[i]);
            UnloadMusicStream(runtime->tracks[i]);
        }
    }
    free(runtime->tracks);
    runtime->tracks = NULL;
    runtime->count = 0;
    if (runtime->audio_device_open && IsAudioDeviceReady())
        CloseAudioDevice();
    runtime->audio_device_open = 0;
}

static int start_scene_audio(const GclScene *scene, const char *root,
                             SceneAudioRuntime *runtime, char *error,
                             size_t error_capacity) {
    size_t i;
    size_t source_count = 0;
    if (error && error_capacity) error[0] = '\0';
    stop_scene_audio(runtime);
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        GclAudioSource source;
        int has_source = 0;
        if (gcl_scene_entity_at(scene, i, NULL, &entity, NULL, NULL) &&
            gcl_scene_audio_source_get(scene, entity, &source,
                &has_source, error, error_capacity) && has_source)
            source_count++;
    }
    if (source_count == 0) return 1;
    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        snprintf(error, error_capacity, "could not initialize audio device");
        return 0;
    }
    runtime->audio_device_open = 1;
    runtime->tracks = (Music *)calloc(source_count, sizeof(*runtime->tracks));
    if (!runtime->tracks) {
        snprintf(error, error_capacity, "out of memory while starting audio");
        stop_scene_audio(runtime);
        return 0;
    }
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        GclAudioSource source;
        int has_source = 0;
        char path[GCL_ENGINE_PATH_CAPACITY];
        Music music;
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, NULL, NULL) ||
            !gcl_scene_audio_source_get(scene, entity, &source,
                &has_source, error, error_capacity) || !has_source)
            continue;
        if (!resolve_asset_path(root, source.asset, path, sizeof(path))) {
            snprintf(error, error_capacity,
                     "audio asset path is too long: '%s'", source.asset);
            stop_scene_audio(runtime);
            return 0;
        }
        music = LoadMusicStream(path);
        if (!IsMusicValid(music)) {
            snprintf(error, error_capacity,
                     "could not load audio asset '%s'", source.asset);
            if (IsMusicValid(music)) UnloadMusicStream(music);
            stop_scene_audio(runtime);
            return 0;
        }
        music.looping = source.loop != 0;
        SetMusicVolume(music, source.volume);
        PlayMusicStream(music);
        runtime->tracks[runtime->count++] = music;
    }
    return 1;
}

static void update_scene_audio(SceneAudioRuntime *runtime) {
    size_t i;
    if (!runtime) return;
    for (i = 0; i < runtime->count; ++i)
        UpdateMusicStream(runtime->tracks[i]);
}

static int ensure_assets_directory(const char *root, char *out,
                                   size_t capacity) {
    int length = snprintf(out, capacity, "%s/assets", root);
    if (length < 0 || (size_t)length >= capacity) return 0;
    if (!DirectoryExists(out) && MakeDirectory(out) != 0 &&
        !DirectoryExists(out))
        return 0;
    return 1;
}

static int import_asset_file(const char *source_path,
                             const char *destination_path) {
    FILE *source;
    FILE *destination;
    unsigned char buffer[16384];
    size_t count;
    int ok = 1;
    if (FileExists(destination_path)) return 0;
    source = fopen(source_path, "rb");
    if (!source) return 0;
    destination = fopen(destination_path, "wb");
    if (!destination) {
        fclose(source);
        return 0;
    }
    while ((count = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        if (fwrite(buffer, 1, count, destination) != count) {
            ok = 0;
            break;
        }
    }
    if (ferror(source)) ok = 0;
    if (fclose(source) != 0) ok = 0;
    if (fclose(destination) != 0) ok = 0;
    if (!ok) remove(destination_path);
    return ok;
}

static int engine_asset_supported(const char *path) {
    static const char *extensions[] = {
        ".obj", ".gltf", ".glb", ".iqm", ".m3d", ".vox", ".ply",
        ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".qoi", ".dds",
        ".hdr", ".wav", ".ogg", ".mp3", ".flac", ".xm", ".mod"
    };
    size_t i;
    for (i = 0; i < sizeof(extensions)/sizeof(extensions[0]); ++i)
        if (IsFileExtension(path, extensions[i])) return 1;
    return 0;
}

static ModelEntry *model_cache_find(ModelCache *cache, const char *path) {
    size_t i;
    for (i = 0; i < cache->count; ++i) {
        if (strcmp(cache->entries[i].path, path) == 0)
            return &cache->entries[i];
    }
    return NULL;
}

static float terrain_height_sample(float x, float z, float height_scale, int seed) {
    float phase = (float)seed * 0.13f;
    float h = sinf(x * 0.18f + phase) * 1.2f + cosf(z * 0.22f - phase * 0.7f) * 0.9f +
              sinf((x + z) * 0.08f + phase * 0.3f) * 1.6f;
    float dist = sqrtf(x * x + z * z);
    float flatten = dist < 4.0f ? (1.0f - dist / 4.0f) : 0.0f;
    h *= (1.0f - flatten);
    return h * height_scale;
}

static void terrain_parse_params(const char *path, float *out_size,
                                 float *out_height_scale, int *out_seed) {
    float size = 50.0f;
    float height_scale = 1.0f;
    int seed = 0;
    if (path && strncmp(path, "builtin/terrain:", 16) == 0) {
        sscanf(path + 16, "%f:%f:%d", &size, &height_scale, &seed);
    }
    if (!isfinite(size) || size < 5.0f) size = 5.0f;
    if (size > 500.0f) size = 500.0f;
    if (!isfinite(height_scale) || height_scale < 0.0f) height_scale = 0.0f;
    if (height_scale > 20.0f) height_scale = 20.0f;
    if (seed < -1000000) seed = -1000000;
    if (seed > 1000000) seed = 1000000;
    *out_size = size;
    *out_height_scale = height_scale;
    *out_seed = seed;
}

static Mesh gen_mesh_terrain_default(const char *key) {
    /* Default procedural terrain. Deterministic from (size,height_scale,seed).
     * Parametric one-shot bake/export is handled by the editor bake action. */
    const int segments = 64;
    float size = 50.0f;
    float height_scale = 1.0f;
    int seed = 0;
    const int verts_per_side = segments + 1;
    const int vertex_count = verts_per_side * verts_per_side;
    const int triangle_count = segments * segments * 2;
    Mesh mesh = { 0 };
    Vector3 *positions;
    Vector3 *normals;
    Vector2 *texcoords;
    unsigned short *indices;
    int x;
    int z;
    int vi = 0;
    int ii = 0;

    terrain_parse_params(key, &size, &height_scale, &seed);

    positions = (Vector3 *)MemAlloc((unsigned int)vertex_count * sizeof(Vector3));
    normals = (Vector3 *)MemAlloc((unsigned int)vertex_count * sizeof(Vector3));
    texcoords = (Vector2 *)MemAlloc((unsigned int)vertex_count * sizeof(Vector2));
    indices = (unsigned short *)MemAlloc((unsigned int)triangle_count * 3 * sizeof(unsigned short));
    if (!positions || !normals || !texcoords || !indices) {
        if (positions) MemFree(positions);
        if (normals) MemFree(normals);
        if (texcoords) MemFree(texcoords);
        if (indices) MemFree(indices);
        return mesh;
    }

    for (z = 0; z <= segments; ++z) {
        for (x = 0; x <= segments; ++x) {
            float u = (float)x / (float)segments;
            float v = (float)z / (float)segments;
            float px = (u - 0.5f) * size;
            float pz = (v - 0.5f) * size;
            float h = terrain_height_sample(px, pz, height_scale, seed);
            positions[vi].x = px;
            positions[vi].y = h;
            positions[vi].z = pz;
            texcoords[vi].x = u * 8.0f;
            texcoords[vi].y = v * 8.0f;
            normals[vi] = (Vector3){ 0.0f, 0.0f, 0.0f };
            vi++;
        }
    }

    /* Compute smooth normals from triangle faces. */
    for (z = 0; z < segments; ++z) {
        for (x = 0; x < segments; ++x) {
            unsigned short i0 = (unsigned short)(z * verts_per_side + x);
            unsigned short i1 = (unsigned short)(i0 + 1);
            unsigned short i2 = (unsigned short)(i0 + verts_per_side);
            unsigned short i3 = (unsigned short)(i2 + 1);
            Vector3 p0 = positions[i0];
            Vector3 p1 = positions[i1];
            Vector3 p2 = positions[i2];
            Vector3 p3 = positions[i3];
            Vector3 n1 = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(p2, p0), Vector3Subtract(p1, p0)));
            Vector3 n2 = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(p1, p3), Vector3Subtract(p2, p3)));
            normals[i0] = Vector3Add(normals[i0], n1);
            normals[i1] = Vector3Add(normals[i1], n1);
            normals[i1] = Vector3Add(normals[i1], n2);
            normals[i2] = Vector3Add(normals[i2], n1);
            normals[i2] = Vector3Add(normals[i2], n2);
            normals[i3] = Vector3Add(normals[i3], n2);
            indices[ii++] = i0; indices[ii++] = i2; indices[ii++] = i1;
            indices[ii++] = i1; indices[ii++] = i2; indices[ii++] = i3;
        }
    }
    for (vi = 0; vi < vertex_count; ++vi)
        normals[vi] = Vector3Normalize(normals[vi]);

    mesh.vertexCount = vertex_count;
    mesh.triangleCount = triangle_count;
    mesh.vertices = (float *)positions;
    mesh.normals = (float *)normals;
    mesh.texcoords = (float *)texcoords;
    mesh.indices = indices;
    /* LoadModelFromMesh uploads the mesh; keep CPU data owned by Raylib. */
    return mesh;
}

static ModelEntry *model_cache_load(ModelCache *cache, const char *path) {
    ModelEntry *entry;
    Model model;
    char *path_copy;
    if (!cache || !path || !path[0]) return NULL;
    entry = model_cache_find(cache, path);
    if (entry) return entry;

    if (strcmp(path, "builtin/cube") == 0)
        model = LoadModelFromMesh(GenMeshCube(1.0f, 1.0f, 1.0f));
    else if (strcmp(path, "builtin/sphere") == 0)
        model = LoadModelFromMesh(GenMeshSphere(0.5f, 16, 24));
    else if (strcmp(path, "builtin/cylinder") == 0)
        model = LoadModelFromMesh(GenMeshCylinder(0.5f, 1.0f, 24));
    else if (strcmp(path, "builtin/plane") == 0)
        model = LoadModelFromMesh(GenMeshPlane(1.0f, 1.0f, 1, 1));
    else if (strcmp(path, "builtin/cone") == 0)
        model = LoadModelFromMesh(GenMeshCone(0.5f, 1.0f, 24));
    else if (strcmp(path, "builtin/terrain") == 0 ||
             strncmp(path, "builtin/terrain:", 16) == 0)
        model = LoadModelFromMesh(gen_mesh_terrain_default(path));
    else if (strncmp(path, "builtin/", 8) == 0) {
        fprintf(stderr, "gcl-engine: unsupported built-in model '%s'\n", path);
        return NULL;
    } else {
        model = LoadModel(path);
    }
    if (!IsModelValid(model)) {
        if (model.meshCount > 0) UnloadModel(model);
        fprintf(stderr, "gcl-engine: failed to load static model '%s'\n", path);
        return NULL;
    }
    path_copy = (char *)malloc(strlen(path) + 1);
    if (!path_copy) {
        UnloadModel(model);
        fprintf(stderr, "gcl-engine: out of memory while caching '%s'\n", path);
        return NULL;
    }
    strcpy(path_copy, path);
    if (cache->count == cache->capacity) {
        size_t next = cache->capacity ? cache->capacity * 2 : 16;
        ModelEntry *grown;
        if (next < cache->capacity || next > SIZE_MAX / sizeof(*grown)) {
            free(path_copy);
            UnloadModel(model);
            fprintf(stderr, "gcl-engine: model cache is too large\n");
            return NULL;
        }
        grown = (ModelEntry *)realloc(cache->entries, next * sizeof(*grown));
        if (!grown) {
            free(path_copy);
            UnloadModel(model);
            fprintf(stderr, "gcl-engine: out of memory while growing model cache\n");
            return NULL;
        }
        cache->entries = grown;
        cache->capacity = next;
    }
    entry = &cache->entries[cache->count++];
    entry->path = path_copy;
    entry->model = model;
    entry->base_transform = model.transform;
    return entry;
}

static unsigned char hdr_channel_to_byte(float value) {
    if (!isfinite(value) || value < 0.0f) value = 0.0f;
    value = value/(1.0f + value);
    return (unsigned char)lrintf(fminf(value, 1.0f)*255.0f);
}

static int texture_image_make_uploadable(Image *image, int *hdr_float,
                                         const char *path) {
    unsigned int gl_internal_format;
    unsigned int gl_format;
    unsigned int gl_type;
    int channels;
    size_t pixel_count;
    const float *source;
    Color *destination_pixels;
    Image fallback;
    size_t i;
    *hdr_float = image->format == PIXELFORMAT_UNCOMPRESSED_R32G32B32 ||
        image->format == PIXELFORMAT_UNCOMPRESSED_R32G32B32A32;
    if (!*hdr_float) return 1;
    rlGetGlTextureFormats(image->format, &gl_internal_format, &gl_format,
                          &gl_type);
    if (gl_internal_format != 0) return 1;

    channels = image->format == PIXELFORMAT_UNCOMPRESSED_R32G32B32 ? 3 : 4;
    if ((size_t)image->width > SIZE_MAX/(size_t)image->height ||
        (size_t)image->width*(size_t)image->height >
            SIZE_MAX/(size_t)channels/sizeof(*source)) {
        fprintf(stderr, "gcl-engine: HDR image is too large to convert '%s'\n",
                path);
        return 0;
    }
    pixel_count = (size_t)image->width*(size_t)image->height;
    fallback = GenImageColor(image->width, image->height,
                             (Color){ 0, 0, 0, 255 });
    if (!fallback.data) {
        fprintf(stderr, "gcl-engine: could not create HDR fallback for '%s'\n",
                path);
        return 0;
    }
    source = (const float *)image->data;
    destination_pixels = (Color *)fallback.data;
    for (i = 0; i < pixel_count; ++i) {
        destination_pixels[i].r = hdr_channel_to_byte(source[i*channels]);
        destination_pixels[i].g = hdr_channel_to_byte(source[i*channels + 1]);
        destination_pixels[i].b = hdr_channel_to_byte(source[i*channels + 2]);
        destination_pixels[i].a = 255;
    }
    UnloadImage(*image);
    *image = fallback;
    *hdr_float = 0;
    fprintf(stderr,
            "gcl-engine: float HDR textures are unsupported; using a tone-mapped fallback for '%s'\n",
            path);
    return 1;
}

static TextureEntry *texture_cache_load(ModelCache *cache, const char *path) {
    TextureEntry *entry;
    Image image;
    Texture2D texture;
    char *path_copy;
    size_t i;
    int hdr_float;
    if (!cache || !path || !path[0]) return NULL;
    for (i = 0; i < cache->texture_count; ++i) {
        if (strcmp(cache->textures[i].path, path) == 0)
            return &cache->textures[i];
    }

    image = LoadImage(path);
    if (!image.data || image.width <= 0 || image.height <= 0) {
        UnloadImage(image);
        fprintf(stderr, "gcl-engine: failed to load texture '%s'\n", path);
        return NULL;
    }
    if (!texture_image_make_uploadable(&image, &hdr_float, path)) {
        UnloadImage(image);
        return NULL;
    }
    texture = LoadTextureFromImage(image);
    UnloadImage(image);
    if (!IsTextureValid(texture)) {
        if (texture.id > 0) UnloadTexture(texture);
        fprintf(stderr, "gcl-engine: failed to upload texture '%s'\n", path);
        return NULL;
    }
    SetTextureFilter(texture, hdr_float ? TEXTURE_FILTER_POINT
                                        : TEXTURE_FILTER_BILINEAR);
    path_copy = (char *)malloc(strlen(path) + 1);
    if (!path_copy) {
        UnloadTexture(texture);
        fprintf(stderr, "gcl-engine: out of memory while caching texture '%s'\n",
                path);
        return NULL;
    }
    strcpy(path_copy, path);
    if (cache->texture_count == cache->texture_capacity) {
        size_t next = cache->texture_capacity
            ? cache->texture_capacity * 2 : 8;
        TextureEntry *grown;
        if (next < cache->texture_capacity ||
            next > SIZE_MAX / sizeof(*grown)) {
            free(path_copy);
            UnloadTexture(texture);
            fprintf(stderr, "gcl-engine: texture cache is too large\n");
            return NULL;
        }
        grown = (TextureEntry *)realloc(cache->textures,
                                        next * sizeof(*grown));
        if (!grown) {
            free(path_copy);
            UnloadTexture(texture);
            fprintf(stderr, "gcl-engine: out of memory while caching texture\n");
            return NULL;
        }
        cache->textures = grown;
        cache->texture_capacity = next;
    }
    entry = &cache->textures[cache->texture_count++];
    entry->path = path_copy;
    entry->texture = texture;
    entry->hdr_float = hdr_float;
    return entry;
}

#define GCL_ENGINE_SKY_RGB(R, G, B) \
    { (R)/255.0f, (G)/255.0f, (B)/255.0f }

static const float engine_sky_palette[GCL_SKYBOX_MODE_COUNT][4][3] = {
    { {0, 0, 0}, {0, 0, 0}, GCL_ENGINE_SKY_RGB(8, 12, 34),
      GCL_ENGINE_SKY_RGB(18, 26, 58) },
    { GCL_ENGINE_SKY_RGB(74, 144, 226),
      GCL_ENGINE_SKY_RGB(168, 212, 246), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(104, 164, 232),
      GCL_ENGINE_SKY_RGB(226, 206, 178), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(58, 132, 222),
      GCL_ENGINE_SKY_RGB(190, 224, 248), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(92, 116, 186),
      GCL_ENGINE_SKY_RGB(246, 168, 114), {0, 0, 0}, {0, 0, 0} },
    { {0, 0, 0}, {0, 0, 0}, GCL_ENGINE_SKY_RGB(4, 6, 22),
      GCL_ENGINE_SKY_RGB(12, 18, 44) },
    { GCL_ENGINE_SKY_RGB(126, 140, 208),
      GCL_ENGINE_SKY_RGB(244, 198, 154), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(118, 108, 190),
      GCL_ENGINE_SKY_RGB(250, 158, 100), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(122, 152, 220),
      GCL_ENGINE_SKY_RGB(248, 190, 142), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(62, 70, 132),
      GCL_ENGINE_SKY_RGB(244, 148, 104), {0, 0, 0}, {0, 0, 0} },
    { GCL_ENGINE_SKY_RGB(74, 144, 226),
      GCL_ENGINE_SKY_RGB(168, 212, 246), GCL_ENGINE_SKY_RGB(8, 12, 34),
      GCL_ENGINE_SKY_RGB(18, 26, 58) }
};

static void engine_sky_palette_row(int preset, int row, float out[3]) {
    const float *source = engine_sky_palette[preset][row];
    if (source[0] == 0.0f && source[1] == 0.0f && source[2] == 0.0f)
        source = engine_sky_palette[preset][row < 2 ? row + 2 : row - 2];
    memcpy(out, source, sizeof(float)*3);
}

static float engine_sky_clamp01(float value) {
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
}

static float engine_sky_star_visibility(float night) {
    float value = engine_sky_clamp01((night - 0.62f)/0.28f);
    return value*value*(3.0f - 2.0f*value);
}

static void engine_sky_colors(int preset, float day, float dawn,
                              float top[3], float horizon[3],
                              float bottom[3], float sun[3]) {
    static const float dusk[3] = GCL_ENGINE_SKY_RGB(255, 136, 56);
    static const float sun_day[3] = GCL_ENGINE_SKY_RGB(255, 251, 238);
    static const float sun_night[3] = GCL_ENGINE_SKY_RGB(214, 224, 246);
    float lit_top[3];
    float lit_horizon[3];
    float dark_top[3];
    float dark_horizon[3];
    size_t i;
    engine_sky_palette_row(preset, 0, lit_top);
    engine_sky_palette_row(preset, 1, lit_horizon);
    engine_sky_palette_row(preset, 2, dark_top);
    engine_sky_palette_row(preset, 3, dark_horizon);
    for (i = 0; i < 3; ++i) {
        float dark_to_lit = dark_horizon[i] +
            (lit_horizon[i] - dark_horizon[i])*day;
        top[i] = dark_top[i] + (lit_top[i] - dark_top[i])*day;
        horizon[i] = engine_sky_clamp01(
            dark_to_lit + dusk[i]*dawn*0.55f);
        bottom[i] = horizon[i]*0.72f;
        sun[i] = (day > 0.5f ? sun_day[i] : sun_night[i]) +
            (dusk[i] - (day > 0.5f ? sun_day[i] : sun_night[i]))*
            dawn*0.75f;
    }
}

static int draw_skybox_background(const GclScene *scene, const char *root,
                                  ModelCache *cache, Camera3D camera,
                                  int width, int height) {
    GclSceneSettings settings;
    TextureEntry *environment = NULL;
    Vector3 forward;
    Vector3 right;
    Vector3 up;
    float camera_scale;
    float aspect;
    float time;
    float phase;
    float elevation;
    float day;
    float dawn;
    float night;
    float star_visibility;
    float cloud_time;
    float phase_elevation[GCL_SKYBOX_MODE_COUNT] = {
        0.0f, 0.5f, 0.28f, 0.5f, 0.72f, 0.0f, 0.26f, 0.74f,
        0.26f, 0.78f, 0.5f
    };
    float sky_top[3];
    float sky_horizon[3];
    float sky_bottom[3];
    float sun_direction[3] = { 0.18f, 0.72f, 0.67f };
    float sun_color[3];
    float sun_params[4];
    float cloud_color[3];
    float cloud_shade[3];
    float cloud_params[4];
    float star_color[3];
    float star_params[4];
    float sky_params[4];
    float band_params[4];
    int has_environment;
    int environment_is_hdr;
    int tone_mapping;
    char path[GCL_ENGINE_PATH_CAPACITY];
    gcl_scene_settings_get(scene, &settings);
    time = (float)GetTime();
    has_environment = settings.skybox_asset[0] != '\0';
    if (has_environment) {
        if (!resolve_asset_path(root, settings.skybox_asset, path,
                                sizeof(path))) {
            fprintf(stderr, "gcl-engine: skybox path is too long: '%s'\n",
                    settings.skybox_asset);
            return 0;
        }
        environment = texture_cache_load(cache, path);
        if (!environment) return 0;
    }
    forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    right = Vector3Normalize(Vector3CrossProduct(forward, camera.up));
    up = Vector3Normalize(Vector3CrossProduct(right, forward));
    camera_scale = tanf(camera.fovy*(float)PI/360.0f);
    aspect = height > 0 ? (float)width/(float)height : 1.0f;
    environment_is_hdr = environment ? environment->hdr_float : 0;
    tone_mapping = settings.tone_mapping;
    if (settings.skybox_day_cycle == GCL_SKYBOX_CYCLE) {
        phase = fmodf(0.5f + time/settings.skybox_day_length_seconds, 1.0f);
    } else {
        phase = phase_elevation[settings.skybox_day_cycle];
    }
    elevation = -cosf(phase*2.0f*(float)PI);
    day = engine_sky_clamp01((elevation + 0.22f)/(0.35f + 0.22f));
    dawn = engine_sky_clamp01(1.0f - fabsf(elevation)/0.35f);
    night = 1.0f - day;
    star_visibility = engine_sky_star_visibility(night);
    cloud_time = fmodf(time*settings.skybox_cloud_speed, 1000.0f);
    engine_sky_colors(settings.skybox_day_cycle, day, dawn, sky_top,
                       sky_horizon, sky_bottom, sun_color);
    memcpy(cloud_color, sky_horizon, sizeof(cloud_color));
    memcpy(cloud_shade, sky_bottom, sizeof(cloud_shade));
    memcpy(star_color, sun_color, sizeof(star_color));
    {
        float elevation_radians = elevation*(float)PI*0.5f;
        float azimuth = (90.0f + (phase - 0.25f)*360.0f)*
            (float)PI/180.0f;
        sun_direction[0] = sinf(azimuth)*cosf(elevation_radians);
        sun_direction[1] = sinf(elevation_radians);
        sun_direction[2] = cosf(azimuth)*cosf(elevation_radians);
    }
    sun_params[0] = cosf(1.4f*(float)PI/360.0f);
    sun_params[1] = cosf(2.8f*(float)PI/180.0f);
    sun_params[2] = 0.45f;
    sun_params[3] = night;
    cloud_params[0] = 0.42f;
    cloud_params[1] = 0.22f;
    cloud_params[2] = 3.0f;
    cloud_params[3] = settings.skybox_clouds_enabled ? 0.45f : 0.0f;
    star_params[0] = time;
    star_params[1] = 60.0f;
    star_params[2] = settings.skybox_stars_enabled ? star_visibility : 0.0f;
    star_params[3] = 2.0f;
    sky_params[0] = phase*1000.0f;
    sky_params[1] = 1.0f;
    sky_params[2] = cloud_time;
    sky_params[3] = 0.30f;
    band_params[0] = settings.skybox_stars_enabled ? 0.55f : 0.0f;
    band_params[1] = 26.0f;
    band_params[2] = 0.0f;
    band_params[3] = 0.22f;
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_environment_enabled_location,
                   &has_environment, SHADER_UNIFORM_INT);
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_environment_hdr_location,
                   &environment_is_hdr, SHADER_UNIFORM_INT);
    SetShaderValue(cache->skybox_shader, cache->skybox_forward_location,
                   &forward, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_right_location,
                   &right, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_up_location,
                   &up, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_scale_location,
                   &camera_scale, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->skybox_shader, cache->skybox_aspect_location,
                   &aspect, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->skybox_shader, cache->skybox_exposure_location,
                   &settings.exposure, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_tone_mapping_location,
                   &tone_mapping, SHADER_UNIFORM_INT);
    SetShaderValue(cache->skybox_shader, cache->skybox_top_location,
                   sky_top, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_horizon_location,
                   sky_horizon, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_bottom_location,
                   sky_bottom, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_sun_direction_location, sun_direction,
                   SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_sun_color_location,
                   sun_color, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_sun_params_location,
                   sun_params, SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->skybox_shader, cache->skybox_cloud_color_location,
                   cloud_color, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_cloud_shade_location, cloud_shade,
                   SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader,
                   cache->skybox_cloud_params_location, cloud_params,
                   SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->skybox_shader, cache->skybox_star_color_location,
                   star_color, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->skybox_shader, cache->skybox_star_params_location,
                   star_params, SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->skybox_shader, cache->skybox_sky_params_location,
                   sky_params, SHADER_UNIFORM_VEC4);
    SetShaderValue(cache->skybox_shader, cache->skybox_band_params_location,
                   band_params, SHADER_UNIFORM_VEC4);
    BeginShaderMode(cache->skybox_shader);
    if (environment) {
        Rectangle source = {
            0.0f, 0.0f, (float)environment->texture.width,
            (float)environment->texture.height
        };
        Rectangle destination = { 0.0f, 0.0f, (float)width, (float)height };
        DrawTexturePro(environment->texture, source, destination,
                       (Vector2){ 0.0f, 0.0f }, 0.0f, WHITE);
    } else {
        DrawRectangle(0, 0, width, height, WHITE);
    }
    EndShaderMode();
    return 1;
}

static Matrix transform_matrix(const GclTransform *transform) {
    const float degrees_to_radians = (float)(PI / 180.0);
    Matrix scale = MatrixScale(transform->scale[0], transform->scale[1],
                               transform->scale[2]);
    Matrix rotation = MatrixRotateXYZ((Vector3) {
        transform->rotation_degrees[0] * degrees_to_radians,
        transform->rotation_degrees[1] * degrees_to_radians,
        transform->rotation_degrees[2] * degrees_to_radians
    });
    Matrix translation = MatrixTranslate(transform->position[0],
                                         transform->position[1],
                                         transform->position[2]);
    return MatrixMultiply(MatrixMultiply(scale, rotation), translation);
}

static int preload_scene_models(const GclScene *scene, const char *root,
                                ModelCache *cache, char *error,
                                size_t error_capacity) {
    size_t i;
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !root || !cache) {
        if (error && error_capacity)
            snprintf(error, error_capacity,
                     "invalid scene model preload arguments");
        return 0;
    }
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        const char *asset;
        char path[GCL_ENGINE_PATH_CAPACITY];
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, NULL, NULL) ||
            !gcl_scene_render_asset_get(scene, entity, &asset)) {
            if (error && error_capacity)
                snprintf(error, error_capacity,
                         "invalid scene entity at index %zu", i);
            return 0;
        }
        if (!asset) continue;
        if (!resolve_asset_path(root, asset, path, sizeof(path))) {
            if (error && error_capacity)
                snprintf(error, error_capacity,
                         "model path is too long: '%s'", asset);
            return 0;
        }
        if (!model_cache_load(cache, path)) {
            if (error && error_capacity)
                snprintf(error, error_capacity,
                         "could not load scene model '%s'", asset);
            return 0;
        }
    }
    return 1;
}

static int draw_scene(const GclScene *scene, const char *root,
                      ModelCache *cache, Vector3 camera_position) {
    GclSceneSettings settings;
    float point_positions[GCL_SCENE_MAX_POINT_LIGHTS * 3];
    float point_colors[GCL_SCENE_MAX_POINT_LIGHTS * 3];
    float point_intensities[GCL_SCENE_MAX_POINT_LIGHTS];
    float point_ranges[GCL_SCENE_MAX_POINT_LIGHTS];
    int point_count;
    int tone_mapping;
    size_t light_index;
    size_t i;
    gcl_scene_settings_get(scene, &settings);
    point_count = (int)settings.point_light_count;
    tone_mapping = settings.tone_mapping;
    for (light_index = 0; light_index < settings.point_light_count;
         ++light_index) {
        const GclScenePointLight *light = &settings.point_lights[light_index];
        size_t axis;
        point_intensities[light_index] = light->intensity;
        point_ranges[light_index] = light->range;
        for (axis = 0; axis < 3; ++axis) {
            point_positions[light_index*3 + axis] = light->position[axis];
            point_colors[light_index*3 + axis] = light->color[axis];
        }
    }
    SetShaderValue(cache->lighting_shader, cache->camera_position_location,
                   &camera_position, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->lighting_shader, cache->ambient_intensity_location,
                   &settings.ambient_intensity, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->lighting_shader,
                   cache->directional_direction_location,
                   settings.directional_direction, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->lighting_shader, cache->directional_color_location,
                   settings.directional_color, SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->lighting_shader,
                   cache->directional_intensity_location,
                   &settings.directional_intensity, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->lighting_shader, cache->exposure_location,
                   &settings.exposure, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->lighting_shader, cache->tone_mapping_location,
                   &tone_mapping, SHADER_UNIFORM_INT);
    SetShaderValue(cache->lighting_shader, cache->point_count_location,
                   &point_count, SHADER_UNIFORM_INT);
    if (point_count > 0) {
        SetShaderValueV(cache->lighting_shader,
                        cache->point_positions_location, point_positions,
                        SHADER_UNIFORM_VEC3, point_count);
        SetShaderValueV(cache->lighting_shader,
                        cache->point_colors_location, point_colors,
                        SHADER_UNIFORM_VEC3, point_count);
        SetShaderValueV(cache->lighting_shader,
                        cache->point_intensities_location, point_intensities,
                        SHADER_UNIFORM_FLOAT, point_count);
        SetShaderValueV(cache->lighting_shader,
                        cache->point_ranges_location, point_ranges,
                        SHADER_UNIFORM_FLOAT, point_count);
    }
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        const char *asset;
        const GclTransform *transform;
        GclWater water;
        int has_water = 0;
        char path[GCL_ENGINE_PATH_CAPACITY];
        char material_error[256];
        char texture_path[GCL_ENGINE_PATH_CAPACITY];
        GclMeshMaterial mesh_material;
        ModelEntry *entry;
        TextureEntry *texture_override = NULL;
        TextureEntry *normal_override = NULL;
        TextureEntry *metallic_override = NULL;
        TextureEntry *roughness_override = NULL;
        TextureEntry *emission_override = NULL;
        TextureEntry *ao_override = NULL;
        Model instance;
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, &transform, NULL) ||
            !gcl_scene_render_asset_get(scene, entity, &asset))
            continue;
        if (!gcl_scene_entity_visible(scene, entity)) continue;
        if (!asset) continue;
        if (!gcl_scene_water_get(scene, entity, &water, &has_water,
                                 material_error, sizeof(material_error)))
            continue;
        if (has_water) continue;
        if (!gcl_scene_mesh_material_get(scene, entity, &mesh_material,
                                         NULL, material_error,
                                         sizeof(material_error))) {
            fprintf(stderr, "gcl-engine: %s\n", material_error);
            continue;
        }
        if (!resolve_asset_path(root, asset, path, sizeof(path))) {
            fprintf(stderr, "gcl-engine: invalid model asset path '%s'\n",
                    asset);
            continue;
        }
        entry = model_cache_load(cache, path);
        if (!entry) continue;
        if (mesh_material.texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.texture_asset,
                                    texture_path, sizeof(texture_path))) {
                fprintf(stderr, "gcl-engine: texture path is too long: '%s'\n",
                        mesh_material.texture_asset);
                continue;
            }
            texture_override = texture_cache_load(cache, texture_path);
            if (!texture_override) continue;
        }
        if (mesh_material.normal_texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.normal_texture_asset,
                                    texture_path, sizeof(texture_path)))
                continue;
            normal_override = texture_cache_load(cache, texture_path);
            if (!normal_override) continue;
        }
        if (mesh_material.metallic_texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.metallic_texture_asset,
                                    texture_path, sizeof(texture_path)))
                continue;
            metallic_override = texture_cache_load(cache, texture_path);
            if (!metallic_override) continue;
        }
        if (mesh_material.roughness_texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.roughness_texture_asset,
                                    texture_path, sizeof(texture_path)))
                continue;
            roughness_override = texture_cache_load(cache, texture_path);
            if (!roughness_override) continue;
        }
        if (mesh_material.emission_texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.emission_texture_asset,
                                    texture_path, sizeof(texture_path)))
                continue;
            emission_override = texture_cache_load(cache, texture_path);
            if (!emission_override) continue;
        }
        if (mesh_material.ao_texture_asset[0]) {
            if (!resolve_asset_path(root, mesh_material.ao_texture_asset,
                                    texture_path, sizeof(texture_path)))
                continue;
            ao_override = texture_cache_load(cache, texture_path);
            if (!ao_override) continue;
        }
        instance = entry->model;
        instance.transform = MatrixMultiply(entry->base_transform,
                                            transform_matrix(transform));
        {
            Matrix normal_matrix =
                MatrixTranspose(MatrixInvert(instance.transform));
            int mesh_index;
            SetShaderValueMatrix(cache->lighting_shader,
                                 cache->model_matrix_location,
                                 instance.transform);
            SetShaderValueMatrix(cache->lighting_shader,
                                 cache->normal_matrix_location,
                                 normal_matrix);
            SetShaderValue(cache->lighting_shader,
                           cache->material_base_color_location,
                           mesh_material.base_color, SHADER_UNIFORM_VEC3);
            SetShaderValue(cache->lighting_shader,
                           cache->material_metallic_location,
                           &mesh_material.metallic, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cache->lighting_shader,
                           cache->material_roughness_location,
                           &mesh_material.roughness, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cache->lighting_shader,
                           cache->material_emission_color_location,
                           mesh_material.emission_color, SHADER_UNIFORM_VEC3);
            SetShaderValue(cache->lighting_shader,
                           cache->material_emission_strength_location,
                           &mesh_material.emission_strength,
                           SHADER_UNIFORM_FLOAT);
            {
                int has_normal = normal_override != NULL;
                int has_metallic = metallic_override != NULL;
                int has_roughness = roughness_override != NULL;
                int has_emission = emission_override != NULL;
                int has_ao = ao_override != NULL;
                SetShaderValue(cache->lighting_shader,
                    cache->material_has_normal_map_location, &has_normal,
                    SHADER_UNIFORM_INT);
                SetShaderValue(cache->lighting_shader,
                    cache->material_has_metallic_map_location, &has_metallic,
                    SHADER_UNIFORM_INT);
                SetShaderValue(cache->lighting_shader,
                    cache->material_has_roughness_map_location, &has_roughness,
                    SHADER_UNIFORM_INT);
                SetShaderValue(cache->lighting_shader,
                    cache->material_has_emission_map_location, &has_emission,
                    SHADER_UNIFORM_INT);
                SetShaderValue(cache->lighting_shader,
                    cache->material_has_ao_map_location, &has_ao,
                    SHADER_UNIFORM_INT);
            }
            for (mesh_index = 0; mesh_index < instance.meshCount;
                 ++mesh_index) {
                int material_index = instance.meshMaterial[mesh_index];
                Material material;
                if (material_index < 0 ||
                    material_index >= instance.materialCount)
                    continue;
                material = instance.materials[material_index];
                if (texture_override)
                    material.maps[MATERIAL_MAP_DIFFUSE].texture =
                        texture_override->texture;
                if (metallic_override)
                    material.maps[MATERIAL_MAP_METALNESS].texture =
                        metallic_override->texture;
                if (normal_override)
                    material.maps[MATERIAL_MAP_NORMAL].texture =
                        normal_override->texture;
                if (roughness_override)
                    material.maps[MATERIAL_MAP_ROUGHNESS].texture =
                        roughness_override->texture;
                if (ao_override)
                    material.maps[MATERIAL_MAP_OCCLUSION].texture =
                        ao_override->texture;
                if (emission_override)
                    material.maps[MATERIAL_MAP_EMISSION].texture =
                        emission_override->texture;
                material.shader = cache->lighting_shader;
                DrawMesh(instance.meshes[mesh_index], material,
                         instance.transform);
            }
        }
    }
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity; const char *asset; const GclTransform *transform;
        GclWater water; int has_water=0; char path[GCL_ENGINE_PATH_CAPACITY];
        ModelEntry *entry;
        if(!gcl_scene_entity_at(scene,i,NULL,&entity,&transform,NULL)||
           !gcl_scene_entity_visible(scene,entity)||
           !gcl_scene_water_get(scene,entity,&water,&has_water,NULL,0)||!has_water)
            continue;
        /* An unassigned water component is valid while it is being set up in
           the inspector. It has no model to draw yet, so leave the editor
           running and skip just this entity. */
        if(!gcl_scene_render_asset_get(scene,entity,&asset)||!asset||!asset[0])
            continue;
        if(!resolve_asset_path(root,asset,path,sizeof(path))) {
            fprintf(stderr,"gcl-engine: invalid water asset path '%s'\n",asset);
            continue;
        }
        entry=model_cache_load(cache,path);
        if(!entry)continue;
        if(!draw_water_model(cache,root,entry,transform,&water,
                             camera_position,&settings))
            fprintf(stderr,"gcl-engine: could not draw water asset '%s'\n",asset);
    }
    return 1;
}

static void draw_selected_outline(const GclScene *scene, const char *root,
                                  ModelCache *cache, GclEntity selected) {
    const Color outline = { 220, 170, 255, 255 };
    const GclTransform *transform;
    const char *asset;
    GclEntity entity;
    size_t i;
    int found = 0;
    float thickness;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        if (gcl_scene_entity_at(scene, i, NULL, &entity, &transform, NULL) &&
            gcl_scene_render_asset_get(scene, entity, &asset) &&
            entity.index == selected.index &&
            entity.generation == selected.generation) {
            found = 1;
            break;
        }
    }
    if (!found)
        return;
    if (!gcl_scene_entity_visible(scene, entity))
        return;
    if (!asset || !IsShaderValid(cache->outline_shader)) return;
    {
        char path[GCL_ENGINE_PATH_CAPACITY];
        ModelEntry *entry;
        Model instance;
        int mesh_index;
        if (!resolve_asset_path(root, asset, path, sizeof(path))) return;
        entry = model_cache_load(cache, path);
        if (!entry || entry->model.meshCount <= 0) return;

        instance = entry->model;
        instance.transform = MatrixMultiply(entry->base_transform,
                                            transform_matrix(transform));
        thickness = 10.0f/(float)GetScreenWidth();
        SetShaderValue(cache->outline_shader,
                       cache->outline_thickness_location, &thickness,
                       SHADER_UNIFORM_FLOAT);
        rlDisableBackfaceCulling();
        for (mesh_index = 0; mesh_index < instance.meshCount; ++mesh_index) {
            int material_index = instance.meshMaterial[mesh_index];
            Material material;
            if (material_index < 0 ||
                material_index >= instance.materialCount)
                continue;
            material = instance.materials[material_index];
            material.shader = cache->outline_shader;
            material.maps[MATERIAL_MAP_DIFFUSE].color = outline;
            DrawMesh(instance.meshes[mesh_index], material,
                     instance.transform);
        }
        rlSetCullFace(RL_CULL_FACE_BACK);
        rlEnableBackfaceCulling();
    }
}

static int cursor_position_from_ray(const GclScene *scene, const char *root,
                                    ModelCache *cache, Ray ray, Vector3 focus,
                                    Vector3 *out_position) {
    RayCollision nearest_hit = { 0 };
    float nearest_distance = FLT_MAX;
    int found_hit = 0;
    size_t i;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        const char *asset;
        const GclTransform *transform;
        char path[GCL_ENGINE_PATH_CAPACITY];
        ModelEntry *entry;
        Matrix world_transform;
        int mesh_index;
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, &transform, NULL) ||
            !gcl_scene_render_asset_get(scene, entity, &asset) ||
            !asset || !gcl_scene_entity_visible(scene, entity))
            continue;
        if (!resolve_asset_path(root, asset, path, sizeof(path))) continue;
        entry = model_cache_load(cache, path);
        if (!entry) continue;
        world_transform = MatrixMultiply(entry->base_transform,
                                         transform_matrix(transform));
        for (mesh_index = 0; mesh_index < entry->model.meshCount; ++mesh_index) {
            RayCollision hit = GetRayCollisionMesh(
                ray, entry->model.meshes[mesh_index], world_transform);
            if (hit.hit && hit.distance < nearest_distance) {
                nearest_hit = hit;
                nearest_distance = hit.distance;
                found_hit = 1;
            }
        }
    }
    if (found_hit) {
        *out_position = nearest_hit.point;
        return 1;
    }
    if (fabsf(ray.direction.y) > 0.00001f) {
        float distance = -ray.position.y / ray.direction.y;
        if (distance >= 0.0f) {
            *out_position = Vector3Add(
                ray.position, Vector3Scale(ray.direction, distance));
            return 1;
        }
    }
    {
        Vector3 forward = Vector3Subtract(focus, ray.position);
        float forward_length = Vector3Length(forward);
        if (forward_length > 0.00001f) {
            float denominator;
            float distance;
            forward = Vector3Scale(forward, 1.0f / forward_length);
            denominator = Vector3DotProduct(ray.direction, forward);
            if (fabsf(denominator) > 0.00001f) {
                distance = Vector3DotProduct(
                    Vector3Subtract(focus, ray.position), forward) /
                    denominator;
                if (distance >= 0.0f) {
                    *out_position = Vector3Add(
                        ray.position, Vector3Scale(ray.direction, distance));
                    return 1;
                }
            }
        }
    }
    return 0;
}

static void draw_3d_cursor(Vector3 position) {
    const float radius = 0.28f;
    DrawSphereWires(position, radius * 0.55f, 8, 8, WHITE);
    DrawLine3D((Vector3){ position.x - radius, position.y, position.z },
               position, RED);
    DrawLine3D(position,
               (Vector3){ position.x + radius, position.y, position.z },
               WHITE);
    DrawLine3D((Vector3){ position.x, position.y - radius, position.z },
               position, RED);
    DrawLine3D(position,
               (Vector3){ position.x, position.y + radius, position.z },
               WHITE);
    DrawLine3D((Vector3){ position.x, position.y, position.z - radius },
               position, RED);
    DrawLine3D(position,
               (Vector3){ position.x, position.y, position.z + radius },
               WHITE);
}

static unsigned char gizmo_channel(float value, float minimum) {
    float channel = fmaxf(minimum, fminf(value, 1.0f));
    return (unsigned char)(channel*255.0f);
}

static void draw_directional_light_gizmo(const GclSceneSettings *settings,
                                         int selected) {
    Vector3 direction = Vector3Normalize((Vector3) {
        settings->directional_direction[0],
        settings->directional_direction[1],
        settings->directional_direction[2]
    });
    Vector3 world_up = { 0.0f, 1.0f, 0.0f };
    Vector3 right = Vector3CrossProduct(direction, world_up);
    Vector3 up;
    Vector3 center;
    Vector3 arrow_tip;
    const float marker_radius = 0.24f;
    Color color = selected ? (Color){ 255, 220, 80, 255 }
                           : (Color){ 255, 190, 65, 255 };
    int ray;

    if (Vector3Length(right) < 0.001f)
        right = Vector3CrossProduct(direction, (Vector3){ 1.0f, 0.0f, 0.0f });
    right = Vector3Normalize(right);
    up = Vector3Normalize(Vector3CrossProduct(right, direction));
    center = Vector3Scale(direction, -4.0f);
    arrow_tip = Vector3Add(center, Vector3Scale(direction, marker_radius*4.0f));

    DrawSphere(center, marker_radius, color);
    DrawSphereWires(center, marker_radius*1.5f, 6, 8, color);
    for (ray = 0; ray < 8; ++ray) {
        float angle = (float)ray*(float)(PI/4.0);
        Vector3 radial = Vector3Add(
            Vector3Scale(right, cosf(angle)),
            Vector3Scale(up, sinf(angle)));
        DrawLine3D(
            Vector3Add(center, Vector3Scale(radial, marker_radius*1.8f)),
            Vector3Add(center, Vector3Scale(radial, marker_radius*2.8f)),
            color);
    }
    DrawLine3D(center, arrow_tip, color);
    DrawLine3D(arrow_tip,
        Vector3Add(Vector3Subtract(arrow_tip,
                     Vector3Scale(direction, marker_radius)),
                   Vector3Scale(right, marker_radius*0.45f)), color);
    DrawLine3D(arrow_tip,
        Vector3Add(Vector3Subtract(arrow_tip,
                     Vector3Scale(direction, marker_radius)),
                   Vector3Scale(right, -marker_radius*0.45f)), color);
}

static void draw_light_gizmos(const GclScene *scene,
                              const EditorCamera *editor,
                              Vector3 camera_position,
                              size_t selected_light_index) {
    GclSceneSettings settings;
    size_t i;
    gcl_scene_settings_get(scene, &settings);

    rlDisableDepthTest();
    rlDisableDepthMask();
    draw_directional_light_gizmo(&settings, selected_light_index == 0);
    for (i = 0; i < settings.point_light_count; ++i) {
        const GclScenePointLight *light = &settings.point_lights[i];
        Vector3 position = {
            light->position[0], light->position[1], light->position[2]
        };
        float distance = Vector3Distance(camera_position, position);
        float marker_radius = fminf(
            fmaxf(0.08f, fminf(1.0f, distance*0.012f)),
            fmaxf(0.015f, light->range*0.18f));
        int selected = selected_light_index == i + 1;
        Color marker_color = {
            gizmo_channel(light->color[0], 0.0f),
            gizmo_channel(light->color[1], 0.0f),
            gizmo_channel(light->color[2], 0.0f), 255
        };
        Color range_color = selected ? (Color){ 255, 215, 72, 220 }
            : (Color){
                gizmo_channel(light->color[0], 0.35f),
                gizmo_channel(light->color[1], 0.35f),
                gizmo_channel(light->color[2], 0.35f), 170
            };

        DrawSphereWires(position, light->range, 8, 10, range_color);
        DrawCircle3D(position, light->range, (Vector3){ 1.0f, 0.0f, 0.0f },
                     90.0f, range_color);
        DrawSphere(position, marker_radius, marker_color);
        DrawSphereWires(position, marker_radius*1.35f, 5, 8,
                        selected ? (Color){ 255, 255, 255, 255 }
                                 : (Color){ 235, 235, 235, 220 });
    }
    rlEnableDepthMask();
    rlEnableDepthTest();
}

static int scene_entity_from_ray(const GclScene *scene, const char *root,
                                 ModelCache *cache, Ray ray,
                                 GclEntity *out_entity) {
    float nearest_distance = FLT_MAX;
    int found_hit = 0;
    size_t i;
    if (!scene || !out_entity) return 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        const char *asset;
        const GclTransform *transform;
        char path[GCL_ENGINE_PATH_CAPACITY];
        ModelEntry *entry;
        Matrix world_transform;
        int mesh_index;
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, &transform, NULL) ||
            !gcl_scene_render_asset_get(scene, entity, &asset) ||
            !gcl_scene_entity_visible(scene, entity))
            continue;
        if (!asset) {
            GclEntity player_entity;
            if (gcl_scene_fps_player_component_find(
                    scene, &player_entity, NULL) &&
                player_entity.index == entity.index &&
                player_entity.generation == entity.generation) {
                Vector3 center = {
                    transform->position[0],
                    transform->position[1] + 0.9f,
                    transform->position[2]
                };
                RayCollision hit = GetRayCollisionSphere(ray, center, 0.4f);
                if (hit.hit && hit.distance < nearest_distance) {
                    nearest_distance = hit.distance;
                    *out_entity = entity;
                    found_hit = 1;
                }
            }
            continue;
        }
        if (!resolve_asset_path(root, asset, path, sizeof(path))) continue;
        entry = model_cache_load(cache, path);
        if (!entry) continue;
        world_transform = MatrixMultiply(entry->base_transform,
                                         transform_matrix(transform));
        for (mesh_index = 0; mesh_index < entry->model.meshCount; ++mesh_index) {
            RayCollision hit = GetRayCollisionMesh(
                ray, entry->model.meshes[mesh_index], world_transform);
            if (hit.hit && hit.distance < nearest_distance) {
                nearest_distance = hit.distance;
                *out_entity = entity;
                found_hit = 1;
            }
        }
    }
    return found_hit;
}

static int resize_playtest_target(RenderTexture2D *target, int width,
                                  int height) {
    RenderTexture2D replacement = LoadRenderTexture(width, height);
    if (!IsRenderTextureValid(replacement)) {
        fprintf(stderr, "gcl-engine: could not create %dx%d render target\n",
                width, height);
        return 0;
    }
    SetTextureFilter(replacement.texture, TEXTURE_FILTER_BILINEAR);
    if (IsRenderTextureValid(*target)) UnloadRenderTexture(*target);
    *target = replacement;
    return 1;
}

static void draw_playtest_texture(RenderTexture2D target) {
    float width = (float)GetScreenWidth();
    float height = (float)GetScreenHeight();
    Rectangle source = {
        0.0f, 0.0f, (float)target.texture.width,
        -(float)target.texture.height
    };
    /* The configured render size is an internal resolution. Always map its
       full image to the whole game window, even when the aspect ratios differ;
       fitting it used to leave black bars around the playtest. */
    Rectangle destination = { 0.0f, 0.0f, width, height };
    ClearBackground(BLACK);
    DrawTexturePro(target.texture, source, destination,
                   (Vector2){ 0.0f, 0.0f }, 0.0f, WHITE);
}

static int ui_gcsf_target_shell_safe(const char *target) {
    size_t i;
    if (!target || !target[0] || target[0] == '/' || target[0] == '\\')
        return 0;
    for (i = 0; target[i]; ++i) {
        char c = target[i];
        if ((unsigned char)c < 0x20 || c == 0x7f) return 0;
        if (c == '"' || c == '\'' || c == '$' || c == '`' || c == '\\' ||
            c == ';' || c == '&' || c == '|' || c == '<' || c == '>' ||
            c == '(' || c == ')' || c == ':')
            return 0;
        if (c == '.' && target[i + 1] == '.' &&
            (i == 0 || target[i - 1] == '/') &&
            (target[i + 2] == '/' || target[i + 2] == '\0'))
            return 0;
    }
    return 1;
}

static void handle_ui_button_signals(const GclScene *scene,
                                     int rw, int rh,
                                     const SceneDocument *documents,
                                     size_t doc_count,
                                     size_t *active_scene_tab,
                                     char *feedback, size_t fb_cap,
                                     double *fb_until) {
    size_t i;
    size_t count = gcl_scene_entity_count(scene);
    float sx = (float)GetScreenWidth()  / (float)(rw > 0 ? rw : 1);
    float sy = (float)GetScreenHeight() / (float)(rh > 0 ? rh : 1);
    Vector2 mouse = GetMousePosition();
    GclUiButton hit_btn;
    int have_hit = 0;

    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) return;

    /* Entities are drawn in order, so the last hit is the topmost button.
       Only that button's action runs. */
    memset(&hit_btn, 0, sizeof(hit_btn));
    for (i = 0; i < count; ++i) {
        GclEntity entity;
        GclUiButton btn;
        int has_btn = 0;
        float ax, ay, bx, by;
        Rectangle hit;

        if (!gcl_scene_entity_at(scene, i, NULL, &entity, NULL, NULL))
            continue;
        gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
        if (!has_btn || btn.on_press_action == GCL_UI_BUTTON_ACTION_NONE)
            continue;

        ax = (float)(btn.anchor % 3) * 0.5f * (float)rw;
        ay = (float)(btn.anchor / 3) * 0.5f * (float)rh;
        bx = (ax + btn.x) * sx;
        by = (ay + btn.y) * sy;
        hit = (Rectangle){ bx, by,
                           btn.width * sx, btn.height * sy };

        if (!CheckCollisionPointRec(mouse, hit)) continue;
        hit_btn = btn;
        have_hit = 1;
    }
    if (!have_hit) return;

    if (hit_btn.on_press_action == GCL_UI_BUTTON_ACTION_CHANGE_SCENE) {
        /* Sahne adina gore documents icinde ara */
        size_t j;
        int found = 0;
        for (j = 0; j < doc_count; ++j) {
            if (strcmp(documents[j].tab.name,
                       hit_btn.on_press_target) == 0) {
                *active_scene_tab = j;
                found = 1;
                break;
            }
        }
        if (!found && fb_cap) {
            snprintf(feedback, fb_cap,
                     "Scene '%s' not found",
                     hit_btn.on_press_target);
            if (fb_until) *fb_until = GetTime() + 4.0;
        }
    } else if (hit_btn.on_press_action == GCL_UI_BUTTON_ACTION_CALL_GCSF) {
        /* GCL dosyasini calistir — gcl -run ile */
        if (ui_gcsf_target_shell_safe(hit_btn.on_press_target)) {
            char cmd[512];
            int cmd_len = snprintf(cmd, sizeof(cmd), "gcl -run \"%s\" &",
                                   hit_btn.on_press_target);
            if (cmd_len > 0 && (size_t)cmd_len < sizeof(cmd))
                system(cmd);
        }
    }
}

static void draw_ui_entities_2d(const GclScene *scene, int rw, int rh,
                                ModelCache *cache, const char *root,
                                int interactive) {
    size_t idx;
    size_t count = gcl_scene_entity_count(scene);
    Camera2D cam2d = { {0.0f, 0.0f}, {0.0f, 0.0f}, 0.0f, 1.0f };
    Vector2 mouse_screen = GetMousePosition();
    Vector2 mouse_render = {
        mouse_screen.x * (float)rw / (float)(GetScreenWidth() > 0 ? GetScreenWidth() : 1),
        mouse_screen.y * (float)rh / (float)(GetScreenHeight() > 0 ? GetScreenHeight() : 1)
    };
    BeginMode2D(cam2d);
    for (idx = 0; idx < count; ++idx) {
        GclEntity entity;
        GclUiButton btn;
        GclUiImage  img;
        int has_btn = 0, has_img = 0;
        if (!gcl_scene_entity_at(scene, idx, NULL, &entity, NULL, NULL))
            continue;
        gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
        gcl_scene_ui_image_get (scene, entity, &img,  &has_img, NULL, 0);
        if (has_btn) {
            float ax = (float)(btn.anchor % 3) * 0.5f * (float)rw;
            float ay = (float)(btn.anchor / 3) * 0.5f * (float)rh;
            float bx = ax + btn.x, by = ay + btn.y;
            Rectangle br = { bx, by, btn.width, btn.height };
            int hovered = interactive &&
                           CheckCollisionPointRec(mouse_render, br);
            int pressed = hovered && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
            unsigned int cp = pressed ? btn.pressed_color
                              : hovered ? btn.hover_color
                                        : btn.normal_color;
            Color nc = { (unsigned char)( cp        & 0xFF),
                         (unsigned char)((cp >>  8) & 0xFF),
                         (unsigned char)((cp >> 16) & 0xFF),
                         (unsigned char)((cp >> 24) & 0xFF) };
            Color tc = { (unsigned char)( btn.text_color        & 0xFF),
                         (unsigned char)((btn.text_color >>  8) & 0xFF),
                         (unsigned char)((btn.text_color >> 16) & 0xFF),
                         (unsigned char)((btn.text_color >> 24) & 0xFF) };
            DrawRectangleRec(br, nc);
            if (btn.text[0]) {
                int fs = btn.font_size < 4 ? 4 : btn.font_size;
                Vector2 ts = MeasureTextEx(GetFontDefault(),
                                           btn.text, (float)fs, 1.0f);
                DrawTextEx(GetFontDefault(), btn.text,
                           (Vector2){ bx + (btn.width  - ts.x) * 0.5f,
                                      by + (btn.height - ts.y) * 0.5f },
                           (float)fs, 1.0f, tc);
            }
        }
        if (has_img) {
            float ax = (float)(img.anchor % 3) * 0.5f * (float)rw;
            float ay = (float)(img.anchor / 3) * 0.5f * (float)rh;
            float ix = ax + img.x, iy = ay + img.y;
            float iw = img.width  * img.scale;
            float ih = img.height * img.scale;
            Color tint = { (unsigned char)( img.tint        & 0xFF),
                           (unsigned char)((img.tint >>  8) & 0xFF),
                           (unsigned char)((img.tint >> 16) & 0xFF),
                           (unsigned char)((img.tint >> 24) & 0xFF) };
            if (img.asset[0] && cache && root) {
                char full[4096];
                int flen = snprintf(full, sizeof(full), "%s/%s", root, img.asset);
                if (flen > 0 && (size_t)flen < sizeof(full)) {
                    TextureEntry *te = texture_cache_load(cache, full);
                    if (te && te->texture.id > 0) {
                        Rectangle src = { 0.0f, 0.0f,
                            (float)te->texture.width,
                            (float)te->texture.height };
                        Rectangle dst = { ix, iy, iw, ih };
                        DrawTexturePro(te->texture, src, dst,
                                       (Vector2){0.0f,0.0f}, 0.0f, tint);
                    } else {
                        DrawRectangle((int)ix,(int)iy,(int)iw,(int)ih,tint);
                    }
                }
            } else {
                DrawRectangle((int)ix,(int)iy,(int)iw,(int)ih,tint);
            }
        }
    }
    EndMode2D();
}

static void draw_underwater_texture(ModelCache *cache,RenderTexture2D target,
                                    const Camera3D *camera,
                                    const FpsPlayer *player) {
    float resolution[2]={(float)target.texture.width,
                         (float)target.texture.height};
    float shallow[3]={0.10f,0.34f,0.43f},deep[3]={0.015f,0.08f,0.16f};
    float time=(float)GetTime();
    float camera_depth=player->water_surface-camera->position.y;
    /* Camera depth controls full effect strength. The per-pixel mask below
       still uses the actual camera and animated wave, so body depth cannot
       paint screen pixels above the waterline. */
    float transition_depth=fmaxf(0.6f,player->height*0.35f);
    float camera_submerge=fmaxf(0.0f,
        fminf(1.0f,camera_depth/transition_depth));
    /* Body depth drives effect strength only. The shader still decides each
       screen pixel from the real camera position and animated water wave. */
    float submerge=fmaxf(camera_submerge,
        fminf(1.0f,player->water_submerge*0.75f));
    float aspect=resolution[0]/fmaxf(resolution[1],1.0f);
    float tan_half=tanf(camera->fovy*(float)(PI/360.0));
    float surface=player->water_surface;
    float amplitude=0.16f*player->water.wave_strength;
    float frequency=(float)(2.0*PI/4.0)*player->water.wave_scale;
    float speed=player->water.wave_speed,flip=0.0f;
    Vector3 forward=Vector3Normalize(Vector3Subtract(camera->target,camera->position));
    Vector3 right=Vector3Normalize(Vector3CrossProduct(forward,camera->up));
    Vector3 up=Vector3Normalize(Vector3CrossProduct(right,forward));
    Rectangle source={0.0f,0.0f,(float)target.texture.width,
                      -(float)target.texture.height};
    Rectangle destination={0.0f,0.0f,(float)GetScreenWidth(),
                           (float)GetScreenHeight()};
    if(!player->water_present||!IsShaderValid(cache->underwater_shader)){
        draw_playtest_texture(target);return;
    }
    /* The module shader returns its effect strength as pixel alpha because
       it is designed to blend over the already-rendered scene. Put the scene
       on screen first; drawing the translucent result over black made the
       underwater view look flat gray. */
    draw_playtest_texture(target);
    SetShaderValue(cache->underwater_shader,cache->underwater_res_location,
                   resolution,SHADER_UNIFORM_VEC2);
    SetShaderValue(cache->underwater_shader,cache->underwater_time_location,
                   &time,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_shallow_location,
                   shallow,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_deep_location,
                   deep,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_submerge_location,
                   &submerge,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_camera_position_location,
                   &camera->position,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_camera_forward_location,
                   &forward,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_camera_right_location,
                   &right,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_camera_up_location,
                   &up,SHADER_UNIFORM_VEC3);
    SetShaderValue(cache->underwater_shader,cache->underwater_tan_half_location,
                   &tan_half,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_aspect_location,
                   &aspect,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_surface_location,
                   &surface,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_amplitude_location,
                   &amplitude,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_frequency_location,
                   &frequency,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_speed_location,
                   &speed,SHADER_UNIFORM_FLOAT);
    SetShaderValue(cache->underwater_shader,cache->underwater_flip_location,
                   &flip,SHADER_UNIFORM_FLOAT);
    BeginShaderMode(cache->underwater_shader);
    DrawTexturePro(target.texture,source,destination,(Vector2){0,0},0.0f,WHITE);
    EndShaderMode();
}

static void bounds_include(Vector3 point, Vector3 *minimum, Vector3 *maximum,
                           int *has_bounds) {
    if (!*has_bounds) {
        *minimum = point;
        *maximum = point;
        *has_bounds = 1;
        return;
    }
    if (point.x < minimum->x) minimum->x = point.x;
    if (point.y < minimum->y) minimum->y = point.y;
    if (point.z < minimum->z) minimum->z = point.z;
    if (point.x > maximum->x) maximum->x = point.x;
    if (point.y > maximum->y) maximum->y = point.y;
    if (point.z > maximum->z) maximum->z = point.z;
}

static void frame_editor_camera(const GclScene *scene, const char *root,
                                ModelCache *cache, EditorCamera *editor) {
    Vector3 minimum = { 0 };
    Vector3 maximum = { 0 };
    int has_bounds = 0;
    size_t i;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity entity;
        const GclTransform *transform;
        const char *asset;
        if (!gcl_scene_entity_at(scene, i, NULL, &entity, &transform, NULL) ||
            !gcl_scene_render_asset_get(scene, entity, &asset))
            continue;
        if (!gcl_scene_entity_visible(scene, entity)) continue;
        if (!asset) {
            bounds_include((Vector3) {
                transform->position[0], transform->position[1],
                transform->position[2]
            }, &minimum, &maximum, &has_bounds);
            continue;
        }
        {
            char path[GCL_ENGINE_PATH_CAPACITY];
            ModelEntry *entry;
            BoundingBox bounds;
            Matrix entity_transform;
            int corner;
            if (!resolve_asset_path(root, asset, path, sizeof(path))) continue;
            entry = model_cache_load(cache, path);
            if (!entry) continue;
            bounds = GetModelBoundingBox(entry->model);
            entity_transform = transform_matrix(transform);
            for (corner = 0; corner < 8; ++corner) {
                Vector3 point = {
                    (corner & 1) ? bounds.max.x : bounds.min.x,
                    (corner & 2) ? bounds.max.y : bounds.min.y,
                    (corner & 4) ? bounds.max.z : bounds.min.z
                };
                bounds_include(Vector3Transform(point, entity_transform),
                               &minimum, &maximum, &has_bounds);
            }
        }
    }
    if (!has_bounds) {
        editor->target = (Vector3){ 0.0f, 0.0f, 0.0f };
        editor->distance = 10.0f;
        return;
    }
    editor->target = (Vector3) {
        (minimum.x + maximum.x) * 0.5f,
        (minimum.y + maximum.y) * 0.5f,
        (minimum.z + maximum.z) * 0.5f
    };
    {
        float width = maximum.x - minimum.x;
        float height = maximum.y - minimum.y;
        float depth = maximum.z - minimum.z;
        float extent = fmaxf(width, fmaxf(height, depth));
        editor->distance = fmaxf(4.0f, extent * 1.6f + 2.0f);
    }
}

static Vector3 editor_camera_position(const EditorCamera *editor) {
    float horizontal = editor->distance * cosf(editor->pitch);
    return (Vector3) {
        editor->target.x + horizontal * sinf(editor->yaw),
        editor->target.y + editor->distance * sinf(editor->pitch),
        editor->target.z + horizontal * cosf(editor->yaw)
    };
}

static void update_editor_camera(EditorCamera *editor, Camera3D *camera,
                                 int allow_navigation, float orbit_speed) {
    Vector3 position;
    if (allow_navigation && IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
        Vector2 delta = GetMouseDelta();
        if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) {
            Vector3 forward;
            Vector3 right;
            Vector3 up;
            float scale = editor->distance * 0.002f;
            position = editor_camera_position(editor);
            forward = Vector3Normalize(Vector3Subtract(editor->target,
                                                       position));
            right = Vector3Normalize(Vector3CrossProduct(
                forward, (Vector3){ 0.0f, 1.0f, 0.0f }));
            up = Vector3Normalize(Vector3CrossProduct(right, forward));
            editor->target = Vector3Add(editor->target,
                Vector3Add(Vector3Scale(right, -delta.x * scale),
                           Vector3Scale(up, delta.y * scale)));
        } else {
            editor->yaw -= delta.x * orbit_speed;
            editor->pitch += delta.y * orbit_speed;
            if (editor->pitch > 1.55334f) editor->pitch = 1.55334f;
            if (editor->pitch < -1.55334f) editor->pitch = -1.55334f;
        }
    }
    if (allow_navigation) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            editor->distance *= powf(0.85f, wheel);
            if (editor->distance < 0.5f) editor->distance = 0.5f;
            if (editor->distance > 10000.0f) editor->distance = 10000.0f;
        }
    }
    camera->position = editor_camera_position(editor);
    camera->target = editor->target;
    camera->up = (Vector3){ 0.0f, 1.0f, 0.0f };
}

static void draw_fps_player_start(const GclScene *scene) {
    const GclTransform *transform;
    Vector3 position;
    Vector3 forward;
    GclEntity entity;
    GclFpsPlayerSettings settings;
    int enabled;
    if (!gcl_scene_fps_player_component_find(scene, &entity, &transform))
        return;
    gcl_scene_fps_player_settings_get(scene,entity,&settings);
    if (!gcl_scene_entity_visible(scene, entity)) return;
    enabled = gcl_scene_fps_player_enabled(scene, entity);
    position = (Vector3) {
        transform->position[0], transform->position[1],
        transform->position[2]
    };
    DrawCapsule((Vector3){ position.x, position.y + 0.25f, position.z },
                (Vector3){ position.x,
                           position.y + settings.height - 0.25f,
                           position.z },
                0.24f, 4, 8, enabled ? ORANGE : GRAY);
    forward = (Vector3) {
        sinf(transform->rotation_degrees[0] * (float)(PI / 180.0)),
        0.0f,
        cosf(transform->rotation_degrees[0] * (float)(PI / 180.0))
    };
    DrawLine3D((Vector3){ position.x, position.y + settings.height*0.67f, position.z },
        Vector3Add((Vector3){ position.x, position.y + settings.height*0.67f, position.z },
                   Vector3Scale(forward, 0.8f)), enabled ? RED : GRAY);
}

static int save_fps_player_start(GclScene *scene, const char *project_file,
                                 const EditorCamera *editor,
                                 Vector3 spawn_position,
                                 char *feedback, size_t feedback_capacity) {
    GclEntity player_entity;
    const GclTransform *current;
    GclTransform transform = {
        { spawn_position.x, spawn_position.y, spawn_position.z },
        { (editor->yaw + (float)PI) * (float)(180.0 / PI),
          -editor->pitch * (float)(180.0 / PI), 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    char error[512];
    if (gcl_scene_fps_player_component_find(scene, &player_entity, &current)) {
        GclTransform previous = *current;
        int was_enabled = gcl_scene_fps_player_enabled(scene, player_entity);
        if (!gcl_scene_transform_set(scene, player_entity, &transform)) {
            snprintf(feedback, feedback_capacity,
                     "Could not update FPS player start");
            return 0;
        }
        if (!gcl_scene_fps_player_enabled_set(scene, player_entity, 1,
                                              error, sizeof(error))) {
            gcl_scene_transform_set(scene, player_entity, &previous);
            snprintf(feedback, feedback_capacity,
                     "Could not enable FPS player: %.190s", error);
            return 0;
        }
        if (!gcl_scene_save_project_file(scene, project_file,
                                         error, sizeof(error))) {
            gcl_scene_transform_set(scene, player_entity, &previous);
            gcl_scene_fps_player_enabled_set(scene, player_entity,
                                             was_enabled, NULL, 0);
            snprintf(feedback, feedback_capacity, "Save failed: %.220s", error);
            fprintf(stderr, "gcl-engine: could not save FPS player start: %s\n",
                    error);
            return 0;
        }
    } else {
        unsigned int suffix;
        char stable_id[64];
        for (suffix = 0; suffix < 1000000; ++suffix) {
            snprintf(stable_id, sizeof(stable_id), "fps-player-start-%u",
                     suffix);
            if (!gcl_scene_entity_find(scene, stable_id, &player_entity))
                break;
        }
        if (suffix == 1000000 ||
            !gcl_scene_entity_create(scene, stable_id, &transform, NULL,
                &player_entity, error, sizeof(error))) {
            snprintf(feedback, feedback_capacity, "Could not place FPS start: %.200s",
                     suffix == 1000000 ? "no free entity id" : error);
            fprintf(stderr, "gcl-engine: could not create FPS player start: %s\n",
                    suffix == 1000000 ? "no free entity id" : error);
            return 0;
        }
        if (!gcl_scene_fps_player_set(scene, player_entity, 1,
                                      error, sizeof(error))) {
            gcl_scene_entity_destroy(scene, player_entity, NULL, 0);
            snprintf(feedback, feedback_capacity, "Could not mark FPS start: %.210s",
                     error);
            fprintf(stderr, "gcl-engine: could not mark FPS player start: %s\n",
                    error);
            return 0;
        }
        if (!gcl_scene_save_project_file(scene, project_file,
                                         error, sizeof(error))) {
            gcl_scene_entity_destroy(scene, player_entity, NULL, 0);
            snprintf(feedback, feedback_capacity, "Save failed: %.220s", error);
            fprintf(stderr, "gcl-engine: could not save FPS player start: %s\n",
                    error);
            return 0;
        }
    }
    snprintf(feedback, feedback_capacity, "FPS player start saved");
    return 1;
}

static Vector3 fps_forward(float yaw, float pitch) {
    float horizontal = cosf(pitch);
    return (Vector3) {
        sinf(yaw) * horizontal,
        sinf(pitch),
        cosf(yaw) * horizontal
    };
}


/* The game project uses a swept capsule against the actual terrain triangles.
   Keep the Engine playtest on that same collision shape instead of probing
   models with a handful of rays (which misses slopes and fast movement). */
typedef struct { double a[3], b[3], radius; } EngineCapsule;

static double ec_dot(const double a[3], const double b[3]) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}
static void ec_sub(double o[3], const double a[3], const double b[3]) {
    o[0] = a[0]-b[0]; o[1] = a[1]-b[1]; o[2] = a[2]-b[2];
}
static double ec_len(const double a[3]) { return sqrt(ec_dot(a, a)); }
static double ec_clamp(double x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

static void ec_closest_triangle(const double p[3], const double a[3],
                                const double b[3], const double c[3],
                                double q[3]) {
    double ab[3], ac[3], ap[3], bp[3], cp[3];
    double d1,d2,d3,d4,d5,d6,vc,vb,va,v,w;
    ec_sub(ab,b,a); ec_sub(ac,c,a); ec_sub(ap,p,a);
    d1=ec_dot(ab,ap); d2=ec_dot(ac,ap);
    if(d1<=0&&d2<=0){memcpy(q,a,3*sizeof(double));return;}
    ec_sub(bp,p,b); d3=ec_dot(ab,bp); d4=ec_dot(ac,bp);
    if(d3>=0&&d4<=d3){memcpy(q,b,3*sizeof(double));return;}
    vc=d1*d4-d3*d2;
    if(vc<=0&&d1>=0&&d3<=0){v=d1/(d1-d3);for(int k=0;k<3;k++)q[k]=a[k]+v*ab[k];return;}
    ec_sub(cp,p,c); d5=ec_dot(ab,cp); d6=ec_dot(ac,cp);
    if(d6>=0&&d5<=d6){memcpy(q,c,3*sizeof(double));return;}
    vb=d5*d2-d1*d6;
    if(vb<=0&&d2>=0&&d6<=0){w=d2/(d2-d6);for(int k=0;k<3;k++)q[k]=a[k]+w*ac[k];return;}
    va=d3*d6-d5*d4;
    if(va<=0&&(d4-d3)>=0&&(d5-d6)>=0){double bc[3];w=(d4-d3)/((d4-d3)+(d5-d6));ec_sub(bc,c,b);for(int k=0;k<3;k++)q[k]=b[k]+w*bc[k];return;}
    { double den=1.0/(va+vb+vc); v=vb*den; w=vc*den;
      for(int k=0;k<3;k++)q[k]=a[k]+ab[k]*v+ac[k]*w; }
}

static double ec_segment_segment(const double p1[3],const double q1[3],
                                 const double p2[3],const double q2[3],
                                 double c1[3],double c2[3]) {
    double d1[3],d2[3],r[3],a,e,f,c,b,den,s,t;
    ec_sub(d1,q1,p1); ec_sub(d2,q2,p2); ec_sub(r,p1,p2);
    a=ec_dot(d1,d1); e=ec_dot(d2,d2); f=ec_dot(d2,r);
    if(a<=1e-12&&e<=1e-12){memcpy(c1,p1,3*sizeof(double));memcpy(c2,p2,3*sizeof(double));return ec_len((double[3]){c1[0]-c2[0],c1[1]-c2[1],c1[2]-c2[2]});}
    if(a<=1e-12){s=0;t=ec_clamp(f/e);}else{c=ec_dot(d1,r);if(e<=1e-12){t=0;s=ec_clamp(-c/a);}else{b=ec_dot(d1,d2);den=a*e-b*b;s=den>1e-12?ec_clamp((b*f-c*e)/den):0;t=(b*s+f)/e;if(t<0){t=0;s=ec_clamp(-c/a);}else if(t>1){t=1;s=ec_clamp((b-c)/a);}}}
    for(int k=0;k<3;k++){c1[k]=p1[k]+d1[k]*s;c2[k]=p2[k]+d2[k]*t;}
    {double d[3];ec_sub(d,c1,c2);return ec_len(d);}
}

static int ec_capsule_triangle(const EngineCapsule *cap,const double v[9],
                               double normal[3],double *penetration) {
    double best=DBL_MAX,bp[3],bq[3],q[3];
    for(int i=0;i<3;i++){int j=(i+1)%3;double x[3],y[3];double d=ec_segment_segment(cap->a,cap->b,v+i*3,v+j*3,x,y);if(d<best){best=d;memcpy(bp,x,sizeof(bp));memcpy(bq,y,sizeof(bq));}}
    for(int i=0;i<2;i++){const double *p=i?cap->b:cap->a;ec_closest_triangle(p,v,v+3,v+6,q);double d[3];ec_sub(d,p,q);double n=ec_len(d);if(n<best){best=n;memcpy(bp,p,sizeof(bp));memcpy(bq,q,sizeof(bq));}}
    if(best>=cap->radius)return 0;
    if(best>1e-9){ec_sub(normal,bp,bq);for(int k=0;k<3;k++)normal[k]/=best;}
    else {double e1[3],e2[3];ec_sub(e1,v+3,v);ec_sub(e2,v+6,v);normal[0]=e1[1]*e2[2]-e1[2]*e2[1];normal[1]=e1[2]*e2[0]-e1[0]*e2[2];normal[2]=e1[0]*e2[1]-e1[1]*e2[0];double n=ec_len(normal);if(n<1e-9){normal[0]=0;normal[1]=1;normal[2]=0;}else for(int k=0;k<3;k++)normal[k]/=n;double mid[3]={(cap->a[0]+cap->b[0])*.5,(cap->a[1]+cap->b[1])*.5,(cap->a[2]+cap->b[2])*.5},d[3];ec_sub(d,mid,v);if(ec_dot(d,normal)<0)for(int k=0;k<3;k++)normal[k]=-normal[k];}
    *penetration=cap->radius-best;return 1;
}

static int ec_resolve_pass(const GclScene *scene,const char *root,
                           ModelCache *cache,GclTransform *tr,float height,
                           int *grounded) {
    double feet[3]={tr->position[0],tr->position[1],tr->position[2]};
    EngineCapsule cap={{feet[0],feet[1]+GCL_FPS_PLAYER_RADIUS,feet[2]},
      {feet[0],feet[1]+height-GCL_FPS_PLAYER_RADIUS,feet[2]},GCL_FPS_PLAYER_RADIUS};
    double lo[3],hi[3],best=0,bn[3]={0,1,0};int found=0;
    for(int k=0;k<3;k++){lo[k]=fmin(cap.a[k],cap.b[k])-cap.radius;hi[k]=fmax(cap.a[k],cap.b[k])+cap.radius;}
    for(size_t i=0;i<gcl_scene_entity_count(scene);i++){
      GclEntity entity;const char *asset;const GclTransform *tf;char path[GCL_ENGINE_PATH_CAPACITY];
      if(!gcl_scene_entity_at(scene,i,NULL,&entity,&tf,NULL)||!gcl_scene_entity_visible(scene,entity)||!gcl_scene_render_asset_get(scene,entity,&asset)||!asset||!resolve_asset_path(root,asset,path,sizeof(path)))continue;
      {GclWater water;int has_water=0;if(gcl_scene_water_get(scene,entity,&water,&has_water,NULL,0)&&has_water)continue;}
      ModelEntry *entry=model_cache_load(cache,path);if(!entry)continue;Matrix world=MatrixMultiply(entry->base_transform,transform_matrix(tf));
      for(int m=0;m<entry->model.meshCount;m++){Mesh *mesh=&entry->model.meshes[m];int nt=mesh->triangleCount>0?mesh->triangleCount:mesh->vertexCount/3;
        for(int t=0;t<nt;t++){int ix[3];if(mesh->indices){ix[0]=mesh->indices[t*3];ix[1]=mesh->indices[t*3+1];ix[2]=mesh->indices[t*3+2];}else{ix[0]=t*3;ix[1]=t*3+1;ix[2]=t*3+2;}if(ix[0]>=mesh->vertexCount||ix[1]>=mesh->vertexCount||ix[2]>=mesh->vertexCount)continue;
          double v[9];for(int p=0;p<3;p++){Vector3 q=Vector3Transform((Vector3){mesh->vertices[ix[p]*3],mesh->vertices[ix[p]*3+1],mesh->vertices[ix[p]*3+2]},world);v[p*3]=q.x;v[p*3+1]=q.y;v[p*3+2]=q.z;}
          for(int axis=0;axis<3;axis++){
            double tri_lo=fmin(v[axis],fmin(v[3+axis],v[6+axis]));
            double tri_hi=fmax(v[axis],fmax(v[3+axis],v[6+axis]));
            if(tri_hi<lo[axis]||tri_lo>hi[axis])goto next_triangle;
          }
          double n[3],pen;if(ec_capsule_triangle(&cap,v,n,&pen)&&pen>best){best=pen;memcpy(bn,n,sizeof(bn));found=1;}
          next_triangle: ;
        }
      }
    }
    if(!found)return 0;
    if(bn[1]>GCL_FPS_PLAYER_WALKABLE_NORMAL_Y){bn[0]=0;bn[1]=1;bn[2]=0;if(grounded)*grounded=1;}
    for(int k=0;k<3;k++)tr->position[k]+=(float)(bn[k]*best);
    return 1;
}

static int ec_scene_has_geometry(const GclScene *scene,const char *root,
                                 ModelCache *cache) {
    for(size_t i=0;i<gcl_scene_entity_count(scene);i++){
      GclEntity entity;const char *asset;char path[GCL_ENGINE_PATH_CAPACITY];
      if(!gcl_scene_entity_at(scene,i,NULL,&entity,NULL,NULL)||
         !gcl_scene_entity_visible(scene,entity)||
         !gcl_scene_render_asset_get(scene,entity,&asset)||!asset||
         !resolve_asset_path(root,asset,path,sizeof(path)))continue;
      {GclWater water;int has_water=0;if(gcl_scene_water_get(scene,entity,&water,&has_water,NULL,0)&&has_water)continue;}
      ModelEntry *entry=model_cache_load(cache,path);
      if(entry&&entry->model.meshCount>0)return 1;
    }
    return 0;
}

static int water_surface_at(const GclScene *scene,const char *root,
                            ModelCache *cache,Vector3 point,
                            GclWater *out_water,float *out_surface) {
    static const float ring[8][2]={{1,0},{0.7071f,0.7071f},{0,1},
        {-0.7071f,0.7071f},{-1,0},{-0.7071f,-0.7071f},{0,-1},
        {0.7071f,-0.7071f}};
    int found=0;
    float best_surface=-FLT_MAX;
    for(size_t i=0;i<gcl_scene_entity_count(scene);i++){
      GclEntity entity;const GclTransform *transform;const char *asset;
      GclWater water;int has_water=0;char path[GCL_ENGINE_PATH_CAPACITY];
      if(!gcl_scene_entity_at(scene,i,NULL,&entity,&transform,NULL)||
         !gcl_scene_entity_visible(scene,entity)||
         !gcl_scene_water_get(scene,entity,&water,&has_water,NULL,0)||
         !has_water||!water.physics_enabled||
         !gcl_scene_render_asset_get(scene,entity,&asset)||!asset||!asset[0]||
         !resolve_asset_path(root,asset,path,sizeof(path)))continue;
      ModelEntry *entry=model_cache_load(cache,path);
      if(!entry||entry->model.meshCount<=0)continue;
      Matrix world=MatrixMultiply(entry->base_transform,transform_matrix(transform));
      for(int sample=-1;sample<8;sample++){
        float x=point.x,z=point.z;
        Ray ray;RayCollision hit={0};
        if(sample>=0){x+=ring[sample][0]*GCL_FPS_PLAYER_RADIUS;
                      z+=ring[sample][1]*GCL_FPS_PLAYER_RADIUS;}
        ray.position=(Vector3){x,fmaxf(point.y+10000.0f,10000.0f),z};
        ray.direction=(Vector3){0,-1,0};
        for(int m=0;m<entry->model.meshCount;m++){
          RayCollision candidate=GetRayCollisionMesh(ray,entry->model.meshes[m],world);
          if(candidate.hit&&(!hit.hit||candidate.point.y>hit.point.y))hit=candidate;
        }
        if(hit.hit&&hit.point.y>best_surface){
          best_surface=hit.point.y;
          if(out_water)*out_water=water;
          found=1;
        }
      }
    }
    if(found&&out_surface)*out_surface=best_surface;
    return found;
}

static void ec_move_capsule(const GclScene *scene,const char *root,
                            ModelCache *cache,GclTransform *tr,
                            Vector3 displacement,float height,int *grounded) {
    double delta[3]={displacement.x,displacement.y,displacement.z};
    double distance=ec_len(delta),step[3];int steps=(int)(distance/GCL_FPS_PLAYER_RADIUS)+1;
    if(steps<1)steps=1;
    if(steps>64)steps=64;
    for(int k=0;k<3;k++)step[k]=delta[k]/steps;
    for(int s=0;s<steps;s++){
      for(int k=0;k<3;k++)tr->position[k]+=(float)step[k];
      for(int pass=0;pass<6;pass++)if(!ec_resolve_pass(scene,root,cache,tr,height,grounded))break;
    }
    /* Preserve the old empty-scene floor behavior. */
    {
      GclWater water;float surface;
      int over_water=water_surface_at(scene,root,cache,
          (Vector3){tr->position[0],tr->position[1],tr->position[2]},
          &water,&surface);
      if(!ec_scene_has_geometry(scene,root,cache)&&!over_water&&
         tr->position[1]<0){tr->position[1]=0;if(grounded)*grounded=1;}
    }
}

static void move_fps_player_horizontal(const GclScene *scene,
                                       const char *root, ModelCache *cache,
                                       GclTransform *transform,
                                       Vector3 displacement,
                                       float height,
                                       int *grounded) {
    ec_move_capsule(scene, root, cache, transform, displacement, height,
                    grounded);
}

static void update_fps_player_vertical(const GclScene *scene,
                                       const char *root, ModelCache *cache,
                                       FpsPlayer *player, float dt,
                                       int was_grounded,
                                       const GclWater *water,
                                       float swim_vertical) {
    float old_y = player->transform.position[1];
    float next_y;
    player->grounded = 0;
    if(water&&water->physics_enabled){
        float density=fmaxf(water->density,0.1f);
        float drag=1.0f-expf(-fmaxf(water->drag,0.0f)*dt);
        float target=swim_vertical*water->swim_speed;
        if(drag>1.0f)drag=1.0f;
        /* Water entry must not carry the falling speed into swim mode. Once
           swimming, explicit controls set depth; buoyancy only adds lift
           above neutral, while a low slider value must not overpower swim
           input and make every player sink uncontrollably. */
        if(water->buoyancy>1.05f)
            player->vertical_velocity += player->settings.gravity*
                ((water->buoyancy-1.05f)/density)*dt;
        player->vertical_velocity += (target-player->vertical_velocity)*drag;
    }else player->vertical_velocity -= player->settings.gravity*dt;
    if (player->vertical_velocity < -50.0f)
        player->vertical_velocity = -50.0f;
    next_y = old_y + player->vertical_velocity*dt;
    ec_move_capsule(scene, root, cache, &player->transform,
                    (Vector3){0.0f, next_y-old_y, 0.0f},
                    player->height,
                    &player->grounded);
    if (player->vertical_velocity < 0.0f && player->grounded)
        player->vertical_velocity = 0.0f;
    (void)was_grounded;
}

static void fps_scene_camera(const GclScene *scene,
                            const EditorCamera *editor,
                            Camera3D *camera) {
    const GclTransform *start;
    GclEntity player_entity;
    GclTransform transform;
    float yaw;
    float pitch;
    GclFpsPlayerSettings settings;
    Vector3 position;
    if (!gcl_scene_fps_player_find(scene, &player_entity, &start)) {
        camera->position = editor_camera_position(editor);
        camera->target = editor->target;
        camera->up = (Vector3){ 0.0f, 1.0f, 0.0f };
        return;
    }
    if (gcl_scene_fps_player_camera_get(scene, player_entity) ==
        GCL_FPS_CAMERA_DEFAULT) {
        camera->position = editor_camera_position(editor);
        camera->target = editor->target;
        camera->up = (Vector3){ 0.0f, 1.0f, 0.0f };
        return;
    }
    {
        transform = *start;
    }
    gcl_scene_fps_player_settings_get(scene,player_entity,&settings);
    yaw = transform.rotation_degrees[0] * (float)(PI / 180.0);
    pitch = transform.rotation_degrees[1] * (float)(PI / 180.0);
    position = (Vector3) {
        transform.position[0],
        transform.position[1] + settings.height,
        transform.position[2]
    };
    if (gcl_scene_fps_player_camera_get(scene, player_entity) ==
        GCL_FPS_CAMERA_ACTION_3D) {
        Vector3 forward = fps_forward(yaw, 0.0f);
        camera->position = Vector3Add(
            (Vector3){ position.x, transform.position[1] + settings.height*0.89f, position.z },
            Vector3Scale(forward, -4.0f));
        camera->target = (Vector3) {
            transform.position[0],
            transform.position[1] + settings.height*0.67f,
            transform.position[2]
        };
    } else {
        camera->position = position;
        camera->target = Vector3Add(position, fps_forward(yaw, pitch));
    }
    camera->up = (Vector3){ 0.0f, 1.0f, 0.0f };
}

static void update_fps_player(const GclScene *scene, const char *root,
                              ModelCache *cache, FpsPlayer *player,
                              Camera3D *camera, float dt) {
    float yaw = player->transform.rotation_degrees[0] * (float)(PI / 180.0);
    float pitch = player->transform.rotation_degrees[1] * (float)(PI / 180.0);
    Vector2 mouse = GetMouseDelta();
    float strafe = 0.0f;
    float advance = 0.0f;
    int crouching = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    GclWater current_water;
    Vector3 feet={player->transform.position[0],player->transform.position[1],
        player->transform.position[2]};
    float water_surface=0.0f;
    int has_surface=water_surface_at(scene,root,cache,feet,&current_water,
                                     &water_surface);
    float water_depth=has_surface?water_surface-feet.y:0.0f;
    float swim_threshold=player->height*0.60f;
    int swimming=has_surface&&
        (player->swimming?water_depth>swim_threshold-0.15f:
                          water_depth>=swim_threshold);
    float swim_vertical=0.0f;
    float speed = swimming ? current_water.swim_speed : crouching
        ? player->settings.crouch_speed
        : ((IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT))
            ? player->settings.sprint_speed : player->settings.walk_speed);
    Vector3 movement;
    Vector3 forward;
    Vector3 camera_position;
    int was_grounded = player->grounded;
    int was_swimming = player->swimming;
    float wanted_height = crouching
        ? fmaxf(0.5f,player->settings.height*0.75f)
        : player->settings.height;
    float stance_blend;
    if (dt > 0.0333f) dt = 0.0333f;
    player->swimming=swimming;
    player->water_present=has_surface;
    player->water_surface=water_surface;
    player->water_submerge=has_surface?
        fmaxf(0.0f,fminf(1.0f,water_depth/fmaxf(player->height,0.1f))):0.0f;
    if(has_surface)player->water=current_water;
    stance_blend = 12.0f * dt;
    if (stance_blend < 0.08f) stance_blend = 0.08f;
    if (stance_blend > 1.0f) stance_blend = 1.0f;
    player->height += (wanted_height - player->height) * stance_blend;
    if (swimming && !was_swimming)
        player->vertical_velocity = 0.0f;
    yaw -= mouse.x * 0.0026179933f;
    pitch -= mouse.y * 0.0026179933f;
    if (pitch > 1.55334f) pitch = 1.55334f;
    if (pitch < -1.55334f) pitch = -1.55334f;
    if (IsKeyDown(KEY_W)) advance += 1.0f;
    if (IsKeyDown(KEY_S)) advance -= 1.0f;
    if (IsKeyDown(KEY_D)) strafe += 1.0f;
    if (IsKeyDown(KEY_A)) strafe -= 1.0f;
    if(swimming){
        swim_vertical=sinf(pitch)*advance+
            (IsKeyDown(KEY_SPACE)?1.0f:0.0f)-
            ((IsKeyDown(KEY_LEFT_CONTROL)||IsKeyDown(KEY_RIGHT_CONTROL))?1.0f:0.0f);
        if(swim_vertical>1.0f)swim_vertical=1.0f;
        if(swim_vertical< -1.0f)swim_vertical=-1.0f;
        advance*=cosf(pitch);
    }
    forward = (Vector3){ sinf(yaw), 0.0f, cosf(yaw) };
    movement = Vector3Add(
        Vector3Scale(forward, advance),
        Vector3Scale((Vector3){ -cosf(yaw), 0.0f, sinf(yaw) }, strafe));
    if (Vector3Length(movement) > 0.0f)
        movement = Vector3Scale(Vector3Normalize(movement), speed * dt);
    move_fps_player_horizontal(scene, root, cache, &player->transform,
                               movement, player->height, &player->grounded);
    if (!swimming && IsKeyPressed(KEY_SPACE) && was_grounded) {
        player->vertical_velocity = player->settings.jump_speed;
        player->grounded = 0;
        was_grounded = 0;
    }
    update_fps_player_vertical(scene, root, cache, player, dt, was_grounded,
                               swimming?&current_water:NULL,swim_vertical);
    player->transform.rotation_degrees[0] = yaw * (float)(180.0 / PI);
    player->transform.rotation_degrees[1] = pitch * (float)(180.0 / PI);
    camera_position = (Vector3) {
        player->transform.position[0],
        player->transform.position[1] + player->height,
        player->transform.position[2]
    };
    if (player->camera_mode == GCL_FPS_CAMERA_ACTION_3D) {
        Vector3 forward = fps_forward(yaw, 0.0f);
        camera->position = Vector3Add(
            (Vector3){ camera_position.x,
                       player->transform.position[1] + 1.6f,
                       camera_position.z },
            Vector3Scale(forward, -4.0f));
        camera->target = (Vector3) {
            player->transform.position[0],
            player->transform.position[1] + 1.2f,
            player->transform.position[2]
        };
    } else {
        camera->position = camera_position;
        camera->target = Vector3Add(camera_position, fps_forward(yaw, pitch));
    }
    camera->up = (Vector3){ 0.0f, 1.0f, 0.0f };
}

static void enter_playtest(const GclScene *scene, const EditorCamera *editor,
                           FpsPlayer *player, int has_cursor,
                           Vector3 cursor_position, char *feedback,
                           size_t feedback_capacity) {
    const GclTransform *start;
    GclEntity player_entity;
    int has_player = gcl_scene_fps_player_find(scene, &player_entity, &start);
    player->camera_mode = has_player
        ? gcl_scene_fps_player_camera_get(scene, player_entity)
        : GCL_FPS_CAMERA_DEFAULT;
    player->controls_enabled = has_player &&
        player->camera_mode != GCL_FPS_CAMERA_DEFAULT;
    if (player->controls_enabled) {
        player->transform = *start;
    } else {
        player->transform = (GclTransform) {
            { editor->target.x, editor->target.y, editor->target.z },
            { (editor->yaw + (float)PI) * (float)(180.0 / PI),
              -editor->pitch * (float)(180.0 / PI), 0.0f },
            { 1.0f, 1.0f, 1.0f }
        };
    }
    player->vertical_velocity = 0.0f;
    player->grounded = 0;
    player->settings=(GclFpsPlayerSettings){5.0f,8.75f,2.25f,6.0f,9.8f,1.8f};
    if(has_player)
        gcl_scene_fps_player_settings_get(scene,player_entity,&player->settings);
    player->height = player->settings.height;
    if (player->controls_enabled) {
        snprintf(feedback, feedback_capacity,
            player->camera_mode == GCL_FPS_CAMERA_ACTION_3D
                ? "Action Camera 3D playtest" : "FPS playtest");
    } else if (has_player) {
        snprintf(feedback, feedback_capacity,
                 "Default Camera playtest");
    } else {
        snprintf(feedback, feedback_capacity,
                 "FPS Player disabled: using editor camera");
    }
}

static void exit_playtest(EditorCamera *editor, const FpsPlayer *player,
                          int editor_window_width, int editor_window_height,
                          char *feedback, size_t feedback_capacity,
                          double *feedback_until) {
    EnableCursor();
    SetWindowMinSize(1024, 640);
    SetWindowSize(editor_window_width, editor_window_height);
    editor->target = (Vector3) {
        player->transform.position[0],
        player->transform.position[1],
        player->transform.position[2]
    };
    editor->yaw = player->transform.rotation_degrees[0] *
        (float)(PI / 180.0) - (float)PI;
    editor->pitch = -player->transform.rotation_degrees[1] *
        (float)(PI / 180.0);
    if (editor->distance < 8.0f) editor->distance = 8.0f;
    snprintf(feedback, feedback_capacity, "Returned to scene editor");
    if (feedback_until) *feedback_until = GetTime() + 2.0;
}

static int ensure_default_fps_player(GclScene *scene,
                                     const char *project_file,
                                     char *error, size_t error_capacity) {
    unsigned int suffix;
    char stable_id[64];
    GclTransform transform = {
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclEntity player;
    if (gcl_scene_fps_player_component_find(scene, NULL, NULL)) return 1;
    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "FPS Player");
        else snprintf(stable_id, sizeof(stable_id), "FPS Player %u", suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &player)) break;
    }
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, NULL, &player,
                                 error, error_capacity)) {
        if (suffix == 1000000)
            snprintf(error, error_capacity, "no free FPS Player entity name");
        return 0;
    }
    if (!gcl_scene_fps_player_set(scene, player, 1, error, error_capacity) ||
        !gcl_scene_save_project_file(scene, project_file, error,
                                     error_capacity)) {
        gcl_scene_entity_destroy(scene, player, NULL, 0);
        return 0;
    }
    return 1;
}

static int scene_directory_path(const char *root, char *out,
                                size_t capacity) {
    int length = snprintf(out, capacity, "%s/scenes", root);
    return length >= 0 && (size_t)length < capacity;
}

static int ensure_scene_directory(const char *root, char *out,
                                  size_t capacity) {
    if (!scene_directory_path(root, out, capacity)) return 0;
#ifdef _WIN32
    if (_mkdir(out) != 0 && errno != EEXIST) return 0;
#else
    if (mkdir(out, 0755) != 0 && errno != EEXIST) return 0;
#endif
    return 1;
}

static void scene_tab_name(const char *filename, char *out, size_t capacity) {
    size_t length = strlen(filename);
    const char *extension = strrchr(filename, '.');
    if (extension) length = (size_t)(extension - filename);
    if (length >= capacity) length = capacity - 1;
    memcpy(out, filename, length);
    out[length] = '\0';
}

static int load_scene_document(const char *root, const char *filename,
                               SceneDocument *documents, size_t *count,
                               char *error, size_t error_capacity) {
    SceneDocument *document;
    int length;
    if (*count >= GCL_ENGINE_MAX_SCENES) {
        snprintf(error, error_capacity, "project exceeds %d open scenes",
                 GCL_ENGINE_MAX_SCENES);
        return 0;
    }
    document = &documents[*count];
    memset(document, 0, sizeof(*document));
    length = snprintf(document->path, sizeof(document->path),
                      "%s/scenes/%s", root, filename);
    if (length < 0 || (size_t)length >= sizeof(document->path)) {
        snprintf(error, error_capacity, "scene path is too long: %s", filename);
        return 0;
    }
    scene_tab_name(filename, document->tab.name,
                   sizeof(document->tab.name));
    document->scene = gcl_scene_load_project_file(
        document->path, error, error_capacity);
    if (!document->scene) return 0;
    if (!ensure_default_fps_player(document->scene, document->path,
                                   error, error_capacity)) {
        gcl_scene_destroy(document->scene);
        document->scene = NULL;
        return 0;
    }
    /* Tab name comes from the .gclscene filename stem (see rename path). */
    (*count)++;
    return 1;
}

static int load_scene_documents(const char *root, SceneDocument *documents,
                                size_t *count, char *error,
                                size_t error_capacity) {
    char directory[GCL_ENGINE_PATH_CAPACITY];
    if (!scene_directory_path(root, directory, sizeof(directory))) {
        snprintf(error, error_capacity, "scene directory path is too long");
        return 0;
    }
#ifdef _WIN32
    {
        char pattern[GCL_ENGINE_PATH_CAPACITY];
        WIN32_FIND_DATAA data;
        HANDLE search;
        int length = snprintf(pattern, sizeof(pattern), "%s\\*.gclscene",
                              directory);
        if (length < 0 || (size_t)length >= sizeof(pattern)) {
            snprintf(error, error_capacity, "scene search path is too long");
            return 0;
        }
        search = FindFirstFileA(pattern, &data);
        if (search == INVALID_HANDLE_VALUE) {
            DWORD find_error = GetLastError();
            return find_error == ERROR_FILE_NOT_FOUND ||
                find_error == ERROR_PATH_NOT_FOUND;
        }
        do {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !load_scene_document(root, data.cFileName, documents, count,
                                     error, error_capacity)) {
                FindClose(search);
                return 0;
            }
        } while (FindNextFileA(search, &data));
        FindClose(search);
    }
#else
    {
        DIR *stream = opendir(directory);
        struct dirent *entry;
        if (!stream) {
            if (errno == ENOENT) return 1;
            snprintf(error, error_capacity, "cannot read scene directory '%s': %s",
                     directory, strerror(errno));
            return 0;
        }
        while ((entry = readdir(stream)) != NULL) {
            size_t length = strlen(entry->d_name);
            if (length <= 9 ||
                strcmp(entry->d_name + length - 9, ".gclscene") != 0)
                continue;
            if (!load_scene_document(root, entry->d_name, documents, count,
                                     error, error_capacity)) {
                closedir(stream);
                return 0;
            }
        }
        closedir(stream);
    }
#endif
    return 1;
}

static int create_scene_document(const char *root, SceneDocument *documents,
                                 size_t *count,
                                 char *error, size_t error_capacity) {
    char directory[GCL_ENGINE_PATH_CAPACITY];
    char filename[96];
    char path[GCL_ENGINE_PATH_CAPACITY];
    unsigned int suffix;
    int length;
    FILE *file;
    if (!ensure_scene_directory(root, directory, sizeof(directory))) {
        snprintf(error, error_capacity, "cannot create project scenes directory");
        return 0;
    }
    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(filename, sizeof(filename), "Scene.gclscene");
        else snprintf(filename, sizeof(filename), "Scene%u.gclscene", suffix);
        length = snprintf(path, sizeof(path), "%s/%s", directory, filename);
        if (length < 0 || (size_t)length >= sizeof(path)) {
            snprintf(error, error_capacity, "new scene path is too long");
            return 0;
        }
        file = fopen(path, "rb");
        if (!file) break;
        fclose(file);
    }
    if (suffix == 1000000) {
        snprintf(error, error_capacity, "no free scene filename");
        return 0;
    }
    file = fopen(path, "wb");
    if (!file) {
        snprintf(error, error_capacity, "cannot create scene file '%s': %s",
                 path, strerror(errno));
        return 0;
    }
    {
        int write_failed =
            fputs("{\"ecs\":{\"schema_version\":1,\"entities\":[]}}", file) < 0;
        int close_failed = fclose(file) != 0;
        if (write_failed || close_failed) {
            remove(path);
            snprintf(error, error_capacity,
                     "cannot initialize scene file '%s'", path);
            return 0;
        }
    }
    if (!load_scene_document(root, filename, documents, count,
                             error, error_capacity)) {
        remove(path);
        return 0;
    }
    {
        SceneDocument *created = &documents[*count - 1];
        if (!gcl_scene_save_project_file(created->scene, created->path,
                                         error, error_capacity)) {
            gcl_scene_destroy(created->scene);
            created->scene = NULL;
            (*count)--;
            remove(path);
            return 0;
        }
    }
    return 1;
}

static int run_preview(const char *project_file) {
    char root[GCL_ENGINE_PATH_CAPACITY];
    char error[512];
    char feedback[256] = "";
    char *active_scene_file;
    GclScene *scene;
    SceneDocument documents[GCL_ENGINE_MAX_SCENES] = { 0 };
    GclEngineSceneTab scene_tabs[GCL_ENGINE_MAX_SCENES] = { 0 };
    size_t scene_count = 1;
    size_t active_scene_tab = 0;
    size_t previous_scene_tab = 0;
    ModelCache cache = { 0 };
    SceneAudioRuntime audio_runtime = { 0 };
    Camera3D camera = { 0 };
    EditorCamera editor = { 0 };
    FpsPlayer player = { 0 };
    GclEngineUi ui;
    GclGameSettings game_settings;
    RenderTexture2D playtest_target = { 0 };
    Vector3 cursor_position = { 0 };
    double feedback_until = 0.0;
    int editor_window_width = 1280;
    int editor_window_height = 800;
    int playtest = 0;
    int target_fps = 60;
    int has_cursor = 0;
    int create_scene_requested = 0;
    int delete_scene_requested = 0;
    int result = 1;

    if (!project_directory(project_file, root, sizeof(root))) {
        fprintf(stderr, "gcl-engine: project path is too long\n");
        return 1;
    }
    scene = gcl_scene_load_project_file(project_file, error, sizeof(error));
    if (!scene) {
        fprintf(stderr, "gcl-engine: %s\n", error);
        return 1;
    }
    documents[0].scene = scene;
    snprintf(documents[0].tab.name, sizeof(documents[0].tab.name), "Main");
    if (snprintf(documents[0].path, sizeof(documents[0].path), "%s",
                 project_file) < 0 ||
        strlen(project_file) >= sizeof(documents[0].path)) {
        fprintf(stderr, "gcl-engine: project file path is too long\n");
        gcl_scene_destroy(scene);
        return 1;
    }
    if (!ensure_default_fps_player(scene, project_file, error, sizeof(error))) {
        fprintf(stderr, "gcl-engine: could not initialize default FPS Player: %s\n",
                error);
        gcl_scene_destroy(scene);
        return 1;
    }
    {
        GclGameSettings gs;
        gcl_scene_game_settings_get(scene, &gs);
        if (gs.loading_title[0])
            snprintf(documents[0].tab.name,
                     sizeof(documents[0].tab.name), "%.63s",
                     gs.loading_title);
    }
    {
        /* The Project Explorer scans assets/ every frame; create it once
           here so a missing directory does not warn on every frame. */
        char assets_directory[GCL_ENGINE_PATH_CAPACITY];
        if (!ensure_assets_directory(root, assets_directory,
                                     sizeof(assets_directory)))
            fprintf(stderr,
                    "gcl-engine: could not create project assets directory\n");
    }
    if (!load_scene_documents(root, documents, &scene_count,
                              error, sizeof(error))) {
        size_t i;
        fprintf(stderr, "gcl-engine: could not load project scenes: %s\n",
                error);
        for (i = 0; i < scene_count; ++i)
            gcl_scene_destroy(documents[i].scene);
        return 1;
    }
    {
        size_t i;
        for (i = 0; i < scene_count; ++i)
            scene_tabs[i] = documents[i].tab;
    }
    active_scene_file = documents[active_scene_tab].path;

    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(1280, 800, "GCL Engine");
    if (!IsWindowReady()) {
        fprintf(stderr, "gcl-engine: could not initialize the engine window\n");
        {
            size_t i;
            for (i = 0; i < scene_count; ++i)
                gcl_scene_destroy(documents[i].scene);
        }
        return 1;
    }
    SetExitKey(KEY_NULL);
    SetWindowMinSize(1024, 640);
    if (!model_cache_init_outline_shader(&cache)) {
        fprintf(stderr,
                "gcl-engine: selection outline disabled because its shader could not be initialized\n");
    }
    if (!model_cache_init_lighting_shader(&cache)) {
        fprintf(stderr,
                "gcl-engine: could not initialize the HDR lighting shader\n");
        goto cleanup;
    }
    if (!model_cache_init_water_shader(&cache)) {
        fprintf(stderr, "gcl-engine: could not initialize water shader\n");
        goto cleanup;
    }
    if (!model_cache_init_underwater_shader(&cache))
        fprintf(stderr,"gcl-engine: underwater screen effect unavailable\n");
    if (!model_cache_init_skybox_shader(&cache)) {
        fprintf(stderr,
                "gcl-engine: could not initialize the HDR skybox shader\n");
        goto cleanup;
    }
    camera.up = (Vector3){ 0.0f, 1.0f, 0.0f };
    camera.fovy = 45.0f;
    camera.projection = CAMERA_PERSPECTIVE;
    editor.yaw = (float)(PI / 4.0);
    editor.pitch = 0.48f;
    if (!gcl_engine_ui_init(&ui, scene, project_file, scene)) goto cleanup;
    gcl_engine_ui_get_game_settings(&ui, &game_settings);
    target_fps = game_settings.lock_60_fps ? 60 : 0;
    SetTargetFPS(target_fps);
    if (!resize_playtest_target(&playtest_target,
            game_settings.render_width, game_settings.render_height))
        goto cleanup;

    {
        size_t i;
        for (i = 0; i < scene_count; ++i) {
            if (!preload_scene_models(documents[i].scene, root, &cache,
                                      error, sizeof(error))) {
                fprintf(stderr,
                        "gcl-engine: scene model preload failed: %s\n", error);
                goto cleanup;
            }
        }
    }
    frame_editor_camera(scene, root, &cache, &editor);
    update_editor_camera(&editor, &camera, 0,
                         gcl_engine_ui_orbit_sensitivity(&ui));
    result = 0;
    while (!WindowShouldClose()) {
        float frame_time = GetFrameTime();
        if (IsFileDropped()) {
            FilePathList dropped = LoadDroppedFiles();
            char assets_directory[GCL_ENGINE_PATH_CAPACITY];
            size_t imported_count = 0;
            size_t failed_count = 0;
            unsigned int dropped_index;
            if (!ensure_assets_directory(root, assets_directory,
                                         sizeof(assets_directory))) {
                snprintf(feedback, sizeof(feedback),
                         "Could not create project assets directory");
                feedback_until = GetTime() + 5.0;
                failed_count = dropped.count;
            } else {
                for (dropped_index = 0; dropped_index < dropped.count;
                     ++dropped_index) {
                    char destination[GCL_ENGINE_PATH_CAPACITY];
                    const char *filename =
                        GetFileName(dropped.paths[dropped_index]);
                    int length;
                    if (DirectoryExists(dropped.paths[dropped_index])) {
                        failed_count++;
                        fprintf(stderr,
                            "gcl-engine: importing directories is not supported: '%s'\n",
                            dropped.paths[dropped_index]);
                        continue;
                    }
                    if (!engine_asset_supported(dropped.paths[dropped_index])) {
                        failed_count++;
                        fprintf(stderr,
                            "gcl-engine: unsupported asset type: '%s'\n",
                            dropped.paths[dropped_index]);
                        continue;
                    }
                    length = snprintf(destination, sizeof(destination),
                                      "%s/%s", assets_directory, filename);
                    if (length < 0 || (size_t)length >= sizeof(destination) ||
                        !import_asset_file(dropped.paths[dropped_index],
                                           destination)) {
                        failed_count++;
                        fprintf(stderr,
                            "gcl-engine: could not import asset '%s' (destination may already exist)\n",
                            dropped.paths[dropped_index]);
                    } else {
                        imported_count++;
                    }
                }
                if (imported_count > 0) {
                    snprintf(feedback, sizeof(feedback),
                        "Imported %zu asset%s%s", imported_count,
                        imported_count == 1 ? "" : "s",
                        failed_count ? "; some imports failed" : "");
                    feedback_until = GetTime() + 4.0;
                } else if (failed_count > 0) {
                    snprintf(feedback, sizeof(feedback),
                             "Asset import failed; see stderr for details");
                    feedback_until = GetTime() + 5.0;
                }
            }
            UnloadDroppedFiles(dropped);
        }
        if (active_scene_tab >= scene_count) active_scene_tab = 0;
        if (active_scene_tab != previous_scene_tab) {
            scene = documents[active_scene_tab].scene;
            active_scene_file = documents[active_scene_tab].path;
            gcl_engine_ui_scene_changed(&ui, scene);
            has_cursor = 0;
            frame_editor_camera(scene, root, &cache, &editor);
            update_editor_camera(&editor, &camera, 0,
                                 gcl_engine_ui_orbit_sensitivity(&ui));
            gcl_engine_ui_get_game_settings(&ui, &game_settings);
            if (playtest_target.texture.width != game_settings.render_width ||
                playtest_target.texture.height != game_settings.render_height) {
                if (!resize_playtest_target(&playtest_target,
                        game_settings.render_width,
                        game_settings.render_height))
                    goto cleanup;
            }
            previous_scene_tab = active_scene_tab;
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            if (playtest) {
                playtest = 0;
                stop_scene_audio(&audio_runtime);
                exit_playtest(&editor, &player, editor_window_width,
                              editor_window_height, feedback, sizeof(feedback),
                              &feedback_until);
            } else if (ui.snap_menu_open || ui.add_menu_open) {
                ui.snap_menu_open = 0;
                ui.add_menu_open = 0;
            } else if (ui.rename_active) {
                ui.rename_active = 0;
            } else if (ui.active_transform_field >= 0) {
                /* Cancel the pending transform edit instead of quitting. */
                ui.active_transform_field = -1;
            } else if (ui.camera_dropdown_edit_mode ||
                       ui.theme_dropdown_edit_mode ||
                       ui.skybox_dropdown_edit_mode || ui.sig_action_open ||
                       ui.ui2d_label_edit || ui.btn_anchor_edit ||
                       ui.img_anchor_edit || ui.sig_target_edit ||
                       ui.scene_name_editing) {
                ui.camera_dropdown_edit_mode = 0;
                ui.theme_dropdown_edit_mode = 0;
                ui.skybox_dropdown_edit_mode = 0;
                ui.sig_action_open = 0;
                ui.ui2d_label_edit = 0;
                ui.btn_anchor_edit = 0;
                ui.img_anchor_edit = 0;
                ui.sig_target_edit = 0;
                ui.scene_name_editing = 0;
            } else if (ui.scene_tree_focused) {
                ui.scene_tree_focused = 0;
            } else {
                break;
            }
        }
        if (frame_time > 0.1f) frame_time = 0.1f;
        if (playtest) {
            update_scene_audio(&audio_runtime);
            /* 2D UI button signal execution */
            handle_ui_button_signals(scene,
                game_settings.render_width, game_settings.render_height,
                documents, scene_count, &active_scene_tab,
                feedback, sizeof(feedback), &feedback_until);
            if (IsKeyPressed(KEY_F5)) {
                playtest = 0;
                stop_scene_audio(&audio_runtime);
                exit_playtest(&editor, &player, editor_window_width,
                              editor_window_height, feedback,
                              sizeof(feedback), &feedback_until);
            } else {
                if (player.controls_enabled)
                    update_fps_player(scene, root, &cache, &player, &camera,
                                      frame_time);
            }
        } else {
            int pointer_in_viewport = !ui.snap_menu_open &&
                !ui.add_menu_open &&
                !gcl_engine_ui_is_2d(&ui) &&
                gcl_engine_ui_mouse_in_viewport(
                    &ui, GetScreenWidth(), GetScreenHeight(), GetMousePosition());
            update_editor_camera(&editor, &camera, pointer_in_viewport,
                                 gcl_engine_ui_orbit_sensitivity(&ui));
            if (pointer_in_viewport &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                GclEntity selected_entity;
                Ray ray = GetScreenToWorldRay(GetMousePosition(), camera);
                if (scene_entity_from_ray(scene, root, &cache, ray,
                                          &selected_entity))
                    gcl_engine_ui_select_entity(&ui, scene, selected_entity);
                else
                    gcl_engine_ui_select_entity(&ui, scene,
                        (GclEntity){ UINT32_MAX, 0 });
            }
            if (pointer_in_viewport &&
                IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
                if (cursor_position_from_ray(scene, root, &cache,
                        GetScreenToWorldRay(GetMousePosition(), camera),
                        editor.target,
                        &cursor_position)) {
                    int moving = has_cursor &&
                        (IsKeyDown(KEY_LEFT_SHIFT) ||
                         IsKeyDown(KEY_RIGHT_SHIFT));
                    has_cursor = 1;
                    snprintf(feedback, sizeof(feedback),
                             moving ? "3D cursor moved" : "3D cursor placed");
                    feedback_until = GetTime() + 2.0;
                }
            }
            if (IsKeyPressed(KEY_P) && ui.active_transform_field < 0 &&
                !ui.rename_active && !ui.snap_menu_open &&
                !ui.add_menu_open) {
                Vector3 spawn_position = has_cursor
                    ? cursor_position : editor.target;
                if (save_fps_player_start(scene, active_scene_file, &editor,
                                          spawn_position, feedback,
                                          sizeof(feedback)))
                    fprintf(stdout, "gcl-engine: FPS player start saved\n");
                feedback_until = GetTime() + 3.0;
            }
        }
        BeginDrawing();
        ClearBackground((Color){ 30, 33, 39, 255 });
        if (playtest) {
            BeginTextureMode(playtest_target);
            ClearBackground((Color){ 30, 33, 39, 255 });
            if (!draw_skybox_background(scene, root, &cache, camera,
                    playtest_target.texture.width,
                    playtest_target.texture.height)) {
                EndTextureMode();
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed to draw scene skybox\n");
                result = 1;
                goto cleanup;
            }
            BeginMode3D(camera);
            if (!draw_scene(scene, root, &cache, camera.position)) {
                EndMode3D();
                EndTextureMode();
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed while drawing the scene\n");
                result = 1;
                goto cleanup;
            }
            EndMode3D();
            /* 2D UI overlay — render texture uzerinde piksel koordinatlarda */
            draw_ui_entities_2d(scene,
                                playtest_target.texture.width,
                                playtest_target.texture.height,
                                &cache, root, 1);
            EndTextureMode();
            draw_underwater_texture(&cache, playtest_target, &camera, &player);
        } else if (!gcl_engine_ui_is_2d(&ui)) {
            if (!draw_skybox_background(scene, root, &cache, camera,
                                        GetScreenWidth(), GetScreenHeight())) {
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed to draw scene skybox\n");
                result = 1;
                goto cleanup;
            }
            BeginMode3D(camera);
            if (gcl_engine_ui_show_grid(&ui)) DrawGrid(20, 1.0f);
            if (!draw_scene(scene, root, &cache, camera.position)) {
                EndMode3D();
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed while drawing the scene\n");
                result = 1;
                goto cleanup;
            }
            draw_fps_player_start(scene);
            if (ui.selected_entity != SIZE_MAX) {
                GclEntity selected;
                if (gcl_scene_entity_at(scene, ui.selected_entity, NULL,
                                        &selected, NULL, NULL))
                    draw_selected_outline(scene, root, &cache, selected);
            }
            if (has_cursor) draw_3d_cursor(cursor_position);
            draw_light_gizmos(scene, &editor, camera.position,
                              ui.selected_light_index);
            EndMode3D();
        } else {
            Camera3D canvas_camera = camera;
            fps_scene_camera(scene, &editor, &canvas_camera);
            BeginTextureMode(playtest_target);
            ClearBackground((Color){ 30, 33, 39, 255 });
            if (!draw_skybox_background(scene, root, &cache, canvas_camera,
                    playtest_target.texture.width,
                    playtest_target.texture.height)) {
                EndTextureMode();
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed to draw scene skybox\n");
                result = 1;
                goto cleanup;
            }
            BeginMode3D(canvas_camera);
            if (!draw_scene(scene, root, &cache, canvas_camera.position)) {
                EndMode3D();
                EndTextureMode();
                EndDrawing();
                fprintf(stderr, "gcl-engine: failed while drawing the 2D camera preview\n");
                result = 1;
                goto cleanup;
            }
            EndMode3D();
            /* 2D UI overlay in editor canvas preview */
            draw_ui_entities_2d(scene,
                                playtest_target.texture.width,
                                playtest_target.texture.height,
                                &cache, root, 0);
            EndTextureMode();
        }
        if (playtest) {
            DrawText(player.camera_mode == GCL_FPS_CAMERA_ACTION_3D
                ? "Action Camera 3D | WASD move | mouse orbit | F5/Esc editor"
                : player.camera_mode == GCL_FPS_CAMERA_DEFAULT
                    ? "Playtest | Default Camera | F5/Esc editor"
                    : player.controls_enabled
                        ? "FPS Playtest | WASD move | Shift run | mouse look | F5/Esc editor"
                        : "Playtest | FPS Player disabled | F5/Esc editor",
                12, 12, 18, DARKGRAY);
            if (feedback[0] && GetTime() < feedback_until)
                DrawText(feedback, 12, 38, 16, DARKGRAY);
        } else {
            size_t entity_count_before_ui = gcl_scene_entity_count(scene);
            int play_requested = gcl_engine_ui_draw(
                &ui, scene, active_scene_file, editor.target,
                playtest_target.texture, scene_tabs, scene_count,
                &active_scene_tab, &create_scene_requested,
                &delete_scene_requested,
                &cursor_position, &has_cursor,
                feedback, sizeof(feedback), &feedback_until);
            if (ui.import_requested) {
                char assets_directory[GCL_ENGINE_PATH_CAPACITY];
                char destination[GCL_ENGINE_PATH_CAPACITY];
                char *source_path = NULL;
                int dialog_available = 0;
                ui.import_requested = 0;
                if (!ensure_assets_directory(root, assets_directory,
                                             sizeof(assets_directory))) {
                    snprintf(feedback, sizeof(feedback),
                             "Could not create project assets directory");
                    feedback_until = GetTime() + 5.0;
                } else {
                    source_path = gcl_engine_native_dialog(
                        0, assets_directory, &dialog_available);
                    if (source_path) {
                        const char *filename = GetFileName(source_path);
                        int length;
                        if (!engine_asset_supported(source_path)) {
                            snprintf(feedback, sizeof(feedback),
                                "Unsupported asset type; choose a model, texture, HDR or audio file");
                            feedback_until = GetTime() + 5.0;
                        } else {
                            length = snprintf(destination,
                                sizeof(destination), "%s/%s",
                                assets_directory, filename);
                            if (length < 0 ||
                                (size_t)length >= sizeof(destination)) {
                                snprintf(feedback, sizeof(feedback),
                                         "Asset destination path is too long");
                                feedback_until = GetTime() + 5.0;
                            } else if (import_asset_file(source_path,
                                                         destination)) {
                                snprintf(feedback, sizeof(feedback),
                                         "Imported %s", filename);
                                feedback_until = GetTime() + 4.0;
                            } else {
                                snprintf(feedback, sizeof(feedback),
                                    "Could not import %s (name exists or file is unreadable)",
                                    filename);
                                feedback_until = GetTime() + 5.0;
                            }
                        }
                        free(source_path);
                    } else if (!dialog_available) {
                        snprintf(feedback, sizeof(feedback),
                            "Install Zenity or KDialog to use the Import button");
                        feedback_until = GetTime() + 5.0;
                    }
                }
            }
            if (gcl_scene_entity_count(scene) > entity_count_before_ui ||
                ui.scene_assets_changed) {
                if (ui.scene_assets_changed)
                    model_cache_clear_assets(&cache);
                ui.scene_assets_changed = 0;
                if (!preload_scene_models(scene, root, &cache,
                                          error, sizeof(error))) {
                    fprintf(stderr,
                            "gcl-engine: scene model preload failed: %s\n",
                            error);
                    snprintf(feedback, sizeof(feedback),
                             "Model load failed: %.190s", error);
                    feedback_until = GetTime() + 8.0;
                }
            }
            if (create_scene_requested) {
                if (!create_scene_document(root, documents, &scene_count,
                                           error,
                                           sizeof(error))) {
                    snprintf(feedback, sizeof(feedback),
                             "Create scene failed: %.190s", error);
                    feedback_until = GetTime() + 5.0;
                } else {
                    size_t created_index = scene_count - 1;
                    scene_tabs[created_index] = documents[created_index].tab;
                    if (!preload_scene_models(documents[created_index].scene,
                                              root, &cache,
                                              error, sizeof(error))) {
                        fprintf(stderr,
                                "gcl-engine: new scene model preload failed: %s\n",
                                error);
                        EndDrawing();
                        result = 1;
                        goto cleanup;
                    }
                    active_scene_tab = created_index;
                }
            }
            /* Scene rename: Settings panelinden gelen istek */
            if (ui.scene_rename_requested) {
                ui.scene_rename_requested = 0;
                if (ui.scene_rename_buf[0] &&
                    active_scene_tab < scene_count) {
                    char new_name[64];
                    size_t j;
                    int duplicate = 0;
                    snprintf(new_name, sizeof(new_name), "%s",
                             ui.scene_rename_buf);
                    for (j = 0; j < scene_count; ++j) {
                        if (j != active_scene_tab &&
                            strcmp(scene_tabs[j].name, new_name) == 0) {
                            duplicate = 1;
                            break;
                        }
                    }
                    if (duplicate) {
                        snprintf(feedback, sizeof(feedback),
                                 "Scene name already in use: %.100s",
                                 new_name);
                        feedback_until = GetTime() + 4.0;
                        /* Resync the settings buffer to the unchanged tab. */
                        snprintf(ui.scene_rename_buf,
                                 sizeof(ui.scene_rename_buf), "%s",
                                 scene_tabs[active_scene_tab].name);
                    } else if (active_scene_tab == 0) {
                        /* Main tab: persist as the project loading title
                           (the project file carries game_settings). */
                        GclGameSettings gs;
                        char err2[256];
                        err2[0] = '\0';
                        snprintf(scene_tabs[active_scene_tab].name,
                                 sizeof(scene_tabs[active_scene_tab].name),
                                 "%s", new_name);
                        snprintf(documents[active_scene_tab].tab.name,
                                 sizeof(documents[active_scene_tab].tab.name),
                                 "%s", new_name);
                        gcl_scene_game_settings_get(documents[0].scene, &gs);
                        snprintf(gs.loading_title,
                                 sizeof(gs.loading_title), "%s", new_name);
                        if (!gcl_scene_game_settings_set(
                                documents[0].scene, &gs,
                                err2, sizeof(err2)) ||
                            !gcl_scene_save_project_file(
                                documents[0].scene, documents[0].path,
                                err2, sizeof(err2))) {
                            snprintf(feedback, sizeof(feedback),
                                     "Scene rename save failed: %.160s",
                                     err2);
                            feedback_until = GetTime() + 5.0;
                        }
                        gcl_engine_ui_get_game_settings(&ui, &gs);
                    } else {
                        /* Other tabs: the name is the .gclscene filename
                           stem (.gclscene files do not carry game_settings),
                           so persisting a rename means renaming the file. */
                        SceneDocument *doc =
                            &documents[active_scene_tab];
                        char new_path[GCL_ENGINE_PATH_CAPACITY];
                        int length = snprintf(new_path, sizeof(new_path),
                                               "%s/scenes/%s.gclscene",
                                               root, new_name);
                        int name_ok = new_name[0] && strcmp(new_name, ".") &&
                            strcmp(new_name, "..") &&
                            !strchr(new_name, '/') &&
                            !strchr(new_name, '\\');
                        int same_name =
                            strcmp(new_name,
                                   scene_tabs[active_scene_tab].name) == 0;
                        size_t ci;
                        for (ci = 0; name_ok && new_name[ci]; ++ci)
                            if ((unsigned char)new_name[ci] < 0x20)
                                name_ok = 0;
                        if (same_name) {
                            /* Renaming to the current name: nothing to do. */
                        } else if (!name_ok || length < 0 ||
                            (size_t)length >= sizeof(new_path)) {
                            snprintf(feedback, sizeof(feedback),
                                     "Invalid scene name: %.100s",
                                     new_name);
                            feedback_until = GetTime() + 4.0;
                            snprintf(ui.scene_rename_buf,
                                     sizeof(ui.scene_rename_buf), "%s",
                                     scene_tabs[active_scene_tab].name);
                        } else if (FileExists(new_path)) {
                            snprintf(feedback, sizeof(feedback),
                                     "Scene file already exists: %.100s",
                                     new_name);
                            feedback_until = GetTime() + 4.0;
                            snprintf(ui.scene_rename_buf,
                                     sizeof(ui.scene_rename_buf), "%s",
                                     scene_tabs[active_scene_tab].name);
                        } else if (rename(doc->path, new_path) != 0) {
                            snprintf(feedback, sizeof(feedback),
                                     "Scene rename failed: %s",
                                     strerror(errno));
                            feedback_until = GetTime() + 5.0;
                            snprintf(ui.scene_rename_buf,
                                     sizeof(ui.scene_rename_buf), "%s",
                                     scene_tabs[active_scene_tab].name);
                        } else {
                            snprintf(doc->path, sizeof(doc->path), "%s",
                                     new_path);
                            snprintf(scene_tabs[active_scene_tab].name,
                                     sizeof(scene_tabs[active_scene_tab].name),
                                     "%s", new_name);
                            snprintf(doc->tab.name,
                                     sizeof(doc->tab.name), "%s", new_name);
                        }
                    }
                }
            }
            /* Scene tab silme — Main (index 0) silinemez */
            if (delete_scene_requested && active_scene_tab > 0 &&
                active_scene_tab < scene_count) {
                size_t del = active_scene_tab;
                size_t i;
                char deleted_path[GCL_ENGINE_PATH_CAPACITY];
                snprintf(deleted_path, sizeof(deleted_path), "%s",
                         documents[del].path);
                gcl_scene_destroy(documents[del].scene);
                /* Remove the file too, or the scene returns on restart. */
                if (remove(deleted_path) != 0) {
                    snprintf(feedback, sizeof(feedback),
                             "Scene closed but its file could not be "
                             "deleted: %s", strerror(errno));
                    feedback_until = GetTime() + 5.0;
                }
                documents[del].scene = NULL;
                for (i = del; i + 1 < scene_count; ++i) {
                    documents[i]  = documents[i + 1];
                    scene_tabs[i] = scene_tabs[i + 1];
                }
                scene_count--;
                active_scene_tab = del < scene_count ? del : scene_count - 1;
                scene = documents[active_scene_tab].scene;
                active_scene_file = documents[active_scene_tab].path;
                gcl_engine_ui_scene_changed(&ui, scene);
                model_cache_clear_assets(&cache);
                if (!preload_scene_models(scene, root, &cache,
                                          error, sizeof(error))) {
                    snprintf(feedback, sizeof(feedback),
                             "Scene load after delete failed: %.160s", error);
                    feedback_until = GetTime() + 5.0;
                }
                delete_scene_requested = 0;
            }
            if (play_requested) {
                editor_window_width = GetScreenWidth();
                editor_window_height = GetScreenHeight();
                gcl_engine_ui_get_game_settings(&ui, &game_settings);
                if (!start_scene_audio(scene, root, &audio_runtime,
                                       error, sizeof(error))) {
                    snprintf(feedback, sizeof(feedback),
                             "Audio start failed: %.190s", error);
                    feedback_until = GetTime() + 5.0;
                } else {
                    enter_playtest(scene, &editor, &player, has_cursor,
                                   cursor_position,
                                   feedback, sizeof(feedback));
                    playtest = 1;
                    SetWindowMinSize(320, 240);
                    SetWindowSize(game_settings.window_width,
                                  game_settings.window_height);
                    if (player.controls_enabled) DisableCursor();
                    else EnableCursor();
                    feedback_until = GetTime() + 3.0;
                }
            }
            gcl_engine_ui_get_game_settings(&ui, &game_settings);
            if (target_fps != (game_settings.lock_60_fps ? 60 : 0)) {
                target_fps = game_settings.lock_60_fps ? 60 : 0;
                SetTargetFPS(target_fps);
            }
            if (playtest_target.texture.width != game_settings.render_width ||
                playtest_target.texture.height != game_settings.render_height) {
                if (!resize_playtest_target(&playtest_target,
                        game_settings.render_width,
                        game_settings.render_height)) {
                    result = 1;
                    EndDrawing();
                    goto cleanup;
                }
            }
        }
        if (playtest) DrawFPS(12, 64);
        EndDrawing();
    }

cleanup:
    EnableCursor();
    stop_scene_audio(&audio_runtime);
    model_cache_destroy(&cache);
    if (IsRenderTextureValid(playtest_target))
        UnloadRenderTexture(playtest_target);
    gcl_engine_ui_shutdown(&ui);
    CloseWindow();
    {
        size_t i;
        for (i = 0; i < scene_count; ++i)
            gcl_scene_destroy(documents[i].scene);
    }
    return result;
}

int main(int argc, char **argv) {
    if (argc == 2 &&
        (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("Usage: gcl-engine <project.gcdata>\n");
        return 0;
    }
    if (argc != 2) {
        fprintf(stderr, "Usage: gcl-engine <project.gcdata>\n");
        return 2;
    }
    return run_preview(argv[1]);
}
