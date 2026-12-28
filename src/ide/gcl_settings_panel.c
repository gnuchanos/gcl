#include "gcl_ide_internal.h"
#include "gcl_settings_panel.h"
#include <stdio.h>

/* ---------------------------------------------
   Panel özel state — Editor'a YAZILMAZ.
   --------------------------------------------- */
static int g_open = 0;
static int g_tab = 0;               /* 0=Editor, 1=Effects, 2=Theme */
static int g_font_scratch = 16;
static int g_theme_scratch = 0;
static int g_theme_dd_open = 0;
static float g_content_scroll = 0.0f;
static int g_content_scroll_dragging = 0;

static void check_row(int x, int y, int w, const char *label, int *val,
                      const GclIdeTheme *t, int fs) {
    if (ui_checkbox((Rectangle){x, y, w, fs + 14}, label, *val, t, fs))
        *val = !*val;
}
static void slider_row(int x, int y, int w, const char *label, int *val,
                       int min, int max, const GclIdeTheme *t, int fs) {
    char num[16];
    snprintf(num, sizeof(num), "%d", *val);
    int nw = MeasureText(num, fs) + 8;
    ui_text_fit(label, (Rectangle){x, y, w - nw, fs + 4}, fs, t->text);
    ui_text_fit(num, (Rectangle){x + w - nw, y, nw, fs + 4}, fs, t->accent);
    Rectangle track = {x, y + fs + 8, w, 16};
    DrawRectangleRec(track, t->popup_bg);
    DrawRectangleLinesEx(track, 1, t->gutter);
    float ratio = (float)(*val - min) / (float)(max - min);
    ratio = fminf(1, fmaxf(0, ratio));
    DrawRectangle((int)track.x + 2, (int)track.y + 5,
                  (int)((track.width - 4) * ratio), 6, t->accent);
    if (ui_clip_contains(GetMousePosition()) && CheckCollisionPointRec(GetMousePosition(), track) &&
        IsMouseButtonDown(MOUSE_BUTTON_LEFT) && w > 4) {
        float pos = (GetMousePosition().x - x - 2) / (w - 4);
        pos = fminf(1, fmaxf(0, pos));
        *val = min + (int)roundf(pos * (max - min));
    }
}

/* ---------------------------------------------
   Ayarları Editor'ün GERÇEK çalışma kopyalarına senkronize et.
   IDE, ed->settings.* değil; ed->vhs/crt/editor_font/bloom_strength
   gibi kopyaları kullanır. Bu olmadan paneldeki değişiklikler hiçbir
   efekte yansımaz.
   --------------------------------------------- */
static void sync_editor_effects(Editor *ed) {
    if (!ed) return;
    ed->syntax_highlight = ed->settings.syntax_highlight;
    ed->vhs             = ed->settings.vhs;
    ed->crt             = ed->settings.crt;
    ed->screen_shake    = ed->settings.screen_shake;
    ed->typewriter      = ed->settings.typewriter;
    ed->particles       = ed->settings.particles;
    ed->blink_cursor    = ed->settings.blink_cursor;
    ed->text_bloom      = ed->settings.text_bloom;
    ed->bloom_strength  = ed->settings.bloom_strength;
    ed->shake_strength  = ed->settings.shake_strength;
    ed->particle_strength = ed->settings.particle_strength;
    ed->vhs_strength    = ed->settings.vhs_strength;
    ed->crt_strength    = ed->settings.crt_strength;
    ed->sound           = ed->settings.sound;
    ed->editor_font     = ed->settings.font_size;
    g_line_h = ed->editor_font + 2;
    g_bloom = ed->text_bloom ? ed->bloom_strength : 0;
    ed->theme = gcl_ide_theme_get(ed->settings.theme_index);
}

/* ---------------------------------------------
   Public API
   --------------------------------------------- */

void gcl_settings_panel_open(Editor *ed) {
    if (!ed) return;
    g_font_scratch = ed->settings.font_size;
    g_theme_scratch = ed->settings.theme_index;
    g_tab = 0;
    g_theme_dd_open = 0;
    g_content_scroll = 0.0f;
    g_content_scroll_dragging = 0;
    g_open = 1;
    ed->settings_open = 1;
}

void gcl_settings_panel_close(Editor *ed) {
    g_open = 0;
    g_theme_dd_open = 0;
    if (ed) {
        ed->settings_open = 0;
        ed->active_textbox = -1;
    }
}

