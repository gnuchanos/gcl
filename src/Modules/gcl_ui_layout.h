#ifndef GCL_UI_LAYOUT_H
#define GCL_UI_LAYOUT_H

#include <stddef.h>

#define GCL_UI_MAX_ELEMENTS 128
#define GCL_UI_NAME_SIZE 64
#define GCL_UI_TEXT_SIZE 128
#define GCL_UI_MARKER "// GCL_UI_LAYOUT_V1"

typedef enum {
    GCL_UI_PANEL,
    GCL_UI_LABEL,
    GCL_UI_BUTTON
} GclUiKind;

typedef struct {
    GclUiKind kind;
    char name[GCL_UI_NAME_SIZE];
    char text[GCL_UI_TEXT_SIZE];
    int x, y, width, height;
    int parent; /* -1 denotes the layout root */
} GclUiElement;

typedef struct {
    int count;
    GclUiElement elements[GCL_UI_MAX_ELEMENTS];
} GclUiLayout;

int gcl_ui_valid_name(const char *name);
int gcl_ui_save(const char *project, const char *name, const GclUiLayout *layout,
                char *message, size_t capacity);
int gcl_ui_load(const char *project, const char *name, GclUiLayout *layout,
                char *message, size_t capacity);
#endif
