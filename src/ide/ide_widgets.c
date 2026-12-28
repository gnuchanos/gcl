#include "gcl_ide_internal.h"
#include "gcl_ide_clipboard.h"

/* ---------------------------------------------
   Widgets
   --------------------------------------------- */

/* Repeated key handling for hold-to-repeat (key repeat) */
static void textbox_handle_key(int key, char *buf, size_t bufsz, size_t *caret, size_t *sel, bool shift) {
    (void)bufsz;
    size_t n = strlen(buf);
    size_t c = caret ? *caret : n;
    size_t s = sel ? *sel : c;
    size_t a = s < c ? s : c;
    size_t b = s < c ? c : s;
    switch (key) {
        case KEY_BACKSPACE:
            if (a != b) {
                memmove(buf + a, buf + b, n - b + 1);
                if (caret) *caret = a;
                if (sel) *sel = a;
            } else if (c > 0) {
                memmove(buf + c - 1, buf + c, n - c + 1);
                if (caret) (*caret)--;
                if (sel) *sel = *caret;
            }
            break;
        case KEY_DELETE:
            if (a != b) {
                memmove(buf + a, buf + b, n - b + 1);
                if (caret) *caret = a;
                if (sel) *sel = a;
            } else if (c < n) {
                memmove(buf + c, buf + c + 1, n - c);
            }
            break;
        case KEY_LEFT:
            if (caret && *caret > 0) (*caret)--;
            if (!shift && sel) *sel = *caret;
            break;
        case KEY_RIGHT:
            if (caret && *caret < n) (*caret)++;
            if (!shift && sel) *sel = *caret;
            break;
        default: break;
    }
}

void textbox_process(char *buf, size_t bufsz, size_t *caret, size_t *sel) {
    int ch;
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    int guard = 0;
    while ((ch = GetCharPressed()) != 0 && guard < 64) {
        guard++;
        if (ch == '\r' || ch == '\n') continue;
        size_t n = strlen(buf);
        if (caret && *caret > n) *caret = n;
        if (sel && *sel > n) *sel = n;
        size_t c = caret ? *caret : n;
        size_t s = sel ? *sel : c;
        size_t a = s < c ? s : c;
        size_t b = s < c ? c : s;
        if (a != b) {
            memmove(buf + a, buf + b, n - b + 1);
            if (caret) *caret = a;
            if (sel) *sel = a;
            n = strlen(buf);
            c = a;
        }
        if (n + 1 < bufsz) {
            memmove(buf + c + 1, buf + c, n - c + 1);
            buf[c] = (char)ch;
            if (caret) (*caret)++;
            if (sel) *sel = *caret;
        }
    }
    size_t n = strlen(buf);
    if (caret && *caret > n) *caret = n;
    if (sel && *sel > n) *sel = n;
    if (!caret || !sel) return;

    /* Hold-to-repeat (key repeat) support:
       Process immediately on the first press, wait 0.4s, then repeat every 0.03s. */
    static int rep_key = 0;
    static double rep_t = 0.0;
    double now = GetTime();
    int nav = 0;
    if (IsKeyDown(KEY_BACKSPACE)) nav = KEY_BACKSPACE;
    else if (IsKeyDown(KEY_DELETE)) nav = KEY_DELETE;
    else if (IsKeyDown(KEY_LEFT)) nav = KEY_LEFT;
    else if (IsKeyDown(KEY_RIGHT)) nav = KEY_RIGHT;

    if (nav != rep_key) {
        rep_key = nav;
        rep_t = now;
        if (nav) {
            textbox_handle_key(nav, buf, bufsz, caret, sel, shift);
            rep_t = now + 0.4;
        }
    } else if (nav && now >= rep_t) {
        textbox_handle_key(nav, buf, bufsz, caret, sel, shift);
        rep_t = now + 0.03;
    }

    if (IsKeyPressed(KEY_HOME)) { *caret = 0; if (!shift) *sel = 0; }
    if (IsKeyPressed(KEY_END)) {
        size_t nn = strlen(buf);
        *caret = nn;
        if (!shift) *sel = nn;
    }
}

