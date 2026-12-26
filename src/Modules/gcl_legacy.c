/* Legacy C diagnostics. This is linked into gcl itself and invoked
   automatically for C-only .gcsf files and C sections marked #c_include true.
   It only runs GCC's analyzer and syntax checker: no binary is produced. */

#define _POSIX_C_SOURCE 200809L

#include "gcl_legacy.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
int gcl_legacy_check_source(const char *name, const char *dir,
                            const char *source, size_t len, unsigned line) {
    (void)name; (void)dir; (void)source; (void)len; (void)line;
    fputs("Legacy C compilation is currently supported on Linux only.\n", stderr);
    return 1;
}
int gcl_legacy_crun_source(const char *name, const char *dir,
                           const char *source, size_t len, unsigned line,
                           int argc, char **argv) {
    (void)argc; (void)argv;
    return gcl_legacy_check_source(name, dir, source, len, line);
}
int gcl_legacy_build_source(const char *name, const char *dir,
                            const char *source, size_t len, unsigned line,
                            const char *output) {
    (void)output;
    return gcl_legacy_check_source(name, dir, source, len, line);
}
#elif defined(__EMSCRIPTEN__)
int gcl_legacy_check_source(const char *name, const char *dir,
                            const char *source, size_t len, unsigned line) {
    (void)name; (void)dir; (void)source; (void)len; (void)line;
    fputs("Legacy C diagnostics are unavailable in the browser runtime.\n", stderr);
    return 1;
}
int gcl_legacy_crun_source(const char *name, const char *dir,
                           const char *source, size_t len, unsigned line,
                           int argc, char **argv) {
    (void)argc; (void)argv;
    return gcl_legacy_check_source(name, dir, source, len, line);
}
int gcl_legacy_build_source(const char *name, const char *dir,
                            const char *source, size_t len, unsigned line,
                            const char *output) {
    (void)output;
    return gcl_legacy_check_source(name, dir, source, len, line);
}
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;

static int wait_child(pid_t child) {
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("Legacy: waitpid");
        return 127;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 127;
}

static int contains(const char *line, const char *needle) {
    return strstr(line, needle) != NULL;
}

static int write_all(int fd, const char *data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = write(fd, data + offset, len - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        offset += (size_t)n;
    }
    return 1;
}

static int is_ident_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_ident_char(unsigned char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static const char *skip_c_trivia(const char *p) {
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n') p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) p++;
            if (*p) p += 2;
            continue;
        }
        return p;
    }
}

static int is_scan_function(const char *name, size_t len, unsigned *format_arg) {
    static const struct { const char *name; unsigned arg; } funcs[] = {
        {"scanf", 0}, {"vscanf", 0}, {"fscanf", 1}, {"vfscanf", 1},
        {"sscanf", 1}, {"vsscanf", 1}
    };
    for (size_t i = 0; i < sizeof(funcs) / sizeof(funcs[0]); ++i) {
        if (strlen(funcs[i].name) == len &&
            memcmp(name, funcs[i].name, len) == 0) {
            *format_arg = funcs[i].arg;
            return 1;
        }
    }
    return 0;
}

/* Find the requested top-level argument in a call, skipping nested expressions,
   comments and quoted literals. Returns NULL for malformed or incomplete calls. */
static const char *call_argument(const char *open, unsigned wanted) {
    const char *p = open + 1;
    for (unsigned index = 0; ; ++index) {
        p = skip_c_trivia(p);
        if (!*p || *p == ')') return NULL;
        const char *start = p;
        unsigned parens = 0, brackets = 0, braces = 0;
        while (*p) {
            if (p[0] == '/' && (p[1] == '/' || p[1] == '*')) {
                p = skip_c_trivia(p);
                continue;
            }
            if (*p == '"' || *p == '\'') {
                char quote = *p++;
                while (*p && *p != quote) {
                    if (*p == '\\' && p[1]) p++;
                    p++;
                }
                if (*p) p++;
                continue;
            }
            if (*p == '(') parens++;
            else if (*p == ')') {
                if (parens == 0 && brackets == 0 && braces == 0) break;
                if (parens > 0) parens--;
            } else if (*p == '[') brackets++;
            else if (*p == ']' && brackets > 0) brackets--;
            else if (*p == '{') braces++;
            else if (*p == '}' && braces > 0) braces--;
            else if (*p == ',' && parens == 0 && brackets == 0 && braces == 0) break;
            p++;
        }
        if (index == wanted) return start;
        if (*p != ',') return NULL;
        p++;
    }
}

