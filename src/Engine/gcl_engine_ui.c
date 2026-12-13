#include "gcl_engine_ui.h"

#define RAYGUI_IMPLEMENTATION
#include "raygui.h"
#include "style_dark.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UI_TOOLBAR_HEIGHT 56.0f
#define UI_SCENE_TABS_HEIGHT 44.0f
#define UI_STATUS_HEIGHT 32.0f
#define UI_SCENE_MODE_3D 0
#define UI_SCENE_MODE_2D 1

extern const unsigned char gcl_embed_freemono_ttf[];
extern const unsigned int gcl_embed_freemono_ttf_size;

typedef struct {
    Rectangle tree;
    Rectangle assets;
    Rectangle inspector;
    Rectangle viewport;
} EditorLayout;

static Color COLOR_PANEL = { 39, 43, 51, 255 };
static Color COLOR_PANEL_HEADER = { 48, 53, 63, 255 };
static Color COLOR_BORDER = { 63, 69, 81, 255 };
static Color COLOR_SELECTED = { 62, 91, 131, 255 };
static Color COLOR_TEXT = { 245, 245, 245, 255 };
static Color COLOR_MUTED = { 235, 235, 240, 255 };
static Color COLOR_ACCENT = { 105, 165, 225, 255 };
static Font UI_FONT;
static float UI_FONT_SCALE = 1.0f;
static char UI_HOVER_TOOLTIP[1024];

typedef struct {
    char path[4096];
    Texture2D texture;
    long mod_time;
} UiTexCacheEntry;

static UiTexCacheEntry *UI_TEX_CACHE = NULL;
static size_t UI_TEX_CACHE_COUNT = 0;
static size_t UI_TEX_CACHE_CAP = 0;

/* Cached Project Explorer listing; refreshed on directory mtime change
   or periodically (subdir contents do not bump the top-level mtime). */
static FilePathList PROJECT_FILES_CACHE = { 0 };
static char PROJECT_FILES_DIR[4096] = "";
static long PROJECT_FILES_MTIME = 0;
static unsigned PROJECT_FILES_AGE = 0;

static Texture2D *ui_texture_cache_get(const char *path) {
    size_t i;
    UiTexCacheEntry *grown;
    long mod_time = GetFileModTime(path);
    for (i = 0; i < UI_TEX_CACHE_COUNT; ++i) {
        if (strcmp(UI_TEX_CACHE[i].path, path) == 0) {
            Texture2D reloaded;
            if (UI_TEX_CACHE[i].mod_time == mod_time)
                return &UI_TEX_CACHE[i].texture;
            reloaded = LoadTexture(path);
            if (reloaded.id > 0) {
                UnloadTexture(UI_TEX_CACHE[i].texture);
                UI_TEX_CACHE[i].texture = reloaded;
                UI_TEX_CACHE[i].mod_time = mod_time;
                SetTextureFilter(reloaded, TEXTURE_FILTER_BILINEAR);
                return &UI_TEX_CACHE[i].texture;
            }
            /* Reload failed: evict this entry (last entry fills the slot). */
            {
                static const Texture2D empty_texture = { 0 };
                UnloadTexture(UI_TEX_CACHE[i].texture);
                UI_TEX_CACHE_COUNT--;
                if (i != UI_TEX_CACHE_COUNT)
                    UI_TEX_CACHE[i] = UI_TEX_CACHE[UI_TEX_CACHE_COUNT];
                return (Texture2D *)&empty_texture;
            }
        }
    }
    if (UI_TEX_CACHE_COUNT >= UI_TEX_CACHE_CAP) {
        size_t next = UI_TEX_CACHE_CAP ? UI_TEX_CACHE_CAP * 2 : 8;
        if (next < UI_TEX_CACHE_CAP || next > SIZE_MAX / sizeof(*grown))
            return NULL;
        grown = (UiTexCacheEntry *)realloc(UI_TEX_CACHE, next * sizeof(*grown));
        if (!grown) return NULL;
        UI_TEX_CACHE = grown;
        UI_TEX_CACHE_CAP = next;
    }
    i = UI_TEX_CACHE_COUNT++;
    memset(&UI_TEX_CACHE[i], 0, sizeof(UI_TEX_CACHE[i]));
    snprintf(UI_TEX_CACHE[i].path, sizeof(UI_TEX_CACHE[i].path), "%s", path);
    UI_TEX_CACHE[i].texture = LoadTexture(path);
    UI_TEX_CACHE[i].mod_time = mod_time;
    if (UI_TEX_CACHE[i].texture.id > 0) {
        SetTextureFilter(UI_TEX_CACHE[i].texture, TEXTURE_FILTER_BILINEAR);
    } else {
        /* Do not cache failures: the asset may be imported later. The
           returned slot is only valid until the next cache access. */
        UI_TEX_CACHE_COUNT--;
    }
    return &UI_TEX_CACHE[i].texture;
}

static void ui_texture_cache_clear(void) {
    size_t i;
    for (i = 0; i < UI_TEX_CACHE_COUNT; ++i) {
        if (UI_TEX_CACHE[i].texture.id > 0)
            UnloadTexture(UI_TEX_CACHE[i].texture);
    }
    free(UI_TEX_CACHE);
    UI_TEX_CACHE = NULL;
    UI_TEX_CACHE_COUNT = 0;
    UI_TEX_CACHE_CAP = 0;
}

static size_t ui_wrapped_line_count(const char *text, float max_width,
                                   int size);
static void draw_wrapped_text(const char *text, int x, int y,
                              float max_width, int size, Color color);

static float mesh_material_section_height(void) {
    float font_size = 18.0f * UI_FONT_SCALE;
    return 610.0f + (14.0f * UI_FONT_SCALE + 8.0f) +
        2.0f * (font_size + 8.0f) +
        6.0f * (2.0f * font_size + 28.0f) + 12.0f;
}

static float static_model_section_height(void) {
    return 76.0f + 14.0f * UI_FONT_SCALE;
}

static float tree_row_height(void) {
    return fmaxf(36.0f, 18.0f * UI_FONT_SCALE + 12.0f);
}

static int entity_index_for_handle(const GclScene *scene, GclEntity handle,
                                  size_t *out_index) {
    size_t i;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        GclEntity candidate;
        if (gcl_scene_entity_at(scene, i, NULL, &candidate, NULL, NULL) &&
            candidate.index == handle.index &&
            candidate.generation == handle.generation) {
            if (out_index) *out_index = i;
            return 1;
        }
    }
    return 0;
}

static int ui_selection_contains(const GclEngineUi *ui, GclEntity handle) {
    size_t i;
    for (i = 0; i < ui->selected_entity_count; ++i) {
        if (ui->selected_entities[i].index == handle.index &&
            ui->selected_entities[i].generation == handle.generation)
            return 1;
    }
    return 0;
}

static int ui_selection_reserve(GclEngineUi *ui, size_t needed) {
    size_t capacity = ui->selected_entity_capacity;
    GclEntity *grown;
    if (needed <= capacity) return 1;
    capacity = capacity ? capacity : 8;
    while (capacity < needed) {
        if (capacity > SIZE_MAX/2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    if (capacity > SIZE_MAX/sizeof(*grown)) return 0;
    grown = (GclEntity *)realloc(ui->selected_entities,
                                 capacity*sizeof(*grown));
    if (!grown) return 0;
    ui->selected_entities = grown;
    ui->selected_entity_capacity = capacity;
    return 1;
}

static int ui_selection_add(GclEngineUi *ui, GclEntity handle) {
    if (ui_selection_contains(ui, handle)) return 1;
    if (ui->selected_entity_count == SIZE_MAX) return 0;
    if (!ui_selection_reserve(ui, ui->selected_entity_count + 1)) return 0;
    ui->selected_entities[ui->selected_entity_count++] = handle;
    return 1;
}

static int ui_selection_remove(GclEngineUi *ui, GclEntity handle) {
    size_t i;
    for (i = 0; i < ui->selected_entity_count; ++i) {
        if (ui->selected_entities[i].index == handle.index &&
            ui->selected_entities[i].generation == handle.generation) {
            memmove(&ui->selected_entities[i],
                    &ui->selected_entities[i + 1],
                    (ui->selected_entity_count - i - 1)*
                        sizeof(*ui->selected_entities));
            ui->selected_entity_count--;
            return 1;
        }
    }
    return 0;
}

static int ui_selection_replace(GclEngineUi *ui, GclEntity previous,
                               GclEntity replacement) {
    size_t i;
    for (i = 0; i < ui->selected_entity_count; ++i) {
        if (ui->selected_entities[i].index == previous.index &&
            ui->selected_entities[i].generation == previous.generation) {
            ui->selected_entities[i] = replacement;
            return 1;
        }
    }
    return 0;
}

static int ui_selection_set_single(GclEngineUi *ui, const GclScene *scene,
                                   size_t index) {
    GclEntity handle;
    if (!gcl_scene_entity_at(scene, index, NULL, &handle, NULL, NULL) ||
        !ui_selection_reserve(ui, 1))
        return 0;
    ui->selected_entities[0] = handle;
    ui->selected_entity_count = 1;
    ui->selected_entity = index;
    ui->selection_anchor = index;
    return 1;
}

static void ui_selection_sync_primary(GclEngineUi *ui,
                                      const GclScene *scene) {
    size_t index;
    if (ui->selected_entity_count == 0) {
        ui->selected_entity = SIZE_MAX;
        return;
    }
    if (ui->selected_entity < gcl_scene_entity_count(scene)) {
        GclEntity current;
        if (gcl_scene_entity_at(scene, ui->selected_entity, NULL, &current,
                                NULL, NULL) &&
            ui_selection_contains(ui, current))
            return;
    }
    if (entity_index_for_handle(scene, ui->selected_entities[0], &index))
        ui->selected_entity = index;
    else
        ui->selected_entity = SIZE_MAX;
}

static int entity_is_2d_node(const GclScene *scene, size_t index,
                             GclEntity *out_entity) {
    GclEntity entity;
    int has_btn = 0, has_img = 0;
    if (!gcl_scene_entity_at(scene, index, NULL, &entity, NULL, NULL))
        return 0;
    gcl_scene_ui_button_get(scene, entity, NULL, &has_btn, NULL, 0);
    gcl_scene_ui_image_get(scene, entity, NULL, &has_img, NULL, 0);
    if (!has_btn && !has_img) return 0;
    if (out_entity) *out_entity = entity;
    return 1;
}

static int ui_2d_index_to_row(const GclScene *scene, size_t index,
                              size_t *out_row) {
    size_t i;
    size_t row = 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        if (!entity_is_2d_node(scene, i, NULL)) continue;
        if (i == index) {
            if (out_row) *out_row = row;
            return 1;
        }
        row++;
    }
    return 0;
}

static int ui_2d_row_to_index(const GclScene *scene, size_t row,
                              size_t *out_index) {
    size_t i;
    size_t current = 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        if (!entity_is_2d_node(scene, i, NULL)) continue;
        if (current == row) {
            if (out_index) *out_index = i;
            return 1;
        }
        current++;
    }
    return 0;
}

static int ui_selection_set_2d_range(GclEngineUi *ui, const GclScene *scene,
                                     size_t first, size_t last,
                                     int additive) {
    size_t i;
    size_t low = first < last ? first : last;
    size_t high = first < last ? last : first;
    size_t count = gcl_scene_entity_count(scene);
    size_t range_count;
    size_t needed;
    if (first >= count || last >= count) return 0;
    range_count = high - low + 1;
    if (additive && range_count > SIZE_MAX - ui->selected_entity_count)
        return 0;
    needed = (additive ? ui->selected_entity_count : 0) + range_count;
    if (!ui_selection_reserve(ui, needed)) return 0;
    if (!additive) ui->selected_entity_count = 0;
    for (i = low; i <= high; ++i) {
        GclEntity handle;
        if (entity_is_2d_node(scene, i, &handle) &&
            !ui_selection_add(ui, handle))
            return 0;
    }
    ui->selected_entity = last;
    if (ui->selection_anchor == SIZE_MAX)
        ui->selection_anchor = first;
    return 1;
}

static int ui_selection_set_all_2d(GclEngineUi *ui, const GclScene *scene) {
    size_t count = gcl_scene_entity_count(scene);
    size_t i;
    size_t first = SIZE_MAX;
    if (!ui_selection_reserve(ui, count)) return 0;
    ui->selected_entity_count = 0;
    for (i = 0; i < count; ++i) {
        GclEntity handle;
        if (!entity_is_2d_node(scene, i, &handle)) continue;
        if (first == SIZE_MAX) first = i;
        ui->selected_entities[ui->selected_entity_count++] = handle;
    }
    if (ui->selected_entity >= count ||
        !entity_is_2d_node(scene, ui->selected_entity, NULL))
        ui->selected_entity = first;
    ui->selection_anchor = ui->selected_entity;
    return 1;
}

static int entity_is_3d_node(const GclScene *scene, size_t index,
                             GclEntity *out_entity) {
    GclEntity entity;
    int has_btn = 0, has_img = 0;
    if (!gcl_scene_entity_at(scene, index, NULL, &entity, NULL, NULL))
        return 0;
    gcl_scene_ui_button_get(scene, entity, NULL, &has_btn, NULL, 0);
    gcl_scene_ui_image_get(scene, entity, NULL, &has_img, NULL, 0);
    if (has_btn || has_img) return 0;
    if (out_entity) *out_entity = entity;
    return 1;
}

static int ui_3d_index_to_row(const GclScene *scene, size_t index,
                              size_t *out_row) {
    size_t i;
    size_t row = 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        if (!entity_is_3d_node(scene, i, NULL)) continue;
        if (i == index) {
            if (out_row) *out_row = row;
            return 1;
        }
        row++;
    }
    return 0;
}

static int ui_3d_row_to_index(const GclScene *scene, size_t row,
                              size_t *out_index) {
    size_t i;
    size_t current = 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        if (!entity_is_3d_node(scene, i, NULL)) continue;
        if (current == row) {
            if (out_index) *out_index = i;
            return 1;
        }
        current++;
    }
    return 0;
}

static int ui_selection_set_3d_range(GclEngineUi *ui, const GclScene *scene,
                                     size_t first, size_t last,
                                     int additive) {
    size_t i;
    size_t low = first < last ? first : last;
    size_t high = first < last ? last : first;
    size_t count = gcl_scene_entity_count(scene);
    size_t range_count;
    size_t needed;
    if (first >= count || last >= count) return 0;
    range_count = high - low + 1;
    if (additive && range_count > SIZE_MAX - ui->selected_entity_count)
        return 0;
    needed = (additive ? ui->selected_entity_count : 0) + range_count;
    if (!ui_selection_reserve(ui, needed)) return 0;
    if (!additive) ui->selected_entity_count = 0;
    for (i = low; i <= high; ++i) {
        GclEntity handle;
        if (entity_is_3d_node(scene, i, &handle) &&
            !ui_selection_add(ui, handle))
            return 0;
    }
    ui->selected_entity = last;
    if (ui->selection_anchor == SIZE_MAX)
        ui->selection_anchor = first;
    return 1;
}

static int ui_selection_set_all_3d(GclEngineUi *ui, const GclScene *scene) {
    size_t count = gcl_scene_entity_count(scene);
    size_t i;
    size_t first = SIZE_MAX;
    if (!ui_selection_reserve(ui, count)) return 0;
    ui->selected_entity_count = 0;
    for (i = 0; i < count; ++i) {
        GclEntity handle;
        if (!entity_is_3d_node(scene, i, &handle)) continue;
        if (first == SIZE_MAX) first = i;
        ui->selected_entities[ui->selected_entity_count++] = handle;
    }
    if (ui->selected_entity >= count ||
        !entity_is_3d_node(scene, ui->selected_entity, NULL))
        ui->selected_entity = first;
    ui->selection_anchor = ui->selected_entity;
    return 1;
}

static float settings_text_height(void) {
    return 14.0f * UI_FONT_SCALE;
}

static float settings_heading_advance(void) {
    return settings_text_height() + 14.0f;
}

static float settings_control_height(void) {
    return fmaxf(40.0f, 18.0f*UI_FONT_SCALE + 12.0f);
}

static float audio_source_section_height(void) {
    return 82.0f + settings_control_height() + 8.0f;
}

static float water_section_height(void) { return 650.0f; }
static float fps_player_section_height(void) { return 400.0f; }

static float terrain_source_section_height(void) {
    return 248.0f;
}

static float settings_step_advance(void) {
    return settings_control_height() + 8.0f;
}

static float settings_checkbox_advance(void) {
    return settings_control_height() + 8.0f;
}

static float settings_light_row_height(void) {
    return fmaxf(30.0f, settings_text_height() + 8.0f);
}

static float settings_light_row_advance(void) {
    return settings_light_row_height() + 4.0f;
}

static float settings_line_advance(void) {
    return settings_text_height() + 8.0f;
}

static float settings_slider_advance(void) {
    return 64.0f;
}

static void draw_vertical_scrollbar(Rectangle bounds, float *scroll,
                                    float content_height, float max_scroll) {
    int old_thumb_size;
    int thumb_size;
    if (!scroll || bounds.height <= 0.0f || content_height <= 0.0f ||
        max_scroll <= 0.0f)
        return;
    thumb_size = (int)(bounds.height*bounds.height/content_height);
    if (thumb_size < 24) thumb_size = 24;
    if ((float)thumb_size > bounds.height) thumb_size = (int)bounds.height;
    old_thumb_size = GuiGetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE);
    GuiSetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE, thumb_size);
    *scroll = (float)GuiScrollBar(bounds, (int)*scroll, 0,
                                  (int)ceilf(max_scroll));
    GuiSetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE, old_thumb_size);
}

static void draw_horizontal_scrollbar(Rectangle bounds, float *scroll,
                                      float content_width, float max_scroll) {
    int old_thumb_size;
    int thumb_size;
    if (!scroll || bounds.width <= 0.0f || content_width <= 0.0f ||
        max_scroll <= 0.0f)
        return;
    thumb_size = (int)(bounds.width*bounds.width/content_width);
    if (thumb_size < 24) thumb_size = 24;
    if ((float)thumb_size > bounds.width) thumb_size = (int)bounds.width;
    old_thumb_size = GuiGetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE);
    GuiSetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE, thumb_size);
    *scroll = (float)GuiScrollBar(bounds, (int)*scroll, 0,
                                  (int)ceilf(max_scroll));
    GuiSetStyle(SCROLLBAR, SCROLL_SLIDER_SIZE, old_thumb_size);
}

static float settings_content_height(const GclEngineUi *ui) {
    float y = 8.0f;
    float font_size = (float)ui->game_settings.ui_font_size;
    if (ui->settings_tab == 0) {
        y += settings_heading_advance();
        y += settings_text_height() + 8.0f +
            fmaxf(42.0f, font_size + 14.0f) + 10.0f;
        y += settings_step_advance();
        y += settings_heading_advance() + settings_checkbox_advance();
        y += settings_heading_advance() +
            2.0f*settings_step_advance();
        y += settings_heading_advance() +
            2.0f*settings_step_advance();
    } else if (ui->settings_tab == 1) {
        size_t light_rows = ui->scene_settings.point_light_count + 1;
        y += settings_heading_advance();
        y += 2.0f*settings_slider_advance();
        y += settings_text_height() + 8.0f +
            fmaxf(36.0f, font_size + 8.0f) + 10.0f;
        y += settings_heading_advance();
        y += (float)light_rows*settings_light_row_advance();
        if (ui->selected_light_index == 0) {
            y += settings_heading_advance();
            y += 7.0f*settings_slider_advance();
            y += settings_checkbox_advance();
        } else {
            y += fmaxf(34.0f, font_size + 10.0f) + 8.0f;
            y += 7.0f*settings_slider_advance() + 68.0f;
        }
    } else {
        y += settings_heading_advance();
        y += settings_checkbox_advance();
        y += settings_text_height() + 8.0f +
            settings_control_height() + 14.0f;
        y += settings_heading_advance();
        y += 2.0f*settings_checkbox_advance();
        y += settings_line_advance() + settings_control_height() + 8.0f;
        if (ui->scene_settings.skybox_day_cycle == GCL_SKYBOX_CYCLE)
            y += settings_slider_advance();
        y += settings_slider_advance();
        y += settings_line_advance();
        y += fmaxf(36.0f, font_size + 10.0f) + 10.0f;
    }
    return y;
}

static void draw_text(const char *text, int x, int y, int size, Color color) {
    if (UI_FONT.texture.id > 0) {
        DrawTextEx(UI_FONT, text, (Vector2){ (float)x, (float)y },
                   (float)size * UI_FONT_SCALE, 1.0f, color);
    } else {
        DrawText(text, x, y, (int)((float)size * UI_FONT_SCALE), color);
    }
}

static void draw_text_fit(const char *text, int x, int y, float max_width,
                          int size, Color color) {
    char fitted[512];
    char candidate[516];
    float font_size = (float)size * UI_FONT_SCALE;
    if (!text || max_width <= 0.0f) return;
    snprintf(fitted, sizeof(fitted), "%s", text);
    if (UI_FONT.texture.id > 0) {
        if (MeasureTextEx(UI_FONT, fitted, font_size, 1.0f).x <= max_width) {
            draw_text(fitted, x, y, size, color);
            return;
        }
    } else if ((float)MeasureText(fitted, (int)font_size) <= max_width) {
        draw_text(fitted, x, y, size, color);
        return;
    }

    while (fitted[0]) {
        size_t cut = strlen(fitted) - 1;
        while (cut > 0 &&
               ((unsigned char)fitted[cut] & 0xc0u) == 0x80u)
            --cut;
        fitted[cut] = '\0';
        snprintf(candidate, sizeof(candidate), "%s...", fitted);
        if ((UI_FONT.texture.id > 0
                ? MeasureTextEx(UI_FONT, candidate, font_size, 1.0f).x
                : (float)MeasureText(candidate, (int)font_size)) <= max_width) {
            draw_text(candidate, x, y, size, color);
            if (CheckCollisionPointRec(GetMousePosition(),
                    (Rectangle){ (float)x, (float)y, max_width,
                                 font_size + 6.0f }))
                snprintf(UI_HOVER_TOOLTIP, sizeof(UI_HOVER_TOOLTIP), "%s",
                         text);
            return;
        }
    }
}

static void set_control_palette(int control, Color normal, Color focused,
                                Color pressed) {
    GuiSetStyle(control, BORDER_COLOR_NORMAL, ColorToInt(COLOR_BORDER));
    GuiSetStyle(control, BASE_COLOR_NORMAL, ColorToInt(normal));
    GuiSetStyle(control, TEXT_COLOR_NORMAL, ColorToInt(COLOR_TEXT));
    GuiSetStyle(control, BORDER_COLOR_FOCUSED, ColorToInt(COLOR_ACCENT));
    GuiSetStyle(control, BASE_COLOR_FOCUSED, ColorToInt(focused));
    GuiSetStyle(control, TEXT_COLOR_FOCUSED, ColorToInt(COLOR_TEXT));
    GuiSetStyle(control, BORDER_COLOR_PRESSED, ColorToInt(COLOR_ACCENT));
    GuiSetStyle(control, BASE_COLOR_PRESSED, ColorToInt(pressed));
    GuiSetStyle(control, TEXT_COLOR_PRESSED, ColorToInt(COLOR_TEXT));
    GuiSetStyle(control, BORDER_COLOR_DISABLED, ColorToInt(COLOR_BORDER));
    GuiSetStyle(control, BASE_COLOR_DISABLED, ColorToInt(COLOR_PANEL));
    GuiSetStyle(control, TEXT_COLOR_DISABLED, ColorToInt(COLOR_MUTED));
}

enum {
    MATERIAL_ASSET_ALBEDO = 0,
    MATERIAL_ASSET_NORMAL,
    MATERIAL_ASSET_METALLIC,
    MATERIAL_ASSET_ROUGHNESS,
    MATERIAL_ASSET_EMISSION,
    MATERIAL_ASSET_AO
};

static void apply_theme(int theme) {
    Color control_normal;
    Color control_focused;
    Color control_pressed;
    static const int controls[] = {
        DEFAULT, BUTTON, TOGGLE, SLIDER, CHECKBOX, VALUEBOX, TEXTBOX,
        DROPDOWNBOX, COMBOBOX, SCROLLBAR, PROGRESSBAR
    };
    size_t i;
    switch (theme) {
        case GCL_PROJECT_THEME_PURPLE:
            COLOR_PANEL = (Color){ 35, 26, 47, 255 };
            COLOR_PANEL_HEADER = (Color){ 58, 40, 75, 255 };
            COLOR_BORDER = (Color){ 107, 81, 133, 255 };
            COLOR_SELECTED = (Color){ 91, 62, 124, 255 };
            COLOR_ACCENT = (Color){ 211, 173, 255, 255 };
            control_normal = (Color){ 68, 48, 88, 255 };
            control_focused = (Color){ 83, 59, 107, 255 };
            control_pressed = (Color){ 100, 68, 132, 255 };
            break;
        case GCL_PROJECT_THEME_ORANGE:
            COLOR_PANEL = (Color){ 45, 39, 34, 255 };
            COLOR_PANEL_HEADER = (Color){ 60, 49, 40, 255 };
            COLOR_BORDER = (Color){ 92, 72, 55, 255 };
            COLOR_SELECTED = (Color){ 111, 69, 39, 255 };
            COLOR_ACCENT = (Color){ 255, 164, 92, 255 };
            control_normal = (Color){ 74, 54, 39, 255 };
            control_focused = (Color){ 96, 67, 44, 255 };
            control_pressed = (Color){ 125, 77, 42, 255 };
            break;
        case GCL_PROJECT_THEME_BLUE:
            COLOR_PANEL = (Color){ 34, 40, 49, 255 };
            COLOR_PANEL_HEADER = (Color){ 43, 52, 65, 255 };
            COLOR_BORDER = (Color){ 62, 78, 99, 255 };
            COLOR_SELECTED = (Color){ 47, 79, 119, 255 };
            COLOR_ACCENT = (Color){ 117, 184, 255, 255 };
            control_normal = (Color){ 45, 57, 73, 255 };
            control_focused = (Color){ 54, 72, 95, 255 };
            control_pressed = (Color){ 47, 79, 119, 255 };
            break;
        default:
            COLOR_PANEL = (Color){ 39, 43, 51, 255 };
            COLOR_PANEL_HEADER = (Color){ 48, 53, 63, 255 };
            COLOR_BORDER = (Color){ 63, 69, 81, 255 };
            COLOR_SELECTED = (Color){ 62, 91, 131, 255 };
            COLOR_ACCENT = (Color){ 105, 165, 225, 255 };
            control_normal = (Color){ 48, 53, 63, 255 };
            control_focused = (Color){ 55, 67, 86, 255 };
            control_pressed = (Color){ 62, 91, 131, 255 };
            break;
    }
    GuiSetStyle(DEFAULT, BACKGROUND_COLOR, ColorToInt(COLOR_PANEL));
    for (i = 0; i < sizeof(controls)/sizeof(controls[0]); ++i)
        set_control_palette(controls[i], control_normal,
                            control_focused, control_pressed);
}

static EditorLayout editor_layout(int width, int height) {
    EditorLayout layout;
    float screen_width = (float)width;
    float screen_height = (float)height;
    float top = UI_TOOLBAR_HEIGHT + UI_SCENE_TABS_HEIGHT;
    float body_h = fmaxf(0.0f, screen_height - top - UI_STATUS_HEIGHT);
    float left_width;
    float right_width;
    float min_viewport_w = 320.0f;

    /* Responsive side panels: keep viewport usable on small windows. */
    left_width = screen_width * 0.20f;
    if (left_width < 220.0f) left_width = 220.0f;
    if (left_width > 320.0f) left_width = 320.0f;

    right_width = screen_width * 0.30f;
    if (right_width < 340.0f) right_width = 340.0f;
    if (right_width > 520.0f) right_width = 520.0f;

    if (left_width + right_width + min_viewport_w > screen_width) {
        float available = fmaxf(260.0f, screen_width - min_viewport_w);
        float left_share = 0.42f;
        left_width = floorf(available * left_share);
        right_width = floorf(available - left_width);
        if (left_width < 180.0f) left_width = 180.0f;
        if (right_width < 220.0f) right_width = 220.0f;
        if (left_width + right_width > screen_width) {
            right_width = fmaxf(0.0f, screen_width - left_width);
        }
    }

    layout.tree = (Rectangle) {
        0.0f, top, left_width,
        fmaxf(120.0f, floorf((body_h - 8.0f) * 0.58f))
    };
    if (layout.tree.height > body_h) layout.tree.height = body_h;
    layout.assets = (Rectangle) {
        0.0f, layout.tree.y + layout.tree.height + 8.0f, left_width,
        fmaxf(0.0f, body_h - layout.tree.height - 8.0f)
    };
    layout.inspector = (Rectangle) {
        screen_width - right_width, top,
        right_width,
        body_h
    };
    layout.viewport = (Rectangle) {
        left_width, top,
        fmaxf(0.0f, screen_width - left_width - right_width),
        body_h
    };

    /* Clamp to pixel grid to avoid 1px gaps/overdraw seams. */
    layout.tree.x = floorf(layout.tree.x);
    layout.tree.y = floorf(layout.tree.y);
    layout.tree.width = floorf(layout.tree.width);
    layout.tree.height = floorf(layout.tree.height);
    layout.assets.x = floorf(layout.assets.x);
    layout.assets.y = floorf(layout.assets.y);
    layout.assets.width = floorf(layout.assets.width);
    layout.assets.height = floorf(layout.assets.height);
    layout.inspector.x = floorf(layout.inspector.x);
    layout.inspector.y = floorf(layout.inspector.y);
    layout.inspector.width = floorf(layout.inspector.width);
    layout.inspector.height = floorf(layout.inspector.height);
    layout.viewport.x = floorf(layout.viewport.x);
    layout.viewport.y = floorf(layout.viewport.y);
    layout.viewport.width = floorf(layout.viewport.width);
    layout.viewport.height = floorf(layout.viewport.height);
    return layout;
}

static int point_inside(Rectangle bounds, Vector2 point) {
    return CheckCollisionPointRec(point, bounds);
}

static int key_pressed_or_repeat(int key) {
    return IsKeyPressed(key) || IsKeyPressedRepeat(key);
}

static int control_down(void) {
    return IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
}

static int shift_down(void) {
    return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
}

static void draw_panel(Rectangle bounds, const char *title) {
    DrawRectangleRec(bounds, COLOR_PANEL);
    DrawRectangle((int)bounds.x, (int)bounds.y, (int)bounds.width, 34,
                  COLOR_PANEL_HEADER);
    DrawLine((int)bounds.x, (int)(bounds.y + 34.0f),
             (int)(bounds.x + bounds.width), (int)(bounds.y + 34.0f),
             COLOR_BORDER);
    draw_text_fit(title, (int)bounds.x + 12, (int)bounds.y + 10,
                  bounds.width - 24.0f, 14, COLOR_TEXT);
    DrawLine((int)(bounds.x + bounds.width - 1.0f), (int)bounds.y,
             (int)(bounds.x + bounds.width - 1.0f),
             (int)(bounds.y + bounds.height), COLOR_BORDER);
}