static float ui_channel(unsigned char v) {
    float c = v / 255.0f;
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}
static float ui_luminance(Color c) {
    return 0.2126f * ui_channel(c.r) + 0.7152f * ui_channel(c.g) + 0.0722f * ui_channel(c.b);
}
static float ui_contrast(Color a, Color b) {
    float x = ui_luminance(a), y = ui_luminance(b);
    return (fmaxf(x, y) + 0.05f) / (fminf(x, y) + 0.05f);
}
Color ui_contrast_text(Color background, Color preferred) {
    if (ui_contrast(background, preferred) >= 4.5f) return preferred;
    return ui_contrast(background, WHITE) >= ui_contrast(background, BLACK) ? WHITE : BLACK;
}

/* Fit using the same font measurement used by DrawText. Keep UTF-8 sequences
   intact when shortening a long path or label. */
static const char *ui_fit_text(const char *text, int width, int font_sz,
                               char *out, size_t cap) {
    if (!text || width <= 0 || cap < 5) return "";
    if (strlen(text) < cap && MeasureText(text, font_sz) <= width) return text;
    size_t limit = strlen(text);
    if (limit > cap - 4) limit = cap - 4;
    size_t low = 0, high = limit, best = 0;
    while (low <= high) {
        size_t mid = low + (high - low) / 2;
        size_t n = mid;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) n--;
        memcpy(out, text, n);
        memcpy(out + n, "...", 4);
        if (MeasureText(out, font_sz) <= width) {
            best = n;
            low = mid + 1;
        } else {
            if (!mid) break;
            high = mid - 1;
        }
    }
    memcpy(out, text, best);
    memcpy(out + best, "...", 4);
    return MeasureText(out, font_sz) <= width ? out : "";
}
void ui_text_fit(const char *text, Rectangle bounds, int font_sz, Color color) {
    char fitted[4096];
    const char *s = ui_fit_text(text, (int)bounds.width, font_sz, fitted, sizeof(fitted));
    if (bounds.width <= 0 || bounds.height < font_sz) return;
    DrawText(s, (int)bounds.x, (int)(bounds.y + (bounds.height - font_sz) / 2), font_sz, color);
}
/* Wrap words and long paths without splitting UTF-8 sequences. A zero
   height measures the required number of lines without drawing. */
int ui_text_wrap(const char *text, Rectangle bounds, int fs, Color color) {
    if (!text || bounds.width < 1) return 0;
    int lines = 0, line_h = fs + 5;
    const char *p = text;
    while (*p) {
        char line[512];
        size_t n = 0, space = 0;
        while (p[n] && p[n] != '\n' && n + 4 < sizeof(line)) {
            size_t next = n + 1;
            while (((unsigned char)p[next] & 0xc0) == 0x80) next++;
            memcpy(line, p, next);
            line[next] = 0;
            if (MeasureText(line, fs) > bounds.width && n) break;
            n = next;
            if (p[n - 1] == ' ') space = n;
        }
        size_t consumed = n;
        if (p[n] && p[n] != '\n' && space) consumed = space;
        memcpy(line, p, consumed);
        size_t shown = consumed;
        while (shown && line[shown - 1] == ' ') shown--;
        line[shown] = 0;
        if ((lines + 1) * line_h <= bounds.height)
            DrawText(line, (int)bounds.x, (int)bounds.y + lines * line_h, fs, color);
        p += consumed;
        if (*p == '\n') p++;
        lines++;
    }
    return lines;
}
void ui_draw_centered_label(Rectangle r, const char *label,
                            const GclIdeTheme *t, int font_sz, Color color) {
    char fitted[4096];
    int padding = r.width < 40 ? 2 : 8;
    const char *s = ui_fit_text(label, (int)r.width - padding, font_sz, fitted, sizeof(fitted));
    if (r.height < font_sz || r.width <= 8) return;
    int tw = MeasureText(s, font_sz);
    DrawText(s, (int)(r.x + (r.width - tw) * 0.5f),
             (int)(r.y + (r.height - font_sz) * 0.5f), font_sz, color);
    (void)t;
}
int ui_state_button(Rectangle r, const char *label, int selected, int enabled,
                    const GclIdeTheme *t, int font_sz) {
    if (r.width <= 0 || r.height <= 0) return 0;
    Vector2 mouse = GetMousePosition();
    bool hover = enabled && ui_clip_contains(mouse) && CheckCollisionPointRec(mouse, r);
    bool pressed = hover && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    Color bg = (selected && enabled) || pressed ? t->selection : hover ? t->accent : t->panel_bg;
    DrawRectangleRec(r, bg);
    DrawRectangleLinesEx(r, 1, selected || hover ? t->accent : t->gutter);
    Color fg = enabled ? ui_contrast_text(bg, t->text) : ui_contrast_text(bg, t->gutter);
    ui_draw_centered_label(r, label, t, font_sz, fg);
    return hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}
