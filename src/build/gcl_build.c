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
#include <process.h>
#else
#include <unistd.h>
#endif

int gcb_build_project_runtime(const char *project_dir, const char *runtime_dir,
                              const char *project_name, const char *out_dir);
int gcl_ensure_dir(const char *dir);
int gcl_clear_dir_contents(const char *dir);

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

static int template_file_error(char *error, unsigned long size,
                               const char *relative, const char *reason) {
    char message[512];
    snprintf(message, sizeof(message), "template %s: %s", relative, reason);
    return build_error(error, size, message);
}

/* Check the file format and target machine without executing the template. */
static int template_binary_valid(const char *path, const char *platform, int library) {
    unsigned char header[64];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    size_t count = fread(header, 1, sizeof(header), file);
    int valid = 0;
    if (strcmp(platform, "linux") == 0 && count >= 20) {
        unsigned int type = (unsigned int)header[16] | ((unsigned int)header[17] << 8);
        unsigned int machine = (unsigned int)header[18] | ((unsigned int)header[19] << 8);
        valid = memcmp(header, "\177ELF", 4) == 0 && header[4] == 2 && header[5] == 1 &&
                machine == 62 && (type == 3 || (!library && type == 2));
    } else if (strcmp(platform, "windows") == 0 && count == sizeof(header) &&
               header[0] == 'M' && header[1] == 'Z') {
        unsigned long offset = (unsigned long)header[60] |
            ((unsigned long)header[61] << 8) | ((unsigned long)header[62] << 16) |
            ((unsigned long)header[63] << 24);
        unsigned char pe[26];
        if (offset >= 64 && offset <= 0x1000000UL &&
            fseek(file, (long)offset, SEEK_SET) == 0 &&
            fread(pe, 1, sizeof(pe), file) == sizeof(pe)) {
            valid = memcmp(pe, "PE\0\0", 4) == 0 && pe[4] == 0x64 && pe[5] == 0x86 &&
                    pe[24] == 0x0b && pe[25] == 0x02;
        }
    } else if (strcmp(platform, "browser") == 0 && count >= 8) {
        static const unsigned char magic[] = { 0, 'a', 's', 'm', 1, 0, 0, 0 };
        valid = memcmp(header, magic, sizeof(magic)) == 0;
    }
    fclose(file);
    return valid;
}

static int template_has_text(const char *path, const char *text) {
    char line[4096];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    int found = 0;
    while (fgets(line, sizeof(line), file)) {
        if (strstr(line, text)) { found = 1; break; }
    }
    fclose(file);
    return found;
}

static int template_manifest_matches(const char *path, const char *expected) {
    char line[128];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    int valid = fgets(line, sizeof(line), file) && strcmp(trim_space(line), expected) == 0;
    fclose(file);
    return valid;
}

/* Older desktop templates may lack a manifest. New templates list every
   native module so a truncated archive is detected before export. */
static int validate_native_manifest(const char *template_dir, const char *platform,
                                    char *error, unsigned long error_size) {
    char path[GCL_BUILD_PATH_MAX], relative[256], line[256];
    if (path_join(path, sizeof(path), template_dir, "Library/native-modules.txt") != 0)
        return build_error(error, error_size, "template path is too long");
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (errno == ENOENT) return 0;
        return template_file_error(error, error_size, "Library/native-modules.txt", "unreadable");
    }
    if (!fgets(line, sizeof(line), file) || strcmp(trim_space(line), "gcl-native-template-v1") != 0) {
        fclose(file);
        return template_file_error(error, error_size, "Library/native-modules.txt", "invalid manifest");
    }
    const char *extension = strcmp(platform, "windows") == 0 ? ".dll" : ".so";
    size_t entries = 0;
    while (fgets(line, sizeof(line), file)) {
        char *name = trim_space(line);
        if (!name[0]) continue;
        char *dot = strrchr(name, '.');
        if (!dot || strcmp(dot, extension) != 0 || dot == name || ++entries > 256) goto invalid;
        for (char *p = name; p < dot; ++p)
            if (!(isalnum((unsigned char)*p) || *p == '_')) goto invalid;
        if (snprintf(relative, sizeof(relative), "Library/%s", name) >= (int)sizeof(relative) ||
            path_join(path, sizeof(path), template_dir, relative) != 0) goto invalid;
        if (!template_binary_valid(path, platform, 1)) {
            fclose(file);
            return template_file_error(error, error_size, relative, "missing or wrong architecture");
        }
    }
    if (ferror(file) || !entries) goto invalid;
    fclose(file);
    return 0;
