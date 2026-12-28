#include "gcl_ui_layout.h"
#include "raylib.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define ui_getcwd _getcwd
#else
#include <unistd.h>
#define ui_getcwd getcwd
#endif

#define UI_FIELDS 8
#define UI_W 640
#define UI_H 480

typedef struct {
    GclUiLayout layout;
    int selected, focus, dragging, resizing, dirty, scroll;
    int drag_x, drag_y, orig_x, orig_y, orig_w, orig_h;
    char project[1024], name[GCL_UI_NAME_SIZE], message[256];
    char fields[UI_FIELDS][1024];
} Editor;

static const Color bg = {25, 28, 35, 255};
static const Color panel = {35, 39, 48, 255};
static const Color edge = {62, 68, 80, 255};
static const Color ink = {226, 231, 240, 255};
static const Color muted = {155, 165, 181, 255};
static const Color accent = {77, 145, 239, 255};

static int hit(Rectangle r) {
    return CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}
static Rectangle box(float x, float y, float w, float h) {
    Rectangle r = {x, y, w, h};
    return r;
}
static void label(float x, float y, const char *s, int size, Color color) {
    DrawText(s, (int)x, (int)y, size, color);
}
static int button(Rectangle r, const char *s, int active) {
    DrawRectangleRec(r, active ? (Color){49, 83, 132, 255} : edge);
    DrawRectangleLinesEx(r, 1, active ? accent : (Color){79, 86, 99, 255});
    int tw = MeasureText(s, 16);
    label(r.x + (r.width - tw) / 2, r.y + (r.height - 16) / 2, s, 16, ink);
    return hit(r);
}
static void sync_fields(Editor *ed) {
    if (ed->selected < 0 || ed->selected >= ed->layout.count) return;
    GclUiElement *e = &ed->layout.elements[ed->selected];
    snprintf(ed->fields[2], sizeof(ed->fields[2]), "%s", e->name);
    snprintf(ed->fields[3], sizeof(ed->fields[3]), "%s", e->text);
    snprintf(ed->fields[4], sizeof(ed->fields[4]), "%d", e->x);
    snprintf(ed->fields[5], sizeof(ed->fields[5]), "%d", e->y);
    snprintf(ed->fields[6], sizeof(ed->fields[6]), "%d", e->width);
    snprintf(ed->fields[7], sizeof(ed->fields[7]), "%d", e->height);
}
static void select_element(Editor *ed, int i) {
    ed->selected = i;
    ed->focus = -1;
    sync_fields(ed);
}
static void add_element(Editor *ed, GclUiKind kind) {
    if (ed->layout.count >= GCL_UI_MAX_ELEMENTS) {
        snprintf(ed->message, sizeof(ed->message), "Element limit reached.");
        return;
    }
    int parent = -1;
    if (ed->selected >= 0 && ed->layout.elements[ed->selected].kind == GCL_UI_PANEL)
        parent = ed->selected;
    int i = ed->layout.count++;
    GclUiElement *e = &ed->layout.elements[i];
    memset(e, 0, sizeof(*e));
    e->kind = kind;
    e->parent = parent;
    const char *kind_name = kind == GCL_UI_PANEL ? "Panel" : kind == GCL_UI_LABEL ? "Label" : "Button";
    snprintf(e->name, sizeof(e->name), "%s%d", kind_name, i + 1);
    snprintf(e->text, sizeof(e->text), "%s", kind_name);
    e->x = parent >= 0 ? ed->layout.elements[parent].x + 12 : 24 + (i % 5) * 12;
    e->y = parent >= 0 ? ed->layout.elements[parent].y + 24 : 24 + (i % 5) * 12;
    e->width = kind == GCL_UI_PANEL ? 240 : 120;
    e->height = kind == GCL_UI_PANEL ? 160 : 32;
    select_element(ed, i);
    ed->dirty = 1;
}
static void delete_element(Editor *ed) {
    int i = ed->selected;
    if (i < 0 || i >= ed->layout.count) return;
    int parent = ed->layout.elements[i].parent;
    for (int j = i + 1; j < ed->layout.count; j++) {
        GclUiElement *e = &ed->layout.elements[j];
        if (e->parent == i) e->parent = parent;
        else if (e->parent > i) e->parent--;
    }
    memmove(&ed->layout.elements[i], &ed->layout.elements[i + 1],
            (size_t)(ed->layout.count - i - 1) * sizeof(GclUiElement));
    ed->layout.count--;
    select_element(ed, ed->layout.count ? (i < ed->layout.count ? i : ed->layout.count - 1) : -1);
    ed->dirty = 1;
}
static void save_layout(Editor *ed) {
    if (ed->focus == 0) snprintf(ed->project, sizeof(ed->project), "%s", ed->fields[0]);
    if (ed->focus == 1) snprintf(ed->name, sizeof(ed->name), "%.*s", (int)sizeof(ed->name) - 1, ed->fields[1]);
    if (gcl_ui_save(ed->project, ed->name, &ed->layout, ed->message, sizeof(ed->message)))
        ed->dirty = 0;
}
static void move_descendants(Editor *ed, int parent, int dx, int dy) {
    for (int i = parent + 1; i < ed->layout.count; i++) {
        int p = ed->layout.elements[i].parent;
        while (p >= 0 && p != parent) p = ed->layout.elements[p].parent;
        if (p == parent) {
            ed->layout.elements[i].x += dx;
            ed->layout.elements[i].y += dy;
        }
    }
}
static void position_element(Editor *ed, int x, int y) {
    GclUiElement *e = &ed->layout.elements[ed->selected];
    int dx = x - e->x, dy = y - e->y;
    e->x = x;
    e->y = y;
    move_descendants(ed, ed->selected, dx, dy);
}
static void commit_field(Editor *ed) {
    int f = ed->focus;
    if (f < 0) return;
    if (f == 0) snprintf(ed->project, sizeof(ed->project), "%s", ed->fields[0]);
    else if (f == 1) {
        if (strlen(ed->fields[1]) < sizeof(ed->name))
            snprintf(ed->name, sizeof(ed->name), "%s", ed->fields[1]);
        else snprintf(ed->message, sizeof(ed->message), "UI name is too long.");
    } else if (ed->selected >= 0 && ed->selected < ed->layout.count) {
        GclUiElement *e = &ed->layout.elements[ed->selected];
        if (f == 2 || f == 3) {
            char *dst = f == 2 ? e->name : e->text;
            size_t cap = f == 2 ? sizeof(e->name) : sizeof(e->text);
            snprintf(dst, cap, "%.*s", (int)cap - 1, ed->fields[f]);
            if (f == 2 && !dst[0]) snprintf(dst, cap, "Element");
        } else {
            char *end = NULL;
            long value = strtol(ed->fields[f], &end, 10);
            if (end != ed->fields[f] && !*end && value >= 0 && value <= 10000) {
                if (f == 4) position_element(ed, (int)value, e->y);
                if (f == 5) position_element(ed, e->x, (int)value);
                if (f == 6 && value > 0) e->width = (int)value;
                if (f == 7 && value > 0) e->height = (int)value;
            } else snprintf(ed->message, sizeof(ed->message), "Use a non-negative integer.");
        }
        ed->dirty = 1;
        sync_fields(ed);
    }
    ed->focus = -1;
}
static int depth(const GclUiLayout *layout, int i) {
    int d = 0;
    while (i >= 0 && d < GCL_UI_MAX_ELEMENTS) {
        i = layout->elements[i].parent;
        if (i >= 0) d++;
    }
    return d;
}
static void field(Editor *ed, int id, Rectangle r) {
    if (hit(r)) {
        if (ed->focus != id) commit_field(ed);
        ed->focus = id;
        if (id == 0) snprintf(ed->fields[id], sizeof(ed->fields[id]), "%s", ed->project);
        if (id == 1) snprintf(ed->fields[id], sizeof(ed->fields[id]), "%s", ed->name);
    }
    DrawRectangleRec(r, bg);
    DrawRectangleLinesEx(r, 1, ed->focus == id ? accent : edge);
    BeginScissorMode((int)r.x + 4, (int)r.y + 2, (int)r.width - 8, (int)r.height - 4);
    label(r.x + 6, r.y + 6, ed->fields[id], 16, ink);
    EndScissorMode();
}
static void edit_keys(Editor *ed) {
    if (ed->focus < 0) {
        while (GetCharPressed() > 0) {}
        return;
    }
    char *s = ed->fields[ed->focus];
    size_t n = strlen(s);
    int ch;
    while ((ch = GetCharPressed()) > 0) {
        if (ch >= 32 && ch <= 126 && n + 1 < sizeof(ed->fields[0])) {
            s[n++] = (char)ch;
            s[n] = 0;
        }
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && n) s[--n] = 0;
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_TAB)) commit_field(ed);
    if (IsKeyPressed(KEY_ESCAPE)) {
        ed->focus = -1;
        sync_fields(ed);
    }
}
static void load_layout(Editor *ed) {
    if (ed->focus >= 0) commit_field(ed);
    GclUiLayout loaded;
    if (gcl_ui_load(ed->project, ed->name, &loaded, ed->message, sizeof(ed->message))) {
        ed->layout = loaded;
        ed->dirty = 0;
        select_element(ed, loaded.count ? 0 : -1);
    }
}
static Rectangle element_rect(const GclUiElement *e, Rectangle canvas, float scale) {
    return box(canvas.x + e->x * scale, canvas.y + e->y * scale,
               e->width * scale, e->height * scale);
}
static void canvas_view(Editor *ed, Rectangle area) {
    float sx = (area.width - 24) / UI_W;
    float sy = (area.height - 24) / UI_H;
    float scale = sx < sy ? sx : sy;
    if (scale <= 0) return;
    Rectangle canvas = box(area.x + (area.width - UI_W * scale) / 2,
                           area.y + (area.height - UI_H * scale) / 2,
                           UI_W * scale, UI_H * scale);
    DrawRectangleRec(canvas, (Color){247, 247, 247, 255});
    BeginScissorMode((int)canvas.x, (int)canvas.y, (int)canvas.width, (int)canvas.height);
    for (int i = 0; i < ed->layout.count; i++) {
        GclUiElement *e = &ed->layout.elements[i];
        Rectangle r = element_rect(e, canvas, scale);
        if (e->kind == GCL_UI_PANEL) {
            DrawRectangleRec(r, (Color){224, 224, 224, 255});
            DrawRectangleLinesEx(r, 1, GRAY);
        } else if (e->kind == GCL_UI_BUTTON) {
            DrawRectangleRec(r, (Color){207, 215, 225, 255});
            DrawRectangleLinesEx(r, 1, DARKGRAY);
        }
        int fs = (int)(16 * scale);
        if (fs < 9) fs = 9;
        label(r.x + 4, r.y + (r.height - fs) / 2, e->text, fs, DARKGRAY);
    }
    if (ed->selected >= 0 && ed->selected < ed->layout.count) {
        Rectangle r = element_rect(&ed->layout.elements[ed->selected], canvas, scale);
        DrawRectangleLinesEx(r, 2, accent);
        DrawRectangle((int)(r.x + r.width - 7), (int)(r.y + r.height - 7), 7, 7, accent);
    }
    EndScissorMode();
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(GetMousePosition(), canvas)) {
        int found = -1;
        for (int i = ed->layout.count - 1; i >= 0; i--)
            if (CheckCollisionPointRec(GetMousePosition(), element_rect(&ed->layout.elements[i], canvas, scale))) {
                found = i; break;
            }
        if (ed->focus >= 0) commit_field(ed);
        select_element(ed, found);
        if (found >= 0) {
            GclUiElement *e = &ed->layout.elements[found];
            Rectangle r = element_rect(e, canvas, scale);
            Vector2 m = GetMousePosition();
            ed->resizing = m.x >= r.x + r.width - 10 && m.y >= r.y + r.height - 10;
            ed->dragging = 1;
            ed->drag_x = (int)m.x; ed->drag_y = (int)m.y;
            ed->orig_x = e->x; ed->orig_y = e->y;
            ed->orig_w = e->width; ed->orig_h = e->height;
        }
    }
    if (ed->dragging && ed->selected >= 0 && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        Vector2 m = GetMousePosition();
        int dx = (int)((m.x - ed->drag_x) / scale);
        int dy = (int)((m.y - ed->drag_y) / scale);
        GclUiElement *e = &ed->layout.elements[ed->selected];
        if (ed->resizing) {
            e->width = ed->orig_w + dx > 8 ? ed->orig_w + dx : 8;
            e->height = ed->orig_h + dy > 8 ? ed->orig_h + dy : 8;
        } else {
            int x = ed->orig_x + dx > 0 ? ed->orig_x + dx : 0;
            int y = ed->orig_y + dy > 0 ? ed->orig_y + dy : 0;
            position_element(ed, x, y);
        }
        if (dx || dy) ed->dirty = 1;
        sync_fields(ed);
    }
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) ed->dragging = ed->resizing = 0;
}

