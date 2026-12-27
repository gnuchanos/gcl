#include "gcl_build.h"
#include "gcbundle.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

int gcb_build_project_runtime(const char *project_dir, const char *runtime_dir,
                              const char *project_name, const char *out_dir);
int gcl_ensure_dir(const char *dir);

#define GCL_BUILD_PATH_MAX 4096
#define GCL_BUILD_LINE_MAX 2048

static char gcl_build_error[512];

static int build_error(char *out, unsigned long out_size, const char *message) {
    snprintf(gcl_build_error, sizeof(gcl_build_error), "%s", message ? message : "build failed");
    if (out && out_size) snprintf(out, (size_t)out_size, "%s", gcl_build_error);
    return -1;
}

static char *trim_space(char *text) {
    while (*text && isspace((unsigned char)*text)) text++;
    size_t size = strlen(text);
    while (size && isspace((unsigned char)text[size - 1])) text[--size] = '\0';
    return text;
}

static int copy_config_value(char *out, size_t capacity, const char *value) {
    size_t length = strlen(value);
    if (length >= 2 && ((value[0] == '"' && value[length - 1] == '"') ||
                        (value[0] == '\'' && value[length - 1] == '\''))) {
        value++;
        length -= 2;
    }
    if (!capacity || length >= capacity) return -1;
    memcpy(out, value, length);
    out[length] = '\0';
    return 0;
}

