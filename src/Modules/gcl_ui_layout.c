#include "gcl_ui_layout.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define UI_MKDIR(path) _mkdir(path)
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <unistd.h>
#define UI_MKDIR(path) mkdir(path, 0755)
#endif

int gcl_ui_valid_name(const char *name) {
    size_t n;
    if (!name || !(n = strlen(name)) || n >= GCL_UI_NAME_SIZE) return 0;
    if (!(isalpha((unsigned char)name[0]) || name[0] == '_')) return 0;
    for (size_t i = 1; i < n; i++)
        if (!(isalnum((unsigned char)name[i]) || name[i] == '_')) return 0;
    return strcmp(name, "Raygui") != 0 && strcmp(name, "Raylib") != 0;
}

static int ui_paths(const char *project, const char *name, char *dir, size_t ds,
                    char *file, size_t fs) {
    if (!project || !*project || !gcl_ui_valid_name(name)) return 0;
    int a = snprintf(dir, ds, "%s/include", project);
    int b = snprintf(file, fs, "%s/%s.gcsf", dir, name);
    return a >= 0 && (size_t)a < ds && b >= 0 && (size_t)b < fs;
}

static void ui_string(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', f);
        if ((unsigned char)*s >= 32 && *s != 127) fputc(*s, f);
    }
    fputc('"', f);
}

static int ui_generated(const char *file) {
    char line[128];
    FILE *f = fopen(file, "rb");
    if (!f) return 0;
    int ok = fgets(line, sizeof(line), f) && !strncmp(line, GCL_UI_MARKER, strlen(GCL_UI_MARKER));
    fclose(f);
    return ok;
}

