/*
 * gcbundle_reader.c — .gcBundle reading (AppImage model).
 *
 * The .gcBundle file is read into memory; files are accessed via pointers
 * through the entry table. NOTHING IS WRITTEN TO DISK.
 */

#include "gcbundle.h"
#include "gcbundle_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>    /* for distinguishing mkdir errors (EEXIST) */

#ifdef _WIN32
#include <direct.h>  /* _mkdir */
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h> /* mkdir */
#include <sys/types.h>
#include <unistd.h>
#endif

struct GcbBundle {
    unsigned char *data;
    size_t         size;
    GcbHeader      header;
    GcbEntryHeader *entries;
    size_t         entry_count;
    char           name[GCB_NAME_MAX];
    int            valid;
};

static char g_last_error[1024] = "";

void gcb_set_error(const char *msg) {
    if (!msg) return;
    snprintf(g_last_error, sizeof(g_last_error), "%s", msg);
}

const char *gcb_last_error(void) { return g_last_error; }

const void *gcb_raw_data(const GcbBundle *b) { return b ? b->data : NULL; }
size_t gcb_raw_size(const GcbBundle *b) { return b ? b->size : 0; }

/* Get the file size as 64-bit and rewind the position.
   CRITICAL (Windows): because long is 32-bit, ftell() OVERFLOWS on files >2GB;
   _fseeki64/_ftelli64 are used. On Linux, ftello/fseeko (off_t 64-bit).
   This way large bundles are read correctly on Windows too. Success: >=0, error: -1. */
static long long gcb_file_size(FILE *f) {
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) return -1;
    long long sz = (long long)_ftelli64(f);
    if (_fseeki64(f, 0, SEEK_SET) != 0) return -1;
    return sz;
#else
    if (fseeko(f, 0, SEEK_END) != 0) return -1;
    long long sz = (long long)ftello(f);
    if (fseeko(f, 0, SEEK_SET) != 0) return -1;
    return sz;
#endif
}

#ifdef _WIN32
/* out_dir + in-bundle rel path → full path for writing (native separator). */
static void build_out_path(char *out, size_t outsz, const char *out_dir, const char *rel) {
    snprintf(out, outsz, "%s\\%s", out_dir, rel ? rel : "");
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
}
#endif

/* Bundle paths are archive-relative, portable '/'-separated paths. Reject
   paths that could escape the extraction root on either Windows or POSIX. */
static int valid_entry_path(const GcbEntryHeader *entry) {
    const char *path = entry->path;
    if (!path[0]) return entry->type == GCB_ENTRY_DIR;

    const char *component = path;
    for (const char *p = path;; p++) {
        if (*p == '\\' || *p == ':') return 0;
        if (*p != '/' && *p != '\0') continue;

        size_t len = (size_t)(p - component);
        if (len == 0 ||
            (len == 1 && component[0] == '.') ||
            (len == 2 && component[0] == '.' && component[1] == '.') ||
            component[len - 1] == '.' || component[len - 1] == ' ')
            return 0;
        if (*p == '\0') break;
        component = p + 1;
    }
    return 1;
}

