#ifndef GCL_ENGINE_UI_H
#define GCL_ENGINE_UI_H

#include "gcl_scene.h"

#include "raylib.h"

#include <stddef.h>

typedef struct {
    size_t selected_entity;
    GclEntity *selected_entities;
    size_t selected_entity_count;
    size_t selected_entity_capacity;
    size_t selection_anchor;
    int inspector_tab;
    int settings_tab;
    int scene_mode;
    int active_transform_field;
    int rename_active;
    int snap_menu_open;
    int add_menu_open;
    int camera_dropdown_edit_mode;
    int theme_dropdown_edit_mode;
    int skybox_dropdown_edit_mode;
    size_t selected_light_index;
    char rename_text[128];
    char transform_text[32];
    char selected_asset_path[GCL_SCENE_MATERIAL_TEXTURE_CAPACITY];
    float transform_value;
    float tree_scroll;
    float project_scroll;
    int project_asset_category;
    float inspector_scroll;
    float scene_tabs_scroll;
    size_t scene_tabs_active_index;
    int scene_tabs_active_index_valid;
    float orbit_sensitivity;
    Rectangle skybox_preset_bounds;
    int skybox_preset_bounds_valid;
    int show_grid;
    int scene_tree_focused;
    int import_requested;
    int scene_assets_changed;
    GclGameSettings game_settings;
    GclSceneSettings scene_settings;
    GclScene *project_scene;
    char project_file[4096];
    int asset_drag_active;
    int scene_rename_requested;
    char  scene_rename_buf[64];
    /* Signals dropdown state — scissor disinda cizim icin */
    int   sig_action_open;
    float sig_dropdown_y;    /* ekran koordinati */
    int   sig_dropdown_av;   /* secili deger     */
    int ui2d_label_edit;
    int btn_anchor_edit;
    int img_anchor_edit;
    int sig_target_edit;
    int scene_name_editing;
} GclEngineUi;

typedef struct {
    char name[64];
} GclEngineSceneTab;

int gcl_engine_ui_init(GclEngineUi *ui, GclScene *project_scene,
                       const char *project_file, const GclScene *scene);
void gcl_engine_ui_shutdown(GclEngineUi *ui);
void gcl_engine_ui_scene_changed(GclEngineUi *ui, const GclScene *scene);
void gcl_engine_ui_select_entity(GclEngineUi *ui, const GclScene *scene,
                                 GclEntity entity);
int gcl_engine_ui_show_grid(const GclEngineUi *ui);
int gcl_engine_ui_is_2d(const GclEngineUi *ui);
float gcl_engine_ui_orbit_sensitivity(const GclEngineUi *ui);
void gcl_engine_ui_get_game_settings(const GclEngineUi *ui,
                                     GclGameSettings *out_settings);
int gcl_engine_ui_mouse_in_viewport(const GclEngineUi *ui, int width, int height,
                                    Vector2 mouse);
int gcl_engine_ui_draw(GclEngineUi *ui, GclScene *scene,
                       const char *project_file, Vector3 focus,
                       Texture2D canvas_background,
                       const GclEngineSceneTab *scene_tabs,
                       size_t scene_tab_count, size_t *active_scene_tab,
                       int *create_scene_requested,
                       int *delete_scene_requested,
                       Vector3 *cursor_position, int *has_cursor,
                       char *feedback, size_t feedback_capacity,
                       double *feedback_until);

#endif
