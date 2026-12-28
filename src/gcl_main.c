/*
 * gcl_main.c — GCL CLI main entry point.
 *
 * Usage (simple_doc.md):
 *   gcl -ide [file]                 start the IDE
 *   gcl -debug -run file.gcsf       run a GCL script
 *   run file.gcsf                   run a GCL script (installed alias)
 *   gcl -build project.gcdata -o d  build a project (exe + gcBundle)
 *   gcl -new path [--raylib|--no-raylib]  create a project skeleton
 */

#define _GNU_SOURCE   /* for the realpath prototype (POSIX.1-2008; required under -std=c99) */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(__APPLE__) && !defined(_WIN32)
#include <mach-o/dyld.h>
#endif

#ifdef _WIN32
#include <process.h>
#include <direct.h>
#include <io.h>
#include <windows.h>
#define POPEN  _popen
#define PCLOSE _pclose
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <dlfcn.h>
#include <dirent.h>
#include <spawn.h>
#define POPEN  popen
#define PCLOSE pclose
extern char **environ;
#endif

/* global argv so the IDE can locate its own exe */
int g_gcl_argc = 0;
char **g_gcl_argv = NULL;
/* defined in gcl_runner.c — enabled by the -debug flag */
extern int gcl_debug;

/* GCL SimpleRunner — lexer→parser→runner */
#include "gcl_simple_runner.h"
#include "gcl_legacy.h"

#include "gcl_shared_state.h"

/* Project icon — default icon for `gcl -new` + build-time exe icon (gcl_icon.c) */
#include "gcl_icon.h"
#ifdef GCL_UI_EDITOR
int gcl_ui_editor_run(const char *project);
#endif

/* IDE — loaded as a separate DLL (Programs/ide.dll|.so). This keeps gcl.exe small. */
#ifdef _WIN32
typedef int (*GclIdeRunFn)(const char *path);
#else
typedef int (*GclIdeRunFn)(const char *path);
#endif

/* Resolve the actual executable path for argv[0], including shell PATH lookups
   and symlinks. If the user invokes `gcl` from a symlink in ~/.local/bin, we
   must resolve to the real binary under ~/.local/lib/gnuchan/gcl/gcl rather than
   to the symlink path itself, otherwise `Programs/ide.so` is looked up as
   `gcl/Programs/ide.so` relative to the current directory. */
static void get_exe_dir(char *out, size_t outsz) {
    out[0] = '\0';
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)outsz);
    if (n > 0) {
        char *es = strrchr(out, '\\');
        if (!es) es = strrchr(out, '/');
        if (es) *es = '\0';
    }
#elif defined(__EMSCRIPTEN__)
    snprintf(out, outsz, ".");
#elif defined(__APPLE__)
    char executable[4096];
    uint32_t executable_size = (uint32_t)sizeof(executable);
    if (_NSGetExecutablePath(executable, &executable_size) == 0) {
        char resolved[4096];
        const char *path = realpath(executable, resolved) ? resolved : executable;
        snprintf(out, outsz, "%s", path);
        char *es = strrchr(out, '/');
        if (es) *es = '\0';
    }
#else
    if (g_gcl_argc > 0 && g_gcl_argv && g_gcl_argv[0] && g_gcl_argv[0][0]) {
        const char *arg0 = g_gcl_argv[0];
        char probe[4096];
        probe[0] = '\0';

        if (arg0[0] == '/' || arg0[0] == '~') {
            snprintf(probe, sizeof(probe), "%s", arg0);
        } else if (strchr(arg0, '/') != NULL || strchr(arg0, '\\') != NULL) {
            snprintf(probe, sizeof(probe), "%s", arg0);
        } else {
            const char *path_env = getenv("PATH");
            if (path_env && path_env[0]) {
                char paths[8192];
                snprintf(paths, sizeof(paths), "%s", path_env);
                char *save = NULL;
                char *tok = strtok_r(paths, ":", &save);
                while (tok) {
                    snprintf(probe, sizeof(probe), "%s/%s", tok, arg0);
                    struct stat st;
                    if (stat(probe, &st) == 0 && (st.st_mode & S_IXUSR)) {
                        break;
                    }
                    probe[0] = '\0';
                    tok = strtok_r(NULL, ":", &save);
                }
            }
            if (!probe[0]) {
                snprintf(probe, sizeof(probe), "%s", arg0);
            }
        }

        char abs_path[4096];
        if (realpath(probe, abs_path) != NULL) {
            snprintf(out, outsz, "%s", abs_path);
        } else if (probe[0]) {
            snprintf(out, outsz, "%s", probe);
        }

        char *es = strrchr(out, '/');
        if (es) {
            *es = '\0';
        }
    }
#endif
    if (!out[0]) snprintf(out, outsz, ".");
}

static int run_ide(const char *path) {
    char exe_dir[4096] = { 0 };
    get_exe_dir(exe_dir, sizeof(exe_dir));

    /* Expose the gcl.exe path via the environment so the IDE can invoke it
       (gcl -run/-new/-build). ide.dll can no longer access g_gcl_argv; it locates
       it through this environment variable. */
    if (g_gcl_argc > 0 && g_gcl_argv && g_gcl_argv[0] && g_gcl_argv[0][0]) {
#ifdef _WIN32
        _putenv_s("GCL_EXE_PATH", g_gcl_argv[0]);
#else
        setenv("GCL_EXE_PATH", g_gcl_argv[0], 1);
#endif
    }

    /* The DIRECTORY the executable really lives in, with symlinks already
       resolved, published for the same reason and in the same breath.
     *
     * The IDE loads its own backdrop and logo from disk, and a bare
     * "assets/bg.png" means whatever the current directory happens to be when
     * the launcher starts the process - which is nothing to do with where the
     * program is installed. The IDE is started from ~/.local/bin/gcl, a
     * .desktop file, or a terminal sitting anywhere at all, so the relative
     * path found nothing and the pictures were silently absent.
     *
     * GCL_EXE_PATH cannot be used for this: it holds argv[0], which through
     * the installed symlink is ~/.local/bin/gcl and not the binary under
     * ~/.local/lib/gnuchan/gcl/. exe_dir above IS that binary's directory -
     * the very number Programs/ide.so was just found through - so the assets
     * that sit beside it are found by the same path that found the IDE. */
    if (exe_dir[0]) {
#ifdef _WIN32
        _putenv_s("GCL_EXE_DIR", exe_dir);
#else
        setenv("GCL_EXE_DIR", exe_dir, 1);
#endif
    }

#ifdef _WIN32
    char ide_path[4096];
    snprintf(ide_path, sizeof(ide_path), "%s\\Programs\\ide.dll", exe_dir);
    HMODULE h = LoadLibraryA(ide_path);
    if (!h) {
        /* Fallback: try via PATH */
        h = LoadLibraryA("ide.dll");
        if (!h) {
            fprintf(stderr, "Error: could not load IDE library '%s'\n", ide_path);
            fprintf(stderr, "Programs/ide.dll is missing from this build. The build did not\n");
            fprintf(stderr, "include IDE sources (src/IDE/*.c). Rebuild with those sources present.\n");
            return 1;
        }
    }
    GclIdeRunFn ide_run = (GclIdeRunFn)(void *)GetProcAddress(h, "gcl_ide_run");
    if (!ide_run) {
        fprintf(stderr, "Error: gcl_ide_run not found in ide.dll\n");
        FreeLibrary(h);
        return 1;
    }
    int rc = ide_run(path);
    FreeLibrary(h);
    return rc;
#else
    char ide_path[4096];
    snprintf(ide_path, sizeof(ide_path), "%s/Programs/ide.so", exe_dir);
    void *h = dlopen(ide_path, RTLD_NOW);
    if (!h) {
        fprintf(stderr, "Error: could not load IDE library '%s': %s\n", ide_path, dlerror());
        fprintf(stderr, "Programs/ide.so is missing from this build. The build did not\n");
        fprintf(stderr, "include IDE sources (src/IDE/*.c). Rebuild with those sources present.\n");
        return 1;
    }
    GclIdeRunFn ide_run = (GclIdeRunFn)dlsym(h, "gcl_ide_run");
    if (!ide_run) {
        fprintf(stderr, "Error: gcl_ide_run not found in ide.so: %s\n", dlerror());
        dlclose(h);
        return 1;
    }
    int rc = ide_run(path);
    dlclose(h);
    return rc;
#endif
}

