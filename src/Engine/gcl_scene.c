#include "gcl_scene.h"

#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define GCL_SCENE_MAX_JSON_DEPTH 64
#define GCL_SCENE_MAX_PROJECT_BYTES (64u * 1024u * 1024u)

typedef struct {
    GclEntity handle;
    char *stable_id;
    char *static_model_asset;
    GclMeshMaterial mesh_material;
    int has_mesh_material;
    GclAudioSource audio_source;
    int has_audio_source;
    GclTerrain terrain;
    int has_terrain;
    GclWater water;
    int has_water;
    int fps_player;
    int fps_player_enabled;
    int fps_player_camera;
    GclFpsPlayerSettings fps_player_settings;
    int visible;
    GclUiButton ui_button;
    int has_ui_button;
    GclUiImage ui_image;
    int has_ui_image;
} GclSceneEntity;

struct GclScene {
    GclEcsWorld *world;
    GclSceneEntity *entities;
    size_t entity_count;
    size_t entity_capacity;
    GclGameSettings game_settings;
    GclSceneSettings scene_settings;
};

static int valid_asset_path(const char *path);
static int valid_project_asset_path(const char *path);
static int valid_terrain_source(const char *path);

static void mesh_material_defaults(GclMeshMaterial *material) {
    memset(material, 0, sizeof(*material));
    material->base_color[0] = 1.0f;
    material->base_color[1] = 1.0f;
    material->base_color[2] = 1.0f;
    material->roughness = 0.5f;
    material->emission_color[0] = 1.0f;
    material->emission_color[1] = 1.0f;
    material->emission_color[2] = 1.0f;
}

static int mesh_material_valid(const GclMeshMaterial *material) {
    size_t i;
    if (!material || !isfinite(material->metallic) ||
        material->metallic < 0.0f || material->metallic > 1.0f ||
        !isfinite(material->roughness) || material->roughness < 0.04f ||
        material->roughness > 1.0f ||
        !isfinite(material->emission_strength) ||
        material->emission_strength < 0.0f ||
        material->emission_strength > 16.0f ||
        !memchr(material->texture_asset, '\0',
                sizeof(material->texture_asset)) ||
        !memchr(material->normal_texture_asset, '\0',
                sizeof(material->normal_texture_asset)) ||
        !memchr(material->metallic_texture_asset, '\0',
                sizeof(material->metallic_texture_asset)) ||
        !memchr(material->roughness_texture_asset, '\0',
                sizeof(material->roughness_texture_asset)) ||
        !memchr(material->emission_texture_asset, '\0',
                sizeof(material->emission_texture_asset)) ||
        !memchr(material->ao_texture_asset, '\0',
                sizeof(material->ao_texture_asset)))
        return 0;
    if ((material->texture_asset[0] &&
         !valid_project_asset_path(material->texture_asset)) ||
        (material->normal_texture_asset[0] &&
         !valid_project_asset_path(material->normal_texture_asset)) ||
        (material->metallic_texture_asset[0] &&
         !valid_project_asset_path(material->metallic_texture_asset)) ||
        (material->roughness_texture_asset[0] &&
         !valid_project_asset_path(material->roughness_texture_asset)) ||
        (material->emission_texture_asset[0] &&
         !valid_project_asset_path(material->emission_texture_asset)) ||
        (material->ao_texture_asset[0] &&
         !valid_project_asset_path(material->ao_texture_asset)))
        return 0;
    for (i = 0; i < 3; ++i) {
        if (!isfinite(material->base_color[i]) ||
            material->base_color[i] < 0.0f ||
            material->base_color[i] > 1.0f ||
            !isfinite(material->emission_color[i]) ||
            material->emission_color[i] < 0.0f ||
            material->emission_color[i] > 16.0f)
            return 0;
    }

    return 1;
}

static void audio_source_defaults(GclAudioSource *source) {
    memset(source, 0, sizeof(*source));
    source->volume = 1.0f;
}

static int audio_source_valid(const GclAudioSource *source) {
    return source && source->asset[0] &&
        memchr(source->asset, '\0', sizeof(source->asset)) &&
        valid_project_asset_path(source->asset) &&
        isfinite(source->volume) && source->volume >= 0.0f &&
        source->volume <= 1.0f &&
        (source->loop == 0 || source->loop == 1);
}

static void water_defaults(GclWater *water) {
    memset(water, 0, sizeof(*water));
    water->alpha = 0.5f; water->reflection = 0.5f;
    water->refraction = 0.2f; water->fresnel = 0.5f;
    water->wave_strength = 1.0f; water->wave_speed = 1.0f;
    water->wave_scale = 1.0f; water->foam = 0.15f;
    water->physics_enabled = 1; water->density = 1.0f;
    water->buoyancy = 1.05f; water->drag = 2.5f;
    water->swim_speed = 3.2f;
}

static void fps_player_settings_defaults(GclFpsPlayerSettings *settings) {
    settings->walk_speed=5.0f;
    settings->sprint_speed=8.75f;
    settings->crouch_speed=2.25f;
    settings->jump_speed=6.0f;
    settings->gravity=9.8f;
    settings->height=1.8f;
}

static int fps_player_settings_valid(const GclFpsPlayerSettings *s) {
    return s&&isfinite(s->walk_speed)&&s->walk_speed>=0.0f&&s->walk_speed<=30.0f&&
        isfinite(s->sprint_speed)&&s->sprint_speed>=0.0f&&s->sprint_speed<=40.0f&&
        isfinite(s->crouch_speed)&&s->crouch_speed>=0.0f&&s->crouch_speed<=20.0f&&
        isfinite(s->jump_speed)&&s->jump_speed>=0.0f&&s->jump_speed<=30.0f&&
        isfinite(s->gravity)&&s->gravity>=0.0f&&s->gravity<=40.0f&&
        isfinite(s->height)&&s->height>=0.5f&&s->height<=4.0f;
}

static int water_valid(const GclWater *w) {
    return w && memchr(w->asset, '\0', sizeof(w->asset)) &&
        (!w->asset[0] || valid_project_asset_path(w->asset)) &&
        isfinite(w->alpha) && w->alpha >= 0.0f && w->alpha <= 1.0f &&
        isfinite(w->reflection) && w->reflection >= 0.0f && w->reflection <= 1.0f &&
        isfinite(w->refraction) && w->refraction >= 0.0f && w->refraction <= 1.0f &&
        isfinite(w->fresnel) && w->fresnel >= 0.5f && w->fresnel <= 8.0f &&
        isfinite(w->wave_strength) && w->wave_strength >= 0.0f && w->wave_strength <= 4.0f &&
        isfinite(w->wave_speed) && w->wave_speed >= 0.0f && w->wave_speed <= 8.0f &&
        isfinite(w->wave_scale) && w->wave_scale >= 0.05f && w->wave_scale <= 8.0f &&
        isfinite(w->foam) && w->foam >= 0.0f && w->foam <= 1.0f &&
        (w->physics_enabled == 0 || w->physics_enabled == 1) &&
        isfinite(w->density) && w->density >= 0.1f && w->density <= 5.0f &&
        isfinite(w->buoyancy) && w->buoyancy >= 0.0f && w->buoyancy <= 3.0f &&
        isfinite(w->drag) && w->drag >= 0.0f && w->drag <= 12.0f &&
        isfinite(w->swim_speed) && w->swim_speed >= 0.0f && w->swim_speed <= 20.0f;
}

static void ui_button_defaults(GclUiButton *btn) {
    memset(btn, 0, sizeof(*btn));
    btn->width = 160.0f;
    btn->height = 48.0f;
    btn->anchor = GCL_UI_ANCHOR_TOP_LEFT;
    btn->normal_color  = 0xFF4B3327u; /* dark-brownish, opaque */
    btn->hover_color   = 0xFF6E5040u;
    btn->pressed_color = 0xFF9A7060u;
    btn->text_color    = 0xFFFFFFFFu;
    btn->font_size     = 20;
    btn->text[0]       = '\0';
}

static int ui_button_target_valid(const GclUiButton *b) {
    const char *target = b->on_press_target;
    size_t i;
    if (!memchr(target, '\0', sizeof(b->on_press_target))) return 0;
    for (i = 0; target[i]; ++i)
        if ((unsigned char)target[i] < 0x20 || target[i] == 0x7f) return 0;
    if (b->on_press_action != GCL_UI_BUTTON_ACTION_CALL_GCSF || !target[0])
        return 1;
    /* The playtest passes this target to a shell command. Only accept a
       plain relative path: no absolute prefix, traversal or metacharacters. */
    if (target[0] == '/' || target[0] == '\\') return 0;
    for (i = 0; target[i]; ++i) {
        char c = target[i];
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

static int ui_button_valid(const GclUiButton *b) {
    return b &&
        isfinite(b->x) && isfinite(b->y) &&
        isfinite(b->width)  && b->width  > 0.0f && b->width  <= 4096.0f &&
        isfinite(b->height) && b->height > 0.0f && b->height <= 4096.0f &&
        b->anchor >= 0 && b->anchor < GCL_UI_ANCHOR_COUNT &&
        b->font_size >= 4 && b->font_size <= 256 &&
        memchr(b->text, '\0', sizeof(b->text)) &&
        b->on_press_action >= 0 &&
        b->on_press_action < GCL_UI_BUTTON_ACTION_COUNT &&
        ui_button_target_valid(b);
}

static void ui_image_defaults(GclUiImage *img) {
    memset(img, 0, sizeof(*img));
    img->width  = 128.0f;
    img->height = 128.0f;
    img->anchor = GCL_UI_ANCHOR_TOP_LEFT;
    img->tint   = 0xFFFFFFFFu; /* white — no tint */
    img->scale  = 1.0f;
}

static int ui_image_valid(const GclUiImage *img) {
    return img &&
        isfinite(img->x) && isfinite(img->y) &&
        isfinite(img->width)  && img->width  > 0.0f && img->width  <= 4096.0f &&
        isfinite(img->height) && img->height > 0.0f && img->height <= 4096.0f &&
        img->anchor >= 0 && img->anchor < GCL_UI_ANCHOR_COUNT &&
        isfinite(img->scale) && img->scale > 0.0f && img->scale <= 32.0f &&
        memchr(img->asset, '\0', sizeof(img->asset)) &&
        (!img->asset[0] || valid_project_asset_path(img->asset));
}

static int valid_terrain_source(const char *path) {
    size_t length;
    size_t i;
    static const char extension[] = ".obj";
    if (!valid_project_asset_path(path)) return 0;
    length = strlen(path);
    if (length < sizeof(extension) - 1) return 0;
    path += length - (sizeof(extension) - 1);
    for (i = 0; i < sizeof(extension) - 1; ++i) {
        if (tolower((unsigned char)path[i]) != extension[i]) return 0;
    }
    return 1;
}

static void terrain_defaults(GclTerrain *terrain) {
    memset(terrain, 0, sizeof(*terrain));
    terrain->source = GCL_TERRAIN_SOURCE_GENERATE;
    terrain->size = 50.0f;
    terrain->height_scale = 1.0f;
    terrain->seed = 0;
}

static int terrain_valid(const GclTerrain *terrain) {
    if (!terrain ||
        !memchr(terrain->source_obj, '\0', sizeof(terrain->source_obj)))
        return 0;
    if (!isfinite(terrain->size) || terrain->size < 5.0f || terrain->size > 500.0f)
        return 0;
    if (!isfinite(terrain->height_scale) || terrain->height_scale < 0.0f ||
        terrain->height_scale > 20.0f)
        return 0;
    if (terrain->seed < -1000000 || terrain->seed > 1000000) return 0;
    if (terrain->source == GCL_TERRAIN_SOURCE_GENERATE)
        return terrain->source_obj[0] == '\0';
    if (terrain->source == GCL_TERRAIN_SOURCE_OBJ)
        return !terrain->source_obj[0] ||
            valid_terrain_source(terrain->source_obj);
    return 0;
}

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
} LegacyEngineSettings;

typedef struct {
    const char *text;
    size_t length;
    size_t position;
    char *error;
    size_t error_capacity;
    int failed;
} JsonParser;

static int json_read_boolean(JsonParser *parser, int *out_value);

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} JsonKeySet;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} StringBuilder;

static void set_error(char *error, size_t capacity, const char *format, ...) {
    va_list args;
    if (!error || capacity == 0) return;
    va_start(args, format);
    vsnprintf(error, capacity, format, args);
    va_end(args);
}

static void json_fail(JsonParser *parser, const char *format, ...) {
    va_list args;
    size_t used;
    if (parser->failed) return;
    parser->failed = 1;
    if (!parser->error || parser->error_capacity == 0) return;
    used = (size_t)snprintf(parser->error, parser->error_capacity,
                            "project.gcdata byte %zu: ", parser->position);
    if (used >= parser->error_capacity) return;
    va_start(args, format);
    vsnprintf(parser->error + used, parser->error_capacity - used, format, args);
    va_end(args);
}

static void json_skip_whitespace(JsonParser *parser) {
    while (parser->position < parser->length) {
        char ch = parser->text[parser->position];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') break;
        parser->position++;
    }
}

static int json_expect(JsonParser *parser, char expected) {
    json_skip_whitespace(parser);
    if (parser->position >= parser->length ||
        parser->text[parser->position] != expected) {
        json_fail(parser, "expected '%c'", expected);
        return 0;
    }
    parser->position++;
    return 1;
}

static int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int parse_hex4(JsonParser *parser, size_t position, unsigned *out_value) {
    unsigned value = 0;
    size_t i;
    if (position + 4 > parser->length) return 0;
    for (i = 0; i < 4; ++i) {
        int digit = hex_value(parser->text[position + i]);
        if (digit < 0) return 0;
        value = value * 16u + (unsigned)digit;
    }
    *out_value = value;
    return 1;
}

static size_t append_utf8(char *out, size_t position, unsigned codepoint) {
    if (codepoint < 0x80u) {
        out[position++] = (char)codepoint;
    } else if (codepoint < 0x800u) {
        out[position++] = (char)(0xc0u | (codepoint >> 6));
        out[position++] = (char)(0x80u | (codepoint & 0x3fu));
    } else if (codepoint < 0x10000u) {
        out[position++] = (char)(0xe0u | (codepoint >> 12));
        out[position++] = (char)(0x80u | ((codepoint >> 6) & 0x3fu));
        out[position++] = (char)(0x80u | (codepoint & 0x3fu));
    } else {
        out[position++] = (char)(0xf0u | (codepoint >> 18));
        out[position++] = (char)(0x80u | ((codepoint >> 12) & 0x3fu));
        out[position++] = (char)(0x80u | ((codepoint >> 6) & 0x3fu));
        out[position++] = (char)(0x80u | (codepoint & 0x3fu));
    }
    return position;
}

static int json_read_string(JsonParser *parser, char **out_string) {
    size_t scan;
    size_t start;
    size_t output_position = 0;
    char *decoded;

    json_skip_whitespace(parser);
    if (parser->position >= parser->length ||
        parser->text[parser->position] != '"') {
        json_fail(parser, "expected a string");
        return 0;
    }
    start = ++parser->position;
    scan = start;
    while (scan < parser->length && parser->text[scan] != '"') {
        unsigned codepoint;
        char escape;
        if ((unsigned char)parser->text[scan] < 0x20u) {
            json_fail(parser, "unescaped control character in string");
            return 0;
        }
        if (parser->text[scan] != '\\') {
            scan++;
            continue;
        }
        scan++;
        if (scan >= parser->length) {
            json_fail(parser, "unfinished string escape");
            return 0;
        }
        escape = parser->text[scan++];
        if (escape == 'u') {
            if (!parse_hex4(parser, scan, &codepoint)) {
                json_fail(parser, "invalid Unicode escape");
                return 0;
            }
            scan += 4;
            if (codepoint >= 0xd800u && codepoint <= 0xdbffu) {
                unsigned low;
                if (scan + 6 > parser->length ||
                    parser->text[scan] != '\\' ||
                    parser->text[scan + 1] != 'u' ||
                    !parse_hex4(parser, scan + 2, &low) ||
                    low < 0xdc00u || low > 0xdfffu) {
                    json_fail(parser, "invalid Unicode surrogate pair");
                    return 0;
                }
                scan += 6;
            } else if (codepoint >= 0xdc00u && codepoint <= 0xdfffu) {
                json_fail(parser, "unexpected low Unicode surrogate");
                return 0;
            }
        } else if (escape != '"' && escape != '\\' && escape != '/' &&
                   escape != 'b' && escape != 'f' && escape != 'n' &&
                   escape != 'r' && escape != 't') {
            json_fail(parser, "invalid string escape");
            return 0;
        }
    }
    if (scan >= parser->length) {
        json_fail(parser, "unterminated string");
        return 0;
    }

    decoded = (char *)malloc(scan - start + 1);
    if (!decoded) {
        json_fail(parser, "out of memory while reading string");
        return 0;
    }
    while (start < scan) {
        unsigned codepoint;
        char escape = parser->text[start++];
        if (escape != '\\') {
            decoded[output_position++] = escape;
            continue;
        }
        escape = parser->text[start++];
        switch (escape) {
            case '"': decoded[output_position++] = '"'; break;
            case '\\': decoded[output_position++] = '\\'; break;
            case '/': decoded[output_position++] = '/'; break;
            case 'b': decoded[output_position++] = '\b'; break;
            case 'f': decoded[output_position++] = '\f'; break;
            case 'n': decoded[output_position++] = '\n'; break;
            case 'r': decoded[output_position++] = '\r'; break;
            case 't': decoded[output_position++] = '\t'; break;
            case 'u':
                parse_hex4(parser, start, &codepoint);
                start += 4;
                if (codepoint >= 0xd800u && codepoint <= 0xdbffu) {
                    unsigned low = 0;
                    start += 2;
                    parse_hex4(parser, start, &low);
                    start += 4;
                    codepoint = 0x10000u +
                        ((codepoint - 0xd800u) << 10) + (low - 0xdc00u);
                }
                if (codepoint == 0) {
                    free(decoded);
                    json_fail(parser, "NUL is not supported in JSON strings");
                    return 0;
                }
                output_position = append_utf8(decoded, output_position,
                                              codepoint);
                break;
            default:
                free(decoded);
                json_fail(parser, "invalid string escape");
                return 0;
        }
    }
    decoded[output_position] = '\0';
    parser->position = scan + 1;
    *out_string = decoded;
    return 1;
}