static void draw_scene_tabs(GclEngineUi *ui, EditorLayout layout,
                            const GclEngineSceneTab *tabs, size_t count,
                            size_t *active_tab, int *create_requested,
                            int *delete_requested) {
    Rectangle background = {
        0.0f, UI_TOOLBAR_HEIGHT,
        layout.inspector.x + layout.inspector.width, UI_SCENE_TABS_HEIGHT
    };
    Rectangle tab_area = {
        layout.viewport.x, UI_TOOLBAR_HEIGHT,
        layout.viewport.width, UI_SCENE_TABS_HEIGHT
    };
    float available;
    float tab_width;
    size_t visible_count;
    size_t first;
    size_t last;
    size_t i;
    Rectangle add_bounds;
    Rectangle scrollbar;
    float content_width;
    float max_scroll;
    DrawRectangleRec(background, COLOR_PANEL);
    DrawLine((int)background.x,
             (int)(background.y + background.height - 1.0f),
             (int)(background.x + background.width),
             (int)(background.y + background.height - 1.0f), COLOR_BORDER);
    if (!tabs || count == 0 || !active_tab) return;
    available = fmaxf(0.0f, tab_area.width - 86.0f);  /* +36 + -36 + padding */
    add_bounds = (Rectangle) {
        tab_area.x + tab_area.width - 40.0f, tab_area.y + 2.0f, 36.0f,
        tab_area.height - 10.0f
    };
    Rectangle del_bounds = {
        tab_area.x + tab_area.width - 80.0f, tab_area.y + 2.0f, 36.0f,
        tab_area.height - 10.0f
    };
    if (available <= 0.0f) {
        if (GuiButton(add_bounds, "+") && create_requested)
            *create_requested = 1;
        return;
    }
    visible_count = (size_t)fmaxf(1.0f, floorf(available / 136.0f));
    if (visible_count > count) visible_count = count;
    tab_width = fminf(136.0f, available / (float)visible_count);
    content_width = (float)count*tab_width;
    max_scroll = fmaxf(0.0f, content_width - available);
    if (*active_tab < count &&
        (!ui->scene_tabs_active_index_valid ||
         ui->scene_tabs_active_index != *active_tab)) {
        float active_left = (float)*active_tab*tab_width;
        if (active_left < ui->scene_tabs_scroll)
            ui->scene_tabs_scroll = active_left;
        if (active_left + tab_width > ui->scene_tabs_scroll + available)
            ui->scene_tabs_scroll = active_left + tab_width - available;
        ui->scene_tabs_active_index = *active_tab;
        ui->scene_tabs_active_index_valid = 1;
    }
    if (ui->scene_tabs_scroll < 0.0f) ui->scene_tabs_scroll = 0.0f;
    if (ui->scene_tabs_scroll > max_scroll)
        ui->scene_tabs_scroll = max_scroll;
    first = (size_t)floorf(ui->scene_tabs_scroll/tab_width);
    last = (size_t)ceilf((ui->scene_tabs_scroll + available)/tab_width);
    if (last > count) last = count;
    BeginScissorMode((int)tab_area.x, (int)tab_area.y,
                     (int)available, (int)(tab_area.height - 8.0f));
    for (i = first; i < last; ++i) {
        Rectangle bounds = {
            tab_area.x + (float)i*tab_width - ui->scene_tabs_scroll + 3.0f,
            tab_area.y + 2.0f, tab_width - 6.0f,
            tab_area.height - 14.0f
        };
        if (i == *active_tab)
            DrawRectangleRec(bounds, COLOR_SELECTED);
        else
            DrawRectangleRec(bounds, COLOR_PANEL_HEADER);
        DrawRectangleLinesEx(bounds, 1.0f, COLOR_BORDER);
        draw_text_fit(tabs[i].name, (int)bounds.x + 8,
            (int)bounds.y +
                (int)((bounds.height - 14.0f*UI_FONT_SCALE)*0.5f),
            bounds.width - 16.0f, 14, COLOR_TEXT);
        if (point_inside(bounds, GetMousePosition()) &&
            point_inside((Rectangle){ tab_area.x, tab_area.y,
                available, tab_area.height - 8.0f }, GetMousePosition()) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
            *active_tab = i;
    }
    EndScissorMode();
    scrollbar = (Rectangle) {
        tab_area.x + 3.0f, tab_area.y + tab_area.height - 6.0f,
        fmaxf(0.0f, available - 6.0f), 5.0f
    };
    draw_horizontal_scrollbar(scrollbar, &ui->scene_tabs_scroll,
                              content_width, max_scroll);
    if (GuiButton(add_bounds, "+") && create_requested)
        *create_requested = 1;
    /* Main tab silinemez (index 0), diger tablar silinebilir */
    if (active_tab && count > 1 && *active_tab > 0) {
        if (GuiButton(del_bounds, "-") && delete_requested)
            *delete_requested = 1;
    } else {
        GuiSetStyle(BUTTON, TEXT_COLOR_NORMAL,
                    ColorToInt((Color){100,100,100,255}));
        GuiButton(del_bounds, "-");
        GuiSetStyle(BUTTON, TEXT_COLOR_NORMAL, ColorToInt(COLOR_TEXT));
    }
}

static void set_feedback(char *feedback, size_t capacity, double *until,
                         const char *message) {
    if (feedback && capacity) snprintf(feedback, capacity, "%s", message);
    if (until) *until = GetTime() + 3.0;
}

static int save_scene(GclScene *scene, const char *project_file,
                      char *feedback, size_t feedback_capacity,
                      double *feedback_until) {
    char error[512];
    const char *name;
    if (!gcl_scene_save_project_file(scene, project_file, error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Save failed (%s): %.200s",
                     project_file ? project_file : "?", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        fprintf(stderr, "gcl-engine: could not save scene changes: %s\n", error);
        return 0;
    }
    name = (project_file && project_file[0]) ? GetFileName(project_file) : "scene";
    {
        char msg[256];
        snprintf(msg, sizeof(msg), "Saved: %s", name ? name : "scene");
        set_feedback(feedback, feedback_capacity, feedback_until, msg);
    }
    return 1;
}

static void finish_entity_rename(GclEngineUi *ui, GclScene *scene,
                                 GclEntity entity, const char *stable_id,
                                 const char *project_file, char *feedback,
                                 size_t feedback_capacity,
                                 double *feedback_until) {
    size_t old_length;
    char *old_name;
    char error[512];
    if (!ui->rename_active) return;
    if (strcmp(ui->rename_text, stable_id) == 0) {
        ui->rename_active = 0;
        return;
    }
    old_length = strlen(stable_id);
    old_name = (char *)malloc(old_length + 1);
    if (!old_name) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Could not allocate memory to rename node");
        return;
    }
    memcpy(old_name, stable_id, old_length + 1);
    if (!gcl_scene_entity_rename(scene, entity, ui->rename_text,
                                 error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Rename failed: %.220s",
                     error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        free(old_name);
        return;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        if (!gcl_scene_entity_rename(scene, entity, old_name,
                                     error, sizeof(error))) {
            fprintf(stderr, "gcl-engine: failed to roll back node rename: %s\n",
                    error);
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Rename rollback failed: %.190s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
        }
        snprintf(ui->rename_text, sizeof(ui->rename_text), "%s", old_name);
    } else {
        ui->rename_active = 0;
    }
    free(old_name);
}

static float *transform_field(GclTransform *transform, int field) {
    if (field < 3) return &transform->position[field];
    if (field < 6) return &transform->rotation_degrees[field - 3];
    return &transform->scale[field - 6];
}

static Rectangle inspector_content_bounds(Rectangle panel, int settings) {
    float top = settings ? 122.0f : 80.0f;
    float bottom = settings ? 130.0f : 88.0f;
    return (Rectangle) {
        panel.x + 8.0f, panel.y + top,
        panel.width - 28.0f, panel.height - bottom
    };
}

static float inspector_transform_start(int has_static_model,
                                       int has_terrain,
                                       int has_fps_player,
                                       int has_audio_source,
                                       int has_water) {
    float y = 162.0f;
    if (has_fps_player) y += fps_player_section_height();
    if (has_static_model) y += static_model_section_height();
    if (has_terrain) y += terrain_source_section_height();
    if (has_static_model || has_terrain || has_water) y += mesh_material_section_height();
    if (has_water) y += water_section_height();
    if (has_audio_source) y += audio_source_section_height();
    return y;
}

static float inspector_content_height(const GclEngineUi *ui,
                                      const GclScene *scene) {
    if (ui->inspector_tab == 2) return settings_content_height(ui);
    if (ui->inspector_tab == 1) {
        /* Signals: 2D + button secili ise on_press + target alan */
        if (ui->scene_mode == UI_SCENE_MODE_2D &&
            ui->selected_entity != SIZE_MAX) {
            GclEntity ent;
            int hb = 0;
            if (gcl_scene_entity_at(scene, ui->selected_entity,
                                    NULL, &ent, NULL, NULL))
                gcl_scene_ui_button_get(scene, ent, NULL, &hb, NULL, 0);
            if (hb) return 320.0f;
        }
        return 126.0f;
    }
    if (ui->scene_mode == UI_SCENE_MODE_2D) {
        /* NODE header + name row */
        float h = 40.0f + 60.0f;
        if (ui->selected_entity != SIZE_MAX) {
            GclEntity ent;
            int hb = 0, hi = 0;
            if (gcl_scene_entity_at(scene, ui->selected_entity, NULL,
                                    &ent, NULL, NULL)) {
                gcl_scene_ui_button_get(scene, ent, NULL, &hb, NULL, 0);
                gcl_scene_ui_image_get(scene, ent, NULL, &hi, NULL, 0);
            }
            /* NODE: section header 34 + name row 46 + visible 50 = 130 */
            h = 130.0f;
            if (hb) {
                /* section 34 + Label 50 + PosX 64 + PosY 64 +
                   Width 64 + Height 64 + FontSize 64 + Anchor 50 +
                   Colors header 34 + Normal 64 + Hover 64 + Pressed 64 +
                   Text 64 + gap 12 = ~760 */
                h += 760.0f;
            }
            if (hi) {
                /* section 34 + Asset 70 + PosX 64 + PosY 64 +
                   Width 64 + Height 64 + Scale 64 + Anchor 50 + gap 12 = ~432 */
                h += 432.0f;
            }
        }
        return h;
    }
    if (ui->selected_entity != SIZE_MAX) {
        GclEntity selected_entity;
        GclEntity player_entity;
        GclAudioSource audio_source;
        GclTerrain terrain;
        GclWater water;
        const char *asset;
        if (gcl_scene_entity_at(scene, ui->selected_entity, NULL,
                                &selected_entity,
                                NULL, &asset)) {
            int has_player = gcl_scene_fps_player_component_find(
                scene, &player_entity, NULL) &&
                player_entity.index == selected_entity.index &&
                player_entity.generation == selected_entity.generation;
            int has_audio_source = 0;
            int has_terrain = 0;
            int has_water = 0;
            gcl_scene_audio_source_get(scene, selected_entity, &audio_source,
                                       &has_audio_source, NULL, 0);
            gcl_scene_terrain_get(scene, selected_entity, &terrain,
                                  &has_terrain, NULL, 0);
            gcl_scene_water_get(scene, selected_entity, &water,
                                &has_water, NULL, 0);
            return inspector_transform_start(asset != NULL, has_terrain, has_player,
                has_audio_source, has_water) + 374.0f;
        }
    }
    return 120.0f;
}

static Rectangle transform_field_bounds(Rectangle inspector, float scroll,
                                        int field, int has_static_model,
                                        int has_terrain,
                                        int has_fps_player,
                                        int has_audio_source,
                                        int has_water) {
    const float gap = 8.0f;
    float cell_width = (inspector.width - 28.0f - 2.0f*gap)/3.0f;
    int section = field/3;
    int axis = field%3;
    float transform_y = inspector_transform_start(has_static_model,
                                                   has_terrain,
                                                   has_fps_player,
                                                   has_audio_source,
                                                   has_water);
    float y = inspector.y + 80.0f - scroll + transform_y + 34.0f +
        (float)section*112.0f + 56.0f;
    return (Rectangle) {
        inspector.x + 14.0f + (float)axis*(cell_width + gap),
        y, cell_width, 40.0f
    };
}

static void draw_inspector_section(Rectangle panel, float y,
                                   const char *title) {
    Rectangle bounds = { panel.x + 8.0f, y, panel.width - 16.0f, 27.0f };
    Color accent_background = COLOR_ACCENT;
    accent_background.a = 34;
    DrawRectangleRec(bounds, COLOR_PANEL_HEADER);
    DrawRectangle((int)bounds.x, (int)bounds.y, 3, (int)bounds.height,
                  COLOR_ACCENT);
    DrawRectangle((int)bounds.x + 3, (int)bounds.y,
                  (int)bounds.width - 3, (int)bounds.height,
                  accent_background);
    draw_text(title, (int)bounds.x + 11, (int)bounds.y + 3, 14,
              COLOR_ACCENT);
}

/* Forward declaration — tanım draw_settings bloğu içinde */ 
static float draw_setting_slider(Rectangle panel, float y, const char *label,
                                 float value, float minimum, float maximum);

static void draw_water_slider(Rectangle panel,float y,const char *label,
                              float *value,float minimum,float maximum) {
    char number[24];
    draw_text_fit(label,(int)panel.x+14,(int)y+1,panel.width-82.0f,12,COLOR_TEXT);
    GuiSlider((Rectangle){panel.x+14.0f,y+19.0f,panel.width-28.0f,16.0f},
              NULL,NULL,value,minimum,maximum);
    snprintf(number,sizeof(number),"%.2f",*value);
    draw_text(number,(int)(panel.x+panel.width-52.0f),(int)y+1,11,COLOR_MUTED);
}

static float draw_mesh_material_controls(
    GclEngineUi *ui, GclScene *scene, GclEntity entity,
    const char *project_file,
    Rectangle panel, float section_y,
    char *feedback, size_t feedback_capacity, double *feedback_until);

static void finish_transform_edit(GclEngineUi *ui, GclScene *scene,
                                  const char *project_file,
                                  char *feedback, size_t feedback_capacity,
                                  double *feedback_until, int commit) {
    const GclTransform *current;
    GclTransform previous;
    GclTransform changed;
    GclEntity entity;
    char error[512];
    if (ui->active_transform_field < 0) return;
    if (!commit) {
        ui->active_transform_field = -1;
        return;
    }
    if (ui->selected_entity == SIZE_MAX ||
        !gcl_scene_entity_at(scene, ui->selected_entity, NULL, &entity,
                             &current, NULL)) {
        ui->active_transform_field = -1;
        return;
    }
    previous = *current;
    changed = previous;
    *transform_field(&changed, ui->active_transform_field) = ui->transform_value;
    if (!gcl_scene_transform_set(scene, entity, &changed)) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Could not update Transform");
        ui->active_transform_field = -1;
        return;
    }
    if (!gcl_scene_save_project_file(scene, project_file, error, sizeof(error))) {
        gcl_scene_transform_set(scene, entity, &previous);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Save failed: %.220s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        fprintf(stderr, "gcl-engine: could not save Transform: %s\n", error);
    } else {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Transform saved");
    }
    ui->active_transform_field = -1;
}

static int delete_selected_entity(GclEngineUi *ui, GclScene *scene,
                                   const char *project_file,
                                   Rectangle tree_content, char *feedback,
                                   size_t feedback_capacity,
                                   double *feedback_until) {
    const char *stable_id;
    const char *asset;
    const GclTransform *current;
    GclTransform transform;
    GclEntity entity;
    GclEntity player;
    size_t selected_index = ui->selected_entity;
    size_t id_length;
    char *id_copy;
    char *asset_copy = NULL;
    int was_player;
    int was_visible;
    int was_selected;
    int saved;
    char error[512];
    if (selected_index == SIZE_MAX ||
        !gcl_scene_entity_at(scene, selected_index, &stable_id, &entity,
                             &current, &asset)) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Select a node to delete");
        return 0;
    }
    was_selected = ui_selection_contains(ui, entity);
    if (gcl_scene_fps_player_component_find(scene, &player, NULL) &&
        player.index == entity.index &&
        player.generation == entity.generation) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Disable the FPS Player instead of deleting it");
        return 0;
    }
    id_length = strlen(stable_id);
    id_copy = (char *)malloc(id_length + 1);
    if (asset) asset_copy = (char *)malloc(strlen(asset) + 1);
    if (!id_copy || (asset && !asset_copy)) {
        free(id_copy);
        free(asset_copy);
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Could not allocate node-delete snapshot");
        return 0;
    }
    memcpy(id_copy, stable_id, id_length + 1);
    if (asset) memcpy(asset_copy, asset, strlen(asset) + 1);
    transform = *current;
    was_player = gcl_scene_fps_player_find(scene, &player, NULL) &&
        player.index == entity.index &&
        player.generation == entity.generation;
    was_visible = gcl_scene_entity_visible(scene, entity);
    if (!gcl_scene_entity_destroy(scene, entity, error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Delete failed: %.220s",
                     error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        free(id_copy);
        free(asset_copy);
        return 0;
    }
    saved = save_scene(scene, project_file, feedback, feedback_capacity,
                       feedback_until);
    if (saved) {
        size_t count = gcl_scene_entity_count(scene);
        ui_selection_remove(ui, entity);
        ui->selected_entity = SIZE_MAX;
        if (ui->selected_entity_count > 0) {
            ui_selection_sync_primary(ui, scene);
            ui->selection_anchor = ui->selected_entity;
        } else if (count) {
            size_t next = selected_index < count ? selected_index : count - 1;
            if (!ui_selection_set_single(ui, scene, next))
                ui->selected_entity = next;
        }
        ui->rename_active = 0;
        ui->active_transform_field = -1;
    } else {
        GclEntity restored;
        int restored_ok = gcl_scene_entity_create(scene, id_copy, &transform,
            asset_copy, &restored, error, sizeof(error));
        if (restored_ok && was_player)
            restored_ok = gcl_scene_fps_player_set(scene, restored, 1,
                                                    error, sizeof(error));
        if (restored_ok && !was_visible)
            restored_ok = gcl_scene_entity_visible_set(scene, restored, 0,
                                                        error, sizeof(error));
        if (!restored_ok) {
            if (gcl_scene_entity_find(scene, id_copy, &restored))
                gcl_scene_entity_destroy(scene, restored, NULL, 0);
            fprintf(stderr, "gcl-engine: failed to restore deleted node: %s\n",
                    error);
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Delete rollback failed: %.190s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
            ui_selection_remove(ui, entity);
            ui->selected_entity = SIZE_MAX;
            ui_selection_sync_primary(ui, scene);
        } else {
            size_t i;
            size_t count = gcl_scene_entity_count(scene);
            ui->selected_entity = SIZE_MAX;
            for (i = 0; i < count; ++i) {
                GclEntity candidate;
                if (gcl_scene_entity_at(scene, i, NULL, &candidate, NULL,
                                        NULL) &&
                    candidate.index == restored.index &&
                    candidate.generation == restored.generation) {
                    ui->selected_entity = i;
                    break;
                }
            }
            if (was_selected) {
                if (!ui_selection_replace(ui, entity, restored))
                    ui_selection_add(ui, restored);
                ui_selection_sync_primary(ui, scene);
            }
        }
    }
    {
        float max_scroll = fmaxf(0.0f,
            (float)gcl_scene_entity_count(scene)*tree_row_height() -
            tree_content.height);
        if (ui->tree_scroll > max_scroll) ui->tree_scroll = max_scroll;
    }
    free(id_copy);
    free(asset_copy);
    return saved;
}

static size_t delete_selected_entities(GclEngineUi *ui, GclScene *scene,
                                       const char *project_file,
                                       Rectangle tree_content, char *feedback,
                                       size_t feedback_capacity,
                                       double *feedback_until) {
    size_t count = ui->selected_entity_count;
    size_t deleted = 0;
    size_t failed = 0;
    size_t i;
    GclEntity *pending;
    if (count == 0) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Select one or more nodes to delete");
        return 0;
    }
    if (count > SIZE_MAX/sizeof(*pending) ||
        !(pending = (GclEntity *)malloc(count*sizeof(*pending)))) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Could not allocate multi-delete snapshot");
        return 0;
    }
    memcpy(pending, ui->selected_entities, count*sizeof(*pending));
    for (i = 0; i < count; ++i) {
        size_t index;
        if (!entity_index_for_handle(scene, pending[i], &index)) {
            ui_selection_remove(ui, pending[i]);
            failed++;
            continue;
        }
        ui->selected_entity = index;
        if (delete_selected_entity(ui, scene, project_file, tree_content,
                                   feedback, feedback_capacity,
                                   feedback_until))
            deleted++;
        else
            failed++;
    }
    free(pending);
    ui_selection_sync_primary(ui, scene);
    if (deleted > 0) {
        char message[128];
        if (failed == 0)
            snprintf(message, sizeof(message), "Deleted %zu nodes", deleted);
        else
            snprintf(message, sizeof(message),
                     "Deleted %zu nodes; %zu could not be deleted",
                     deleted, failed);
        set_feedback(feedback, feedback_capacity, feedback_until, message);
    }
    return deleted;
}