static int validate(GcbBundle *b) {
    if (!b->data || b->size < sizeof(GcbHeader)) {
        gcb_set_error("GCB: insufficient data for header");
        return -1;
    }
    GcbHeader *h = (GcbHeader *)b->data;

    if (memcmp(h->magic, GCB_MAGIC, GCB_MAGIC_BYTES) != 0) {
        gcb_set_error("GCB: bad magic");
        return -1;
    }
    if (h->version != GCB_VERSION) {
        gcb_set_error("GCB: unsupported version");
        return -1;
    }

    const char *name_end = (const char *)memchr(h->name, '\0', sizeof(h->name));
    if (!name_end) {
        gcb_set_error("GCB: package name not terminated");
        return -1;
    }
    b->header = *h;
    memcpy(b->name, h->name, (size_t)(name_end - h->name) + 1);

    if (h->entry_count > GCB_MAX_ENTRIES) {
        gcb_set_error("GCB: too many entries");
        return -1;
    }
    /* prevent uint32 overflow: do the arithmetic through size_t (64-bit) */
    size_t table_bytes = (size_t)h->entry_count * sizeof(GcbEntryHeader);

    /* RD-3a: the entry table must start AFTER the header and stay within the file. */
    if ((size_t)h->entry_offset < sizeof(GcbHeader) ||
        (size_t)h->entry_offset > b->size ||
        table_bytes > b->size - (size_t)h->entry_offset) {
        gcb_set_error("GCB: entry table out of bounds");
        return -1;
    }
    /* RD-3b: the blob must come AFTER the entry table and stay within the file. */
    if ((size_t)h->blob_offset < (size_t)h->entry_offset + table_bytes ||
        (size_t)h->blob_offset > b->size) {
        gcb_set_error("GCB: blob offset out of bounds");
        return -1;
    }

    b->entry_count = h->entry_count;
    b->entries = (GcbEntryHeader *)(b->data + h->entry_offset);
    b->valid = 1;

    /* RD-2: every entry.path[GCB_PATH_MAX] field MUST be NUL-terminated.
       Otherwise strcmp in find_entry/gcb_entry_path reads out of bounds
       (crash on a corrupt/truncated bundle). Non-terminated path = corrupt
       package → reject. */
    for (size_t i = 0; i < b->entry_count; i++) {
        if (memchr(b->entries[i].path, '\0', GCB_PATH_MAX) == NULL) {
            b->valid = 0;
            gcb_set_error("GCB: entry path not terminated");
            return -1;
        }
        if (b->entries[i].type != GCB_ENTRY_FILE &&
            b->entries[i].type != GCB_ENTRY_DIR) {
            b->valid = 0;
            gcb_set_error("GCB: bad entry type");
            return -1;
        }
        if (!valid_entry_path(&b->entries[i])) {
            b->valid = 0;
            gcb_set_error("GCB: unsafe entry path");
            return -1;
        }
        if (b->entries[i].type == GCB_ENTRY_FILE &&
            ((size_t)b->entries[i].offset < (size_t)h->blob_offset ||
             (size_t)b->entries[i].offset > b->size ||
             (size_t)b->entries[i].size > b->size - (size_t)b->entries[i].offset)) {
            b->valid = 0;
            gcb_set_error("GCB: entry data out of bounds");
            return -1;
        }
    }
    return 0;
}

GcbBundle *gcb_open(const char *path) {
    if (!path) { gcb_set_error("GCB: path is NULL"); return NULL; }
    FILE *f = fopen(path, "rb");
    if (!f) { gcb_set_error("GCB: cannot open"); return NULL; }

    long long sz = gcb_file_size(f);
    if (sz < 0) { fclose(f); gcb_set_error("GCB: seek/tell failed"); return NULL; }
    /* prevent 32-bit size_t overflow (size + 1 terminator byte) */
    if ((unsigned long long)sz >= (unsigned long long)SIZE_MAX) {
        fclose(f); gcb_set_error("GCB: file too large");
        return NULL;
    }

    GcbBundle *b = (GcbBundle *)calloc(1, sizeof(GcbBundle));
    if (!b) { fclose(f); gcb_set_error("GCB: out of memory"); return NULL; }

    b->data = (unsigned char *)malloc((size_t)sz + 1);
    if (!b->data) { free(b); fclose(f); gcb_set_error("GCB: out of memory"); return NULL; }
    size_t rd = fread(b->data, 1, (size_t)sz, f);
    fclose(f);

    /* RD-1: A short read (corrupt/truncated file, network drive) must NOT be
       silently accepted — otherwise the entry table/blob is read over
       incomplete data. */
    if (rd != (size_t)sz) {
        free(b->data);
        free(b);
        gcb_set_error("GCB: short read (truncated file)");
        return NULL;
    }
    b->size = rd;

    if (validate(b) != 0) {
        free(b->data);
        free(b);
        return NULL;
    }
    return b;
}

GcbBundle *gcb_open_memory(const void *data, size_t size) {
    if (!data || size == 0) { gcb_set_error("GCB: null memory"); return NULL; }
    GcbBundle *b = (GcbBundle *)calloc(1, sizeof(GcbBundle));
    if (!b) { gcb_set_error("GCB: out of memory"); return NULL; }

    b->data = (unsigned char *)malloc(size);
    if (!b->data) { free(b); gcb_set_error("GCB: out of memory"); return NULL; }
    memcpy(b->data, data, size);
    b->size = size;

    if (validate(b) != 0) {
        free(b->data);
        free(b);
        return NULL;
    }
    return b;
}