static int json_number_span(JsonParser *parser, size_t *out_start,
                            size_t *out_length) {
    size_t start;
    size_t position;
    json_skip_whitespace(parser);
    start = parser->position;
    position = start;
    if (position < parser->length && parser->text[position] == '-') position++;
    if (position >= parser->length) goto invalid;
    if (parser->text[position] == '0') {
        position++;
        if (position < parser->length &&
            parser->text[position] >= '0' && parser->text[position] <= '9')
            goto invalid;
    } else if (parser->text[position] >= '1' &&
               parser->text[position] <= '9') {
        do {
            position++;
        } while (position < parser->length &&
                 parser->text[position] >= '0' &&
                 parser->text[position] <= '9');
    } else {
        goto invalid;
    }
    if (position < parser->length && parser->text[position] == '.') {
        position++;
        if (position >= parser->length || parser->text[position] < '0' ||
            parser->text[position] > '9')
            goto invalid;
        do {
            position++;
        } while (position < parser->length &&
                 parser->text[position] >= '0' &&
                 parser->text[position] <= '9');
    }
    if (position < parser->length &&
        (parser->text[position] == 'e' || parser->text[position] == 'E')) {
        position++;
        if (position < parser->length &&
            (parser->text[position] == '+' || parser->text[position] == '-'))
            position++;
        if (position >= parser->length || parser->text[position] < '0' ||
            parser->text[position] > '9')
            goto invalid;
        do {
            position++;
        } while (position < parser->length &&
                 parser->text[position] >= '0' &&
                 parser->text[position] <= '9');
    }
    *out_start = start;
    *out_length = position - start;
    parser->position = position;
    return 1;

invalid:
    json_fail(parser, "invalid JSON number");
    return 0;
}

static int json_read_float(JsonParser *parser, float *out_value) {
    size_t start;
    size_t length;
    size_t capacity;
    size_t read_position;
    size_t write_position = 0;
    const char *decimal_point;
    char *number;
    char *end;
    float value;

    if (!json_number_span(parser, &start, &length)) return 0;
    decimal_point = localeconv()->decimal_point;
    if (!decimal_point || !decimal_point[0]) decimal_point = ".";
    capacity = length + (strcmp(decimal_point, ".") == 0
        ? 1 : strlen(decimal_point) + 1);
    number = (char *)malloc(capacity);
    if (!number) {
        json_fail(parser, "out of memory while reading number");
        return 0;
    }
    for (read_position = 0; read_position < length; ++read_position) {
        if (parser->text[start + read_position] == '.' &&
            strcmp(decimal_point, ".") != 0) {
            size_t decimal_length = strlen(decimal_point);
            memcpy(number + write_position, decimal_point, decimal_length);
            write_position += decimal_length;
        } else {
            number[write_position++] = parser->text[start + read_position];
        }
    }
    number[write_position] = '\0';
    errno = 0;
    value = strtof(number, &end);
    if (errno == ERANGE || end == number || *end != '\0' || !isfinite(value)) {
        free(number);
        json_fail(parser, "number is outside the supported finite range");
        return 0;
    }
    free(number);
    *out_value = value;
    return 1;
}

static int json_read_int(JsonParser *parser, int *out_value) {
    float value;
    if (!json_read_float(parser, &value)) return 0;
    if (floorf(value) != value || value < -2147483648.0f ||
        value > 2147483520.0f) {
        json_fail(parser, "expected a supported integer");
        return 0;
    }
    *out_value = (int)value;
    return 1;
}

static int json_read_schema_version(JsonParser *parser, int *out_version) {
    size_t start;
    size_t length;
    size_t i;
    char *value_text;
    char *end;
    long value;
    if (!json_number_span(parser, &start, &length)) return 0;
    for (i = 0; i < length; ++i) {
        if (parser->text[start + i] == '.' || parser->text[start + i] == 'e' ||
            parser->text[start + i] == 'E') {
            json_fail(parser, "schema_version must be an integer");
            return 0;
        }
    }
    value_text = (char *)malloc(length + 1);
    if (!value_text) {
        json_fail(parser, "out of memory while reading schema_version");
        return 0;
    }
    memcpy(value_text, parser->text + start, length);
    value_text[length] = '\0';
    errno = 0;
    value = strtol(value_text, &end, 10);
    if (errno == ERANGE || end == value_text || *end != '\0' ||
        value < 0 || value > 2147483647L) {
        free(value_text);
        json_fail(parser, "invalid schema_version");
        return 0;
    }
    free(value_text);
    *out_version = (int)value;
    return 1;
}

static int json_skip_string(JsonParser *parser) {
    json_skip_whitespace(parser);
    if (parser->position >= parser->length ||
        parser->text[parser->position] != '"') {
        json_fail(parser, "expected a string");
        return 0;
    }
    parser->position++;
    while (parser->position < parser->length) {
        unsigned codepoint;
        char ch = parser->text[parser->position++];
        if (ch == '"') return 1;
        if ((unsigned char)ch < 0x20u) {
            json_fail(parser, "unescaped control character in string");
            return 0;
        }
        if (ch != '\\') continue;
        if (parser->position >= parser->length) {
            json_fail(parser, "unfinished string escape");
            return 0;
        }
        ch = parser->text[parser->position++];
        if (ch == 'u') {
            if (!parse_hex4(parser, parser->position, &codepoint)) {
                json_fail(parser, "invalid Unicode escape");
                return 0;
            }
            parser->position += 4;
            if (codepoint >= 0xd800u && codepoint <= 0xdbffu) {
                unsigned low;
                if (parser->position + 6 > parser->length ||
                    parser->text[parser->position] != '\\' ||
                    parser->text[parser->position + 1] != 'u' ||
                    !parse_hex4(parser, parser->position + 2, &low) ||
                    low < 0xdc00u || low > 0xdfffu) {
                    json_fail(parser, "invalid Unicode surrogate pair");
                    return 0;
                }
                parser->position += 6;
            } else if (codepoint >= 0xdc00u && codepoint <= 0xdfffu) {
                json_fail(parser, "unexpected low Unicode surrogate");
                return 0;
            }
        } else if (ch != '"' && ch != '\\' && ch != '/' && ch != 'b' &&
                   ch != 'f' && ch != 'n' && ch != 'r' && ch != 't') {
            json_fail(parser, "invalid string escape");
            return 0;
        }
    }
    json_fail(parser, "unterminated string");
    return 0;
}

static int json_skip_value(JsonParser *parser, unsigned depth);

static int json_skip_compound(JsonParser *parser, unsigned depth, char closing) {
    char opening = closing == '}' ? '{' : '[';
    json_skip_whitespace(parser);
    if (parser->position >= parser->length ||
        parser->text[parser->position] != opening) {
        json_fail(parser, "expected '%c'", opening);
        return 0;
    }
    parser->position++;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == closing) {
        parser->position++;
        return 1;
    }
    for (;;) {
        if (closing == '}') {
            if (!json_skip_string(parser) || !json_expect(parser, ':') ||
                !json_skip_value(parser, depth + 1))
                return 0;
        } else if (!json_skip_value(parser, depth + 1)) {
            return 0;
        }
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == closing) {
            parser->position++;
            return 1;
        }
        if (!json_expect(parser, ',')) return 0;
    }
}

static int json_skip_value(JsonParser *parser, unsigned depth) {
    size_t start;
    size_t length;
    json_skip_whitespace(parser);
    if (depth > GCL_SCENE_MAX_JSON_DEPTH) {
        json_fail(parser, "JSON nesting limit exceeded");
        return 0;
    }
    if (parser->position >= parser->length) {
        json_fail(parser, "expected a JSON value");
        return 0;
    }
    switch (parser->text[parser->position]) {
        case '"':
            return json_skip_string(parser);
        case '{':
            return json_skip_compound(parser, depth, '}');
        case '[':
            return json_skip_compound(parser, depth, ']');
        case 't':
            if (parser->position + 4 <= parser->length &&
                memcmp(parser->text + parser->position, "true", 4) == 0) {
                parser->position += 4;
                return 1;
            }
            break;
        case 'f':
            if (parser->position + 5 <= parser->length &&
                memcmp(parser->text + parser->position, "false", 5) == 0) {
                parser->position += 5;
                return 1;
            }
            break;
        case 'n':
            if (parser->position + 4 <= parser->length &&
                memcmp(parser->text + parser->position, "null", 4) == 0) {
                parser->position += 4;
                return 1;
            }
            break;
        default:
            if (json_number_span(parser, &start, &length)) return 1;
            return 0;
    }
    json_fail(parser, "invalid JSON value");
    return 0;
}

static void json_key_set_destroy(JsonKeySet *keys) {
    size_t i;
    for (i = 0; i < keys->count; ++i) free(keys->items[i]);
    free(keys->items);
    memset(keys, 0, sizeof(*keys));
}

static int json_key_set_add(JsonParser *parser, JsonKeySet *keys,
                            const char *key) {
    size_t i;
    char **items;
    size_t next;
    for (i = 0; i < keys->count; ++i) {
        if (strcmp(keys->items[i], key) == 0) {
            json_fail(parser, "duplicate object key '%s'", key);
            return 0;
        }
    }
    if (keys->count == keys->capacity) {
        next = keys->capacity ? keys->capacity * 2 : 8;
        if (next < keys->capacity || next > SIZE_MAX / sizeof(*items)) {
            json_fail(parser, "too many JSON object keys");
            return 0;
        }
        items = (char **)realloc(keys->items, next * sizeof(*items));
        if (!items) {
            json_fail(parser, "out of memory while parsing object keys");
            return 0;
        }
        keys->items = items;
        keys->capacity = next;
    }
    keys->items[keys->count] = (char *)malloc(strlen(key) + 1);
    if (!keys->items[keys->count]) {
        json_fail(parser, "out of memory while parsing object keys");
        return 0;
    }
    strcpy(keys->items[keys->count], key);
    keys->count++;
    return 1;
}

static char *duplicate_string(const char *value) {
    size_t length;
    char *copy;
    if (!value) return NULL;
    length = strlen(value);
    copy = (char *)malloc(length + 1);
    if (copy) memcpy(copy, value, length + 1);
    return copy;
}

static int reserve_scene_entities(GclScene *scene, size_t required) {
    size_t next;
    GclSceneEntity *entities;
    if (required <= scene->entity_capacity) return 1;
    if (required > SIZE_MAX / sizeof(*entities)) return 0;
    next = scene->entity_capacity ? scene->entity_capacity : 16;
    while (next < required) {
        if (next > SIZE_MAX / 2) {
            next = required;
            break;
        }
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*entities)) return 0;
    entities = (GclSceneEntity *)realloc(scene->entities,
                                         next * sizeof(*entities));
    if (!entities) return 0;
    scene->entities = entities;
    scene->entity_capacity = next;
    return 1;
}

static int valid_project_asset_path(const char *path) {
    const char *segment;
    const char *cursor;
    if (!path || strncmp(path, "assets/", 7) != 0 || !path[7]) return 0;
    if (strchr(path, '\\') || strchr(path, ':')) return 0;
    cursor = path + 7;
    while (*cursor) {
        segment = cursor;
        while (*cursor && *cursor != '/') cursor++;
        if (cursor == segment ||
            (cursor - segment == 1 && segment[0] == '.') ||
            (cursor - segment == 2 && segment[0] == '.' &&
             segment[1] == '.'))
            return 0;
        if (*cursor == '/') {
            cursor++;
            if (!*cursor) return 0;
        }
    }
    return 1;
}

static int valid_asset_path(const char *path) {
    static const char *builtin_models[] = {
        "builtin/cube", "builtin/sphere", "builtin/cylinder",
        "builtin/plane", "builtin/cone"
    };
    size_t i;
    if (valid_project_asset_path(path)) return 1;
    if (!path) return 0;
    for (i = 0; i < sizeof(builtin_models)/sizeof(builtin_models[0]); ++i)
        if (strcmp(path, builtin_models[i]) == 0) return 1;
    return 0;
}

static GclGameSettings default_game_settings(void) {
    GclGameSettings settings = { 0 };
    settings.ui_font_size = 28;
    settings.lock_60_fps = 1;
    settings.theme = GCL_PROJECT_THEME_PURPLE;
    settings.window_width = 1280;
    settings.window_height = 720;
    settings.render_width = 1280;
    settings.render_height = 720;
    return settings;
}

static GclSceneSettings default_scene_settings(void) {
    GclSceneSettings settings = { 0 };
    settings.exposure = 1.0f;
    settings.ambient_intensity = 0.2f;
    settings.directional_direction[0] = -0.4f;
    settings.directional_direction[1] = -1.0f;
    settings.directional_direction[2] = -0.3f;
    settings.directional_color[0] = 1.0f;
    settings.directional_color[1] = 0.95f;
    settings.directional_color[2] = 0.85f;
    settings.directional_intensity = 2.0f;
    settings.shadows_enabled = 1;
    settings.tone_mapping = GCL_TONE_MAPPING_ACES;
    settings.skybox_clouds_enabled = 1;
    settings.skybox_day_cycle = GCL_SKYBOX_DAY;
    settings.skybox_day_length_seconds = 120.0f;
    settings.skybox_cloud_speed = 1.0f;
    return settings;
}

static LegacyEngineSettings default_legacy_engine_settings(void) {
    GclGameSettings game = default_game_settings();
    GclSceneSettings scene = default_scene_settings();
    LegacyEngineSettings settings = { 0 };
    settings.ui_font_size = game.ui_font_size;
    settings.lock_60_fps = game.lock_60_fps;
    settings.theme = game.theme;
    settings.window_width = game.window_width;
    settings.window_height = game.window_height;
    settings.render_width = game.render_width;
    settings.render_height = game.render_height;
    memcpy(settings.loading_title, game.loading_title, sizeof(settings.loading_title));
    memcpy(settings.loading_background_asset, game.loading_background_asset,
           sizeof(settings.loading_background_asset));
    memcpy(settings.loading_tip, game.loading_tip, sizeof(settings.loading_tip));
    settings.exposure = scene.exposure;
    settings.ambient_intensity = scene.ambient_intensity;
    memcpy(settings.directional_direction, scene.directional_direction,
           sizeof(settings.directional_direction));
    memcpy(settings.directional_color, scene.directional_color,
           sizeof(settings.directional_color));
    settings.directional_intensity = scene.directional_intensity;
    settings.shadows_enabled = scene.shadows_enabled;
    settings.tone_mapping = scene.tone_mapping;
    settings.point_light_count = scene.point_light_count;
    memcpy(settings.point_lights, scene.point_lights,
           sizeof(settings.point_lights));
    memcpy(settings.skybox_asset, scene.skybox_asset,
           sizeof(settings.skybox_asset));
    settings.skybox_clouds_enabled = scene.skybox_clouds_enabled;
    settings.skybox_stars_enabled = scene.skybox_stars_enabled;
    settings.skybox_day_cycle = scene.skybox_day_cycle;
    settings.skybox_day_length_seconds = scene.skybox_day_length_seconds;
    settings.skybox_cloud_speed = scene.skybox_cloud_speed;
    return settings;
}

static void split_legacy_settings(const LegacyEngineSettings *legacy,
                                  GclGameSettings *game,
                                  GclSceneSettings *scene) {
    game->ui_font_size = legacy->ui_font_size;
    game->lock_60_fps = legacy->lock_60_fps;
    game->theme = legacy->theme;
    game->window_width = legacy->window_width;
    game->window_height = legacy->window_height;
    game->render_width = legacy->render_width;
    game->render_height = legacy->render_height;
    memcpy(game->loading_title, legacy->loading_title, sizeof(game->loading_title));
    memcpy(game->loading_background_asset, legacy->loading_background_asset,
           sizeof(game->loading_background_asset));
    memcpy(game->loading_tip, legacy->loading_tip, sizeof(game->loading_tip));
    scene->exposure = legacy->exposure;
    scene->ambient_intensity = legacy->ambient_intensity;
    memcpy(scene->directional_direction, legacy->directional_direction,
           sizeof(scene->directional_direction));
    memcpy(scene->directional_color, legacy->directional_color,
           sizeof(scene->directional_color));
    scene->directional_intensity = legacy->directional_intensity;
    scene->shadows_enabled = legacy->shadows_enabled;
    scene->tone_mapping = legacy->tone_mapping;
    scene->point_light_count = legacy->point_light_count;
    memcpy(scene->point_lights, legacy->point_lights,
           sizeof(scene->point_lights));
    memcpy(scene->skybox_asset, legacy->skybox_asset,
           sizeof(scene->skybox_asset));
    scene->skybox_clouds_enabled = legacy->skybox_clouds_enabled;
    scene->skybox_stars_enabled = legacy->skybox_stars_enabled;
    scene->skybox_day_cycle = legacy->skybox_day_cycle;
    scene->skybox_day_length_seconds = legacy->skybox_day_length_seconds;
    scene->skybox_cloud_speed = legacy->skybox_cloud_speed;
}

static int game_settings_valid(const GclGameSettings *settings) {
    return settings &&
        settings->ui_font_size >= 14 && settings->ui_font_size <= 30 &&
        (settings->lock_60_fps == 0 || settings->lock_60_fps == 1) &&
        settings->theme >= GCL_PROJECT_THEME_DARK &&
        settings->theme <= GCL_PROJECT_THEME_BLUE &&
        settings->window_width >= 320 && settings->window_width <= 7680 &&
        settings->window_height >= 240 && settings->window_height <= 4320 &&
        settings->render_width >= 320 && settings->render_width <= 4096 &&
        settings->render_height >= 200 && settings->render_height <= 2160 &&
        memchr(settings->loading_title, '\0', sizeof(settings->loading_title)) &&
        memchr(settings->loading_background_asset, '\0',
               sizeof(settings->loading_background_asset)) &&
        memchr(settings->loading_tip, '\0', sizeof(settings->loading_tip)) &&
        (settings->loading_background_asset[0] == '\0' ||
         valid_project_asset_path(settings->loading_background_asset));
}

static int scene_settings_valid(const GclSceneSettings *settings) {
    size_t i;
    if (!settings || !isfinite(settings->exposure) || settings->exposure < 0.1f ||
        settings->exposure > 8.0f ||
        !isfinite(settings->ambient_intensity) ||
        settings->ambient_intensity < 0.0f ||
        settings->ambient_intensity > 4.0f ||
        !isfinite(settings->directional_intensity) ||
        settings->directional_intensity < 0.0f ||
        settings->directional_intensity > 16.0f ||
        (settings->shadows_enabled != 0 && settings->shadows_enabled != 1) ||
        settings->tone_mapping < GCL_TONE_MAPPING_REINHARD ||
        settings->tone_mapping > GCL_TONE_MAPPING_ACES ||
        settings->point_light_count > GCL_SCENE_MAX_POINT_LIGHTS ||
        !memchr(settings->skybox_asset, '\0',
                sizeof(settings->skybox_asset)) ||
        (settings->skybox_clouds_enabled != 0 &&
         settings->skybox_clouds_enabled != 1) ||
        (settings->skybox_stars_enabled != 0 &&
         settings->skybox_stars_enabled != 1) ||
        settings->skybox_day_cycle < GCL_SKYBOX_NIGHT ||
        settings->skybox_day_cycle >= GCL_SKYBOX_MODE_COUNT ||
        !isfinite(settings->skybox_day_length_seconds) ||
        settings->skybox_day_length_seconds < 20.0f ||
        settings->skybox_day_length_seconds > 600.0f ||
        !isfinite(settings->skybox_cloud_speed) ||
        settings->skybox_cloud_speed < 0.0f ||
        settings->skybox_cloud_speed > 5.0f ||
        (settings->skybox_asset[0] &&
         !valid_project_asset_path(settings->skybox_asset)))
        return 0;
    for (i = 0; i < 3; ++i) {
        if (!isfinite(settings->directional_direction[i]) ||
            !isfinite(settings->directional_color[i]) ||
            settings->directional_color[i] < 0.0f ||
            settings->directional_color[i] > 16.0f)
            return 0;
    }
    if (settings->directional_direction[0] *
            settings->directional_direction[0] +
        settings->directional_direction[1] *
            settings->directional_direction[1] +
        settings->directional_direction[2] *
            settings->directional_direction[2] < 0.00000001f)
        return 0;
    for (i = 0; i < settings->point_light_count; ++i) {
        const GclScenePointLight *light = &settings->point_lights[i];
        size_t axis;
        if (!isfinite(light->intensity) || light->intensity < 0.0f ||
            light->intensity > 16.0f || !isfinite(light->range) ||
            light->range < 0.1f || light->range > 10000.0f)
            return 0;
        for (axis = 0; axis < 3; ++axis) {
            if (!isfinite(light->position[axis]) ||
                !isfinite(light->color[axis]) || light->color[axis] < 0.0f ||
                light->color[axis] > 16.0f)
                return 0;
        }
    }
    return 1;
}