invalid:
    fclose(file);
    return template_file_error(error, error_size, "Library/native-modules.txt", "invalid manifest");
}

int gcl_export_template_validate(const char *template_dir, const char *platform,
                                 const char *architecture, char *error,
                                 unsigned long error_size) {
    char path[GCL_BUILD_PATH_MAX];
    const char *files[5];
    size_t count = 0;
    if (!template_dir || !template_dir[0] || !platform || !architecture)
        return build_error(error, error_size, "invalid template validation arguments");
    if ((strcmp(platform, "linux") == 0 || strcmp(platform, "windows") == 0) &&
        strcmp(architecture, "x86_64") == 0) {
        int windows = strcmp(platform, "windows") == 0;
        files[count++] = windows ? "gcl.exe" : "gcl";
        files[count++] = windows ? "Library/Math.dll" : "Library/Math.so";
        files[count++] = windows ? "Library/Stdio.dll" : "Library/Stdio.so";
    } else if (strcmp(platform, "browser") == 0 && strcmp(architecture, "wasm32") == 0) {
        files[count++] = "gcl.wasm";
        files[count++] = "gcl.js";
        files[count++] = "index.html";
        files[count++] = "Library/browser-modules.txt";
    } else {
        return build_error(error, error_size, "unsupported export platform or architecture");
    }
    for (size_t i = 0; i < count; ++i) {
        if (path_join(path, sizeof(path), template_dir, files[i]) != 0)
            return build_error(error, error_size, "template path is too long");
        FILE *file = fopen(path, "rb");
        if (!file) return template_file_error(error, error_size, files[i], "missing or unreadable");
        int first = fgetc(file);
        fclose(file);
        if (first == EOF) return template_file_error(error, error_size, files[i], "empty file");
        if (strcmp(platform, "browser") != 0 || i == 0) {
            if (!template_binary_valid(path, platform, i != 0))
                return template_file_error(error, error_size, files[i], "wrong format or architecture");
        } else if (i == 2 && !template_has_text(path, "@@GCL_BUNDLE_NAME@@")) {
            return template_file_error(error, error_size, files[i], "bundle placeholder missing");
        } else if (i == 3 && !template_manifest_matches(path, "gcl-browser-builtins-v1")) {
            return template_file_error(error, error_size, files[i], "unsupported browser runtime");
        }
    }
    if (strcmp(platform, "browser") != 0 &&
        validate_native_manifest(template_dir, platform, error, error_size) != 0) return -1;
    if (error && error_size) error[0] = '\0';
    return 0;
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


/* Stage all files before replacing an existing export. Backups stay in the
   staging directory until every replacement has succeeded. */
typedef struct {
    char staged[GCL_BUILD_PATH_MAX];
    char destination[GCL_BUILD_PATH_MAX];
    char backup[GCL_BUILD_PATH_MAX];
    int backed_up;
    int installed;
} ExportFile;

static int same_existing_directory(const char *left, const char *right) {
#ifdef _WIN32
    char a[GCL_BUILD_PATH_MAX], b[GCL_BUILD_PATH_MAX];
    if (!_fullpath(a, left, sizeof(a)) || !_fullpath(b, right, sizeof(b))) return 0;
    return _stricmp(a, b) == 0;
#else
    struct stat a, b;
    return stat(left, &a) == 0 && stat(right, &b) == 0 &&
           a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

static int create_export_stage(const char *output, char *stage, size_t size) {
#ifdef _WIN32
    unsigned long pid = (unsigned long)_getpid();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    for (unsigned int attempt = 0; attempt < 100; ++attempt) {
        char name[80];
        snprintf(name, sizeof(name), ".gcl-export-stage-%lu-%u", pid, attempt);
        if (path_join(stage, size, output, name) != 0) return -1;
#ifdef _WIN32
        if (_mkdir(stage) == 0) return 0;
#else
        if (mkdir(stage, 0700) == 0) return 0;
#endif
        if (errno != EEXIST) return -1;
    }
    return -1;
}

static void clean_export_stage(const char *stage, const char *project_dir) {
    if (gcl_clear_dir_contents(stage) == 0) {
#ifdef _WIN32
        if (_rmdir(stage) == 0) return;
#else
        if (rmdir(stage) == 0) return;
#endif
    }
    export_logf(project_dir, "[Export] Warning: could not remove staging directory: %s\n", stage);
}

static int add_export_file(ExportFile *files, size_t *count, size_t capacity,
                           const char *stage, const char *output, const char *name) {
    char backup_name[64];
    if (*count >= capacity) return -1;
    ExportFile *file = &files[*count];
    memset(file, 0, sizeof(*file));
    snprintf(backup_name, sizeof(backup_name), ".backup-%u", (unsigned int)*count);
    if (path_join(file->staged, sizeof(file->staged), stage, name) != 0 ||
        path_join(file->destination, sizeof(file->destination), output, name) != 0 ||
        path_join(file->backup, sizeof(file->backup), stage, backup_name) != 0) return -1;
    ++*count;
    return 0;
}

/* Return -2 if rollback could not restore every previous file. */
static int commit_export_files(ExportFile *files, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        ExportFile *file = &files[i];
        int exists = 0;
#ifdef _WIN32
        DWORD attributes = GetFileAttributesA(file->destination);
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) goto rollback;
            exists = 1;
        } else if (GetLastError() != ERROR_FILE_NOT_FOUND &&
                   GetLastError() != ERROR_PATH_NOT_FOUND) goto rollback;
#else
        struct stat st;
        if (lstat(file->destination, &st) == 0) {
            if (S_ISDIR(st.st_mode)) goto rollback;
            exists = 1;
        } else if (errno != ENOENT) goto rollback;
#endif
        if (exists) {
            if (rename(file->destination, file->backup) != 0) goto rollback;
            file->backed_up = 1;
        }
        if (rename(file->staged, file->destination) != 0) goto rollback;
        file->installed = 1;
    }
    return 0;