static void draw_scene_tree(GclEngineUi *ui, GclScene *scene,
                            const char *project_file, EditorLayout layout,
                            char *feedback,
                            size_t feedback_capacity, double *feedback_until) {
    Rectangle delete_bounds = {
        layout.tree.x + layout.tree.width - 76.0f,
        layout.tree.y, 34.0f, 34.0f
    };
    Rectangle add_bounds = {
        layout.tree.x + layout.tree.width - 38.0f,
        layout.tree.y, 34.0f, 34.0f
    };
    Rectangle content = {
        layout.tree.x + 7.0f, layout.tree.y + 84.0f,
        layout.tree.width - 30.0f, layout.tree.height - 91.0f
    };
    Rectangle scrollbar = {
        layout.tree.x + layout.tree.width - 14.0f,
        content.y, 10.0f, content.height
    };
    size_t count = gcl_scene_entity_count(scene);
    float row_height = tree_row_height();
    float content_height;
    float max_scroll;
    Vector2 mouse = GetMousePosition();
    size_t i;
    int active_mode = ui->scene_mode;
    float mode_x = layout.tree.x + 8.0f;
    float mode_width = fmaxf(0.0f, layout.tree.width - 20.0f) * 0.5f;
    bool show_3d = ui->scene_mode == UI_SCENE_MODE_3D;
    bool show_2d = ui->scene_mode == UI_SCENE_MODE_2D;
    Rectangle mode_3d_bounds = {
        mode_x, layout.tree.y + 39.0f, mode_width, 40.0f
    };
    Rectangle mode_2d_bounds = {
        mode_x + mode_width + 4.0f, layout.tree.y + 39.0f,
        mode_width, 40.0f
    };

    if (GuiToggle(mode_3d_bounds, "3D", &show_3d))
        active_mode = UI_SCENE_MODE_3D;
    if (GuiToggle(mode_2d_bounds, "2D", &show_2d))
        active_mode = UI_SCENE_MODE_2D;
    if (active_mode != ui->scene_mode) {
        ui->scene_mode = active_mode;
        ui->tree_scroll = 0.0f;
        ui->selected_entity = SIZE_MAX;
        ui->selected_entity_count = 0;
        ui->selection_anchor = SIZE_MAX;
        ui->rename_active = 0;
        ui->active_transform_field = -1;
    }

    if (ui->scene_mode == UI_SCENE_MODE_2D) {
        /* ---- 2D Scene Tree: sadece ui_button/ui_image olan entity'ler ---- */
        size_t ui_count = 0;
        /* kaç 2D node var say */
        for (i = 0; i < count; ++i) {
            GclEntity e;
            int hb = 0, hi = 0;
            if (!gcl_scene_entity_at(scene, i, NULL, &e, NULL, NULL)) continue;
            gcl_scene_ui_button_get(scene, e, NULL, &hb, NULL, 0);
            gcl_scene_ui_image_get(scene, e, NULL, &hi, NULL, 0);
            if (hb || hi) ui_count++;
        }

        content_height = (float)ui_count * row_height;
        max_scroll = content_height > content.height
            ? content_height - content.height : 0.0f;

        if (GuiButton(delete_bounds, "-")) {
            delete_selected_entities(ui, scene, project_file, content,
                                     feedback, feedback_capacity,
                                     feedback_until);
            count = gcl_scene_entity_count(scene);
            ui_count = 0;
            for (i = 0; i < count; ++i)
                if (entity_is_2d_node(scene, i, NULL)) ui_count++;
            content_height = (float)ui_count * row_height;
            max_scroll = content_height > content.height
                ? content_height - content.height : 0.0f;
        }
        if (GuiButton(add_bounds, "+")) ui->add_menu_open = 1;

        BeginScissorMode((int)content.x, (int)content.y,
                         (int)content.width, (int)content.height);
        if (ui_count == 0) {
            draw_text("No 2D nodes yet", (int)content.x + 9,
                      (int)content.y + 8, 18, COLOR_MUTED);
            draw_text_fit("Use '+' to add a Button or Image.",
                          (int)content.x + 9, (int)content.y + 36,
                          content.width - 18.0f, 13, COLOR_MUTED);
        }
        {
            size_t row_index = 0;
            for (i = 0; i < count; ++i) {
                const char *stable_id;
                GclEntity entity;
                Rectangle row_rect;
                char label[320];
                int is_visible;
                int hb = 0, hi = 0;
                float y;

                if (!gcl_scene_entity_at(scene, i, &stable_id, &entity,
                                         NULL, NULL))
                    continue;
                gcl_scene_ui_button_get(scene, entity, NULL, &hb, NULL, 0);
                gcl_scene_ui_image_get(scene, entity, NULL, &hi, NULL, 0);
                if (!hb && !hi) continue;

                y = content.y + (float)row_index * row_height
                    - ui->tree_scroll;
                row_rect = (Rectangle){ content.x, y,
                                        content.width, row_height };
                row_index++;

                if (y + row_rect.height < content.y ||
                    y > content.y + content.height)
                    continue;

                is_visible = gcl_scene_entity_visible(scene, entity);
                if (ui_selection_contains(ui, entity))
                    DrawRectangleRec(row_rect, COLOR_SELECTED);
                else if (point_inside(row_rect, mouse))
                    DrawRectangleRec(row_rect, COLOR_PANEL_HEADER);

                /* icon prefix */
                snprintf(label, sizeof(label), "%s  %s",
                         hb ? "[B]" : "[I]", stable_id);
                if (!is_visible) {
                    char tmp[320];
                    snprintf(tmp, sizeof(tmp), "[Hidden] %.300s", label);
                    snprintf(label, sizeof(label), "%s", tmp);
                }
                draw_text_fit(label, (int)row_rect.x + 9,
                    (int)row_rect.y +
                    (int)((row_height - 18.0f*UI_FONT_SCALE)*0.5f),
                    row_rect.width - 18.0f, 18,
                    !is_visible ? COLOR_MUTED :
                    ui_selection_contains(ui, entity) ? RAYWHITE
                                                      : COLOR_TEXT);

                if (point_inside(row_rect, mouse) &&
                    IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    int control = control_down();
                    int shift = shift_down();
                    if (shift) {
                        size_t anchor = ui->selection_anchor;
                        if (anchor == SIZE_MAX || anchor >= count)
                            anchor = ui->selected_entity < count
                                ? ui->selected_entity : i;
                        if (ui->selection_anchor == SIZE_MAX ||
                            ui->selection_anchor >= count)
                            ui->selection_anchor = anchor;
                        if (!ui_selection_set_2d_range(ui, scene, anchor, i,
                                                       control))
                            set_feedback(feedback, feedback_capacity,
                                         feedback_until,
                                         "Could not allocate scene selection");
                    } else if (control) {
                        if (ui_selection_remove(ui, entity)) {
                            if (ui->selected_entity == i)
                                ui->selected_entity = SIZE_MAX;
                            ui_selection_sync_primary(ui, scene);
                            if (ui->selected_entity_count == 0)
                                ui->selection_anchor = SIZE_MAX;
                        } else {
                            if (!ui_selection_add(ui, entity))
                                set_feedback(feedback, feedback_capacity,
                                             feedback_until,
                                             "Could not allocate scene selection");
                            else
                                ui->selected_entity = i;
                        }
                        if (ui->selection_anchor == SIZE_MAX)
                            ui->selection_anchor = i;
                    } else if (!ui_selection_set_single(ui, scene, i)) {
                        set_feedback(feedback, feedback_capacity,
                                     feedback_until,
                                     "Could not allocate scene selection");
                    }
                    ui->rename_active = 0;
                    ui->camera_dropdown_edit_mode = 0;
                }
            }
        }
        EndScissorMode();
        DrawRectangleLinesEx(content, 1.0f, COLOR_BORDER);
        draw_vertical_scrollbar(scrollbar, &ui->tree_scroll,
                                content_height, max_scroll);

        if (point_inside(content, mouse) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
            ui->scene_tree_focused = 1;
        if (!ui->rename_active && ui->active_transform_field < 0 &&
            !ui->snap_menu_open && !ui->add_menu_open &&
            !ui->camera_dropdown_edit_mode && !ui->theme_dropdown_edit_mode &&
            !ui->skybox_dropdown_edit_mode) {
            int control = control_down();
            int shift = shift_down();
            if (control && IsKeyPressed(KEY_A)) {
                if (!ui_selection_set_all_2d(ui, scene))
                    set_feedback(feedback, feedback_capacity, feedback_until,
                                 "Could not allocate scene selection");
            } else if (ui->scene_tree_focused && ui_count > 0) {
                size_t cur_row = 0;
                int has_cur = ui->selected_entity < count &&
                    ui_2d_index_to_row(scene, ui->selected_entity, &cur_row);
                size_t target_row = has_cur ? cur_row : 0;
                int selection_changed = 0;
                if (key_pressed_or_repeat(KEY_HOME)) {
                    target_row = 0;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_END)) {
                    target_row = ui_count - 1;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_UP)) {
                    target_row = has_cur && cur_row > 0 ? cur_row - 1 : 0;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_DOWN)) {
                    target_row = !has_cur ? 0 :
                        cur_row + 1 < ui_count ? cur_row + 1 : ui_count - 1;
                    selection_changed = 1;
                }
                if (selection_changed) {
                    size_t next;
                    if (ui_2d_row_to_index(scene, target_row, &next)) {
                        size_t anchor = ui->selection_anchor;
                        if (anchor == SIZE_MAX || anchor >= count ||
                            !entity_is_2d_node(scene, anchor, NULL))
                            anchor = has_cur ? ui->selected_entity : next;
                        if (shift) {
                            if (ui->selection_anchor == SIZE_MAX ||
                                ui->selection_anchor >= count ||
                                !entity_is_2d_node(scene,
                                                   ui->selection_anchor,
                                                   NULL))
                                ui->selection_anchor = anchor;
                            if (!ui_selection_set_2d_range(ui, scene, anchor,
                                                           next, control))
                                set_feedback(feedback, feedback_capacity,
                                             feedback_until,
                                             "Could not allocate scene selection");
                        } else if (!ui_selection_set_single(ui, scene,
                                                            next)) {
                            set_feedback(feedback, feedback_capacity,
                                         feedback_until,
                                         "Could not allocate scene selection");
                        }
                        ui->rename_active = 0;
                        if ((float)target_row*row_height < ui->tree_scroll)
                            ui->tree_scroll = (float)target_row*row_height;
                        else if ((float)(target_row + 1)*row_height >
                                 ui->tree_scroll + content.height)
                            ui->tree_scroll = (float)(target_row + 1)*row_height -
                                content.height;
                    }
                }
            }
            if (count > 0 && ui->selected_entity < count &&
                IsKeyPressed(KEY_F2)) {
                const char *stable_id;
                if (gcl_scene_entity_at(scene, ui->selected_entity,
                                        &stable_id, NULL, NULL, NULL)) {
                    snprintf(ui->rename_text, sizeof(ui->rename_text), "%s",
                             stable_id);
                    ui->rename_active = 1;
                }
            } else if (IsKeyPressed(KEY_DELETE) ||
                       IsKeyPressed(KEY_BACKSPACE)) {
                delete_selected_entities(ui, scene, project_file, content,
                                         feedback, feedback_capacity,
                                         feedback_until);
                count = gcl_scene_entity_count(scene);
                ui_count = 0;
                for (i = 0; i < count; ++i)
                    if (entity_is_2d_node(scene, i, NULL)) ui_count++;
                content_height = (float)ui_count * row_height;
                max_scroll = content_height > content.height
                    ? content_height - content.height : 0.0f;
            }
        }
        if (point_inside(content, mouse) && !point_inside(scrollbar, mouse)) {
            ui->tree_scroll -= GetMouseWheelMove()*row_height*2.0f;
        }
        if (ui->tree_scroll < 0.0f) ui->tree_scroll = 0.0f;
        if (ui->tree_scroll > max_scroll) ui->tree_scroll = max_scroll;
        return;
    }

    if (point_inside(content, mouse) &&
        IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        ui->scene_tree_focused = 1;
    if (!ui->rename_active && ui->active_transform_field < 0 &&
        !ui->snap_menu_open && !ui->add_menu_open &&
        !ui->camera_dropdown_edit_mode && !ui->theme_dropdown_edit_mode &&
        !ui->skybox_dropdown_edit_mode) {
        int control = control_down();
        int shift = shift_down();
        if (control && IsKeyPressed(KEY_A)) {
            if (!ui_selection_set_all_3d(ui, scene))
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "Could not allocate scene selection");
        } else if (ui->scene_tree_focused) {
            size_t row_count = 0;
            size_t scan;
            for (scan = 0; scan < count; ++scan)
                if (entity_is_3d_node(scene, scan, NULL)) row_count++;
            if (row_count > 0) {
                size_t cur_row = 0;
                int has_cur = ui->selected_entity < count &&
                    ui_3d_index_to_row(scene, ui->selected_entity, &cur_row);
                size_t target_row = has_cur ? cur_row : 0;
                int selection_changed = 0;
                if (key_pressed_or_repeat(KEY_HOME)) {
                    target_row = 0;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_END)) {
                    target_row = row_count - 1;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_UP)) {
                    target_row = has_cur && cur_row > 0 ? cur_row - 1 : 0;
                    selection_changed = 1;
                } else if (key_pressed_or_repeat(KEY_DOWN)) {
                    target_row = !has_cur ? 0 :
                        cur_row + 1 < row_count ? cur_row + 1 : row_count - 1;
                    selection_changed = 1;
                }
                if (selection_changed) {
                    size_t next;
                    if (ui_3d_row_to_index(scene, target_row, &next)) {
                        size_t anchor = ui->selection_anchor;
                        if (anchor == SIZE_MAX || anchor >= count ||
                            !entity_is_3d_node(scene, anchor, NULL))
                            anchor = has_cur ? ui->selected_entity : next;
                        if (shift) {
                            if (ui->selection_anchor == SIZE_MAX ||
                                ui->selection_anchor >= count ||
                                !entity_is_3d_node(scene,
                                                   ui->selection_anchor,
                                                   NULL))
                                ui->selection_anchor = anchor;
                            if (!ui_selection_set_3d_range(ui, scene, anchor,
                                                           next, control))
                                set_feedback(feedback, feedback_capacity,
                                             feedback_until,
                                             "Could not allocate scene selection");
                        } else if (!ui_selection_set_single(ui, scene,
                                                            next)) {
                            set_feedback(feedback, feedback_capacity,
                                         feedback_until,
                                         "Could not allocate scene selection");
                        }
                        ui->rename_active = 0;
                        if ((float)target_row*row_height < ui->tree_scroll)
                            ui->tree_scroll = (float)target_row*row_height;
                        else if ((float)(target_row + 1)*row_height >
                                 ui->tree_scroll + content.height)
                            ui->tree_scroll =
                                (float)(target_row + 1)*row_height -
                                content.height;
                    }
                }
            }
        }
        if (count > 0 && ui->selected_entity < count &&
            IsKeyPressed(KEY_F2)) {
            const char *stable_id;
            if (gcl_scene_entity_at(scene, ui->selected_entity, &stable_id,
                                    NULL, NULL, NULL)) {
                snprintf(ui->rename_text, sizeof(ui->rename_text), "%s",
                         stable_id);
                ui->rename_active = 1;
            }
        } else if (IsKeyPressed(KEY_DELETE) ||
                   IsKeyPressed(KEY_BACKSPACE)) {
            delete_selected_entities(ui, scene, project_file, content,
                                      feedback, feedback_capacity,
                                      feedback_until);
            count = gcl_scene_entity_count(scene);
        }
    }

    /* 3D tree: 2D node'ları hariç tut */
    {
        size_t d3_count = 0;
        for (i = 0; i < count; ++i) {
            GclEntity e;
            int hb = 0, hi = 0;
            if (!gcl_scene_entity_at(scene, i, NULL, &e, NULL, NULL)) continue;
            gcl_scene_ui_button_get(scene, e, NULL, &hb, NULL, 0);
            gcl_scene_ui_image_get(scene, e, NULL, &hi, NULL, 0);
            if (!hb && !hi) d3_count++;
        }
        count = d3_count;
    }
    content_height = (float)count*row_height;
    max_scroll = content_height > content.height
        ? content_height - content.height : 0.0f;
    if (GuiButton(delete_bounds, "-")) {
        size_t total;
        delete_selected_entities(ui, scene, project_file, content, feedback,
                                 feedback_capacity, feedback_until);
        total = gcl_scene_entity_count(scene);
        count = 0;
        for (i = 0; i < total; ++i)
            if (entity_is_3d_node(scene, i, NULL)) count++;
        content_height = (float)count * row_height;
        max_scroll = content_height > content.height
            ? content_height - content.height : 0.0f;
    }
    if (GuiButton(add_bounds, "+")) ui->add_menu_open = 1;

    if (point_inside(content, mouse) && !point_inside(scrollbar, mouse)) {
        ui->tree_scroll -= GetMouseWheelMove()*row_height*2.0f;
    }
    if (ui->tree_scroll < 0.0f) ui->tree_scroll = 0.0f;
    if (ui->tree_scroll > max_scroll) ui->tree_scroll = max_scroll;
    BeginScissorMode((int)content.x, (int)content.y,
                     (int)content.width, (int)content.height);
    if (count == 0) {
        draw_text("No nodes yet", (int)content.x + 9, (int)content.y + 8,
                  18, COLOR_MUTED);
    }
    {
        size_t row_index = 0;
    for (i = 0; i < gcl_scene_entity_count(scene); ++i) {
        const char *stable_id;
        GclEntity entity;
        Rectangle row;
        char label[320];
        int is_visible;
        float y;
        if (!gcl_scene_entity_at(scene, i, &stable_id, &entity, NULL, NULL))
            continue;
        /* 2D node'ları 3D listesinden gizle */
        {
            int hb = 0, hi = 0;
            gcl_scene_ui_button_get(scene, entity, NULL, &hb, NULL, 0);
            gcl_scene_ui_image_get(scene, entity, NULL, &hi, NULL, 0);
            if (hb || hi) continue;
        }
        y = content.y + (float)row_index * row_height - ui->tree_scroll;
        row_index++;
        row = (Rectangle) { content.x, y, content.width, row_height };
        if (y + row.height < content.y || y > content.y + content.height)
            continue;
        is_visible = gcl_scene_entity_visible(scene, entity);
        if (ui_selection_contains(ui, entity))
            DrawRectangleRec(row, COLOR_SELECTED);
        else if (point_inside(row, mouse))
            DrawRectangleRec(row, COLOR_PANEL_HEADER);
        if (!is_visible)
            snprintf(label, sizeof(label), "[Hidden] %s", stable_id);
        else
            snprintf(label, sizeof(label), "%s", stable_id);
        draw_text_fit(label, (int)row.x + 9,
            (int)row.y + (int)((row_height - 18.0f*UI_FONT_SCALE)*0.5f),
            row.width - 18.0f, 18,
            !is_visible ? COLOR_MUTED :
            ui_selection_contains(ui, entity) ? RAYWHITE : COLOR_TEXT);
        if (point_inside(row, mouse) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            int control = control_down();
            int shift = shift_down();
            if (shift) {
                size_t anchor = ui->selection_anchor;
                if (anchor == SIZE_MAX ||
                    !entity_is_3d_node(scene, anchor, NULL))
                    anchor = ui->selected_entity < gcl_scene_entity_count(scene) &&
                             entity_is_3d_node(scene, ui->selected_entity, NULL)
                        ? ui->selected_entity : i;
                if (ui->selection_anchor == SIZE_MAX ||
                    !entity_is_3d_node(scene, ui->selection_anchor, NULL))
                    ui->selection_anchor = anchor;
                if (!ui_selection_set_3d_range(ui, scene, anchor, i, control))
                    set_feedback(feedback, feedback_capacity,
                                 feedback_until,
                                 "Could not allocate scene selection");
            } else if (control) {
                if (ui_selection_remove(ui, entity)) {
                    if (ui->selected_entity == i)
                        ui->selected_entity = SIZE_MAX;
                    ui_selection_sync_primary(ui, scene);
                    if (ui->selected_entity_count == 0)
                        ui->selection_anchor = SIZE_MAX;
                } else {
                    if (!ui_selection_add(ui, entity))
                        set_feedback(feedback, feedback_capacity,
                                     feedback_until,
                                     "Could not allocate scene selection");
                    else
                        ui->selected_entity = i;
                }
                if (ui->selection_anchor == SIZE_MAX)
                    ui->selection_anchor = i;
            } else if (!ui_selection_set_single(ui, scene, i)) {
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "Could not allocate scene selection");
            }
            ui->rename_active = 0;
            ui->camera_dropdown_edit_mode = 0;
        }
    }
    }
    EndScissorMode();
    DrawRectangleLinesEx(content,
        ui->scene_tree_focused ? 2.0f : 1.0f,
        ui->scene_tree_focused ? COLOR_ACCENT : COLOR_BORDER);
    draw_vertical_scrollbar(scrollbar, &ui->tree_scroll, content_height,
                            max_scroll);
}

static int project_relative_asset(const char *project_root,
                                 const char *file_path,
                                 char *out, size_t capacity) {
    size_t root_length;
    const char *relative;
    size_t i;
    if (!project_root || !file_path || !out || capacity == 0) return 0;
    root_length = strlen(project_root);
    if (strncmp(project_root, file_path, root_length) != 0 ||
        (file_path[root_length] != '/' && file_path[root_length] != '\\'))
        return 0;
    relative = file_path + root_length + 1;
    if (strlen(relative) >= capacity) return 0;
    snprintf(out, capacity, "%s", relative);
    for (i = 0; out[i]; ++i)
        if (out[i] == '\\') out[i] = '/';
    return 1;
}

enum {
    PROJECT_ASSET_ALL = 0,
    PROJECT_ASSET_MODEL,
    PROJECT_ASSET_TEXTURE,
    PROJECT_ASSET_HDR,
    PROJECT_ASSET_AUDIO
};

static int project_asset_category_for_path(const char *path) {
    static const char *model_extensions[] = {
        ".obj", ".gltf", ".glb", ".iqm", ".m3d", ".vox", ".ply"
    };
    static const char *texture_extensions[] = {
        ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".qoi", ".dds"
    };
    static const char *audio_extensions[] = {
        ".wav", ".ogg", ".mp3", ".flac", ".xm", ".mod"
    };
    size_t i;
    if (IsFileExtension(path, ".hdr")) return PROJECT_ASSET_HDR;
    for (i = 0; i < sizeof(model_extensions)/sizeof(model_extensions[0]); ++i)
        if (IsFileExtension(path, model_extensions[i]))
            return PROJECT_ASSET_MODEL;
    for (i = 0; i < sizeof(texture_extensions)/sizeof(texture_extensions[0]); ++i)
        if (IsFileExtension(path, texture_extensions[i]))
            return PROJECT_ASSET_TEXTURE;
    for (i = 0; i < sizeof(audio_extensions)/sizeof(audio_extensions[0]); ++i)
        if (IsFileExtension(path, audio_extensions[i]))
            return PROJECT_ASSET_AUDIO;
    return -1;
}

static int project_asset_supported(const char *path) {
    return project_asset_category_for_path(path) >= 0;
}

static int project_asset_matches_filter(const GclEngineUi *ui,
                                        const char *path) {
    int category = project_asset_category_for_path(path);
    return category >= 0 &&
        (ui->project_asset_category == PROJECT_ASSET_ALL ||
         category == ui->project_asset_category);
}

static size_t utf8_character_bytes(unsigned char first_byte) {
    if ((first_byte & 0x80u) == 0) return 1;
    if ((first_byte & 0xe0u) == 0xc0u) return 2;
    if ((first_byte & 0xf0u) == 0xe0u) return 3;
    if ((first_byte & 0xf8u) == 0xf0u) return 4;
    return 1;
}

static float ui_glyph_width(const char *glyph, size_t byte_count,
                            float font_size) {
    char text[5] = { 0 };
    if (byte_count > sizeof(text) - 1) byte_count = sizeof(text) - 1;
    memcpy(text, glyph, byte_count);
    if (UI_FONT.texture.id > 0)
        return MeasureTextEx(UI_FONT, text, font_size, 1.0f).x;
    return (float)MeasureText(text, (int)font_size);
}

static size_t ui_wrapped_line_count(const char *text, float max_width,
                                    int size) {
    const char *cursor = text;
    float font_size = (float)size*UI_FONT_SCALE;
    float line_width = 0.0f;
    size_t lines = 1;
    if (!text || max_width <= 0.0f) return lines;
    while (*cursor) {
        size_t bytes = utf8_character_bytes((unsigned char)*cursor);
        size_t remaining = strlen(cursor);
        if (bytes > remaining) bytes = 1;
        float glyph_width = ui_glyph_width(cursor, bytes, font_size);
        if (line_width > 0.0f && line_width + glyph_width > max_width) {
            lines++;
            line_width = 0.0f;
        }
        line_width += glyph_width;
        cursor += bytes;
    }
    return lines;
}

static float project_asset_row_height(const char *text, float max_width) {
    float line_height = 18.0f*UI_FONT_SCALE + 4.0f;
    float wrapped_height =
        (float)ui_wrapped_line_count(text, max_width, 18)*line_height + 8.0f;
    return fmaxf(tree_row_height(), wrapped_height);
}

static void draw_wrapped_text(const char *text, int x, int y,
                              float max_width, int size, Color color) {
    char line[512];
    size_t line_length = 0;
    size_t line_number = 0;
    const char *cursor = text;
    float font_size = (float)size*UI_FONT_SCALE;
    float line_height = font_size + 4.0f;
    float line_width = 0.0f;
    while (cursor && *cursor) {
        size_t bytes = utf8_character_bytes((unsigned char)*cursor);
        size_t remaining = strlen(cursor);
        if (bytes > remaining) bytes = 1;
        float glyph_width = ui_glyph_width(cursor, bytes, font_size);
        if (line_length > 0 && line_width + glyph_width > max_width) {
            line[line_length] = '\0';
            draw_text(line, x, y + (int)(line_number*line_height), size,
                      color);
            line_number++;
            line_length = 0;
            line_width = 0.0f;
        }
        if (line_length + bytes >= sizeof(line)) break;
        memcpy(line + line_length, cursor, bytes);
        line_length += bytes;
        line_width += glyph_width;
        cursor += bytes;
    }
    if (line_length > 0) {
        line[line_length] = '\0';
        draw_text(line, x, y + (int)(line_number*line_height), size, color);
    }
}

static void draw_text_tooltip(int screen_width, int screen_height) {
    Vector2 mouse;
    float max_width;
    float box_width;
    float box_height;
    float font_size = 16.0f*UI_FONT_SCALE;
    float measured_width;
    size_t lines;
    Rectangle box;
    if (!UI_HOVER_TOOLTIP[0] || screen_width <= 16 || screen_height <= 16)
        return;
    mouse = GetMousePosition();
    max_width = fminf(440.0f, (float)screen_width - 16.0f);
    if (UI_FONT.texture.id > 0)
        measured_width = MeasureTextEx(UI_FONT, UI_HOVER_TOOLTIP, font_size,
                                       1.0f).x;
    else
        measured_width = (float)MeasureText(UI_HOVER_TOOLTIP,
                                            (int)font_size);
    box_width = fminf(max_width, fmaxf(120.0f, measured_width + 16.0f));
    lines = ui_wrapped_line_count(UI_HOVER_TOOLTIP, box_width - 16.0f, 16);
    box_height = (float)lines*(font_size + 4.0f) + 12.0f;
    box.x = mouse.x + 14.0f;
    box.y = mouse.y + 14.0f;
    box.width = box_width;
    box.height = box_height;
    if (box.x + box.width > (float)screen_width - 8.0f)
        box.x = mouse.x - box.width - 12.0f;
    if (box.y + box.height > (float)screen_height - 8.0f)
        box.y = mouse.y - box.height - 12.0f;
    if (box.x < 8.0f) box.x = 8.0f;
    if (box.y < 8.0f) box.y = 8.0f;
    DrawRectangleRec(box, (Color){ 24, 27, 33, 248 });
    DrawRectangleLinesEx(box, 1.0f, COLOR_ACCENT);
    draw_wrapped_text(UI_HOVER_TOOLTIP, (int)box.x + 8, (int)box.y + 6,
                      box.width - 16.0f, 16, COLOR_TEXT);
}