static int legacy_engine_settings_valid(const LegacyEngineSettings *settings) {
    GclGameSettings game;
    GclSceneSettings scene;
    if (!settings) return 0;
    split_legacy_settings(settings, &game, &scene);
    return game_settings_valid(&game) && scene_settings_valid(&scene);
}

static GclScene *scene_create(void) {
    GclScene *scene = (GclScene *)calloc(1, sizeof(*scene));
    if (!scene) return NULL;
    scene->game_settings = default_game_settings();
    scene->scene_settings = default_scene_settings();
    scene->world = gcl_ecs_world_create();
    if (!scene->world) {
        free(scene);
        return NULL;
    }
    return scene;
}

void gcl_scene_destroy(GclScene *scene) {
    size_t i;
    if (!scene) return;
    for (i = 0; i < scene->entity_count; ++i) {
        free(scene->entities[i].stable_id);
        free(scene->entities[i].static_model_asset);
    }
    free(scene->entities);
    gcl_ecs_world_destroy(scene->world);
    free(scene);
}

void gcl_scene_game_settings_get(const GclScene *scene,
                                 GclGameSettings *out_settings) {
    if (scene && out_settings) *out_settings = scene->game_settings;
}

int gcl_scene_game_settings_set(GclScene *scene,
                                const GclGameSettings *settings,
                                char *error, size_t error_capacity) {
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !game_settings_valid(settings)) {
        set_error(error, error_capacity, "invalid game settings");
        return 0;
    }
    scene->game_settings = *settings;
    return 1;
}

void gcl_scene_settings_get(const GclScene *scene,
                            GclSceneSettings *out_settings) {
    if (scene && out_settings) *out_settings = scene->scene_settings;
}

int gcl_scene_settings_set(GclScene *scene,
                           const GclSceneSettings *settings,
                           char *error, size_t error_capacity) {
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !scene_settings_valid(settings)) {
        set_error(error, error_capacity, "invalid scene lighting settings");
        return 0;
    }
    scene->scene_settings = *settings;
    return 1;
}

static int scene_add_loaded_entity(GclScene *scene, const char *stable_id,
                                   const char *asset,
                                   const GclTransform *transform,
                                   const GclTerrain *terrain,
                                   int has_terrain,
                                   const GclWater *water, int has_water,
                                   const GclMeshMaterial *mesh_material,
                                   int has_mesh_material,
                                   const GclAudioSource *audio_source,
                                   int has_audio_source,
                                   int fps_player, int visible,
                                   JsonParser *parser) {
    size_t i;
    char *id_copy;
    char *asset_copy = NULL;
    GclEntity handle;
    GclSceneEntity *entry;
    for (i = 0; i < scene->entity_count; ++i) {
        if (strcmp(scene->entities[i].stable_id, stable_id) == 0) {
            json_fail(parser, "duplicate entity id '%s'", stable_id);
            return 0;
        }
        if (fps_player && scene->entities[i].fps_player) {
            json_fail(parser, "only one fps_player component is supported");
            return 0;
        }
    }
    if (asset && !valid_asset_path(asset)) {
        json_fail(parser,
                  "static_model asset must be under assets/ or a built-in model");
        return 0;
    }
    if (asset && has_terrain) {
        json_fail(parser,
                  "an entity cannot have both static_model and terrain");
        return 0;
    }
    if (has_terrain && !terrain_valid(terrain)) {
        json_fail(parser,
                  "terrain source must be Generate or an OBJ asset under assets/");
        return 0;
    }
    if (has_water && !water_valid(water)) {
        json_fail(parser, "water component has invalid mesh or settings");
        return 0;
    }
    if (has_water && (asset || has_terrain)) {
        json_fail(parser, "water cannot share an entity with static_model or terrain");
        return 0;
    }
    if (has_mesh_material &&
        ((!asset && !has_terrain && !has_water) || !mesh_material_valid(mesh_material))) {
        json_fail(parser,
                  "mesh_material requires a renderable model or terrain and valid values");
        return 0;
    }
    if (has_audio_source && !audio_source_valid(audio_source)) {
        json_fail(parser, "audio_source requires a safe asset path and valid settings");
        return 0;
    }
    if (!reserve_scene_entities(scene, scene->entity_count + 1)) {
        json_fail(parser, "out of memory while adding scene entity");
        return 0;
    }
    id_copy = duplicate_string(stable_id);
    if (asset) asset_copy = duplicate_string(asset);
    if (!id_copy || (asset && !asset_copy)) {
        free(id_copy);
        free(asset_copy);
        json_fail(parser, "out of memory while copying entity data");
        return 0;
    }
    if (!gcl_ecs_entity_create(scene->world, &handle) ||
        !gcl_ecs_transform_set(scene->world, handle, transform)) {
        free(id_copy);
        free(asset_copy);
        json_fail(parser, "could not allocate entity components");
        return 0;
    }
    entry = &scene->entities[scene->entity_count++];
    entry->handle = handle;
    entry->stable_id = id_copy;
    entry->static_model_asset = asset_copy;
    mesh_material_defaults(&entry->mesh_material);
    if (has_mesh_material) entry->mesh_material = *mesh_material;
    entry->has_mesh_material = has_mesh_material;
    audio_source_defaults(&entry->audio_source);
    if (has_audio_source) entry->audio_source = *audio_source;
    entry->has_audio_source = has_audio_source;
    if (has_terrain) entry->terrain = *terrain;
    else memset(&entry->terrain, 0, sizeof(entry->terrain));
    entry->has_terrain = has_terrain;
    if (has_water) entry->water = *water;
    else water_defaults(&entry->water);
    entry->has_water = has_water;
    entry->fps_player = fps_player;
    entry->fps_player_enabled = fps_player ? 1 : 0;
    entry->fps_player_camera = GCL_FPS_CAMERA_FIRST_PERSON;
    fps_player_settings_defaults(&entry->fps_player_settings);
    entry->visible = visible;
    entry->has_ui_button = 0;
    ui_button_defaults(&entry->ui_button);
    entry->has_ui_image = 0;
    ui_image_defaults(&entry->ui_image);
    return 1;
}

static int parse_audio_source(JsonParser *parser,
                              GclAudioSource *source) {
    int has_asset = 0;
    int has_volume = 0;
    int has_loop = 0;
    audio_source_defaults(source);
    if (!json_expect(parser, '{')) return 0;
    for (;;) {
        char *key = NULL;
        int ok = 0;
        if (!json_read_string(parser, &key) || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "asset") == 0) {
            char *asset = NULL;
            size_t length;
            ok = !has_asset && json_read_string(parser, &asset);
            if (ok) {
                length = strlen(asset);
                if (length >= sizeof(source->asset)) {
                    json_fail(parser, "audio asset path is too long");
                    ok = 0;
                } else {
                    memcpy(source->asset, asset, length + 1);
                }
            }
            free(asset);
            has_asset = 1;
        } else if (strcmp(key, "volume") == 0) {
            ok = !has_volume && json_read_float(parser, &source->volume);
            has_volume = 1;
        } else if (strcmp(key, "loop") == 0) {
            ok = !has_loop && json_read_boolean(parser, &source->loop);
            has_loop = 1;
        } else {
            json_fail(parser, "unsupported audio_source field '%s'", key);
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_asset || !audio_source_valid(source)) {
        json_fail(parser, "audio_source requires an asset and valid volume/loop values");
        return 0;
    }
    return 1;
}

static int parse_water(JsonParser *parser, GclWater *water) {
    char *seen[16] = { 0 };
    int fields = 0;
    water_defaults(water);
    if (!json_expect(parser, '{')) return 0;
    for (;;) {
        char *key = NULL, *asset = NULL;
        int ok = 0;
        if (!json_read_string(parser, &key) || !json_expect(parser, ':')) { free(key); return 0; }
        for (int i=0;i<fields;i++) if(strcmp(seen[i],key)==0) { json_fail(parser,"duplicate water.%s field",key); free(key); goto fail; }
        if (fields >= (int)(sizeof(seen)/sizeof(seen[0]))) {
            json_fail(parser,"too many water fields"); free(key); goto fail;
        }
        seen[fields] = duplicate_string(key);
        if (!seen[fields]) { json_fail(parser,"out of memory parsing water"); free(key); goto fail; }
        fields++;
        if(strcmp(key,"asset")==0){size_t n;ok=json_read_string(parser,&asset);if(ok){n=strlen(asset);if(n>=sizeof(water->asset)){json_fail(parser,"water asset path is too long");ok=0;}else memcpy(water->asset,asset,n+1);}}
        else if(strcmp(key,"alpha")==0)ok=json_read_float(parser,&water->alpha);
        else if(strcmp(key,"reflection")==0)ok=json_read_float(parser,&water->reflection);
        else if(strcmp(key,"refraction")==0)ok=json_read_float(parser,&water->refraction);
        else if(strcmp(key,"fresnel")==0)ok=json_read_float(parser,&water->fresnel);
        else if(strcmp(key,"wave_strength")==0)ok=json_read_float(parser,&water->wave_strength);
        else if(strcmp(key,"wave_speed")==0)ok=json_read_float(parser,&water->wave_speed);
        else if(strcmp(key,"wave_scale")==0)ok=json_read_float(parser,&water->wave_scale);
        else if(strcmp(key,"foam")==0)ok=json_read_float(parser,&water->foam);
        else if(strcmp(key,"physics_enabled")==0)ok=json_read_boolean(parser,&water->physics_enabled);
        else if(strcmp(key,"density")==0)ok=json_read_float(parser,&water->density);
        else if(strcmp(key,"buoyancy")==0)ok=json_read_float(parser,&water->buoyancy);
        else if(strcmp(key,"drag")==0)ok=json_read_float(parser,&water->drag);
        else if(strcmp(key,"swim_speed")==0)ok=json_read_float(parser,&water->swim_speed);
        else json_fail(parser,"unsupported water field '%s'",key);
        free(asset);free(key);
        if(!ok||parser->failed)goto fail;
        json_skip_whitespace(parser);
        if(parser->position<parser->length&&parser->text[parser->position]=='}'){parser->position++;break;}
        if(!json_expect(parser,','))goto fail;
    }
    if(!water_valid(water)){json_fail(parser,"water has invalid shader/physics settings");goto fail;}
    for(int i=0;i<fields;i++)free(seen[i]);
    return 1;
fail:
    for(int i=0;i<fields;i++)free(seen[i]);
    return 0;
}

static int json_read_vector3(JsonParser *parser, float out_values[3]) {
    size_t i;
    if (!json_expect(parser, '[')) return 0;
    for (i = 0; i < 3; ++i) {
        if (!json_read_float(parser, &out_values[i])) return 0;
        if (i != 2 && !json_expect(parser, ',')) return 0;
    }
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == ',') {
        json_fail(parser, "expected exactly three vector values");
        return 0;
    }
    return json_expect(parser, ']');
}

static int json_read_boolean(JsonParser *parser, int *out_value);

static int parse_mesh_material(JsonParser *parser,
                               GclMeshMaterial *material) {
    int has_base_color = 0;
    int has_metallic = 0;
    int has_roughness = 0;
    int has_emission_color = 0;
    int has_emission_strength = 0;
    int has_texture_asset = 0;
    int has_normal_texture_asset = 0;
    int has_metallic_texture_asset = 0;
    int has_roughness_texture_asset = 0;
    int has_emission_texture_asset = 0;
    int has_ao_texture_asset = 0;
    mesh_material_defaults(material);
    if (!json_expect(parser, '{')) return 0;
    for (;;) {
        char *key = NULL;
        int *seen = NULL;
        int ok;
        if (!json_read_string(parser, &key) || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "base_color") == 0) {
            seen = &has_base_color;
            if (!*seen) ok = json_read_vector3(parser, material->base_color);
            else ok = 0;
        } else if (strcmp(key, "metallic") == 0) {
            seen = &has_metallic;
            if (!*seen) ok = json_read_float(parser, &material->metallic);
            else ok = 0;
        } else if (strcmp(key, "roughness") == 0) {
            seen = &has_roughness;
            if (!*seen) ok = json_read_float(parser, &material->roughness);
            else ok = 0;
        } else if (strcmp(key, "emission_color") == 0) {
            seen = &has_emission_color;
            if (!*seen)
                ok = json_read_vector3(parser, material->emission_color);
            else ok = 0;
        } else if (strcmp(key, "emission_strength") == 0) {
            seen = &has_emission_strength;
            if (!*seen)
                ok = json_read_float(parser, &material->emission_strength);
            else ok = 0;
        } else if (strcmp(key, "texture_asset") == 0) {
            char *asset = NULL;
            size_t asset_length;
            seen = &has_texture_asset;
            ok = !*seen && json_read_string(parser, &asset);
            if (ok) {
                asset_length = strlen(asset);
                if (asset_length >= sizeof(material->texture_asset)) {
                    json_fail(parser, "mesh texture asset path is too long");
                    ok = 0;
                } else {
                    memcpy(material->texture_asset, asset, asset_length + 1);
                }
            }
            free(asset);
        } else if (strcmp(key, "normal_texture_asset") == 0 ||
                   strcmp(key, "metallic_texture_asset") == 0 ||
                   strcmp(key, "roughness_texture_asset") == 0 ||
                   strcmp(key, "emission_texture_asset") == 0 ||
                   strcmp(key, "ao_texture_asset") == 0) {
            char *asset = NULL;
            char *destination = NULL;
            size_t asset_length;
            if (strcmp(key, "normal_texture_asset") == 0) {
                seen = &has_normal_texture_asset;
                destination = material->normal_texture_asset;
            } else if (strcmp(key, "metallic_texture_asset") == 0) {
                seen = &has_metallic_texture_asset;
                destination = material->metallic_texture_asset;
            } else if (strcmp(key, "roughness_texture_asset") == 0) {
                seen = &has_roughness_texture_asset;
                destination = material->roughness_texture_asset;
            } else if (strcmp(key, "emission_texture_asset") == 0) {
                seen = &has_emission_texture_asset;
                destination = material->emission_texture_asset;
            } else {
                seen = &has_ao_texture_asset;
                destination = material->ao_texture_asset;
            }
            ok = !*seen && json_read_string(parser, &asset);
            if (ok) {
                asset_length = strlen(asset);
                if (asset_length >= GCL_SCENE_MATERIAL_TEXTURE_CAPACITY) {
                    json_fail(parser, "mesh texture asset path is too long");
                    ok = 0;
                } else {
                    memcpy(destination, asset, asset_length + 1);
                }
            }
            free(asset);
        } else {
            json_fail(parser, "unsupported mesh_material field '%s'", key);
            free(key);
            return 0;
        }
        if (seen) {
            if (*seen) json_fail(parser, "duplicate mesh_material field '%s'",
                                 key);
            else *seen = 1;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_base_color || !has_metallic || !has_roughness ||
        !has_emission_color || !has_emission_strength) {
        json_fail(parser, "mesh_material requires all material fields");
        return 0;
    }
    if (!mesh_material_valid(material)) {
        json_fail(parser, "mesh_material values are outside supported limits");
        return 0;
    }
    return 1;
}

static int parse_transform(JsonParser *parser, GclTransform *transform) {
    int has_position = 0;
    int has_rotation = 0;
    int has_scale = 0;
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "transform requires position, rotation_degrees and scale");
        return 0;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key);
        if (!ok || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "position") == 0) {
            if (has_position) json_fail(parser, "duplicate transform.position");
            else {
                has_position = 1;
                ok = json_read_vector3(parser, transform->position);
            }
        } else if (strcmp(key, "rotation_degrees") == 0) {
            if (has_rotation) json_fail(parser, "duplicate transform.rotation_degrees");
            else {
                has_rotation = 1;
                ok = json_read_vector3(parser, transform->rotation_degrees);
            }
        } else if (strcmp(key, "scale") == 0) {
            if (has_scale) json_fail(parser, "duplicate transform.scale");
            else {
                has_scale = 1;
                ok = json_read_vector3(parser, transform->scale);
            }
        } else {
            json_fail(parser, "unsupported transform field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_position || !has_rotation || !has_scale) {
        json_fail(parser, "transform requires position, rotation_degrees and scale");
        return 0;
    }
    return 1;
}

static int parse_static_model(JsonParser *parser, char **out_asset) {
    int has_asset = 0;
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "static_model requires an asset path");
        return 0;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key);
        if (!ok || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "asset") != 0) {
            json_fail(parser, "unsupported static_model field '%s'", key);
            free(key);
            return 0;
        }
        free(key);
        if (has_asset) {
            json_fail(parser, "duplicate static_model.asset");
            return 0;
        }
        has_asset = 1;
        if (!json_read_string(parser, out_asset)) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_asset || !valid_asset_path(*out_asset)) {
        json_fail(parser,
                  "static_model asset must be under assets/ or a built-in model");
        return 0;
    }
    return 1;
}

static int parse_terrain(JsonParser *parser, GclTerrain *terrain) {
    int has_source = 0;
    int has_source_obj = 0;
    terrain_defaults(terrain);
    if (!json_expect(parser, '{')) return 0;
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key) &&
            json_expect(parser, ':');
        if (!ok) {
            free(key);
            return 0;
        }
        if (strcmp(key, "source") == 0) {
            char *source = NULL;
            if (has_source) {
                json_fail(parser, "duplicate terrain.source");
                free(key);
                return 0;
            }
            has_source = 1;
            ok = json_read_string(parser, &source);
            if (ok && strcmp(source, "generate") == 0)
                terrain->source = GCL_TERRAIN_SOURCE_GENERATE;
            else if (ok && strcmp(source, "obj") == 0)
                terrain->source = GCL_TERRAIN_SOURCE_OBJ;
            else if (ok) {
                json_fail(parser, "unsupported terrain source '%s'", source);
                ok = 0;
            }
            free(source);
        } else if (strcmp(key, "source_obj") == 0) {
            char *source_obj = NULL;
            size_t length;
            if (has_source_obj) {
                json_fail(parser, "duplicate terrain.source_obj");
                free(key);
                return 0;
            }
            has_source_obj = 1;
            ok = json_read_string(parser, &source_obj);
            if (ok) {
                length = strlen(source_obj);
                if (length >= sizeof(terrain->source_obj)) {
                    json_fail(parser, "terrain OBJ path is too long");
                    ok = 0;
                } else {
                    memcpy(terrain->source_obj, source_obj, length + 1);
                }
            }
            free(source_obj);
        } else if (strcmp(key, "size") == 0) {
            ok = json_read_float(parser, &terrain->size);
        } else if (strcmp(key, "height_scale") == 0) {
            ok = json_read_float(parser, &terrain->height_scale);
        } else if (strcmp(key, "seed") == 0) {
            ok = json_read_int(parser, &terrain->seed);
        } else {
            json_fail(parser, "unsupported terrain field '%s'", key);
            ok = 0;
        }
        if (!ok) {
            free(key);
            return 0;
        }
        free(key);
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_source && has_source_obj && terrain->source_obj[0])
        terrain->source = GCL_TERRAIN_SOURCE_OBJ;
    if (!terrain_valid(terrain)) {
        json_fail(parser,
                  "terrain must use Generate or an OBJ asset under assets/");
        return 0;
    }
    return 1;
}

