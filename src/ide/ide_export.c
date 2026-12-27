#include "gcl_ide_internal.h"
#include "gcl_build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <dirent.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static const char *export_presets[] = {
    "linux-x86_64", "windows-x86_64", "browser-wasm32"
};
static const char *export_labels[] = { "Linux", "Windows", "Browser" };

static int is_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    fclose(file);
    return 1;
}

static int is_dir(const char *path) {
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int template_valid(const char *path, int target) {
    char item[4096];
    if (!path || !path[0]) return 0;
    if (target == 2) {
        const char *files[] = { "index.html", "gcl.js", "gcl.wasm", "Library/browser-modules.txt" };
        for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
            if (snprintf(item, sizeof(item), "%s/%s", path, files[i]) >= (int)sizeof(item) ||
                !is_file(item)) return 0;
        }
        return 1;
    }
    const char *exe = target == 1 ? "gcl.exe" : "gcl";
    if (snprintf(item, sizeof(item), "%s/%s", path, exe) >= (int)sizeof(item) ||
        !is_file(item)) return 0;
    if (snprintf(item, sizeof(item), "%s/Library", path) >= (int)sizeof(item)) return 0;
    return is_dir(item);
}

static int try_template(Editor *ed, const char *path) {
    if (!template_valid(path, ed->export_target)) return 0;
    snprintf(ed->export_template_dir, sizeof(ed->export_template_dir), "%s", path);
    snprintf(ed->export_status, sizeof(ed->export_status),
             "%s template found", export_labels[ed->export_target]);
    return 1;
}

static int zip_for_target(const char *name, int target) {
    char expected[96];
    if (!name || snprintf(expected, sizeof(expected), "gcl-template-%s-",
                          export_presets[target]) >= (int)sizeof(expected)) return 0;
    size_t name_len = strlen(name), expected_len = strlen(expected);
    if (name_len <= expected_len + 4) return 0;
    for (size_t i = 0; i < expected_len; ++i) {
        char a = name[i], b = expected[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return 0;
    }
    const char *ext = name + name_len - 4;
    return (ext[0] == '.' && (ext[1] == 'z' || ext[1] == 'Z') &&
            (ext[2] == 'i' || ext[2] == 'I') && (ext[3] == 'p' || ext[3] == 'P'));
}

static int find_template_zip(const char *folder, int target,
                             char *out, size_t out_size) {
    if (!folder || !folder[0]) return 0;
#ifdef _WIN32
    char pattern[4096];
    if (snprintf(pattern, sizeof(pattern), "%s\\*", folder) >= (int)sizeof(pattern)) return 0;
    struct _finddata_t entry;
    intptr_t handle = _findfirst(pattern, &entry);
    if (handle == -1) return 0;
    int found = 0;
    do {
        if (zip_for_target(entry.name, target)) {
            if (snprintf(out, out_size, "%s\\%s", folder, entry.name) < (int)out_size)
                found = 1;
            break;
        }
    } while (_findnext(handle, &entry) == 0);
    _findclose(handle);
    return found;
#else
    DIR *dir = opendir(folder);
    if (!dir) return 0;
    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (!zip_for_target(entry->d_name, target)) continue;
        if (snprintf(out, out_size, "%s/%s", folder, entry->d_name) < (int)out_size) {
            found = 1;
            break;
        }
    }
    closedir(dir);
    return found;
#endif
}