static int valid_preset_name(const char *name) {
    if (!name || !name[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        if (!(isalnum(*p) || *p == '_' || *p == '-')) return 0;
    }
    return 1;
}

static int preset_complete(const GclExportPreset *preset) {
    return preset->platform[0] && preset->architecture[0] &&
           preset->template_name[0] && preset->output[0];
}

int gcl_export_presets_load(const char *project_dir, GclExportPreset *presets,
                            int capacity, char *error, unsigned long error_size) {
    char path[GCL_BUILD_PATH_MAX];
    char line[GCL_BUILD_LINE_MAX];
    FILE *file;
    GclExportPreset current;
    int in_preset = 0;
    int count = 0;

    if (!project_dir || !project_dir[0] || capacity < 0 ||
        (capacity > 0 && !presets))
        return build_error(error, error_size, "invalid preset loader arguments");

    if (snprintf(path, sizeof(path), "%s/export_presets.cfg", project_dir) >= (int)sizeof(path))
        return build_error(error, error_size, "export preset path is too long");
    file = fopen(path, "rb");
    if (!file)
        return build_error(error, error_size, "cannot open export_presets.cfg");

    memset(&current, 0, sizeof(current));
    while (fgets(line, sizeof(line), file)) {
        char *text = trim_space(line);
        if (!text[0] || text[0] == ';' || text[0] == '#') continue;
        if (text[0] == '[') {
            char *close = strrchr(text, ']');
            if (!close || close[1] != '\0' || strncmp(text, "[preset.", 8) != 0) {
                fclose(file);
                return build_error(error, error_size, "invalid section in export_presets.cfg");
            }
            if (in_preset) {
                if (!preset_complete(&current)) {
                    fclose(file);
                    return build_error(error, error_size, "preset is missing a required field");
                }
                if (count < capacity) presets[count] = current;
                count++;
            }
            memset(&current, 0, sizeof(current));
            *close = '\0';
            const char *name = text + 8;
            if (!valid_preset_name(name) ||
                copy_config_value(current.name, sizeof(current.name), name) != 0) {
                fclose(file);
                return build_error(error, error_size, "invalid preset name");
            }
            in_preset = 1;
            continue;
        }
        if (!in_preset) {
            fclose(file);
            return build_error(error, error_size, "preset fields must be inside [preset.NAME]");
        }
        char *equals = strchr(text, '=');
        if (!equals) {
            fclose(file);
            return build_error(error, error_size, "invalid export preset field");
        }
        *equals++ = '\0';
        char *key = trim_space(text);
        char *value = trim_space(equals);
        char *destination = NULL;
        size_t destination_size = 0;
        if (strcmp(key, "platform") == 0) {
            destination = current.platform;
            destination_size = sizeof(current.platform);
        } else if (strcmp(key, "architecture") == 0) {
            destination = current.architecture;
            destination_size = sizeof(current.architecture);
        } else if (strcmp(key, "template") == 0) {
            destination = current.template_name;
            destination_size = sizeof(current.template_name);
        } else if (strcmp(key, "output") == 0) {
            destination = current.output;
            destination_size = sizeof(current.output);
        } else {
            fclose(file);
            return build_error(error, error_size, "unknown export preset field");
        }
        if (destination[0] || copy_config_value(destination, destination_size, value) != 0) {
            fclose(file);
            return build_error(error, error_size, "duplicate or oversized export preset field");
        }
        if (!destination[0]) {
            fclose(file);
            return build_error(error, error_size, "export preset field is empty");
        }
    }
    if (ferror(file)) {
        fclose(file);
        return build_error(error, error_size, "could not read export_presets.cfg");
    }
    fclose(file);
    if (in_preset) {
        if (!preset_complete(&current)) return build_error(error, error_size, "preset is missing a required field");
        if (count < capacity) presets[count] = current;
        count++;
    }
    if (count == 0) return build_error(error, error_size, "export_presets.cfg has no presets");
    if (count > capacity) return build_error(error, error_size, "export preset array is too small");
    return count;
}

static int path_join(char *out, size_t capacity, const char *left, const char *right) {
    size_t left_size = strlen(left);
    int needs_separator = left_size && left[left_size - 1] != '/' && left[left_size - 1] != '\\';
#ifdef _WIN32
    const char separator = '\\';
#else
    const char separator = '/';
#endif
    int written = snprintf(out, capacity, "%s%s%s", left, needs_separator ? (separator == '\\' ? "\\" : "/") : "", right);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static void export_logf(const char *project_dir, const char *format, ...) {
    char path[GCL_BUILD_PATH_MAX];
    if (!project_dir || !project_dir[0] ||
        path_join(path, sizeof(path), project_dir, "project.gclog") != 0) return;
    FILE *file = fopen(path, "ab");
    if (!file) return;
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    if (fclose(file) != 0) return;
}

static int export_fail(const char *project_dir, char *error,
                       unsigned long error_size, const char *message) {
    export_logf(project_dir, "[Export] ERROR: %s\n", message ? message : "export failed");
    return build_error(error, error_size, message);
}

static int browser_template_library_valid(const char *template_dir) {
    char path[GCL_BUILD_PATH_MAX];
    char manifest[64];
    if (path_join(path, sizeof(path), template_dir, "Library/browser-modules.txt") != 0)
        return 0;
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    int valid = fgets(manifest, sizeof(manifest), file) &&
                strcmp(manifest, "gcl-browser-builtins-v1\n") == 0;
    fclose(file);
    return valid;
}

static int is_absolute_path(const char *path) {
    if (!path || !path[0]) return 0;
#ifdef _WIN32
    return path[0] == '/' || path[0] == '\\' ||
           (isalpha((unsigned char)path[0]) && path[1] == ':');
#else
    return path[0] == '/';
#endif
}

static int preset_lookup(const char *project_dir, const char *name,
                         GclExportPreset *result, char *error, unsigned long error_size) {
    GclExportPreset presets[64];
    int count = gcl_export_presets_load(project_dir, presets, 64, error, error_size);
    if (count < 0) return -1;
    for (int i = 0; i < count; i++) {
        if (strcmp(presets[i].name, name) == 0) {
            *result = presets[i];
            return 0;
        }
    }
    return build_error(error, error_size, "requested export preset was not found");
}

static int read_project_name(const char *project_dir, char *out, size_t out_size) {
    char path[GCL_BUILD_PATH_MAX];
    char data[65536];
    FILE *file;
    size_t length;
    if (path_join(path, sizeof(path), project_dir, "project.gcdata") != 0) return -1;
    file = fopen(path, "rb");
    if (!file) return -1;
    length = fread(data, 1, sizeof(data) - 1, file);
    if (ferror(file)) { fclose(file); return -1; }
    fclose(file);
    data[length] = '\0';
    char *key = strstr(data, "\"project_name\"");
    if (!key || !(key = strchr(key, ':'))) return -1;
    key++;
    while (*key && isspace((unsigned char)*key)) key++;
    if (*key++ != '"') return -1;
    char *end = strchr(key, '"');
    if (!end || end == key || (size_t)(end - key) >= out_size) return -1;
    memcpy(out, key, (size_t)(end - key));
    out[end - key] = '\0';
    for (char *p = out; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-' || *p == '.'))
            *p = '_';
    }
    while (out[0] == '.') memmove(out, out + 1, strlen(out));
    return out[0] ? 0 : -1;
}

static int copy_runtime_executable(const char *source, const char *destination) {
#ifdef _WIN32
    if (!CopyFileA(source, destination, FALSE)) return -1;
    return 0;
#else
    FILE *in = fopen(source, "rb");
    if (!in) return -1;
    FILE *out = fopen(destination, "wb");
    if (!out) { fclose(in); return -1; }
    unsigned char buffer[65536];
    size_t read_size;
    int result = 0;
    while ((read_size = fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (fwrite(buffer, 1, read_size, out) != read_size) { result = -1; break; }
    }
    if (ferror(in)) result = -1;
    if (fclose(out) != 0) result = -1;
    fclose(in);
    if (result == 0 && chmod(destination, 0755) != 0) result = -1;
    return result;
#endif
}


static int set_browser_bundle_name(const char *html_path, const char *bundle_name) {
    static const char marker[] = "@@GCL_BUNDLE_NAME@@";
    FILE *file = fopen(html_path, "rb");
    if (!file) return -1;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return -1; }
    long file_size = ftell(file);
    if (file_size < 0 || file_size > 4 * 1024 * 1024) { fclose(file); return -1; }
    rewind(file);
    char *source = (char *)malloc((size_t)file_size + 1);
    if (!source) { fclose(file); return -1; }
    size_t read_size = fread(source, 1, (size_t)file_size, file);
    int read_error = ferror(file);
    fclose(file);
    if (read_error || read_size != (size_t)file_size) { free(source); return -1; }
    source[read_size] = 0;

    const size_t marker_size = sizeof(marker) - 1;
    const size_t name_size = strlen(bundle_name);
    size_t marker_count = 0;
    for (char *at = source; (at = strstr(at, marker)) != NULL; at += marker_size)
        marker_count++;
    if (!marker_count || marker_count * marker_size > read_size) {
        free(source);
        return -1;
    }
    const size_t output_size = read_size - marker_count * marker_size +
                               marker_count * name_size;
    char *output = (char *)malloc(output_size + 1);
    if (!output) { free(source); return -1; }

    char *in = source;
    char *out = output;
    char *at;
    while ((at = strstr(in, marker)) != NULL) {
        size_t prefix_size = (size_t)(at - in);
        memcpy(out, in, prefix_size);
        out += prefix_size;
        memcpy(out, bundle_name, name_size);
        out += name_size;
        in = at + marker_size;
    }
    strcpy(out, in);

    file = fopen(html_path, "wb");
    if (!file) { free(output); free(source); return -1; }
    int result = fwrite(output, 1, output_size, file) == output_size ? 0 : -1;
    if (fclose(file) != 0) result = -1;
    free(output);
    free(source);
    return result;
}

static int template_name_valid(const char *name) {
    if (!name || !name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        if (!(isalnum(*p) || *p == '_' || *p == '-' || *p == '.')) return 0;
    return 1;
}

int gcl_export_project(const GclExportRequest *request,
                       char *error, unsigned long error_size) {
    GclExportPreset preset;
    char template_dir[GCL_BUILD_PATH_MAX];
    char runtime_exe[GCL_BUILD_PATH_MAX];
    char project_name[GCL_EXPORT_PRESET_NAME_MAX];
    char output_dir[GCL_BUILD_PATH_MAX];
    char output_exe[GCL_BUILD_PATH_MAX];
    char output_bundle[GCL_BUILD_PATH_MAX];
    const char *exe_name = NULL;
    const char *output_ext = NULL;
    int browser_export = 0;
    if (!request || !request->project_dir || !request->preset_name ||
        !valid_preset_name(request->preset_name)) {
        if (request && request->project_dir)
            return export_fail(request->project_dir, error, error_size, "invalid export request");
        return build_error(error, error_size, "invalid export request");
    }
    export_logf(request->project_dir, "\n=== Export started: %s ===\n", request->preset_name);
    if (preset_lookup(request->project_dir, request->preset_name, &preset, error, error_size) != 0) {
        export_logf(request->project_dir, "[Export] ERROR: %s\n", error ? error : "preset lookup failed");
        return -1;
    }
    export_logf(request->project_dir, "[Export] Target: %s / %s\n",
                preset.platform, preset.architecture);
    if (!template_name_valid(preset.template_name))
        return export_fail(request->project_dir, error, error_size, "invalid export template name");
    if (strcmp(preset.platform, "windows") == 0) {
        exe_name = "gcl.exe";
        output_ext = ".exe";
    } else if (strcmp(preset.platform, "linux") == 0) {
        exe_name = "gcl";
        output_ext = "";
    } else if (strcmp(preset.platform, "browser") == 0) {
        browser_export = 1;
    } else {
        return export_fail(request->project_dir, error, error_size, "platform must be windows, linux, or browser");
    }
    if (read_project_name(request->project_dir, project_name, sizeof(project_name)) != 0)
        return export_fail(request->project_dir, error, error_size, "could not read project_name from project.gcdata");

    const char *templates = request->templates_dir;
    if (!templates || !templates[0]) templates = getenv("GCL_EXPORT_TEMPLATES_DIR");
    if (!templates || !templates[0])
        return export_fail(request->project_dir, error, error_size, "set GCL_EXPORT_TEMPLATES_DIR or pass --templates");
    if (path_join(template_dir, sizeof(template_dir), templates, preset.template_name) != 0)
        return export_fail(request->project_dir, error, error_size, "export template path is too long");
    export_logf(request->project_dir, "[Export] Template: %s\n", template_dir);
    /* Also accept a template leaf directory directly. This lets IDEs select a
       downloaded `Downloads/windows` folder without forcing users to rename or
       rearrange the archive contents. The normal template-root layout remains
       preferred when it exists. */
    {
        char probe[GCL_BUILD_PATH_MAX];
        const char *probe_name = browser_export ? "index.html" : exe_name;
        FILE *probe_file = NULL;
        if (path_join(probe, sizeof(probe), template_dir, probe_name) == 0)
            probe_file = fopen(probe, "rb");
        if (probe_file) {
            fclose(probe_file);
        } else {
            snprintf(template_dir, sizeof(template_dir), "%s", templates);
        }
    }
    if (browser_export) {
        const char *browser_files[] = { "index.html", "gcl.js", "gcl.wasm" };
        for (int i = 0; i < 3; i++) {
            char browser_file[GCL_BUILD_PATH_MAX];
            if (path_join(browser_file, sizeof(browser_file), template_dir, browser_files[i]) != 0)
                return export_fail(request->project_dir, error, error_size, "browser template path is too long");
            FILE *file = fopen(browser_file, "rb");
            if (!file)
                return export_fail(request->project_dir, error, error_size, "browser template needs index.html, gcl.js, and gcl.wasm");
            fclose(file);
        }
        if (!browser_template_library_valid(template_dir))
            return export_fail(request->project_dir, error, error_size,
                               "browser template is incompatible; select a new template with built-in modules");
        export_logf(request->project_dir, "[Export] Browser runtime and built-in modules validated\n");
    } else {
        if (path_join(runtime_exe, sizeof(runtime_exe), template_dir, exe_name) != 0)
            return export_fail(request->project_dir, error, error_size, "export runtime path is too long");
        FILE *template_file = fopen(runtime_exe, "rb");
        if (!template_file)
            return export_fail(request->project_dir, error, error_size, "target export template executable is missing");
        fclose(template_file);
    }

    const char *output_setting = request->output_dir && request->output_dir[0]
        ? request->output_dir : preset.output;
    if (is_absolute_path(output_setting)) {
        snprintf(output_dir, sizeof(output_dir), "%s", output_setting);
    } else if (path_join(output_dir, sizeof(output_dir), request->project_dir, output_setting) != 0) {
        return export_fail(request->project_dir, error, error_size, "export output path is too long");
    }
    if (gcl_ensure_dir(output_dir) != 0)
        return export_fail(request->project_dir, error, error_size, "could not create export output directory");
    export_logf(request->project_dir, "[Export] Output: %s\n", output_dir);
    if (path_join(output_bundle, sizeof(output_bundle), output_dir, project_name) != 0 ||
        strlen(output_bundle) + strlen(".gcBundle") >= sizeof(output_bundle))
        return export_fail(request->project_dir, error, error_size, "export bundle path is too long");
    strcat(output_bundle, ".gcBundle");

    if (browser_export) {
        char template_html[GCL_BUILD_PATH_MAX];
        char output_html[GCL_BUILD_PATH_MAX];
        char template_js[GCL_BUILD_PATH_MAX];
        char output_js[GCL_BUILD_PATH_MAX];
        char template_wasm[GCL_BUILD_PATH_MAX];
        char output_wasm[GCL_BUILD_PATH_MAX];
        if (path_join(template_html, sizeof(template_html), template_dir, "index.html") != 0 ||
            path_join(output_html, sizeof(output_html), output_dir, "index.html") != 0 ||
            path_join(template_js, sizeof(template_js), template_dir, "gcl.js") != 0 ||
            path_join(output_js, sizeof(output_js), output_dir, "gcl.js") != 0 ||
            path_join(template_wasm, sizeof(template_wasm), template_dir, "gcl.wasm") != 0 ||
            path_join(output_wasm, sizeof(output_wasm), output_dir, "gcl.wasm") != 0)
            return export_fail(request->project_dir, error, error_size, "browser output path is too long");
        export_logf(request->project_dir, "[Export] Copying browser HTML, JavaScript, and WebAssembly runtime\n");
        if (copy_runtime_executable(template_html, output_html) != 0 ||
            copy_runtime_executable(template_js, output_js) != 0 ||
            copy_runtime_executable(template_wasm, output_wasm) != 0)
            return export_fail(request->project_dir, error, error_size, "could not copy browser runtime files");
        const char *bundle_file = strrchr(output_bundle, '/');
        if (!bundle_file) bundle_file = strrchr(output_bundle, '\\');
        bundle_file = bundle_file ? bundle_file + 1 : output_bundle;
        if (set_browser_bundle_name(output_html, bundle_file) != 0)
            return export_fail(request->project_dir, error, error_size, "browser index.html needs the @@GCL_BUNDLE_NAME@@ placeholder");
    }

    export_logf(request->project_dir, "[Export] Packing project and %s runtime Library into %s.gcBundle\n",
                preset.platform, project_name);
    if (gcb_build_project_runtime(request->project_dir, template_dir, project_name, output_dir) != 0)
        return export_fail(request->project_dir, error, error_size, gcb_last_error());
    export_logf(request->project_dir, "[Export] Bundle written: %s\n", output_bundle);
    if (!browser_export) {
        if (path_join(output_exe, sizeof(output_exe), output_dir, project_name) != 0 ||
            strlen(output_exe) + strlen(output_ext) >= sizeof(output_exe))
            return export_fail(request->project_dir, error, error_size, "export executable path is too long");
        strcat(output_exe, output_ext);
        if (copy_runtime_executable(runtime_exe, output_exe) != 0)
            return export_fail(request->project_dir, error, error_size, "could not copy target export template executable");
        export_logf(request->project_dir, "[Export] Runtime executable copied: %s\n", output_exe);
#ifdef _WIN32
        /* MinGW's float128 support loads quadmath dynamically. Keep the DLL
           beside the exported project executable so the Windows loader can
           resolve it without requiring a compiler installation. */
        {
            char quadmath_template[GCL_BUILD_PATH_MAX];
            char quadmath_output[GCL_BUILD_PATH_MAX];
            if (path_join(quadmath_template, sizeof(quadmath_template),
                          template_dir, "libquadmath-0.dll") != 0 ||
                path_join(quadmath_output, sizeof(quadmath_output),
                          output_dir, "libquadmath-0.dll") != 0)
                return export_fail(request->project_dir, error, error_size, "quadmath runtime path is too long");
            FILE *quadmath_file = fopen(quadmath_template, "rb");
            if (quadmath_file) {
                fclose(quadmath_file);
                if (copy_runtime_executable(quadmath_template, quadmath_output) != 0)
                    return export_fail(request->project_dir, error, error_size, "could not copy Windows quadmath runtime");
            }
        }
#endif
        export_logf(request->project_dir, "[Export] Complete: %s (%s, %s)\n", project_name, preset.platform, preset.architecture);
        printf("Exported %s (%s, %s)\n", project_name, preset.platform, preset.architecture);
        printf("  executable: %s\n  bundle: %s\n", output_exe, output_bundle);
    } else {
        export_logf(request->project_dir, "[Export] Complete: %s (browser, %s)\n", project_name, preset.architecture);
        printf("Exported %s (browser, %s)\n", project_name, preset.architecture);
        printf("  page: %s/index.html\n  bundle: %s\n", output_dir, output_bundle);
    }
    if (error && error_size) error[0] = '\0';
    return 0;
}