int gcl_ui_save(const char *project, const char *name, const GclUiLayout *layout,
                char *message, size_t capacity) {
    char dir[4096], file[4096], temp[4120];
    if (!ui_paths(project, name, dir, sizeof(dir), file, sizeof(file))) {
        snprintf(message, capacity, "Invalid UI name or project path.");
        return 0;
    }
    if (!layout || layout->count < 0 || layout->count > GCL_UI_MAX_ELEMENTS) {
        snprintf(message, capacity, "Invalid layout.");
        return 0;
    }
    struct stat st;
    if (stat(project, &st) || !S_ISDIR(st.st_mode)) {
        snprintf(message, capacity, "Project directory does not exist.");
        return 0;
    }
    if (UI_MKDIR(dir) && errno != EEXIST) {
        snprintf(message, capacity, "Cannot create include directory: %s", strerror(errno));
        return 0;
    }
    FILE *existing = fopen(file, "rb");
    if (existing) {
        fclose(existing);
        if (!ui_generated(file)) {
            snprintf(message, capacity, "A non-editor file already exists: %.180s", file);
            return 0;
        }
    }
    int n = snprintf(temp, sizeof(temp), "%s.tmp", file);
    if (n < 0 || (size_t)n >= sizeof(temp)) return 0;
    FILE *f = fopen(temp, "wb");
    if (!f) {
        snprintf(message, capacity, "Cannot write layout: %s", strerror(errno));
        return 0;
    }
    fprintf(f, "%s\n#pragma once\n#native <Raygui>\n\n", GCL_UI_MARKER);
    for (int i = 0; i < layout->count; i++) {
        const GclUiElement *e = &layout->elements[i];
        fprintf(f, "// element %d %d %d %d %d %d ", (int)e->kind, e->x, e->y, e->width, e->height, e->parent);
        /* Hex metadata makes reopening independent of GCL string escaping. */
        for (const unsigned char *p = (const unsigned char *)e->name; *p; p++) fprintf(f, "%02x", *p);
        fputc(' ', f);
        for (const unsigned char *p = (const unsigned char *)e->text; *p; p++) fprintf(f, "%02x", *p);
        fputc('\n', f);
    }
    fprintf(f, "\nint %s_ui_start() {\n    int action = 0;\n", name);
    for (int i = 0; i < layout->count; i++) {
        const GclUiElement *e = &layout->elements[i];
        const char *fn = e->kind == GCL_UI_PANEL ? "GuiPanel" :
                         e->kind == GCL_UI_LABEL ? "GuiLabel" : "GuiButton";
        if (e->kind == GCL_UI_BUTTON) fputs("    if (", f);
        else fputs("    ", f);
        fprintf(f, "Raygui.%s(%d, %d, %d, %d, ", fn, e->x, e->y, e->width, e->height);
        ui_string(f, e->text);
        if (e->kind == GCL_UI_BUTTON) fprintf(f, ")) {\n        action = %d;\n    }\n", i + 1);
        else fputs(");\n", f);
    }
    fprintf(f, "    return action;\n}\n\nvoid %s_ui_end() {\n}\n", name);
    int failed = ferror(f);
    if (fclose(f)) failed = 1;
    if (failed) {
        remove(temp);
        snprintf(message, capacity, "Failed to write layout.");
        return 0;
    }
#ifdef _WIN32
    if (!MoveFileExA(temp, file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
#else
    if (rename(temp, file)) {
#endif
        remove(temp);
        snprintf(message, capacity, "Cannot replace layout file.");
        return 0;
    }
    snprintf(message, capacity, "Saved %.220s", file);
    return 1;
}

static int ui_unhex(const char *s, char *out, size_t cap) {
    size_t len = strlen(s);
    if (len % 2 || len / 2 >= cap) return 0;
    for (size_t i = 0; i < len; i += 2) {
        if (!isxdigit((unsigned char)s[i]) || !isxdigit((unsigned char)s[i + 1])) return 0;
        char pair[3] = {s[i], s[i + 1], 0};
        int v = (int)strtol(pair, NULL, 16);
        if (!v) return 0;
        out[i / 2] = (char)v;
    }
    out[len / 2] = 0;
    return 1;
}

int gcl_ui_load(const char *project, const char *name, GclUiLayout *layout,
                char *message, size_t capacity) {
    char dir[4096], file[4096], line[1024];
    if (!ui_paths(project, name, dir, sizeof(dir), file, sizeof(file)) || !ui_generated(file)) {
        snprintf(message, capacity, "No saved editor layout for this name.");
        return 0;
    }
    FILE *f = fopen(file, "rb");
    if (!f) return 0;
    GclUiLayout loaded = {0};
    int ok = 1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "// element ", 11)) continue;
        if (loaded.count >= GCL_UI_MAX_ELEMENTS) { ok = 0; break; }
        GclUiElement *e = &loaded.elements[loaded.count];
        int kind, offset = 0;
        if (sscanf(line + 11, "%d %d %d %d %d %d %n", &kind, &e->x, &e->y,
                   &e->width, &e->height, &e->parent, &offset) != 6 || kind < 0 || kind > 2 ||
            e->width <= 0 || e->height <= 0 || e->parent < -1 || e->parent >= loaded.count ||
            (e->parent >= 0 && loaded.elements[e->parent].kind != GCL_UI_PANEL)) { ok = 0; break; }
        char *p = line + 11 + offset;
        char *space = strchr(p, ' ');
        if (!space) { ok = 0; break; }
        *space++ = 0;
        space[strcspn(space, "\r\n")] = 0;
        if (!ui_unhex(p, e->name, sizeof(e->name)) ||
            !ui_unhex(space, e->text, sizeof(e->text))) { ok = 0; break; }
        e->kind = (GclUiKind)kind;
        loaded.count++;
    }
    if (ferror(f)) ok = 0;
    fclose(f);
    if (!ok) {
        snprintf(message, capacity, "Invalid saved layout metadata.");
        return 0;
    }
    *layout = loaded;
    snprintf(message, capacity, "Loaded %.220s", file);
    return 1;
}