static int extract_template_zip(const char *zip_path, int target,
                                char *out, size_t out_size) {
    char root[4096];
    char destination[4096];
#ifdef _WIN32
    const char *temp = getenv("TEMP");
    if (!temp || !temp[0]) temp = ".";
#else
    const char *temp = getenv("TMPDIR");
    if (!temp || !temp[0]) temp = "/tmp";
#endif
    if (snprintf(root, sizeof(root), "%s/gcl-export-templates", temp) >= (int)sizeof(root) ||
        snprintf(destination, sizeof(destination), "%s/%s", root,
                 export_presets[target]) >= (int)sizeof(destination)) return 0;
    if (gcl_ensure_dir(root) != 0 || gcl_ensure_dir(destination) != 0 ||
        gcl_clear_dir_contents(destination) != 0) return 0;
#ifdef _WIN32
    intptr_t rc = _spawnlp(_P_WAIT, "tar.exe", "tar.exe", "-xf", zip_path,
                           "-C", destination, NULL);
    if (rc != 0) return 0;
#else
    pid_t child = fork();
    if (child < 0) return 0;
    if (child == 0) {
        execlp("unzip", "unzip", "-oq", zip_path, "-d", destination, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        child = fork();
        if (child < 0) return 0;
        if (child == 0) {
            execlp("bsdtar", "bsdtar", "-xf", zip_path, "-C", destination, (char *)NULL);
            _exit(127);
        }
        do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
        if (waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return 0;
    }
#endif
    if (!template_valid(destination, target)) return 0;
    snprintf(out, out_size, "%s", destination);
    return 1;
}

static int discover_template_zip(Editor *ed, const char *folder) {
    char zip_path[4096];
    if (!find_template_zip(folder, ed->export_target, zip_path, sizeof(zip_path))) return 0;
    if (!extract_template_zip(zip_path, ed->export_target,
                              ed->export_template_dir, sizeof(ed->export_template_dir))) {
        snprintf(ed->export_status, sizeof(ed->export_status),
                 "Could not extract template ZIP (install unzip/tar)");
        return 0;
    }
    if (zip_path != ed->export_template_zip[ed->export_target])
        snprintf(ed->export_template_zip[ed->export_target],
                 sizeof(ed->export_template_zip[ed->export_target]), "%s", zip_path);
    snprintf(ed->export_status, sizeof(ed->export_status),
             "%s template ZIP selected and extracted", export_labels[ed->export_target]);
    return 1;
}

static int export_path_is_zip(const char *path) {
    size_t n = path ? strlen(path) : 0;
    if (n < 4) return 0;
    const char *ext = path + n - 4;
    return ext[0] == '.' && (ext[1] == 'z' || ext[1] == 'Z') &&
           (ext[2] == 'i' || ext[2] == 'I') && (ext[3] == 'p' || ext[3] == 'P');
}

static int load_template_zip(Editor *ed, const char *zip_path) {
    if (!ed || !zip_path || !export_path_is_zip(zip_path)) {
        if (ed) snprintf(ed->export_status, sizeof(ed->export_status), "Select a .zip template archive");
        return 0;
    }
    if (!extract_template_zip(zip_path, ed->export_target,
                              ed->export_template_dir, sizeof(ed->export_template_dir))) {
        snprintf(ed->export_status, sizeof(ed->export_status),
                 "ZIP does not contain a valid %s template", export_labels[ed->export_target]);
        return 0;
    }
    if (zip_path != ed->export_template_zip[ed->export_target])
        snprintf(ed->export_template_zip[ed->export_target],
                 sizeof(ed->export_template_zip[ed->export_target]), "%s", zip_path);
    snprintf(ed->settings.export_template_zip[ed->export_target],
             sizeof(ed->settings.export_template_zip[ed->export_target]), "%s",
             ed->export_template_zip[ed->export_target]);
    int saved = gcl_ide_settings_save(&ed->settings) == 0;
    snprintf(ed->export_status, sizeof(ed->export_status),
             saved ? "%s template ZIP selected and saved"
                   : "%s template ZIP selected; settings save failed",
             export_labels[ed->export_target]);
    return 1;
}

static void path_candidate(Editor *ed, const char *root, const char *leaf) {
    char path[4096];
    if (!root || !root[0]) return;
    if (snprintf(path, sizeof(path), "%s/%s", root, leaf) >= (int)sizeof(path)) return;
    if (try_template(ed, path)) return;
    /* A user may point the environment variable directly at the downloaded
       template leaf instead of its parent directory. */
    (void)try_template(ed, root);
}

static void discover_template(Editor *ed) {
    char path[4096];
    const char *leaf = export_presets[ed->export_target];
    const char *env = getenv("GCL_EXPORT_TEMPLATES_DIR");
    ed->export_template_dir[0] = '\0';
    snprintf(ed->export_status, sizeof(ed->export_status), "Template not found");
    path_candidate(ed, env, leaf);
    if (ed->export_template_dir[0]) return;

    const char *exe = getenv("GCL_EXE_PATH");
    if (exe && exe[0]) {
        snprintf(path, sizeof(path), "%s", exe);
        char *slash = strrchr(path, '/');
        char *backslash = strrchr(path, '\\');
        if (!slash || (backslash && backslash > slash)) slash = backslash;
        if (slash) *slash = '\0';
        char root[4096];
        if (snprintf(root, sizeof(root), "%s/templates", path) < (int)sizeof(root))
            path_candidate(ed, root, leaf);
        if (ed->export_template_dir[0]) return;
    }

#ifdef _WIN32
    const char *data_home = getenv("APPDATA");
    if (!data_home || !data_home[0]) data_home = getenv("USERPROFILE");
    if (data_home && snprintf(path, sizeof(path), "%s/GCL/templates", data_home) < (int)sizeof(path))
        path_candidate(ed, path, leaf);
#else
    const char *data_home = getenv("HOME");
    if (data_home && snprintf(path, sizeof(path), "%s/.local/share/gcl/templates", data_home) < (int)sizeof(path))
        path_candidate(ed, path, leaf);
#endif
    if (ed->export_template_dir[0]) return;

    /* Also recognize the release archives users commonly extract under
       Downloads/<platform>, including the user's current Windows template. */
#ifdef _WIN32
    const char *home = getenv("USERPROFILE");
    if (!home || !home[0]) home = getenv("HOME");
#else
    const char *home = getenv("HOME");
#endif
    if (home) {
        const char *download_leaf = ed->export_target == 1 ? "windows" :
                                    ed->export_target == 0 ? "linux" : "browser";
        if (snprintf(path, sizeof(path), "%s/Downloads/%s", home, download_leaf) < (int)sizeof(path))
            (void)try_template(ed, path);
        if (ed->export_template_dir[0]) return;
        if (snprintf(path, sizeof(path), "%s/Downloads", home) < (int)sizeof(path) &&
            discover_template_zip(ed, path)) return;
        if (snprintf(path, sizeof(path), "%s/Downloads/%s", home, download_leaf) < (int)sizeof(path) &&
            discover_template_zip(ed, path)) return;
    }
}

void ide_export_open(Editor *ed) {
    if (!ed || !ed->current_project[0]) return;
    ed->export_target = 0;
    ed->export_dialog_open = 1;
    ed->active_textbox = -1;
    if (!ed->export_template_zip[0][0] ||
        !load_template_zip(ed, ed->export_template_zip[0]))
        discover_template(ed);
}

static void show_export_log(Editor *ed, const char *fallback) {
    char path[4096];
    char line[2048];
    FILE *file;
    int in_latest_export = 0;
    if (!ed || snprintf(path, sizeof(path), "%s/project.gclog", ed->current_project) >= (int)sizeof(path)) {
        if (ed) snprintf(ed->output, sizeof(ed->output), "%s", fallback ? fallback : "Export finished.");
        return;
    }
    file = fopen(path, "rb");
    if (!file) {
        snprintf(ed->output, sizeof(ed->output), "%s\nLog: %s", fallback ? fallback : "Export finished.", path);
        return;
    }
    ed->output[0] = '\0';
    ed->output_len = 0;
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, "=== Export started:", 19) == 0) {
            in_latest_export = 1;
            ed->output[0] = '\0';
            ed->output_len = 0;
        }
        if (!in_latest_export) continue;
        size_t length = strlen(line);
        if (length > sizeof(ed->output) - ed->output_len - 1)
            length = sizeof(ed->output) - ed->output_len - 1;
        memcpy(ed->output + ed->output_len, line, length);
        ed->output_len += length;
        ed->output[ed->output_len] = '\0';
        if (ed->output_len + 1 >= sizeof(ed->output)) break;
    }
    fclose(file);
    if (!ed->output_len)
        snprintf(ed->output, sizeof(ed->output), "%s\nLog: %s", fallback ? fallback : "Export finished.", path);
    ed->output_len = strlen(ed->output);
}