int ui_button(Rectangle r, const char *label, const GclIdeTheme *t, int font_sz) {
    return ui_state_button(r, label, 0, 1, t, font_sz);
}

void ui_vertical_scrollbar(Rectangle track, float content_size,
                           float viewport_size, float *scroll,
                           int *dragging, int reverse,
                           const GclIdeTheme *t) {
    float max_scroll;
    float thumb_h;
    float thumb_y;
    float logical_scroll;
    Rectangle thumb;
    Vector2 mouse = GetMousePosition();
    if (!scroll || !dragging || !t || track.width <= 0.0f ||
        track.height <= 0.0f || content_size <= viewport_size ||
        viewport_size <= 0.0f) {
        if (dragging) *dragging = 0;
        return;
    }
    max_scroll = content_size - viewport_size;
    logical_scroll = reverse ? max_scroll - *scroll : *scroll;
    if (logical_scroll < 0.0f) logical_scroll = 0.0f;
    if (logical_scroll > max_scroll) logical_scroll = max_scroll;
    thumb_h = track.height * viewport_size / content_size;
    if (thumb_h < 22.0f) thumb_h = 22.0f;
    if (thumb_h > track.height) thumb_h = track.height;
    thumb_y = track.y + (track.height - thumb_h) *
        (logical_scroll / max_scroll);
    thumb = (Rectangle){ track.x, thumb_y, track.width, thumb_h };

    DrawRectangleRec(track, t->popup_bg);
    DrawRectangleRec(thumb, CheckCollisionPointRec(mouse, thumb)
        ? t->accent : t->gutter);

    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        CheckCollisionPointRec(mouse, track))
        *dragging = 1;
    if (*dragging && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        float ratio = (mouse.y - track.y - thumb_h * 0.5f) /
                      fmaxf(1.0f, track.height - thumb_h);
        if (ratio < 0.0f) ratio = 0.0f;
        if (ratio > 1.0f) ratio = 1.0f;
        logical_scroll = ratio * max_scroll;
        *scroll = reverse ? max_scroll - logical_scroll : logical_scroll;
    }
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) *dragging = 0;
}