/* gcBundle build */
#ifndef GCL_SKIP_BUNDLE
int gcb_build_project(const char *project_dir, const char *project_name,
                      const char *out_dir);
int gcb_build_project_runtime(const char *project_dir, const char *runtime_dir,
                              const char *project_name, const char *out_dir);
#endif

/* Platform helpers */
const char *gcl_os_name(void);
int gcl_ensure_dir(const char *dir);
int gcl_clear_dir_contents(const char *dir);

static int project_name_is_single_basename(const char *name) {
    if (!name || !name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    for (const char *p = name; *p; ++p) {
        if (*p == '/' || *p == '\\') return 0;
    }
    return 1;
}

/* ---------- Read file ---------- */
static int path_is_dir(const char *p) {
#ifdef _WIN32
    struct _stat st;
    return (_stat(p, &st) == 0 && (st.st_mode & _S_IFDIR));
#else
    struct stat st;
    return (stat(p, &st) == 0 && S_ISDIR(st.st_mode));
#endif
}

/* Pointer to the LAST path separator ('/' or '\') in p, or NULL when the path
   has no directory part. The idiom this replaces —
      char *s = strrchr(p, '\\'); if (!s) s = strrchr(p, '/');
   — prefers a BACKSLASH even when a FORWARD SLASH appears later in the same
   string, so a mixed path like "_temp\e2e\Demo/project.gcdata" was truncated
   at "_temp\e2e" (dropping the project's own directory). */
static char *path_last_sep(char *p) {
    char *bs = strrchr(p, '\\');
    char *fs = strrchr(p, '/');
    if (!bs) return fs;
    if (!fs) return bs;
    return (bs > fs) ? bs : fs;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    return buf;
}

/* ---------- Run an external interpreter (feed via stdin, no extract) ---------- */
static int run_interpreter(const char *path, const char *interp) {
    char *src = read_file(path);
    if (!src) { fprintf(stderr, "Error: cannot read '%s'\n", path); return 1; }
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "%s -", interp);
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "%s -", interp);
    FILE *p = POPEN(cmd, "w");
    if (!p) { free(src); return 1; }
    fwrite(src, 1, strlen(src), p);
    int rc = PCLOSE(p);
    free(src);
    return rc;
#else
    int pipefd[2];
    if (pipe(pipefd) != 0) { free(src); return 1; }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        execlp(interp, interp, "-", (char *)NULL);
        _exit(127);
    }
    close(pipefd[0]);
    size_t len = strlen(src);
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(pipefd[1], src + written, len - written);
        if (n <= 0) break;
        written += (size_t)n;
    }
    close(pipefd[1]);
    free(src);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
#endif
}

/* ---------- Run a GCL script: the real lexer→parser→runner pipeline ---------- */
static int has_c_source_suffix(const char *path) {
    if (!path) return 0;
    const char *ext = strrchr(path, '.');
    return ext && (strcmp(ext, ".gcsf") == 0 || strcmp(ext, ".c") == 0 ||
                   strcmp(ext, ".h") == 0);
}

static int looks_like_c_source(const char *path, const char *src) {
    if (!path || !src) return 0;
    const char *ext = strrchr(path, '.');
    if (!ext) return 0;
    if (strcmp(ext, ".c") == 0 || strcmp(ext, ".h") == 0) return 1;
    if (strcmp(ext, ".gcsf") != 0) return 0;

    /* GCL scripts also use C-shaped `main` declarations. A native module
       directive identifies those files before the shared syntax is considered. */
    const char *scan = src;
    while (*scan) {
        const char *end = strchr(scan, '\n');
        size_t length = end ? (size_t)(end - scan) : strlen(scan);
        const char *p = scan;
        while ((size_t)(p - scan) < length && (*p == ' ' || *p == '\t')) p++;
        if ((size_t)(p - scan) + 7 <= length && strncmp(p, "#native", 7) == 0)
            return 0;
        if ((size_t)(p - scan) + 8 <= length && strncmp(p, "#include", 8) == 0) {
            const char *endp = scan + length;
            const char *q = p + 8;
            while (q < endp && (*q == ' ' || *q == '\t')) q++;
            if (q < endp && (*q == '"' || *q == '<')) {
                const char *close = memchr(q + 1, *q == '"' ? '"' : '>', (size_t)(endp - q - 1));
                if (close && close - q > 5 && memcmp(close - 5, ".gcsf", 5) == 0)
                    return 0;
            }
        }
        scan = end ? end + 1 : scan + length;
    }

    /* A standard C header is a strong signal. GCL's #include normally names
       another GCL source file, so this keeps ordinary GCL includes on the
       existing interpreter path. */
    const char *line = src;
    while (*line) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        const char *p = line;
        while ((size_t)(p - line) < length && (*p == ' ' || *p == '\t')) p++;
        if ((size_t)(p - line) + 10 <= length && strncmp(p, "#include <", 10) == 0) {
            const char *close = memchr(p + 10, '>', length - (size_t)(p + 10 - line));
            if (close && close > p + 10 && close[-1] == 'h') return 1;
        }
        line = end ? end + 1 : line + length;
    }

    /* A .gcsf entry point uses C-like syntax. Use -crun or
       #c_include true for headerless C sources. */
    return 0;
}

static int line_is_c_include_directive(const char *src, size_t start, size_t end,
                                       int *in_block_comment) {
    size_t p = start;
    int first_token = 1;
    int is_directive = 0;
    while (p < end) {
        if (*in_block_comment) {
            while (p + 1 < end && !(src[p] == '*' && src[p + 1] == '/')) p++;
            if (p + 1 >= end) return 0;
            p += 2;
            *in_block_comment = 0;
            continue;
        }
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r') { p++; continue; }
        if (p + 1 < end && src[p] == '/' && src[p + 1] == '*') {
            p += 2;
            *in_block_comment = 1;
            continue;
        }
        if (p + 1 < end && src[p] == '/' && src[p + 1] == '/') return 0;
        static const char directive[] = "#c_include true";
        size_t directive_len = sizeof(directive) - 1;
        if (first_token) {
            if (end - p >= directive_len &&
                memcmp(src + p, directive, directive_len) == 0 &&
                (p + directive_len == end || src[p + directive_len] == ' ' ||
                 src[p + directive_len] == '\t' || src[p + directive_len] == '\r' ||
                 (p + directive_len + 1 < end && src[p + directive_len] == '/' &&
                  (src[p + directive_len + 1] == '/' ||
                   src[p + directive_len + 1] == '*')))) {
                is_directive = 1;
                p += directive_len;
            } else {
                first_token = 0;
            }
        } else if (is_directive) {
            is_directive = 0;
        }
        if (src[p] == '"' || src[p] == '\'') {
            char quote = src[p++];
            while (p < end && src[p] != quote) {
                if (src[p] == '\\' && p + 1 < end) p++;
                p++;
            }
            if (p < end) p++;
            first_token = 0;
        } else {
            p++;
            first_token = 0;
        }
    }
    return is_directive;
}

static int find_c_include_section(const char *src, size_t len,
                                  size_t *gcl_len, size_t *c_start) {
    size_t at = 0;
    int found = 0;
    int in_block_comment = 0;
    while (at < len) {
        size_t end = at;
        while (end < len && src[end] != '\n') end++;
        if (line_is_c_include_directive(src, at, end, &in_block_comment)) {
            if (found) return -1;
            found = 1;
            *gcl_len = at;
            *c_start = end < len ? end + 1 : end;
        }
        at = end < len ? end + 1 : len;
    }
    return found;
}

static void source_directory(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path ? path : ".");
    char *slash = path_last_sep(out);
    if (slash) {
        if (slash == out) slash[1] = '\0';
        else *slash = '\0';
    } else {
        snprintf(out, cap, ".");
    }
}