static const char *export_zip_name(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (!slash || (backslash && backslash > slash)) slash = backslash;
    return slash ? slash + 1 : path;
}

static void export_build_target(Editor *ed, int target) {
    ed->export_target = target;
    const char *zip = ed->export_template_zip[target];
    if (zip[0] && !load_template_zip(ed, zip)) return;
    if (!zip[0]) discover_template(ed);
    if (!ed->export_template_dir[0] ||
        !template_valid(ed->export_template_dir, target)) {
        snprintf(ed->export_status, sizeof(ed->export_status),
                 "Select a valid %s template ZIP", export_labels[target]);
        snprintf(ed->output, sizeof(ed->output), "%s\nLog: %s/project.gclog\n",
                 ed->export_status, ed->current_project);
        ed->output_len = strlen(ed->output);
        ed->output_visible = 1;
        return;
    }

    GclExportRequest request = {
        ed->current_project,
        export_presets[target],
        ed->export_template_dir,
        NULL
    };
    char error[512];
    if (gcl_export_project(&request, error, sizeof(error)) == 0) {
        snprintf(ed->export_status, sizeof(ed->export_status),
                 "%s export complete", export_labels[target]);
        show_export_log(ed, ed->export_status);
    } else {
        snprintf(ed->export_status, sizeof(ed->export_status), "Export failed: %.440s", error);
        show_export_log(ed, ed->export_status);
    }
    ed->output_len = strlen(ed->output);
    ed->output_visible = 1;
}

