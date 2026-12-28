#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

/*
 * gcbundle_pack.c — turn a directory into a .gcBundle binary package.
 *
 * Output format:
 *   [ GcbHeader ] [ GcbEntryHeader[] ] [ blob ]
 *
 * Directory contents (Library/, scripts/, assets/, etc.) are embedded into a
 * single package.
 *
 * Paths inside the bundle always use '/'. Unreadable files, traversal
 * failures and paths exceeding bundle limits cause the operation to fail.
 */

#include "gcbundle.h"
#include "gcbundle_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdint.h>
#include <errno.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>
#endif

/* ---------- Entry collection ---------- */

typedef struct {
    GcbEntryHeader header;
    unsigned char *data;   /* file content (in memory) */
} Entry;

static Entry *g_entries;
static size_t g_entry_count;
static size_t g_entry_cap;

static int entries_grow(void) {
    if (g_entry_count < g_entry_cap) return 0;
    if (g_entry_count >= GCB_MAX_ENTRIES) return -1;
    size_t new_cap = g_entry_cap ? g_entry_cap * 2 : 64;
    if (new_cap > GCB_MAX_ENTRIES) new_cap = GCB_MAX_ENTRIES;
    if (new_cap > SIZE_MAX / sizeof(Entry)) return -1;
    Entry *ne = (Entry *)realloc(g_entries, new_cap * sizeof(Entry));
    if (!ne) return -1;
    g_entries = ne;
    g_entry_cap = new_cap;
    return 0;
}

static void entries_clear(void) {
    if (!g_entries) return;
    for (size_t i = 0; i < g_entry_count; i++) {
        if (g_entries[i].data) free(g_entries[i].data);
    }
    free(g_entries);
    g_entries = NULL;
    g_entry_count = 0;
    g_entry_cap = 0;
}

/* Does this directory exist? (for top-level validation) */
static int path_is_dir(const char *p) {
#ifdef _WIN32
    struct _stat st;
    return (_stat(p, &st) == 0 && (st.st_mode & _S_IFDIR));
#else
    struct stat st;
    return (stat(p, &st) == 0 && S_ISDIR(st.st_mode));
#endif
}

/* ---------- Bundle size reduction filters ---------- */

/* Does the file name end with a given suffix?
   PK-4: The comparison is ASCII case-insensitive on BOTH platforms. This way
   Linux and Windows have the SAME behavior; uppercase extensions such as
   ".LIB" / ".H" coming from Windows/MSYS compilers are skipped on Linux too
   (otherwise the package would come out with a different size/content across
   platforms). */