static int append_format_literal(const char **cursor, char *out, size_t cap,
                                 size_t *used) {
    const char *p = skip_c_trivia(*cursor);
    /* C string prefixes are part of the token, not the format text. */
    if ((p[0] == 'L' || p[0] == 'u' || p[0] == 'U') && p[1] == '"') p++;
    else if (p[0] == 'u' && p[1] == '8' && p[2] == '"') p += 2;
    if (*p != '"') return 0;
    p++;
    while (*p && *p != '"') {
        unsigned char value = (unsigned char)*p++;
        if (value == '\\' && *p) {
            unsigned char escaped = (unsigned char)*p++;
            switch (escaped) {
                case 'n': value = '\n'; break;
                case 'r': value = '\r'; break;
                case 't': value = '\t'; break;
                case 'v': value = '\v'; break;
                case 'f': value = '\f'; break;
                case 'a': value = '\a'; break;
                case 'b': value = '\b'; break;
                case '\\': value = '\\'; break;
                case '\'': value = '\''; break;
                case '"': value = '"'; break;
                case '?': value = '?'; break;
                case 'x': {
                    unsigned number = 0, digits = 0;
                    while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
                           (*p >= 'A' && *p <= 'F')) {
                        unsigned char c = (unsigned char)*p++;
                        unsigned d = c <= '9' ? (unsigned)(c - '0') :
                                     c <= 'F' ? (unsigned)(c - 'A' + 10) :
                                                (unsigned)(c - 'a' + 10);
                        number = (number * 16U + d) & 255U;
                        digits++;
                    }
                    if (digits) value = (unsigned char)number;
                    else value = 'x';
                    break;
                }
                default:
                    if (escaped >= '0' && escaped <= '7') {
                        unsigned number = (unsigned)(escaped - '0');
                        unsigned digits = 1;
                        while (digits < 3 && *p >= '0' && *p <= '7') {
                            number = number * 8U + (unsigned)(*p++ - '0');
                            digits++;
                        }
                        value = (unsigned char)number;
                    } else value = escaped;
                    break;
            }
        }
        if (*used + 1 >= cap) return -1;
        out[(*used)++] = (char)value;
    }
    if (*p != '"') return -1;
    *cursor = p + 1;
    return 1;
}

static size_t char_array_capacity(const char *source, const char *before,
                                  const char *name, size_t name_len) {
    const char *p = source;
    size_t result = 0;
    while (*p && p < before) {
        if (p[0] == '/' && p[1] == '/') {
            while (*p && p < before && *p != '\n') p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && p < before && !(p[0] == '*' && p[1] == '/')) p++;
            if (*p && p < before) p += 2;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            char quote = *p++;
            while (*p && p < before && *p != quote) {
                if (*p == '\\' && p + 1 < before) p++;
                p++;
            }
            if (*p && p < before) p++;
            continue;
        }
        if (!is_ident_start((unsigned char)*p)) { p++; continue; }
        const char *type = p++;
        while (is_ident_char((unsigned char)*p)) p++;
        if ((size_t)(p - type) != 4 || memcmp(type, "char", 4) != 0) continue;
        const char *decl = skip_c_trivia(p);
        if (strncmp(decl, "const", 5) == 0 && !is_ident_char((unsigned char)decl[5]))
            decl = skip_c_trivia(decl + 5);
        if (*decl == '*') continue;
        if (!is_ident_start((unsigned char)*decl)) continue;
        const char *ident = decl++;
        while (is_ident_char((unsigned char)*decl)) decl++;
        if ((size_t)(decl - ident) != name_len || memcmp(ident, name, name_len) != 0)
            continue;
        decl = skip_c_trivia(decl);
        if (*decl++ != '[') continue;
        decl = skip_c_trivia(decl);
        if (*decl < '0' || *decl > '9') continue;
        size_t capacity = 0;
        while (*decl >= '0' && *decl <= '9') {
            size_t digit = (size_t)(*decl++ - '0');
            if (capacity > (SIZE_MAX - digit) / 10) { capacity = 0; break; }
            capacity = capacity * 10 + digit;
        }
        if (capacity && *skip_c_trivia(decl) == ']') result = capacity;
    }
    return result;
}