void ide_export_draw(Editor *ed, int w, int h, int font_sz, const GclIdeTheme *t) {
    if (!ed || !ed->export_dialog_open) return;
    const int pw = w < 720 ? w - 24 : 720;
    const int ph = 330;
    const int x = (w - pw) / 2;
    const int y = (h - ph) / 2;
    const int gap = 8;
    const int content_x = x + 18;
    const int content_w = pw - 36;
    const int row_h = font_sz + 18;
    const int button_h = font_sz + 12;
    int platform_w = 0;
    for (int i = 0; i < 3; ++i) {
        int measured = MeasureText(export_labels[i], font_sz) + 12;
        if (measured > platform_w) platform_w = measured;
    }
    int select_w = MeasureText("Select ZIP", font_sz) + 24;
    int export_w = MeasureText("Export", font_sz) + 24;
    int path_w = content_w - platform_w - select_w - export_w - gap * 3;
    if (path_w < 40) path_w = 40;

    DrawRectangle(0, 0, w, h, (Color){ 0, 0, 0, 190 });
    DrawRectangleRec((Rectangle){ (float)x, (float)y, (float)pw, (float)ph }, t->popup_bg);
    DrawRectangleLinesEx((Rectangle){ (float)x, (float)y, (float)pw, (float)ph }, 2.0f, t->accent);
    DrawText("Export Project", content_x, y + 14, font_sz, t->accent);
    DrawText("Choose a separate template ZIP for each target", content_x, y + 48, font_sz, t->text);

    for (int i = 0; i < 3; ++i) {
        int row_y = y + 82 + i * row_h;
        int path_x = content_x + platform_w + gap;
        int select_x = path_x + path_w + gap;
        int export_x = select_x + select_w + gap;
        Rectangle path_box = { (float)path_x, (float)row_y, (float)path_w, (float)button_h };
        Rectangle select_button = { (float)select_x, (float)row_y, (float)select_w, (float)button_h };
        Rectangle export_button = { (float)export_x, (float)row_y, (float)export_w, (float)button_h };

        DrawText(export_labels[i], content_x, row_y + (button_h - font_sz) / 2,
                 font_sz, i == ed->export_target ? t->accent : t->text);
        DrawRectangleRec(path_box, t->panel_bg);
        DrawRectangleLinesEx(path_box, 1.0f, t->gutter);
        const char *zip = ed->export_template_zip[i];
        const char *shown = zip[0] ? export_zip_name(zip) : "No ZIP selected";
        BeginScissorMode(path_x + 6, row_y + 1, path_w - 12, button_h - 2);
        DrawText(shown, path_x + 6, row_y + (button_h - font_sz) / 2,
                 font_sz, zip[0] ? t->text : t->gutter);
        EndScissorMode();

        if (ui_button(select_button, "Select ZIP", t, font_sz)) {
            ed->export_target = i;
            ed->active_textbox = -1;
            char initial_dir[4096] = "";
            if (zip[0]) {
                snprintf(initial_dir, sizeof(initial_dir), "%s", zip);
                char *slash = strrchr(initial_dir, '/');
                char *backslash = strrchr(initial_dir, '\\');
                if (!slash || (backslash && backslash > slash)) slash = backslash;
                if (slash) *slash = '\0';
            }
            char *chosen = gcl_ide_native_dialog_zip(initial_dir[0] ? initial_dir : NULL);
            if (chosen && chosen[0]) (void)load_template_zip(ed, chosen);
            free(chosen);
        }
        if (ui_button(export_button, "Export", t, font_sz)) {
            export_build_target(ed, i);
        }
    }

    int close_w = MeasureText("Close", font_sz) + 24;
    BeginScissorMode(content_x, y + ph - button_h - 48, content_w, font_sz + 4);
    DrawText(ed->export_status, content_x, y + ph - button_h - 48,
             font_sz, ed->export_template_dir[0] ? t->accent : t->error);
    EndScissorMode();
    Rectangle close_button = { (float)(x + pw - 18 - close_w),
        (float)(y + ph - button_h - 16), (float)close_w, (float)button_h };
    if (ui_button(close_button, "Close", t, font_sz)) {
        ed->export_dialog_open = 0;
        ed->active_textbox = -1;
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        ed->export_dialog_open = 0;
        ed->active_textbox = -1;
    }
}