static int json_read_boolean(JsonParser *parser, int *out_value);

static int parse_fps_player(JsonParser *parser, int *out_enabled,
                            int *out_camera,
                            GclFpsPlayerSettings *settings) {
    int has_enabled = 0;
    int has_camera = 0;
    int seen_walk=0,seen_sprint=0,seen_crouch=0,seen_jump=0,seen_gravity=0,seen_height=0;
    if (!json_expect(parser, '{')) return 0;
    *out_enabled = 1;
    *out_camera = GCL_FPS_CAMERA_FIRST_PERSON;
    fps_player_settings_defaults(settings);
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        parser->position++;
        return 1;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key) && json_expect(parser, ':');
        if (!ok) {
            free(key);
            return 0;
        }
        if (strcmp(key, "enabled") == 0) {
            if (has_enabled) {
                json_fail(parser, "duplicate fps_player.enabled field");
                free(key);
                return 0;
            }
            has_enabled = 1;
            ok = json_read_boolean(parser, out_enabled);
        } else if (strcmp(key, "camera") == 0) {
            char *camera = NULL;
            if (has_camera) {
                json_fail(parser, "duplicate fps_player.camera field");
                free(key);
                return 0;
            }
            has_camera = 1;
            ok = json_read_string(parser, &camera);
            if (ok) {
                if (strcmp(camera, "default_camera") == 0)
                    *out_camera = GCL_FPS_CAMERA_DEFAULT;
                else if (strcmp(camera, "fps_camera") == 0)
                    *out_camera = GCL_FPS_CAMERA_FIRST_PERSON;
                else if (strcmp(camera, "action_camera_3d") == 0)
                    *out_camera = GCL_FPS_CAMERA_ACTION_3D;
                else {
                    json_fail(parser, "unsupported FPS Player camera '%s'",
                              camera);
                    ok = 0;
                }
            }
            free(camera);
        } else if(strcmp(key,"walk_speed")==0) {
            if(seen_walk++)json_fail(parser,"duplicate fps_player.walk_speed field");
            else ok=json_read_float(parser,&settings->walk_speed);
        } else if(strcmp(key,"sprint_speed")==0) {
            if(seen_sprint++)json_fail(parser,"duplicate fps_player.sprint_speed field");
            else ok=json_read_float(parser,&settings->sprint_speed);
        } else if(strcmp(key,"crouch_speed")==0) {
            if(seen_crouch++)json_fail(parser,"duplicate fps_player.crouch_speed field");
            else ok=json_read_float(parser,&settings->crouch_speed);
        } else if(strcmp(key,"jump_speed")==0) {
            if(seen_jump++)json_fail(parser,"duplicate fps_player.jump_speed field");
            else ok=json_read_float(parser,&settings->jump_speed);
        } else if(strcmp(key,"gravity")==0) {
            if(seen_gravity++)json_fail(parser,"duplicate fps_player.gravity field");
            else ok=json_read_float(parser,&settings->gravity);
        } else if(strcmp(key,"height")==0) {
            if(seen_height++)json_fail(parser,"duplicate fps_player.height field");
            else ok=json_read_float(parser,&settings->height);
        } else {
            json_fail(parser, "unsupported fps_player field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == ',') {
            parser->position++;
            continue;
        }
        if(!json_expect(parser,'}'))return 0;
        if(!fps_player_settings_valid(settings)){
            json_fail(parser,"fps_player settings are outside supported ranges");
            return 0;
        }
        return 1;
    }
}

/* ---- parse_ui_button ---------------------------------------------------- */
static int parse_ui_button(JsonParser *parser, GclUiButton *out) {
    static const char *anchor_names[] = {
        "top_left", "top_center", "top_right",
        "mid_left", "mid_center", "mid_right",
        "bot_left", "bot_center", "bot_right"
    };
    int seen_x=0,seen_y=0,seen_w=0,seen_h=0,seen_anchor=0;
    int seen_nc=0,seen_hc=0,seen_pc=0,seen_tc=0,seen_fs=0,seen_text=0;
    int seen_action=0,seen_target=0;
    ui_button_defaults(out);
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        parser->position++;
        return 1;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key) && json_expect(parser, ':');
        if (!ok) { free(key); return 0; }
        if (strcmp(key, "x") == 0) {
            if (seen_x++) json_fail(parser, "duplicate ui_button.x");
            else ok = json_read_float(parser, &out->x);
        } else if (strcmp(key, "y") == 0) {
            if (seen_y++) json_fail(parser, "duplicate ui_button.y");
            else ok = json_read_float(parser, &out->y);
        } else if (strcmp(key, "width") == 0) {
            if (seen_w++) json_fail(parser, "duplicate ui_button.width");
            else ok = json_read_float(parser, &out->width);
        } else if (strcmp(key, "height") == 0) {
            if (seen_h++) json_fail(parser, "duplicate ui_button.height");
            else ok = json_read_float(parser, &out->height);
        } else if (strcmp(key, "anchor") == 0) {
            char *s = NULL;
            int i;
            if (seen_anchor++) { json_fail(parser,"duplicate ui_button.anchor"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                ok = 0;
                for (i = 0; i < GCL_UI_ANCHOR_COUNT; ++i) {
                    if (strcmp(s, anchor_names[i]) == 0) { out->anchor = i; ok = 1; break; }
                }
                if (!ok) json_fail(parser, "unsupported ui_button.anchor '%s'", s);
            }
            free(s);
        } else if (strcmp(key, "normal_color") == 0) {
            int v;
            if (seen_nc++) json_fail(parser, "duplicate ui_button.normal_color");
            else { ok = json_read_int(parser, &v); if (ok) out->normal_color = (unsigned int)v; }
        } else if (strcmp(key, "hover_color") == 0) {
            int v;
            if (seen_hc++) json_fail(parser, "duplicate ui_button.hover_color");
            else { ok = json_read_int(parser, &v); if (ok) out->hover_color = (unsigned int)v; }
        } else if (strcmp(key, "pressed_color") == 0) {
            int v;
            if (seen_pc++) json_fail(parser, "duplicate ui_button.pressed_color");
            else { ok = json_read_int(parser, &v); if (ok) out->pressed_color = (unsigned int)v; }
        } else if (strcmp(key, "text_color") == 0) {
            int v;
            if (seen_tc++) json_fail(parser, "duplicate ui_button.text_color");
            else { ok = json_read_int(parser, &v); if (ok) out->text_color = (unsigned int)v; }
        } else if (strcmp(key, "font_size") == 0) {
            if (seen_fs++) json_fail(parser, "duplicate ui_button.font_size");
            else ok = json_read_int(parser, &out->font_size);
        } else if (strcmp(key, "text") == 0) {
            char *s = NULL;
            if (seen_text++) { json_fail(parser,"duplicate ui_button.text"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                if (strlen(s) >= sizeof(out->text)) {
                    json_fail(parser, "ui_button.text is too long");
                    ok = 0;
                } else {
                    memcpy(out->text, s, strlen(s) + 1);
                }
            }
            free(s);
        } else if (strcmp(key, "on_press_action") == 0) {
            char *s = NULL;
            if (seen_action++) { json_fail(parser,"duplicate ui_button.on_press_action"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                if      (strcmp(s, "none")         == 0) out->on_press_action = GCL_UI_BUTTON_ACTION_NONE;
                else if (strcmp(s, "call_gcsf")    == 0) out->on_press_action = GCL_UI_BUTTON_ACTION_CALL_GCSF;
                else if (strcmp(s, "change_scene") == 0) out->on_press_action = GCL_UI_BUTTON_ACTION_CHANGE_SCENE;
                else { json_fail(parser, "unsupported on_press_action '%s'", s); ok = 0; }
            }
            free(s);
        } else if (strcmp(key, "on_press_target") == 0) {
            char *s = NULL;
            if (seen_target++) { json_fail(parser,"duplicate ui_button.on_press_target"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                if (strlen(s) >= sizeof(out->on_press_target)) {
                    json_fail(parser, "ui_button.on_press_target is too long");
                    ok = 0;
                } else {
                    memcpy(out->on_press_target, s, strlen(s) + 1);
                }
            }
            free(s);
        } else {
            json_fail(parser, "unsupported ui_button field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == ',') { parser->position++; continue; }
        if (!json_expect(parser, '}')) return 0;
        if (!ui_button_valid(out)) {
            json_fail(parser, "ui_button values are outside supported ranges");
            return 0;
        }
        return 1;
    }
}

/* ---- parse_ui_image ----------------------------------------------------- */
static int parse_ui_image(JsonParser *parser, GclUiImage *out) {
    static const char *anchor_names[] = {
        "top_left", "top_center", "top_right",
        "mid_left", "mid_center", "mid_right",
        "bot_left", "bot_center", "bot_right"
    };
    int seen_x=0,seen_y=0,seen_w=0,seen_h=0,seen_anchor=0;
    int seen_tint=0,seen_scale=0,seen_asset=0;
    ui_image_defaults(out);
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        parser->position++;
        return 1;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key) && json_expect(parser, ':');
        if (!ok) { free(key); return 0; }
        if (strcmp(key, "x") == 0) {
            if (seen_x++) json_fail(parser, "duplicate ui_image.x");
            else ok = json_read_float(parser, &out->x);
        } else if (strcmp(key, "y") == 0) {
            if (seen_y++) json_fail(parser, "duplicate ui_image.y");
            else ok = json_read_float(parser, &out->y);
        } else if (strcmp(key, "width") == 0) {
            if (seen_w++) json_fail(parser, "duplicate ui_image.width");
            else ok = json_read_float(parser, &out->width);
        } else if (strcmp(key, "height") == 0) {
            if (seen_h++) json_fail(parser, "duplicate ui_image.height");
            else ok = json_read_float(parser, &out->height);
        } else if (strcmp(key, "anchor") == 0) {
            char *s = NULL;
            int i;
            if (seen_anchor++) { json_fail(parser,"duplicate ui_image.anchor"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                ok = 0;
                for (i = 0; i < GCL_UI_ANCHOR_COUNT; ++i) {
                    if (strcmp(s, anchor_names[i]) == 0) { out->anchor = i; ok = 1; break; }
                }
                if (!ok) json_fail(parser, "unsupported ui_image.anchor '%s'", s);
            }
            free(s);
        } else if (strcmp(key, "tint") == 0) {
            int v;
            if (seen_tint++) json_fail(parser, "duplicate ui_image.tint");
            else { ok = json_read_int(parser, &v); if (ok) out->tint = (unsigned int)v; }
        } else if (strcmp(key, "scale") == 0) {
            if (seen_scale++) json_fail(parser, "duplicate ui_image.scale");
            else ok = json_read_float(parser, &out->scale);
        } else if (strcmp(key, "asset") == 0) {
            char *s = NULL;
            if (seen_asset++) { json_fail(parser,"duplicate ui_image.asset"); free(key); return 0; }
            ok = json_read_string(parser, &s);
            if (ok) {
                if (s[0] && !valid_project_asset_path(s)) {
                    json_fail(parser, "ui_image.asset must be under assets/");
                    ok = 0;
                } else if (strlen(s) >= sizeof(out->asset)) {
                    json_fail(parser, "ui_image.asset path is too long");
                    ok = 0;
                } else {
                    memcpy(out->asset, s, strlen(s) + 1);
                }
            }
            free(s);
        } else {
            json_fail(parser, "unsupported ui_image field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == ',') { parser->position++; continue; }
        if (!json_expect(parser, '}')) return 0;
        if (!ui_image_valid(out)) {
            json_fail(parser, "ui_image values are outside supported ranges");
            return 0;
        }
        return 1;
    }
}

static int parse_components(JsonParser *parser, GclTransform *transform,
                            int *has_transform, char **asset,
                            GclTerrain *terrain, int *has_terrain,
                            GclWater *water, int *has_water,
                            GclMeshMaterial *mesh_material,
                            int *has_mesh_material,
                            GclAudioSource *audio_source,
                            int *has_audio_source,
                            int *fps_player, int *fps_player_enabled,
                            int *fps_player_camera,
                            GclFpsPlayerSettings *fps_settings,
                            GclUiButton *ui_button, int *has_ui_button,
                            GclUiImage *ui_image, int *has_ui_image) {
    int has_model = 0;
    int terrain_seen = 0;
    int water_seen = 0;
    int material_seen = 0;
    int has_fps_player = 0;
    int ui_button_seen = 0;
    int ui_image_seen = 0;
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "components must include transform");
        return 0;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key);
        if (!ok || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "transform") == 0) {
            if (*has_transform) json_fail(parser, "duplicate transform component");
            else {
                *has_transform = 1;
                ok = parse_transform(parser, transform);
            }
        } else if (strcmp(key, "static_model") == 0) {
            if (has_model) json_fail(parser, "duplicate static_model component");
            else {
                has_model = 1;
                ok = parse_static_model(parser, asset);
            }
        } else if (strcmp(key, "terrain") == 0) {
            if (terrain_seen)
                json_fail(parser, "duplicate terrain component");
            else {
                terrain_seen = 1;
                *has_terrain = 1;
                ok = parse_terrain(parser, terrain);
            }
        } else if (strcmp(key, "water") == 0) {
            if (water_seen) json_fail(parser, "duplicate water component");
            else { water_seen = 1; *has_water = 1; ok = parse_water(parser, water); }
        } else if (strcmp(key, "mesh_material") == 0) {
            if (material_seen)
                json_fail(parser, "duplicate mesh_material component");
            else {
                material_seen = 1;
                ok = parse_mesh_material(parser, mesh_material);
                if (ok) *has_mesh_material = 1;
            }
        } else if (strcmp(key, "fps_player") == 0) {
            if (has_fps_player) json_fail(parser, "duplicate fps_player component");
            else {
                has_fps_player = 1;
                *fps_player = 1;
                ok = parse_fps_player(parser, fps_player_enabled,
                                      fps_player_camera,fps_settings);
            }
        } else if (strcmp(key, "audio_source") == 0) {
            if (*has_audio_source)
                json_fail(parser, "duplicate audio_source component");
            else {
                *has_audio_source = 1;
                ok = parse_audio_source(parser, audio_source);
            }
        } else if (strcmp(key, "ui_button") == 0) {
            if (ui_button_seen)
                json_fail(parser, "duplicate ui_button component");
            else {
                ui_button_seen = 1;
                *has_ui_button = 1;
                ok = parse_ui_button(parser, ui_button);
            }
        } else if (strcmp(key, "ui_image") == 0) {
            if (ui_image_seen)
                json_fail(parser, "duplicate ui_image component");
            else {
                ui_image_seen = 1;
                *has_ui_image = 1;
                ok = parse_ui_image(parser, ui_image);
            }
        } else {
            json_fail(parser, "unsupported component '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!*has_transform) {
        json_fail(parser, "components must include transform");
        return 0;
    }
    if (*has_mesh_material && !has_model && !*has_terrain && !*has_water) {
        json_fail(parser,
                  "mesh_material requires a renderable component");
        return 0;
    }
    if ((has_model && *has_terrain) || (*has_water && (has_model || *has_terrain))) {
        json_fail(parser,
                  "an entity cannot combine water with static_model or terrain");
        return 0;
    }
    return 1;
}

static int json_read_boolean(JsonParser *parser, int *out_value) {
    json_skip_whitespace(parser);
    if (parser->position + 4 <= parser->length &&
        memcmp(parser->text + parser->position, "true", 4) == 0) {
        parser->position += 4;
        *out_value = 1;
        return 1;
    }
    if (parser->position + 5 <= parser->length &&
        memcmp(parser->text + parser->position, "false", 5) == 0) {
        parser->position += 5;
        *out_value = 0;
        return 1;
    }
    json_fail(parser, "expected a boolean");
    return 0;
}

static int parse_entity(JsonParser *parser, GclScene *scene) {
    char *stable_id = NULL;
    char *asset = NULL;
    GclTerrain terrain = { 0 };
    GclWater water;
    GclTransform transform = { { 0.0f, 0.0f, 0.0f },
                               { 0.0f, 0.0f, 0.0f },
                               { 1.0f, 1.0f, 1.0f } };
    GclMeshMaterial mesh_material;
    int has_id = 0;
    int has_components = 0;
    int has_visible = 0;
    int has_transform = 0;
    int has_mesh_material = 0;
    int has_terrain = 0;
    int has_water = 0;
    GclAudioSource audio_source;
    int has_audio_source = 0;
    int fps_player = 0;
    int fps_player_enabled = 1;
    int fps_player_camera = GCL_FPS_CAMERA_FIRST_PERSON;
    GclFpsPlayerSettings fps_settings;
    int visible = 1;
    GclUiButton ui_button;
    int has_ui_button = 0;
    GclUiImage ui_image;
    int has_ui_image = 0;
    int ok = 0;

    mesh_material_defaults(&mesh_material);
    water_defaults(&water);
    fps_player_settings_defaults(&fps_settings);
    audio_source_defaults(&audio_source);
    ui_button_defaults(&ui_button);
    ui_image_defaults(&ui_image);
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "entity requires id and components");
        return 0;
    }
    for (;;) {
        char *key = NULL;
        if (!json_read_string(parser, &key) || !json_expect(parser, ':')) {
            free(key);
            goto cleanup;
        }
        if (strcmp(key, "id") == 0) {
            if (has_id) json_fail(parser, "duplicate entity id field");
            else {
                has_id = 1;
                ok = json_read_string(parser, &stable_id);
                if (ok && !stable_id[0]) {
                    json_fail(parser, "entity id must not be empty");
                    ok = 0;
                }
            }
        } else if (strcmp(key, "components") == 0) {
            if (has_components) json_fail(parser, "duplicate entity components");
            else {
                has_components = 1;
                ok = parse_components(parser, &transform, &has_transform,
                                      &asset, &terrain, &has_terrain,
                                      &water, &has_water,
                                      &mesh_material,
                                      &has_mesh_material, &audio_source,
                                      &has_audio_source, &fps_player,
                                      &fps_player_enabled,
                                      &fps_player_camera,
                                      &fps_settings,
                                      &ui_button, &has_ui_button,
                                      &ui_image, &has_ui_image);
            }
        } else if (strcmp(key, "visible") == 0) {
            if (has_visible) json_fail(parser, "duplicate entity visibility");
            else {
                has_visible = 1;
                ok = json_read_boolean(parser, &visible);
            }
        } else {
            json_fail(parser, "unsupported entity field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) goto cleanup;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) goto cleanup;
    }
    if (!has_id || !has_components || !has_transform) {
        json_fail(parser, "entity requires id and a transform component");
        goto cleanup;
    }
    ok = scene_add_loaded_entity(scene, stable_id, asset, &transform,
                                 &terrain, has_terrain,
                                 &water, has_water,
                                 &mesh_material, has_mesh_material,
                                 &audio_source, has_audio_source,
                                 fps_player, visible, parser);
    if (ok && fps_player && !fps_player_enabled)
        scene->entities[scene->entity_count - 1].fps_player_enabled = 0;
    if (ok && fps_player)
        scene->entities[scene->entity_count - 1].fps_player_camera =
            fps_player_camera;
    if (ok && fps_player)
        scene->entities[scene->entity_count - 1].fps_player_settings =
            fps_settings;
    if (ok && has_ui_button)
        scene->entities[scene->entity_count - 1].ui_button = ui_button;
    if (ok) scene->entities[scene->entity_count - 1].has_ui_button = has_ui_button;
    if (ok && has_ui_image)
        scene->entities[scene->entity_count - 1].ui_image = ui_image;
    if (ok) scene->entities[scene->entity_count - 1].has_ui_image = has_ui_image;

cleanup:
    free(stable_id);
    free(asset);
    return ok && !parser->failed;
}

static int parse_entities(JsonParser *parser, GclScene *scene) {
    if (!json_expect(parser, '[')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == ']') {
        parser->position++;
        return 1;
    }
    for (;;) {
        if (!parse_entity(parser, scene)) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == ']') {
            parser->position++;
            return 1;
        }
        if (!json_expect(parser, ',')) return 0;
    }
}

static int parse_ecs(JsonParser *parser, GclScene *scene) {
    int has_schema_version = 0;
    int has_entities = 0;
    int schema_version = 0;
    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "ecs requires schema_version and entities");
        return 0;
    }
    for (;;) {
        char *key = NULL;
        int ok = json_read_string(parser, &key);
        if (!ok || !json_expect(parser, ':')) {
            free(key);
            return 0;
        }
        if (strcmp(key, "schema_version") == 0) {
            if (has_schema_version) json_fail(parser, "duplicate ecs.schema_version");
            else {
                has_schema_version = 1;
                ok = json_read_schema_version(parser, &schema_version);
            }
        } else if (strcmp(key, "entities") == 0) {
            if (has_entities) json_fail(parser, "duplicate ecs.entities");
            else {
                has_entities = 1;
                ok = parse_entities(parser, scene);
            }
        } else {
            json_fail(parser, "unsupported ecs field '%s'", key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) return 0;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) return 0;
    }
    if (!has_schema_version || !has_entities) {
        json_fail(parser, "ecs requires schema_version and entities");
        return 0;
    }
    if (schema_version != 1) {
        json_fail(parser, "unsupported ecs schema_version %d", schema_version);
        return 0;
    }
    return 1;
}