static void draw_project_assets(GclEngineUi *ui, EditorLayout layout) {
    char project_root[4096];
    char assets_directory[8192];
    FilePathList files;
    size_t supported_count = 0;
    size_t total_supported_count = 0;
    float row_height = tree_row_height();
    Rectangle content = {
        layout.assets.x + 7.0f, layout.assets.y + 38.0f,
        layout.assets.width - 30.0f, layout.assets.height - 44.0f
    };
    Rectangle scrollbar = {
        layout.assets.x + layout.assets.width - 14.0f,
        content.y, 10.0f, 0.0f
    };
    float content_height;
    float max_scroll;
    float import_button_height = settings_control_height();
    float category_height = settings_control_height();
    Vector2 mouse = GetMousePosition();
    const char *project_directory_path;
    unsigned int i;
    size_t category_row;
    static const char *category_labels[2][3] = {
        { "All", "Model", "Texture" },
        { "HDR", "Audio", NULL }
    };
    static const int category_ids[2][3] = {
        { PROJECT_ASSET_ALL, PROJECT_ASSET_MODEL, PROJECT_ASSET_TEXTURE },
        { PROJECT_ASSET_HDR, PROJECT_ASSET_AUDIO, -1 }
    };
    Rectangle import_bounds = {
        content.x, content.y, content.width, import_button_height
    };
    if (GuiButton(import_bounds, "Import"))
        ui->import_requested = 1;
    content.y += import_button_height + 6.0f;
    content.height = fmaxf(0.0f, content.height - import_button_height - 6.0f);
    for (category_row = 0; category_row < 2; ++category_row) {
        size_t item_count = category_row == 0 ? 3 : 2;
        size_t item;
        float gap = 4.0f;
        float item_width = (content.width -
            gap*(float)(item_count - 1))/(float)item_count;
        for (item = 0; item < item_count; ++item) {
            int category = category_ids[category_row][item];
            Rectangle bounds = {
                content.x + (item_width + gap)*(float)item,
                content.y + (category_height + 4.0f)*(float)category_row,
                item_width, category_height
            };
            int selected = ui->project_asset_category == category;
            DrawRectangleRec(bounds,
                selected ? COLOR_SELECTED : COLOR_PANEL_HEADER);
            DrawRectangleLinesEx(bounds, 1.0f,
                selected ? COLOR_ACCENT : COLOR_BORDER);
            draw_text_fit(category_labels[category_row][item],
                (int)bounds.x + 3,
                (int)bounds.y + (int)((bounds.height -
                    14.0f*UI_FONT_SCALE)*0.5f),
                bounds.width - 6.0f, 14,
                selected ? RAYWHITE : COLOR_TEXT);
            if (point_inside(bounds, mouse) &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !selected) {
                ui->project_asset_category = category;
                ui->project_scroll = 0.0f;
                ui->selected_asset_path[0] = '\0';
                ui->asset_drag_active = 0;
            }
        }
    }
    content.y += category_height*2.0f + 12.0f;
    content.height = fmaxf(0.0f, content.height -
                           category_height*2.0f - 12.0f);
    scrollbar.y = content.y;
    scrollbar.height = content.height;
    project_directory_path = GetDirectoryPath(ui->project_file);
    if (!project_directory_path ||
        snprintf(project_root, sizeof(project_root), "%s",
                 project_directory_path) >= (int)sizeof(project_root) ||
        snprintf(assets_directory, sizeof(assets_directory), "%s/assets",
                 project_root) >= (int)sizeof(assets_directory)) {
        draw_text_fit("Project assets path is invalid.",
                  (int)content.x + 8, (int)content.y + 8,
                  content.width - 16.0f, 14, COLOR_MUTED);
        return;
    }
    {
        long dir_mtime = GetFileModTime(assets_directory);
        PROJECT_FILES_AGE++;
        if (strcmp(PROJECT_FILES_DIR, assets_directory) != 0 ||
            dir_mtime != PROJECT_FILES_MTIME || PROJECT_FILES_AGE >= 1000000) {
            if (PROJECT_FILES_CACHE.paths)
                UnloadDirectoryFiles(PROJECT_FILES_CACHE);
            PROJECT_FILES_CACHE =
                LoadDirectoryFilesEx(assets_directory, "FILES*", true);
            snprintf(PROJECT_FILES_DIR, sizeof(PROJECT_FILES_DIR), "%s",
                     assets_directory);
            PROJECT_FILES_MTIME = GetFileModTime(assets_directory);
            PROJECT_FILES_AGE = 0;
        }
        files = PROJECT_FILES_CACHE;
    }
    content_height = 0.0f;
    for (i = 0; i < files.count; ++i) {
        char relative[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
        if (project_relative_asset(project_root, files.paths[i], relative,
                                   sizeof(relative)) &&
            project_asset_supported(relative)) {
            total_supported_count++;
            if (project_asset_matches_filter(ui, relative)) {
                const char *filename = GetFileName(relative);
                supported_count++;
                content_height += project_asset_row_height(
                    filename, content.width - 14.0f);
            }
        }
    }
    max_scroll = fmaxf(0.0f, content_height - content.height);
    if (ui->project_scroll > max_scroll) ui->project_scroll = max_scroll;
    if (ui->project_scroll < 0.0f) ui->project_scroll = 0.0f;
    if (point_inside(content, mouse) && !point_inside(scrollbar, mouse)) {
        ui->project_scroll -= GetMouseWheelMove()*row_height*2.0f;
        if (ui->project_scroll < 0.0f) ui->project_scroll = 0.0f;
        if (ui->project_scroll > max_scroll)
            ui->project_scroll = max_scroll;
    }
    if (point_inside(content, mouse) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        ui->asset_drag_active = 0;
    BeginScissorMode((int)content.x, (int)content.y,
                     (int)content.width, (int)content.height);
    if (supported_count == 0) {
        draw_text_fit(total_supported_count
                          ? "No assets in this category."
                          : "Drop files to import.",
                  (int)content.x + 7, (int)content.y + 8,
                  content.width - 14.0f, 16, COLOR_MUTED);
    }
    {
        float row_y = content.y - ui->project_scroll;
        for (i = 0; i < files.count; ++i) {
            char relative[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
            Rectangle row;
            const char *filename;
            if (!project_relative_asset(project_root, files.paths[i], relative,
                                        sizeof(relative)) ||
                !project_asset_matches_filter(ui, relative))
                continue;
            filename = GetFileName(relative);
            row_height = project_asset_row_height(filename,
                                                   content.width - 14.0f);
            row = (Rectangle){ content.x, row_y, content.width, row_height };
            if (row.y + row.height >= content.y &&
                row.y <= content.y + content.height) {
                if (strcmp(ui->selected_asset_path, relative) == 0)
                    DrawRectangleRec(row, COLOR_SELECTED);
                else if (point_inside(row, mouse))
                    DrawRectangleRec(row, COLOR_PANEL_HEADER);
                {
                    size_t lines = ui_wrapped_line_count(
                        filename, row.width - 14.0f, 18);
                    float text_height = (float)lines*
                        (18.0f*UI_FONT_SCALE + 4.0f);
                    draw_wrapped_text(filename, (int)row.x + 7,
                        (int)(row.y + (row.height - text_height)*0.5f),
                        row.width - 14.0f, 18, COLOR_TEXT);
                }
                if (point_inside(row, mouse) &&
                    IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    snprintf(ui->selected_asset_path,
                             sizeof(ui->selected_asset_path), "%s", relative);
                    ui->asset_drag_active = 1;
                }
            }
            row_y += row_height;
        }
    }
    EndScissorMode();
    draw_vertical_scrollbar(scrollbar, &ui->project_scroll, content_height,
                            max_scroll);
    /* files is the shared cache; it is unloaded on refresh/shutdown. */
}

static int save_terrain_component(GclScene *scene, GclEntity entity,
                                  const char *project_file,
                                  const GclTerrain *previous,
                                  const GclTerrain *updated,
                                  char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until);

static int bake_generated_terrain_obj(const char *project_file,
                                      const char *stable_id,
                                      const GclTerrain *terrain,
                                      char *out_asset, size_t out_capacity,
                                      char *error, size_t error_capacity) {
    char root[4096];
    char dir[4200];
    char path[4300];
    char name[256];
    const char *slash;
    FILE *f;
    const int segments = 64;
    const float size = (terrain && isfinite(terrain->size)) ? terrain->size : 50.0f;
    const float height_scale = (terrain && isfinite(terrain->height_scale)) ? terrain->height_scale : 1.0f;
    const int seed = terrain ? terrain->seed : 0;
    int x, z;
    size_t i;

    if (error && error_capacity) error[0] = '\0';
    if (!project_file || !project_file[0] || !out_asset || out_capacity == 0) {
        snprintf(error, error_capacity, "invalid project path");
        return 0;
    }
    slash = strrchr(project_file, '/');
    {
        const char *bslash = strrchr(project_file, '\\');
        if (!slash || (bslash && bslash > slash)) slash = bslash;
    }
    if (!slash) snprintf(root, sizeof(root), ".");
    else {
        size_t len = (size_t)(slash - project_file);
        if (len == 0) len = 1;
        if (len >= sizeof(root)) { snprintf(error, error_capacity, "project path too long"); return 0; }
        memcpy(root, project_file, len);
        root[len] = '\0';
    }

    /* sanitize stable id for filename */
    {
        size_t n = 0;
        const char *src = (stable_id && stable_id[0]) ? stable_id : "terrain";
        for (i = 0; src[i] && n + 1 < sizeof(name); ++i) {
            char c = src[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-')
                name[n++] = c;
            else
                name[n++] = '_';
        }
        if (n == 0) { name[n++] = 't'; name[n++] = 'e'; name[n++] = 'r'; name[n++] = 'r'; name[n++] = 'a'; name[n++] = 'i'; name[n++] = 'n'; }
        name[n] = '\0';
    }

    if (snprintf(dir, sizeof(dir), "%s/assets/generated", root) >= (int)sizeof(dir) ||
        snprintf(path, sizeof(path), "%s/%s.obj", dir, name) >= (int)sizeof(path) ||
        snprintf(out_asset, out_capacity, "assets/generated/%s.obj", name) >= (int)out_capacity) {
        snprintf(error, error_capacity, "terrain bake path is too long");
        return 0;
    }

    if (!DirectoryExists(dir)) {
        char assets_dir[4200];
        snprintf(assets_dir, sizeof(assets_dir), "%s/assets", root);
        if (!DirectoryExists(assets_dir)) MakeDirectory(assets_dir);
        if (!DirectoryExists(dir)) MakeDirectory(dir);
    }
    if (!DirectoryExists(dir)) {
        snprintf(error, error_capacity, "could not create assets/generated directory");
        return 0;
    }

    f = fopen(path, "wb");
    if (!f) {
        snprintf(error, error_capacity, "could not write '%s'", path);
        return 0;
    }

    fprintf(f, "# GCL generated terrain\n");
    /* vertices */
    for (z = 0; z <= segments; ++z) {
        for (x = 0; x <= segments; ++x) {
            float u = (float)x / (float)segments;
            float v = (float)z / (float)segments;
            float px = (u - 0.5f) * size;
            float pz = (v - 0.5f) * size;
            float phase = (float)seed * 0.13f;
            float h = sinf(px * 0.18f + phase) * 1.2f + cosf(pz * 0.22f - phase * 0.7f) * 0.9f +
                      sinf((px + pz) * 0.08f + phase * 0.3f) * 1.6f;
            float dist = sqrtf(px * px + pz * pz);
            float flatten = dist < 4.0f ? (1.0f - dist / 4.0f) : 0.0f;
            h *= (1.0f - flatten);
            h *= height_scale;
            fprintf(f, "v %.6f %.6f %.6f\n", px, h, pz);
        }
    }
    /* texcoords */
    for (z = 0; z <= segments; ++z) {
        for (x = 0; x <= segments; ++x) {
            float u = (float)x / (float)segments;
            float v = (float)z / (float)segments;
            fprintf(f, "vt %.6f %.6f\n", u * 8.0f, 1.0f - v * 8.0f);
        }
    }
    /* normals (simple recompute per-vertex; cheap enough here) */
    for (z = 0; z <= segments; ++z) {
        for (x = 0; x <= segments; ++x) {
            float px = (((float)x / (float)segments) - 0.5f) * size;
            float pz = (((float)z / (float)segments) - 0.5f) * size;
            float eps = size / (float)segments;
            float phase = (float)seed * 0.13f;
            float sx[4] = { px - eps, px + eps, px, px };
            float szv[4] = { pz, pz, pz - eps, pz + eps };
            float sh[4];
            int k;
            for (k = 0; k < 4; ++k) {
                float hh = sinf(sx[k] * 0.18f + phase) * 1.2f +
                           cosf(szv[k] * 0.22f - phase * 0.7f) * 0.9f +
                           sinf((sx[k] + szv[k]) * 0.08f + phase * 0.3f) * 1.6f;
                float dd = sqrtf(sx[k] * sx[k] + szv[k] * szv[k]);
                float fl = dd < 4.0f ? (1.0f - dd / 4.0f) : 0.0f;
                sh[k] = hh * (1.0f - fl) * height_scale;
            }
            {
                float nx = sh[0] - sh[1];
                float ny = 2.0f * eps;
                float nz = sh[2] - sh[3];
                float len = sqrtf(nx*nx + ny*ny + nz*nz);
                if (len < 0.00001f) { nx = 0.0f; ny = 1.0f; nz = 0.0f; len = 1.0f; }
                fprintf(f, "vn %.6f %.6f %.6f\n", nx/len, ny/len, nz/len);
            }
        }
    }
    /* faces */
    for (z = 0; z < segments; ++z) {
        for (x = 0; x < segments; ++x) {
            int i0 = z * (segments + 1) + x + 1;
            int i1 = i0 + 1;
            int i2 = i0 + (segments + 1);
            int i3 = i2 + 1;
            fprintf(f, "f %d/%d/%d %d/%d/%d %d/%d/%d\n", i0,i0,i0, i2,i2,i2, i1,i1,i1);
            fprintf(f, "f %d/%d/%d %d/%d/%d %d/%d/%d\n", i1,i1,i1, i2,i2,i2, i3,i3,i3);
        }
    }

    if (fclose(f) != 0) {
        snprintf(error, error_capacity, "could not finalize '%s'", path);
        return 0;
    }
    return 1;
}

static void draw_inspector(GclEngineUi *ui, GclScene *scene,
                           const char *project_file, Rectangle panel,
                           float scroll,
                           char *feedback, size_t feedback_capacity,
                           double *feedback_until) {
    const char *stable_id;
    const char *asset;
    const GclTransform *transform;
    GclAudioSource audio_source;
    GclTerrain terrain;
    GclWater water;
    GclEntity entity;
    GclEntity player_entity;
    int has_player;
    int has_static_model;
    int has_terrain = 0;
    int has_water = 0;
    int has_audio_source = 0;
    float body_y = panel.y + 80.0f - scroll;
    int camera_dropdown_locked;
    Rectangle camera_dropdown_bounds = { 0 };
    int camera_mode = 0;
    int previous_camera_mode = 0;
    float section_y;
    int i;

    if (ui->scene_mode == UI_SCENE_MODE_2D) {
        /*
         * 2D Inspector — tum olcutler UI_FONT_SCALE bazli metrik fonksiyonlari kullanir.
         * settings_text_height()   = 14 * UI_FONT_SCALE   (kucuk etiket)
         * settings_control_height()= max(40, 18*scale+12) (input/button yuksekligi)
         * settings_heading_advance()= text_height + 14    (bolum basi bosluk)
         * settings_slider_advance() = 64                  (slider satirinin toplam yuksekligi)
         * settings_line_advance()  = text_height + 8      (tek satir metin ilerlemesi)
         */
        float th  = settings_text_height();
        float ch  = settings_control_height();
        float ha  = settings_heading_advance();
        float sa  = settings_slider_advance();
        float la  = settings_line_advance();
        float pad = 14.0f;
        float cw  = panel.width - 18.0f - pad * 2.0f;  /* kontrol genisligi */
        float y   = panel.y + 80.0f - scroll;
        char  error[512];

        /* ---- NODE ---- */
        draw_inspector_section(panel, y, "NODE");
        y += ha + 6.0f;

        if (ui->selected_entity == SIZE_MAX ||
            !gcl_scene_entity_at(scene, ui->selected_entity, &stable_id,
                                 &entity, &transform, &asset)) {
            draw_text("Scene Tree'den bir node sec.",
                      (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
            return;
        }

        /* Ad + Rename */
        {
            float save_w = fmaxf(72.0f, th * 5.0f);
            Rectangle nb = { panel.x + pad, y,
                             cw - save_w - 8.0f, ch };
            Rectangle sb = { nb.x + nb.width + 8.0f, y, save_w, ch };
            if (!ui->rename_active)
                snprintf(ui->rename_text, sizeof(ui->rename_text),
                         "%s", stable_id);
            if (!ui->rename_active &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                point_inside(nb, GetMousePosition()))
                ui->rename_active = 1;
            if (ui->rename_active &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                !point_inside(nb, GetMousePosition()) &&
                !point_inside(sb, GetMousePosition()))
                ui->rename_active = 0;
            GuiTextBox(nb, ui->rename_text,
                       (int)sizeof(ui->rename_text), ui->rename_active);
            if (GuiButton(sb, "Save") ||
                (ui->rename_active && IsKeyPressed(KEY_ENTER)))
                finish_entity_rename(ui, scene, entity, stable_id,
                                     project_file, feedback,
                                     feedback_capacity, feedback_until);
            if (GuiButton((Rectangle){sb.x + save_w + 4.0f, y,
                                      fmaxf(60.0f,th*4.2f), ch},
                          "Cancel"))
                ui->rename_active = 0;
            y += ch + 10.0f;
        }

        /* Visible */
        {
            bool vis  = gcl_scene_entity_visible(scene, entity) != 0;
            bool prev = vis;
            GuiCheckBox((Rectangle){ panel.x + pad, y, ch * 0.8f, ch * 0.8f },
                        "Visible", &vis);
            if (vis != prev) {
                char e2[256];
                if (gcl_scene_entity_visible_set(scene, entity,
                        vis ? 1 : 0, e2, sizeof(e2)))
                    save_scene(scene, project_file, feedback,
                               feedback_capacity, feedback_until);
                else {
                    if (feedback && feedback_capacity)
                        snprintf(feedback, feedback_capacity,
                                 "Visible: %.220s", e2);
                    if (feedback_until) *feedback_until = GetTime() + 5.0;
                }
            }
            y += ch + 10.0f;
        }

        /* ---- bileskenler ---- */
        {
            GclUiButton btn;
            GclUiImage  img;
            int has_btn = 0, has_img = 0;
            gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
            gcl_scene_ui_image_get(scene, entity, &img, &has_img, NULL, 0);

            /* ===================== BUTTON ===================== */
            if (has_btn) {
                GclUiButton upd = btn;
                int changed = 0;
                static const char *anchor_opts =
                    "Top-Left;Top-Center;Top-Right;"
                    "Mid-Left;Mid-Center;Mid-Right;"
                    "Bot-Left;Bot-Center;Bot-Right";

                /* -- TRANSFORM -- */
                draw_inspector_section(panel, y, "BUTTON — TRANSFORM");
                y += ha + 6.0f;

                upd.x = draw_setting_slider(panel, y, "Pos X",
                                            upd.x, -4096.0f, 4096.0f);
                if (upd.x != btn.x) changed = 1;
                y += sa;
                upd.y = draw_setting_slider(panel, y, "Pos Y",
                                            upd.y, -4096.0f, 4096.0f);
                if (upd.y != btn.y) changed = 1;
                y += sa;
                upd.width = draw_setting_slider(panel, y, "Width",
                                                upd.width, 1.0f, 4096.0f);
                if (upd.width != btn.width) changed = 1;
                y += sa;
                upd.height = draw_setting_slider(panel, y, "Height",
                                                 upd.height, 1.0f, 4096.0f);
                if (upd.height != btn.height) changed = 1;
                y += sa;

                /* Anchor */
                draw_text("Anchor", (int)(panel.x + pad), (int)y, 14, COLOR_TEXT);
                y += la;
                {
                    int av = upd.anchor;
                    if (ui->btn_anchor_edit) GuiLock();
                    if (GuiDropdownBox(
                            (Rectangle){ panel.x + pad, y, cw, ch },
                            anchor_opts, &av, ui->btn_anchor_edit))
                        ui->btn_anchor_edit = !ui->btn_anchor_edit;
                    if (ui->btn_anchor_edit) GuiUnlock();
                    if (av != upd.anchor) { upd.anchor = av; changed = 1; }
                }
                y += ch + 12.0f;

                /* -- APPEARANCE -- */
                draw_inspector_section(panel, y, "BUTTON — GORUNUM");
                y += ha + 6.0f;

                /* Label */
                draw_text("Label", (int)(panel.x + pad), (int)y, 14, COLOR_TEXT);
                y += la;
                {
                    static char lbuf[128];
                    static GclEntity lentity = { UINT32_MAX, 0 };
                    Rectangle ltb = { panel.x + pad, y, cw, ch };
                    if (lentity.index != entity.index ||
                        lentity.generation != entity.generation) {
                        snprintf(lbuf, sizeof(lbuf), "%s", btn.text);
                        lentity = entity; ui->ui2d_label_edit = 0;
                    } else if (!ui->ui2d_label_edit &&
                               strcmp(lbuf, btn.text) != 0) {
                        /* Same handle in a different scene: refresh. */
                        snprintf(lbuf, sizeof(lbuf), "%s", btn.text);
                    }
                    if (!ui->ui2d_label_edit && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                        point_inside(ltb, GetMousePosition())) ui->ui2d_label_edit = 1;
                    if (ui->ui2d_label_edit && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                        !point_inside(ltb, GetMousePosition())) ui->ui2d_label_edit = 0;
                    GuiTextBox(ltb, lbuf, (int)sizeof(lbuf), ui->ui2d_label_edit);
                    if (ui->ui2d_label_edit && IsKeyPressed(KEY_ENTER)) {
                        ui->ui2d_label_edit = 0;
                        if (strcmp(lbuf, btn.text) != 0) {
                            snprintf(upd.text, sizeof(upd.text), "%s", lbuf);
                            changed = 1;
                        }
                    }
                    y += ch + 12.0f;
                }

                /* Font Size */
                {
                    float fs = (float)upd.font_size;
                    fs = draw_setting_slider(panel, y, "Font Size",
                                             fs, 4.0f, 256.0f);
                    if ((int)fs != upd.font_size) changed = 1;
                    upd.font_size = (int)fs; y += sa;
                }

                /* -- RENKLER -- */
                draw_inspector_section(panel, y, "BUTTON — RENKLER");
                y += ha + 6.0f;

                #define BTN_COLOR(lbl, pf) { \
                    float r=(float)((pf)&0xFF)/255.f, \
                          g=(float)(((pf)>>8)&0xFF)/255.f, \
                          b=(float)(((pf)>>16)&0xFF)/255.f, \
                          a=(float)(((pf)>>24)&0xFF)/255.f; \
                    r=draw_setting_slider(panel,y,lbl" R",r,0,1);y+=sa; \
                    g=draw_setting_slider(panel,y,lbl" G",g,0,1);y+=sa; \
                    b=draw_setting_slider(panel,y,lbl" B",b,0,1);y+=sa; \
                    a=draw_setting_slider(panel,y,lbl" A",a,0,1);y+=sa; \
                    {unsigned int np= \
                        ((unsigned int)(r*255.f+.5f))| \
                        ((unsigned int)(g*255.f+.5f)<<8)| \
                        ((unsigned int)(b*255.f+.5f)<<16)| \
                        ((unsigned int)(a*255.f+.5f)<<24); \
                     if(np!=(pf)){(pf)=np;changed=1;}} }
                BTN_COLOR("Normal",  upd.normal_color)
                BTN_COLOR("Hover",   upd.hover_color)
                BTN_COLOR("Pressed", upd.pressed_color)
                BTN_COLOR("Metin",   upd.text_color)
                #undef BTN_COLOR
                y += 8.0f;

                if (changed) {
                    if (gcl_scene_ui_button_set(scene, entity, &upd,
                                                error, sizeof(error)))
                        save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until);
                    else {
                        if (feedback && feedback_capacity)
                            snprintf(feedback, feedback_capacity,
                                     "Button: %.220s", error);
                        if (feedback_until) *feedback_until = GetTime()+5.0;
                    }
                }

                /* Remove button component */
                {
                    draw_text("Script/scene baglamak icin: Signals sekmesini kullan.",
                              (int)(panel.x + pad), (int)y, 12, COLOR_MUTED);
                    y += 16.0f;
                    float bw = fmaxf(120.0f, th * 8.0f);
                    if (GuiButton((Rectangle){ panel.x + pad, y, bw, ch }, "Remove Button")) {
                        if (gcl_scene_ui_button_remove(scene, entity, error, sizeof(error)))
                            save_scene(scene, project_file, feedback,
                                       feedback_capacity, feedback_until);
                        else {
                            if (feedback && feedback_capacity)
                                snprintf(feedback, feedback_capacity,
                                         "Button remove: %.220s", error);
                            if (feedback_until) *feedback_until = GetTime() + 5.0;
                        }
                    }
                    y += ch + 14.0f;
                }
            }

            /* ===================== IMAGE ===================== */
            if (has_img) {
                GclUiImage upd = img;
                int changed = 0;
                static const char *anchor_opts =
                    "Top-Left;Top-Center;Top-Right;"
                    "Mid-Left;Mid-Center;Mid-Right;"
                    "Bot-Left;Bot-Center;Bot-Right";

                draw_inspector_section(panel, y, "IMAGE — TRANSFORM");
                y += ha + 6.0f;

                upd.x = draw_setting_slider(panel, y, "Pos X",
                                            upd.x, -4096.0f, 4096.0f);
                if (upd.x != img.x) changed = 1;
                y += sa;
                upd.y = draw_setting_slider(panel, y, "Pos Y",
                                            upd.y, -4096.0f, 4096.0f);
                if (upd.y != img.y) changed = 1;
                y += sa;
                upd.width = draw_setting_slider(panel, y, "Width",
                                                upd.width, 1.0f, 4096.0f);
                if (upd.width != img.width) changed = 1;
                y += sa;
                upd.height = draw_setting_slider(panel, y, "Height",
                                                 upd.height, 1.0f, 4096.0f);
                if (upd.height != img.height) changed = 1;
                y += sa;
                upd.scale = draw_setting_slider(panel, y, "Scale",
                                                upd.scale, 0.01f, 32.0f);
                if (upd.scale != img.scale) changed = 1;
                y += sa;

                /* Anchor */
                draw_text("Anchor", (int)(panel.x + pad), (int)y, 14, COLOR_TEXT);
                y += la;
                {
                    int av = upd.anchor;
                    if (ui->img_anchor_edit) GuiLock();
                    if (GuiDropdownBox(
                            (Rectangle){ panel.x + pad, y, cw, ch },
                            anchor_opts, &av, ui->img_anchor_edit))
                        ui->img_anchor_edit = !ui->img_anchor_edit;
                    if (ui->img_anchor_edit) GuiUnlock();
                    if (av != upd.anchor) { upd.anchor = av; changed = 1; }
                    y += ch + 12.0f;
                }

                draw_inspector_section(panel, y, "IMAGE — GORUNUM");
                y += ha + 6.0f;

                /* Texture */
                draw_text("Texture", (int)(panel.x + pad), (int)y, 14, COLOR_TEXT);
                y += la;
                draw_text_fit(img.asset[0] ? img.asset : "(yok)",
                              (int)(panel.x + pad), (int)y,
                              cw - 86.0f, 12, COLOR_MUTED);
                {
                    float bw2 = fmaxf(70.0f, th * 4.5f);
                    if (GuiButton((Rectangle){ panel.x + pad + cw - bw2,
                                               y, bw2, ch * 0.85f },
                                  "Sec")) {
                        if (ui->selected_asset_path[0] &&
                            strncmp(ui->selected_asset_path,"assets/",7)==0) {
                            snprintf(upd.asset, sizeof(upd.asset),
                                     "%s", ui->selected_asset_path);
                            changed = 1;
                        } else {
                            if (feedback && feedback_capacity)
                                snprintf(feedback, feedback_capacity,
                                     "Project Explorer'dan texture sec");
                            if (feedback_until)
                                *feedback_until = GetTime() + 4.0;
                        }
                    }
                    if (img.asset[0] &&
                        GuiButton((Rectangle){ panel.x + pad + cw - bw2,
                                               y + ch * 0.9f, bw2, ch * 0.85f },
                                  "Temizle")) {
                        upd.asset[0] = '\0'; changed = 1;
                    }
                }
                y += la + ch * 2.0f;

                /* Tint */
                {
                    float r=(float)( upd.tint     &0xFF)/255.f,
                          g=(float)((upd.tint>> 8)&0xFF)/255.f,
                          b=(float)((upd.tint>>16)&0xFF)/255.f,
                          a=(float)((upd.tint>>24)&0xFF)/255.f;
                    r=draw_setting_slider(panel,y,"Tint R",r,0,1);y+=sa;
                    g=draw_setting_slider(panel,y,"Tint G",g,0,1);y+=sa;
                    b=draw_setting_slider(panel,y,"Tint B",b,0,1);y+=sa;
                    a=draw_setting_slider(panel,y,"Tint A",a,0,1);y+=sa;
                    {unsigned int np=
                        ((unsigned int)(r*255.f+.5f))|
                        ((unsigned int)(g*255.f+.5f)<<8)|
                        ((unsigned int)(b*255.f+.5f)<<16)|
                        ((unsigned int)(a*255.f+.5f)<<24);
                     if(np!=upd.tint){upd.tint=np;changed=1;}}
                }
                y += 8.0f;

                if (changed) {
                    if (gcl_scene_ui_image_set(scene, entity, &upd,
                                               error, sizeof(error)))
                        save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until);
                    else {
                        if (feedback && feedback_capacity)
                            snprintf(feedback, feedback_capacity,
                                     "Image: %.220s", error);
                        if (feedback_until) *feedback_until = GetTime()+5.0;
                    }
                }
            }

            if (!has_btn && !has_img) {
                draw_text("Bu node'da 2D component yok.",
                          (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
                y += la;
                draw_text("'+' ile Button veya Image ekle.",
                          (int)(panel.x + pad), (int)y, 12, COLOR_MUTED);
            }
        }
        return;
    }


    if (ui->selected_entity == SIZE_MAX ||
        !gcl_scene_entity_at(scene, ui->selected_entity, &stable_id, &entity,
                             &transform, &asset)) {
        draw_inspector_section(panel, body_y, "NODE");
        draw_text("Select or create a node", (int)panel.x + 14,
                  (int)body_y + 42, 14, RAYWHITE);
        return;
    }

    has_static_model = asset != NULL;
    if (!gcl_scene_terrain_get(scene, entity, &terrain, &has_terrain,
                               NULL, 0))
        has_terrain = 0;
    if (!gcl_scene_audio_source_get(scene, entity, &audio_source,
                                    &has_audio_source, NULL, 0))
        has_audio_source = 0;
    if (!gcl_scene_water_get(scene, entity, &water, &has_water, NULL, 0))
        has_water = 0;
    has_player = gcl_scene_fps_player_component_find(scene, &player_entity,
                                                      NULL) &&
        player_entity.index == entity.index &&
        player_entity.generation == entity.generation;
    if (!has_player) ui->camera_dropdown_edit_mode = 0;
    camera_dropdown_locked = has_player &&
        ui->camera_dropdown_edit_mode != 0;
    if (camera_dropdown_locked) GuiLock();
    if (!ui->rename_active)
        snprintf(ui->rename_text, sizeof(ui->rename_text), "%s", stable_id);
    draw_inspector_section(panel, body_y, "NODE");
    {
        const float button_width = 112.0f;
        const float button_gap = 8.0f;
        Rectangle name_bounds = {
            panel.x + 14.0f, body_y + 56.0f,
            panel.width - 28.0f - button_width*2.0f - button_gap*2.0f,
            40.0f
        };
        Rectangle save_bounds = {
            name_bounds.x + name_bounds.width + button_gap,
            name_bounds.y, button_width, 40.0f
        };
        Rectangle cancel_bounds = {
            save_bounds.x + button_width + button_gap,
            name_bounds.y, button_width, 40.0f
        };
        draw_text("Name", (int)panel.x + 14, (int)body_y + 32, 14,
                  RAYWHITE);
        if (!ui->rename_active &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            point_inside(name_bounds, GetMousePosition()))
            ui->rename_active = 1;
        GuiTextBox(name_bounds, ui->rename_text,
                   (int)sizeof(ui->rename_text), ui->rename_active != 0);
        if (GuiButton(save_bounds, "Save") ||
            (ui->rename_active && IsKeyPressed(KEY_ENTER)))
            finish_entity_rename(ui, scene, entity, stable_id, project_file,
                                 feedback, feedback_capacity, feedback_until);
        if (GuiButton(cancel_bounds, "Cancel")) ui->rename_active = 0;
    }

    {
        bool visible = gcl_scene_entity_visible(scene, entity) != 0;
        bool previous = visible;
        GuiCheckBox((Rectangle){ panel.x + 14.0f, body_y + 102.0f,
                                 40.0f, 40.0f },
                    "Visible", &visible);
        if (visible != previous) {
            char error[512];
            if (!gcl_scene_entity_visible_set(scene, entity, visible,
                                              error, sizeof(error))) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "Visibility: %.220s", error);
                if (feedback_until) *feedback_until = GetTime() + 5.0;
            } else if (!save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until)) {
                if (!gcl_scene_entity_visible_set(scene, entity,
                        previous ? 1 : 0, error, sizeof(error))) {
                    fprintf(stderr,
                            "gcl-engine: failed to roll back visibility: %s\n",
                            error);
                    if (feedback && feedback_capacity)
                        snprintf(feedback, feedback_capacity,
                                 "Visibility rollback failed: %.190s", error);
                    if (feedback_until) *feedback_until = GetTime() + 5.0;
                }
            }
        }
    }

    section_y = body_y + 162.0f;
    if (has_player) {
        bool checked = gcl_scene_fps_player_enabled(scene, entity) != 0;
        bool previous = checked;
        Rectangle checkbox = { panel.x + 14.0f, section_y + 31.0f,
                               40.0f, 40.0f };
        draw_inspector_section(panel, section_y, "FPS PLAYER");
        GuiCheckBox(checkbox, "FPS Player Enabled", &checked);
        if (checked != previous) {
            char error[512];
            if (!gcl_scene_fps_player_enabled_set(
                    scene, entity, checked ? 1 : 0, error, sizeof(error))) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity, "FPS Player: %.220s",
                             error);
                if (feedback_until) *feedback_until = GetTime() + 5.0;
            } else if (!save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until)) {
                gcl_scene_fps_player_enabled_set(
                    scene, entity, previous ? 1 : 0, NULL, 0);
            }
        }
        draw_text("Camera", (int)panel.x + 14, (int)section_y + 80, 14,
                  RAYWHITE);
        camera_mode = gcl_scene_fps_player_camera_get(scene, entity);
        previous_camera_mode = camera_mode;
        camera_dropdown_bounds = (Rectangle){ panel.x + 112.0f,
            section_y + 108.0f, panel.width - 126.0f, 40.0f };
        {
            GclFpsPlayerSettings settings,previous_settings;
            float y=section_y+154.0f;
            gcl_scene_fps_player_settings_get(scene,entity,&settings);
            previous_settings=settings;
            draw_water_slider(panel,y,"Walk speed",&settings.walk_speed,0,30);y+=40;
            draw_water_slider(panel,y,"Sprint speed",&settings.sprint_speed,0,40);y+=40;
            draw_water_slider(panel,y,"Crouch speed",&settings.crouch_speed,0,20);y+=40;
            draw_water_slider(panel,y,"Jump speed",&settings.jump_speed,0,30);y+=40;
            draw_water_slider(panel,y,"Gravity",&settings.gravity,0,40);y+=40;
            draw_water_slider(panel,y,"Height",&settings.height,0.5f,4.0f);
            if(settings.walk_speed!=previous_settings.walk_speed||
               settings.sprint_speed!=previous_settings.sprint_speed||
               settings.crouch_speed!=previous_settings.crouch_speed||
               settings.jump_speed!=previous_settings.jump_speed||
               settings.gravity!=previous_settings.gravity||
               settings.height!=previous_settings.height){
                char error[512];
                if(!gcl_scene_fps_player_settings_set(scene,entity,&settings,
                                                       error,sizeof(error))){
                    set_feedback(feedback,feedback_capacity,feedback_until,error);
                }else if(!save_scene(scene,project_file,feedback,
                                     feedback_capacity,feedback_until)){
                    gcl_scene_fps_player_settings_set(scene,entity,
                        &previous_settings,NULL,0);
                }
            }
        }
        section_y += fps_player_section_height();
    }

    if (has_static_model) {
        char asset_label[48];
        draw_inspector_section(panel, section_y, "STATIC MODEL");
        draw_text("Asset", (int)panel.x + 14, (int)section_y + 36, 14,
                  RAYWHITE);
        snprintf(asset_label, sizeof(asset_label), "%.40s", asset);
        DrawRectangle((int)panel.x + 14, (int)section_y + 60,
                      (int)panel.width - 28,
                      (int)(14.0f*UI_FONT_SCALE + 8.0f), COLOR_PANEL_HEADER);
        draw_text_fit(asset_label, (int)panel.x + 22,
            (int)section_y + 64, panel.width - 44.0f, 14, COLOR_TEXT);
        section_y += static_model_section_height();
    }
    if (has_terrain) {
        float button_gap = 8.0f;
        float button_width = (panel.width - 28.0f - button_gap)*0.5f;
        Rectangle generate_bounds = {
            panel.x + 14.0f, section_y + 38.0f, button_width, 38.0f
        };
        Rectangle obj_bounds = {
            generate_bounds.x + button_width + button_gap,
            generate_bounds.y, button_width, 38.0f
        };
        Rectangle assign_bounds = {
            panel.x + 14.0f, section_y + 108.0f,
            panel.width - 28.0f, 38.0f
        };
        draw_inspector_section(panel, section_y, "TERRAIN SOURCE");
        DrawRectangleRec(generate_bounds,
            terrain.source == GCL_TERRAIN_SOURCE_GENERATE
                ? COLOR_SELECTED : COLOR_PANEL_HEADER);
        DrawRectangleLinesEx(generate_bounds, 1.0f,
            terrain.source == GCL_TERRAIN_SOURCE_GENERATE
                ? COLOR_ACCENT : COLOR_BORDER);
        draw_text_fit("Generate", (int)generate_bounds.x + 5,
            (int)generate_bounds.y + 8, generate_bounds.width - 10.0f,
            14, COLOR_TEXT);
        DrawRectangleRec(obj_bounds,
            terrain.source == GCL_TERRAIN_SOURCE_OBJ
                ? COLOR_SELECTED : COLOR_PANEL_HEADER);
        DrawRectangleLinesEx(obj_bounds, 1.0f,
            terrain.source == GCL_TERRAIN_SOURCE_OBJ
                ? COLOR_ACCENT : COLOR_BORDER);
        draw_text_fit("From OBJ", (int)obj_bounds.x + 5,
            (int)obj_bounds.y + 8, obj_bounds.width - 10.0f,
            14, COLOR_TEXT);
        if (point_inside(generate_bounds, GetMousePosition()) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            terrain.source != GCL_TERRAIN_SOURCE_GENERATE) {
            GclTerrain updated = terrain;
            updated.source = GCL_TERRAIN_SOURCE_GENERATE;
            updated.source_obj[0] = '\0';
            if (save_terrain_component(scene, entity, project_file, &terrain,
                    &updated, feedback, feedback_capacity, feedback_until)) {
                terrain = updated;
                ui->scene_assets_changed = 1;
            }
        } else if (point_inside(obj_bounds, GetMousePosition()) &&
                   IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                   terrain.source != GCL_TERRAIN_SOURCE_OBJ) {
            GclTerrain updated = terrain;
            updated.source = GCL_TERRAIN_SOURCE_OBJ;
            updated.source_obj[0] = '\0';
            if (save_terrain_component(scene, entity, project_file, &terrain,
                    &updated, feedback, feedback_capacity, feedback_until)) {
                terrain = updated;
                ui->scene_assets_changed = 1;
            }
        }
        if (terrain.source == GCL_TERRAIN_SOURCE_GENERATE) {
            char info[128];
            Rectangle size_down = { panel.x + 14.0f, section_y + 82.0f, 32.0f, 28.0f };
            Rectangle size_up = { panel.x + panel.width - 46.0f, section_y + 82.0f, 32.0f, 28.0f };
            Rectangle h_down = { panel.x + 14.0f, section_y + 116.0f, 32.0f, 28.0f };
            Rectangle h_up = { panel.x + panel.width - 46.0f, section_y + 116.0f, 32.0f, 28.0f };
            Rectangle seed_down = { panel.x + 14.0f, section_y + 150.0f, 32.0f, 28.0f };
            Rectangle seed_up = { panel.x + panel.width - 46.0f, section_y + 150.0f, 32.0f, 28.0f };
            Rectangle bake_bounds = { panel.x + 14.0f, section_y + 188.0f, (panel.width - 36.0f) * 0.5f, 32.0f };
            Rectangle rand_bounds = { bake_bounds.x + bake_bounds.width + 8.0f, section_y + 188.0f, (panel.width - 36.0f) * 0.5f, 32.0f };

            snprintf(info, sizeof(info), "Size: %.0f", terrain.size);
            draw_text_fit(info, (int)panel.x + 54, (int)section_y + 88, panel.width - 108.0f, 13, COLOR_TEXT);
            if (GuiButton(size_down, "-")) {
                GclTerrain updated = terrain;
                updated.size = fmaxf(10.0f, updated.size - 10.0f);
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }
            if (GuiButton(size_up, "+")) {
                GclTerrain updated = terrain;
                updated.size = fminf(200.0f, updated.size + 10.0f);
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }

            snprintf(info, sizeof(info), "Height: %.2f", terrain.height_scale);
            draw_text_fit(info, (int)panel.x + 54, (int)section_y + 122, panel.width - 108.0f, 13, COLOR_TEXT);
            if (GuiButton(h_down, "-")) {
                GclTerrain updated = terrain;
                updated.height_scale = fmaxf(0.0f, updated.height_scale - 0.25f);
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }
            if (GuiButton(h_up, "+")) {
                GclTerrain updated = terrain;
                updated.height_scale = fminf(10.0f, updated.height_scale + 0.25f);
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }

            snprintf(info, sizeof(info), "Seed: %d", terrain.seed);
            draw_text_fit(info, (int)panel.x + 54, (int)section_y + 156, panel.width - 108.0f, 13, COLOR_TEXT);
            if (GuiButton(seed_down, "-")) {
                GclTerrain updated = terrain;
                updated.seed -= 1;
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }
            if (GuiButton(seed_up, "+")) {
                GclTerrain updated = terrain;
                updated.seed += 1;
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }

            if (GuiButton(rand_bounds, "Randomize")) {
                GclTerrain updated = terrain;
                updated.seed = GetRandomValue(-100000, 100000);
                if (save_terrain_component(scene, entity, project_file, &terrain, &updated, feedback, feedback_capacity, feedback_until)) {
                    terrain = updated; ui->scene_assets_changed = 1;
                }
            }

            if (GuiButton(bake_bounds, "Bake to OBJ")) {
                GclTerrain updated = terrain;
                char bake_error[256];
                if (bake_generated_terrain_obj(project_file, stable_id,
                        &terrain,
                        updated.source_obj, sizeof(updated.source_obj),
                        bake_error, sizeof(bake_error))) {
                    updated.source = GCL_TERRAIN_SOURCE_OBJ;
                    if (save_terrain_component(scene, entity, project_file,
                            &terrain, &updated, feedback,
                            feedback_capacity, feedback_until)) {
                        terrain = updated;
                        ui->scene_assets_changed = 1;
                        set_feedback(feedback, feedback_capacity,
                                     feedback_until,
                                     "Terrain baked to assets/generated");
                    }
                } else {
                    set_feedback(feedback, feedback_capacity, feedback_until,
                                 bake_error[0] ? bake_error
                                               : "Terrain bake failed");
                }
            }
        } else {
            draw_text_fit(terrain.source_obj[0]
                    ? terrain.source_obj : "Select an OBJ asset in Project Explorer",
                (int)panel.x + 14, (int)section_y + 82,
                panel.width - 28.0f, 13, COLOR_MUTED);
            if (GuiButton(assign_bounds, "Use Selected OBJ")) {
                if (!ui->selected_asset_path[0] ||
                    !IsFileExtension(ui->selected_asset_path, ".obj")) {
                    set_feedback(feedback, feedback_capacity,
                                 feedback_until,
                                 "Select an OBJ asset in Project Explorer first");
                } else {
                    GclTerrain updated = terrain;
                    if (strlen(ui->selected_asset_path) >=
                        sizeof(updated.source_obj)) {
                        set_feedback(feedback, feedback_capacity,
                                     feedback_until,
                                     "Terrain OBJ path is too long");
                    } else {
                        updated.source = GCL_TERRAIN_SOURCE_OBJ;
                        snprintf(updated.source_obj,
                                 sizeof(updated.source_obj), "%s",
                                 ui->selected_asset_path);
                        if (save_terrain_component(scene, entity,
                                project_file, &terrain, &updated, feedback,
                                feedback_capacity, feedback_until)) {
                            terrain = updated;
                            ui->scene_assets_changed = 1;
                        }
                    }
                }
            }
        }
        section_y += terrain_source_section_height();
    }
    if (has_static_model || has_terrain || has_water)
        section_y = draw_mesh_material_controls(
            ui, scene, entity, project_file, panel, section_y, feedback,
            feedback_capacity, feedback_until);
    if (has_water) {
        GclWater previous=water;
        bool physics=water.physics_enabled!=0;
        draw_inspector_section(panel,section_y,"WATER SHADER");
        draw_text_fit(water.asset[0]?water.asset:"No mesh assigned",
                      (int)panel.x+14,(int)section_y+31,
                      panel.width-28.0f,12,COLOR_TEXT);
        if(GuiButton((Rectangle){panel.x+14.0f,section_y+52.0f,
                                  panel.width-28.0f,32.0f},"Use Selected OBJ")){
            if(!ui->selected_asset_path[0]||
               !IsFileExtension(ui->selected_asset_path,".obj")){
                set_feedback(feedback,feedback_capacity,feedback_until,
                             "Select a water OBJ asset in Project Explorer");
            }else if(strlen(ui->selected_asset_path)>=sizeof(water.asset)){
                set_feedback(feedback,feedback_capacity,feedback_until,
                             "Water OBJ path is too long");
            }else snprintf(water.asset,sizeof(water.asset),"%s",ui->selected_asset_path);
        }
        section_y+=91.0f;
        draw_water_slider(panel,section_y,"Alpha",&water.alpha,0.0f,1.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Reflection",&water.reflection,0.0f,1.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Refraction",&water.refraction,0.0f,1.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Fresnel",&water.fresnel,0.5f,8.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Wave strength",&water.wave_strength,0.0f,4.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Wave speed",&water.wave_speed,0.0f,8.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Wave scale",&water.wave_scale,0.05f,8.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Foam",&water.foam,0.0f,1.0f);section_y+=40;
        draw_inspector_section(panel,section_y,"WATER PHYSICS");
        GuiCheckBox((Rectangle){panel.x+14.0f,section_y+34.0f,40.0f,28.0f},
                    "Enable water physics",&physics);
        water.physics_enabled=physics?1:0;section_y+=65.0f;
        draw_water_slider(panel,section_y,"Density",&water.density,0.1f,5.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Buoyancy",&water.buoyancy,0.0f,3.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Drag",&water.drag,0.0f,12.0f);section_y+=40;
        draw_water_slider(panel,section_y,"Swim speed",&water.swim_speed,0.0f,20.0f);section_y+=40;
        if(memcmp(&water,&previous,sizeof(water))!=0){
            char error[512];
            if(!gcl_scene_water_set(scene,entity,&water,error,sizeof(error))){
                set_feedback(feedback,feedback_capacity,feedback_until,error);
            }else if(!save_scene(scene,project_file,feedback,feedback_capacity,feedback_until)){
                gcl_scene_water_set(scene,entity,&previous,NULL,0);
            }else ui->scene_assets_changed=1;
        }
    }
    if (has_audio_source) {
        GclAudioSource previous = audio_source;
        bool loop = audio_source.loop != 0;
        draw_inspector_section(panel, section_y, "AUDIO SOURCE");
        draw_text_fit(audio_source.asset, (int)panel.x + 14,
                  (int)section_y + 34, panel.width - 28.0f, 14, COLOR_TEXT);
        draw_text("Volume", (int)panel.x + 14,
                  (int)section_y + 58, 14, COLOR_TEXT);
        GuiSlider((Rectangle){ panel.x + 92.0f, section_y + 52.0f,
                               panel.width - 112.0f, 24.0f },
                  NULL, NULL, &audio_source.volume, 0.0f, 1.0f);
        GuiCheckBox((Rectangle){ panel.x + 14.0f, section_y + 82.0f,
                                 40.0f, settings_control_height() },
                    "Loop", &loop);
        audio_source.loop = loop ? 1 : 0;
        if (audio_source.volume != previous.volume ||
            audio_source.loop != previous.loop) {
            char error[512];
            if (!gcl_scene_audio_source_set(scene, entity, &audio_source,
                                             error, sizeof(error))) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "Audio source: %.200s", error);
                if (feedback_until) *feedback_until = GetTime() + 5.0;
            } else if (!save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until)) {
                if (!gcl_scene_audio_source_set(scene, entity, &previous,
                                                error, sizeof(error))) {
                    fprintf(stderr,
                        "gcl-engine: failed to roll back audio source: %s\n",
                        error);
                }
            }
        }
        section_y += audio_source_section_height();
    }

    draw_inspector_section(panel, section_y, "TRANSFORM");
    if (GuiButton((Rectangle){panel.x+panel.width-80.0f,section_y+3.0f,
                              66.0f,21.0f},"Reset")) {
        GclTransform previous=*transform;
        GclTransform reset={{0,0,0},{0,0,0},{1,1,1}};
        if(!gcl_scene_transform_set(scene,entity,&reset)){
            set_feedback(feedback,feedback_capacity,feedback_until,
                         "Could not reset object transform");
        }else if(!save_scene(scene,project_file,feedback,feedback_capacity,
                             feedback_until)){
            gcl_scene_transform_set(scene,entity,&previous);
        }else ui->active_transform_field=-1;
    }
    for (i = 0; i < 3; ++i) {
        static const char *section_names[3] = { "Position", "Rotation", "Scale" };
        static const char *axis_names[3] = { "X", "Y", "Z" };
        static const Color axis_colors[3] = {
            { 126, 54, 60, 255 },
            { 47, 105, 70, 255 },
            { 44, 82, 130, 255 }
        };
        int axis;
        float row_y = body_y + inspector_transform_start(
            has_static_model, has_terrain, has_player, has_audio_source,
            has_water) +
            34.0f + (float)i*112.0f;
        Rectangle row_header = {
            panel.x + 10.0f, row_y, panel.width - 20.0f, 25.0f
        };
        DrawRectangleRec(row_header, COLOR_PANEL_HEADER);
        draw_text(section_names[i], (int)row_header.x + 8,
                  (int)row_header.y + 5, 11, COLOR_TEXT);
        for (axis = 0; axis < 3; ++axis) {
            int field = i*3 + axis;
            Rectangle bounds = transform_field_bounds(panel, scroll, field,
                                                       has_static_model,
                                                       has_terrain,
                                                       has_player,
                                                       has_audio_source,
                                                       has_water);
            GclTransform current = *transform;
            float value = *transform_field(&current, field);
            char text[32];
            {
                Rectangle axis_badge = {
                    bounds.x + bounds.width*0.5f - 16.0f,
                    bounds.y - 26.0f, 32.0f, 22.0f
                };
                DrawRectangleRounded(axis_badge, 0.18f, 4,
                                     axis_colors[axis]);
                draw_text(axis_names[axis],
                          (int)(axis_badge.x + 12.0f),
                          (int)axis_badge.y + 2, 12, RAYWHITE);
            }
            if (ui->active_transform_field != field &&
                !camera_dropdown_locked &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                point_inside(bounds, GetMousePosition())) {
                ui->active_transform_field = field;
                ui->transform_value = value;
                snprintf(ui->transform_text, sizeof(ui->transform_text),
                             "%.2f", value);
            }
            if (ui->active_transform_field == field) {
                GuiValueBoxFloat(bounds, NULL, ui->transform_text,
                                 &ui->transform_value, true);
            } else {
                snprintf(text, sizeof(text), "%.2f", value);
                GuiValueBoxFloat(bounds, NULL, text, &value, false);
            }
        }
    }
    if (camera_dropdown_locked) GuiUnlock();
    if (has_player) {
        if (GuiDropdownBox(camera_dropdown_bounds,
                "Default Camera;FPS Camera;Action Camera 3D", &camera_mode,
                ui->camera_dropdown_edit_mode != 0))
            ui->camera_dropdown_edit_mode =
                !ui->camera_dropdown_edit_mode;
        if (camera_mode != previous_camera_mode) {
            char error[512];
            if (!gcl_scene_fps_player_camera_set(
                    scene, entity, camera_mode, error, sizeof(error))) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "Camera: %.220s", error);
                if (feedback_until) *feedback_until = GetTime() + 5.0;
            } else if (!save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until)) {
                gcl_scene_fps_player_camera_set(scene, entity,
                    previous_camera_mode, NULL, 0);
            }
        }
    }
}