int gcl_settings_panel_is_open(void) { return g_open; }

int gcl_settings_panel_input(Editor *ed, int ctrl) {
    if (!g_open) return 0;
    if (ctrl && IsKeyPressed(KEY_S)) {
        ed->settings.font_size = g_font_scratch;
        ed->settings.theme_index = g_theme_scratch;
        gcl_ide_settings_save(&ed->settings);
        sync_editor_effects(ed);
        gcl_settings_panel_close(ed);
        return 1;
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        gcl_settings_panel_close(ed);
        return 1;
    }
    return 0;
}

void gcl_settings_panel_draw(Editor *ed, int w, int h, int fs, GclIdeTheme *t) {
    if (!ed || !g_open) return;
    DrawRectangle(0, 0, w, h, (Color){0, 0, 0, 180});
    int dw = (int)fminf(720, w - 24), dh = (int)fminf(580, h - 24);
    int header = fs + 24, button_h = fs + 14, footer = button_h + 24;
    if (dw < 200 || dh < header + footer + 30) return;
    int dx = (w - dw) / 2, dy = (h - dh) / 2;
    draw_panel_frame((Rectangle){dx, dy, dw, dh}, "Settings", t, fs);
    int top = dy + header, bottom = dy + dh - footer;
    int pad = 14, gap = 12, leftw = (int)fmaxf(110, MeasureText("Effects", fs) + 24);
    int lx = dx + pad, rx = lx + leftw + gap, rw = dx + dw - pad - rx - 10;
    const char *tabs[] = {"Editor", "Effects", "Theme"};
    for (int i = 0; i < 3; i++) {
        if (ui_state_button((Rectangle){lx, top + 8 + i * (button_h + 6), leftw, button_h},
                            tabs[i], g_tab == i, 1, t, fs)) {
            g_tab = i;
            g_theme_dd_open = 0;
            g_content_scroll = 0;
        }
    }
    int row = fs + 14, slider = fs + 32, gap_y = 8;
    float content_size = g_tab == 0 ? slider + 4 * (row + gap_y) :
        g_tab == 1 ? 5 * (row + slider + 2 * gap_y) :
        gcl_ide_theme_count() * (row + gap_y);
    int viewport_h = bottom - top - 12;
    float max_scroll = fmaxf(0, content_size + 12 - viewport_h);
    g_content_scroll = fminf(max_scroll, fmaxf(0, g_content_scroll));
    Rectangle viewport = {rx, top + 6, rw, viewport_h};
    if (CheckCollisionPointRec(GetMousePosition(), viewport))
        g_content_scroll = fminf(max_scroll, fmaxf(0, g_content_scroll - GetMouseWheelMove() * row));
    int cy = top + 8 - (int)g_content_scroll;
    BeginScissorMode(rx, top + 6, rw, viewport_h);
    if (g_tab == 0) {
        slider_row(rx, cy, rw, "Font Size", &g_font_scratch, 12, 24, t, fs);
        cy += slider;
        check_row(rx, cy, rw, "Syntax Highlight", &ed->settings.syntax_highlight, t, fs); cy += row + gap_y;
        check_row(rx, cy, rw, "Blink Cursor", &ed->settings.blink_cursor, t, fs); cy += row + gap_y;
        check_row(rx, cy, rw, "Typewriter Sound", &ed->settings.typewriter, t, fs); cy += row + gap_y;
        check_row(rx, cy, rw, "Sound", &ed->settings.sound, t, fs);
    } else if (g_tab == 1) {
        const char *names[] = {"VHS", "CRT", "Screen Shake", "Particles", "Text Bloom"};
        const char *strength[] = {"VHS Strength", "CRT Strength", "Shake Strength", "Particle Strength", "Bloom Strength"};
        int *checks[] = {&ed->settings.vhs, &ed->settings.crt, &ed->settings.screen_shake,
                         &ed->settings.particles, &ed->settings.text_bloom};
        int *values[] = {&ed->settings.vhs_strength, &ed->settings.crt_strength, &ed->settings.shake_strength,
                         &ed->settings.particle_strength, &ed->settings.bloom_strength};
        for (int i = 0; i < 5; i++) {
            check_row(rx, cy, rw, names[i], checks[i], t, fs); cy += row + gap_y;
            slider_row(rx, cy, rw, strength[i], values[i], 0, 100, t, fs); cy += slider + gap_y;
        }
    } else {
        for (int i = 0; i < gcl_ide_theme_count(); i++) {
            const GclIdeThemeEntry *entry = gcl_ide_theme_entry(i);
            if (entry && ui_state_button((Rectangle){rx, cy, rw, row}, entry->name,
                                          i == g_theme_scratch, 1, t, fs))
                g_theme_scratch = i;
            cy += row + gap_y;
        }
    }
    EndScissorMode();
    ui_vertical_scrollbar((Rectangle){rx + rw + 3, top + 6, 6, viewport_h},
        content_size + 12, viewport_h, &g_content_scroll, &g_content_scroll_dragging, 0, t);
    const char *labels[] = {"Apply", "Save", "Close"};
    int right = dx + dw - pad, by = bottom + 12;
    for (int i = 2; i >= 0; i--) {
        int bw = MeasureText(labels[i], fs) + 24;
        right -= bw;
        if (ui_button((Rectangle){right, by, bw, button_h}, labels[i], t, fs)) {
            if (i < 2) {
                ed->settings.font_size = g_font_scratch;
                ed->settings.theme_index = g_theme_scratch;
                gcl_ide_settings_save(&ed->settings);
                sync_editor_effects(ed);
            }
            if (i > 0) gcl_settings_panel_close(ed);
        }
        right -= 8;
    }
}