void gcb_close(GcbBundle *b) {
    if (!b) return;
    if (b->data) free(b->data);
    free(b);
}

const char *gcb_name(const GcbBundle *b) { return b && b->valid ? b->name : NULL; }
uint32_t gcb_entry_count(const GcbBundle *b) { return b && b->valid ? (uint32_t)b->entry_count : 0; }

const char *gcb_entry_path(const GcbBundle *b, uint32_t i) {
    if (!b || !b->valid || i >= b->entry_count) return NULL;
    return b->entries[i].path;
}

uint32_t gcb_entry_type(const GcbBundle *b, uint32_t i) {
    if (!b || !b->valid || i >= b->entry_count) return 0;
    return b->entries[i].type;
}

uint32_t gcb_entry_size(const GcbBundle *b, uint32_t i) {
    if (!b || !b->valid || i >= b->entry_count) return 0;
    return b->entries[i].size;
}

static const GcbEntryHeader *find_entry(const GcbBundle *b, const char *path) {
    if (!b || !b->valid || !path) return NULL;
    for (size_t i = 0; i < b->entry_count; i++) {
        if (strcmp(b->entries[i].path, path) == 0 && b->entries[i].type == GCB_ENTRY_FILE) {
            return &b->entries[i];
        }
    }
    return NULL;
}

const void *gcb_read_path(const GcbBundle *b, const char *path, uint32_t *size) {
    if (size) *size = 0;
    const GcbEntryHeader *e = find_entry(b, path);
    if (!e) { gcb_set_error("GCB: path not found"); return NULL; }
    /* prevent uint32 overflow: do the arithmetic through size_t (64-bit) */
    if ((size_t)e->offset > b->size ||
        (size_t)e->size > b->size - (size_t)e->offset) {
        gcb_set_error("GCB: entry out of bounds");
        return NULL;
    }
    if (size) *size = e->size;
    return b->data + e->offset;
}

/* Create a single directory. EEXIST (already exists) is considered NORMAL;
   other errors (no permission, invalid path, ...) return -1. RD-4: a failure
   is not silently swallowed — so gcb_extract_all can report a clear error. */
static int mkdir_one(const char *dir) {
#ifdef _WIN32
    if (_mkdir(dir) != 0 && errno != EEXIST) return -1;
#else
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
#endif
    return 0;
}

/* Create a directory along with its subdirectories (mkdir -p).
   On Windows, absolute paths with a drive letter such as "C:\path\to\dir" and
   UNC paths (\\server\share\...) are handled correctly — invalid fragments
   like "C:" are never attempted. Success: 0, real error: -1. */
static int mkdir_p(const char *path) {
    int rc = 0;
    char tmp[4096];
    snprintf(tmp, sizeof(tmp), "%s", path);
#ifdef _WIN32
    for (char *p = tmp; *p; p++) if (*p == '/') *p = '\\';
#endif
    size_t len = strlen(tmp);
    if (len == 0) return 0;
    /* Trim the trailing separator */
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) tmp[--len] = '\0';

    /* Find the root directory position — iteration starts here */
    size_t start = 1;
#ifdef _WIN32
    /* "C:\..." → skip drive letter + separator */
    if (len > 2 && tmp[1] == ':' && (tmp[2] == '\\' || tmp[2] == '/')) {
        start = 3;
    }
    /* UNC: "\\server\share\..." → skip the server+share name.
       No directory is CREATED on \\server (the UNC root must already exist);
       the first mkdir starts from the first subdirectory under \\server\share. */
    else if (len > 2 && tmp[0] == '\\' && tmp[1] == '\\') {
        char *sp = tmp + 2;
        while (*sp && *sp != '\\' && *sp != '/') sp++;  /* skip server name */
        if (*sp) {
            sp++;
            while (*sp && *sp != '\\' && *sp != '/') sp++;  /* skip share name */
        }
        if (*sp) sp++;  /* also skip the final separator */
        start = (size_t)(sp - tmp);
        if (start >= len) start = 1;  /* safety: if there is no separator at all */
    }