enum {
    SETTINGS_FIELD_GAME = 1,
    SETTINGS_FIELD_SCENE = 2,
    SETTINGS_FIELD_ALL = 3
};

static int parse_project_settings(JsonParser *parser,
                                  LegacyEngineSettings *settings,
                                  int allowed_fields,
                                  const char *object_name) {
    JsonKeySet keys = { 0 };
    int schema_version = 0;
    int has_schema_version = 0;
    int ok = 0;

    if (!json_expect(parser, '{')) return 0;
    json_skip_whitespace(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == '}') {
        json_fail(parser, "%s requires schema_version", object_name);
        return 0;
    }
    for (;;) {
        char *key = NULL;
        if (!json_read_string(parser, &key) ||
            !json_key_set_add(parser, &keys, key) ||
            !json_expect(parser, ':')) {
            free(key);
            goto cleanup;
        }
        if (strcmp(key, "schema_version") == 0) {
            if (has_schema_version) {
                json_fail(parser, "duplicate engine_settings.schema_version");
                ok = 0;
            } else {
                has_schema_version = 1;
                ok = json_read_int(parser, &schema_version);
            }
        } else if (strcmp(key, "ui_font_size") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_int(parser, &settings->ui_font_size);
        } else if (strcmp(key, "lock_60_fps") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_boolean(parser, &settings->lock_60_fps);
        } else if (strcmp(key, "theme") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            char *theme = NULL;
            ok = json_read_string(parser, &theme);
            if (ok) {
                if (strcmp(theme, "dark") == 0)
                    settings->theme = GCL_PROJECT_THEME_DARK;
                else if (strcmp(theme, "purple") == 0)
                    settings->theme = GCL_PROJECT_THEME_PURPLE;
                else if (strcmp(theme, "orange") == 0)
                    settings->theme = GCL_PROJECT_THEME_ORANGE;
                else if (strcmp(theme, "blue") == 0)
                    settings->theme = GCL_PROJECT_THEME_BLUE;
                else {
                    json_fail(parser, "unsupported engine_settings.theme '%s'",
                              theme);
                    ok = 0;
                }
            }
            free(theme);
        } else if (strcmp(key, "window_width") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_int(parser, &settings->window_width);
        } else if (strcmp(key, "window_height") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_int(parser, &settings->window_height);
        } else if (strcmp(key, "render_width") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_int(parser, &settings->render_width);
        } else if (strcmp(key, "render_height") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            ok = json_read_int(parser, &settings->render_height);
        } else if (strcmp(key, "loading_title") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            char *value = NULL;
            ok = json_read_string(parser, &value);
            if (ok) {
                size_t len = strlen(value);
                if (len >= sizeof(settings->loading_title)) {
                    json_fail(parser, "loading_title is too long");
                    ok = 0;
                } else {
                    memcpy(settings->loading_title, value, len + 1);
                }
            }
            free(value);
        } else if (strcmp(key, "loading_background_asset") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            char *value = NULL;
            ok = json_read_string(parser, &value);
            if (ok) {
                size_t len = strlen(value);
                if (len >= sizeof(settings->loading_background_asset)) {
                    json_fail(parser, "loading_background_asset is too long");
                    ok = 0;
                } else {
                    memcpy(settings->loading_background_asset, value, len + 1);
                }
            }
            free(value);
        } else if (strcmp(key, "loading_tip") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_GAME)) {
            char *value = NULL;
            ok = json_read_string(parser, &value);
            if (ok) {
                size_t len = strlen(value);
                if (len >= sizeof(settings->loading_tip)) {
                    json_fail(parser, "loading_tip is too long");
                    ok = 0;
                } else {
                    memcpy(settings->loading_tip, value, len + 1);
                }
            }
            free(value);
        } else if (strcmp(key, "exposure") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_float(parser, &settings->exposure);
        } else if (strcmp(key, "ambient_intensity") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_float(parser, &settings->ambient_intensity);
        } else if (strcmp(key, "directional_direction") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_vector3(parser, settings->directional_direction);
        } else if (strcmp(key, "directional_color") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_vector3(parser, settings->directional_color);
        } else if (strcmp(key, "directional_intensity") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_float(parser, &settings->directional_intensity);
        } else if (strcmp(key, "shadows_enabled") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_boolean(parser, &settings->shadows_enabled);
        } else if (strcmp(key, "tone_mapping") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            char *tone_mapping = NULL;
            ok = json_read_string(parser, &tone_mapping);
            if (ok) {
                if (strcmp(tone_mapping, "reinhard") == 0)
                    settings->tone_mapping = GCL_TONE_MAPPING_REINHARD;
                else if (strcmp(tone_mapping, "aces") == 0)
                    settings->tone_mapping = GCL_TONE_MAPPING_ACES;
                else {
                    json_fail(parser,
                              "unsupported %s.tone_mapping '%s'",
                              object_name, tone_mapping);
                    ok = 0;
                }
            }
            free(tone_mapping);
        } else if (strcmp(key, "point_lights") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            size_t count = 0;
            ok = json_expect(parser, '[');
            json_skip_whitespace(parser);
            if (ok && parser->position < parser->length &&
                parser->text[parser->position] != ']') {
                for (;;) {
                    GclScenePointLight *light;
                    JsonKeySet light_keys = { 0 };
                    int has_position = 0;
                    int has_color = 0;
                    int has_intensity = 0;
                    int has_range = 0;
                    if (count >= GCL_SCENE_MAX_POINT_LIGHTS) {
                        json_fail(parser, "too many point lights");
                        ok = 0;
                        break;
                    }
                    light = &settings->point_lights[count];
                    memset(light, 0, sizeof(*light));
                    light->color[0] = light->color[1] = light->color[2] = 1.0f;
                    light->intensity = 1.0f;
                    light->range = 10.0f;
                    if (!json_expect(parser, '{')) {
                        ok = 0;
                        json_key_set_destroy(&light_keys);
                        break;
                    }
                    json_skip_whitespace(parser);
                    if (parser->position < parser->length &&
                        parser->text[parser->position] == '}') {
                        json_fail(parser, "point light requires all fields");
                        ok = 0;
                    } else {
                        for (;;) {
                            char *light_key = NULL;
                            if (!json_read_string(parser, &light_key) ||
                                !json_key_set_add(parser, &light_keys,
                                                  light_key) ||
                                !json_expect(parser, ':')) {
                                free(light_key);
                                ok = 0;
                                break;
                            }
                            if (strcmp(light_key, "position") == 0) {
                                has_position = 1;
                                ok = json_read_vector3(parser, light->position);
                            } else if (strcmp(light_key, "color") == 0) {
                                has_color = 1;
                                ok = json_read_vector3(parser, light->color);
                            } else if (strcmp(light_key, "intensity") == 0) {
                                has_intensity = 1;
                                ok = json_read_float(parser, &light->intensity);
                            } else if (strcmp(light_key, "range") == 0) {
                                has_range = 1;
                                ok = json_read_float(parser, &light->range);
                            } else {
                                json_fail(parser, "unsupported point light field '%s'",
                                          light_key);
                                ok = 0;
                            }
                            free(light_key);
                            if (!ok || parser->failed) break;
                            json_skip_whitespace(parser);
                            if (parser->position < parser->length &&
                                parser->text[parser->position] == '}') {
                                parser->position++;
                                break;
                            }
                            if (!json_expect(parser, ',')) {
                                ok = 0;
                                break;
                            }
                        }
                    }
                    json_key_set_destroy(&light_keys);
                    if (!ok || !has_position || !has_color ||
                        !has_intensity || !has_range) {
                        if (ok)
                            json_fail(parser, "point light requires position, color, intensity and range");
                        ok = 0;
                        break;
                    }
                    count++;
                    json_skip_whitespace(parser);
                    if (parser->position < parser->length &&
                        parser->text[parser->position] == ']')
                        break;
                    if (!json_expect(parser, ',')) {
                        ok = 0;
                        break;
                    }
                }
            }
            if (ok) {
                ok = json_expect(parser, ']');
                settings->point_light_count = count;
            }
        } else if (strcmp(key, "skybox_asset") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            char *asset = NULL;
            size_t length;
            ok = json_read_string(parser, &asset);
            if (ok) {
                length = strlen(asset);
                if (length >= sizeof(settings->skybox_asset)) {
                    json_fail(parser, "skybox asset path is too long");
                    ok = 0;
                } else {
                    memcpy(settings->skybox_asset, asset, length + 1);
                }
            }
            free(asset);
        } else if (strcmp(key, "skybox_clouds_enabled") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_boolean(parser,
                                   &settings->skybox_clouds_enabled);
        } else if (strcmp(key, "skybox_stars_enabled") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_boolean(parser,
                                   &settings->skybox_stars_enabled);
        } else if (strcmp(key, "skybox_day_cycle") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_int(parser, &settings->skybox_day_cycle);
        } else if (strcmp(key, "skybox_day_length_seconds") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_float(parser,
                                 &settings->skybox_day_length_seconds);
        } else if (strcmp(key, "skybox_cloud_speed") == 0 &&
                   (allowed_fields & SETTINGS_FIELD_SCENE)) {
            ok = json_read_float(parser, &settings->skybox_cloud_speed);
        } else {
            json_fail(parser, "unsupported %s field '%s'", object_name, key);
            ok = 0;
        }
        free(key);
        if (!ok || parser->failed) goto cleanup;
        json_skip_whitespace(parser);
        if (parser->position < parser->length &&
            parser->text[parser->position] == '}') {
            parser->position++;
            break;
        }
        if (!json_expect(parser, ',')) goto cleanup;
    }
    if (!has_schema_version || schema_version != 1) {
        json_fail(parser, "%s requires supported schema_version 1", object_name);
        goto cleanup;
    }
    if (!legacy_engine_settings_valid(settings)) {
        json_fail(parser, "%s value is outside supported ranges", object_name);
        goto cleanup;
    }
    ok = 1;

cleanup:
    json_key_set_destroy(&keys);
    return ok && !parser->failed;
}

GclScene *gcl_scene_load_project_json(const char *project_json,
                                     char *error, size_t error_capacity) {
    JsonParser parser;
    JsonKeySet root_keys = { 0 };
    GclScene *scene = NULL;
    int has_ecs = 0;
    int has_engine_settings = 0;
    int has_game_settings = 0;
    int has_scene_settings = 0;
    int ok = 0;
    if (error && error_capacity) error[0] = '\0';
    if (!project_json) {
        set_error(error, error_capacity, "project JSON is required");
        return NULL;
    }
    scene = scene_create();
    if (!scene) {
        set_error(error, error_capacity, "out of memory while creating scene");
        return NULL;
    }
    memset(&parser, 0, sizeof(parser));
    parser.text = project_json;
    parser.length = strlen(project_json);
    parser.error = error;
    parser.error_capacity = error_capacity;
    if (!json_expect(&parser, '{')) goto cleanup;
    json_skip_whitespace(&parser);
    if (parser.position < parser.length && parser.text[parser.position] == '}') {
        parser.position++;
    } else {
        for (;;) {
            char *key = NULL;
            if (!json_read_string(&parser, &key) ||
                !json_key_set_add(&parser, &root_keys, key) ||
                !json_expect(&parser, ':')) {
                free(key);
                goto cleanup;
            }
            if (strcmp(key, "ecs") == 0) {
                if (has_ecs) {
                    json_fail(&parser, "duplicate top-level ecs field");
                    free(key);
                    goto cleanup;
                }
                has_ecs = 1;
                ok = parse_ecs(&parser, scene);
            } else if (strcmp(key, "engine_settings") == 0) {
                if (has_engine_settings) {
                    json_fail(&parser, "duplicate top-level engine_settings field");
                    free(key);
                    goto cleanup;
                }
                has_engine_settings = 1;
                {
                    LegacyEngineSettings legacy =
                        default_legacy_engine_settings();
                    if (has_game_settings || has_scene_settings) {
                        json_fail(&parser,
                            "legacy engine_settings cannot be combined with split settings");
                        ok = 0;
                    } else {
                        ok = parse_project_settings(&parser, &legacy,
                            SETTINGS_FIELD_ALL, "engine_settings");
                        if (ok)
                            split_legacy_settings(&legacy,
                                &scene->game_settings,
                                &scene->scene_settings);
                    }
                }
            } else if (strcmp(key, "game_settings") == 0) {
                LegacyEngineSettings split =
                    default_legacy_engine_settings();
                if (has_game_settings || has_engine_settings) {
                    json_fail(&parser, "duplicate or mixed game settings");
                    ok = 0;
                } else {
                    has_game_settings = 1;
                    ok = parse_project_settings(&parser, &split,
                        SETTINGS_FIELD_GAME, "game_settings");
                    if (ok) {
                        GclSceneSettings ignored_scene =
                            default_scene_settings();
                        split_legacy_settings(&split,
                            &scene->game_settings, &ignored_scene);
                    }
                }
            } else if (strcmp(key, "scene_settings") == 0) {
                LegacyEngineSettings split =
                    default_legacy_engine_settings();
                if (has_scene_settings || has_engine_settings) {
                    json_fail(&parser, "duplicate or mixed scene settings");
                    ok = 0;
                } else {
                    has_scene_settings = 1;
                    ok = parse_project_settings(&parser, &split,
                        SETTINGS_FIELD_SCENE, "scene_settings");
                    if (ok) {
                        GclGameSettings ignored_game =
                            default_game_settings();
                        split_legacy_settings(&split, &ignored_game,
                            &scene->scene_settings);
                    }
                }
            } else {
                ok = json_skip_value(&parser, 0);
            }
            free(key);
            if (!ok || parser.failed) goto cleanup;
            json_skip_whitespace(&parser);
            if (parser.position < parser.length &&
                parser.text[parser.position] == '}') {
                parser.position++;
                break;
            }
            if (!json_expect(&parser, ',')) goto cleanup;
        }
    }
    json_skip_whitespace(&parser);
    if (parser.position != parser.length) {
        json_fail(&parser, "unexpected content after project object");
        goto cleanup;
    }
    ok = 1;

cleanup:
    json_key_set_destroy(&root_keys);
    if (!ok || parser.failed) {
        gcl_scene_destroy(scene);
        return NULL;
    }
    return scene;
}

size_t gcl_scene_entity_count(const GclScene *scene) {
    return scene ? scene->entity_count : 0;
}

static size_t scene_entity_index(const GclScene *scene, GclEntity entity) {
    size_t i;
    if (!scene) return SIZE_MAX;
    for (i = 0; i < scene->entity_count; ++i) {
        if (scene->entities[i].handle.index == entity.index &&
            scene->entities[i].handle.generation == entity.generation)
            return i;
    }
    return SIZE_MAX;
}

static int transform_is_finite(const GclTransform *transform) {
    size_t i;
    if (!transform) return 0;
    for (i = 0; i < 3; ++i) {
        if (!isfinite(transform->position[i]) ||
            !isfinite(transform->rotation_degrees[i]) ||
            !isfinite(transform->scale[i]))
            return 0;
    }
    return 1;
}

int gcl_scene_fps_player_find(const GclScene *scene, GclEntity *out_entity,
                              const GclTransform **out_transform) {
    size_t i;
    if (!scene) return 0;
    for (i = 0; i < scene->entity_count; ++i) {
        const GclSceneEntity *entry = &scene->entities[i];
        const GclTransform *transform;
        if (!entry->fps_player || !entry->fps_player_enabled) continue;
        transform = gcl_ecs_transform_get(scene->world, entry->handle);
        if (!transform) return 0;
        if (out_entity) *out_entity = entry->handle;
        if (out_transform) *out_transform = transform;
        return 1;
    }
    return 0;
}