static int run_gcl_source(const char *path, const char *src, size_t len,
                          int script_argc, char **script_argv) {
    char *isolated = malloc(len + 1);
    if (!isolated) {
        fputs("Error: out of memory while preparing GCL source.\n", stderr);
        return 1;
    }
    memcpy(isolated, src, len);
    isolated[len] = '\0';
    char base_dir[4096];
    char dir_tmp[4096];
    source_directory(path, dir_tmp, sizeof(dir_tmp));
#ifdef _WIN32
    _fullpath(base_dir, dir_tmp, sizeof(base_dir));
#else
    if (realpath(dir_tmp, base_dir) == NULL)
        snprintf(base_dir, sizeof(base_dir), "%s", dir_tmp);
#endif
    char shared_file[4096];
#ifdef _WIN32
    const char *pre_proj = getenv("GCL_PROJECT_DIR");
    if (!pre_proj || !pre_proj[0]) _putenv_s("GCL_PROJECT_DIR", base_dir);
    snprintf(shared_file, sizeof(shared_file), "%s\\gcl_shared.state", base_dir);
    _putenv_s("GCL_SHARED_FILE", shared_file);
#else
    const char *pre_proj = getenv("GCL_PROJECT_DIR");
    if (!pre_proj || !pre_proj[0]) setenv("GCL_PROJECT_DIR", base_dir, 1);
    snprintf(shared_file, sizeof(shared_file), "%s/gcl_shared.state", base_dir);
    setenv("GCL_SHARED_FILE", shared_file, 1);
#endif
    int rc = gcl_simple_run_source(isolated, len, path, base_dir, script_argc, script_argv);
    gcl_shared_cleanup();
    free(isolated);
    return rc < 0 ? 1 : rc;
}

static int command_crun(const char *path, int argc, char **argv);

static int run_gcl(const char *path, int script_argc, char **script_argv) {
    char *src = read_file(path);
    if (!src) { fprintf(stderr, "Error: cannot read '%s'\n", path); return 1; }
    size_t src_len = strlen(src), gcl_len = 0, c_start = 0;
    int has_c_section = find_c_include_section(src, src_len, &gcl_len, &c_start);
    if (has_c_section < 0) {
        fprintf(stderr, "Error: '#c_include true' may appear only once.\n");
        free(src);
        return 1;
    }
    if (has_c_section) {
        if (c_start >= src_len) {
            fprintf(stderr, "Error: '#c_include true' is present but the C section is empty.\n");
            free(src);
            return 1;
        }
#ifdef _WIN32
        fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
        free(src);
        return 1;
#else
        (void)gcl_len;
        free(src);
        return command_crun(path, script_argc, script_argv);
#endif
    }
    if (looks_like_c_source(path, src)) {
#ifdef _WIN32
        fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
        free(src);
        return 1;
#else
        free(src);
        return command_crun(path, script_argc, script_argv);
#endif
    }
    int rc = run_gcl_source(path, src, src_len, script_argc, script_argv);
    free(src);
    return rc;
}

/* ---------- Run a program built from a gcBundle ---------- */
#ifndef GCL_SKIP_BUNDLE
#include "gcbundle.h"
#include "gcl_build.h"