static int save_selected_position(GclScene *scene, GclEntity entity,
                                  const GclTransform *current, Vector3 position,
                                  const char *project_file, char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until) {
    GclTransform previous = *current;
    GclTransform updated = previous;
    updated.position[0] = position.x;
    updated.position[1] = position.y;
    updated.position[2] = position.z;
    if (!gcl_scene_transform_set(scene, entity, &updated)) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Could not move selected node");
        return 0;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        if (!gcl_scene_transform_set(scene, entity, &previous)) {
            fprintf(stderr, "gcl-engine: failed to roll back snap transform\n");
            set_feedback(feedback, feedback_capacity, feedback_until,
                         "Snap save failed and Transform rollback failed");
        }
        return 0;
    }
    return 1;
}

static void create_primitive_entity(GclEngineUi *ui, GclScene *scene,
                                   const char *project_file,
                                   const char *name, const char *asset,
                                   Vector3 position, float tree_height,
                                   char *feedback, size_t feedback_capacity,
                                   double *feedback_until) {
    unsigned int suffix;
    char stable_id[64];
    GclTransform transform = {
        { position.x, position.y, position.z },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclEntity created;
    char error[512];

    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "%s", name);
        else snprintf(stable_id, sizeof(stable_id), "%s%u", name, suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &created)) break;
    }
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, asset,
            &created, error, sizeof(error))) {
        if (suffix == 1000000)
            snprintf(error, sizeof(error), "no free object name");
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Add %s failed: %.190s",
                     name, error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        return;
    }
    if (!ui_selection_set_single(ui, scene,
                                 gcl_scene_entity_count(scene) - 1))
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Object added, but selection could not be updated");
    ui->tree_scroll = fmaxf(0.0f,
        (float)gcl_scene_entity_count(scene)*tree_row_height() - tree_height);
    ui->rename_active = 0;
    {
        char message[96];
        snprintf(message, sizeof(message), "Added %s", name);
        set_feedback(feedback, feedback_capacity, feedback_until, message);
    }
}

static int create_terrain_entity(GclEngineUi *ui, GclScene *scene,
                                 const char *project_file, Vector3 position,
                                 float tree_height, char *feedback,
                                 size_t feedback_capacity,
                                 double *feedback_until) {
    unsigned int suffix;
    char stable_id[64];
    GclTerrain terrain = { 0 };
    GclTransform transform = {
        { position.x, position.y, position.z },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclEntity created;
    char error[512];
    terrain.source = GCL_TERRAIN_SOURCE_GENERATE;
    terrain.size = 50.0f;
    terrain.height_scale = 1.0f;
    terrain.seed = 0;
    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "Terrain");
        else snprintf(stable_id, sizeof(stable_id), "Terrain %u", suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &created)) break;
    }
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, NULL,
                                 &created, error, sizeof(error)) ||
        !gcl_scene_terrain_set(scene, created, &terrain,
                               error, sizeof(error))) {
        if (suffix == 1000000)
            snprintf(error, sizeof(error), "no free Terrain name");
        else if (gcl_scene_entity_find(scene, stable_id, &created))
            gcl_scene_entity_destroy(scene, created, NULL, 0);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity,
                     "Add terrain failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return 0;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        return 0;
    }
    if (!ui_selection_set_single(ui, scene,
                                 gcl_scene_entity_count(scene) - 1)) {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Terrain added, but selection could not be updated");
    } else {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Added Terrain");
    }
    ui->tree_scroll = fmaxf(0.0f,
        (float)gcl_scene_entity_count(scene)*tree_row_height() - tree_height);
    ui->rename_active = 0;
    return 1;
}

static int create_water_entity(GclEngineUi *ui,GclScene *scene,
                               const char *project_file,Vector3 position,
                               float tree_height,char *feedback,
                               size_t feedback_capacity,double *feedback_until) {
    unsigned int suffix;char stable_id[64],error[512];GclEntity created;
    GclWater water={0};
    GclTransform transform={{position.x,position.y,position.z},{0,0,0},{1,1,1}};
    water.alpha=.5f;water.reflection=.5f;water.refraction=.2f;water.fresnel=.5f;
    water.wave_strength=1.0f;water.wave_speed=1.0f;water.wave_scale=1.0f;water.foam=.15f;
    water.physics_enabled=1;water.density=1.0f;water.buoyancy=1.05f;
    water.drag=2.5f;water.swim_speed=3.2f;
    for(suffix=1;suffix<1000000;suffix++){
        if(suffix==1)snprintf(stable_id,sizeof(stable_id),"Water");
        else snprintf(stable_id,sizeof(stable_id),"Water %u",suffix);
        if(!gcl_scene_entity_find(scene,stable_id,&created))break;
    }
    if(suffix==1000000||
       !gcl_scene_entity_create(scene,stable_id,&transform,NULL,&created,error,sizeof(error))||
       !gcl_scene_water_set(scene,created,&water,error,sizeof(error))){
        if(suffix==1000000)snprintf(error,sizeof(error),"no free Water name");
        else if(gcl_scene_entity_find(scene,stable_id,&created))gcl_scene_entity_destroy(scene,created,NULL,0);
        set_feedback(feedback,feedback_capacity,feedback_until,error);return 0;
    }
    if(!save_scene(scene,project_file,feedback,feedback_capacity,feedback_until)){
        gcl_scene_entity_destroy(scene,created,NULL,0);return 0;
    }
    if(!ui_selection_set_single(ui,scene,gcl_scene_entity_count(scene)-1))
        set_feedback(feedback,feedback_capacity,feedback_until,"Water added, but selection could not be updated");
    else set_feedback(feedback,feedback_capacity,feedback_until,
                      "Added Water; assign an OBJ in Inspector");
    ui->tree_scroll=fmaxf(0.0f,(float)gcl_scene_entity_count(scene)*tree_row_height()-tree_height);
    ui->rename_active=0;return 1;
}

static void create_ui_button_entity(GclEngineUi *ui, GclScene *scene,
                                    const char *project_file,
                                    float tree_height, char *feedback,
                                    size_t feedback_capacity,
                                    double *feedback_until) {
    unsigned int suffix;
    char stable_id[64];
    GclTransform transform = {
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclUiButton btn;
    GclEntity created;
    char error[512];

    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "Button");
        else snprintf(stable_id, sizeof(stable_id), "Button%u", suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &created)) break;
    }
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, NULL,
                                 &created, error, sizeof(error))) {
        if (suffix == 1000000)
            snprintf(error, sizeof(error), "no free Button name");
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Add Button failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    gcl_scene_ui_button_get(scene, created, &btn, NULL, NULL, 0);
    snprintf(btn.text, sizeof(btn.text), "%s", stable_id);
    if (!gcl_scene_ui_button_set(scene, created, &btn, error, sizeof(error))) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Button init failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        return;
    }
    if (!ui_selection_set_single(ui, scene,
                                 gcl_scene_entity_count(scene) - 1))
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Button added, but selection could not be updated");
    else
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Added Button");
    ui->tree_scroll = fmaxf(0.0f,
        (float)gcl_scene_entity_count(scene)*tree_row_height() - tree_height);
    ui->rename_active = 0;
}

static void create_ui_image_entity_at(GclEngineUi *ui, GclScene *scene,
                                      const char *project_file,
                                      float tree_height,
                                      const char *asset, float x, float y,
                                      int has_position, char *feedback,
                                      size_t feedback_capacity,
                                      double *feedback_until) {
    unsigned int suffix;
    char stable_id[64];
    GclTransform transform = {
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclUiImage img;
    GclEntity created;
    char error[512];

    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "Image");
        else snprintf(stable_id, sizeof(stable_id), "Image%u", suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &created)) break;
    }
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, NULL,
                                 &created, error, sizeof(error))) {
        if (suffix == 1000000)
            snprintf(error, sizeof(error), "no free Image name");
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Add Image failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    gcl_scene_ui_image_get(scene, created, &img, NULL, NULL, 0);
    if (asset && asset[0])
        snprintf(img.asset, sizeof(img.asset), "%s", asset);
    if (has_position) {
        img.x = x;
        img.y = y;
    }
    if (!gcl_scene_ui_image_set(scene, created, &img, error, sizeof(error))) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Image init failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_entity_destroy(scene, created, NULL, 0);
        return;
    }
    if (!ui_selection_set_single(ui, scene,
                                 gcl_scene_entity_count(scene) - 1))
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Image added, but selection could not be updated");
    else
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Added Image");
    ui->tree_scroll = fmaxf(0.0f,
        (float)gcl_scene_entity_count(scene)*tree_row_height() - tree_height);
    ui->rename_active = 0;
}

static void create_ui_image_entity(GclEngineUi *ui, GclScene *scene,
                                   const char *project_file,
                                   float tree_height, char *feedback,
                                   size_t feedback_capacity,
                                   double *feedback_until) {
    create_ui_image_entity_at(ui, scene, project_file, tree_height,
                              NULL, 0.0f, 0.0f, 0, feedback,
                              feedback_capacity, feedback_until);
}

static void draw_add_menu(GclEngineUi *ui, GclScene *scene,
                          const char *project_file, int screen_width,
                          int screen_height, Vector3 spawn_position,
                          float tree_height, char *feedback,
                          size_t feedback_capacity,
                          double *feedback_until) {
    static const char *names[] = {
        "Cube", "Sphere", "Cylinder", "Plane", "Cone"
    };
    static const char *assets[] = {
        "builtin/cube", "builtin/sphere", "builtin/cylinder",
        "builtin/plane", "builtin/cone"
    };

    int is_2d = (ui->scene_mode == UI_SCENE_MODE_2D);

    if (is_2d) {
        /* ---- 2D add menu ---- */
        Rectangle menu = {
            ((float)screen_width - 380.0f)*0.5f,
            ((float)screen_height - 280.0f)*0.5f,
            380.0f, 280.0f
        };
        Rectangle cancel;
        DrawRectangle(0, 0, screen_width, screen_height,
                      (Color){ 0, 0, 0, 145 });
        DrawRectangleRec(menu, COLOR_PANEL);
        DrawRectangleLinesEx(menu, 1.0f, COLOR_BORDER);
        DrawRectangle((int)menu.x, (int)menu.y, (int)menu.width, 42,
                      COLOR_PANEL_HEADER);
        draw_text("ADD 2D NODE", (int)menu.x + 16, (int)menu.y + 10, 14,
                  COLOR_ACCENT);
        if (GuiButton((Rectangle){
                menu.x + 16.0f, menu.y + 52.0f, menu.width - 32.0f, 42.0f
            }, "Button (on_press script/scene)")) {
            create_ui_button_entity(ui, scene, project_file, tree_height,
                                    feedback, feedback_capacity,
                                    feedback_until);
            ui->add_menu_open = 0;
            return;
        }
        if (GuiButton((Rectangle){
                menu.x + 16.0f, menu.y + 98.0f, menu.width - 32.0f, 42.0f
            }, "Image")) {
            create_ui_image_entity(ui, scene, project_file, tree_height,
                                   feedback, feedback_capacity,
                                   feedback_until);
            ui->add_menu_open = 0;
            return;
        }
        cancel = (Rectangle){
            menu.x + 16.0f, menu.y + 212.0f, menu.width - 32.0f, 42.0f
        };
        if (GuiButton(cancel, "Cancel")) ui->add_menu_open = 0;
        return;
    }

    {
    Rectangle menu = {
        ((float)screen_width - 380.0f)*0.5f,
        ((float)screen_height - 470.0f)*0.5f,
        380.0f, 470.0f
    };
    Rectangle cancel;
    int i;
    DrawRectangle(0, 0, screen_width, screen_height,
                  (Color){ 0, 0, 0, 145 });
    DrawRectangleRec(menu, COLOR_PANEL);
    DrawRectangleLinesEx(menu, 1.0f, COLOR_BORDER);
    DrawRectangle((int)menu.x, (int)menu.y, (int)menu.width, 42,
                  COLOR_PANEL_HEADER);
    draw_text("ADD 3D OBJECT", (int)menu.x + 16, (int)menu.y + 10, 14,
              COLOR_ACCENT);
    for (i = 0; i < (int)(sizeof(names)/sizeof(names[0])); ++i) {
        Rectangle bounds = {
            menu.x + 16.0f, menu.y + 52.0f + (float)i*46.0f,
            menu.width - 32.0f, 42.0f
        };
        if (GuiButton(bounds, names[i])) {
            create_primitive_entity(ui, scene, project_file, names[i],
                assets[i], spawn_position, tree_height, feedback,
                feedback_capacity, feedback_until);
            ui->add_menu_open = 0;
            return;
        }
    }
    if (GuiButton((Rectangle){
            menu.x + 16.0f, menu.y + 282.0f,
            menu.width - 32.0f, 42.0f
        }, "Terrain")) {
        if (create_terrain_entity(ui, scene, project_file,
            spawn_position, tree_height, feedback,
            feedback_capacity, feedback_until))
            ui->add_menu_open = 0;
        return;
    }
    if (GuiButton((Rectangle){
            menu.x + 16.0f, menu.y + 328.0f,
            menu.width - 32.0f, 42.0f
        }, "Water")) {
        if(create_water_entity(ui,scene,project_file,spawn_position,tree_height,
                               feedback,feedback_capacity,feedback_until))
            ui->add_menu_open=0;
        return;
    }
    cancel = (Rectangle) {
        menu.x + 16.0f, menu.y + 402.0f, menu.width - 32.0f, 42.0f
    };
    if (GuiButton(cancel, "Cancel")) ui->add_menu_open = 0;
    }
}

static void draw_snap_menu(GclEngineUi *ui, GclScene *scene,
                           const char *project_file, int screen_width,
                           int screen_height, Vector3 *cursor_position,
                           int *has_cursor, char *feedback,
                           size_t feedback_capacity,
                           double *feedback_until) {
    static const char *actions[] = {
        "Selected to 3D Cursor",
        "3D Cursor to Selected",
        "3D Cursor to World Origin",
        "Selected to World Origin"
    };
    Rectangle menu = {
        ((float)screen_width - 480.0f)*0.5f,
        ((float)screen_height - 330.0f)*0.5f,
        480.0f, 330.0f
    };
    Rectangle cancel;
    Vector2 mouse = GetMousePosition();
    GclEntity selected;
    const GclTransform *selected_transform = NULL;
    int has_selection = ui->selected_entity != SIZE_MAX &&
        gcl_scene_entity_at(scene, ui->selected_entity, NULL, &selected,
                            &selected_transform, NULL);
    int action;

    DrawRectangle(0, 0, screen_width, screen_height,
                  (Color){ 0, 0, 0, 145 });
    DrawRectangleRec(menu, COLOR_PANEL);
    DrawRectangleLinesEx(menu, 1.0f, COLOR_BORDER);
    DrawRectangle((int)menu.x, (int)menu.y, (int)menu.width, 42,
                  COLOR_PANEL_HEADER);
    draw_text("SNAP", (int)menu.x + 16, (int)menu.y + 10, 14, COLOR_ACCENT);
    if (*has_cursor) {
        char cursor_label[96];
        snprintf(cursor_label, sizeof(cursor_label), "Cursor: %.1f, %.1f, %.1f",
                 cursor_position->x, cursor_position->y, cursor_position->z);
        draw_text(cursor_label, (int)menu.x + 120, (int)menu.y + 12, 10,
                  COLOR_MUTED);
    } else {
        draw_text("Cursor not placed", (int)menu.x + 120,
                  (int)menu.y + 12, 10, COLOR_MUTED);
    }
    for (action = 0; action < 4; ++action) {
        Rectangle bounds = {
            menu.x + 16.0f, menu.y + 52.0f + (float)action*50.0f,
            menu.width - 32.0f, 44.0f
        };
        if (!GuiButton(bounds, actions[action])) continue;
        if (action == 0) {
            if (!has_selection) {
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "Select a node first");
            } else if (!*has_cursor) {
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "Place the 3D cursor first");
            } else {
                save_selected_position(scene, selected, selected_transform,
                    *cursor_position, project_file, feedback,
                    feedback_capacity, feedback_until);
            }
        } else if (action == 1) {
            if (!has_selection) {
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "Select a node first");
            } else {
                *cursor_position = (Vector3) {
                    selected_transform->position[0],
                    selected_transform->position[1],
                    selected_transform->position[2]
                };
                *has_cursor = 1;
                set_feedback(feedback, feedback_capacity, feedback_until,
                             "3D cursor moved to selected node");
            }
        } else if (action == 2) {
            *cursor_position = (Vector3){ 0.0f, 0.0f, 0.0f };
            *has_cursor = 1;
            set_feedback(feedback, feedback_capacity, feedback_until,
                         "3D cursor moved to world origin");
        } else if (!has_selection) {
            set_feedback(feedback, feedback_capacity, feedback_until,
                         "Select a node first");
        } else {
            save_selected_position(scene, selected, selected_transform,
                (Vector3){ 0.0f, 0.0f, 0.0f }, project_file, feedback,
                feedback_capacity, feedback_until);
        }
        ui->snap_menu_open = 0;
        return;
    }
    cancel = (Rectangle) {
        menu.x + 16.0f, menu.y + 262.0f, menu.width - 32.0f, 44.0f
    };
    if (GuiButton(cancel, "Cancel") ||
        (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
         !point_inside(menu, mouse)))
        ui->snap_menu_open = 0;
}