int gcl_scene_fps_player_component_find(const GclScene *scene,
                                        GclEntity *out_entity,
                                        const GclTransform **out_transform) {
    size_t i;
    if (!scene) return 0;
    for (i = 0; i < scene->entity_count; ++i) {
        const GclSceneEntity *entry = &scene->entities[i];
        const GclTransform *transform;
        if (!entry->fps_player) continue;
        transform = gcl_ecs_transform_get(scene->world, entry->handle);
        if (!transform) return 0;
        if (out_entity) *out_entity = entry->handle;
        if (out_transform) *out_transform = transform;
        return 1;
    }
    return 0;
}

int gcl_scene_fps_player_enabled(const GclScene *scene, GclEntity entity) {
    size_t index = scene_entity_index(scene, entity);
    return index != SIZE_MAX && scene->entities[index].fps_player &&
        scene->entities[index].fps_player_enabled;
}

int gcl_scene_fps_player_enabled_set(GclScene *scene, GclEntity entity,
                                     int enabled, char *error,
                                     size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX || !scene->entities[index].fps_player ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity does not have the FPS Player component");
        return 0;
    }
    if (enabled != 0 && enabled != 1) {
        set_error(error, error_capacity, "FPS Player enabled must be 0 or 1");
        return 0;
    }
    scene->entities[index].fps_player_enabled = enabled;
    return 1;
}

int gcl_scene_fps_player_camera_get(const GclScene *scene, GclEntity entity) {
    size_t index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX || !scene->entities[index].fps_player)
        return GCL_FPS_CAMERA_DEFAULT;
    return scene->entities[index].fps_player_camera;
}

int gcl_scene_fps_player_camera_set(GclScene *scene, GclEntity entity,
                                    int camera_mode, char *error,
                                    size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX || !scene->entities[index].fps_player ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity does not have the FPS Player component");
        return 0;
    }
    if (camera_mode < GCL_FPS_CAMERA_DEFAULT ||
        camera_mode > GCL_FPS_CAMERA_ACTION_3D) {
        set_error(error, error_capacity, "unsupported FPS Player camera mode");
        return 0;
    }
    scene->entities[index].fps_player_camera = camera_mode;
    return 1;
}

void gcl_scene_fps_player_settings_get(const GclScene *scene,GclEntity entity,
                                      GclFpsPlayerSettings *out_settings) {
    size_t index=scene_entity_index(scene,entity);
    if(!out_settings)return;
    if(index==SIZE_MAX||!scene->entities[index].fps_player)
        fps_player_settings_defaults(out_settings);
    else *out_settings=scene->entities[index].fps_player_settings;
}

int gcl_scene_fps_player_settings_set(GclScene *scene,GclEntity entity,
                                      const GclFpsPlayerSettings *settings,
                                      char *error,size_t error_capacity) {
    size_t index=scene_entity_index(scene,entity);
    if(error&&error_capacity)error[0]='\0';
    if(index==SIZE_MAX||!gcl_ecs_entity_is_alive(scene->world,entity)||
       !scene->entities[index].fps_player){
        set_error(error,error_capacity,"entity does not have the FPS Player component");
        return 0;
    }
    if(!fps_player_settings_valid(settings)){
        set_error(error,error_capacity,"FPS Player settings are outside supported ranges");
        return 0;
    }
    scene->entities[index].fps_player_settings=*settings;
    return 1;
}

int gcl_scene_fps_player_set(GclScene *scene, GclEntity entity, int enabled,
                             char *error, size_t error_capacity) {
    size_t index;
    size_t i;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity handle does not belong to this scene");
        return 0;
    }
    if (enabled != 0 && enabled != 1) {
        set_error(error, error_capacity, "fps_player enabled must be 0 or 1");
        return 0;
    }
    if (enabled) {
        for (i = 0; i < scene->entity_count; ++i) {
            if (i != index && scene->entities[i].fps_player) {
                set_error(error, error_capacity,
                          "scene already contains an fps_player entity");
                return 0;
            }
        }
    }
    scene->entities[index].fps_player = enabled;
    scene->entities[index].fps_player_enabled = enabled;
    if (enabled)
        scene->entities[index].fps_player_camera =
            GCL_FPS_CAMERA_FIRST_PERSON;
    return 1;
}

int gcl_scene_entity_create(GclScene *scene, const char *stable_id,
                            const GclTransform *transform,
                            const char *static_model_asset,
                            GclEntity *out_entity,
                            char *error, size_t error_capacity) {
    size_t i;
    char *id_copy;
    char *asset_copy = NULL;
    GclEntity handle;
    GclSceneEntity *entry;
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !stable_id || !stable_id[0] || !out_entity ||
        !transform_is_finite(transform)) {
        set_error(error, error_capacity,
                  "entity creation requires a scene, non-empty id, finite transform and output handle");
        return 0;
    }
    if (static_model_asset && !valid_asset_path(static_model_asset)) {
        set_error(error, error_capacity,
                  "static_model asset must be under assets/ or a built-in model");
        return 0;
    }
    for (i = 0; i < scene->entity_count; ++i) {
        if (strcmp(scene->entities[i].stable_id, stable_id) == 0) {
            set_error(error, error_capacity,
                      "duplicate entity id '%s'", stable_id);
            return 0;
        }
    }
    if (!reserve_scene_entities(scene, scene->entity_count + 1)) {
        set_error(error, error_capacity,
                  "out of memory while adding scene entity");
        return 0;
    }
    id_copy = duplicate_string(stable_id);
    if (static_model_asset) asset_copy = duplicate_string(static_model_asset);
    if (!id_copy || (static_model_asset && !asset_copy)) {
        free(id_copy);
        free(asset_copy);
        set_error(error, error_capacity,
                  "out of memory while copying entity data");
        return 0;
    }
    if (!gcl_ecs_entity_create(scene->world, &handle)) {
        free(id_copy);
        free(asset_copy);
        set_error(error, error_capacity, "could not allocate scene entity");
        return 0;
    }
    if (!gcl_ecs_transform_set(scene->world, handle, transform)) {
        gcl_ecs_entity_destroy(scene->world, handle);
        free(id_copy);
        free(asset_copy);
        set_error(error, error_capacity,
                  "could not allocate entity transform");
        return 0;
    }
    entry = &scene->entities[scene->entity_count++];
    entry->handle = handle;
    entry->stable_id = id_copy;
    entry->static_model_asset = asset_copy;
    mesh_material_defaults(&entry->mesh_material);
    entry->has_mesh_material = 0;
    audio_source_defaults(&entry->audio_source);
    entry->has_audio_source = 0;
    memset(&entry->terrain, 0, sizeof(entry->terrain));
    entry->has_terrain = 0;
    water_defaults(&entry->water);
    entry->has_water = 0;
    entry->fps_player = 0;
    entry->fps_player_enabled = 0;
    entry->fps_player_camera = GCL_FPS_CAMERA_FIRST_PERSON;
    fps_player_settings_defaults(&entry->fps_player_settings);
    entry->visible = 1;
    entry->has_ui_button = 0;
    ui_button_defaults(&entry->ui_button);
    entry->has_ui_image = 0;
    ui_image_defaults(&entry->ui_image);
    *out_entity = handle;
    return 1;
}

int gcl_scene_entity_destroy(GclScene *scene, GclEntity entity,
                             char *error, size_t error_capacity) {
    size_t index;
    size_t last;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity handle does not belong to this scene");
        return 0;
    }
    if (!gcl_ecs_entity_destroy(scene->world, entity)) {
        set_error(error, error_capacity,
                  "could not destroy scene entity");
        return 0;
    }
    free(scene->entities[index].stable_id);
    free(scene->entities[index].static_model_asset);
    last = scene->entity_count - 1;
    if (index != last) scene->entities[index] = scene->entities[last];
    scene->entity_count--;
    return 1;
}

int gcl_scene_entity_find(const GclScene *scene, const char *stable_id,
                          GclEntity *out_entity) {
    size_t i;
    if (!scene || !stable_id || !out_entity) return 0;
    for (i = 0; i < scene->entity_count; ++i) {
        if (strcmp(scene->entities[i].stable_id, stable_id) == 0) {
            *out_entity = scene->entities[i].handle;
            return 1;
        }
    }
    return 0;
}

int gcl_scene_entity_rename(GclScene *scene, GclEntity entity,
                            const char *stable_id,
                            char *error, size_t error_capacity) {
    size_t index;
    size_t i;
    char *id_copy;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity) ||
        !stable_id || !stable_id[0]) {
        set_error(error, error_capacity,
                  "renaming requires a live entity and non-empty name");
        return 0;
    }
    if (strcmp(scene->entities[index].stable_id, stable_id) == 0) return 1;
    for (i = 0; i < scene->entity_count; ++i) {
        if (i != index &&
            strcmp(scene->entities[i].stable_id, stable_id) == 0) {
            set_error(error, error_capacity,
                      "entity name '%s' is already in use", stable_id);
            return 0;
        }
    }
    id_copy = duplicate_string(stable_id);
    if (!id_copy) {
        set_error(error, error_capacity,
                  "out of memory while renaming scene entity");
        return 0;
    }
    free(scene->entities[index].stable_id);
    scene->entities[index].stable_id = id_copy;
    return 1;
}

int gcl_scene_entity_visible(const GclScene *scene, GclEntity entity) {
    size_t index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity))
        return 0;
    return scene->entities[index].visible;
}

int gcl_scene_entity_visible_set(GclScene *scene, GclEntity entity,
                                 int visible,
                                 char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity handle does not belong to this scene");
        return 0;
    }
    if (visible != 0 && visible != 1) {
        set_error(error, error_capacity, "visible must be 0 or 1");
        return 0;
    }
    scene->entities[index].visible = visible;
    return 1;
}

int gcl_scene_entity_at(const GclScene *scene, size_t index,
                        const char **out_stable_id, GclEntity *out_entity,
                        const GclTransform **out_transform,
                        const char **out_static_model_asset) {
    const GclSceneEntity *entry;
    const GclTransform *transform;
    if (!scene || index >= scene->entity_count) return 0;
    entry = &scene->entities[index];
    transform = gcl_ecs_transform_get(scene->world, entry->handle);
    if (!transform) return 0;
    if (out_stable_id) *out_stable_id = entry->stable_id;
    if (out_entity) *out_entity = entry->handle;
    if (out_transform) *out_transform = transform;
    if (out_static_model_asset)
        *out_static_model_asset = entry->static_model_asset;
    return 1;
}

int gcl_scene_render_asset_get(const GclScene *scene, GclEntity entity,
                               const char **out_asset) {
    size_t index = scene_entity_index(scene, entity);
    if (!out_asset || index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity))
        return 0;
    if (scene->entities[index].static_model_asset)
        *out_asset = scene->entities[index].static_model_asset;
    else if (scene->entities[index].has_terrain &&
             scene->entities[index].terrain.source ==
                 GCL_TERRAIN_SOURCE_OBJ &&
             scene->entities[index].terrain.source_obj[0])
        *out_asset = scene->entities[index].terrain.source_obj;
    else if (scene->entities[index].has_terrain &&
             scene->entities[index].terrain.source ==
                 GCL_TERRAIN_SOURCE_GENERATE) {
        static _Thread_local char terrain_key[96];
        const GclTerrain *t = &scene->entities[index].terrain;
        snprintf(terrain_key, sizeof(terrain_key),
                 "builtin/terrain:%.3f:%.3f:%d", t->size, t->height_scale, t->seed);
        *out_asset = terrain_key;
    }
    else if (scene->entities[index].has_water &&
             scene->entities[index].water.asset[0])
        *out_asset = scene->entities[index].water.asset;
    else
        *out_asset = NULL;
    return 1;
}

int gcl_scene_transform_set(GclScene *scene, GclEntity entity,
                            const GclTransform *transform) {
    if (scene_entity_index(scene, entity) == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity) ||
        !transform_is_finite(transform))
        return 0;
    return gcl_ecs_transform_set(scene->world, entity, transform);
}

int gcl_scene_static_model_set(GclScene *scene, GclEntity entity,
                               const char *asset,
                               char *error, size_t error_capacity) {
    size_t index;
    char *asset_copy = NULL;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "entity handle does not belong to this scene");
        return 0;
    }
    if (asset && !valid_asset_path(asset)) {
        set_error(error, error_capacity,
                  "static_model asset must be under assets/ or a built-in model");
        return 0;
    }
    if (asset && (scene->entities[index].has_terrain ||
                  scene->entities[index].has_water)) {
        set_error(error, error_capacity,
                  "remove terrain before adding static_model");
        return 0;
    }
    if (asset) {
        asset_copy = duplicate_string(asset);
        if (!asset_copy) {
            set_error(error, error_capacity,
                      "out of memory while copying model asset path");
            return 0;
        }
    }
    free(scene->entities[index].static_model_asset);
    scene->entities[index].static_model_asset = asset_copy;
    if (!asset && !scene->entities[index].has_terrain &&
        !scene->entities[index].has_water) {
        mesh_material_defaults(&scene->entities[index].mesh_material);
        scene->entities[index].has_mesh_material = 0;
    }
    return 1;
}

int gcl_scene_mesh_material_get(const GclScene *scene, GclEntity entity,
                                GclMeshMaterial *out_material,
                                int *out_has_override,
                                char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (!out_material || index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity) ||
        (!scene->entities[index].static_model_asset &&
         !scene->entities[index].has_terrain &&
         !scene->entities[index].has_water)) {
        set_error(error, error_capacity,
                  "mesh material requires a live entity with static_model or terrain");
        return 0;
    }
    if (scene->entities[index].has_mesh_material)
        *out_material = scene->entities[index].mesh_material;
    else
        mesh_material_defaults(out_material);
    if (out_has_override)
        *out_has_override = scene->entities[index].has_mesh_material;
    return 1;
}

int gcl_scene_mesh_material_set(GclScene *scene, GclEntity entity,
                                const GclMeshMaterial *material,
                                char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity) ||
        (!scene->entities[index].static_model_asset &&
         !scene->entities[index].has_terrain &&
         !scene->entities[index].has_water)) {
        set_error(error, error_capacity,
                  "mesh material requires a live entity with static_model or terrain");
        return 0;
    }
    if (!mesh_material_valid(material)) {
        set_error(error, error_capacity, "invalid mesh material values");
        return 0;
    }
    scene->entities[index].mesh_material = *material;
    scene->entities[index].has_mesh_material = 1;
    return 1;
}

int gcl_scene_mesh_material_reset(GclScene *scene, GclEntity entity,
                                  char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity) ||
        (!scene->entities[index].static_model_asset &&
         !scene->entities[index].has_terrain &&
         !scene->entities[index].has_water)) {
        set_error(error, error_capacity,
                  "mesh material requires a live entity with static_model or terrain");
        return 0;
    }
    mesh_material_defaults(&scene->entities[index].mesh_material);
    scene->entities[index].has_mesh_material = 0;
    return 1;
}

int gcl_scene_audio_source_get(const GclScene *scene, GclEntity entity,
                               GclAudioSource *out_source,
                               int *out_has_source,
                               char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (!out_source || index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "audio source requires a live scene entity");
        return 0;
    }
    if (scene->entities[index].has_audio_source)
        *out_source = scene->entities[index].audio_source;
    else
        audio_source_defaults(out_source);
    if (out_has_source)
        *out_has_source = scene->entities[index].has_audio_source;
    return 1;
}

int gcl_scene_audio_source_set(GclScene *scene, GclEntity entity,
                               const GclAudioSource *source,
                               char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "audio source requires a live scene entity");
        return 0;
    }
    if (!audio_source_valid(source)) {
        set_error(error, error_capacity,
                  "invalid audio source asset path, volume or loop setting");
        return 0;
    }
    scene->entities[index].audio_source = *source;
    scene->entities[index].has_audio_source = 1;
    return 1;
}

int gcl_scene_terrain_get(const GclScene *scene, GclEntity entity,
                          GclTerrain *out_terrain, int *out_has_terrain,
                          char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (!out_terrain || index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "terrain requires a live scene entity");
        return 0;
    }
    if (scene->entities[index].has_terrain)
        *out_terrain = scene->entities[index].terrain;
    else
        memset(out_terrain, 0, sizeof(*out_terrain));
    if (out_has_terrain)
        *out_has_terrain = scene->entities[index].has_terrain;
    return 1;
}

int gcl_scene_terrain_set(GclScene *scene, GclEntity entity,
                          const GclTerrain *terrain,
                          char *error, size_t error_capacity) {
    size_t index;
    if (error && error_capacity) error[0] = '\0';
    index = scene_entity_index(scene, entity);
    if (index == SIZE_MAX ||
        !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity,
                  "terrain requires a live scene entity");
        return 0;
    }
    if (!terrain ||
        !memchr(terrain->source_obj, '\0', sizeof(terrain->source_obj))) {
        set_error(error, error_capacity,
                  "terrain source OBJ path is invalid");
        return 0;
    }
    if (terrain->source == GCL_TERRAIN_SOURCE_NONE) {
        int had_terrain = scene->entities[index].has_terrain;
        memset(&scene->entities[index].terrain, 0,
               sizeof(scene->entities[index].terrain));
        scene->entities[index].has_terrain = 0;
        if (had_terrain && scene->entities[index].has_mesh_material) {
            mesh_material_defaults(&scene->entities[index].mesh_material);
            scene->entities[index].has_mesh_material = 0;
        }
        return 1;
    }
    if (!terrain_valid(terrain)) {
        set_error(error, error_capacity,
                  "terrain must use Generate or an OBJ asset under assets/");
        return 0;
    }
    if (scene->entities[index].static_model_asset ||
        scene->entities[index].has_water) {
        set_error(error, error_capacity,
                  "remove static_model or water before adding terrain");
        return 0;
    }
    scene->entities[index].terrain = *terrain;
    if (terrain->source == GCL_TERRAIN_SOURCE_GENERATE)
        scene->entities[index].terrain.source_obj[0] = '\0';
    scene->entities[index].has_terrain = 1;
    return 1;
}

int gcl_scene_water_get(const GclScene *scene, GclEntity entity,
                        GclWater *out_water, int *out_has_water,
                        char *error, size_t error_capacity) {
    size_t index=scene_entity_index(scene,entity);
    if(error&&error_capacity)error[0]='\0';
    if(!out_water||index==SIZE_MAX||!gcl_ecs_entity_is_alive(scene->world,entity)){
        set_error(error,error_capacity,"water requires a live scene entity");return 0;
    }
    if(scene->entities[index].has_water)*out_water=scene->entities[index].water;
    else water_defaults(out_water);
    if(out_has_water)*out_has_water=scene->entities[index].has_water;
    return 1;
}

int gcl_scene_water_set(GclScene *scene,GclEntity entity,
                        const GclWater *water,char *error,size_t error_capacity) {
    size_t index=scene_entity_index(scene,entity);
    if(error&&error_capacity)error[0]='\0';
    if(index==SIZE_MAX||!gcl_ecs_entity_is_alive(scene->world,entity)){
        set_error(error,error_capacity,"water requires a live scene entity");return 0;
    }
    if(!water_valid(water)){
        set_error(error,error_capacity,"water has invalid mesh or settings");return 0;
    }
    if(scene->entities[index].static_model_asset||scene->entities[index].has_terrain){
        set_error(error,error_capacity,"remove static_model or terrain before adding water");return 0;
    }
    scene->entities[index].water=*water;
    scene->entities[index].has_water=1;
    return 1;
}