static int find_bundle_in_dir(const char *dir, char *out, size_t outsz) {
#ifdef _WIN32
    char pattern[8192];
    snprintf(pattern, sizeof(pattern), "%s\\*.gcBundle", dir);
    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(pattern, &ffd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    snprintf(out, outsz, "%s\\%s", dir, ffd.cFileName);
    FindClose(h);
    return 1;
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *ent;
    int found = 0;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        const char *ext = strrchr(ent->d_name, '.');
        if (ext && strcmp(ext, ".gcBundle") == 0) {
            snprintf(out, outsz, "%s/%s", dir, ent->d_name);
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
#endif
}

static int run_bundle_program(const char *bundle_path) {
    GcbBundle *b = gcb_open(bundle_path);
    if (!b) {
        fprintf(stderr, "Error: cannot open bundle '%s': %s\n", bundle_path, gcb_last_error());
        return 1;
    }
    /* Extract the bundle next to the executable for native modules and assets. */
    char base_dir[4096];
    snprintf(base_dir, sizeof(base_dir), "%s", bundle_path);
    char *slash = path_last_sep(base_dir);
    if (slash == base_dir
#ifdef _WIN32
        || (slash == base_dir + 2 && base_dir[1] == ':')
#endif
    ) slash[1] = '\0';
    else if (slash) *slash = '\0';
    else snprintf(base_dir, sizeof(base_dir), ".");
    uint32_t sz = 0;
    const void *bundle_src = gcb_read_path(b, "main.gcsf", &sz);
    if (!bundle_src) {
        fprintf(stderr, "Error: main.gcsf not found in bundle '%s'\n", bundle_path);
        gcb_close(b);
        return 1;
    }
    if (gcb_extract_all(b, base_dir) != 0) {
        fprintf(stderr, "Error: could not extract bundle to '%s'\n", base_dir);
        gcb_close(b);
        return 1;
    }
    /* CRITICAL: the bundle blob is NOT null-terminated. The lexer/parser reads
       up to a null terminator; without one, random data from the blob is read
       and an "unexpected character" error occurs. Copy the source into a
       null-terminated buffer. */
    char *src = (char *)malloc((size_t)sz + 1);
    if (!src) { gcb_close(b); return 1; }
    memcpy(src, bundle_src, sz);
    src[sz] = '\0';
#ifdef _WIN32
    _putenv_s("GCL_PROJECT_DIR", base_dir);
    {
        char shared_file[4096];
        snprintf(shared_file, sizeof(shared_file), "%s\\gcl_shared.state", base_dir);
        _putenv_s("GCL_SHARED_FILE", shared_file);
    }
#else
    setenv("GCL_PROJECT_DIR", base_dir, 1);
    {
        char shared_file[4096];
        snprintf(shared_file, sizeof(shared_file), "%s/gcl_shared.state", base_dir);
        setenv("GCL_SHARED_FILE", shared_file, 1);
    }
#endif
    /* A bundle has no source file of its own; the diagnostic header names the
       extracted main.gcsf, which is the text a user can actually open. */
    char bundle_main[4096];
    snprintf(bundle_main, sizeof(bundle_main), "%s/main.gcsf", base_dir);
    int rc = gcl_simple_run_source(src, strlen(src), bundle_main, base_dir, 0, NULL);
    free(src);
    gcl_shared_cleanup();
    gcb_close(b);
    return rc < 0 ? 1 : rc;
}
#endif /* GCL_SKIP_BUNDLE */

/* ---------- Create a project skeleton (-new) ---------- */
/* simple_doc.md: gcl -new project_name
   Project_name/
       assets/         --> also used by raylib for GCL native modules
           icon.png    --> default gnuchan logo; becomes the built exe's icon
       external/       --> looks for .so, .dll and similar here (#external <file.dll>)
       include/        --> .gcsf   (#include)
       lib/            --> .gclib  (#lib)
       out/            --> project_name, project_name.gcBundle
       scripts/        --> GCL support files
       main.gcsf
       project.gcdata  --> JSON (schema below, incl. "icon")
*/
/* GCL_ICON_REL_PATH ("assets/icon.png") now lives in gcl_icon.h so the IDE
   (ide_project.c) and this CLI share the same project-icon location. */

static int new_project(const char *path, int with_raylib) {
    if (!path || !path[0]) { fprintf(stderr, "Error: project path required\n"); return 1; }
    gcl_ensure_dir(path);
    const char *dirs[] = { "scripts", "assets", "include", "external", "lib", "out", ".gcl_exports", NULL };
    for (int i = 0; dirs[i]; i++) {
        char buf[4096];
        snprintf(buf, sizeof(buf), "%s/%s", path, dirs[i]);
        gcl_ensure_dir(buf);
    }
    /* Default icon — the embedded gnuchan logo, written as assets/icon.png.
       It is also the icon `gcl -build` stamps onto the produced executable. */
    {
        char icon_path[4096];
        snprintf(icon_path, sizeof(icon_path), "%s/%s", path, GCL_ICON_REL_PATH);
        if (gcl_icon_write_default(icon_path) != 0)
            fprintf(stderr, "Warning: could not write the default project icon '%s'\n", icon_path);
    }
    /* Project name = the LAST path component. Uses the LAST of '/' and '\':
       the old form preferred a backslash even when a forward slash came later,
       so a mixed path such as "a/b\c" produced a name still containing a
       separator. */
    const char *proj_name = "project";
    {
        const char *bs = strrchr(path, '\\');
        const char *fs = strrchr(path, '/');
        const char *last = bs;
        if (!last || (fs && fs > bs)) last = fs;
        if (last && last[1]) proj_name = last + 1;
    }

    /* main.gcsf — simple_doc.md: #native <Stdio> + Stdio.printf
       Raylib is optional; the default template opens a window. */
    char main_path[4096];
    snprintf(main_path, sizeof(main_path), "%s/main.gcsf", path);
    FILE *f = fopen(main_path, "wb");
    if (f) {
        fputs("#native <Stdio>\n", f);
        if (with_raylib) {
            fputs("#native <Raylib>\n", f);
        }
        fputs("\nint main() {\n", f);
        fputs("    Stdio.printf(\"Hello, GCL!\\n\");\n", f);
        /* GCL raylib window: stays open until the user closes it */
        if (with_raylib) {
            fputs("    Raylib.InitWindow(800, 600, \"GCL Project\");\n", f);
            fputs("    Raylib.SetTargetFPS(60);\n", f);
            fputs("    while (!Raylib.WindowShouldClose()) {\n", f);
            fputs("        Raylib.BeginDrawing();\n", f);
            fputs("        Raylib.ClearBackground(Raylib.BLACK);\n", f);
            fputs("        Raylib.DrawText(\"GCL Project\", 20, 20, 20, Raylib.WHITE);\n", f);
            fputs("        Raylib.EndDrawing();\n", f);
            fputs("    }\n", f);
            fputs("    Raylib.CloseWindow();\n", f);
        }
        fputs("    return 0;\n", f);
        fputs("}\n", f);
        fclose(f);
    }
    /* project.gcdata — JSON (simple_doc.md schema) */
    char gcdata[4096];
    snprintf(gcdata, sizeof(gcdata), "%s/project.gcdata", path);
    f = fopen(gcdata, "wb");
    if (f) {
        fprintf(f, "{\n");
        fprintf(f, "  \"project_name\": \"%s\",\n", proj_name);
        fprintf(f, "  \"developer_name\": \"developer\",\n");
        fprintf(f, "  \"version\": 0.100,\n");
        /* Build-time exe icon (Windows PE resource / Linux .desktop). */
        fprintf(f, "  \"icon\": \"%s\",\n", GCL_ICON_REL_PATH);
        fprintf(f, "  \"single_bundle\": false,\n");
        fprintf(f, "  \"gcl_include_path\": \"include\",\n");
        fprintf(f, "  \"gcl_lib_path\": \"lib\",\n");
        fprintf(f, "  \"gcl_external_path\": \"external\",\n");
        fprintf(f, "  \"raylib_asset_directory_path\": \"assets\",\n");
        fprintf(f, "  \"ecs\": {\n");
        fprintf(f, "    \"schema_version\": 1,\n");
        fprintf(f, "    \"entities\": []\n");
        fprintf(f, "  }\n");
        fprintf(f, "}\n");
        fclose(f);
    }

    char export_presets_path[4096];
    snprintf(export_presets_path, sizeof(export_presets_path),
             "%s/export_presets.cfg", path);
    f = fopen(export_presets_path, "wb");
    if (f) {
        fputs("; Build each listed template with a matching CMake target toolchain.\n", f);
        fputs("[preset.linux-x86_64]\n", f);
        fputs("platform=linux\narchitecture=x86_64\ntemplate=linux-x86_64\n", f);
        fputs("output=.gcl_exports/linux-x86_64\n\n", f);
        fputs("[preset.windows-x86_64]\n", f);
        fputs("platform=windows\narchitecture=x86_64\ntemplate=windows-x86_64\n", f);
        fputs("output=.gcl_exports/windows-x86_64\n\n", f);
        fputs("[preset.browser-wasm32]\n", f);
        fputs("platform=browser\narchitecture=wasm32\ntemplate=browser-wasm32\n", f);
        fputs("output=.gcl_exports/browser-wasm32\n", f);
        fclose(f);
    }
    printf("Project created: %s\n", path);
    return 0;
}
/* ---------- Build (-build) ---------- */
#ifndef GCL_SKIP_BUNDLE
static int build_project(const char *gcdata, const char *out_dir_arg) {
    if (!gcdata) { fprintf(stderr, "Error: build requires a project (project.gcdata)\n"); return 1; }
    /* out_dir_arg == NULL means "no -o given": the output then goes to the PROJECT's own
       out/ directory (resolved below, once the project root is known). It used to default
       to the relative path "build", resolved against the CURRENT WORKING DIRECTORY and
       CLEARED before writing — so `gcl -build <proj>` run from the repo root wiped ./build. */
    char out_dir[4096];
    out_dir[0] = '\0';
    if (out_dir_arg && out_dir_arg[0]) snprintf(out_dir, sizeof(out_dir), "%s", out_dir_arg);
    /* Accept a PROJECT DIRECTORY as well as the project.gcdata file itself.
       A directory used to be passed straight to read_file(): fopen() on a
       directory fails, so the name silently fell back to "project" AND the
       project root became the PARENT of the given path — `gcl -build myproj`
       packed the directory ABOVE the project and named the output project.exe. */
    char gcdata_path[4096];
    if (path_is_dir(gcdata))
        snprintf(gcdata_path, sizeof(gcdata_path), "%s/project.gcdata", gcdata);
    else
        snprintf(gcdata_path, sizeof(gcdata_path), "%s", gcdata);
    /* Read the project name from project.gcdata (JSON: "project_name": "X") */
    char *data = read_file(gcdata_path);
    if (!data) {
        fprintf(stderr, "Error: cannot read project file '%s'\n", gcdata_path);
        return 1;
    }
    char name[256] = "project";
    if (data) {
        char *p = strstr(data, "project_name");
        if (p) {
            p = strchr(p, ':');
            if (p) p = strchr(p, '"');
            if (p) {
                p++;
                char *e = strchr(p, '"');
                if (e) {
                    size_t n = (size_t)(e - p);
                    if (n >= sizeof(name)) n = sizeof(name) - 1;
                    memcpy(name, p, n);
                    name[n] = '\0';
                }
            }
        }
        free(data);
    }
    /* Metadata controls several output paths; reject path components before using it. */
    if (!project_name_is_single_basename(name)) {
        fprintf(stderr, "Error: project_name must be a single file name\n");
        return 1;
    }
    {
        char *nm = name;
        while (*nm == '.') nm++;
        if (!*nm) nm = "project";
        memmove(name, nm, strlen(nm) + 1);
        /* also clean invalid characters: space and : ? * " < > | */
        for (char *q = name; *q; q++) {
            if (*q == ' ' || *q == ':' || *q == '?' || *q == '*' || *q == '"' || *q == '<' || *q == '>' || *q == '|')
                *q = '_';
        }
    }
    /* trim trailing / from out_dir */
    {
        size_t odl = strlen(out_dir);
        while (odl > 1 && (out_dir[odl - 1] == '/' || out_dir[odl - 1] == '\\')) { out_dir[odl - 1] = '\0'; odl--; }
    }
    /* project root = the parent of project.gcdata */
    char project_dir[4096];
    snprintf(project_dir, sizeof(project_dir), "%s", gcdata_path);
    char *slash = path_last_sep(project_dir);
    if (slash) *slash = '\0';

    /* No -o given: build into the project's own out/ folder (never into the cwd). */
    if (!out_dir[0]) snprintf(out_dir, sizeof(out_dir), "%s/out", project_dir);

    /* Create the output directory. Rebuilds overwrite only the named bundle
       and executable; never recursively delete a user-supplied output folder. */
    if (gcl_ensure_dir(out_dir) != 0) {
        fprintf(stderr, "Error: could not create output directory '%s'\n", out_dir);
        return 1;
    }
    /* Runtime directory = build/<os>/ where the running gcl.exe lives (under Library/).
       Doc: ".gcBundle — all runtime and dll or so in this place". */
    char runtime_dir[4096] = "";
    get_exe_dir(runtime_dir, sizeof(runtime_dir));

    /* Produce the gcBundle (project + runtime/Library) */
    printf("[Build] 1/3 Packaging project + runtime...\n");
    fflush(stdout);
    if (gcb_build_project_runtime(project_dir, runtime_dir, name, out_dir) != 0) {
        fprintf(stderr, "Error: could not build project\n");
        return 1;
    }
    printf("[Build] 2/3 Copying the executable...\n");
    fflush(stdout);

    /* Doc: Project_name.exe — copy the currently running gcl exe into out_dir */
    {
        const char *src_exe = (g_gcl_argc > 0 && g_gcl_argv && g_gcl_argv[0]) ? g_gcl_argv[0] : NULL;
        if (src_exe && src_exe[0]) {
#ifdef _WIN32
            char dest[4096];
            snprintf(dest, sizeof(dest), "%s\\%s.exe", out_dir, name);
            if (CopyFileA(src_exe, dest, FALSE)) {
                printf("Built: %s\n", dest);
                /* The project's "icon" (project.gcdata) becomes the exe icon. */
                if (gcl_icon_apply_project(project_dir, dest, name) == 0)
                    printf("Icon applied: %s\n", name);
                else
                    fprintf(stderr, "Warning: could not apply the project icon: %s\n",
                            gcl_icon_last_error());
            } else {
                fprintf(stderr, "Warning: could not copy %s -> %s\n", src_exe, dest);
            }
#else
            char dest[4096];
            snprintf(dest, sizeof(dest), "%s/%s", out_dir, name);
            pid_t copy_pid = fork();
            int copy_status = -1;
            if (copy_pid == 0) {
                execlp("cp", "cp", src_exe, dest, (char *)NULL);
                _exit(127);
            }
            if (copy_pid > 0) {
                while (waitpid(copy_pid, &copy_status, 0) < 0 && errno == EINTR) {}
            }
            if (copy_pid > 0 && WIFEXITED(copy_status) && WEXITSTATUS(copy_status) == 0) {
                printf("Built: %s\n", dest);
                /* Linux: icon PNG + .desktop launcher next to the executable. */
                if (gcl_icon_apply_project(project_dir, dest, name) == 0)
                    printf("Icon applied: %s\n", name);
                else
                    fprintf(stderr, "Warning: could not apply the project icon: %s\n",
                            gcl_icon_last_error());
            } else {
                fprintf(stderr, "Warning: could not copy %s -> %s\n", src_exe, dest);
            }
#endif
        }
    }

    printf("[Build] 3/3 Done.\n");
    fflush(stdout);
    printf("Built: %s.gcBundle -> %s\n", name, out_dir);
    return 0;
}
#endif /* GCL_SKIP_BUNDLE (build_project) */

static const char *program_basename(const char *path) {
    const char *base = path ? path : "";
    for (const char *p = base; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base;
}

static int load_c_section(const char *path, char **owned_source,
                          const char **c_source, size_t *c_length,
                          size_t *gcl_length, unsigned *c_line,
                          char *dir, size_t dir_size) {
    char *src = read_file(path);
    if (!src) { fprintf(stderr, "Error: cannot read '%s'\n", path); return -1; }
    size_t len = strlen(src), gcl_len = 0, c_start = 0;
    int marked = find_c_include_section(src, len, &gcl_len, &c_start);
    if (marked < 0) {
        fprintf(stderr, "Error: '#c_include true' may appear only once.\n");
        free(src);
        return -1;
    }
    if (!marked) {
        if (!looks_like_c_source(path, src)) {
            fprintf(stderr, "Error: '%s' does not contain a detected C program.\n", path);
            free(src);
            return 0;
        }
        c_start = 0;
        c_length[0] = len;
        if (gcl_length) *gcl_length = 0;
        if (c_line) *c_line = 1;
    } else {
        if (c_start >= len) {
            fprintf(stderr, "Error: '#c_include true' is present but the C section is empty.\n");
            free(src);
            return -1;
        }
        c_length[0] = len - c_start;
        if (gcl_length) *gcl_length = gcl_len;
        if (c_line) {
            unsigned line = 1;
            for (size_t i = 0; i < c_start; ++i)
                if (src[i] == '\n') line++;
            *c_line = line;
        }
    }
    source_directory(path, dir, dir_size);
    *owned_source = src;
    *c_source = src + c_start;
    return 1;
}

typedef struct {
    const char *include_root;
    size_t sources;
    size_t failures;
} GclCTestTree;

static int is_generated_directory(const char *name) {
    static const char *skip[] = {
        ".git", "_temp", "build", "out", "dist", "target", "node_modules"
    };
    for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); ++i)
        if (strcmp(name, skip[i]) == 0) return 1;
    return 0;
}

static void check_c_tree_file(const char *path, GclCTestTree *tree) {
    const char *ext = strrchr(path, '.');
    int is_gcsf = ext && strcmp(ext, ".gcsf") == 0;
    char *src = read_file(path);
    if (!src) {
        fprintf(stderr, "Legacy: cannot read '%s'\n", path);
        tree->failures++;
        return;
    }
    size_t len = strlen(src), gcl_len = 0, c_start = 0;
    const char *c_src = src;
    size_t c_len = len;
    unsigned first_line = 1;
    if (is_gcsf) {
        int marked = find_c_include_section(src, len, &gcl_len, &c_start);
        if (marked < 0) {
            fprintf(stderr, "Error: '#c_include true' may appear only once in '%s'.\n", path);
            tree->failures++;
            free(src);
            return;
        }
        if (!marked && !looks_like_c_source(path, src)) {
            free(src);
            return;
        }
        if (marked) {
            if (c_start >= len) {
                fprintf(stderr, "Error: C section is empty in '%s'.\n", path);
                tree->failures++;
                free(src);
                return;
            }
            c_src = src + c_start;
            c_len = len - c_start;
            for (size_t i = 0; i < c_start; ++i)
                if (src[i] == '\n') first_line++;
        }
    }
    tree->sources++;
    printf("Legacy: checking %s\n", path);
    if (gcl_legacy_check_source(path, tree->include_root, c_src, c_len, first_line) != 0)
        tree->failures++;
    free(src);
}

static void scan_c_tree(const char *path, GclCTestTree *tree, unsigned depth) {
    if (depth > 64) {
        fprintf(stderr, "Legacy: directory depth limit reached at '%s'.\n", path);
        tree->failures++;
        return;
    }
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "Legacy: cannot inspect '%s' (Windows error %lu).\n",
                path, (unsigned long)GetLastError());
        tree->failures++;
        return;
    }
    /* Match POSIX lstat behavior: do not follow symlinks/junctions, which can
       otherwise create cycles while recursively scanning a project tree. */
    if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) return;
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        const char *ext = strrchr(path, '.');
        if (ext && (strcmp(ext, ".c") == 0 || strcmp(ext, ".h") == 0 ||
                    strcmp(ext, ".gcsf") == 0))
            check_c_tree_file(path, tree);
        return;
    }
    char pattern[4096];
    int pn = snprintf(pattern, sizeof(pattern), "%s\\*", path);
    if (pn < 0 || (size_t)pn >= sizeof(pattern)) {
        fprintf(stderr, "Legacy: path is too long under '%s'.\n", path);
        tree->failures++;
        return;
    }
    WIN32_FIND_DATAA entry;
    HANDLE search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND) {
            fprintf(stderr, "Legacy: cannot read directory '%s' (Windows error %lu).\n",
                    path, (unsigned long)err);
            tree->failures++;
        }
        return;
    }
    do {
        if (strcmp(entry.cFileName, ".") == 0 || strcmp(entry.cFileName, "..") == 0 ||
            is_generated_directory(entry.cFileName)) continue;
        char child[4096];
        int n = snprintf(child, sizeof(child), "%s\\%s", path, entry.cFileName);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            fprintf(stderr, "Legacy: path is too long under '%s'.\n", path);
            tree->failures++;
            continue;
        }
        scan_c_tree(child, tree, depth + 1);
    } while (FindNextFileA(search, &entry));
    FindClose(search);