static size_t simple_destination_capacity(const char *argument,
                                          const char *source,
                                          const char *before) {
    const char *p = skip_c_trivia(argument);
    if (*p == '&') p = skip_c_trivia(p + 1);
    if (!is_ident_start((unsigned char)*p)) return 0;
    const char *name = p++;
    while (is_ident_char((unsigned char)*p)) p++;
    size_t name_len = (size_t)(p - name);
    if (*skip_c_trivia(p) != ',' && *skip_c_trivia(p) != ')' &&
        *skip_c_trivia(p) != '\0') return 0;
    return char_array_capacity(source, before, name, name_len);
}

static int scan_format_has_issue(const char *format, const char *open,
                                 unsigned first_destination_arg,
                                 const char *source, char *reason,
                                 size_t reason_cap) {
    unsigned destination_index = 0;
    for (size_t i = 0; format[i]; ++i) {
        if (format[i] != '%') continue;
        i++;
        if (!format[i]) break;
        if (format[i] == '%') continue;
        int suppressed = 0;
        if (format[i] == '*') { suppressed = 1; i++; }
        size_t width = 0;
        while (format[i] >= '0' && format[i] <= '9') {
            size_t digit = (size_t)(format[i++] - '0');
            if (width > (SIZE_MAX - digit) / 10) width = SIZE_MAX;
            else width = width * 10 + digit;
        }
        int allocated = 0;
        if (format[i] == 'm') { allocated = 1; i++; }
        if (format[i] == 'h' || format[i] == 'l' || format[i] == 'j' ||
            format[i] == 'z' || format[i] == 't' || format[i] == 'L') {
            char modifier = format[i++];
            if ((modifier == 'h' || modifier == 'l') && format[i] == modifier) i++;
        }
        char conversion = format[i];
        int scanset = conversion == '[';
        if (scanset) {
            i++;
            if (format[i] == '^') i++;
            if (format[i] == ']') i++;
            while (format[i] && format[i] != ']') i++;
        }

        if (suppressed || conversion == '\0') continue;
        if (conversion == 's' || scanset || conversion == 'c') {
            if ((conversion == 's' || scanset) && !width && !allocated) {
                snprintf(reason, reason_cap,
                         "scanf string input conversion has no field width; use a width smaller than the destination capacity or read with fgets and parse the value");
                return 1;
            }
            if (!allocated && width) {
                const char *dest = call_argument(open,
                    first_destination_arg + destination_index);
                size_t capacity = dest ? simple_destination_capacity(dest, source, open) : 0;
                size_t required = width;
                if (conversion == 's' || scanset) {
                    if (required < SIZE_MAX) required++;
                }
                if (capacity && required > capacity) {
                    snprintf(reason, reason_cap,
                             "scanf field width %zu can write %zu bytes into a %zu-byte char array; reduce the width",
                             width, required, capacity);
                    return 1;
                }
            }
        }
        destination_index++;
    }
    return 0;
}