/* ---- ui_button public API ----------------------------------------------- */

int gcl_scene_ui_button_get(const GclScene *scene, GclEntity entity,
                             GclUiButton *out_button, int *out_has_button,
                             char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_button requires a live scene entity");
        return 0;
    }
    if (out_has_button) *out_has_button = scene->entities[index].has_ui_button;
    if (out_button) {
        if (scene->entities[index].has_ui_button)
            *out_button = scene->entities[index].ui_button;
        else
            ui_button_defaults(out_button);
    }
    return 1;
}

int gcl_scene_ui_button_set(GclScene *scene, GclEntity entity,
                             const GclUiButton *button,
                             char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_button requires a live scene entity");
        return 0;
    }
    if (!ui_button_valid(button)) {
        set_error(error, error_capacity,
                  "ui_button values are outside supported ranges");
        return 0;
    }
    scene->entities[index].ui_button = *button;
    scene->entities[index].has_ui_button = 1;
    return 1;
}

int gcl_scene_ui_button_remove(GclScene *scene, GclEntity entity,
                                char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_button requires a live scene entity");
        return 0;
    }
    scene->entities[index].has_ui_button = 0;
    ui_button_defaults(&scene->entities[index].ui_button);
    return 1;
}

/* ---- ui_image public API ------------------------------------------------ */

int gcl_scene_ui_image_get(const GclScene *scene, GclEntity entity,
                            GclUiImage *out_image, int *out_has_image,
                            char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_image requires a live scene entity");
        return 0;
    }
    if (out_has_image) *out_has_image = scene->entities[index].has_ui_image;
    if (out_image) {
        if (scene->entities[index].has_ui_image)
            *out_image = scene->entities[index].ui_image;
        else
            ui_image_defaults(out_image);
    }
    return 1;
}

int gcl_scene_ui_image_set(GclScene *scene, GclEntity entity,
                            const GclUiImage *image,
                            char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_image requires a live scene entity");
        return 0;
    }
    if (!ui_image_valid(image)) {
        set_error(error, error_capacity,
                  "ui_image values are outside supported ranges");
        return 0;
    }
    scene->entities[index].ui_image = *image;
    scene->entities[index].has_ui_image = 1;
    return 1;
}

int gcl_scene_ui_image_remove(GclScene *scene, GclEntity entity,
                               char *error, size_t error_capacity) {
    size_t index = scene_entity_index(scene, entity);
    if (error && error_capacity) error[0] = '\0';
    if (index == SIZE_MAX || !gcl_ecs_entity_is_alive(scene->world, entity)) {
        set_error(error, error_capacity, "ui_image requires a live scene entity");
        return 0;
    }
    scene->entities[index].has_ui_image = 0;
    ui_image_defaults(&scene->entities[index].ui_image);
    return 1;
}

static int string_builder_reserve(StringBuilder *builder, size_t extra) {
    size_t required;
    size_t next;
    char *grown;
    if (extra > SIZE_MAX - builder->length - 1) return 0;
    required = builder->length + extra + 1;
    if (required <= builder->capacity) return 1;
    next = builder->capacity ? builder->capacity : 256;
    while (next < required) {
        if (next > SIZE_MAX / 2) {
            next = required;
            break;
        }
        next *= 2;
    }
    grown = (char *)realloc(builder->data, next);
    if (!grown) return 0;
    builder->data = grown;
    builder->capacity = next;
    return 1;
}

static int string_builder_append_n(StringBuilder *builder, const char *text,
                                   size_t length) {
    if (!string_builder_reserve(builder, length)) return 0;
    memcpy(builder->data + builder->length, text, length);
    builder->length += length;
    builder->data[builder->length] = '\0';
    return 1;
}

static int string_builder_append(StringBuilder *builder, const char *text) {
    return string_builder_append_n(builder, text, strlen(text));
}

static int string_builder_append_char(StringBuilder *builder, char ch) {
    return string_builder_append_n(builder, &ch, 1);
}

static int string_builder_append_json_string(StringBuilder *builder,
                                             const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    if (!string_builder_append_char(builder, '"')) return 0;
    while (*cursor) {
        char escaped[7];
        switch (*cursor) {
            case '"':
                if (!string_builder_append(builder, "\\\"")) return 0;
                break;
            case '\\':
                if (!string_builder_append(builder, "\\\\")) return 0;
                break;
            case '\b':
                if (!string_builder_append(builder, "\\b")) return 0;
                break;
            case '\f':
                if (!string_builder_append(builder, "\\f")) return 0;
                break;
            case '\n':
                if (!string_builder_append(builder, "\\n")) return 0;
                break;
            case '\r':
                if (!string_builder_append(builder, "\\r")) return 0;
                break;
            case '\t':
                if (!string_builder_append(builder, "\\t")) return 0;
                break;
            default:
                if (*cursor < 0x20u) {
                    snprintf(escaped, sizeof(escaped), "\\u%04x", *cursor);
                    if (!string_builder_append(builder, escaped)) return 0;
                } else if (!string_builder_append_char(builder, (char)*cursor)) {
                    return 0;
                }
                break;
        }
        cursor++;
    }
    return string_builder_append_char(builder, '"');
}

static int string_builder_append_float(StringBuilder *builder, float value) {
    char formatted[64];
    const char *decimal_point;
    char *decimal;
    int length;
    if (!isfinite(value)) return 0;
    length = snprintf(formatted, sizeof(formatted), "%.9g", (double)value);
    if (length < 0 || (size_t)length >= sizeof(formatted)) return 0;
    decimal_point = localeconv()->decimal_point;
    if (!decimal_point || !decimal_point[0] ||
        strcmp(decimal_point, ".") == 0)
        return string_builder_append_n(builder, formatted, (size_t)length);
    decimal = strstr(formatted, decimal_point);
    if (!decimal) return string_builder_append_n(builder, formatted, (size_t)length);
    return string_builder_append_n(builder, formatted,
                                   (size_t)(decimal - formatted)) &&
        string_builder_append_char(builder, '.') &&
        string_builder_append(builder, decimal + strlen(decimal_point));
}

static int string_builder_append_int(StringBuilder *builder, int value) {
    char formatted[32];
    int length = snprintf(formatted, sizeof(formatted), "%d", value);
    return length >= 0 && (size_t)length < sizeof(formatted) &&
        string_builder_append_n(builder, formatted, (size_t)length);
}

static int append_vector3(StringBuilder *builder, const float vector[3]) {
    return string_builder_append_char(builder, '[') &&
        string_builder_append_float(builder, vector[0]) &&
        string_builder_append_char(builder, ',') &&
        string_builder_append_float(builder, vector[1]) &&
        string_builder_append_char(builder, ',') &&
        string_builder_append_float(builder, vector[2]) &&
        string_builder_append_char(builder, ']');
}