#else
    struct stat st;
    if (lstat(path, &st) != 0) {
        fprintf(stderr, "Legacy: cannot inspect '%s': %s\n", path, strerror(errno));
        tree->failures++;
        return;
    }
    if (S_ISREG(st.st_mode)) {
        const char *ext = strrchr(path, '.');
        if (ext && (strcmp(ext, ".c") == 0 || strcmp(ext, ".h") == 0 ||
                    strcmp(ext, ".gcsf") == 0))
            check_c_tree_file(path, tree);
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;

    DIR *dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "Legacy: cannot read directory '%s': %s\n", path, strerror(errno));
        tree->failures++;
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
            is_generated_directory(entry->d_name)) continue;
        char child[4096];
        int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            fprintf(stderr, "Legacy: path is too long under '%s'.\n", path);
            tree->failures++;
            continue;
        }
        scan_c_tree(child, tree, depth + 1);
    }
    closedir(dir);
#endif
}

static int command_test_tree(const char *path) {
    GclCTestTree tree = {path, 0, 0};
    scan_c_tree(path, &tree, 0);
    if (tree.sources == 0) {
        fprintf(stderr, "Legacy: no C source or C-containing .gcsf files found under '%s'.\n", path);
        return 1;
    }
    printf("Legacy project diagnostics: %zu source file(s), %zu with findings.\n",
           tree.sources, tree.failures);
    return tree.failures ? 1 : 0;
}