static int report_unbounded_scan_input(const char *source_name,
                                       const char *source,
                                       unsigned source_line) {
    int findings = 0;
    unsigned line = source_line ? source_line : 1;
    const char *p = source;
    while (*p) {
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) {
                if (*p++ == '\n') line++;
            }
            if (*p) p += 2;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            char quote = *p++;
            while (*p && *p != quote) {
                if (*p == '\\' && p[1]) p++;
                if (*p++ == '\n') line++;
            }
            if (*p) p++;
            continue;
        }
        if (!is_ident_start((unsigned char)*p)) {
            if (*p++ == '\n') line++;
            continue;
        }

        const char *name = p++;
        while (is_ident_char((unsigned char)*p)) p++;
        unsigned format_arg = 0;
        if (!is_scan_function(name, (size_t)(p - name), &format_arg)) continue;
        const char *open = skip_c_trivia(p);
        if (*open != '(') continue;
        const char *argument = call_argument(open, format_arg);
        if (!argument) continue;

        char format[8192];
        size_t used = 0;
        const char *cursor = argument;
        int literal = append_format_literal(&cursor, format, sizeof(format), &used);
        if (literal <= 0) continue; /* Dynamic formats need flow analysis. */
        for (;;) {
            size_t previous = used;
            int more = append_format_literal(&cursor, format, sizeof(format), &used);
            if (more <= 0) { used = previous; break; }
        }
        format[used] = '\0';
        char reason[256];
        if (scan_format_has_issue(format, open, format_arg + 1, source,
                                  reason, sizeof(reason))) {
            fprintf(stderr, "%s:%u: warning: %s\n",
                    source_name ? source_name : "source.gcsf", line, reason);
            findings++;
        }
    }
    return findings;
}