static void draw_signals(GclEngineUi *ui, GclScene *scene,
                         const char *project_file, Rectangle panel,
                         float scroll,
                         const GclEngineSceneTab *scene_tabs,
                         size_t scene_tab_count,
                         char *feedback, size_t feedback_capacity,
                         double *feedback_until) {
    float ch  = settings_control_height();
    float ha  = settings_heading_advance();
    float la  = settings_line_advance();
    float pad = 14.0f;
    float cw  = panel.width - 18.0f - pad * 2.0f;
    float y   = panel.y + 80.0f - scroll;
    char  error[512];

    static char  target_buf[256];
    static GclEntity last_sel_entity = { UINT32_MAX, 0 };

    draw_inspector_section(panel, y, "SIGNALS / SCRIPT");
    y += ha + 6.0f;
    draw_text("Button node icin on_press script/scene bagla.",
              (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
    y += 18.0f;

    if (ui->selected_entity == SIZE_MAX) {
        draw_text("Once Scene Tree'den bir Button node sec.",
                  (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
        y += 18.0f;
        draw_text("Script baglamak icin: Add (+) -> UI Button, sonra burada Action sec.",
                  (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
        return;
    }

    {
        GclEntity entity;
        GclUiButton btn;
        int has_btn = 0;

        if (!gcl_scene_entity_at(scene, ui->selected_entity, NULL,
                                 &entity, NULL, NULL)) return;
        gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
        if (!has_btn) {
            draw_text("Secili node Button degil.",
                      (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
            y += 18.0f;
            draw_text("Sadece UI Button node'larina script/signal baglanabilir.",
                      (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
            y += 18.0f;
            draw_text("Add (+) -> UI Button ekle, sec, sonra bu sekmeden Action ayarla.",
                      (int)(panel.x + pad), (int)y, 13, COLOR_MUTED);
            return;
        }

        /* secim degisince sifirla */
        if (last_sel_entity.index != entity.index ||
            last_sel_entity.generation != entity.generation) {
            last_sel_entity = entity;
            snprintf(target_buf, sizeof(target_buf), "%s", btn.on_press_target);
            ui->sig_target_edit = 0;
            ui->sig_action_open = 0;
        }

        draw_inspector_section(panel, y, "on_press");
        y += ha + 6.0f;

        /* Action etiketi */
        draw_text("Action", (int)(panel.x + pad), (int)y, 14, COLOR_TEXT);
        y += la;

        /* dropdown y'yi kaydet, yer birak */
        ui->sig_dropdown_y  = y;
        ui->sig_dropdown_av = btn.on_press_action;
        y += ch + 12.0f;

        /* Target — sadece action seciliyse */
        if (btn.on_press_action != GCL_UI_BUTTON_ACTION_CALL_GCSF)
            ui->sig_target_edit = 0;
        if (btn.on_press_action == GCL_UI_BUTTON_ACTION_CALL_GCSF && !ui->sig_target_edit &&
            strcmp(target_buf, btn.on_press_target) != 0)
            snprintf(target_buf, sizeof(target_buf), "%s", btn.on_press_target);

        if (btn.on_press_action != GCL_UI_BUTTON_ACTION_NONE) {
            if (btn.on_press_action == GCL_UI_BUTTON_ACTION_CALL_GCSF) {
                /* .gcsf path: textbox */
                Rectangle tb = { panel.x + pad, y + la, cw, ch };
                int commit_target = 0;
                draw_text("Hedef .gcsf dosyasi (ornek: scripts/main.gcsf)", (int)(panel.x + pad),
                          (int)y, 14, COLOR_TEXT);
                if (ui->sig_action_open) GuiLock();
                if (!ui->sig_target_edit && !ui->sig_action_open &&
                    IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                    point_inside(tb, GetMousePosition()))
                    ui->sig_target_edit = 1;
                if (ui->sig_target_edit && !ui->sig_action_open &&
                    IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                    !point_inside(tb, GetMousePosition())) {
                    ui->sig_target_edit = 0;
                    commit_target = 1;
                }
                GuiTextBox(tb, target_buf, (int)sizeof(target_buf),
                           ui->sig_target_edit && !ui->sig_action_open);
                if (ui->sig_action_open) GuiUnlock();
                if (ui->sig_target_edit && !ui->sig_action_open &&
                    IsKeyPressed(KEY_ENTER)) {
                    ui->sig_target_edit = 0;
                    commit_target = 1;
                }
                if (commit_target &&
                    strcmp(target_buf, btn.on_press_target) != 0) {
                    GclUiButton upd = btn;
                    snprintf(upd.on_press_target,
                             sizeof(upd.on_press_target),
                             "%s", target_buf);
                    if (gcl_scene_ui_button_set(scene, entity, &upd,
                                                error, sizeof(error))) {
                        save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until);
                        btn = upd;
                    } else {
                        if (feedback && feedback_capacity)
                            snprintf(feedback, feedback_capacity,
                                     "Signal: %.220s", error);
                        if (feedback_until) *feedback_until = GetTime() + 5.0;
                    }
                }
                y += la + ch + 12.0f;
            } else {
                /* change_scene: acik sahneleri listbox ile goster */
                float list_h = fmaxf(ch * 2.0f,
                    (float)scene_tab_count * (ch + 4.0f));
                if (list_h > ch * 6.0f) list_h = ch * 6.0f;
                Rectangle lb = { panel.x + pad, y + la, cw, list_h };
                int sel = 0;
                size_t si;
                static char scene_list_opts[1024];
                static int  list_scroll = 0;

                scene_list_opts[0] = '\0';
                for (si = 0; si < scene_tab_count; ++si) {
                    if (si > 0)
                        strncat(scene_list_opts, "\n",
                                sizeof(scene_list_opts) -
                                strlen(scene_list_opts) - 1);
                    strncat(scene_list_opts, scene_tabs[si].name,
                            sizeof(scene_list_opts) -
                            strlen(scene_list_opts) - 1);
                    if (strcmp(scene_tabs[si].name,
                               btn.on_press_target) == 0)
                        sel = (int)si;
                }

                draw_text("Hedef sahne", (int)(panel.x + pad),
                          (int)y, 14, COLOR_TEXT);

                GuiListView(lb, scene_list_opts, &list_scroll, &sel);

                if (sel >= 0 && sel < (int)scene_tab_count &&
                    strcmp(scene_tabs[sel].name, btn.on_press_target) != 0) {
                    GclUiButton upd = btn;
                    snprintf(upd.on_press_target,
                             sizeof(upd.on_press_target),
                             "%s", scene_tabs[sel].name);
                    if (gcl_scene_ui_button_set(scene, entity, &upd,
                                                error, sizeof(error)))
                        save_scene(scene, project_file, feedback,
                                   feedback_capacity, feedback_until);
                    else {
                        if (feedback && feedback_capacity)
                            snprintf(feedback, feedback_capacity,
                                     "Signal: %.220s", error);
                        if (feedback_until) *feedback_until = GetTime() + 5.0;
                    }
                }
                y += la + list_h + 12.0f;
            }
        }
        /* ozet */
        if (btn.on_press_action != GCL_UI_BUTTON_ACTION_NONE) {
            char s[320];
            snprintf(s, sizeof(s), "%s  ->  %s",
                btn.on_press_action == GCL_UI_BUTTON_ACTION_CALL_GCSF
                    ? "call_gcsf" : "change_scene",
                btn.on_press_target[0] ? btn.on_press_target : "(hedef yok)");
            draw_text_fit(s, (int)(panel.x + pad), (int)y,
                          cw, 12, COLOR_ACCENT);
        }
        (void)error;
    }
}

/* Signals dropdown'u scissor DISINDA cizer — gcl_engine_ui_draw'dan cagirilir */
static void draw_signals_dropdown(GclEngineUi *ui, GclScene *scene,
                                  const char *project_file, Rectangle panel,
                                  const GclEngineSceneTab *scene_tabs,
                                  size_t scene_tab_count,
                                  char *feedback, size_t feedback_capacity,
                                  double *feedback_until) {
    static const char *aopts = "None;Call .gcsf;Change Scene";
    float ch  = settings_control_height();
    float pad = 14.0f;
    float cw  = panel.width - 18.0f - pad * 2.0f;
    int   av  = ui->sig_dropdown_av;
    char  error[512];
    Rectangle dd = { panel.x + pad, ui->sig_dropdown_y, cw, ch };
    GclEntity entity;
    GclUiButton btn;
    int has_btn = 0;

    (void)scene_tabs;
    (void)scene_tab_count;

    if (ui->selected_entity != SIZE_MAX && scene &&
        gcl_scene_entity_at(scene, ui->selected_entity, NULL,
                            &entity, NULL, NULL))
        gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
    if (!has_btn) {
        ui->sig_action_open = 0;
        return;
    }

    if (GuiDropdownBox(dd, aopts, &av, ui->sig_action_open))
        ui->sig_action_open = !ui->sig_action_open;

    if (av != ui->sig_dropdown_av) {
        GclUiButton upd = btn;
        upd.on_press_action = av;
        if (av == GCL_UI_BUTTON_ACTION_NONE)
            upd.on_press_target[0] = '\0';
        if (gcl_scene_ui_button_set(scene, entity, &upd,
                                    error, sizeof(error)))
            save_scene(scene, project_file, feedback,
                       feedback_capacity, feedback_until);
        else {
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Signal: %.220s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
        }
        ui->sig_dropdown_av = av;
    }
}


static void persist_game_settings(GclEngineUi *ui,
                                  GclGameSettings updated,
                                  char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until) {
    GclGameSettings previous = ui->game_settings;
    char error[512];
    if (!gcl_scene_game_settings_set(ui->project_scene, &updated,
                                     error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Settings: %.220s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    ui->game_settings = updated;
    if (!save_scene(ui->project_scene, ui->project_file,
                    feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_game_settings_set(ui->project_scene, &previous, NULL, 0);
        ui->game_settings = previous;
    }
    UI_FONT_SCALE = (float)ui->game_settings.ui_font_size / 18.0f;
    apply_theme(ui->game_settings.theme);
}

static void persist_scene_settings(GclEngineUi *ui, GclScene *scene,
                                   const char *scene_file,
                                   GclSceneSettings updated,
                                   char *feedback,
                                   size_t feedback_capacity,
                                   double *feedback_until) {
    GclSceneSettings previous = ui->scene_settings;
    char error[512];
    if (!gcl_scene_settings_set(scene, &updated, error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Scene settings: %.208s",
                     error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    ui->scene_settings = updated;
    if (!save_scene(scene, scene_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_settings_set(scene, &previous, NULL, 0);
        ui->scene_settings = previous;
    }
}

static void draw_skybox_preset_overlay(GclEngineUi *ui, GclScene *scene,
                                       const char *project_file,
                                       char *feedback,
                                       size_t feedback_capacity,
                                       double *feedback_until) {
    static const char *items =
        "Night;Day;Morning;Noon;Evening;Midnight;Dawn;Sunset;Sunrise;Twilight;Cycle";
    const int item_count = 11;
    GclSceneSettings updated = ui->scene_settings;
    Rectangle bounds = ui->skybox_preset_bounds;
    float spacing = (float)GuiGetStyle(DROPDOWNBOX, DROPDOWN_ITEMS_SPACING);
    float screen_height = (float)GetScreenHeight() - UI_STATUS_HEIGHT;
    float down_row_height;
    float up_row_height;
    int old_roll_up;
    int roll_up = 0;
    if (!ui->skybox_preset_bounds_valid) return;

    down_row_height =
        (screen_height - bounds.y)/(float)(item_count + 1) - spacing;
    up_row_height =
        (bounds.y - (float)(item_count + 1)*spacing)/(float)item_count;
    if (ui->skybox_dropdown_edit_mode &&
        bounds.height > down_row_height) {
        roll_up = up_row_height >= down_row_height;
        if (roll_up && bounds.height > up_row_height)
            bounds.height = fmaxf(12.0f, up_row_height);
        else if (!roll_up && bounds.height > down_row_height)
            bounds.height = fmaxf(12.0f, down_row_height);
    }

    old_roll_up = GuiGetStyle(DROPDOWNBOX, DROPDOWN_ROLL_UP);
    GuiSetStyle(DROPDOWNBOX, DROPDOWN_ROLL_UP, roll_up);
    if (ui->scene_settings.skybox_asset[0]) GuiLock();
    if (GuiDropdownBox(bounds, items, &updated.skybox_day_cycle,
                       ui->skybox_dropdown_edit_mode))
        ui->skybox_dropdown_edit_mode = !ui->skybox_dropdown_edit_mode;
    if (ui->scene_settings.skybox_asset[0]) GuiUnlock();
    GuiSetStyle(DROPDOWNBOX, DROPDOWN_ROLL_UP, old_roll_up);

    if (updated.skybox_day_cycle != ui->scene_settings.skybox_day_cycle)
        persist_scene_settings(ui, scene, project_file, updated, feedback,
                               feedback_capacity, feedback_until);
}

static int draw_setting_step(Rectangle panel, float y, const char *label,
                             int value, int step, int minimum, int maximum) {
    float font_size = 18.0f*UI_FONT_SCALE;
    float button_width = fmaxf(36.0f, font_size*1.8f);
    float button_gap = fmaxf(8.0f, font_size*0.35f);
    float row_height = settings_control_height();
    float button_x = panel.x + panel.width - 14.0f -
        2.0f*button_width - button_gap;
    float value_width = fmaxf(72.0f, font_size*2.7f);
    char value_text[24];
    draw_text(label, (int)panel.x + 14,
              (int)(y + (row_height - settings_text_height())*0.5f),
              14, COLOR_TEXT);
    snprintf(value_text, sizeof(value_text), "%d", value);
    draw_text_fit(value_text,
        (int)(button_x - button_gap - value_width),
        (int)(y + (row_height - settings_text_height())*0.5f),
        value_width, 14, COLOR_TEXT);
    if (GuiButton((Rectangle){button_x, y, button_width, row_height}, "-") &&
        value - step >= minimum)
        value -= step;
    if (GuiButton((Rectangle){button_x + button_width + button_gap, y,
                              button_width, row_height}, "+") &&
        value + step <= maximum)
        value += step;
    return value;
}

static float draw_setting_slider(Rectangle panel, float y, const char *label,
                                 float value, float minimum, float maximum) {
    char value_text[32];
    draw_text(label, (int)panel.x + 14,
              (int)(y + (settings_text_height() - 13.0f*UI_FONT_SCALE)*0.5f),
              14, COLOR_TEXT);
    snprintf(value_text, sizeof(value_text), "%.2f", (double)value);
    draw_text_fit(value_text,
        (int)(panel.x + panel.width - 14.0f - 100.0f),
        (int)(y + (settings_text_height() - 13.0f*UI_FONT_SCALE)*0.5f),
        100.0f, 13, COLOR_TEXT);
    GuiSlider((Rectangle){ panel.x + 14.0f, y + 32.0f,
                           panel.width - 28.0f, 24.0f },
              NULL, NULL, &value, minimum, maximum);
    return value;
}

static int mesh_material_equal(const GclMeshMaterial *left,
                              const GclMeshMaterial *right) {
    size_t i;
    if (left->metallic != right->metallic ||
        left->roughness != right->roughness ||
        left->emission_strength != right->emission_strength ||
        strcmp(left->texture_asset, right->texture_asset) != 0 ||
        strcmp(left->normal_texture_asset, right->normal_texture_asset) != 0 ||
        strcmp(left->metallic_texture_asset, right->metallic_texture_asset) != 0 ||
        strcmp(left->roughness_texture_asset, right->roughness_texture_asset) != 0 ||
        strcmp(left->emission_texture_asset, right->emission_texture_asset) != 0 ||
        strcmp(left->ao_texture_asset, right->ao_texture_asset) != 0)
        return 0;
    for (i = 0; i < 3; ++i) {
        if (left->base_color[i] != right->base_color[i] ||
            left->emission_color[i] != right->emission_color[i])
            return 0;
    }
    return 1;
}

static int supported_material_texture(const char *path) {
    static const char *extensions[] = {
        ".hdr", ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".qoi", ".dds"
    };
    size_t i;
    for (i = 0; i < sizeof(extensions)/sizeof(extensions[0]); ++i) {
        if (IsFileExtension(path, extensions[i])) return 1;
    }
    return 0;
}

static int project_texture_exists(const char *project_file,
                                 const char *asset_path) {
    char full_path[8192];
    const char *directory;
    int length;
    if (!project_file || !project_file[0] || !asset_path ||
        strncmp(asset_path, "assets/", 7) != 0)
        return 0;
    directory = GetDirectoryPath(project_file);
    if (!directory || !directory[0]) directory = ".";
    length = snprintf(full_path, sizeof(full_path), "%s/%s", directory,
                      asset_path);
    return length >= 0 && (size_t)length < sizeof(full_path) &&
        FileExists(full_path);
}

static void restore_mesh_material(GclScene *scene, GclEntity entity,
                                  const GclMeshMaterial *material,
                                  int had_override, char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until);

static int save_mesh_texture_asset(
    GclScene *scene, GclEntity entity, const char *project_file,
    const char *project_root_file, GclMeshMaterial *material,
    int *had_override, int map, const char *asset_path, char *feedback,
    size_t feedback_capacity, double *feedback_until) {
    GclMeshMaterial previous = *material;
    char *destination;
    int previous_override = *had_override;
    char error[512];
    size_t path_length;
    switch (map) {
        case MATERIAL_ASSET_ALBEDO: destination = material->texture_asset; break;
        case MATERIAL_ASSET_NORMAL:
            destination = material->normal_texture_asset; break;
        case MATERIAL_ASSET_METALLIC:
            destination = material->metallic_texture_asset; break;
        case MATERIAL_ASSET_ROUGHNESS:
            destination = material->roughness_texture_asset; break;
        case MATERIAL_ASSET_EMISSION:
            destination = material->emission_texture_asset; break;
        case MATERIAL_ASSET_AO: destination = material->ao_texture_asset; break;
        default: return 0;
    }
    if (strcmp(destination, asset_path) == 0) return 1;
    path_length = strlen(asset_path);
    if (path_length >= GCL_SCENE_MATERIAL_TEXTURE_CAPACITY) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Texture path is too long");
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return 0;
    }
    if (asset_path[0] &&
        (strncmp(asset_path, "assets/", 7) != 0 ||
         !supported_material_texture(asset_path) ||
         !project_texture_exists(project_root_file, asset_path))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity,
                    "Choose an existing texture under assets/ (.hdr, .png, .jpg/.jpeg, .bmp, .tga, .qoi or .dds)");
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return 0;
    }
    memcpy(destination, asset_path, path_length + 1);
    if (!gcl_scene_mesh_material_set(scene, entity, material,
                                     error, sizeof(error))) {
        *material = previous;
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Texture: %.220s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return 0;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        restore_mesh_material(scene, entity, &previous, previous_override,
                              feedback, feedback_capacity, feedback_until);
        *material = previous;
        *had_override = previous_override;
        return 0;
    }
    *had_override = 1;
    return 1;
}

static void restore_mesh_material(GclScene *scene, GclEntity entity,
                                  const GclMeshMaterial *material,
                                  int had_override, char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until) {
    char error[512];
    int restored = had_override
        ? gcl_scene_mesh_material_set(scene, entity, material,
                                      error, sizeof(error))
        : gcl_scene_mesh_material_reset(scene, entity,
                                        error, sizeof(error));
    if (!restored) {
        fprintf(stderr, "gcl-engine: failed to roll back mesh material: %s\n",
                error);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity,
                     "Material rollback failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
    }
}

static int save_terrain_component(GclScene *scene, GclEntity entity,
                                  const char *project_file,
                                  const GclTerrain *previous,
                                  const GclTerrain *updated,
                                  char *feedback,
                                  size_t feedback_capacity,
                                  double *feedback_until) {
    char error[512];
    if (!gcl_scene_terrain_set(scene, entity, updated,
                               error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity, "Terrain: %.220s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return 0;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        if (!gcl_scene_terrain_set(scene, entity, previous,
                                   error, sizeof(error))) {
            fprintf(stderr, "gcl-engine: failed to roll back terrain: %s\n",
                    error);
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Terrain rollback failed: %.190s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
        }
        return 0;
    }
    return 1;
}

static float draw_mesh_material_controls(
    GclEngineUi *ui, GclScene *scene, GclEntity entity,
    const char *project_file,
    Rectangle panel, float section_y,
    char *feedback, size_t feedback_capacity, double *feedback_until) {
    GclMeshMaterial previous;
    GclMeshMaterial material;
    int had_override = 0;
    int reset_clicked;
    char error[512];
    float y;
    float reset_font_size;
    size_t axis;
    if (!gcl_scene_mesh_material_get(scene, entity, &material,
                                     &had_override, error, sizeof(error))) {
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity,
                     "Mesh material: %.210s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return section_y + mesh_material_section_height();
    }
    previous = material;
    draw_inspector_section(panel, section_y, "PBR MATERIAL");
    reset_font_size = 14.0f * UI_FONT_SCALE;
    GuiSetStyle(DEFAULT, TEXT_SIZE, (int)reset_font_size);
    reset_clicked = had_override &&
        GuiButton((Rectangle){
        panel.x + panel.width - fmaxf(76.0f, reset_font_size*3.5f) -
                14.0f,
            section_y + 1.0f,
        fmaxf(76.0f, reset_font_size*3.5f),
            reset_font_size + 8.0f
        }, "Reset");
    if (reset_clicked) {
        if (!gcl_scene_mesh_material_reset(scene, entity,
                                           error, sizeof(error))) {
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Material reset: %.200s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
        } else if (!save_scene(scene, project_file, feedback,
                               feedback_capacity, feedback_until)) {
            restore_mesh_material(scene, entity, &previous, 1, feedback,
                                  feedback_capacity, feedback_until);
        } else {
            if (!gcl_scene_mesh_material_get(scene, entity, &material,
                    &had_override, error, sizeof(error))) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "Mesh material: %.210s", error);
                if (feedback_until) *feedback_until = GetTime() + 5.0;
                material = previous;
            } else {
                previous = material;
            }
        }
    }

    y = section_y + 34.0f;
    {
        static const char *labels[] = {
            "Base color R", "Base color G", "Base color B"
        };
        for (axis = 0; axis < 3; ++axis) {
            material.base_color[axis] = draw_setting_slider(
                panel, y, labels[axis], material.base_color[axis],
                0.0f, 1.0f);
            y += 64.0f;
        }
    }
    material.metallic = draw_setting_slider(
        panel, y, "Metallic", material.metallic, 0.0f, 1.0f);
    y += 64.0f;
    material.roughness = draw_setting_slider(
        panel, y, "Roughness", material.roughness, 0.04f, 1.0f);
    y += 64.0f;
    {
        static const char *labels[] = {
            "Emission R", "Emission G", "Emission B"
        };
        for (axis = 0; axis < 3; ++axis) {
            material.emission_color[axis] = draw_setting_slider(
                panel, y, labels[axis], material.emission_color[axis],
                0.0f, 16.0f);
            y += 64.0f;
        }
    }
    material.emission_strength = draw_setting_slider(
        panel, y, "HDR emission strength", material.emission_strength,
        0.0f, 16.0f);
    y += 64.0f;
    {
        float font_size = 18.0f * UI_FONT_SCALE;
        float line_height = font_size + 8.0f;
        float button_height = font_size + 12.0f;
        float assign_width = fmaxf(84.0f, font_size * 3.0f);
        float clear_width = fmaxf(84.0f, font_size * 3.6f);
        float button_gap = 8.0f;
        draw_text("Emission > 1 uses tone mapping.",
                  (int)panel.x + 14, (int)y, 14, COLOR_MUTED);
        y += 14.0f * UI_FONT_SCALE + 8.0f;
        draw_text("Pick texture in", (int)panel.x + 14,
                  (int)y, 18, COLOR_TEXT);
        y += line_height;
        draw_text("Project Explorer", (int)panel.x + 14,
                  (int)y, 18, COLOR_TEXT);
        y += line_height;
        {
            static const char *labels[] = {
                "Albedo", "Normal", "Metallic", "Roughness", "Emission", "AO"
            };
            static const int channels[] = {
                MATERIAL_ASSET_ALBEDO, MATERIAL_ASSET_NORMAL,
                MATERIAL_ASSET_METALLIC, MATERIAL_ASSET_ROUGHNESS,
                MATERIAL_ASSET_EMISSION, MATERIAL_ASSET_AO
            };
            const char *assets[] = {
                material.texture_asset,
                material.normal_texture_asset,
                material.metallic_texture_asset,
                material.roughness_texture_asset,
                material.emission_texture_asset,
                material.ao_texture_asset
            };
            size_t map_index;
            for (map_index = 0; map_index < 6; ++map_index) {
                Rectangle row = {
                    panel.x + 14.0f, y, panel.width - 28.0f, button_height
                };
                Rectangle assign_bounds = {
                    row.x + row.width - assign_width - clear_width -
                        button_gap,
                    y, assign_width, button_height
                };
                Rectangle clear_bounds = {
                    row.x + row.width - clear_width, y,
                    clear_width, button_height
                };
                char label[64];
                snprintf(label, sizeof(label), "%s %s", labels[map_index],
                         assets[map_index][0] ? "on" : "off");
                draw_text(label, (int)row.x,
                    (int)y + (int)((line_height - font_size) * 0.5f),
                    18, COLOR_TEXT);
                if (GuiButton(assign_bounds, "Set")) {
                    if (!ui->selected_asset_path[0]) {
                        if (feedback && feedback_capacity)
                            snprintf(feedback, feedback_capacity,
                                     "Select an asset in Project Explorer first");
                        if (feedback_until)
                            *feedback_until = GetTime() + 4.0;
                    } else if (save_mesh_texture_asset(scene, entity,
                            project_file, ui->project_file, &material,
                            &had_override, channels[map_index],
                            ui->selected_asset_path, feedback,
                            feedback_capacity, feedback_until)) {
                        previous = material;
                    }
                }
                if (GuiButton(clear_bounds, "Clear") &&
                    assets[map_index][0]) {
                    if (save_mesh_texture_asset(scene, entity, project_file,
                            ui->project_file, &material, &had_override,
                            channels[map_index], "", feedback,
                            feedback_capacity, feedback_until))
                        previous = material;
                }
                y += line_height + button_height + button_gap;
            }
        }
    }

    if (!mesh_material_equal(&material, &previous)) {
        if (!gcl_scene_mesh_material_set(scene, entity, &material,
                                         error, sizeof(error))) {
            if (feedback && feedback_capacity)
                snprintf(feedback, feedback_capacity,
                         "Mesh material: %.210s", error);
            if (feedback_until) *feedback_until = GetTime() + 5.0;
        } else if (!save_scene(scene, project_file, feedback,
                               feedback_capacity, feedback_until)) {
            restore_mesh_material(scene, entity, &previous, had_override,
                                  feedback, feedback_capacity, feedback_until);
        }
    }
    return section_y + mesh_material_section_height();
}

static int project_asset_is_model(const char *path) {
    static const char *extensions[] = {
        ".obj", ".gltf", ".glb", ".iqm", ".m3d", ".vox", ".ply"
    };
    size_t i;
    for (i = 0; i < sizeof(extensions)/sizeof(extensions[0]); ++i)
        if (IsFileExtension(path, extensions[i])) return 1;
    return 0;
}

static int project_asset_is_audio(const char *path) {
    static const char *extensions[] = {
        ".wav", ".ogg", ".mp3", ".flac", ".xm", ".mod"
    };
    size_t i;
    for (i = 0; i < sizeof(extensions)/sizeof(extensions[0]); ++i)
        if (IsFileExtension(path, extensions[i])) return 1;
    return 0;
}

static void create_audio_source_entity(GclEngineUi *ui, GclScene *scene,
                                       const char *project_file,
                                       const char *asset_path,
                                       Vector3 position, char *feedback,
                                       size_t feedback_capacity,
                                       double *feedback_until) {
    GclTransform transform = {
        { position.x, position.y, position.z },
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f }
    };
    GclAudioSource source = { { 0 }, 1.0f, 0 };
    GclEntity entity;
    char name[128];
    char stable_id[160];
    char error[512];
    unsigned int suffix;
    snprintf(name, sizeof(name), "%s", GetFileNameWithoutExt(asset_path));
    if (!name[0]) snprintf(name, sizeof(name), "Audio Source");
    for (suffix = 1; suffix < 1000000; ++suffix) {
        if (suffix == 1) snprintf(stable_id, sizeof(stable_id), "%s", name);
        else snprintf(stable_id, sizeof(stable_id), "%s %u", name, suffix);
        if (!gcl_scene_entity_find(scene, stable_id, &entity)) break;
    }
    snprintf(source.asset, sizeof(source.asset), "%s", asset_path);
    if (suffix == 1000000 ||
        !gcl_scene_entity_create(scene, stable_id, &transform, NULL,
                                 &entity, error, sizeof(error)) ||
        !gcl_scene_audio_source_set(scene, entity, &source,
                                    error, sizeof(error))) {
        if (suffix == 1000000)
            snprintf(error, sizeof(error), "no free AudioSource name");
        else if (gcl_scene_entity_find(scene, stable_id, &entity))
            gcl_scene_entity_destroy(scene, entity, NULL, 0);
        if (feedback && feedback_capacity)
            snprintf(feedback, feedback_capacity,
                     "Add AudioSource failed: %.190s", error);
        if (feedback_until) *feedback_until = GetTime() + 5.0;
        return;
    }
    if (!save_scene(scene, project_file, feedback, feedback_capacity,
                    feedback_until)) {
        gcl_scene_entity_destroy(scene, entity, NULL, 0);
        return;
    }
    if (!ui_selection_set_single(ui, scene,
                                 gcl_scene_entity_count(scene) - 1))
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "AudioSource added, but selection could not be updated");
    ui->rename_active = 0;
    set_feedback(feedback, feedback_capacity, feedback_until,
                 "Added AudioSource");
}

static void apply_project_asset_drop(GclEngineUi *ui, GclScene *scene,
                                     const char *project_file, Vector3 focus,
                                     const Vector3 *cursor_position,
                                     const int *has_cursor,
                                     float tree_height, char *feedback,
                                     size_t feedback_capacity,
                                     double *feedback_until) {
    Vector3 position = focus;
    const char *asset_path = ui->selected_asset_path;
    if (has_cursor && *has_cursor && cursor_position)
        position = *cursor_position;
    if (IsFileExtension(asset_path, ".hdr")) {
        GclSceneSettings settings;
        gcl_scene_settings_get(scene, &settings);
        snprintf(settings.skybox_asset, sizeof(settings.skybox_asset), "%s",
                 asset_path);
        persist_scene_settings(ui, scene, project_file, settings, feedback,
                               feedback_capacity, feedback_until);
    } else if (project_asset_is_model(asset_path)) {
        char name[128];
        snprintf(name, sizeof(name), "%s", GetFileNameWithoutExt(asset_path));
        if (!name[0]) snprintf(name, sizeof(name), "Model");
        create_primitive_entity(ui, scene, project_file, name, asset_path,
                                position, tree_height, feedback,
                                feedback_capacity, feedback_until);
    } else if (project_asset_is_audio(asset_path)) {
        create_audio_source_entity(ui, scene, project_file, asset_path,
                                   position, feedback, feedback_capacity,
                                   feedback_until);
    } else if (ui->selected_entity != SIZE_MAX) {
        GclEntity entity;
        GclMeshMaterial material;
        int has_override = 0;
        char error[512];
        if (!gcl_scene_entity_at(scene, ui->selected_entity, NULL, &entity,
                                 NULL, NULL) ||
            !gcl_scene_mesh_material_get(scene, entity, &material,
                                         &has_override, error,
                                         sizeof(error))) {
            set_feedback(feedback, feedback_capacity, feedback_until,
                         "Select a model or terrain before dropping a texture");
            return;
        }
        if (!save_mesh_texture_asset(scene, entity, project_file,
                ui->project_file, &material, &has_override,
                MATERIAL_ASSET_ALBEDO, asset_path, feedback,
                feedback_capacity, feedback_until))
            return;
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Assigned albedo texture");
    } else {
        set_feedback(feedback, feedback_capacity, feedback_until,
                     "Select a model or drop a model/audio asset");
    }
}

static void draw_light_icon(Rectangle row, int directional, Color color) {
    float center_x = row.x + 17.0f;
    float center_y = row.y + row.height*0.5f;
    if (directional) {
        DrawCircleV((Vector2){ center_x, center_y }, 4.0f, color);
        DrawLine((int)center_x, (int)center_y - 10,
                 (int)center_x, (int)center_y - 7, color);
        DrawLine((int)center_x, (int)center_y + 7,
                 (int)center_x, (int)center_y + 10, color);
        DrawLine((int)center_x - 10, (int)center_y,
                 (int)center_x - 7, (int)center_y, color);
        DrawLine((int)center_x + 7, (int)center_y,
                 (int)center_x + 10, (int)center_y, color);
        DrawLine((int)center_x - 7, (int)center_y - 7,
                 (int)center_x - 5, (int)center_y - 5, color);
        DrawLine((int)center_x + 5, (int)center_y + 5,
                 (int)center_x + 7, (int)center_y + 7, color);
        DrawLine((int)center_x + 5, (int)center_y - 5,
                 (int)center_x + 7, (int)center_y - 7, color);
        DrawLine((int)center_x - 7, (int)center_y + 7,
                 (int)center_x - 5, (int)center_y + 5, color);
    } else {
        DrawCircleLines((int)center_x, (int)center_y - 2, 5.0f, color);
        DrawLine((int)center_x - 3, (int)center_y + 2,
                 (int)center_x - 2, (int)center_y + 6, color);
        DrawLine((int)center_x + 3, (int)center_y + 2,
                 (int)center_x + 2, (int)center_y + 6, color);
        DrawLine((int)center_x - 2, (int)center_y + 6,
                 (int)center_x + 2, (int)center_y + 6, color);
    }
}

static void draw_inspector_tabs(Rectangle bounds, GclEngineUi *ui) {
    static const char *labels[] = { "Inspector", "Signals/Script", "Settings" };
    const float gap = 3.0f;
    float tab_width = (bounds.width - gap * 2.0f) / 3.0f;
    size_t i;
    for (i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        Rectangle tab = {
            bounds.x + (tab_width + gap) * (float)i,
            bounds.y, tab_width, bounds.height
        };
        int selected = ui->inspector_tab == (int)i;
        Color background = selected ? COLOR_SELECTED : COLOR_PANEL_HEADER;
        DrawRectangleRec(tab, background);
        DrawRectangleLinesEx(tab, 1.0f, COLOR_BORDER);
        if (UI_FONT.texture.id > 0) {
            Vector2 text_size = MeasureTextEx(
                UI_FONT, labels[i], 12.0f * UI_FONT_SCALE, 1.0f);
            DrawTextEx(UI_FONT, labels[i],
                (Vector2){ tab.x + (tab.width - text_size.x) * 0.5f,
                           tab.y + (tab.height - text_size.y) * 0.5f },
                14.0f * UI_FONT_SCALE, 1.0f, COLOR_TEXT);
        } else {
            int text_width = MeasureText(labels[i],
                (int)(14.0f * UI_FONT_SCALE));
            DrawText(labels[i],
                (int)(tab.x + (tab.width - (float)text_width) * 0.5f),
                (int)(tab.y + (tab.height -
                    14.0f * UI_FONT_SCALE) * 0.5f),
                (int)(14.0f * UI_FONT_SCALE), COLOR_TEXT);
        }
        if (!ui->snap_menu_open && !ui->add_menu_open &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            point_inside(tab, GetMousePosition()))
            ui->inspector_tab = (int)i;
    }
}

static void draw_settings_tabs(Rectangle panel, GclEngineUi *ui) {
    static const char *labels[] = { "Project", "Lighting", "Viewport" };
    Rectangle bounds = {
        panel.x + 8.0f, panel.y + 82.0f, panel.width - 32.0f, 34.0f
    };
    float gap = 4.0f;
    float width = (bounds.width - 2.0f*gap)/3.0f;
    size_t i;
    for (i = 0; i < 3; ++i) {
        Rectangle tab = {
            bounds.x + (width + gap)*(float)i, bounds.y, width, bounds.height
        };
        Vector2 text_size = MeasureTextEx(UI_FONT, labels[i],
            14.0f*UI_FONT_SCALE, 1.0f);
        Color background = i == (size_t)ui->settings_tab
            ? COLOR_SELECTED : COLOR_PANEL_HEADER;
        DrawRectangleRec(tab, background);
        DrawRectangleLinesEx(tab, 1.0f, COLOR_BORDER);
        draw_text_fit(labels[i],
            (int)(tab.x + (tab.width - text_size.x)*0.5f),
            (int)(tab.y + (tab.height - text_size.y)*0.5f),
            tab.width - 12.0f, 14, COLOR_TEXT);
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            point_inside(tab, GetMousePosition()) &&
            ui->settings_tab != (int)i) {
            ui->settings_tab = (int)i;
            ui->inspector_scroll = 0.0f;
            ui->theme_dropdown_edit_mode = 0;
            ui->skybox_dropdown_edit_mode = 0;
        }
    }
}

static void draw_settings(GclEngineUi *ui, GclScene *scene,
                          const char *project_file, Rectangle panel,
                          float scroll,
                          char *feedback, size_t feedback_capacity,
                          double *feedback_until) {
    GclGameSettings updated_game = ui->game_settings;
    GclSceneSettings updated_scene = ui->scene_settings;
    bool lock_60_fps = updated_game.lock_60_fps != 0;
    bool show_grid = ui->show_grid != 0;
    bool skybox_clouds_enabled = updated_scene.skybox_clouds_enabled != 0;
    bool skybox_stars_enabled = updated_scene.skybox_stars_enabled != 0;
    float sensitivity = ui->orbit_sensitivity;
    float font_size = (float)ui->game_settings.ui_font_size;
    /* Settings icinde buyuk kontroller icin ui_font_size kullan */
    GuiSetStyle(DEFAULT, TEXT_SIZE, ui->game_settings.ui_font_size);
    float text_height = settings_text_height();
    float y;
    int theme = updated_game.theme;
    int game_changed = 0;
    int scene_changed = 0;
    int skybox_preset_visible = 0;
    int theme_controls_locked = ui->theme_dropdown_edit_mode != 0;
    int skybox_dropdown_locked = ui->skybox_dropdown_edit_mode != 0;
    Rectangle theme_bounds = { 0 };
    Rectangle skybox_preset_bounds = { 0 };
    panel = inspector_content_bounds(panel, 1);
    y = panel.y + 8.0f - scroll;

    if (theme_controls_locked || skybox_dropdown_locked) GuiLock();
    if (ui->settings_tab == 0) {
        float dropdown_height = fmaxf(42.0f, font_size + 14.0f);
        int value;

        /* ---- PROJECT NAME ---- */
        draw_text("PROJECT", (int)panel.x + 14, (int)y, 14, COLOR_ACCENT);
        y += settings_heading_advance();
        draw_text("Scene name", (int)panel.x + 14, (int)y, 14, COLOR_TEXT);
        {
            static char name_synced[64];
            static char name_synced_from[64];
            const char *current = ui->scene_rename_buf;
            float ctrl_h = fmaxf(36.0f, font_size + 8.0f);
            Rectangle nb = { panel.x + 14.0f,
                             y + text_height + 8.0f,
                             panel.width - 28.0f, ctrl_h };

            if (!ui->scene_name_editing &&
                strcmp(name_synced_from, current) != 0) {
                snprintf(name_synced, sizeof(name_synced), "%s", current);
                snprintf(name_synced_from, sizeof(name_synced_from),
                         "%s", current);
            } else if (ui->scene_name_editing &&
                       strcmp(name_synced_from, current) != 0) {
                /* Scene tab changed (or rename completed) while editing:
                   abandon the stale edit instead of applying it elsewhere. */
                ui->scene_name_editing = 0;
                snprintf(name_synced, sizeof(name_synced), "%s", current);
                snprintf(name_synced_from, sizeof(name_synced_from),
                         "%s", current);
            }

            if (!ui->scene_name_editing &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                point_inside(nb, GetMousePosition()))
                ui->scene_name_editing = 1;

            if (ui->scene_name_editing &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                !point_inside(nb, GetMousePosition())) {
                ui->scene_name_editing = 0;
                snprintf(name_synced, sizeof(name_synced), "%s", current);
                snprintf(name_synced_from, sizeof(name_synced_from),
                         "%s", current);
            }

            GuiSetStyle(DEFAULT, TEXT_SIZE, ui->game_settings.ui_font_size);
            GuiTextBox(nb, name_synced, (int)sizeof(name_synced), ui->scene_name_editing);
            GuiSetStyle(DEFAULT, TEXT_SIZE, 14);

            if (ui->scene_name_editing && IsKeyPressed(KEY_ENTER)) {
                ui->scene_name_editing = 0;
                if (name_synced[0] &&
                    strcmp(name_synced, current) != 0) {
                    ui->scene_rename_requested = 1;
                    snprintf(ui->scene_rename_buf,
                             sizeof(ui->scene_rename_buf),
                             "%s", name_synced);
                }
            }
            y += text_height + 8.0f + ctrl_h + 8.0f;
            draw_text("Enter ile kaydet", (int)panel.x + 14, (int)y, 11, COLOR_MUTED);
            y += 18.0f;
        }

        draw_text("APPEARANCE", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        draw_text("Theme", (int)panel.x + 14, (int)y, 14, COLOR_TEXT);
        theme_bounds = (Rectangle){ panel.x + 14.0f,
            y + text_height + 8.0f, panel.width - 28.0f, dropdown_height };
        y += text_height + 8.0f + dropdown_height + 10.0f;
        value = draw_setting_step(panel, y, "UI font size",
            updated_game.ui_font_size, 1, 14, 30);
        y += settings_step_advance();
        if (value != updated_game.ui_font_size) {
            updated_game.ui_font_size = value;
            game_changed = 1;
        }

        draw_text("EDITOR PERFORMANCE", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        GuiCheckBox((Rectangle){ panel.x + 14.0f, y, 40.0f,
                                settings_control_height() },
                    "Limit engine to 60 FPS", &lock_60_fps);
        y += settings_checkbox_advance();
        if ((lock_60_fps ? 1 : 0) != updated_game.lock_60_fps) {
            updated_game.lock_60_fps = lock_60_fps ? 1 : 0;
            game_changed = 1;
        }

        draw_text("GAME WINDOW", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        value = draw_setting_step(panel, y, "Width",
            updated_game.window_width, 80, 320, 7680);
        y += settings_step_advance();
        if (value != updated_game.window_width) {
            updated_game.window_width = value;
            game_changed = 1;
        }
        value = draw_setting_step(panel, y, "Height",
            updated_game.window_height, 40, 240, 4320);
        y += settings_step_advance();
        if (value != updated_game.window_height) {
            updated_game.window_height = value;
            game_changed = 1;
        }

        draw_text("RENDER SIZE / 2D CANVAS", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        value = draw_setting_step(panel, y, "Width",
            updated_game.render_width, 80, 320, 4096);
        y += settings_step_advance();
        if (value != updated_game.render_width) {
            updated_game.render_width = value;
            game_changed = 1;
        }
        value = draw_setting_step(panel, y, "Height",
            updated_game.render_height, 40, 200, 2160);
        if (value != updated_game.render_height) {
            updated_game.render_height = value;
            game_changed = 1;
        }

    } else if (ui->settings_tab == 1) {
        size_t row_index;
        draw_text("SCENE LIGHTING / HDR", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        {
            float exposure = draw_setting_slider(
                panel, y, "Exposure", updated_scene.exposure, 0.1f, 8.0f);
            y += settings_slider_advance();
            if (exposure != updated_scene.exposure) {
                updated_scene.exposure = exposure;
                scene_changed = 1;
            }
            float ambient = draw_setting_slider(
                panel, y, "Ambient intensity", updated_scene.ambient_intensity,
                0.0f, 4.0f);
            y += settings_slider_advance();
            if (ambient != updated_scene.ambient_intensity) {
                updated_scene.ambient_intensity = ambient;
                scene_changed = 1;
            }
        }
        draw_text("Tone mapping", (int)panel.x + 14, (int)y, 14, COLOR_TEXT);
        y += text_height + 8.0f;
        {
            int tone_mapping = updated_scene.tone_mapping;
            float toggle_height = fmaxf(36.0f, font_size + 8.0f);
            GuiToggleGroup((Rectangle){ panel.x + 14.0f, y,
                                        panel.width - 28.0f, toggle_height },
                           "Reinhard;ACES", &tone_mapping);
            if (tone_mapping != updated_scene.tone_mapping) {
                updated_scene.tone_mapping = tone_mapping;
                scene_changed = 1;
            }
            y += toggle_height + 10.0f;
        }

        draw_text("POINT LIGHTS", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        {
            char count_text[32];
            float add_size = fmaxf(34.0f, font_size + 10.0f);
            Rectangle add_bounds = {
                panel.x + panel.width - add_size - 14.0f, y - 4.0f,
                add_size, add_size
            };
            snprintf(count_text, sizeof(count_text), "%zu/%d",
                     updated_scene.point_light_count,
                     GCL_SCENE_MAX_POINT_LIGHTS);
            {
                float count_width = font_size*3.2f;
                draw_text_fit(count_text,
                    (int)(add_bounds.x - count_width - 8.0f),
                    (int)(y + (add_size - text_height)*0.5f),
                    count_width, 14, COLOR_MUTED);
            }
            if (updated_scene.point_light_count <
                GCL_SCENE_MAX_POINT_LIGHTS) {
                if (GuiButton(add_bounds, "+")) {
                    GclScenePointLight *light =
                        &updated_scene.point_lights[
                            updated_scene.point_light_count++];
                    memset(light, 0, sizeof(*light));
                    light->position[1] = 2.0f;
                    light->color[0] = light->color[1] =
                        light->color[2] = 1.0f;
                    light->intensity = 4.0f;
                    light->range = 10.0f;
                    ui->selected_light_index =
                        updated_scene.point_light_count;
                    scene_changed = 1;
                }
            } else {
                draw_text("MAX", (int)add_bounds.x + 4,
                    (int)add_bounds.y + (int)(add_size*0.3f), 10,
                    COLOR_MUTED);
            }
        }
        y += settings_heading_advance();
        for (row_index = 0;
             row_index <= updated_scene.point_light_count; ++row_index) {
            Rectangle row = {
                panel.x + 14.0f, y, panel.width - 28.0f,
                settings_light_row_height()
            };
            int selected = ui->selected_light_index == row_index;
            Vector2 row_mouse = GetMousePosition();
            const char *label = row_index == 0 ? "Directional / Sun" : NULL;
            char point_label[40];
            Color icon_color = selected ? COLOR_ACCENT : COLOR_TEXT;
            DrawRectangleRec(row, selected ? COLOR_SELECTED :
                point_inside(row, row_mouse) ? COLOR_PANEL_HEADER : COLOR_PANEL);
            DrawRectangleLinesEx(row, 1.0f, COLOR_BORDER);
            if (row_index > 0) {
                snprintf(point_label, sizeof(point_label), "Point Light %zu",
                         row_index);
                label = point_label;
            }
            draw_light_icon(row, row_index == 0, icon_color);
            draw_text_fit(label, (int)row.x + 34,
                (int)(row.y + (row.height - text_height)*0.5f),
                row.width - 42.0f, 14, COLOR_TEXT);
            if (!theme_controls_locked &&
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                point_inside(row, row_mouse))
                ui->selected_light_index = row_index;
            y += settings_light_row_advance();
        }
        if (ui->selected_light_index > updated_scene.point_light_count)
            ui->selected_light_index = 0;

        if (ui->selected_light_index == 0) {
            size_t axis;
            draw_text("DIRECTIONAL LIGHT", (int)panel.x + 14, (int)y,
                      14, COLOR_ACCENT);
            y += settings_heading_advance();
            {
                static const char *labels[] = {
                    "Direction X", "Direction Y", "Direction Z"
                };
                for (axis = 0; axis < 3; ++axis) {
                    float direction = draw_setting_slider(
                        panel, y, labels[axis],
                        updated_scene.directional_direction[axis], -1.0f, 1.0f);
                    y += settings_slider_advance();
                    if (direction != updated_scene.directional_direction[axis]) {
                        updated_scene.directional_direction[axis] = direction;
                        scene_changed = 1;
                    }
                }
            }
            {
                float intensity = draw_setting_slider(
                    panel, y, "Intensity", updated_scene.directional_intensity,
                    0.0f, 16.0f);
                y += settings_slider_advance();
                if (intensity != updated_scene.directional_intensity) {
                    updated_scene.directional_intensity = intensity;
                    scene_changed = 1;
                }
            }
            {
                static const char *labels[] = {
                    "Color R", "Color G", "Color B"
                };
                for (axis = 0; axis < 3; ++axis) {
                    float color = draw_setting_slider(
                        panel, y, labels[axis],
                        updated_scene.directional_color[axis], 0.0f, 4.0f);
                    y += settings_slider_advance();
                    if (color != updated_scene.directional_color[axis]) {
                        updated_scene.directional_color[axis] = color;
                        scene_changed = 1;
                    }
                }
            }
            if (updated_scene.directional_direction[0] *
                    updated_scene.directional_direction[0] +
                updated_scene.directional_direction[1] *
                    updated_scene.directional_direction[1] +
                updated_scene.directional_direction[2] *
                    updated_scene.directional_direction[2] < 0.00000001f) {
                updated_scene.directional_direction[1] = -1.0f;
                scene_changed = 1;
            }
            {
                bool shadows_enabled = updated_scene.shadows_enabled != 0;
                GuiCheckBox((Rectangle){ panel.x + 14.0f, y, 40.0f,
                                        settings_control_height() },
                            "Directional shadows", &shadows_enabled);
                if ((shadows_enabled ? 1 : 0) !=
                    updated_scene.shadows_enabled) {
                    updated_scene.shadows_enabled = shadows_enabled ? 1 : 0;
                    scene_changed = 1;
                }
                y += settings_checkbox_advance();
            }
        } else {
            size_t light_index = ui->selected_light_index - 1;
            size_t axis;
            GclScenePointLight *light =
                &updated_scene.point_lights[light_index];
            char label[40];
            float remove_font_size = text_height;
            float remove_width = fmaxf(80.0f, remove_font_size*4.5f);
            float remove_height = fmaxf(34.0f, font_size + 10.0f);
            snprintf(label, sizeof(label), "POINT LIGHT %zu", light_index + 1);
            draw_text_fit(label, (int)panel.x + 14,
                (int)(y + (remove_height - text_height)*0.5f),
                remove_width - 12.0f, 14, COLOR_ACCENT);
            GuiSetStyle(DEFAULT, TEXT_SIZE, (int)remove_font_size);
            if (GuiButton((Rectangle){
                    panel.x + panel.width - remove_width - 14.0f,
                    y - 4.0f, remove_width, remove_height
                }, "Remove")) {
                size_t move_index;
                for (move_index = light_index + 1;
                     move_index < updated_scene.point_light_count; ++move_index)
                    updated_scene.point_lights[move_index - 1] =
                        updated_scene.point_lights[move_index];
                updated_scene.point_light_count--;
                ui->selected_light_index = updated_scene.point_light_count
                    ? (light_index < updated_scene.point_light_count
                        ? light_index + 1 : updated_scene.point_light_count)
                    : 0;
                scene_changed = 1;
            }
            GuiSetStyle(DEFAULT, TEXT_SIZE, ui->game_settings.ui_font_size);
            y += remove_height + 8.0f;
            if (ui->selected_light_index > 0) {
                light_index = ui->selected_light_index - 1;
                light = &updated_scene.point_lights[light_index];
                {
                    static const char *labels[] = {
                        "Position X", "Position Y", "Position Z"
                    };
                    for (axis = 0; axis < 3; ++axis) {
                        float position = draw_setting_slider(
                            panel, y, labels[axis], light->position[axis],
                            -100.0f, 100.0f);
                        y += settings_slider_advance();
                        if (position != light->position[axis]) {
                            light->position[axis] = position;
                            scene_changed = 1;
                        }
                    }
                }
                {
                    float intensity = draw_setting_slider(
                        panel, y, "Intensity", light->intensity, 0.0f, 16.0f);
                    y += settings_slider_advance();
                    if (intensity != light->intensity) {
                        light->intensity = intensity;
                        scene_changed = 1;
                    }
                }
                {
                    static const char *labels[] = {
                        "Color R", "Color G", "Color B"
                    };
                    for (axis = 0; axis < 3; ++axis) {
                        float color = draw_setting_slider(
                            panel, y, labels[axis], light->color[axis],
                            0.0f, 4.0f);
                        y += settings_slider_advance();
                        if (color != light->color[axis]) {
                            light->color[axis] = color;
                            scene_changed = 1;
                        }
                    }
                }
                {
                    float range = draw_setting_slider(
                        panel, y, "Range", light->range, 0.1f, 100.0f);
                    y += 68.0f;
                    if (range != light->range) {
                        light->range = range;
                        scene_changed = 1;
                    }
                }
            }
        }
    } else {
        float line_height = settings_line_advance();
        float slider_height = settings_control_height();
        float button_height = fmaxf(36.0f, font_size + 10.0f);
        float clear_width = fmaxf(84.0f, button_height*2.6f);
        char sensitivity_text[24];
        draw_text("VIEWPORT", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        GuiCheckBox((Rectangle){ panel.x + 14.0f, y, 40.0f,
                                settings_control_height() },
                    "Show grid", &show_grid);
        y += settings_checkbox_advance();
        ui->show_grid = show_grid ? 1 : 0;

        draw_text("Orbit sensitivity", (int)panel.x + 14, (int)y,
                  14, COLOR_TEXT);
        snprintf(sensitivity_text, sizeof(sensitivity_text), "%.4f",
                 (double)sensitivity);
        draw_text_fit(sensitivity_text,
            (int)(panel.x + panel.width - 14.0f - 96.0f), (int)y,
            96.0f, 14, COLOR_MUTED);
        y += text_height + 8.0f;
        GuiSlider((Rectangle){ panel.x + 14.0f, y,
                               panel.width - 28.0f, slider_height },
                  NULL, NULL, &sensitivity, 0.002f, 0.012f);
        y += slider_height + 14.0f;
        ui->orbit_sensitivity = sensitivity;

        draw_text("SCENE SKYBOX", (int)panel.x + 14, (int)y,
                  14, COLOR_ACCENT);
        y += settings_heading_advance();
        if (updated_scene.skybox_asset[0]) GuiLock();
        GuiCheckBox((Rectangle){ panel.x + 14.0f, y, 40.0f,
                                settings_control_height() },
                    "Clouds (default sky)", &skybox_clouds_enabled);
        if (skybox_clouds_enabled !=
            (updated_scene.skybox_clouds_enabled != 0)) {
            updated_scene.skybox_clouds_enabled =
                skybox_clouds_enabled ? 1 : 0;
            scene_changed = 1;
        }
        y += settings_checkbox_advance();
        GuiCheckBox((Rectangle){ panel.x + 14.0f, y, 40.0f,
                                settings_control_height() },
                    "Stars", &skybox_stars_enabled);
        if (skybox_stars_enabled !=
            (updated_scene.skybox_stars_enabled != 0)) {
            updated_scene.skybox_stars_enabled =
                skybox_stars_enabled ? 1 : 0;
            scene_changed = 1;
        }
        y += settings_checkbox_advance();
        if (updated_scene.skybox_asset[0]) GuiUnlock();
        draw_text("Day/night preset", (int)panel.x + 14, (int)y, 14,
                  COLOR_TEXT);
        y += line_height;
        skybox_preset_bounds = (Rectangle){
            panel.x + 14.0f, y, panel.width - 28.0f,
            settings_control_height()
        };
        skybox_preset_visible = 1;
        y += settings_step_advance();
        if (updated_scene.skybox_asset[0]) GuiLock();
        if (updated_scene.skybox_day_cycle == GCL_SKYBOX_CYCLE) {
            float day_length = draw_setting_slider(
                panel, y, "Full day length (seconds)",
                updated_scene.skybox_day_length_seconds, 20.0f, 600.0f);
            y += settings_slider_advance();
            if (day_length != updated_scene.skybox_day_length_seconds) {
                updated_scene.skybox_day_length_seconds = day_length;
                scene_changed = 1;
            }
        }
        if (updated_scene.skybox_asset[0]) GuiUnlock();
        {
            float cloud_speed = draw_setting_slider(
                panel, y, "Cloud speed", updated_scene.skybox_cloud_speed,
                0.0f, 5.0f);
            y += settings_slider_advance();
            if (cloud_speed != updated_scene.skybox_cloud_speed) {
                updated_scene.skybox_cloud_speed = cloud_speed;
                scene_changed = 1;
            }
        }
        draw_text(updated_scene.skybox_asset[0]
                ? "Skybox: HDR image" : "Skybox: Default",
            (int)panel.x + 14, (int)y, 14, COLOR_TEXT);
        y += line_height;
        if (GuiButton((Rectangle){ panel.x + 14.0f, y,
                    panel.width - clear_width - 36.0f, button_height },
                    "Use selected HDR")) {
            if (!ui->selected_asset_path[0] ||
                !IsFileExtension(ui->selected_asset_path, ".hdr")) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "Select an HDR asset in Project Explorer");
                if (feedback_until) *feedback_until = GetTime() + 4.0;
            } else if (strlen(ui->selected_asset_path) >=
                       sizeof(updated_scene.skybox_asset)) {
                if (feedback && feedback_capacity)
                    snprintf(feedback, feedback_capacity,
                             "HDR skybox asset path is too long");
                if (feedback_until) *feedback_until = GetTime() + 4.0;
            } else {
                snprintf(updated_scene.skybox_asset,
                         sizeof(updated_scene.skybox_asset), "%s",
                         ui->selected_asset_path);
                scene_changed = 1;
            }
        }
        if (GuiButton((Rectangle){
                panel.x + panel.width - clear_width - 14.0f, y,
                clear_width, button_height
            }, "Clear") && updated_scene.skybox_asset[0]) {
            updated_scene.skybox_asset[0] = '\0';
            scene_changed = 1;
        }
        y += button_height + 10.0f;
    }

    if (skybox_preset_visible) {
        ui->skybox_preset_bounds = skybox_preset_bounds;
        ui->skybox_preset_bounds_valid = 1;
    }

    if (theme_controls_locked) GuiUnlock();
    if (ui->skybox_dropdown_edit_mode) GuiUnlock();
    if (ui->settings_tab == 0 &&
        GuiDropdownBox(theme_bounds, "Dark;Purple;Orange;Blue", &theme,
                       ui->theme_dropdown_edit_mode != 0))
        ui->theme_dropdown_edit_mode = !ui->theme_dropdown_edit_mode;
    if (theme != updated_game.theme) {
        updated_game.theme = theme;
        game_changed = 1;
    }
    if (game_changed)
        persist_game_settings(ui, updated_game, feedback,
                              feedback_capacity, feedback_until);
    if (scene_changed)
        persist_scene_settings(ui, scene, project_file, updated_scene,
                               feedback, feedback_capacity, feedback_until);
    /* Kucuk butonlara donmek icin TEXT_SIZE'i geri al */
    GuiSetStyle(DEFAULT, TEXT_SIZE, 14);
}

static void draw_2d_canvas(Rectangle viewport,
                           const GclGameSettings *settings,
                           Texture2D background,
                           GclScene *scene,
                           GclEngineUi *ui,
                           const char *project_root,
                           const char *project_file,
                           char *feedback,
                           size_t feedback_capacity,
                           double *feedback_until) {
    float available_width = fmaxf(1.0f, viewport.width - 48.0f);
    float available_height = fmaxf(1.0f, viewport.height - 70.0f);
    float scale = fminf(available_width / (float)settings->render_width,
                        available_height / (float)settings->render_height);
    float canvas_width  = (float)settings->render_width  * scale;
    float canvas_height = (float)settings->render_height * scale;
    Rectangle canvas = {
        viewport.x + (viewport.width  - canvas_width)  * 0.5f,
        viewport.y + (viewport.height - canvas_height) * 0.5f,
        canvas_width, canvas_height
    };
    int gx, gy;
    Vector2 mouse = GetMousePosition();

    DrawRectangleRec(viewport, (Color){ 27, 29, 34, 255 });
    DrawRectangleRec(canvas,   (Color){ 34, 38, 45, 255 });

    if (background.id > 0) {
        Rectangle src = { 0.0f, 0.0f,
            (float)background.width, -(float)background.height };
        DrawTexturePro(background, src, canvas, (Vector2){0}, 0.0f, WHITE);
    }
    for (gx = 100; gx < settings->render_width; gx += 100) {
        float sx = canvas.x + (float)gx * scale;
        DrawLine((int)sx, (int)canvas.y, (int)sx,
                 (int)(canvas.y + canvas.height), (Color){47,52,61,135});
    }
    for (gy = 100; gy < settings->render_height; gy += 100) {
        float sy = canvas.y + (float)gy * scale;
        DrawLine((int)canvas.x, (int)sy,
                 (int)(canvas.x + canvas.width), (int)sy, (Color){47,52,61,135});
    }

    /* ---- 2D entity'leri ciz ---- */
    if (scene) {
        size_t i;
        size_t count = gcl_scene_entity_count(scene);
        GclEntity clicked_entity = { UINT32_MAX, 0 };
        int canvas_clicked = IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            CheckCollisionPointRec(mouse, canvas) &&
            !ui->add_menu_open && !ui->snap_menu_open &&
            !ui->rename_active && ui->active_transform_field < 0;
        static int ui2d_dragging = 0;
        static int ui2d_resizing = 0;
        static int ui2d_drag_changed = 0;
        static GclEntity ui2d_resize_entity = { UINT32_MAX, 0 };
        static float ui2d_drag_last_mx = 0.0f;
        static float ui2d_drag_last_my = 0.0f;

        if ((ui2d_dragging || ui2d_resizing) && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            ui2d_dragging = 0;
            ui2d_resizing = 0;
            ui2d_resize_entity = (GclEntity){ UINT32_MAX, 0 };
            if (ui2d_drag_changed)
                save_scene(scene, project_file, feedback,
                           feedback_capacity, feedback_until);
            ui2d_drag_changed = 0;
        } else if ((ui2d_dragging || ui2d_resizing) && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            float dx = (mouse.x - ui2d_drag_last_mx) / (scale > 0.0f ? scale : 1.0f);
            float dy = (mouse.y - ui2d_drag_last_my) / (scale > 0.0f ? scale : 1.0f);
            if (dx != 0.0f || dy != 0.0f) {
                if (ui2d_resizing) {
                    GclUiButton rbtn; GclUiImage rimg;
                    int r_has_btn = 0, r_has_img = 0;
                    gcl_scene_ui_button_get(scene, ui2d_resize_entity, &rbtn, &r_has_btn, NULL, 0);
                    gcl_scene_ui_image_get(scene, ui2d_resize_entity, &rimg, &r_has_img, NULL, 0);
                    if (r_has_btn) {
                        float old_w = rbtn.width, old_h = rbtn.height;
                        rbtn.width = fminf(4096.0f, fmaxf(1.0f, rbtn.width + dx));
                        rbtn.height = fminf(4096.0f, fmaxf(1.0f, rbtn.height + dy));
                        if ((rbtn.width != old_w || rbtn.height != old_h) &&
                            gcl_scene_ui_button_set(scene, ui2d_resize_entity, &rbtn, NULL, 0))
                            ui2d_drag_changed = 1;
                    } else if (r_has_img) {
                        float s = (rimg.scale > 0.0f) ? rimg.scale : 1.0f;
                        float old_w = rimg.width, old_h = rimg.height;
                        rimg.width = fminf(4096.0f, fmaxf(1.0f, rimg.width + dx / s));
                        rimg.height = fminf(4096.0f, fmaxf(1.0f, rimg.height + dy / s));
                        if ((rimg.width != old_w || rimg.height != old_h) &&
                            gcl_scene_ui_image_set(scene, ui2d_resize_entity, &rimg, NULL, 0))
                            ui2d_drag_changed = 1;
                    } else {
                        ui2d_resizing = 0;
                    }
                } else {
                    size_t si;
                    for (si = 0; si < ui->selected_entity_count; ++si) {
                        GclEntity de = ui->selected_entities[si];
                        GclUiButton dbtn; GclUiImage dimg;
                        int d_has_btn = 0, d_has_img = 0;
                        gcl_scene_ui_button_get(scene, de, &dbtn, &d_has_btn, NULL, 0);
                        gcl_scene_ui_image_get(scene, de, &dimg, &d_has_img, NULL, 0);
                        if (d_has_btn) {
                            dbtn.x += dx; dbtn.y += dy;
                            if (gcl_scene_ui_button_set(scene, de, &dbtn, NULL, 0))
                                ui2d_drag_changed = 1;
                        }
                        if (d_has_img) {
                            dimg.x += dx; dimg.y += dy;
                            if (gcl_scene_ui_image_set(scene, de, &dimg, NULL, 0))
                                ui2d_drag_changed = 1;
                        }
                    }
                }
            }
            ui2d_drag_last_mx = mouse.x;
            ui2d_drag_last_my = mouse.y;
        }

        /* Overlapping nodes: only the topmost (last drawn) hit receives
           the click. kind: 1 button handle, 2 button body,
           3 image handle, 4 image body. */
        int ui2d_hit_kind = 0;
        GclEntity ui2d_hit_entity = { UINT32_MAX, 0 };
        if (canvas_clicked) {
            size_t hi;
            for (hi = count; hi > 0; --hi) {
                size_t idx = hi - 1;
                GclEntity e;
                GclUiButton b;
                GclUiImage im;
                int hb = 0, him = 0;
                int sel;
                if (!gcl_scene_entity_at(scene, idx, NULL, &e, NULL, NULL))
                    continue;
                sel = ui_selection_contains(ui, e);
                gcl_scene_ui_button_get(scene, e, &b, &hb, NULL, 0);
                gcl_scene_ui_image_get(scene, e, &im, &him, NULL, 0);
                if (hb) {
                    float ax = (float)(b.anchor % 3) * 0.5f * (float)settings->render_width;
                    float ay = (float)(b.anchor / 3) * 0.5f * (float)settings->render_height;
                    Rectangle br = { canvas.x + (ax + b.x) * scale,
                                     canvas.y + (ay + b.y) * scale,
                                     b.width * scale, b.height * scale };
                    Rectangle hr = { br.x + br.width - 6.0f,
                                     br.y + br.height - 6.0f, 12.0f, 12.0f };
                    if (sel && CheckCollisionPointRec(mouse, hr)) {
                        ui2d_hit_entity = e;
                        ui2d_hit_kind = 1;
                        break;
                    }
                    if (CheckCollisionPointRec(mouse, br)) {
                        ui2d_hit_entity = e;
                        ui2d_hit_kind = 2;
                        break;
                    }
                }
                if (him) {
                    float ax = (float)(im.anchor % 3) * 0.5f * (float)settings->render_width;
                    float ay = (float)(im.anchor / 3) * 0.5f * (float)settings->render_height;
                    Rectangle ir = { canvas.x + (ax + im.x) * scale,
                                     canvas.y + (ay + im.y) * scale,
                                     im.width * im.scale * scale,
                                     im.height * im.scale * scale };
                    Rectangle ihr = { ir.x + ir.width - 6.0f,
                                      ir.y + ir.height - 6.0f, 12.0f, 12.0f };
                    if (sel && CheckCollisionPointRec(mouse, ihr)) {
                        ui2d_hit_entity = e;
                        ui2d_hit_kind = 3;
                        break;
                    }
                    if (CheckCollisionPointRec(mouse, ir)) {
                        ui2d_hit_entity = e;
                        ui2d_hit_kind = 4;
                        break;
                    }
                }
            }
        }

        BeginScissorMode((int)canvas.x, (int)canvas.y,
                         (int)canvas.width, (int)canvas.height);
        for (i = 0; i < count; ++i) {
            GclEntity entity;
            GclUiButton btn; GclUiImage img;
            int has_btn = 0, has_img = 0;
            int is_sel;
            if (!gcl_scene_entity_at(scene, i, NULL, &entity, NULL, NULL))
                continue;
            is_sel = ui_selection_contains(ui, entity);
            int is_hit = ui2d_hit_kind != 0 &&
                entity.index == ui2d_hit_entity.index &&
                entity.generation == ui2d_hit_entity.generation;
            gcl_scene_ui_button_get(scene, entity, &btn, &has_btn, NULL, 0);
            gcl_scene_ui_image_get (scene, entity, &img, &has_img, NULL, 0);

            if (has_btn) {
                float ax = (float)(btn.anchor % 3) * 0.5f * (float)settings->render_width;
                float ay = (float)(btn.anchor / 3) * 0.5f * (float)settings->render_height;
                float bx = canvas.x + (ax + btn.x) * scale;
                float by = canvas.y + (ay + btn.y) * scale;
                float bw = btn.width  * scale;
                float bh = btn.height * scale;
                Rectangle br = {bx, by, bw, bh};
                Rectangle hr = { bx + bw - 6.0f, by + bh - 6.0f, 12.0f, 12.0f };
                int handle_hit = is_sel && CheckCollisionPointRec(mouse, hr);
                int hovered = CheckCollisionPointRec(mouse, br);
                int pressed = hovered && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
                if (handle_hit && canvas_clicked && is_hit &&
                    ui2d_hit_kind == 1) {
                    clicked_entity = entity;
                    ui2d_resizing = 1;
                    ui2d_dragging = 0;
                    ui2d_drag_changed = 0;
                    ui2d_resize_entity = entity;
                    ui2d_drag_last_mx = mouse.x;
                    ui2d_drag_last_my = mouse.y;
                } else if (hovered && canvas_clicked && is_hit &&
                           ui2d_hit_kind == 2) {
                    int shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
                    clicked_entity = entity;
                    if (shift) {
                        if (is_sel) ui_selection_remove(ui, entity);
                        else ui_selection_add(ui, entity);
                        ui_selection_sync_primary(ui, scene);
                    } else if (!is_sel) {
                        gcl_engine_ui_select_entity(ui, scene, entity);
                    }
                    if (ui_selection_contains(ui, entity)) {
                        ui2d_dragging = 1;
                        ui2d_resizing = 0;
                        ui2d_drag_changed = 0;
                        ui2d_drag_last_mx = mouse.x;
                        ui2d_drag_last_my = mouse.y;
                    }
                }
                unsigned int cp = pressed ? btn.pressed_color
                                : hovered ? btn.hover_color
                                          : btn.normal_color;
                Color nc = {(unsigned char)( cp      & 0xFF),
                            (unsigned char)((cp >> 8) & 0xFF),
                            (unsigned char)((cp >>16) & 0xFF),
                            (unsigned char)((cp >>24) & 0xFF)};
                Color tc = {(unsigned char)( btn.text_color      & 0xFF),
                            (unsigned char)((btn.text_color >> 8) & 0xFF),
                            (unsigned char)((btn.text_color >>16) & 0xFF),
                            (unsigned char)((btn.text_color >>24) & 0xFF)};
                DrawRectangleRec(br, nc);
                DrawRectangleLinesEx(br, is_sel ? 2.0f : 1.0f,
                    is_sel ? (Color){105,165,225,255} : (Color){120,120,140,180});
                if (is_sel) {
                    Rectangle hr = { bx + bw - 6.0f, by + bh - 6.0f, 12.0f, 12.0f };
                    DrawRectangleRec(hr, (Color){105,165,225,255});
                }
                if (btn.text[0]) {
                    int fs = (int)(btn.font_size * scale);
                    if (fs < 4) fs = 4;
                    Font fnt = UI_FONT.texture.id > 0 ? UI_FONT : GetFontDefault();
                    Vector2 ts = MeasureTextEx(fnt, btn.text, (float)fs, 1.0f);
                    DrawTextEx(fnt, btn.text,
                        (Vector2){bx+(bw-ts.x)*0.5f, by+(bh-ts.y)*0.5f},
                        (float)fs, 1.0f, tc);
                }
            }

            if (has_img) {
                float ax = (float)(img.anchor % 3) * 0.5f * (float)settings->render_width;
                float ay = (float)(img.anchor / 3) * 0.5f * (float)settings->render_height;
                float ix = canvas.x + (ax + img.x) * scale;
                float iy = canvas.y + (ay + img.y) * scale;
                float iw = img.width  * img.scale * scale;
                float ih = img.height * img.scale * scale;
                Color tint = {(unsigned char)( img.tint      & 0xFF),
                              (unsigned char)((img.tint >> 8) & 0xFF),
                              (unsigned char)((img.tint >>16) & 0xFF),
                              (unsigned char)((img.tint >>24) & 0xFF)};
                Rectangle ir = {ix, iy, iw, ih};
                Rectangle ihr = { ix + iw - 6.0f, iy + ih - 6.0f, 12.0f, 12.0f };
                int image_handle_hit = is_sel && CheckCollisionPointRec(mouse, ihr);
                if (image_handle_hit && canvas_clicked && is_hit &&
                    ui2d_hit_kind == 3) {
                    clicked_entity = entity;
                    ui2d_resizing = 1;
                    ui2d_dragging = 0;
                    ui2d_drag_changed = 0;
                    ui2d_resize_entity = entity;
                    ui2d_drag_last_mx = mouse.x;
                    ui2d_drag_last_my = mouse.y;
                } else if (CheckCollisionPointRec(mouse, ir) && canvas_clicked &&
                           is_hit && ui2d_hit_kind == 4) {
                    int shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
                    clicked_entity = entity;
                    if (shift) {
                        if (is_sel) ui_selection_remove(ui, entity);
                        else ui_selection_add(ui, entity);
                        ui_selection_sync_primary(ui, scene);
                    } else if (!is_sel) {
                        gcl_engine_ui_select_entity(ui, scene, entity);
                    }
                    if (ui_selection_contains(ui, entity)) {
                        ui2d_dragging = 1;
                        ui2d_resizing = 0;
                        ui2d_drag_changed = 0;
                        ui2d_drag_last_mx = mouse.x;
                        ui2d_drag_last_my = mouse.y;
                    }
                }

                if (img.asset[0] && project_root && project_root[0]) {
                    char full[4096];
                    Texture2D *tex;
                    snprintf(full, sizeof(full), "%.2000s/%.2000s", project_root, img.asset);
                    tex = ui_texture_cache_get(full);
                    if (tex && tex->id > 0) {
                        Rectangle src = {0, 0,
                            (float)tex->width, (float)tex->height};
                        DrawTexturePro(*tex, src, ir,
                                       (Vector2){0,0}, 0.0f, tint);
                    } else {
                        DrawRectangleRec(ir, tint);
                    }
                } else {
                    DrawRectangle((int)ix,(int)iy,(int)iw,(int)ih,
                        (Color){tint.r,tint.g,tint.b, img.asset[0]?tint.a:80});
                    Font fnt = UI_FONT.texture.id > 0 ? UI_FONT : GetFontDefault();
                    Vector2 ts = MeasureTextEx(fnt, "Image", 12.0f*scale, 1.0f);
                    DrawTextEx(fnt, "Image",
                        (Vector2){ix+(iw-ts.x)*0.5f, iy+(ih-ts.y)*0.5f},
                        12.0f*scale, 1.0f, (Color){200,200,200,180});
                }
                DrawRectangleLinesEx(ir, is_sel ? 2.0f : 1.0f,
                    is_sel ? (Color){105,165,225,255} : (Color){120,120,140,180});
                if (is_sel) {
                    Rectangle ihr = { ix + iw - 6.0f, iy + ih - 6.0f, 12.0f, 12.0f };
                    DrawRectangleRec(ihr, (Color){105,165,225,255});
                }
            }
        }
        EndScissorMode();
        if (canvas_clicked && clicked_entity.index == UINT32_MAX) {
            if (!(IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)))
                gcl_engine_ui_select_entity(ui, scene, (GclEntity){ UINT32_MAX, 0 });
        }
    }

    DrawRectangleLinesEx(canvas, 2.0f, COLOR_ACCENT);
    {
        char label[96];
        snprintf(label, sizeof(label), "2D Scene / FPS View  %d x %d",
                 settings->render_width, settings->render_height);
        draw_text(label, (int)viewport.x+14, (int)viewport.y+12, 12, COLOR_TEXT);
    }
}

int gcl_engine_ui_init(GclEngineUi *ui, GclScene *project_scene,
                       const char *project_file, const GclScene *scene) {
    if (!ui || !project_scene || !project_file || !scene ||
        strlen(project_file) >= sizeof(ui->project_file))
        return 0;
    memset(ui, 0, sizeof(*ui));
    ui->project_scene = project_scene;
    strcpy(ui->project_file, project_file);
    ui->selected_entity = SIZE_MAX;
    ui->selection_anchor = SIZE_MAX;
    if (gcl_scene_entity_count(scene) &&
        !ui_selection_set_single(ui, scene, 0)) {
        fprintf(stderr, "gcl-engine: failed to allocate initial selection\n");
        return 0;
    }
    ui->active_transform_field = -1;
    ui->orbit_sensitivity = 0.005f;
    ui->show_grid = 1;
    gcl_scene_game_settings_get(project_scene, &ui->game_settings);
    gcl_scene_settings_get(scene, &ui->scene_settings);
    GuiLoadStyleDark();
    UI_FONT = LoadFontFromMemory(".ttf", gcl_embed_freemono_ttf,
        (int)gcl_embed_freemono_ttf_size, 96, NULL, 0);
    if (UI_FONT.texture.id <= 0) {
        fprintf(stderr, "gcl-engine: failed to load embedded GNU FreeMono font\n");
        return 0;
    }
    SetTextureFilter(UI_FONT.texture, TEXTURE_FILTER_BILINEAR);
    GuiSetFont(UI_FONT);
    UI_FONT_SCALE = (float)ui->game_settings.ui_font_size / 18.0f;
    GuiSetStyle(DEFAULT, TEXT_SIZE, ui->game_settings.ui_font_size);
    apply_theme(ui->game_settings.theme);
    return 1;
}

void gcl_engine_ui_scene_changed(GclEngineUi *ui, const GclScene *scene) {
    if (!ui || !scene) return;
    ui->selected_entity = SIZE_MAX;
    ui->selected_entity_count = 0;
    ui->selection_anchor = SIZE_MAX;
    if (gcl_scene_entity_count(scene) &&
        !ui_selection_set_single(ui, scene, 0))
        fprintf(stderr, "gcl-engine: failed to select node in new scene\n");
    ui->active_transform_field = -1;
    ui->rename_active = 0;
    ui->scene_tree_focused = 0;
    ui->tree_scroll = 0.0f;
    ui->inspector_scroll = 0.0f;
    ui->snap_menu_open = 0;
    ui->add_menu_open = 0;
    ui->camera_dropdown_edit_mode = 0;
    ui->theme_dropdown_edit_mode = 0;
    ui->skybox_dropdown_edit_mode = 0;
    ui->sig_action_open = 0;
    ui->ui2d_label_edit = 0;
    ui->btn_anchor_edit = 0;
    ui->img_anchor_edit = 0;
    ui->sig_target_edit = 0;
    ui->scene_name_editing = 0;
    gcl_scene_settings_get(scene, &ui->scene_settings);
    if (ui->selected_light_index > ui->scene_settings.point_light_count)
        ui->selected_light_index = 0;
}

void gcl_engine_ui_select_entity(GclEngineUi *ui, const GclScene *scene,
                                 GclEntity selected) {
    if (!ui || !scene) return;
    ui->camera_dropdown_edit_mode = 0;
    ui->selected_entity = SIZE_MAX;
    ui->selected_entity_count = 0;
    ui->selection_anchor = SIZE_MAX;
    ui->scene_tree_focused = 0;
    if (entity_index_for_handle(scene, selected, &ui->selected_entity) &&
        !ui_selection_set_single(ui, scene, ui->selected_entity)) {
        fprintf(stderr, "gcl-engine: failed to allocate viewport selection\n");
    }
    ui->rename_active = 0;
    ui->active_transform_field = -1;
    ui->sig_action_open = 0;
    ui->ui2d_label_edit = 0;
    ui->btn_anchor_edit = 0;
    ui->img_anchor_edit = 0;
    ui->sig_target_edit = 0;
}

void gcl_engine_ui_shutdown(GclEngineUi *ui) {
    if (ui) {
        free(ui->selected_entities);
        ui->selected_entities = NULL;
        ui->selected_entity_count = 0;
        ui->selected_entity_capacity = 0;
    }
    ui_texture_cache_clear();
    if (PROJECT_FILES_CACHE.paths)
        UnloadDirectoryFiles(PROJECT_FILES_CACHE);
    memset(&PROJECT_FILES_CACHE, 0, sizeof(PROJECT_FILES_CACHE));
    PROJECT_FILES_DIR[0] = '\0';
    PROJECT_FILES_MTIME = 0;
    PROJECT_FILES_AGE = 0;
    if (UI_FONT.texture.id > 0) UnloadFont(UI_FONT);
    memset(&UI_FONT, 0, sizeof(UI_FONT));
}

int gcl_engine_ui_show_grid(const GclEngineUi *ui) {
    return ui && ui->show_grid;
}

int gcl_engine_ui_is_2d(const GclEngineUi *ui) {
    return ui && ui->scene_mode == UI_SCENE_MODE_2D;
}

float gcl_engine_ui_orbit_sensitivity(const GclEngineUi *ui) {
    return ui ? ui->orbit_sensitivity : 0.005f;
}

void gcl_engine_ui_get_game_settings(const GclEngineUi *ui,
                                     GclGameSettings *out_settings) {
    if (!ui || !out_settings) return;
    *out_settings = ui->game_settings;
}
int gcl_engine_ui_mouse_in_viewport(const GclEngineUi *ui, int width, int height,
                                    Vector2 mouse) {
    EditorLayout layout;
    (void)ui;
    layout = editor_layout(width, height);
    return point_inside(layout.viewport, mouse);
}

int gcl_engine_ui_draw(GclEngineUi *ui, GclScene *scene,
                       const char *project_file, Vector3 focus,
                       Texture2D canvas_background,
                       const GclEngineSceneTab *scene_tabs,
                       size_t scene_tab_count, size_t *active_scene_tab,
                       int *create_scene_requested,
                       int *delete_scene_requested,
                       Vector3 *cursor_position, int *has_cursor,
                       char *feedback, size_t feedback_capacity,
                       double *feedback_until) {
    int width = GetScreenWidth();
    int height = GetScreenHeight();
    EditorLayout layout = editor_layout(width, height);
    int previous_inspector_tab = ui->inspector_tab;
    Rectangle inspector_controls = layout.inspector;
    Rectangle field_bounds;
    Rectangle save_bounds;
    Rectangle play_bounds;
    Rectangle inspector_body;
    Rectangle inspector_scrollbar;
    Vector2 mouse = GetMousePosition();
    int shift_s_pressed = IsKeyPressed(KEY_S) &&
        (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT));
    int play_requested;
    int selected_has_static_model = 0;
    int selected_has_terrain = 0;
    int selected_has_fps_player = 0;
    int selected_has_audio_source = 0;
    int selected_has_water = 0;
    Vector3 spawn_position = focus;
    UI_HOVER_TOOLTIP[0] = '\0';
    ui->skybox_preset_bounds_valid = 0;
    inspector_controls.width -= 18.0f;

    /* Aktif sahne tab adini Settings icin sync et */
    if (active_scene_tab && *active_scene_tab < scene_tab_count &&
        !ui->scene_rename_requested) {
        const char *tab_name = scene_tabs[*active_scene_tab].name;
        if (strcmp(ui->scene_rename_buf, tab_name) != 0)
            snprintf(ui->scene_rename_buf, sizeof(ui->scene_rename_buf),
                     "%s", tab_name);
    }
    if (create_scene_requested) *create_scene_requested = 0;
    if (delete_scene_requested) *delete_scene_requested = 0;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        !point_inside(layout.tree, mouse))
        ui->scene_tree_focused = 0;

    UI_FONT_SCALE = (float)ui->game_settings.ui_font_size / 18.0f;
    /* Kucuk butonlar icin global TEXT_SIZE sabit 14 — draw_settings kendi icinde buyultur */
    GuiSetStyle(DEFAULT, TEXT_SIZE, 14);
    if (!ui->snap_menu_open && !ui->add_menu_open &&
        ui->scene_mode == UI_SCENE_MODE_3D &&
        shift_s_pressed && !ui->rename_active) {
        if (ui->active_transform_field >= 0)
            finish_transform_edit(ui, scene, project_file, feedback,
                                  feedback_capacity, feedback_until, 1);
        ui->snap_menu_open = 1;
    }
    play_requested = !ui->snap_menu_open && !ui->add_menu_open &&
        IsKeyPressed(KEY_F5);

    if (ui->selected_entity != SIZE_MAX) {
        const char *selected_asset;
        GclEntity selected_entity;
        if (gcl_scene_entity_at(scene, ui->selected_entity, NULL,
                                &selected_entity, NULL, NULL))
        {
            GclEntity player_entity;
            GclAudioSource source;
            GclTerrain terrain;
            GclWater water;
            if (gcl_scene_entity_at(scene, ui->selected_entity, NULL, NULL,
                                    NULL, &selected_asset))
                selected_has_static_model = selected_asset != NULL;
            gcl_scene_terrain_get(scene, selected_entity, &terrain,
                                  &selected_has_terrain, NULL, 0);
            selected_has_fps_player =
                gcl_scene_fps_player_component_find(scene, &player_entity,
                                                    NULL) &&
                player_entity.index == selected_entity.index &&
                player_entity.generation == selected_entity.generation;
            gcl_scene_audio_source_get(scene, selected_entity, &source,
                &selected_has_audio_source, NULL, 0);
            gcl_scene_water_get(scene,selected_entity,&water,
                                 &selected_has_water,NULL,0);
        }
    }
    if (ui->active_transform_field >= 0) {
        field_bounds = transform_field_bounds(inspector_controls,
                                               ui->inspector_scroll,
                                               ui->active_transform_field,
                                               selected_has_static_model,
                                               selected_has_terrain,
                                               selected_has_fps_player,
                                               selected_has_audio_source,
                                               selected_has_water);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER) ||
                   IsKeyPressed(KEY_F5) ||
                   shift_s_pressed ||
                   (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
                    !point_inside(field_bounds, mouse))) {
            finish_transform_edit(ui, scene, project_file, feedback,
                                  feedback_capacity, feedback_until, 1);
        }
    }

    DrawRectangle(0, 0, width, (int)UI_TOOLBAR_HEIGHT, COLOR_PANEL_HEADER);
    DrawLine(0, (int)UI_TOOLBAR_HEIGHT - 1, width,
             (int)UI_TOOLBAR_HEIGHT - 1, COLOR_BORDER);
    draw_text("GCL", 12, 11, 16, COLOR_ACCENT);
    draw_text("GCL Engine", 76, 12, 13, COLOR_TEXT);
    {
        const char *fname = (project_file && project_file[0]) ? GetFileName(project_file) : "";
        if (fname && fname[0]) {
            char label[512];
            snprintf(label, sizeof(label), "Scene: %s", fname);
            draw_text_fit(label, 170, 14, (float)width - 390.0f, 12, COLOR_MUTED);
        }
    }
    play_bounds = (Rectangle){ (float)width - 100.0f, 8.0f, 88.0f, 40.0f };
    save_bounds = (Rectangle){ play_bounds.x - 96.0f, 8.0f, 88.0f, 40.0f };
    /* Toolbar butonlari */
    {
        int ctrl_s = control_down() && IsKeyPressed(KEY_S) && !shift_down() &&
                     !ui->rename_active && ui->active_transform_field < 0 &&
                     !ui->sig_target_edit && !ui->scene_name_editing &&
                     !ui->ui2d_label_edit;
        int do_save = GuiButton(save_bounds, "Save") || ctrl_s;
        if (do_save) {
            /* Aktif sahneyi kaydet */
            int ok_scene = save_scene(scene, project_file, feedback, feedback_capacity,
                       feedback_until);
            /* game_settings her zaman project.gcdata'ya ayrica kaydet */
            if (strcmp(project_file, ui->project_file) != 0) {
                int ok_project = save_scene(ui->project_scene, ui->project_file,
                           feedback, feedback_capacity, feedback_until);
                if (ok_scene && ok_project)
                    set_feedback(feedback, feedback_capacity, feedback_until,
                                 "Scene and project saved");
                else if (ok_scene)
                    set_feedback(feedback, feedback_capacity, feedback_until,
                                 "Scene saved (project save failed)");
            }
        }
    }
    if (GuiButton(play_bounds, "Play"))
        play_requested = 1;
    if (ui->snap_menu_open || ui->add_menu_open) GuiLock();

    draw_scene_tabs(ui, layout,
        (ui->snap_menu_open || ui->add_menu_open) ? NULL : scene_tabs,
        scene_tab_count, active_scene_tab, create_scene_requested,
        delete_scene_requested);
    draw_panel(layout.tree, "Scene Tree");
    draw_panel(layout.assets, "Project Explorer");
    draw_panel(layout.inspector,
        ui->inspector_tab == 1 ? "Signals" :
        ui->inspector_tab == 2 ? "Settings" : "Inspector");
    if (ui->scene_mode == UI_SCENE_MODE_2D) {
        const char *pr = GetDirectoryPath(ui->project_file);
        draw_2d_canvas(layout.viewport, &ui->game_settings,
                       canvas_background, scene, ui,
                       pr && pr[0] ? pr : ".", project_file,
                       feedback, feedback_capacity, feedback_until);
    }
    draw_scene_tree(ui, scene, project_file, layout, feedback,
                    feedback_capacity, feedback_until);
    if (!ui->snap_menu_open && !ui->add_menu_open)
        draw_project_assets(ui, layout);

    draw_inspector_tabs((Rectangle){ layout.inspector.x + 8.0f,
                                     layout.inspector.y + 39.0f,
                                     layout.inspector.width - 16.0f, 40.0f },
                        ui);
    if (ui->inspector_tab == 2)
        draw_settings_tabs(layout.inspector, ui);
    if (previous_inspector_tab != ui->inspector_tab) {
        if (ui->active_transform_field >= 0)
            finish_transform_edit(ui, scene, project_file, feedback,
                                  feedback_capacity, feedback_until, 1);
        ui->inspector_scroll = 0.0f;
        ui->theme_dropdown_edit_mode = 0;
        ui->skybox_dropdown_edit_mode = 0;
    }
    inspector_body = inspector_content_bounds(layout.inspector,
                                               ui->inspector_tab == 2);
    inspector_scrollbar = (Rectangle) {
        layout.inspector.x + layout.inspector.width - 15.0f,
        inspector_body.y + 2.0f, 12.0f,
        fmaxf(0.0f, inspector_body.height - 4.0f)
    };
    {
        float max_scroll = fmaxf(0.0f,
            inspector_content_height(ui, scene) - inspector_body.height);
        if (point_inside(inspector_body, mouse) &&
            !point_inside(inspector_scrollbar, mouse))
            ui->inspector_scroll -= GetMouseWheelMove() * 42.0f;
        if (ui->inspector_scroll < 0.0f) ui->inspector_scroll = 0.0f;
        if (ui->inspector_scroll > max_scroll)
            ui->inspector_scroll = max_scroll;

        if (!ui->snap_menu_open && !ui->add_menu_open) {
            int lock_controls = !point_inside(inspector_body, mouse) ||
                point_inside(inspector_scrollbar, mouse);
            BeginScissorMode((int)inspector_body.x, (int)inspector_body.y,
                             (int)inspector_body.width,
                             (int)inspector_body.height);
            if (lock_controls) GuiLock();
            if (ui->inspector_tab == 0)
                draw_inspector(ui, scene, project_file, inspector_controls,
                               ui->inspector_scroll, feedback,
                               feedback_capacity, feedback_until);
            else if (ui->inspector_tab == 1)
                draw_signals(ui, scene, project_file, inspector_controls,
                             ui->inspector_scroll,
                             scene_tabs, scene_tab_count,
                             feedback, feedback_capacity, feedback_until);
            else
                draw_settings(ui, scene, project_file, inspector_controls,
                              ui->inspector_scroll, feedback,
                              feedback_capacity, feedback_until);
            if (lock_controls) GuiUnlock();
            EndScissorMode();
        }
        /* Signals dropdown scissor disinda -- her zaman onde */
        if (!ui->snap_menu_open && !ui->add_menu_open &&
            ui->inspector_tab == 1)
            draw_signals_dropdown(ui, scene, project_file,
                                  inspector_controls,
                                  scene_tabs, scene_tab_count,
                                  feedback, feedback_capacity,
                                  feedback_until);

        if (!ui->snap_menu_open && !ui->add_menu_open)
            draw_vertical_scrollbar(
                inspector_scrollbar, &ui->inspector_scroll,
                inspector_content_height(ui, scene), max_scroll);
    }

    if (!ui->snap_menu_open && !ui->add_menu_open)
        draw_skybox_preset_overlay(ui, scene, project_file, feedback,
                                   feedback_capacity, feedback_until);

    DrawRectangle(0, height - (int)UI_STATUS_HEIGHT, width,
                  (int)UI_STATUS_HEIGHT, COLOR_PANEL_HEADER);
    DrawLine(0, height - (int)UI_STATUS_HEIGHT, width,
             height - (int)UI_STATUS_HEIGHT, COLOR_BORDER);
    if (feedback && feedback_capacity && feedback[0] &&
        feedback_until && GetTime() < *feedback_until)
        draw_text(feedback, 12, height - 18, 11, COLOR_TEXT);
    else
        draw_text("Ready", 12, height - 18, 11, COLOR_MUTED);
    {
        const char *hint = ui->scene_tree_focused
            ? "Tree: Up/Down | Home/End | F2 rename | Del delete"
            : "Ctrl+S Save | RClick Cursor | Shift+RClick Move | Shift+S Snap | P Start";
        int hint_w = (int)(strlen(hint) * 6.5f);
        int hint_x = width - hint_w - 12;
        if (hint_x < 260) hint_x = 260;
        if (hint_x < width - 40)
            draw_text_fit(hint, hint_x, height - 19,
                          (float)(width - hint_x - 8), 11, COLOR_MUTED);
    }
    if (has_cursor && *has_cursor) spawn_position = *cursor_position;
    else spawn_position.x += 2.0f;
    if (ui->snap_menu_open || ui->add_menu_open) {
        GuiUnlock();
        if (ui->snap_menu_open) {
            draw_snap_menu(ui, scene, project_file, width, height,
                           cursor_position, has_cursor, feedback,
                           feedback_capacity, feedback_until);
        } else {
            draw_add_menu(ui, scene, project_file, width, height,
                          spawn_position, layout.tree.height - 91.0f,
                          feedback, feedback_capacity, feedback_until);
        }
    }
    if (ui->asset_drag_active &&
        IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
        if (!ui->snap_menu_open && !ui->add_menu_open &&
            point_inside(layout.viewport, mouse)) {
            if (ui->scene_mode == UI_SCENE_MODE_2D &&
                project_asset_category_for_path(ui->selected_asset_path) ==
                    PROJECT_ASSET_TEXTURE) {
                float avail_w = fmaxf(1.0f, layout.viewport.width - 48.0f);
                float avail_h = fmaxf(1.0f, layout.viewport.height - 70.0f);
                float rw = (float)ui->game_settings.render_width;
                float rh = (float)ui->game_settings.render_height;
                float scale = fminf(avail_w / rw, avail_h / rh);
                Rectangle canvas = {
                    layout.viewport.x + (layout.viewport.width - rw * scale) * 0.5f,
                    layout.viewport.y + (layout.viewport.height - rh * scale) * 0.5f,
                    rw * scale, rh * scale
                };
                if (scale > 0.0f && point_inside(canvas, mouse)) {
                    create_ui_image_entity_at(
                        ui, scene, project_file,
                        layout.tree.height - 91.0f,
                        ui->selected_asset_path,
                        (mouse.x - canvas.x) / scale,
                        (mouse.y - canvas.y) / scale, 1,
                        feedback, feedback_capacity, feedback_until);
                } else {
                    set_feedback(feedback, feedback_capacity,
                                 feedback_until,
                                 "Drop the texture on the 2D canvas");
                }
            } else {
                apply_project_asset_drop(ui, scene, project_file, focus,
                                         cursor_position, has_cursor,
                                         layout.tree.height - 91.0f,
                                         feedback, feedback_capacity,
                                         feedback_until);
            }
        }
        ui->asset_drag_active = 0;
    }
    draw_text_tooltip(width, height);
    return (ui->snap_menu_open || ui->add_menu_open) ? 0 : play_requested;
}