static char *serialize_ecs(const GclScene *scene, char *error,
                           size_t error_capacity) {
    StringBuilder builder = { 0 };
    size_t i;
    if (!string_builder_append(&builder,
            "{\"schema_version\":1,\"entities\":[")) goto out_of_memory;
    for (i = 0; i < scene->entity_count; ++i) {
        const GclSceneEntity *entry = &scene->entities[i];
        const GclTransform *transform =
            gcl_ecs_transform_get(scene->world, entry->handle);
        if (!transform) {
            set_error(error, error_capacity,
                      "scene entity '%s' has no live transform",
                      entry->stable_id);
            free(builder.data);
            return NULL;
        }
        if (i && !string_builder_append_char(&builder, ',')) goto out_of_memory;
        if (!string_builder_append(&builder, "{\"id\":") ||
            !string_builder_append_json_string(&builder, entry->stable_id))
            goto out_of_memory;
        if (!entry->visible &&
            !string_builder_append(&builder, ",\"visible\":false"))
            goto out_of_memory;
        if (!string_builder_append(&builder,
                ",\"components\":{\"transform\":{"
                "\"position\":") ||
            !append_vector3(&builder, transform->position) ||
            !string_builder_append(&builder, ",\"rotation_degrees\":") ||
            !append_vector3(&builder, transform->rotation_degrees) ||
            !string_builder_append(&builder, ",\"scale\":") ||
            !append_vector3(&builder, transform->scale) ||
            !string_builder_append_char(&builder, '}'))
            goto out_of_memory;
        if (entry->static_model_asset) {
            if (!string_builder_append(&builder, ",\"static_model\":{\"asset\":") ||
                !string_builder_append_json_string(&builder,
                    entry->static_model_asset) ||
                !string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->has_terrain) {
            if (!string_builder_append(&builder,
                    ",\"terrain\":{\"source\":") ||
                !string_builder_append_json_string(&builder,
                    entry->terrain.source == GCL_TERRAIN_SOURCE_OBJ
                        ? "obj" : "generate") ||
                (entry->terrain.source == GCL_TERRAIN_SOURCE_OBJ &&
                 entry->terrain.source_obj[0] &&
                 (!string_builder_append(&builder, ",\"source_obj\":") ||
                  !string_builder_append_json_string(&builder,
                    entry->terrain.source_obj))) ||
                !string_builder_append(&builder, ",\"size\":") ||
                !string_builder_append_float(&builder, entry->terrain.size) ||
                !string_builder_append(&builder, ",\"height_scale\":") ||
                !string_builder_append_float(&builder,
                                             entry->terrain.height_scale) ||
                !string_builder_append(&builder, ",\"seed\":") ||
                !string_builder_append_int(&builder, entry->terrain.seed) ||
                !string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->has_water) {
            const GclWater *w=&entry->water;
            if(!string_builder_append(&builder,
                   ",\"water\":{\"asset\":")||
               !string_builder_append_json_string(&builder,w->asset)||
               !string_builder_append(&builder,",\"alpha\":")||!string_builder_append_float(&builder,w->alpha)||
               !string_builder_append(&builder,",\"reflection\":")||!string_builder_append_float(&builder,w->reflection)||
               !string_builder_append(&builder,",\"refraction\":")||!string_builder_append_float(&builder,w->refraction)||
               !string_builder_append(&builder,",\"fresnel\":")||!string_builder_append_float(&builder,w->fresnel)||
               !string_builder_append(&builder,",\"wave_strength\":")||!string_builder_append_float(&builder,w->wave_strength)||
               !string_builder_append(&builder,",\"wave_speed\":")||!string_builder_append_float(&builder,w->wave_speed)||
               !string_builder_append(&builder,",\"wave_scale\":")||!string_builder_append_float(&builder,w->wave_scale)||
               !string_builder_append(&builder,",\"foam\":")||!string_builder_append_float(&builder,w->foam)||
               !string_builder_append(&builder,w->physics_enabled?",\"physics_enabled\":true":",\"physics_enabled\":false")||
               !string_builder_append(&builder,",\"density\":")||!string_builder_append_float(&builder,w->density)||
               !string_builder_append(&builder,",\"buoyancy\":")||!string_builder_append_float(&builder,w->buoyancy)||
               !string_builder_append(&builder,",\"drag\":")||!string_builder_append_float(&builder,w->drag)||
               !string_builder_append(&builder,",\"swim_speed\":")||!string_builder_append_float(&builder,w->swim_speed)||
               !string_builder_append_char(&builder,'}'))goto out_of_memory;
        }
        if (entry->has_mesh_material) {
            const GclMeshMaterial *material = &entry->mesh_material;
            if (!string_builder_append(&builder,
                    ",\"mesh_material\":{\"base_color\":") ||
                !append_vector3(&builder, material->base_color) ||
                !string_builder_append(&builder, ",\"metallic\":") ||
                !string_builder_append_float(&builder, material->metallic) ||
                !string_builder_append(&builder, ",\"roughness\":") ||
                !string_builder_append_float(&builder, material->roughness) ||
                !string_builder_append(&builder, ",\"emission_color\":") ||
                !append_vector3(&builder, material->emission_color) ||
                !string_builder_append(&builder, ",\"emission_strength\":") ||
                !string_builder_append_float(
                    &builder, material->emission_strength))
                goto out_of_memory;
            if (material->texture_asset[0] &&
                (!string_builder_append(&builder, ",\"texture_asset\":") ||
                 !string_builder_append_json_string(
                     &builder, material->texture_asset)))
                goto out_of_memory;
            if ((material->normal_texture_asset[0] &&
                 (!string_builder_append(&builder,
                     ",\"normal_texture_asset\":") ||
                  !string_builder_append_json_string(
                     &builder, material->normal_texture_asset))) ||
                (material->metallic_texture_asset[0] &&
                 (!string_builder_append(&builder,
                     ",\"metallic_texture_asset\":") ||
                  !string_builder_append_json_string(
                     &builder, material->metallic_texture_asset))) ||
                (material->roughness_texture_asset[0] &&
                 (!string_builder_append(&builder,
                     ",\"roughness_texture_asset\":") ||
                  !string_builder_append_json_string(
                     &builder, material->roughness_texture_asset))) ||
                (material->emission_texture_asset[0] &&
                 (!string_builder_append(&builder,
                     ",\"emission_texture_asset\":") ||
                  !string_builder_append_json_string(
                     &builder, material->emission_texture_asset))) ||
                (material->ao_texture_asset[0] &&
                 (!string_builder_append(&builder,
                     ",\"ao_texture_asset\":") ||
                  !string_builder_append_json_string(
                     &builder, material->ao_texture_asset))))
                goto out_of_memory;
            if (!string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->fps_player) {
            static const char *camera_names[] = {
                "default_camera", "fps_camera", "action_camera_3d"
            };
            int wrote_field = 0;
            if (!string_builder_append(&builder, ",\"fps_player\":{"))
                goto out_of_memory;
            if (!entry->fps_player_enabled) {
                if (!string_builder_append(&builder, "\"enabled\":false"))
                    goto out_of_memory;
                wrote_field = 1;
            }
            if (entry->fps_player_camera != GCL_FPS_CAMERA_FIRST_PERSON) {
                if ((wrote_field &&
                     !string_builder_append_char(&builder, ',')) ||
                    !string_builder_append(&builder, "\"camera\":") ||
                    !string_builder_append_json_string(&builder,
                        camera_names[entry->fps_player_camera]))
                    goto out_of_memory;
                wrote_field = 1;
            }
            if ((wrote_field && !string_builder_append_char(&builder, ',')) ||
                !string_builder_append(&builder,"\"walk_speed\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.walk_speed) ||
                !string_builder_append(&builder,",\"sprint_speed\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.sprint_speed) ||
                !string_builder_append(&builder,",\"crouch_speed\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.crouch_speed) ||
                !string_builder_append(&builder,",\"jump_speed\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.jump_speed) ||
                !string_builder_append(&builder,",\"gravity\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.gravity) ||
                !string_builder_append(&builder,",\"height\":") ||
                !string_builder_append_float(&builder,entry->fps_player_settings.height))
                goto out_of_memory;
            if (!string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->has_audio_source) {
            const GclAudioSource *source = &entry->audio_source;
            if (!string_builder_append(&builder,
                    ",\"audio_source\":{\"asset\":") ||
                !string_builder_append_json_string(&builder,
                    source->asset) ||
                !string_builder_append(&builder, ",\"volume\":") ||
                !string_builder_append_float(&builder, source->volume) ||
                !string_builder_append(&builder, ",\"loop\":") ||
                !string_builder_append(&builder,
                    source->loop ? "true" : "false") ||
                !string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->has_ui_button) {
            static const char *anchor_names[] = {
                "top_left", "top_center", "top_right",
                "mid_left", "mid_center", "mid_right",
                "bot_left", "bot_center", "bot_right"
            };
            const GclUiButton *b = &entry->ui_button;
            char color_buf[32];
            snprintf(color_buf, sizeof(color_buf), "%u", b->normal_color);
            if (!string_builder_append(&builder, ",\"ui_button\":{\"x\":") ||
                !string_builder_append_float(&builder, b->x) ||
                !string_builder_append(&builder, ",\"y\":") ||
                !string_builder_append_float(&builder, b->y) ||
                !string_builder_append(&builder, ",\"width\":") ||
                !string_builder_append_float(&builder, b->width) ||
                !string_builder_append(&builder, ",\"height\":") ||
                !string_builder_append_float(&builder, b->height) ||
                !string_builder_append(&builder, ",\"anchor\":") ||
                !string_builder_append_json_string(&builder,
                    anchor_names[b->anchor]) ||
                !string_builder_append(&builder, ",\"normal_color\":") ||
                !string_builder_append_int(&builder, (int)b->normal_color) ||
                !string_builder_append(&builder, ",\"hover_color\":") ||
                !string_builder_append_int(&builder, (int)b->hover_color) ||
                !string_builder_append(&builder, ",\"pressed_color\":") ||
                !string_builder_append_int(&builder, (int)b->pressed_color) ||
                !string_builder_append(&builder, ",\"text_color\":") ||
                !string_builder_append_int(&builder, (int)b->text_color) ||
                !string_builder_append(&builder, ",\"font_size\":") ||
                !string_builder_append_int(&builder, b->font_size) ||
                !string_builder_append(&builder, ",\"text\":") ||
                !string_builder_append_json_string(&builder, b->text))
                goto out_of_memory;
            if (b->on_press_action != GCL_UI_BUTTON_ACTION_NONE) {
                static const char *action_names[] = {
                    "none", "call_gcsf", "change_scene"
                };
                if (!string_builder_append(&builder, ",\"on_press_action\":") ||
                    !string_builder_append_json_string(&builder,
                        action_names[b->on_press_action]))
                    goto out_of_memory;
                if (b->on_press_target[0]) {
                    if (!string_builder_append(&builder, ",\"on_press_target\":") ||
                        !string_builder_append_json_string(&builder,
                            b->on_press_target))
                        goto out_of_memory;
                }
            }
            if (!string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (entry->has_ui_image) {
            static const char *anchor_names[] = {
                "top_left", "top_center", "top_right",
                "mid_left", "mid_center", "mid_right",
                "bot_left", "bot_center", "bot_right"
            };
            const GclUiImage *img = &entry->ui_image;
            if (!string_builder_append(&builder, ",\"ui_image\":{\"x\":") ||
                !string_builder_append_float(&builder, img->x) ||
                !string_builder_append(&builder, ",\"y\":") ||
                !string_builder_append_float(&builder, img->y) ||
                !string_builder_append(&builder, ",\"width\":") ||
                !string_builder_append_float(&builder, img->width) ||
                !string_builder_append(&builder, ",\"height\":") ||
                !string_builder_append_float(&builder, img->height) ||
                !string_builder_append(&builder, ",\"anchor\":") ||
                !string_builder_append_json_string(&builder,
                    anchor_names[img->anchor]) ||
                !string_builder_append(&builder, ",\"tint\":") ||
                !string_builder_append_int(&builder, (int)img->tint) ||
                !string_builder_append(&builder, ",\"scale\":") ||
                !string_builder_append_float(&builder, img->scale) ||
                !string_builder_append(&builder, ",\"asset\":") ||
                !string_builder_append_json_string(&builder, img->asset) ||
                !string_builder_append_char(&builder, '}'))
                goto out_of_memory;
        }
        if (!string_builder_append(&builder, "}}")) goto out_of_memory;
    }
    if (!string_builder_append(&builder, "]}")) goto out_of_memory;
    return builder.data;

out_of_memory:
    free(builder.data);
    set_error(error, error_capacity, "out of memory while serializing ECS scene");
    return NULL;
}

static char *serialize_game_settings(const GclGameSettings *settings,
                                     char *error, size_t error_capacity) {
    static const char *themes[] = { "dark", "purple", "orange", "blue" };
    StringBuilder builder = { 0 };
    char *result = NULL;
    if (!game_settings_valid(settings)) {
        set_error(error, error_capacity, "invalid game settings");
        return NULL;
    }
    if (!string_builder_append(&builder, "{\"schema_version\":1,\"ui_font_size\":") ||
        !string_builder_append_int(&builder, settings->ui_font_size) ||
        !string_builder_append(&builder, ",\"lock_60_fps\":") ||
        !string_builder_append(&builder, settings->lock_60_fps ? "true" : "false") ||
        !string_builder_append(&builder, ",\"theme\":") ||
        !string_builder_append_json_string(&builder, themes[settings->theme]) ||
        !string_builder_append(&builder, ",\"window_width\":") ||
        !string_builder_append_int(&builder, settings->window_width) ||
        !string_builder_append(&builder, ",\"window_height\":") ||
        !string_builder_append_int(&builder, settings->window_height) ||
        !string_builder_append(&builder, ",\"render_width\":") ||
        !string_builder_append_int(&builder, settings->render_width) ||
        !string_builder_append(&builder, ",\"render_height\":") ||
        !string_builder_append_int(&builder, settings->render_height) ||
        !string_builder_append(&builder, ",\"loading_title\":") ||
        !string_builder_append_json_string(&builder, settings->loading_title) ||
        !string_builder_append(&builder, ",\"loading_background_asset\":") ||
        !string_builder_append_json_string(&builder, settings->loading_background_asset) ||
        !string_builder_append(&builder, ",\"loading_tip\":") ||
        !string_builder_append_json_string(&builder, settings->loading_tip) ||
        !string_builder_append_char(&builder, '}')) {
        free(builder.data);
        set_error(error, error_capacity, "out of memory while serializing game settings");
        return NULL;
    }
    result = builder.data;
    (void)error;
    (void)error_capacity;
    return result;
}

static char *serialize_scene_settings(const GclSceneSettings *settings,
                                      char *error, size_t error_capacity) {
    static const char *tone_mappings[] = { "reinhard", "aces" };
    StringBuilder builder = { 0 };
    size_t i;
    if (!scene_settings_valid(settings)) {
        set_error(error, error_capacity, "invalid scene lighting settings");
        return NULL;
    }
    if (!string_builder_append(&builder, "{\"schema_version\":1,\"exposure\":") ||
        !string_builder_append_float(&builder, settings->exposure) ||
        !string_builder_append(&builder, ",\"ambient_intensity\":") ||
        !string_builder_append_float(&builder, settings->ambient_intensity) ||
        !string_builder_append(&builder, ",\"directional_direction\":[")) {
        goto out_of_memory;
    }
    for (i = 0; i < 3; ++i) {
        if ((i && !string_builder_append_char(&builder, ',')) ||
            !string_builder_append_float(
                &builder, settings->directional_direction[i]))
            goto out_of_memory;
    }
    if (!string_builder_append(&builder, "],\"directional_color\":[")) {
        goto out_of_memory;
    }
    for (i = 0; i < 3; ++i) {
        if ((i && !string_builder_append_char(&builder, ',')) ||
            !string_builder_append_float(
                &builder, settings->directional_color[i]))
            goto out_of_memory;
    }
    if (!string_builder_append(&builder,
            "],\"directional_intensity\":") ||
        !string_builder_append_float(&builder,
                                     settings->directional_intensity) ||
        !string_builder_append(&builder, ",\"shadows_enabled\":") ||
        !string_builder_append(&builder,
            settings->shadows_enabled ? "true" : "false") ||
        !string_builder_append(&builder, ",\"tone_mapping\":\"") ||
        !string_builder_append(&builder,
            tone_mappings[settings->tone_mapping]) ||
        !string_builder_append(&builder, "\",\"point_lights\":[")) {
        goto out_of_memory;
    }
    for (i = 0; i < settings->point_light_count; ++i) {
        const GclScenePointLight *light = &settings->point_lights[i];
        size_t axis;
        if ((i && !string_builder_append_char(&builder, ',')) ||
            !string_builder_append(&builder, "{\"position\":[")) {
            goto out_of_memory;
        }
        for (axis = 0; axis < 3; ++axis) {
            if ((axis && !string_builder_append_char(&builder, ',')) ||
                !string_builder_append_float(&builder, light->position[axis]))
                goto out_of_memory;
        }
        if (!string_builder_append(&builder, "],\"color\":[")) {
            goto out_of_memory;
        }
        for (axis = 0; axis < 3; ++axis) {
            if ((axis && !string_builder_append_char(&builder, ',')) ||
                !string_builder_append_float(&builder, light->color[axis]))
                goto out_of_memory;
        }
        if (!string_builder_append(&builder, "],\"intensity\":") ||
            !string_builder_append_float(&builder, light->intensity) ||
            !string_builder_append(&builder, ",\"range\":") ||
            !string_builder_append_float(&builder, light->range) ||
            !string_builder_append_char(&builder, '}')) {
            goto out_of_memory;
        }
    }
    if (!string_builder_append_char(&builder, ']')) goto out_of_memory;
    if (settings->skybox_asset[0] &&
        (!string_builder_append(&builder, ",\"skybox_asset\":") ||
         !string_builder_append_json_string(&builder,
             settings->skybox_asset)))
        goto out_of_memory;
    if (!string_builder_append(&builder, ",\"skybox_clouds_enabled\":") ||
        !string_builder_append(&builder,
            settings->skybox_clouds_enabled ? "true" : "false") ||
        !string_builder_append(&builder, ",\"skybox_stars_enabled\":") ||
        !string_builder_append(&builder,
            settings->skybox_stars_enabled ? "true" : "false"))
        goto out_of_memory;
    if (!string_builder_append(&builder, ",\"skybox_day_cycle\":") ||
        !string_builder_append_int(&builder, settings->skybox_day_cycle) ||
        !string_builder_append(&builder,
            ",\"skybox_day_length_seconds\":") ||
        !string_builder_append_float(
            &builder, settings->skybox_day_length_seconds) ||
        !string_builder_append(&builder, ",\"skybox_cloud_speed\":") ||
        !string_builder_append_float(&builder, settings->skybox_cloud_speed))
        goto out_of_memory;
    if (!string_builder_append_char(&builder, '}')) goto out_of_memory;
    return builder.data;

out_of_memory:
    free(builder.data);
    set_error(error, error_capacity,
              "out of memory while serializing scene lighting settings");
    return NULL;
}

static int append_preserved_project_fields(StringBuilder *builder,
                                           const char *project_json,
                                           char *error,
                                           size_t error_capacity,
                                           int *member_count) {
    JsonParser parser;
    JsonKeySet root_keys = { 0 };
    int ok = 0;
    memset(&parser, 0, sizeof(parser));
    parser.text = project_json;
    parser.length = strlen(project_json);
    parser.error = error;
    parser.error_capacity = error_capacity;
    if (!json_expect(&parser, '{')) goto cleanup;
    json_skip_whitespace(&parser);
    while (parser.position < parser.length &&
           parser.text[parser.position] != '}') {
        char *key = NULL;
        size_t member_start = parser.position;
        size_t value_end;
        int reserved;
        if (!json_read_string(&parser, &key) ||
            !json_key_set_add(&parser, &root_keys, key) ||
            !json_expect(&parser, ':')) {
            free(key);
            goto cleanup;
        }
        json_skip_whitespace(&parser);
        if (!json_skip_value(&parser, 0)) {
            free(key);
            goto cleanup;
        }
        value_end = parser.position;
        reserved = strcmp(key, "ecs") == 0 ||
            strcmp(key, "engine_settings") == 0 ||
            strcmp(key, "game_settings") == 0 ||
            strcmp(key, "scene_settings") == 0;
        free(key);
        if (!reserved) {
            if ((*member_count &&
                 !string_builder_append_char(builder, ',')) ||
                !string_builder_append_n(builder,
                    project_json + member_start, value_end - member_start))
                goto cleanup;
            (*member_count)++;
        }
        json_skip_whitespace(&parser);
        if (parser.position < parser.length &&
            parser.text[parser.position] == '}')
            break;
        if (!json_expect(&parser, ',')) goto cleanup;
    }
    if (!json_expect(&parser, '}')) goto cleanup;
    json_skip_whitespace(&parser);
    if (parser.position != parser.length) {
        json_fail(&parser, "unexpected content after project object");
        goto cleanup;
    }
    ok = 1;

cleanup:
    json_key_set_destroy(&root_keys);
    return ok && !parser.failed;
}

static char *scene_to_json(const GclScene *scene,
                           const char *existing_project_json,
                           int include_game_settings,
                           char *error, size_t error_capacity) {
    StringBuilder output = { 0 };
    char *ecs_json;
    char *game_json = NULL;
    char *scene_json;
    int member_count = 0;
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !existing_project_json) {
        set_error(error, error_capacity, "scene and existing project JSON are required");
        return NULL;
    }
    ecs_json = serialize_ecs(scene, error, error_capacity);
    if (!ecs_json) return NULL;
    scene_json = serialize_scene_settings(&scene->scene_settings,
                                          error, error_capacity);
    if (!scene_json) {
        free(ecs_json);
        return NULL;
    }
    if (include_game_settings) {
        game_json = serialize_game_settings(&scene->game_settings,
                                            error, error_capacity);
        if (!game_json) {
            free(ecs_json);
            free(scene_json);
            return NULL;
        }
    }
    if (!string_builder_append_char(&output, '{') ||
        !append_preserved_project_fields(&output, existing_project_json,
            error, error_capacity, &member_count))
        goto failed;
    if ((member_count++ && !string_builder_append_char(&output, ',')) ||
        !string_builder_append(&output, "\"ecs\":") ||
        !string_builder_append(&output, ecs_json) ||
        !string_builder_append_char(&output, ',') ||
        !string_builder_append(&output, "\"scene_settings\":") ||
        !string_builder_append(&output, scene_json))
        goto failed;
    if (include_game_settings &&
        (!string_builder_append_char(&output, ',') ||
         !string_builder_append(&output, "\"game_settings\":") ||
         !string_builder_append(&output, game_json)))
        goto failed;
    if (!string_builder_append_char(&output, '}')) goto failed;
    free(ecs_json);
    free(scene_json);
    free(game_json);
    return output.data;

failed:
    free(output.data);
    free(ecs_json);
    free(scene_json);
    free(game_json);
    if (!error || !error_capacity || !error[0])
        set_error(error, error_capacity,
                  "out of memory while serializing scene document");
    return NULL;
}

char *gcl_scene_project_to_json(const GclScene *scene,
                                const char *existing_project_json,
                                char *error, size_t error_capacity) {
    return scene_to_json(scene, existing_project_json, 1,
                         error, error_capacity);
}

static char *read_project_file(const char *path, char *error,
                               size_t error_capacity) {
    FILE *file;
    long file_size;
    size_t read_size;
    char *content;
    file = fopen(path, "rb");
    if (!file) {
        set_error(error, error_capacity, "cannot open project file '%s': %s",
                  path, strerror(errno));
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0 ||
        (file_size = ftell(file)) < 0 ||
        (unsigned long long)file_size > GCL_SCENE_MAX_PROJECT_BYTES ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        set_error(error, error_capacity, "project file size is invalid or too large");
        return NULL;
    }
    content = (char *)malloc((size_t)file_size + 1);
    if (!content) {
        fclose(file);
        set_error(error, error_capacity, "out of memory while reading project file");
        return NULL;
    }
    read_size = fread(content, 1, (size_t)file_size, file);
    {
        int read_failed = read_size != (size_t)file_size || ferror(file);
        if (fclose(file) != 0) read_failed = 1;
        if (read_failed) {
            free(content);
            set_error(error, error_capacity, "failed to read project file '%s'", path);
            return NULL;
        }
    }
    if (read_size > GCL_SCENE_MAX_PROJECT_BYTES) {
        free(content);
        set_error(error, error_capacity, "project file is too large");
        return NULL;
    }
    if (memchr(content, '\0', read_size)) {
        free(content);
        set_error(error, error_capacity, "project file contains a NUL byte");
        return NULL;
    }
    content[read_size] = '\0';
    return content;
}

GclScene *gcl_scene_load_project_file(const char *path,
                                      char *error, size_t error_capacity) {
    char *content;
    GclScene *scene;
    if (error && error_capacity) error[0] = '\0';
    if (!path || !path[0]) {
        set_error(error, error_capacity, "project file path is required");
        return NULL;
    }
    content = read_project_file(path, error, error_capacity);
    if (!content) return NULL;
    scene = gcl_scene_load_project_json(content, error, error_capacity);
    free(content);
    return scene;
}

static FILE *open_temporary_file(const char *path, char *temporary_path,
                                 size_t temporary_capacity,
                                 char *error, size_t error_capacity) {
    unsigned int attempt;
#ifdef _WIN32
    unsigned long process_id = GetCurrentProcessId();
#else
    long process_id = (long)getpid();
#endif
    for (attempt = 0; attempt < 100; ++attempt) {
        int count = snprintf(temporary_path, temporary_capacity,
                             "%s.tmp.%lu.%u", path,
                             (unsigned long)process_id, attempt);
        if (count < 0 || (size_t)count >= temporary_capacity) {
            set_error(error, error_capacity, "temporary project path is too long");
            return NULL;
        }
#ifdef _WIN32
        {
            HANDLE handle = CreateFileA(temporary_path, GENERIC_WRITE, 0, NULL,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            int descriptor;
            FILE *file;
            if (handle == INVALID_HANDLE_VALUE) {
                if (GetLastError() == ERROR_FILE_EXISTS ||
                    GetLastError() == ERROR_ALREADY_EXISTS)
                    continue;
                set_error(error, error_capacity,
                          "cannot create temporary project file (Windows error %lu)",
                          (unsigned long)GetLastError());
                return NULL;
            }
            descriptor = _open_osfhandle((intptr_t)handle,
                                         _O_WRONLY | _O_BINARY);
            if (descriptor < 0) {
                CloseHandle(handle);
                DeleteFileA(temporary_path);
                set_error(error, error_capacity, "cannot open temporary project stream");
                return NULL;
            }
            file = _fdopen(descriptor, "wb");
            if (!file) {
                _close(descriptor);
                DeleteFileA(temporary_path);
                set_error(error, error_capacity, "cannot open temporary project stream");
                return NULL;
            }
            return file;
        }
#else
        {
            int descriptor = open(temporary_path,
                                  O_WRONLY | O_CREAT | O_EXCL
#ifdef O_CLOEXEC
                                      | O_CLOEXEC
#endif
                                  , 0600);
            FILE *file;
            if (descriptor < 0) {
                if (errno == EEXIST) continue;
                set_error(error, error_capacity,
                          "cannot create temporary project file '%s': %s",
                          temporary_path, strerror(errno));
                return NULL;
            }
            file = fdopen(descriptor, "wb");
            if (!file) {
                close(descriptor);
                remove(temporary_path);
                set_error(error, error_capacity, "cannot open temporary project stream");
                return NULL;
            }
            return file;
        }
#endif
    }
    set_error(error, error_capacity, "could not allocate a unique temporary project file");
    return NULL;
}

static int flush_project_file(FILE *file) {
    if (fflush(file) != 0) return 0;
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

static int replace_project_file(const char *temporary_path, const char *path) {
#ifdef _WIN32
    return MoveFileExA(temporary_path, path,
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(temporary_path, path) == 0;
#endif
}

int gcl_scene_save_project_file(const GclScene *scene, const char *path,
                                char *error, size_t error_capacity) {
    char *existing;
    char *updated;
    char *temporary_path;
    size_t temporary_capacity;
    size_t updated_length;
    size_t path_length;
    FILE *file;
    int write_ok;
    int include_game_settings;
#ifndef _WIN32
    struct stat original_stat;
#endif
    if (error && error_capacity) error[0] = '\0';
    if (!scene || !path || !path[0]) {
        set_error(error, error_capacity, "scene and project file path are required");
        return 0;
    }
    path_length = strlen(path);
    include_game_settings = path_length < 9 ||
        strcmp(path + path_length - 9, ".gclscene") != 0;
#ifndef _WIN32
    if (lstat(path, &original_stat) != 0) {
        set_error(error, error_capacity, "cannot inspect project file '%s': %s",
                  path, strerror(errno));
        return 0;
    }
    if (!S_ISREG(original_stat.st_mode)) {
        set_error(error, error_capacity,
                  "project file '%s' is not a regular file", path);
        return 0;
    }
#endif
    existing = read_project_file(path, error, error_capacity);
    if (!existing) return 0;
    updated = scene_to_json(scene, existing, include_game_settings,
                            error, error_capacity);
    free(existing);
    if (!updated) return 0;
    temporary_capacity = strlen(path) + 64;
    temporary_path = (char *)malloc(temporary_capacity);
    if (!temporary_path) {
        free(updated);
        set_error(error, error_capacity, "out of memory while saving project file");
        return 0;
    }
    file = open_temporary_file(path, temporary_path, temporary_capacity,
                              error, error_capacity);
    if (!file) {
        free(temporary_path);
        free(updated);
        return 0;
    }
#ifndef _WIN32
    if (fchmod(fileno(file), original_stat.st_mode & 0777) != 0) {
        fclose(file);
        remove(temporary_path);
        free(temporary_path);
        free(updated);
        set_error(error, error_capacity, "cannot preserve project file permissions");
        return 0;
    }
#endif
    updated_length = strlen(updated);
    if (updated_length > GCL_SCENE_MAX_PROJECT_BYTES) {
        fclose(file);
        remove(temporary_path);
        free(temporary_path);
        free(updated);
        set_error(error, error_capacity, "updated project file is too large");
        return 0;
    }
    write_ok = fwrite(updated, 1, updated_length, file) == updated_length &&
               flush_project_file(file);
    if (fclose(file) != 0) write_ok = 0;
    free(updated);
    if (!write_ok) {
        remove(temporary_path);
        set_error(error, error_capacity, "failed to write temporary project file");
        free(temporary_path);
        return 0;
    }
    if (!replace_project_file(temporary_path, path)) {
#ifdef _WIN32
        unsigned long windows_error = (unsigned long)GetLastError();
        remove(temporary_path);
        set_error(error, error_capacity,
                  "cannot replace project file '%s' (Windows error %lu)",
                  path, windows_error);
#else
        int saved_errno = errno;
        remove(temporary_path);
        set_error(error, error_capacity, "cannot replace project file '%s': %s",
                  path, strerror(saved_errno));
#endif
        free(temporary_path);
        return 0;
    }
    free(temporary_path);
    return 1;
}