rollback:
    {
        int failed = 0;
        for (size_t j = i + 1; j > 0; --j) {
            ExportFile *file = &files[j - 1];
            if (file->installed && remove(file->destination) != 0) failed = 1;
            if (file->backed_up && rename(file->backup, file->destination) != 0) failed = 1;
        }
        return failed ? -2 : -1;
    }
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
    export_logf(request->project_dir, "[Export] Resolved template: %s\n", template_dir);
    char validation_error[512];
    if (gcl_export_template_validate(template_dir, preset.platform, preset.architecture,
                                     validation_error, sizeof(validation_error)) != 0)
        return export_fail(request->project_dir, error, error_size, validation_error);
    export_logf(request->project_dir, "[Export] Template format and architecture validated\n");
    if (!browser_export &&
        path_join(runtime_exe, sizeof(runtime_exe), template_dir, exe_name) != 0)
        return export_fail(request->project_dir, error, error_size, "export runtime path is too long");

    const char *output_setting = request->output_dir && request->output_dir[0]
        ? request->output_dir : preset.output;
    if (is_absolute_path(output_setting)) {
        if (snprintf(output_dir, sizeof(output_dir), "%s", output_setting) >= (int)sizeof(output_dir))
            return export_fail(request->project_dir, error, error_size, "export output path is too long");
    } else if (path_join(output_dir, sizeof(output_dir), request->project_dir, output_setting) != 0) {
        return export_fail(request->project_dir, error, error_size, "export output path is too long");
    }
    if (gcl_ensure_dir(output_dir) != 0)
        return export_fail(request->project_dir, error, error_size, "could not create export output directory");
    if (same_existing_directory(output_dir, request->project_dir) ||
        same_existing_directory(output_dir, template_dir))
        return export_fail(request->project_dir, error, error_size,
                           "export output must differ from the project and template directories");
    export_logf(request->project_dir, "[Export] Output: %s\n", output_dir);
    char bundle_name[GCL_EXPORT_PRESET_NAME_MAX + 16];
    if (snprintf(bundle_name, sizeof(bundle_name), "%s.gcBundle", project_name) >= (int)sizeof(bundle_name) ||
        path_join(output_bundle, sizeof(output_bundle), output_dir, bundle_name) != 0)
        return export_fail(request->project_dir, error, error_size, "export bundle path is too long");

    char stage[GCL_BUILD_PATH_MAX], failure[512] = "";
    ExportFile files[10];
    size_t file_count = 0;
    if (create_export_stage(output_dir, stage, sizeof(stage)) != 0)
        return export_fail(request->project_dir, error, error_size, "could not create export staging directory");
    export_logf(request->project_dir, "[Export] Staging files: %s\n", stage);