int gcl_ui_editor_run(const char *project) {
    Editor ed = {0};
    ed.selected = ed.focus = -1;
    if (project) snprintf(ed.project, sizeof(ed.project), "%s", project);
    else if (!ui_getcwd(ed.project, sizeof(ed.project))) snprintf(ed.project, sizeof(ed.project), ".");
    snprintf(ed.name, sizeof(ed.name), "ui");
    snprintf(ed.message, sizeof(ed.message), "Select a control or add one from the left.");
    snprintf(ed.fields[0], sizeof(ed.fields[0]), "%s", ed.project);
    snprintf(ed.fields[1], sizeof(ed.fields[1]), "%s", ed.name);
    GclUiLayout existing;
    char load_message[256];
    if (gcl_ui_load(ed.project, ed.name, &existing, load_message, sizeof(load_message))) {
        ed.layout = existing;
        select_element(&ed, existing.count ? 0 : -1);
        snprintf(ed.message, sizeof(ed.message), "%s", load_message);
    }
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(1200, 760, "GCL UI Editor");
    if (!IsWindowReady()) return 1;
    SetWindowMinSize(920, 580);
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    while (!WindowShouldClose()) {
        if (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)) {
            if (IsKeyPressed(KEY_S)) {
                if (ed.focus >= 0) commit_field(&ed);
                save_layout(&ed);
            }
        }
        if (ed.focus < 0 && IsKeyPressed(KEY_DELETE)) delete_element(&ed);
        edit_keys(&ed);
        if (ed.focus >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) commit_field(&ed);
        int w = GetScreenWidth(), h = GetScreenHeight();
        float left = 205, right = 260, top = 80, bottom = 30;
        Rectangle area = box(left, top, w - left - right, h - top - bottom);
        BeginDrawing();
        ClearBackground(bg);
        DrawRectangle(0, 0, w, (int)top, panel);
        DrawRectangle(0, (int)top, (int)left, h - (int)(top + bottom), panel);
        DrawRectangle(w - (int)right, (int)top, (int)right, h - (int)(top + bottom), panel);
        DrawRectangle(0, h - (int)bottom, w, (int)bottom, panel);
        label(12, 8, "GCL UI Editor", 18, ink);
        label(155, 8, "Project", 14, muted);
        field(&ed, 0, box(155, 27, w - 570, 30));
        label(w - 405, 8, "UI name", 14, muted);
        field(&ed, 1, box(w - 405, 27, 130, 30));
        if (button(box(w - 265, 27, 65, 30), "Load", 0)) load_layout(&ed);
        if (button(box(w - 190, 27, 80, 30), "Save", 1)) {
            if (ed.focus >= 0) commit_field(&ed);
            save_layout(&ed);
        }
        label(12, top + 12, "Add control", 18, ink);
        const char *types[] = {"Panel", "Label", "Button"};
        for (int i = 0; i < 3; i++)
            if (button(box(12, top + 40 + i * 35, left - 24, 28), types[i], 0))
                add_element(&ed, (GclUiKind)i);
        label(12, top + 155, "Scene tree", 18, ink);
        if (button(box(8, top + 178, left - 16, 23), "UI root", ed.selected < 0))
            select_element(&ed, -1);
        Rectangle tree = box(0, top + 205, left, h - top - 245);
        if (CheckCollisionPointRec(GetMousePosition(), tree)) {
            ed.scroll -= (int)GetMouseWheelMove() * 3;
            int maxscroll = ed.layout.count - (int)(tree.height / 23);
            if (maxscroll < 0) maxscroll = 0;
            if (ed.scroll < 0) ed.scroll = 0;
            if (ed.scroll > maxscroll) ed.scroll = maxscroll;
        }
        BeginScissorMode(0, (int)tree.y, (int)tree.width, (int)tree.height);
        for (int i = ed.scroll; i < ed.layout.count; i++) {
            float y = tree.y + (i - ed.scroll) * 23;
            if (y + 23 > tree.y + tree.height) break;
            Rectangle row = box(4, y, left - 8, 23);
            if (i == ed.selected) DrawRectangleRec(row, (Color){49, 83, 132, 255});
            int d = depth(&ed.layout, i);
            label(10 + (d < 8 ? d : 8) * 12, y + 3, ed.layout.elements[i].name, 15, ink);
            if (hit(row) && CheckCollisionPointRec(GetMousePosition(), tree)) {
                if (ed.focus >= 0) commit_field(&ed);
                select_element(&ed, i);
            }
        }
        EndScissorMode();
        DrawRectangleLinesEx(area, 1, edge);
        canvas_view(&ed, area);
        float rx = w - right + 12;
        label(rx, top + 12, "Inspector", 18, ink);
        if (ed.selected >= 0) {
            const char *titles[] = {"Name", "Text", "X", "Y", "Width", "Height"};
            for (int i = 0; i < 6; i++) {
                float y = top + 45 + i * 58;
                label(rx, y, titles[i], 14, muted);
                field(&ed, i + 2, box(rx, y + 18, right - 24, 30));
            }
            if (button(box(rx, top + 405, right - 24, 30), "Delete control", 0)) delete_element(&ed);
            if (ed.selected >= 0 && ed.layout.elements[ed.selected].kind == GCL_UI_BUTTON) {
                char id[64];
                snprintf(id, sizeof(id), "Action ID: %d", ed.selected + 1);
                label(rx, top + 445, id, 15, muted);
            }
        } else label(rx, top + 48, "Select a control.", 16, muted);
        label(10, h - 22, ed.message, 15, muted);
        if (ed.dirty) label(w - 90, h - 22, "Modified", 15, accent);
        EndDrawing();
    }
    CloseWindow();
    return 0;
}