int ui_checkbox(Rectangle r, const char *label, int checked, const GclIdeTheme *t, int font_sz) {
    bool hover = CheckCollisionPointRec(GetMousePosition(), r);
    float size = fminf(r.height - 4, font_sz + 2);
    Rectangle box = { r.x, r.y + (r.height - size) / 2, size, size };
    DrawRectangleRec(box, t->popup_bg);
    DrawRectangleLinesEx(box, 1.0f, hover ? t->accent : t->gutter);
    if (checked) {
        DrawRectangle((int)(box.x + 3), (int)(box.y + 3), (int)(box.width - 6), (int)(box.height - 6), t->accent);
    }
    ui_text_fit(label, (Rectangle){r.x + size + 8, r.y, r.width - size - 8, r.height},
                font_sz, checked ? t->accent : t->text);
    return ui_clip_contains(GetMousePosition()) && CheckCollisionPointRec(GetMousePosition(), r) &&
           IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

int ui_slider(Rectangle r, const char *label, int *val, int min, int max, const GclIdeTheme *t, int font_sz) {
    /* label + value on the top line, track below and more prominent; label is 14px above the track */
    int ly = (int)r.y - font_sz - 14;
    DrawText(label, (int)r.x, ly, font_sz, t->text);
    char txt[16];
    snprintf(txt, sizeof(txt), "%d", *val);
    DrawText(txt, (int)(r.x + r.width - 38), ly, font_sz, t->accent);

    float track_h = 14.0f;
    Rectangle track = { r.x, r.y, r.width, track_h };
    DrawRectangleRec(track, t->popup_bg);
    DrawRectangleLinesEx(track, 1.0f, t->accent);

    float frac = (float)(*val - min) / (float)(max - min);
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    float fill_w = (r.width - 8) * frac;
    DrawRectangle((int)(r.x + 4), (int)(r.y + track_h / 2 - 2), (int)fill_w, 4, t->accent);
    DrawRectangle((int)(r.x + 4 + fill_w - 4), (int)(r.y + 1), 8, (int)(track_h - 2), t->selection);

    if (CheckCollisionPointRec(GetMousePosition(), (Rectangle){r.x, r.y - 2, r.width, track_h + 4}) && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        float pos = (GetMousePosition().x - r.x - 4) / (r.width - 8);
        if (pos < 0.0f) pos = 0.0f;
        if (pos > 1.0f) pos = 1.0f;
        *val = min + (int)((max - min) * pos);
        if (*val < min) *val = min;
        if (*val > max) *val = max;
        return 1;
    }
    return 0;
}

int ui_label_textbox(Rectangle r, char *buf, size_t bufsz, int focused, size_t *caret, size_t *sel, const GclIdeTheme *t, int font_sz) {
    (void)bufsz;
    DrawRectangleRec(r, t->popup_bg);
    DrawRectangleLinesEx(r, focused ? 2.0f : 1.0f, focused ? t->accent : t->gutter);

    size_t n = strlen(buf);
    if (caret && *caret > n) *caret = n;
    if (sel && *sel > n) *sel = n;

    /* Embedded FreeMono monospace: measurement AND drawing use the same font (gcl_measure_text_f/gcl_draw_text_f).
       If raylib's default font is used, DrawText's advance does not match MeasureText
       and the path/input text drifts (the caret appears behind or elsewhere relative to the text).
       gcl_draw_text_f uses a fixed "M" step per character - matching the measurement exactly. */
    float cwf = gcl_measure_text_f("M", font_sz);
    if (cwf < 1.0f) cwf = 1.0f;
    int cw = (int)(cwf + 0.5f);
    if (cw < 1) cw = 1;
    int max_w = (int)r.width - 10;
    if (max_w < cw) max_w = cw;
    int max_chars = max_w / cw;
    if (max_chars < 1) max_chars = 1;

    /* Horizontal scroll: keep the caret always visible. */
    size_t cpos = focused && caret ? *caret : 0;
    if (cpos > n) cpos = n;
    int start = 0;
    if ((int)cpos > max_chars) start = (int)cpos - max_chars;

    /* Selection drawing (within the visible area). */
    if (focused && caret && sel) {
        size_t s0 = *sel < *caret ? *sel : *caret;
        size_t s1 = *sel < *caret ? *caret : *sel;
        if (s0 < s1) {
            int v0 = (int)s0 > start ? (int)s0 - start : 0;
            int v1 = (int)s1 > start ? (int)s1 - start : 0;
            if (v1 > max_chars) v1 = max_chars;
            if (v0 < v1) {
                int sx = (int)(r.x + 6) + v0 * cw;
                int ex = (int)(r.x + 6) + v1 * cw;
                DrawRectangle(sx, (int)(r.y + 4), ex - sx, (int)(r.height - 8), t->selection);
            }
        }
    }

    /* Draw text (from the scrolled start) - embedded FreeMono monospace.
       gcl_draw_text_f draws with a fixed cw step per character; using it instead of
       DrawText makes caret/text alignment match exactly.
       CRITICAL: CLIP the text area with scissor. Otherwise long path/input text
       overflows the right edge of the box - the cause of the "text overflows the box" look. */
    BeginScissorMode((int)(r.x + 6), (int)(r.y + 2), (int)(r.width - 12), (int)(r.height - 4));
    if (focused)
        gcl_draw_text_f(buf + start, (float)(r.x + 6), (int)(r.y + (r.height - font_sz) / 2), font_sz, t->text);
    else
        ui_text_fit(buf, (Rectangle){r.x + 6, r.y, r.width - 12, r.height}, font_sz, t->text);
    EndScissorMode();

    /* Draw the caret. */
    if (focused && caret) {
        int cc = (int)*caret - start;
        if (cc < 0) cc = 0;
        if (cc > max_chars) cc = max_chars;
        int cx = (int)(r.x + 6) + cc * cw;
        if (cx > (int)(r.x + r.width - 4)) cx = (int)(r.x + r.width - 4);
        DrawRectangle(cx, (int)(r.y + 4), 2, (int)(r.height - 8), t->cursor);
    }

    /* Mouse click: caret relative to the visible area. */
    if (ui_clip_contains(GetMousePosition()) && CheckCollisionPointRec(GetMousePosition(), r) &&
        IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        int rel = (int)(GetMousePosition().x - ((float)r.x + 6));
        if (rel < 0) rel = 0;
        size_t col = (size_t)(rel / cw) + (size_t)start;
        if (col > n) col = n;
        if (caret) *caret = col;
        if (sel) *sel = col;
        return 1;
    }
    return 0;
}

void draw_panel_frame(Rectangle r, const char *title, const GclIdeTheme *t, int font_sz) {
    DrawRectangleRec(r, t->panel_bg);
    DrawRectangleLinesEx(r, 1.0f, t->accent);
    float header_h = (float)font_sz + 14;
    DrawRectangleRec((Rectangle){r.x + 1, r.y + 1, fmaxf(0, r.width - 2), header_h}, t->popup_bg);
    ui_text_fit(title, (Rectangle){r.x + 12, r.y + 1, r.width - 24, header_h}, font_sz, t->accent);
}

/* ---------------------------------------------
   Context menu actions
   --------------------------------------------- */

void run_name_dialog(Editor *ed) {
    if (!ed->name_dialog_input[0]) return;
    char parent[4096];
    int valid_target = ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count;
    int target_is_dir = valid_target && ed->tree.nodes[ed->ctx_target].is_dir;
    const char *target = valid_target ? ed->tree.nodes[ed->ctx_target].path : ed->cwd;
    if (ed->name_dialog_mode == 2) {
        /* rename: always the parent of the target */
        if (valid_target) {
            fs_parent_dir(target, parent, sizeof(parent));
            if (!parent[0]) snprintf(parent, sizeof(parent), "%s", ed->cwd);
        } else {
            snprintf(parent, sizeof(parent), "%s", ed->cwd);
        }
    } else {
        if (valid_target && target_is_dir) snprintf(parent, sizeof(parent), "%s", target);
        else if (valid_target) {
            fs_parent_dir(target, parent, sizeof(parent));
            if (!parent[0]) snprintf(parent, sizeof(parent), "%s", ed->cwd);
        } else {
            snprintf(parent, sizeof(parent), "%s", ed->cwd);
        }
    }
    char full[8192];
    snprintf(full, sizeof(full), "%s/%s", parent, ed->name_dialog_input);
    int ok = 0;
    if (ed->name_dialog_mode == 2) {
        const char *old = valid_target ? ed->tree.nodes[ed->ctx_target].path : NULL;
        if (old && old[0] && strcmp(old, full) != 0) ok = (rename(old, full) == 0);
    } else if (ed->name_dialog_mode == 1) {
        ok = (fs_mkdir(full) == 0);
    } else {
        FILE *f = fopen(full, "wb");
        if (f) { fclose(f); ok = 1; }
    }
    if (ok) {
        snprintf(ed->status_msg, sizeof(ed->status_msg), "%s: %s",
                 ed->name_dialog_mode == 0 ? "Created file" : (ed->name_dialog_mode == 1 ? "Created directory" : "Renamed to"),
                 ed->name_dialog_input);
        ed->status_msg_time = GetTime();
        ed->name_dialog_open = 0;
        ed->ctx_open = 0;
        ed->active_textbox = -1;
        ed->last_tree_scan = 0;  /* tree_rescan on the next frame (while not blocked) */
    } else {
        snprintf(ed->status_msg, sizeof(ed->status_msg), "Error: could not %s '%s'",
                 ed->name_dialog_mode == 0 ? "create file" : (ed->name_dialog_mode == 1 ? "create directory" : "rename"),
                 ed->name_dialog_input);
        ed->status_msg_time = GetTime();
    }
}

void ctx_execute(Editor *ed) {
    const char *target = (ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count) ? ed->tree.nodes[ed->ctx_target].path : ed->cwd;
    if (!target || !target[0]) target = ed->cwd;
    int target_is_dir = ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count && ed->tree.nodes[ed->ctx_target].is_dir;
    const char *base = path_basename(target);

    switch (ed->ctx_item) {
        case CTX_NEW_FILE:
        case CTX_NEW_FOLDER:
        case CTX_RENAME:
            ed->name_dialog_mode = (ed->ctx_item == CTX_NEW_FILE) ? 0 : (ed->ctx_item == CTX_NEW_FOLDER ? 1 : 2);
            if (ed->ctx_item == CTX_RENAME) snprintf(ed->name_dialog_input, sizeof(ed->name_dialog_input), "%.255s", base);
            else ed->name_dialog_input[0] = '\0';
            ed->name_dialog_open = 1;
            ed->active_textbox = 1;
            ed->text_caret_name = strlen(ed->name_dialog_input);
            ed->text_sel_name = ed->text_caret_name;
            ed->ctx_open = 0; /* CLOSE the context menu - so it does not conflict with name_dialog */
            break;
        case CTX_COPY:
            if (ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count) {
                snprintf(ed->clipboard_path, sizeof(ed->clipboard_path), "%s", ed->tree.nodes[ed->ctx_target].path);
                ed->clipboard_has = 1;
            }
            ed->ctx_open = 0;
            break;
        case CTX_PASTE:
            if (ed->clipboard_has && ed->clipboard_path[0]) {
                char parent[4096];
                if (target_is_dir) snprintf(parent, sizeof(parent), "%s", target);
                else {
                    fs_parent_dir(target, parent, sizeof(parent));
                    if (!parent[0]) snprintf(parent, sizeof(parent), "%s", ed->cwd);
                }
                char dst[8192];
                snprintf(dst, sizeof(dst), "%s/%s", parent, path_basename(ed->clipboard_path));
                int copy_rc = fs_is_dir(ed->clipboard_path)
                    ? fs_copy_dir_rec(ed->clipboard_path, dst)
                    : fs_copy_file(ed->clipboard_path, dst);
                if (copy_rc != 0)
                    fprintf(stderr, "IDE: could not paste '%s' to '%s'\n", ed->clipboard_path, dst);
                ed->last_tree_scan = 0;  /* deferred instead of synchronous tree_rescan */
            }
            ed->ctx_open = 0;
            break;
        case CTX_DELETE:
            if (ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count) {
                const char *del = ed->tree.nodes[ed->ctx_target].path;
                const char *bn = path_basename(del);
                /* Do not delete default project folders/files */
                if (strcmp(bn, "scripts") == 0 || strcmp(bn, "assets") == 0 ||
                    strcmp(bn, "include") == 0 || strcmp(bn, "lib") == 0 ||
                    strcmp(bn, "external") == 0 || strcmp(bn, "main.gcsf") == 0 ||
                    strcmp(bn, "project.gcdata") == 0) {
                    snprintf(ed->status_msg, sizeof(ed->status_msg),
                             "Error: cannot delete default project item '%s'", bn);
                    ed->status_msg_time = GetTime();
                    ed->ctx_open = 0;
                    break;
                }
                fs_remove_rec(del);
                ed->last_tree_scan = 0;  /* deferred instead of synchronous tree_rescan */
            }
            ed->ctx_open = 0;
            break;
        case CTX_COPY_PATH: {
            /* Explorer'daki öğenin MUTLAK yolunu sistem panosuna yaz (todo #5).
               Boş alana sağ tıklandıysa (ctx_target < 0) hedef çalışma dizinidir. */
            char abs[4096];
            fs_absolute_path(target, abs, sizeof(abs));
            if (abs[0]) {
                gcl_ide_clipboard_set_text(abs, strlen(abs));
                snprintf(ed->status_msg, sizeof(ed->status_msg), "Copied path: %s", abs);
                ed->status_msg_time = GetTime();
            }
            ed->ctx_open = 0;
        } break;
        case CTX_COPY_NAME:
            /* Yalnızca gerçek bir öğe seçiliyse anlamlıdır; dosya/dizin ADI
               (base name) panoya yazılır. */
            if (ed->ctx_target >= 0 && ed->ctx_target < ed->tree.count && base && base[0]) {
                gcl_ide_clipboard_set_text(base, strlen(base));
                snprintf(ed->status_msg, sizeof(ed->status_msg), "Copied name: %s", base);
                ed->status_msg_time = GetTime();
            }
            ed->ctx_open = 0;
            break;
        default:
            ed->ctx_open = 0;
            break;
    }
}