#define ADD_FILE(name) do { \
    if (add_export_file(files, &file_count, sizeof(files) / sizeof(files[0]), \
                        stage, output_dir, (name)) != 0) { \
        snprintf(failure, sizeof(failure), "export file path is too long"); \
        goto stage_failed; \
    } \
} while (0)

    if (browser_export) {
        const char *names[] = { "index.html", "gcl.js", "gcl.wasm" };
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            char source[GCL_BUILD_PATH_MAX];
            ADD_FILE(names[i]);
            if (path_join(source, sizeof(source), template_dir, names[i]) != 0 ||
                copy_runtime_executable(source, files[file_count - 1].staged) != 0) {
                snprintf(failure, sizeof(failure), "could not stage browser file %s", names[i]);
                goto stage_failed;
            }
        }
        if (set_browser_bundle_name(files[0].staged, bundle_name) != 0) {
            snprintf(failure, sizeof(failure), "could not set browser bundle name in index.html");
            goto stage_failed;
        }
    } else {
        char executable_name[GCL_EXPORT_PRESET_NAME_MAX + 16];
        if (snprintf(executable_name, sizeof(executable_name), "%s%s", project_name, output_ext) >=
            (int)sizeof(executable_name)) {
            snprintf(failure, sizeof(failure), "export executable name is too long");
            goto stage_failed;
        }
        ADD_FILE(executable_name);
        if (copy_runtime_executable(runtime_exe, files[file_count - 1].staged) != 0) {
            snprintf(failure, sizeof(failure), "could not stage target runtime executable");
            goto stage_failed;
        }
        if (path_join(output_exe, sizeof(output_exe), output_dir, executable_name) != 0) {
            snprintf(failure, sizeof(failure), "export executable path is too long");
            goto stage_failed;
        }
        /* Runtime dependencies belong to the target, including when the
           Windows export is produced on a Linux host. */
        if (strcmp(preset.platform, "windows") == 0) {
            static const char *runtime_names[] = {
                "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll",
                "libquadmath-0.dll", "libgfortran-5.dll", "libssp-0.dll", "libgomp-1.dll"
            };
            for (size_t i = 0; i < sizeof(runtime_names) / sizeof(runtime_names[0]); ++i) {
                char source[GCL_BUILD_PATH_MAX];
                if (path_join(source, sizeof(source), template_dir, runtime_names[i]) != 0) {
                    snprintf(failure, sizeof(failure), "Windows runtime path is too long");
                    goto stage_failed;
                }
                FILE *runtime_file = fopen(source, "rb");
                if (!runtime_file) {
                    if (errno == ENOENT) continue;
                    snprintf(failure, sizeof(failure), "could not read Windows runtime %s", runtime_names[i]);
                    goto stage_failed;
                }
                fclose(runtime_file);
                if (!template_binary_valid(source, "windows", 1)) {
                    snprintf(failure, sizeof(failure), "invalid Windows runtime %s", runtime_names[i]);
                    goto stage_failed;
                }
                ADD_FILE(runtime_names[i]);
                if (copy_runtime_executable(source, files[file_count - 1].staged) != 0) {
                    snprintf(failure, sizeof(failure), "could not stage Windows runtime %s", runtime_names[i]);
                    goto stage_failed;
                }
            }
        }
    }
    ADD_FILE(bundle_name);
#undef ADD_FILE
    export_logf(request->project_dir, "[Export] Packing project and %s runtime Library\n", preset.platform);
    if (gcb_pack_project_runtime_excluding(request->project_dir, template_dir, project_name,
                                           files[file_count - 1].staged, output_dir) != 0) {
        snprintf(failure, sizeof(failure), "%s", gcb_last_error());
        goto stage_failed;
    }
    {
        int committed = commit_export_files(files, file_count);
        if (committed == -2) {
            export_logf(request->project_dir, "[Export] Recovery files retained in %s\n", stage);
            return export_fail(request->project_dir, error, error_size,
                               "export rollback failed; recovery files remain in staging directory");
        }
        if (committed != 0) {
            snprintf(failure, sizeof(failure), "could not replace export files; previous output restored");
            goto stage_failed;
        }
    }
    clean_export_stage(stage, request->project_dir);
    export_logf(request->project_dir, "[Export] Bundle written: %s\n", output_bundle);
    export_logf(request->project_dir, "[Export] Complete: %s (%s, %s)\n",
                project_name, preset.platform, preset.architecture);
    printf("Exported %s (%s, %s)\n", project_name, preset.platform, preset.architecture);
    if (browser_export) printf("  page: %s/index.html\n", output_dir);
    else printf("  executable: %s\n", output_exe);
    printf("  bundle: %s\n", output_bundle);
    if (error && error_size) error[0] = '\0';
    return 0;

stage_failed:
    clean_export_stage(stage, request->project_dir);
    return export_fail(request->project_dir, error, error_size,
                       failure[0] ? failure : "export staging failed");
}