static int has_suffix(const char *p, const char *suf) {
    size_t plen = strlen(p), slen = strlen(suf);
    if (plen < slen) return 0;
    const char *a = p + plen - slen;
    for (size_t i = 0; i < slen; i++) {
        char ca = a[i], cb = suf[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
    }
    return 1;
}

static int pack_path_error(const char *action, const char *path) {
    char message[1024];
    snprintf(message, sizeof(message), "pack: %s: %.700s", action, path ? path : "<unknown>");
    gcb_set_error(message);
    return -1;
}

/* Skip build artifacts and obsolete embedded runtime directories. */
static int should_skip(const char *rel, int is_dir) {
    if (!rel || !rel[0]) return 0;
    if (strcmp(rel, "project.gclog") == 0 || strcmp(rel, "gcl_shared.state") == 0)
        return 1;
    const char *basename = strrchr(rel, '/');
    basename = basename ? basename + 1 : rel;
    if (strncmp(basename, ".gcl-export-stage-", strlen(".gcl-export-stage-")) == 0)
        return 1;
    /* Export products live under the project while remaining outside the
       package. Repacking a project must not recursively embed old exports. */
    if (strcmp(rel, ".gcl_exports") == 0 || strncmp(rel, ".gcl_exports/", 13) == 0)
        return 1;
    if (strcmp(rel, "Library/Embeded") == 0 || strncmp(rel, "Library/Embeded/", 16) == 0)
        return 1;
    if (!is_dir) {
        if (has_suffix(rel, ".a") || has_suffix(rel, ".lib") ||
            has_suffix(rel, ".o") || has_suffix(rel, ".def") ||
            has_suffix(rel, ".pdb") || has_suffix(rel, ".exp") ||
            has_suffix(rel, ".h")) return 1;
        if (strcmp(rel, "Library/Embed.so") == 0 || strcmp(rel, "Library/Embed.dll") == 0)
            return 1;
    }
    return 0;
}

/* ---------- Entry insertion ---------- */

/* Is there room in the entry table? */
static int entry_slot(Entry **out) {
    if (entries_grow() != 0) return -1;
    Entry *e = &g_entries[g_entry_count++];
    memset(e, 0, sizeof(*e));
    *out = e;
    return 0;
}

/* Read a file and add it as a FILE entry. Return -1 on failure. */
static int collect_file(const char *full, const char *rel) {
    if (!rel || !rel[0]) return 0;
    if (strlen(rel) >= GCB_PATH_MAX) {
        return pack_path_error("path exceeds bundle limit", rel);
    }
    if (should_skip(rel, 0)) return 0;

    FILE *f = fopen(full, "rb");
    if (!f) return pack_path_error("cannot open source file", full);
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long long file_size = _ftelli64(f);
    if (file_size < 0 || _fseeki64(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
#else
    if (fseeko(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    off_t file_size = ftello(f);
    if (file_size < 0 || fseeko(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
#endif
    if ((uint64_t)file_size > UINT32_MAX) {
        fclose(f);
        gcb_set_error("pack: file exceeds 4GB bundle entry limit");
        return -1;
    }
    size_t expected = (size_t)file_size;
    unsigned char *buf = (unsigned char *)malloc(expected ? expected : 1);
    if (!buf) { fclose(f); return pack_path_error("out of memory reading file", full); }
    size_t rd = expected ? fread(buf, 1, expected, f) : 0;
    int failed = (rd != expected) || ferror(f);
    if (fclose(f) != 0) failed = 1;
    if (failed) {
        free(buf);
        return pack_path_error("could not read source file completely", full);
    }

    Entry *e = NULL;
    if (entry_slot(&e) != 0) { free(buf); return -1; }
    snprintf(e->header.path, sizeof(e->header.path), "%s", rel);
    e->header.type = GCB_ENTRY_FILE;
    e->header.size = (uint32_t)rd;
    e->data = buf;
    return 0;
}

/* Add a directory entry. Skipped: 0, out of memory: -1. */
static int add_dir_entry(const char *rel) {
    if (!rel || !rel[0]) return 0;
    if (strlen(rel) >= GCB_PATH_MAX) {
        return pack_path_error("path exceeds bundle limit", rel);
    }
    Entry *e = NULL;
    if (entry_slot(&e) != 0) return -1;
    snprintf(e->header.path, sizeof(e->header.path), "%s", rel);
    e->header.type = GCB_ENTRY_DIR;
    return 0;
}

/* Compare existing directories after resolving relative components. */
static int same_directory_path(const char *left, const char *right) {
    char a[8192];
    char b[8192];
    if (!left || !right || !left[0] || !right[0]) return 0;
#ifdef _WIN32
    if (!_fullpath(a, left, sizeof(a)) || !_fullpath(b, right, sizeof(b))) return 0;
    for (char *p = a; *p; ++p) if (*p == '/') *p = '\\';
    for (char *p = b; *p; ++p) if (*p == '/') *p = '\\';
    return _stricmp(a, b) == 0;
#else
    if (!realpath(left, a) || !realpath(right, b)) return 0;
    return strcmp(a, b) == 0;
#endif
}

/* ---------- Directory walk ---------- */

/*
 * Walk buffer bounds.
 *   GCB_REL_MAX  : upper bound for the in-bundle relative path. SAME as
 *                  GCB_PATH_MAX — the bundler never stores a path longer than
 *                  this, so going beyond this bound is meaningless (PK-2).
 *   GCB_FULL_MAX : base (absolute path, at most ~4096) + '/' + rel + NUL.
 *                  Overflow is checked IN ADVANCE; snprintf silently
 *                  truncating is prevented (PK-1).
 *   GCB_MAX_DEPTH: cuts off infinite recursion in self-referencing symlink
 *                  (Linux) or junction/reparse point (Windows) loops (PK-3).
 */
#define GCB_REL_MAX   GCB_PATH_MAX
#define GCB_FULL_MAX  (4096 + GCB_PATH_MAX + 8)
#define GCB_MAX_DEPTH 64

/* Current directory recursion depth (for the GCB_MAX_DEPTH guard). */
static int g_dir_depth = 0;

static int collect_dir(const char *base, const char *rel, int skip_project_output,
                       const char *excluded_project_dir) {
    const char *r = (rel && rel[0]) ? rel : "";
    if (skip_project_output &&
        (strcmp(r, "out") == 0 || strncmp(r, "out/", 4) == 0)) return 0;

    /* PK-6: if base already ends with a separator, a second separator is not
       added — a double separator (especially in UNC / root paths) can be
       resolved incorrectly. */
    size_t blen = strlen(base);
    int base_has_sep = (blen > 0 && (base[blen - 1] == '/' || base[blen - 1] == '\\'));

    /* full = base + '/' + rel. Check overflow IN ADVANCE: if snprintf silently
       truncates, the wrong path is stat'ed and the file/dir is SILENTLY skipped. */
    size_t need = blen + (base_has_sep ? 0 : 1) + strlen(r) + 1;
    if (need > GCB_FULL_MAX) {
        return pack_path_error("source path too long", r);
    }

    /* Paths inside rel ALWAYS use '/'; on Windows they are converted to the
       native separator for stat/FindFirstFile. The path written into the bundle
       stays '/'. */
    char full[GCB_FULL_MAX];
    if (base_has_sep || !r[0])
        snprintf(full, sizeof(full), "%s%s", base, r);
    else
        snprintf(full, sizeof(full), "%s/%s", base, r);
#ifdef _WIN32
    for (char *p = full; *p; p++) if (*p == '/') *p = '\\';
    {
        size_t flen = strlen(full);
        /* Trim trailing separators but do NOT break the drive root ("C:\"). */
        while (flen > 1 && full[flen - 1] == '\\' && full[flen - 2] != ':') {
            full[flen - 1] = '\0'; flen--;
        }
    }
    struct _stat st;
    if (_stat(full, &st) != 0) return pack_path_error("cannot inspect path", full);
    if (st.st_mode & _S_IFREG) return collect_file(full, rel);
    if (!(st.st_mode & _S_IFDIR)) return 0;
    if (excluded_project_dir && same_directory_path(full, excluded_project_dir)) return 0;
#else
    struct stat st;
    if (stat(full, &st) != 0) return pack_path_error("cannot inspect path", full);
    if (S_ISREG(st.st_mode)) return collect_file(full, rel);
    if (!S_ISDIR(st.st_mode)) return 0;
    if (excluded_project_dir && same_directory_path(full, excluded_project_dir)) return 0;
#endif

    /* This is a directory */
    if (should_skip(rel, 1)) return 0;
    if (rel && rel[0]) {
        int rc = add_dir_entry(rel);
        if (rc != 0) return -1;
    }

    /* Infinite recursion guard (symlink/junction loop). */
    if (g_dir_depth >= GCB_MAX_DEPTH) {
        return pack_path_error("directory depth limit reached", r);
    }
    g_dir_depth++;

#ifdef _WIN32
    char pattern[GCB_FULL_MAX + 4];
    snprintf(pattern, sizeof(pattern), "%s\\*", full);
    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(pattern, &ffd);
    if (h == INVALID_HANDLE_VALUE) {
        g_dir_depth--;
        return pack_path_error("cannot list directory", full);
    }
    do {
        if (strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0) continue;
        char sub_rel[GCB_REL_MAX];
        int n = snprintf(sub_rel, sizeof(sub_rel), "%s%s%s",
                         r, r[0] ? "/" : "", ffd.cFileName);
        if (n < 0 || (size_t)n >= sizeof(sub_rel)) {
            FindClose(h); g_dir_depth--;
            return pack_path_error("path exceeds bundle limit", ffd.cFileName);
        }
        if (collect_dir(base, sub_rel, skip_project_output, excluded_project_dir) != 0) { FindClose(h); g_dir_depth--; return -1; }
    } while (FindNextFileA(h, &ffd));
    DWORD list_error = GetLastError();
    FindClose(h);
    if (list_error != ERROR_NO_MORE_FILES) {
        g_dir_depth--;
        return pack_path_error("cannot finish listing directory", full);
    }
#else
    DIR *d = opendir(full);
    if (!d) { g_dir_depth--; return pack_path_error("cannot list directory", full); }
    struct dirent *ent;
    for (;;) {
        errno = 0;
        ent = readdir(d);
        if (!ent) break;
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char sub_rel[GCB_REL_MAX];
        int n = snprintf(sub_rel, sizeof(sub_rel), "%s%s%s",
                         r, r[0] ? "/" : "", ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(sub_rel)) {
            closedir(d); g_dir_depth--;
            return pack_path_error("path exceeds bundle limit", ent->d_name);
        }
        if (collect_dir(base, sub_rel, skip_project_output, excluded_project_dir) != 0) { closedir(d); g_dir_depth--; return -1; }
    }
    int list_error = errno;
    closedir(d);
    if (list_error) {
        g_dir_depth--;
        return pack_path_error("cannot finish listing directory", full);
    }
#endif
    g_dir_depth--;
    return 0;
}

/* ---------- Writing ---------- */

static int write_all(FILE *f, const void *data, size_t size) {
    if (!size) return 0;
    return fwrite(data, 1, size, f) == size ? 0 : -1;
}

/* Writes the collected g_entries as a package (header + entry table + blob). */
static int write_bundle(const char *name, const char *out_path) {
    if (g_entry_count > GCB_MAX_ENTRIES) {
        entries_clear();
        gcb_set_error("pack: too many entries for bundle reader");
        return -1;
    }
    FILE *f = fopen(out_path, "wb");
    if (!f) { entries_clear(); gcb_set_error("pack: cannot write output"); return -1; }

    /* 4 GB limit (PK-5): because the format offset/size fields are uint32,
       header + entry table + blob total cannot exceed UINT32_MAX. If it does,
       give a CLEAR error instead of a silent uint32 overflow (data corruption). */
    {
        uint64_t table_sz = (uint64_t)g_entry_count * sizeof(GcbEntryHeader);
        uint64_t blob_sz = 0;
        for (size_t i = 0; i < g_entry_count; i++) {
            if (g_entries[i].header.type == GCB_ENTRY_FILE)
                blob_sz += (uint64_t)g_entries[i].header.size;
        }
        uint64_t total = sizeof(GcbHeader) + table_sz + blob_sz;
        if (total > UINT32_MAX) {
            fclose(f);
            entries_clear();
            gcb_set_error("pack: bundle exceeds 4GB (uint32 offset) limit");
            return -1;
        }
    }

    GcbHeader header;
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, GCB_MAGIC, GCB_MAGIC_BYTES);
    header.version = GCB_VERSION;
    header.flags = 0;
    snprintf(header.name, sizeof(header.name), "%s", name ? name : "project");
    header.entry_count = (uint32_t)g_entry_count;
    header.entry_offset = (uint32_t)sizeof(GcbHeader);
    header.blob_offset = (uint32_t)(sizeof(GcbHeader) + (size_t)g_entry_count * sizeof(GcbEntryHeader));

    if (write_all(f, &header, sizeof(header)) != 0) goto fail;

    uint32_t blob_off = header.blob_offset;
    for (size_t i = 0; i < g_entry_count; i++) {
        GcbEntryHeader eh;
        memset(&eh, 0, sizeof(eh));
        snprintf(eh.path, sizeof(eh.path), "%s", g_entries[i].header.path);
        eh.type = g_entries[i].header.type;
        if (eh.type == GCB_ENTRY_FILE) {
            eh.offset = blob_off;
            eh.size = g_entries[i].data ? g_entries[i].header.size : 0;
        }
        blob_off += eh.size;
        if (write_all(f, &eh, sizeof(eh)) != 0) goto fail;
    }

    for (size_t i = 0; i < g_entry_count; i++) {
        if (g_entries[i].header.type == GCB_ENTRY_FILE && g_entries[i].data) {
            if (write_all(f, g_entries[i].data, g_entries[i].header.size) != 0) goto fail;
        }
    }

    if (fclose(f) != 0) {
        remove(out_path);
        entries_clear();
        gcb_set_error("pack: could not finish writing output");
        return -1;
    }
    entries_clear();
    return 0;

fail:
    fclose(f);
    remove(out_path);
    entries_clear();
    gcb_set_error("pack: write failed");
    return -1;
}

int gcb_pack_dir(const char *dir, const char *name, const char *out_path) {
    if (!dir || !out_path) { gcb_set_error("pack: null path"); return -1; }
    if (!path_is_dir(dir)) { gcb_set_error("pack: directory not found"); return -1; }

    entries_clear();
    gcb_set_error("");
    if (collect_dir(dir, "", 0, NULL) != 0) {
        int too_many_entries = g_entry_count >= GCB_MAX_ENTRIES;
        entries_clear();
        if (too_many_entries) gcb_set_error("pack: too many entries for bundle reader");
        else if (!gcb_last_error()[0]) gcb_set_error("pack: could not traverse directory");
        return -1;
    }
    return write_bundle(name, out_path);
}

int gcb_pack_project_runtime_excluding(const char *project_dir, const char *runtime_dir,
                                       const char *name, const char *out_path,
                                       const char *excluded_project_dir) {
    if (!project_dir || !out_path) { gcb_set_error("pack: null path"); return -1; }
    if (!path_is_dir(project_dir)) { gcb_set_error("pack: project directory not found"); return -1; }
    if (excluded_project_dir && same_directory_path(project_dir, excluded_project_dir)) {
        gcb_set_error("pack: output directory cannot be the project directory");
        return -1;
    }

    entries_clear();
    gcb_set_error("");
    /* Project files (scripts/, assets/, main.gcsf, ...) */
    if (collect_dir(project_dir, "", 1, excluded_project_dir) != 0) {
        int too_many_entries = g_entry_count >= GCB_MAX_ENTRIES;
        entries_clear();
        if (too_many_entries) gcb_set_error("pack: too many entries for bundle reader");
        else if (!gcb_last_error()[0]) gcb_set_error("pack: could not traverse project directory");
        return -1;
    }
    /* Runtime (all DLL/SO under Library/) — embed with the "Library" prefix.
       If there is NO Library/ under runtime_dir the package would be
       incomplete → give a clear error. */
    if (runtime_dir && runtime_dir[0]) {
        char lib_dir[4096];
        snprintf(lib_dir, sizeof(lib_dir), "%s/Library", runtime_dir);
#ifdef _WIN32
        for (char *p = lib_dir; *p; p++) if (*p == '/') *p = '\\';
#endif
        if (!path_is_dir(lib_dir)) {
            entries_clear();
            gcb_set_error("pack: runtime 'Library' directory not found");
            return -1;
        }
        if (collect_dir(runtime_dir, "Library", 0, NULL) != 0) {
            int too_many_entries = g_entry_count >= GCB_MAX_ENTRIES;
            entries_clear();
            if (too_many_entries) gcb_set_error("pack: too many entries for bundle reader");
            else if (!gcb_last_error()[0]) gcb_set_error("pack: could not traverse runtime directory");
            return -1;
        }
    }
    return write_bundle(name, out_path);
}

int gcb_pack_project_runtime(const char *project_dir, const char *runtime_dir,
                             const char *name, const char *out_path) {
    return gcb_pack_project_runtime_excluding(project_dir, runtime_dir, name,
                                              out_path, NULL);
}