/* About diyaloğu — aynı modülde tutulur. */
void draw_about_panel(Editor *ed, int w, int h, int font_sz, GclIdeTheme *t) {
    (void)ed;
    DrawRectangle(0, 0, w, h, (Color){ 0, 0, 0, 180 });
    /* Yükseklik ölçülür: tanım metni sarmalı olduğu için satır sayısı
       önceden bilinemez. Sabit yükseklik, iki satırlık metinde altta
       kocaman boşluk ya da uzun metinde taşma üretirdi. */
    int dw = 560;
    int dh = 5 * (font_sz + 12) + 76;
    if (dw > w - 20) dw = w - 20;
    if (dh > h - 20) dh = h - 20;
    int dx = (w - dw) / 2, dy = (h - dh) / 2;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    draw_panel_frame((Rectangle){ (float)dx, (float)dy, (float)dw, (float)dh },
                     "About", t, font_sz);
    int x = dx + 20;
    int yy = dy + 52;
    DrawText("GCL IDE", x, yy, font_sz, t->accent);
    yy += font_sz + 8;
    DrawText("GnuchanOS - GCL Language", x, yy, font_sz, t->text);
    yy += font_sz + 6;

    const char *lines[] = {"GCL is a development environment for game programming.",
                           "It includes native modules and an integrated editor."};
    for (int i = 0; i < 2; i++) {
        ui_text_fit(lines[i], (Rectangle){x, yy, dw - 40, font_sz + 8}, font_sz, t->text);
        yy += font_sz + 8;
    }
    int ok_w = MeasureText("OK", font_sz) + 24;
    if (ui_button((Rectangle){dx + dw - 14 - ok_w, dy + dh - font_sz - 26,
                              ok_w, font_sz + 14}, "OK", t, font_sz)) ed->about = 0;
}

/* ---------------------------------------------
   Help — Keyboard Shortcuts

   BURASI "PENCERE ACILMIYOR" HATASININ DUZELTILDIGI YER.

   `ed->help_open` zaten set ediliyordu (ide_menu.c: MACT_HELP) ve ESC ile
   kapatilabiliyordu (ide_main.c), ama panel HICBIR YERDE CIZILMIYORDU: menu
   ogesine basinca ekranda hicbir sey olmuyordu. Bu fonksiyon o eksigi
   kapatir; cagri, diger modallarla ayni yerde (ide_main.c) yapilir.

   LISTE KODDAN CIKARILDI, UYDURULMADI: her satir, ide_main.c'de o tusu
   gercekten dinleyen satira karsilik gelir. Boylece panel, IDE'nin yaptigi
   isi anlatir - yapmadigi bir seyi degil.
   --------------------------------------------- */
typedef struct { const char *keys; const char *what; } HelpRow;