static int command_test(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return command_test_tree(path);
    char *src = NULL;
    const char *c_src = NULL;
    size_t c_len = 0;
    size_t gcl_len = 0;
    unsigned c_line = 1;
    char dir[4096];
    int has_c = load_c_section(path, &src, &c_src, &c_len, &gcl_len, &c_line,
                               dir, sizeof(dir));
    if (has_c < 0) return 1;
    if (has_c == 0) return run_gcl(path, 0, NULL);
#ifdef _WIN32
    fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
    free(src);
    return 1;
#else
    int result = gcl_legacy_check_source(path, dir, c_src, c_len, c_line);
    int native_result = gcl_len > 0 ? run_gcl_source(path, src, gcl_len, 0, NULL) : 0;
    if (result == 0 && native_result != 0) result = native_result;
    free(src);
    return result;
#endif
}

static int command_crun(const char *path, int argc, char **argv) {
    char *src = NULL;
    const char *c_src = NULL;
    size_t c_len = 0;
    size_t gcl_len = 0;
    unsigned c_line = 1;
    char dir[4096];
    int has_c = load_c_section(path, &src, &c_src, &c_len, &gcl_len, &c_line,
                               dir, sizeof(dir));
    if (has_c <= 0) return 1;
#ifdef _WIN32
    fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
    free(src);
    return 1;
#else
    int result = gcl_legacy_check_source(path, dir, c_src, c_len, c_line);
    int native_result = gcl_len > 0 ? run_gcl_source(path, src, gcl_len, argc, argv) : 0;
    if (result == 0 && native_result != 0) result = native_result;
    int runtime_result = gcl_legacy_crun_source(path, dir, c_src, c_len, c_line,
                                                argc, argv);
    if (result == 0 && runtime_result != 0) result = runtime_result;
    free(src);
    return result;
#endif
}

static int default_build_name(const char *source, char *out, size_t cap) {
    const char *base = program_basename(source);
    size_t len = strlen(base);
    const char *ext = strrchr(base, '.');
    if (ext) len = (size_t)(ext - base);
    if (len == 0 || len + 7 >= cap) return 0;
    memcpy(out, "build/", 6);
    memcpy(out + 6, base, len);
    out[6 + len] = '\0';
    return 1;
}

static int command_cbuild(const char *path, const char *output) {
    char *src = NULL;
    const char *c_src = NULL;
    size_t c_len = 0;
    size_t gcl_len = 0;
    unsigned c_line = 1;
    char dir[4096];
    int has_c = load_c_section(path, &src, &c_src, &c_len, &gcl_len, &c_line,
                               dir, sizeof(dir));
    if (has_c <= 0) return 1;
#ifdef _WIN32
    fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
    free(src);
    return 1;
#else
    char default_output[4096];
    if (!output) {
        if (!default_build_name(path, default_output, sizeof(default_output))) {
            fputs("Error: could not derive program name from source path.\n", stderr);
            free(src);
            return 1;
        }
        (void)mkdir("build", 0755);
        output = default_output;
    }
    int result = gcl_legacy_check_source(path, dir, c_src, c_len, c_line);
    int native_result = gcl_len > 0 ? run_gcl_source(path, src, gcl_len, 0, NULL) : 0;
    if (result == 0 && native_result != 0) result = native_result;
    int build_result = gcl_legacy_build_source(path, dir, c_src, c_len, c_line, output);
    if (result == 0 && build_result != 0) result = build_result;
    free(src);
    return result;
#endif
}

static void command_usage_error(const char *command, const char *detail,
                                const char *syntax);

/* ---------- Usage ---------- */
static void usage(FILE *out) {
    fputs(
        "GCL command help\n"
        "Usage: gcl <command> [arguments]\n"
        "Help:  gcl -help | --help | -h\n"
        "\n"
        "Run GCL programs\n"
        "  -run <file.gcsf> [args...]       Run a GCL script\n"
        "  -debug -run <file.gcsf> [args...] Run with GCL debug diagnostics\n"
        "  -ide [file]                      Open the IDE, optionally with a file\n"
        "  -ui_editor [project-directory]  Open the visual UI editor\n"
        "  run <file.gcsf> [args...]        Installed script runner alias\n"
        "\n"
        "C development\n"
        "  -test, -ctest, -legacy [file|directory] Analyze C files and hybrid GCL sections\n"
        "  -crun [file] [args...]           Analyze, sanitizer-build, then run C\n"
        "  -cbuild [file] [name|-o path]    Analyze, then build C (default: build/<name>)\n"
        "\n"
        "Project commands\n"
        "  -export <project> --preset name [options] Export with a platform template\n"
        "  -validate-template <dir> <platform> <arch> Validate an export template\n"
        "  -build <project.gcdata> [-o dir] Build using the current runtime\n"
        "  -new <path> [project options]    Create a project\n"
        "\n"
        "Export options\n"
        "  --templates <dir>                Directory containing platform templates\n"
        "  -o <dir>                         Export output directory\n"
        "  --list-presets                   List presets from the project\n"
        "\n"
        "Use a command-specific usage line after an error for its required arguments.\n",
        out);
}

static void command_usage_error(const char *command, const char *detail,
                                const char *syntax) {
    fprintf(stderr, "Error: %s\nUsage: gcl %s\nRun 'gcl -help' for all commands.\n",
            detail, syntax ? syntax : command);
}

static int option_token(const char *value) {
    return value && value[0] == '-' && value[1] != '\0';
}

static size_t command_edit_distance(const char *a, const char *b) {
    size_t a_len = strlen(a), b_len = strlen(b);
    if (a_len > 63 || b_len > 63) return 64;
    size_t distance[64][64];
    for (size_t i = 0; i <= a_len; ++i) distance[i][0] = i;
    for (size_t j = 0; j <= b_len; ++j) distance[0][j] = j;
    for (size_t i = 1; i <= a_len; ++i) {
        for (size_t j = 1; j <= b_len; ++j) {
            size_t insertion = distance[i][j - 1] + 1;
            size_t deletion = distance[i - 1][j] + 1;
            size_t substitution = distance[i - 1][j - 1] + (a[i - 1] != b[j - 1]);
            size_t best = insertion < deletion ? insertion : deletion;
            if (substitution < best) best = substitution;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                size_t transposition = distance[i - 2][j - 2] + 1;
                if (transposition < best) best = transposition;
            }
            distance[i][j] = best;
        }
    }
    return distance[a_len][b_len];
}