static void make_line_directive(char *out, size_t cap, const char *source_name,
                                unsigned line) {
    const char *base = source_name ? source_name : "source.gcsf";
    for (const char *p = base; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    int n = snprintf(out, cap, "#line %u \"", line ? line : 1U);
    if (n < 0 || (size_t)n >= cap) { if (cap) out[0] = '\0'; return; }
    size_t used = (size_t)n;
    for (const unsigned char *p = (const unsigned char *)base; *p; ++p) {
        if (*p < 32 || *p == 127) continue;
        if (*p == '\\' || *p == '"') {
            if (used + 1 >= cap) break;
            out[used++] = '\\';
        }
        if (used + 1 >= cap) break;
        out[used++] = (char)*p;
    }
    if (used + 3 >= cap) { if (cap) out[0] = '\0'; return; }
    out[used++] = '"';
    out[used++] = '\n';
    out[used] = '\0';
}

static void make_include_paths(const char *source_name, const char *source_root,
                               char file_dir[4096], char root_include[4096],
                               char root_src_include[4096], char root_src[4096]) {
    snprintf(file_dir, 4096, "%s", source_name ? source_name : ".");
    char *slash = strrchr(file_dir, '/');
    if (slash) {
        if (slash == file_dir) slash[1] = '\0';
        else *slash = '\0';
    } else {
        snprintf(file_dir, 4096, ".");
    }
    snprintf(root_include, 4096, "%s/include", source_root ? source_root : ".");
    snprintf(root_src_include, 4096, "%s/src/include", source_root ? source_root : ".");
    snprintf(root_src, 4096, "%s/src", source_root ? source_root : ".");
}

static int explain_diagnostics(const char *log_path) {
    int memory_lifetime = 0, bounds = 0, allocation_size = 0;
    int string_safety = 0, format_safety = 0, unsafe_api = 0, uninitialized = 0;
    int prototype_safety = 0, type_safety = 0;
    int arithmetic = 0, resource = 0, concurrency = 0, other = 0;
    int has_diagnostic = 0;
    FILE *log = fopen(log_path, "r");
    if (!log) return 0;

    char line[4096];
    while (fgets(line, sizeof(line), log)) {
        /* clang-tidy prints aggregate counts for diagnostics suppressed by its
           header filter. They are not actionable findings and overwhelm the
           per-source messages during a project scan. */
        if (strstr(line, " warnings generated.") ||
            strstr(line, " warning generated.")) continue;
        fputs(line, stderr);
        if (strstr(line, "warning:") || strstr(line, "error:")) has_diagnostic = 1;
        if (contains(line, "malloc-leak") || contains(line, "Potential leak") ||
            contains(line, "double-free") ||
            contains(line, "use-after-free") || contains(line, "free-of-non-heap") ||
            contains(line, "null-dereference") || contains(line, "dangling-pointer") ||
            contains(line, "return-local-addr") || contains(line, "stack-address-escape") ||
            contains(line, "memory after it is freed") ||
            contains(line, "address of stack memory")) {
            memory_lifetime = 1;
        } else if (contains(line, "allocation-size") || contains(line, "alloc-size") ||
                   contains(line, "alloc-too-large") || contains(line, "allocation-overflow") ||
                   contains(line, "heap-based buffer overflow") ||
                   contains(line, "tainted (potentially attacker controlled)")) {
            allocation_size = 1;
        } else if (contains(line, "array-bounds") || contains(line, "stringop-overflow") ||
                   contains(line, "out-of-bounds") || contains(line, "tainted-array-index") ||
                   contains(line, "tainted-size")) {
            bounds = 1;
        } else if (contains(line, "stringop-truncation") || contains(line, "format-truncation") ||
                   contains(line, "unterminated") || contains(line, "string-truncation")) {
            string_safety = 1;
        } else if (contains(line, "-Wformat=") || contains(line, "-Werror=format") ||
                   contains(line, "format-nonliteral") || contains(line, "format-security") ||
                   contains(line, "format ‘") || contains(line, "format '")) {
            format_safety = 1;
        } else if (contains(line, "security.insecureAPI") || contains(line, "CWE-119") ||
                   contains(line, " is insecure as it does not provide bounding")) {
            unsafe_api = 1;
        } else if (contains(line, "missing-prototypes") || contains(line, "strict-prototypes") ||
                   contains(line, "missing-declarations")) {
            prototype_safety = 1;
        } else if (contains(line, "incompatible-pointer") || contains(line, "conversion") ||
                   contains(line, "incompatible types")) {
            type_safety = 1;
        } else if (contains(line, "uninitialized") || contains(line, "maybe-uninitialized") ||
                   contains(line, "undefined or garbage value") ||
                   contains(line, "garbage value")) {
            uninitialized = 1;
        } else if (contains(line, "div-by-zero") || contains(line, "overflow") ||
                   contains(line, "shift-count") || contains(line, "shift-negative")) {
            arithmetic = 1;
        } else if (contains(line, "fd-leak") || contains(line, "double-fclose") ||
                   contains(line, "fd-double-close") || contains(line, "resource-leak")) {
            resource = 1;
        } else if (contains(line, "race") || contains(line, "thread")) {
            concurrency = 1;
        } else if (strstr(line, "warning:") || strstr(line, "error:")) {
            other = 1;
        }
    }
    fclose(log);

    if (memory_lifetime || bounds || allocation_size || string_safety || format_safety ||
        unsafe_api || prototype_safety || type_safety || uninitialized || arithmetic ||
        resource || concurrency || other) {
        fputs("\nLegacy diagnostics summary:\n", stderr);
        if (memory_lifetime)
            fputs("  Ownership/lifetime: check allocation ownership, every exit path, pointer validity, and exactly-once release.\n", stderr);
        if (bounds)
            fputs("  Bounds/size: check the valid index range, buffer capacity, and size calculations before access or allocation.\n", stderr);
        if (allocation_size)
            fputs("  Allocation size: check count × element-size overflow, the requested element count, and allocation failure before use.\n", stderr);
        if (string_safety)
            fputs("  String handling: check truncation results and ensure copied strings are terminated before reading them.\n", stderr);
        if (format_safety)
            fputs("  Format arguments: make each conversion specifier match the exact type and capacity of its argument.\n", stderr);
        if (unsafe_api)
            fputs("  Unbounded API use: replace copy/input calls without capacity limits and check the operation result.\n", stderr);
        if (prototype_safety)
            fputs("  Function declarations: give externally visible functions prototypes and write (void) when a function takes no arguments.\n", stderr);
        if (type_safety)
            fputs("  Types/conversions: match pointer and value types; check the source range before narrowing or signed/unsigned conversion.\n", stderr);
        if (uninitialized)
            fputs("  Initialization: give every value a defined value on every path before reading it.\n", stderr);
        if (arithmetic)
            fputs("  Arithmetic: check division, shifts, and signed or size arithmetic for invalid values and overflow.\n", stderr);
        if (resource)
            fputs("  Resource lifetime: close each file or descriptor exactly once on every exit path.\n", stderr);
        if (concurrency)
            fputs("  Concurrency: check shared state and synchronization; this analyzer cannot prove race freedom.\n", stderr);
        if (other)
            fputs("  Other compiler diagnostic: read the source location and analyzer path notes above, then correct the reported issue.\n", stderr);
    }
    return has_diagnostic;
}

static int spawn_logged(char *const command[], const char *log_path) {
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (err != 0) {
        fprintf(stderr, "Legacy: could not prepare analyzer: %s\n", strerror(err));
        return 127;
    }
    err = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO,
                                           log_path, O_WRONLY | O_TRUNC, 0600);
    if (err == 0)
        err = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    pid_t child = -1;
    if (err == 0)
        err = posix_spawnp(&child, command[0], &actions, NULL, command, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (err != 0) {
        fprintf(stderr, "Legacy: could not start %s: %s\n", command[0], strerror(err));
        return 127;
    }
    int result = wait_child(child);
    if (explain_diagnostics(log_path) && result == 0) result = 1;
    return result;
}

static int merge_result(int aggregate, int next) {
    return aggregate == 0 && next != 0 ? next : aggregate;
}

int gcl_legacy_check_source(const char *source_name,
                            const char *source_dir,
                            const char *source,
                            size_t source_len,
                            unsigned source_line) {
    if (!source_name || !source_dir || !source || source_len == 0) {
        fputs("Legacy: C source section is empty or invalid.\n", stderr);
        return 1;
    }

    int source_findings = report_unbounded_scan_input(source_name, source,
                                                       source_line);

    char input_path[] = "/tmp/gcl-legacy-source-XXXXXX";
    char log_path[] = "/tmp/gcl-legacy-log-XXXXXX";
    int input_fd = mkstemp(input_path);
    if (input_fd < 0) { perror("Legacy: create temporary source"); return 1; }
    int log_fd = mkstemp(log_path);
    if (log_fd < 0) {
        perror("Legacy: create diagnostics file");
        close(input_fd);
        unlink(input_path);
        return 1;
    }

    char line_name[512];
    make_line_directive(line_name, sizeof(line_name), source_name, source_line);
    if (!line_name[0]) {
        close(input_fd); close(log_fd); unlink(input_path); unlink(log_path);
        fputs("Legacy: source path is too long for a diagnostic location.\n", stderr);
        return 1;
    }
    size_t header_len = strlen(line_name);
    int write_error = !write_all(input_fd, line_name, header_len) ||
                      !write_all(input_fd, source, source_len);
    if (close(input_fd) != 0) write_error = 1;
    close(log_fd);
    if (write_error) {
        perror("Legacy: write temporary source");
        unlink(input_path);
        unlink(log_path);
        return 1;
    }

    char file_dir[4096], root_include[4096], root_src_include[4096], root_src[4096];
    make_include_paths(source_name, source_dir, file_dir, root_include,
                       root_src_include, root_src);
    char *command[] = {
        "gcc", "-x", "c", "-std=c11", "-Wall", "-Wextra", "-Wpedantic",
        "-Wconversion", "-Wshadow", "-Wformat=2", "-Wstrict-prototypes",
        "-Wmissing-prototypes", "-Warray-bounds=2", "-Wstringop-overflow=4",
        "-fanalyzer", "-Werror", "-O0", "-c", "-o", "/dev/null",
        "-iquote", file_dir, "-I", file_dir, "-I", (char *)source_dir,
        "-I", root_include, "-I", root_src_include, "-I", root_src,
        input_path, NULL
    };
    int result = spawn_logged(command, log_path);
    char *clang_command[] = {
        "clang-tidy", "--quiet", "--header-filter=.*",
        "--checks=-*,clang-analyzer-*,bugprone-*,cert-*,security-*,performance-*,-clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling",
        "--warnings-as-errors=*", input_path, "--", "-x", "c", "-std=c11",
        "-Wall", "-Wextra", "-Wpedantic", "-Wconversion", "-Wshadow",
        "-Wformat=2", "-Wstrict-prototypes", "-iquote", file_dir,
        "-I", file_dir, "-I", (char *)source_dir, "-I", root_include,
        "-I", root_src_include, "-I", root_src, NULL
    };
    int clang_tidy_result = spawn_logged(clang_command, log_path);
    if (clang_tidy_result == 127)
        fputs("Legacy: clang-tidy is unavailable; other analyzers will still run.\n", stderr);
    result = merge_result(result, clang_tidy_result);

    char *clang_analyzer_command[] = {
        "clang", "--analyze", "-x", "c", "-std=c11", "-Wall", "-Wextra",
        "-Wpedantic", "-Wconversion", "-Wshadow", "-Wformat=2",
        "-Wstrict-prototypes", "-Werror", "-Xanalyzer", "-analyzer-output=text",
        "-Xanalyzer", "-analyzer-checker=alpha.security.taint.GenericTaint,optin.taint.TaintedAlloc",
        "-iquote", file_dir, "-I", file_dir, "-I", (char *)source_dir,
        "-I", root_include, "-I", root_src_include, "-I", root_src,
        input_path, "-o", "/dev/null", NULL
    };
    int clang_analyzer_result = spawn_logged(clang_analyzer_command, log_path);
    if (clang_analyzer_result == 127)
        fputs("Legacy: clang analyzer is unavailable; diagnostics may be incomplete.\n", stderr);
    result = merge_result(result, clang_analyzer_result);
    if (source_findings > 0) result = merge_result(result, 1);
    if (unlink(input_path) != 0 && errno != ENOENT)
        fprintf(stderr, "Legacy: could not remove temporary source: %s\n", strerror(errno));
    if (unlink(log_path) != 0 && errno != ENOENT)
        fprintf(stderr, "Legacy: could not remove analyzer log: %s\n", strerror(errno));

    if (result == 0) {
        printf("Legacy C diagnostics: no findings (GCC analyzer + Clang Static Analyzer + Clang-Tidy)\n");
        return 0;
    }
    fprintf(stderr,
            "Legacy C diagnostics complete: findings or analyzer errors were reported (status %d).\n",
            result);
    return result;
}

static int spawn_with_output(char *const command[]) {
    pid_t child = -1;
    int err = posix_spawnp(&child, command[0], NULL, NULL, command, environ);
    if (err != 0) {
        fprintf(stderr, "Legacy: could not start %s: %s\n", command[0], strerror(err));
        return 127;
    }
    return wait_child(child);
}

static int compile_source(const char *source_name, const char *input_path,
                          const char *source_dir,
                          const char *output_path, int instrumented) {
    char *command[40];
    int i = 0;
    command[i++] = "gcc";
    command[i++] = "-x";
    command[i++] = "c";
    command[i++] = "-std=c11";
    command[i++] = "-Wall";
    command[i++] = "-Wextra";
    command[i++] = "-Wpedantic";
    command[i++] = "-Wconversion";
    command[i++] = "-Wshadow";
    command[i++] = "-Wformat=2";
    if (instrumented) {
        command[i++] = "-O0";
        command[i++] = "-g";
        command[i++] = "-fno-omit-frame-pointer";
        command[i++] = "-fsanitize=address,undefined";
        command[i++] = "-fno-sanitize-recover=all";
    } else {
        command[i++] = "-g";
        command[i++] = "-O2";
        command[i++] = "-D_FORTIFY_SOURCE=2";
        command[i++] = "-fstack-protector-strong";
        command[i++] = "-fPIE";
    }
    char file_dir[4096], root_include[4096], root_src_include[4096], root_src[4096];
    make_include_paths(source_name, source_dir, file_dir, root_include,
                       root_src_include, root_src);
    command[i++] = "-iquote";
    command[i++] = file_dir;
    command[i++] = "-I";
    command[i++] = file_dir;
    command[i++] = "-I";
    command[i++] = (char *)source_dir;
    command[i++] = "-I";
    command[i++] = root_include;
    command[i++] = "-I";
    command[i++] = root_src_include;
    command[i++] = "-I";
    command[i++] = root_src;
    command[i++] = (char *)input_path;
    command[i++] = "-o";
    command[i++] = (char *)output_path;
    if (!instrumented) command[i++] = "-pie";
    command[i] = NULL;
    return spawn_with_output(command);
}

static int write_source_temp(const char *source_name, const char *source,
                             size_t source_len,
                             unsigned source_line,
                             char path[sizeof("/tmp/gcl-legacy-source-XXXXXX")]) {
    snprintf(path, sizeof("/tmp/gcl-legacy-source-XXXXXX"),
             "/tmp/gcl-legacy-source-XXXXXX");
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    char line_directive[512];
    make_line_directive(line_directive, sizeof(line_directive), source_name, source_line);
    size_t directive_len = strlen(line_directive);
    if (directive_len == 0 || directive_len >= sizeof(line_directive)) {
        close(fd); unlink(path); return -1;
    }
    size_t written = 0;
    while (written < directive_len) {
        ssize_t n = write(fd, line_directive + written,
                          directive_len - written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); unlink(path); return -1; }
        written += (size_t)n;
    }
    written = 0;
    while (written < source_len) {
        ssize_t n = write(fd, source + written, source_len - written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); unlink(path); return -1; }
        written += (size_t)n;
    }
    if (close(fd) != 0) { unlink(path); return -1; }
    return 0;
}

