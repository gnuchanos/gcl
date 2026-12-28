#include "gcl_ide_internal.h"

/* ---------------------------------------------------------------------------
   New Project panel — English-only, compact, theme-aware.
   Panel auto-sizes to fit content; no text overflows the panel.
   GCL projects can optionally include Raylib.
   ------------------------------------------------------------------------- */

void ide_new_project_open(Editor *ed) {
    ed->project_dialog_open = 1;
    ed->project_name_input[0] = '\0';
    ed->new_project_gcl_scene = 0;
    ed->new_project_gcl_raylib = 0;
    ed->new_project_scroll = 0;
    if (!ed->new_project_path[0]) {
        if (ed->current_project[0]) snprintf(ed->new_project_path, sizeof(ed->new_project_path), "%s", ed->current_project);
        else snprintf(ed->new_project_path, sizeof(ed->new_project_path), "%s", ed->cwd);
    }
    ed->active_textbox = 3;
    ed->text_caret_projname = 0;
    ed->text_sel_projname = 0;
    ed->text_caret_projpath = strlen(ed->new_project_path);
    ed->text_sel_projpath = ed->text_caret_projpath;
}

void ide_new_project_input(Editor *ed, int ctrl) {
    (void)ctrl;
    if (!ed->project_dialog_open) return;
    if (ed->active_textbox == 3)
        textbox_process(ed->project_name_input, sizeof(ed->project_name_input),
                        &ed->text_caret_projname, &ed->text_sel_projname);
    if (ed->active_textbox == 4)
        textbox_process(ed->new_project_path, sizeof(ed->new_project_path),
                        &ed->text_caret_projpath, &ed->text_sel_projpath);
    if (IsKeyPressed(KEY_ESCAPE)) {
        ed->project_dialog_open = 0;
        ed->active_textbox = -1;
        return;
    }
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
        run_project_dialog(ed);
        return;
    }
}

/* The form uses one set of measured rows for drawing and hit testing. */
void ide_new_project_draw(Editor *ed, int w, int h, int fs, const GclIdeTheme *t) {
    if (!ed->project_dialog_open) return;
    DrawRectangle(0, 0, w, h, (Color){0, 0, 0, 190});

    int pad = 16, gap = 12;
    int label_h = fs + 4, control_h = fs + 14;
    int header_h = fs + 24, footer_h = control_h + 2 * pad;
    int content_h = 4 * (label_h + 6 + control_h) + 3 * gap + 2 * pad;
    int pw = (int)fminf(640, w - 24);
    int ph = (int)fminf(header_h + footer_h + content_h, h - 24);
    if (pw < 100 || ph < header_h + footer_h + 20) return;
    int x = (w - pw) / 2, y = (h - ph) / 2;
    draw_panel_frame((Rectangle){x, y, pw, ph}, "New Project", t, fs);

    int top = y + header_h, bottom = y + ph - footer_h;
    int viewport_h = bottom - top;
    int scroll_w = content_h > viewport_h ? 10 : 0;
    int cx = x + pad, cw = pw - 2 * pad - scroll_w;
    int max_scroll = (int)fmaxf(0, content_h - viewport_h);
    if (ed->new_project_scroll > max_scroll) ed->new_project_scroll = max_scroll;
    if (ed->new_project_scroll < 0) ed->new_project_scroll = 0;
    Rectangle viewport = {x + 4, top, pw - 8, viewport_h};
    if (CheckCollisionPointRec(GetMousePosition(), viewport)) {
        ed->new_project_scroll -= (int)(GetMouseWheelMove() * (control_h + gap));
        if (ed->new_project_scroll < 0) ed->new_project_scroll = 0;
        if (ed->new_project_scroll > max_scroll) ed->new_project_scroll = max_scroll;
    }

    BeginScissorMode(cx, top, cw, viewport_h);
    int cy = top + pad - ed->new_project_scroll;
    ui_text_fit("Name", (Rectangle){cx, cy, cw, label_h}, fs, t->text);
    cy += label_h + 6;
    if (ui_label_textbox((Rectangle){cx, cy, cw, control_h}, ed->project_name_input,
        sizeof(ed->project_name_input), ed->active_textbox == 3,
        &ed->text_caret_projname, &ed->text_sel_projname, t, fs)) ed->active_textbox = 3;
    cy += control_h + gap;

    ui_text_fit("Location", (Rectangle){cx, cy, cw, label_h}, fs, t->text);
    cy += label_h + 6;
    int browse_w = MeasureText("Browse", fs) + 24;
    int path_w = cw - browse_w - 8;
    if (path_w < 40) { path_w = cw; browse_w = 0; }
    if (ui_label_textbox((Rectangle){cx, cy, path_w, control_h}, ed->new_project_path,
        sizeof(ed->new_project_path), ed->active_textbox == 4,
        &ed->text_caret_projpath, &ed->text_sel_projpath, t, fs)) ed->active_textbox = 4;
    if (browse_w && ui_button((Rectangle){cx + path_w + 8, cy, browse_w, control_h}, "Browse", t, fs)) {
        char chosen[sizeof(ed->new_project_path)] = "";
        if (gcl_ide_native_dialog_folder(chosen, sizeof(chosen)) && chosen[0]) {
            snprintf(ed->new_project_path, sizeof(ed->new_project_path), "%s", chosen);
            ed->text_caret_projpath = ed->text_sel_projpath = strlen(ed->new_project_path);
            ed->active_textbox = 4;
        }
    }
    cy += control_h + gap;

    ui_text_fit("GCL / Raylib", (Rectangle){cx, cy, cw, label_h}, fs, t->text);
    cy += label_h + 6;
    if (ui_state_button((Rectangle){cx, cy, cw, control_h},
        ed->new_project_gcl_raylib ? "Raylib: Enabled" : "Raylib: Disabled",
        ed->new_project_gcl_raylib, 1, t, fs))
        ed->new_project_gcl_raylib = !ed->new_project_gcl_raylib;
    cy += control_h + gap;

    ui_text_fit("Scene type", (Rectangle){cx, cy, cw, label_h}, fs, t->text);
    cy += label_h + 6;
    const char *types[] = {"Empty", "2D", "3D"};
    int cell = (cw - 16) / 3;
    for (int i = 0; i < 3; i++) {
        Rectangle r = {cx + i * (cell + 8), cy, cell, control_h};
        if (ui_state_button(r, types[i], ed->new_project_gcl_scene == i,
                            ed->new_project_gcl_raylib, t, fs))
            ed->new_project_gcl_scene = i;
    }
    EndScissorMode();

    if (scroll_w) {
        float scroll = (float)ed->new_project_scroll;
        ui_vertical_scrollbar((Rectangle){x + pw - pad, top, 6, viewport_h},
            content_h, viewport_h, &scroll, &ed->new_project_scroll_dragging, 0, t);
        ed->new_project_scroll = (int)roundf(scroll);
    }
    int by = bottom + pad;
    int ok_w = MeasureText("OK", fs) + 24, cancel_w = MeasureText("Cancel", fs) + 24;
    int right = x + pw - pad;
    if (ui_button((Rectangle){right - cancel_w, by, cancel_w, control_h}, "Cancel", t, fs)) {
        ed->project_dialog_open = 0;
        ed->active_textbox = -1;
    }
    if (ui_button((Rectangle){right - cancel_w - 8 - ok_w, by, ok_w, control_h}, "OK", t, fs))
        run_project_dialog(ed);
}