static void unknown_command_error(const char *command) {
    static const char *known[] = {
        "-help", "--help", "-h", "-ide", "-ui_editor", "-run", "-debug", "-test", "-ctest",
        "-crun", "-cbuild", "-build", "-new"
    };
    const char *suggestion = NULL;
    size_t best = 64;
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        size_t distance = command_edit_distance(command, known[i]);
        if (distance < best) { best = distance; suggestion = known[i]; }
    }
    fprintf(stderr, "Error: unknown command '%s'.\n", command);
    if (suggestion && best <= 2)
        fprintf(stderr, "Did you mean 'gcl %s'?\n", suggestion);
    fputs("Run 'gcl -help' to see commands grouped by purpose.\n", stderr);
}

int main(int argc, char **argv) {
    g_gcl_argc = argc;
    g_gcl_argv = argv;

#ifdef _WIN32
    /* Make console output UTF-8 — so non-ASCII characters display correctly */
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    /* Native modules may depend on other DLLs in the same Library directory. */
    {
        char exe_dir[4096] = { 0 }, library_dir[4096];
        get_exe_dir(exe_dir, sizeof(exe_dir));
        int n = snprintf(library_dir, sizeof(library_dir), "%s\\Library", exe_dir);
        if (n > 0 && (size_t)n < sizeof(library_dir)) SetDllDirectoryA(library_dir);
    }
#endif

    const char *program = program_basename(argc > 0 ? argv[0] : NULL);
    if (strcmp(program, "run") == 0) {
        if (argc < 2) {
            fprintf(stderr, "usage: run file.gcsf [args...]\n");
            return 2;
        }
        return run_gcl(argv[1], argc - 2, argv + 2);
    }



    if (argc >= 2 && (strcmp(argv[1], "-help") == 0 ||
                      strcmp(argv[1], "--help") == 0 ||
                      strcmp(argv[1], "-h") == 0)) {
        if (argc > 2) {
            command_usage_error(argv[1], "help does not take arguments.",
                                "-help | --help");
            return 2;
        }
        usage(stdout);
        return 0;
    }

#ifndef GCL_SKIP_BUNDLE
    if (argc >= 2 && strcmp(argv[1], "-validate-template") == 0) {
        if (argc != 5) {
            command_usage_error("-validate-template", "expected directory, platform and architecture.",
                                "-validate-template <dir> <linux|windows|browser> <x86_64|wasm32>");
            return 2;
        }
        char error[512];
        if (gcl_export_template_validate(argv[2], argv[3], argv[4], error, sizeof(error)) != 0) {
            fprintf(stderr, "Error: %s\n", error);
            return 1;
        }
        printf("Template valid: %s (%s, %s)\n", argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "-bundle") == 0) {
        if (argc != 3) {
            fprintf(stderr, "usage: gcl -bundle file.gcBundle\n");
            return 2;
        }
        return run_bundle_program(argv[2]);
    }
#endif

    if (argc < 2) {
        /* A built project exe (a copy of gcl.exe): if there is a *.gcBundle next
           to it, run main.gcsf from the bundle — it does NOT start the IDE.
           A normal gcl.exe with no args opens the IDE (original behavior). */
#ifndef GCL_SKIP_BUNDLE
        char exe_dir[4096] = { 0 };
        get_exe_dir(exe_dir, sizeof(exe_dir));
        char bundle_path[8192];
        if (find_bundle_in_dir(exe_dir, bundle_path, sizeof(bundle_path))) {
            return run_bundle_program(bundle_path);
        }
#endif
        /* default: IDE */
        return run_ide(NULL);
    }

    if (strcmp(argv[1], "-ui_editor") == 0) {
        if (argc > 3 || (argc == 3 && option_token(argv[2]))) {
            command_usage_error("-ui_editor", "expected at most one project directory.",
                                "-ui_editor [project-directory]");
            return 2;
        }
#ifdef GCL_UI_EDITOR
        return gcl_ui_editor_run(argc == 3 ? argv[2] : NULL);
#else
        fprintf(stderr, "Error: UI editor requires a graphics-enabled desktop GCL build.\n");
        return 1;
#endif
    }

    if (strcmp(argv[1], "-ide") == 0) {
        if (argc > 3) {
            command_usage_error("-ide", "too many arguments for -ide.", "-ide [file]");
            return 2;
        }
        if (argc == 3 && option_token(argv[2])) {
            command_usage_error("-ide", "expected a file path, not an option.", "-ide [file]");
            return 2;
        }
        return run_ide(argc > 2 ? argv[2] : NULL);
    }
    if (strcmp(argv[1], "-run") == 0) {
        if (argc < 3) {
            command_usage_error("-run", "missing GCL source file.", "-run <file.gcsf> [args...]");
            return 2;
        }
        if (option_token(argv[2])) {
            command_usage_error("-run", "expected a source file before script arguments.",
                                "-run <file.gcsf> [args...]");
            return 2;
        }
        /* GCL script arguments: gcl -run file.gcsf a1 a2 → argc/argv a1,a2 */
        return run_gcl(argv[2], argc - 3, argv + 3);
    }
    if (strcmp(argv[1], "-debug") == 0) {
        if (argc < 4 || strcmp(argv[2], "-run") != 0) {
            command_usage_error("-debug", "expected '-debug -run <file.gcsf>'.",
                                "-debug -run <file.gcsf> [args...]");
            return 2;
        }
        if (option_token(argv[3])) {
            command_usage_error("-debug", "expected a GCL source file after '-debug -run'.",
                                "-debug -run <file.gcsf> [args...]");
            return 2;
        }
        gcl_debug = 1;
        return run_gcl(argv[3], argc - 4, argv + 4);
    }
    if (strcmp(argv[1], "-test") == 0 || strcmp(argv[1], "-ctest") == 0 ||
        strcmp(argv[1], "-legacy") == 0) {
        if (argc > 3) {
            command_usage_error(argv[1], "too many arguments for C preflight.",
                                "-test|-ctest [file|directory]");
            return 2;
        }
        if (argc == 3 && option_token(argv[2])) {
            command_usage_error(argv[1], "expected a source file or directory, not an option.",
                                "-test|-ctest [file|directory]");
            return 2;
        }
        return command_test(argc > 2 ? argv[2] : "main.gcsf");
    }
    if (strcmp(argv[1], "-crun") == 0) {
        int arg_start = 2;
        const char *source = "main.gcsf";
        if (argc > 2 && has_c_source_suffix(argv[2])) {
            source = argv[2];
            arg_start = 3;
        }
        return command_crun(source, argc - arg_start, argv + arg_start);
    }
    if (strcmp(argv[1], "-cbuild") == 0) {
        const char *source = "main.gcsf";
        const char *output = NULL;
        int have_source = 0;
        int have_output = 0;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-o") == 0) {
                if (have_output) {
                    command_usage_error("-cbuild", "output path was supplied more than once.",
                                        "-cbuild [file] [name|-o path]");
                    return 2;
                }
                if (i + 1 >= argc) {
                    command_usage_error("-cbuild", "'-o' requires an output path.",
                                        "-cbuild [file] [name|-o path]");
                    return 2;
                }
                output = argv[++i];
                have_output = 1;
            } else if (has_c_source_suffix(argv[i])) {
                if (have_source) {
                    command_usage_error("-cbuild", "only one C source file is accepted.",
                                        "-cbuild [file] [name|-o path]");
                    return 2;
                }
                source = argv[i];
                have_source = 1;
            } else if (option_token(argv[i])) {
                char detail[256];
                snprintf(detail, sizeof(detail), "unknown -cbuild option '%s'.", argv[i]);
                command_usage_error("-cbuild", detail,
                                    "-cbuild [file] [name|-o path]");
                return 2;
            } else if (!have_output) {
                output = argv[i];
                have_output = 1;
            } else {
                command_usage_error("-cbuild", "unexpected extra argument.",
                                    "-cbuild [file] [name|-o path]");
                return 2;
            }
        }
        return command_cbuild(source, output);
    }