void draw_help_panel(Editor *ed, int w, int h, int font_sz, GclIdeTheme *t) {
    /* Kısayollar koddan doğrulanmıştır (bkz. yukarıdaki not). */
    static const HelpRow rows[] = {
        { "Ctrl+N",          "New tab" },
        { "Ctrl+Shift+O",    "Open file" },
        { "Ctrl+S",          "Save" },
        { "Ctrl+W",          "Close active tab" },
        { "Ctrl+Space",      "Smart completion" },
        { "Ctrl+R",          "Command palette" },
        { "Ctrl+O",          "Toggle output panel" },
        { "Ctrl+J",          "Toggle output panel (alias)" },
        { "Ctrl+F",          "Fullscreen" },
        { "Ctrl+E",          "Settings" },
        { "Ctrl+I",          "Smart completion" },
        { "Ctrl+Z",          "Undo" },
        { "Ctrl+Y",          "Redo" },
        { "Ctrl+C",          "Copy" },
        { "Ctrl+X",          "Cut" },
        { "Ctrl+V",          "Paste" },
        { "Ctrl+A",          "Select all" },
        { "F5",              "Run" },
        { "Tab / Shift+Tab", "Indent / outdent" },
        { "Enter",           "New line (auto indent)" },
        { "Ctrl+MouseWheel", "Zoom editor font" },
        { "Esc",             "Close popup / dialog" },
    };
    const int row_count = (int)(sizeof(rows) / sizeof(rows[0]));

    DrawRectangle(0, 0, w, h, (Color){ 0, 0, 0, 180 });

    /* GENİSLIK EKRANA GORE KIRPILIR: sabit bir genişlik, küçük bir pencerede
       paneli ekranın dışına taşırırdı. */
    int dw = 620;
    int header_h = 46;
    int footer_h = 52;
    int row_h = font_sz + 9;
    int dh = header_h + footer_h + row_count * row_h + 16;
    if (dw > w - 20) dw = w - 20;
    if (dh > h - 20) dh = h - 20;
    int dx = (w - dw) / 2, dy = (h - dh) / 2;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;

    draw_panel_frame((Rectangle){ (float)dx, (float)dy, (float)dw, (float)dh },
                     "Keyboard Shortcuts", t, font_sz);

    /* Kısayol sütunu ile açıklama sütunu AYRI x'lerde durur; böylece kısa ve
       uzun tuş adları açıklamaları hizasız bırakmaz. */
    int key_x = dx + 20;
    int key_w = 0;
    for (int i = 0; i < row_count; i++)
        key_w = (int)fmaxf(key_w, MeasureText(rows[i].keys, font_sz));
    key_w = (int)fminf(key_w, dw * 0.42f);
    int what_x = key_x + key_w + 16;
    int row_y = dy + header_h + 8;
    int clip_h = dy + dh - footer_h - row_y;
    int content_height = row_count*row_h;
    Rectangle scroll_area = { (float)(dx + 6), (float)row_y,
        (float)(dw - 18), (float)clip_h };
    float max_scroll = fmaxf(0.0f,
        (float)content_height - (float)clip_h);
    float wheel = GetMouseWheelMove();
    if (CheckCollisionPointRec(GetMousePosition(), scroll_area) && wheel != 0.0f)
        ed->help_scroll = fminf(max_scroll,
            fmaxf(0.0f, ed->help_scroll - wheel*36.0f));
    if (ed->help_scroll > max_scroll) ed->help_scroll = max_scroll;

    BeginScissorMode(dx + 6, row_y, dw - 18, clip_h);
    for (int i = 0; i < row_count; i++) {
        int y = row_y + i*row_h - (int)ed->help_scroll;
        ui_text_fit(rows[i].keys, (Rectangle){key_x, y, key_w, row_h}, font_sz, t->accent);
        ui_text_fit(rows[i].what, (Rectangle){what_x, y, dx + dw - 20 - what_x, row_h}, font_sz, t->text);
    }
    EndScissorMode();
    {
        Rectangle track = { (float)(dx + dw - 15), (float)row_y,
            6.0f, (float)clip_h };
        ui_vertical_scrollbar(track, (float)content_height, (float)clip_h,
            &ed->help_scroll, &ed->help_scroll_dragging, 0, t);
    }

    int ok_w = MeasureText("Close", font_sz) + 28;
    if (ui_button((Rectangle){dx + dw - 14 - ok_w, dy + dh - font_sz - 26,
                              ok_w, font_sz + 14}, "Close", t, font_sz))
        ed->help_open = 0;
}