#else
    /* POSIX absolute path: "/..." → skip the leading separator */
    if (tmp[0] == '/') start = 1;
#endif

    for (char *p = tmp + start; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char c = *p;
            *p = '\0';
            if (mkdir_one(tmp) != 0) rc = -1;
            *p = c;
        }
    }
    if (mkdir_one(tmp) != 0) rc = -1;
    return rc;
}

#ifndef _WIN32
static int open_child_dir(int parent_fd, const char *name) {
    int flags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = openat(parent_fd, name, flags);
    if (fd >= 0 || errno != ENOENT) return fd;
    if (mkdirat(parent_fd, name, 0755) != 0 && errno != EEXIST) return -1;
    return openat(parent_fd, name, flags);
}

static int open_dir_chain(int root_fd, const char *path) {
    int fd = dup(root_fd);
    if (fd < 0 || !path || !path[0]) return fd;

    char copy[GCB_PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", path);
    char *save = NULL;
    for (char *part = strtok_r(copy, "/", &save); part;
         part = strtok_r(NULL, "/", &save)) {
        int next = open_child_dir(fd, part);
        close(fd);
        if (next < 0) return -1;
        fd = next;
    }
    return fd;
}

static int extract_directory(int root_fd, const char *path) {
    int fd = open_dir_chain(root_fd, path);
    if (fd < 0) return -1;
    close(fd);
    return 0;
}

static int extract_file(int root_fd, const char *path,
                        const unsigned char *data, size_t size) {
    char copy[GCB_PATH_MAX];
    char leaf[GCB_PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", path);
    char *slash = strrchr(copy, '/');
    if (slash) {
        *slash = '\0';
        snprintf(leaf, sizeof(leaf), "%s", slash + 1);
    } else {
        snprintf(leaf, sizeof(leaf), "%s", copy);
        copy[0] = '\0';
    }

    int parent_fd = open_dir_chain(root_fd, copy);
    if (parent_fd < 0) return -1;

    struct stat existing;
    mode_t existing_mode = 0;
    int preserve_mode = 0;
    if (fstatat(parent_fd, leaf, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(existing.st_mode)) {
            close(parent_fd);
            return -1;
        }
        existing_mode = existing.st_mode & 0777;
        preserve_mode = 1;
    } else if (errno != ENOENT) {
        close(parent_fd);
        return -1;
    }

    int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    char temporary[GCB_PATH_MAX];
    int fd = -1;
    for (unsigned int attempt = 0; attempt < 100; attempt++) {
        snprintf(temporary, sizeof(temporary), ".gcb_extract_%ld_%u",
                 (long)getpid(), attempt);
        fd = openat(parent_fd, temporary, flags, 0666);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) {
        close(parent_fd);
        return -1;
    }

    int failed = preserve_mode && fchmod(fd, existing_mode) != 0;
    size_t written = 0;
    while (!failed && written < size) {
        ssize_t n = write(fd, data + written, size - written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { failed = 1; break; }
        written += (size_t)n;
    }
    if (close(fd) != 0) failed = 1;
    if (!failed && renameat(parent_fd, temporary, parent_fd, leaf) != 0)
        failed = 1;
    if (failed) unlinkat(parent_fd, temporary, 0);
    close(parent_fd);
    return failed ? -1 : 0;
}
#else
static int append_windows_component(char *path, size_t cap, const char *part) {
    size_t len = strlen(path);
    if (len >= cap) return -1;
    int separator = len > 0 && path[len - 1] != '\\' && path[len - 1] != '/';
    int n = snprintf(path + len, cap - len, "%s%s",
                     separator ? "\\" : "", part);
    return n < 0 || (size_t)n >= cap - len ? -1 : 0;
}

static int ensure_windows_directory(const char *path) {
    DWORD attrs = GetFileAttributesA(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            return -1;
        if (!CreateDirectoryA(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
            return -1;
        attrs = GetFileAttributesA(path);
    }
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        return -1;
    return 0;
}

static int ensure_windows_dirs(const char *root, const char *relative) {
    char full[8192];
    int root_len = snprintf(full, sizeof(full), "%s", root);
    if (root_len < 0 || (size_t)root_len >= sizeof(full)) return -1;
    if (!relative || !relative[0]) return 0;

    char copy[GCB_PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", relative);
    char *save = NULL;
    for (char *part = strtok_s(copy, "/", &save); part;
         part = strtok_s(NULL, "/", &save)) {
        if (append_windows_component(full, sizeof(full), part) != 0 ||
            ensure_windows_directory(full) != 0)
            return -1;
    }
    return 0;
}

static int extract_directory(const char *root, const char *path) {
    return ensure_windows_dirs(root, path);
}

static int extract_file(const char *root, const char *path,
                        const unsigned char *data, size_t size) {
    char parent[GCB_PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash) *slash = '\0';
    if (ensure_windows_dirs(root, slash ? parent : "") != 0) return -1;

    size_t need = strlen(root) + strlen(path) + 2;
    if (need > 8192) return -1;
    char full[8192];
    build_out_path(full, sizeof(full), root, path);

    HANDLE file = CreateFileA(full, GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE &&
        (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) {
        file = CreateFileA(full, GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) return -1;

    BY_HANDLE_FILE_INFORMATION info;
    int failed = !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks > 1;
    if (!failed) {
        LARGE_INTEGER start;
        start.QuadPart = 0;
        failed = !SetFilePointerEx(file, start, NULL, FILE_BEGIN) || !SetEndOfFile(file);
    }
    size_t written = 0;
    while (!failed && written < size) {
        DWORD chunk = (DWORD)((size - written) > UINT32_MAX
            ? UINT32_MAX : (size - written));
        DWORD count = 0;
        if (!WriteFile(file, data + written, chunk, &count, NULL) || count == 0) {
            failed = 1;
            break;
        }
        written += count;
    }
    if (!CloseHandle(file)) failed = 1;
    return failed ? -1 : 0;
}
#endif

/* Writes ALL files in the bundle under out_dir (recursive). */
int gcb_extract_all(const GcbBundle *b, const char *out_dir) {
    if (!b || !b->valid || !out_dir) { gcb_set_error("GCB: extract null param"); return -1; }
    if (mkdir_p(out_dir) != 0) {
        gcb_set_error("GCB: cannot create extract directory");
        return -1;
    }

#ifndef _WIN32
    int root_flags = O_RDONLY | O_DIRECTORY;
#ifdef O_NOFOLLOW
    root_flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    root_flags |= O_CLOEXEC;
#endif
    int root_fd = open(out_dir, root_flags);
    if (root_fd < 0) {
        gcb_set_error("GCB: cannot open extract directory");
        return -1;
    }
#else
    if (ensure_windows_directory(out_dir) != 0) {
        gcb_set_error("GCB: unsafe extract directory");
        return -1;
    }
#endif

    /* 1) Create directory entries — so empty directories (like assets/) are kept.
       Otherwise only directories containing files would be written to disk. */
    for (uint32_t i = 0; i < b->entry_count; i++) {
        if (b->entries[i].type != GCB_ENTRY_DIR) continue;
        if (!b->entries[i].path[0]) continue;   /* skip the root directory entry */
        if (extract_directory(
#ifdef _WIN32
                out_dir,
#else
                root_fd,
#endif
                b->entries[i].path) != 0) {
#ifndef _WIN32
            close(root_fd);
#endif
            gcb_set_error("GCB: cannot create extract subdirectory");
            return -1;
        }
    }

    /* 2) Write files — create the parent directory if it does not exist. */
    for (uint32_t i = 0; i < b->entry_count; i++) {
        if (b->entries[i].type != GCB_ENTRY_FILE) continue;
        if (extract_file(
#ifdef _WIN32
                out_dir,
#else
                root_fd,
#endif
                b->entries[i].path, b->data + b->entries[i].offset,
                b->entries[i].size) != 0) {
#ifndef _WIN32
            close(root_fd);
#endif
            gcb_set_error("GCB: cannot safely write extracted file");
            return -1;
        }
    }
#ifndef _WIN32
    close(root_fd);
#endif
    return 0;
}