#ifndef GCL_SKIP_BUNDLE
    if (strcmp(argv[1], "-export") == 0) {
        if (argc < 4 || option_token(argv[2])) {
            command_usage_error("-export", "expected a project path and export preset.",
                                "-export <project.gcdata|directory> --preset <name> [--templates <dir>] [-o <dir>]");
            return 2;
        }
        char project_dir[4096];
        if (path_is_dir(argv[2])) {
            snprintf(project_dir, sizeof(project_dir), "%s", argv[2]);
        } else {
            snprintf(project_dir, sizeof(project_dir), "%s", argv[2]);
            char *project_sep = path_last_sep(project_dir);
            if (project_sep) {
#ifdef _WIN32
                if (project_sep == project_dir ||
                    (project_sep == project_dir + 2 && project_dir[1] == ':'))
                    project_sep[1] = '\0';
                else
                    *project_sep = '\0';
#else
                if (project_sep == project_dir) project_sep[1] = '\0';
                else *project_sep = '\0';
#endif
            } else {
                snprintf(project_dir, sizeof(project_dir), ".");
            }
        }

        const char *preset_name = NULL;
        const char *templates_dir = NULL;
        const char *output_dir = NULL;
        int list_presets = 0;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--preset") == 0 && i + 1 < argc && !preset_name) {
                preset_name = argv[++i];
            } else if (strcmp(argv[i], "--templates") == 0 && i + 1 < argc && !templates_dir) {
                templates_dir = argv[++i];
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc && !output_dir) {
                output_dir = argv[++i];
            } else if (strcmp(argv[i], "--list-presets") == 0 && !list_presets) {
                list_presets = 1;
            } else {
                command_usage_error("-export", "invalid or repeated export option.",
                                    "-export <project.gcdata|directory> --preset <name> [--templates <dir>] [-o <dir>]");
                return 2;
            }
        }
        if (list_presets) {
            if (preset_name || output_dir || templates_dir) {
                command_usage_error("-export", "--list-presets cannot be combined with export options.",
                                    "-export <project.gcdata|directory> --list-presets");
                return 2;
            }
            GclExportPreset presets[64];
            char preset_error[512];
            int preset_count = gcl_export_presets_load(
                project_dir, presets, 64, preset_error, sizeof(preset_error));
            if (preset_count < 0) {
                fprintf(stderr, "Error: %s\n", preset_error);
                return 1;
            }
            for (int i = 0; i < preset_count; i++)
                printf("%s  (%s, %s; template %s)\n", presets[i].name,
                       presets[i].platform, presets[i].architecture,
                       presets[i].template_name);
            return 0;
        }
        if (!preset_name) {
            command_usage_error("-export", "missing --preset name.",
                                "-export <project.gcdata|directory> --preset <name> [--templates <dir>] [-o <dir>]");
            return 2;
        }
        char default_templates[4096];
        if (!templates_dir) {
            const char *templates_env = getenv("GCL_EXPORT_TEMPLATES_DIR");
            if (templates_env && templates_env[0]) {
                templates_dir = templates_env;
            } else {
                get_exe_dir(default_templates, sizeof(default_templates));
#ifdef _WIN32
                strncat(default_templates, "\\templates",
                        sizeof(default_templates) - strlen(default_templates) - 1);
#else
                strncat(default_templates, "/templates",
                        sizeof(default_templates) - strlen(default_templates) - 1);
#endif
                templates_dir = default_templates;
            }
        }
        GclExportRequest request;
        request.project_dir = project_dir;
        request.preset_name = preset_name;
        request.templates_dir = templates_dir;
        request.output_dir = output_dir;
        char export_error[512];
        if (gcl_export_project(&request, export_error, sizeof(export_error)) != 0) {
            fprintf(stderr, "Error: %s\n", export_error);
            return 1;
        }
        return 0;
    }
#endif

#ifndef GCL_SKIP_BUNDLE
    if (strcmp(argv[1], "-build") == 0) {
        if (argc < 3) {
            command_usage_error("-build", "missing project file.",
                                "-build <project.gcdata> [-o output_dir]");
            return 2;
        }
        if (option_token(argv[2])) {
            command_usage_error("-build", "expected a project file before build options.",
                                "-build <project.gcdata> [-o output_dir]");
            return 2;
        }
        const char *out = NULL, *preset = NULL, *templates = NULL;
        int list_presets = 0;
        for (int i = 3; i < argc; ++i) {
            if (strcmp(argv[i], "-o") == 0 && i + 1 < argc && !out) out = argv[++i];
            else if (strcmp(argv[i], "--preset") == 0 && i + 1 < argc && !preset) preset = argv[++i];
            else if (strcmp(argv[i], "--templates") == 0 && i + 1 < argc && !templates) templates = argv[++i];
            else if (strcmp(argv[i], "--list-presets") == 0 && !list_presets) list_presets = 1;
            else {
                command_usage_error("-build", "invalid or repeated build option.",
                                    "-build <project.gcdata|directory> [--preset <name>] [--templates <dir>] [-o <dir>] [--list-presets]");
                return 2;
            }
        }
        if (preset || templates || list_presets) {
            char project_dir[4096];
            snprintf(project_dir, sizeof(project_dir), "%s", argv[2]);
            if (!path_is_dir(project_dir)) {
                char *sep = path_last_sep(project_dir);
                if (sep) { if (sep == project_dir) sep[1] = '\0'; else *sep = '\0'; }
                else snprintf(project_dir, sizeof(project_dir), ".");
            }
            if (list_presets) {
                if (preset || templates || out) {
                    command_usage_error("-build", "--list-presets cannot be combined with build options.", "-build <project> --list-presets");
                    return 2;
                }
                GclExportPreset presets[64]; char err[512];
                int count = gcl_export_presets_load(project_dir, presets, 64, err, sizeof(err));
                if (count < 0) { fprintf(stderr, "Error: %s\n", err); return 1; }
                for (int i = 0; i < count; i++) printf("%s (%s, %s)\n", presets[i].name, presets[i].platform, presets[i].architecture);
                return 0;
            }
            if (!preset) {
                command_usage_error("-build", "missing --preset name.", "-build <project> --preset <name> [--templates <dir>] [-o <dir>]");
                return 2;
            }
            char default_templates[4096];
            if (!templates) {
                const char *env = getenv("GCL_EXPORT_TEMPLATES_DIR");
                if (env && env[0]) templates = env;
                else {
                    get_exe_dir(default_templates, sizeof(default_templates));
#ifdef _WIN32
                    strncat(default_templates, "\\templates", sizeof(default_templates) - strlen(default_templates) - 1);
#else
                    strncat(default_templates, "/templates", sizeof(default_templates) - strlen(default_templates) - 1);
#endif
                    templates = default_templates;
                }
            }
            GclExportRequest request = { project_dir, preset, templates, out };
            char err[512];
            if (gcl_export_project(&request, err, sizeof(err)) != 0) { fprintf(stderr, "Error: %s\n", err); return 1; }
            return 0;
        }
        return build_project(argv[2], out);
    }
#endif
    if (strcmp(argv[1], "-new") == 0) {
        if (argc < 3) {
            command_usage_error("-new", "missing project path.",
                                "-new <path> [--raylib|--no-raylib]");
            return 2;
        }
        if (option_token(argv[2])) {
            command_usage_error("-new", "expected a project path before project options.",
                                "-new <path> [project options]");
            return 2;
        }
        int raylib = 1;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--raylib") == 0) raylib = 1;
            else if (strcmp(argv[i], "--no-raylib") == 0) raylib = 0;
            else {
                command_usage_error("-new", "unknown project option.",
                                    "-new <path> [--raylib|--no-raylib]");
                return 2;
            }
        }
        return new_project(argv[2], raylib);
    }




    unknown_command_error(argv[1]);
    return 2;
}