int gcl_legacy_crun_source(const char *source_name, const char *source_dir,
                           const char *source, size_t source_len,
                           unsigned source_line,
                           int argc, char **argv) {
    if (!source_name || !source_dir || !source || source_len == 0 || argc < 0 ||
        (argc > 0 && !argv)) return 2;
    char input_path[] = "/tmp/gcl-legacy-run-src-XXXXXX";
    if (write_source_temp(source_name, source, source_len, source_line, input_path) != 0) {
        perror("Legacy: prepare C source");
        return 1;
    }
    char executable[] = "/tmp/gcl-legacy-run-XXXXXX";
    int fd = mkstemp(executable);
    if (fd < 0) { perror("Legacy: prepare temporary program"); unlink(input_path); return 1; }
    close(fd);
    int result = compile_source(source_name, input_path, source_dir, executable, 1);
    if (result == 0) {
        char **command = calloc((size_t)argc + 2, sizeof(*command));
        if (!command) result = 1;
        else {
            command[0] = executable;
            for (int i = 0; i < argc; ++i) command[i + 1] = argv[i];
            /* Leave ASAN_OPTIONS untouched. On supported hosts LeakSanitizer
               then runs with its platform default (enabled on Linux), while
               users can still opt out explicitly in their environment. */
            result = spawn_with_output(command);
            free(command);
        }
    }
    unlink(input_path);
    unlink(executable);
    (void)source_name;
    return result;
}

int gcl_legacy_build_source(const char *source_name, const char *source_dir,
                            const char *source, size_t source_len,
                            unsigned source_line,
                            const char *output_path) {
    if (!source_name || !source_dir || !source || source_len == 0 ||
        !output_path || !output_path[0]) return 2;
    char input_path[] = "/tmp/gcl-legacy-build-src-XXXXXX";
    if (write_source_temp(source_name, source, source_len, source_line, input_path) != 0) {
        perror("Legacy: prepare C source");
        return 1;
    }
    int result = compile_source(source_name, input_path, source_dir, output_path, 0);
    unlink(input_path);
    if (result == 0) printf("Legacy C build complete: %s\n", output_path);
    (void)source_name;
    return result;
}
#endif
