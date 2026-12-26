#include "../build/gcbundle.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

static unsigned char *make_bundle(const char *path, uint32_t type, size_t *size_out) {
    size_t size = sizeof(GcbHeader) + sizeof(GcbEntryHeader) + 1;
    unsigned char *data = (unsigned char *)calloc(size, 1);
    if (!data) return NULL;

    GcbHeader *header = (GcbHeader *)data;
    memcpy(header->magic, GCB_MAGIC, GCB_MAGIC_BYTES);
    header->version = GCB_VERSION;
    memcpy(header->name, "test", sizeof("test"));
    header->entry_count = 1;
    header->entry_offset = (uint32_t)sizeof(GcbHeader);
    header->blob_offset = (uint32_t)(sizeof(GcbHeader) + sizeof(GcbEntryHeader));

    GcbEntryHeader *entry = (GcbEntryHeader *)(data + header->entry_offset);
    if (path) {
        size_t path_len = strlen(path);
        if (path_len >= sizeof(entry->path)) {
            free(data);
            return NULL;
        }
        memcpy(entry->path, path, path_len + 1);
    }
    entry->type = type;
    entry->offset = header->blob_offset;
    entry->size = type == GCB_ENTRY_FILE ? 1 : 0;
    data[size - 1] = 'x';
    *size_out = size;
    return data;
}

static int rejects_path(const char *path, uint32_t type) {
    size_t size = 0;
    unsigned char *data = make_bundle(path, type, &size);
    if (!data) return 0;
    GcbBundle *bundle = gcb_open_memory(data, size);
    free(data);
    if (bundle) {
        gcb_close(bundle);
        return 0;
    }
    return 1;
}

static int accepts_path(const char *path, uint32_t type) {
    size_t size = 0;
    unsigned char *data = make_bundle(path, type, &size);
    if (!data) return 0;
    GcbBundle *bundle = gcb_open_memory(data, size);
    free(data);
    if (!bundle) return 0;
    gcb_close(bundle);
    return 1;
}

#ifndef _WIN32
static int test_extract_root_symlink(void) {
    char root[128], link[128], payload[160];
    snprintf(root, sizeof(root), "src/tests/gcb_root_%ld", (long)getpid());
    snprintf(link, sizeof(link), "src/tests/gcb_link_%ld", (long)getpid());
    snprintf(payload, sizeof(payload), "%s/file", root);
    if (mkdir(root, 0700) != 0) return 1;
    if (symlink(root + strlen("src/tests/"), link) != 0) { rmdir(root); return 1; }
    size_t size = 0;
    unsigned char *data = make_bundle("file", GCB_ENTRY_FILE, &size);
    GcbBundle *bundle = data ? gcb_open_memory(data, size) : NULL;
    free(data);
    int failed = !bundle || gcb_extract_all(bundle, link) == 0 || access(payload, F_OK) == 0;
    if (failed) fprintf(stderr, "extraction must reject a symlink root\n");
    gcb_close(bundle);
    unlink(payload);
    unlink(link);
    rmdir(root);
    return failed;
}

static int test_extract_symlink(void) {
    char root[128], outside[128], assets[160], link_path[192], outside_file[192];
    char link_target[128], safe_file[192];
    snprintf(root, sizeof(root), "src/tests/gcbundle_extract_%ld", (long)getpid());
    snprintf(outside, sizeof(outside), "src/tests/gcbundle_target_%ld", (long)getpid());
    snprintf(assets, sizeof(assets), "%s/assets", root);
    snprintf(link_path, sizeof(link_path), "%s/escape", assets);
    snprintf(outside_file, sizeof(outside_file), "%s/payload", outside);
    snprintf(link_target, sizeof(link_target), "../../gcbundle_target_%ld", (long)getpid());
    snprintf(safe_file, sizeof(safe_file), "%s/terrain.obj", assets);

    if (mkdir(root, 0700) != 0 || mkdir(outside, 0700) != 0) {
        rmdir(root);
        rmdir(outside);
        return 1;
    }

    int failed = 0;
    size_t size = 0;
    unsigned char *data = make_bundle("assets/terrain.obj", GCB_ENTRY_FILE, &size);
    GcbBundle *bundle = data ? gcb_open_memory(data, size) : NULL;
    free(data);
    if (!bundle || gcb_extract_all(bundle, root) != 0) {
        fprintf(stderr, "safe bundle paths must still extract\n");
        failed = 1;
    }
    gcb_close(bundle);

    FILE *f = fopen(safe_file, "rb");
    if (!f || fgetc(f) != 'x') {
        fprintf(stderr, "safe extracted content must be preserved\n");
        failed = 1;
    }
    if (f) fclose(f);

    if (mkdir(assets, 0700) != 0 && errno != EEXIST) {
        failed = 1;
    }
    if (symlink(link_target, link_path) != 0) {
        fprintf(stderr, "could not create symlink extraction fixture\n");
        failed = 1;
    } else {
        data = make_bundle("assets/escape/payload", GCB_ENTRY_FILE, &size);
        bundle = data ? gcb_open_memory(data, size) : NULL;
        free(data);
        if (!bundle || gcb_extract_all(bundle, root) == 0) {
            fprintf(stderr, "extraction must reject a symlink directory component\n");
            failed = 1;
        }
        gcb_close(bundle);
        if (access(outside_file, F_OK) == 0) {
            fprintf(stderr, "symlink extraction wrote outside the destination\n");
            failed = 1;
        }
    }

    unlink(link_path);

    FILE *target = fopen(outside_file, "wb");
    if (!target) {
        failed = 1;
    } else {
        int write_ok = fputs("preserve", target) >= 0;
        int close_ok = fclose(target) == 0;
        if (!write_ok || !close_ok) {
            failed = 1;
        } else {
            snprintf(link_path, sizeof(link_path), "%s/final", assets);
            snprintf(link_target, sizeof(link_target), "../../gcbundle_target_%ld/payload",
                     (long)getpid());
            if (symlink(link_target, link_path) != 0) {
                failed = 1;
            } else {
                data = make_bundle("assets/final", GCB_ENTRY_FILE, &size);
                bundle = data ? gcb_open_memory(data, size) : NULL;
                free(data);
                if (!bundle || gcb_extract_all(bundle, root) == 0) {
                    fprintf(stderr, "extraction must not overwrite a symlink target\n");
                    failed = 1;
                }
                gcb_close(bundle);
            }

            target = fopen(outside_file, "rb");
            char preserved[16] = { 0 };
            if (!target) {
                failed = 1;
            } else {
                size_t got = fread(preserved, 1, sizeof(preserved) - 1, target);
                close_ok = fclose(target) == 0;
                if (!close_ok || got != 8 || strcmp(preserved, "preserve") != 0) {
                    fprintf(stderr, "refusing a final symlink must preserve its target\n");
                    failed = 1;
                }
            }
        }
    }

    unlink(link_path);
    unlink(safe_file);
    unlink(outside_file);
    rmdir(assets);
    rmdir(root);
    rmdir(outside);
    return failed;
}
#endif

int main(void) {
    static const char *const unsafe_paths[] = {
        "../outside",
        "assets/../../outside",
        ".. /outside",
        "/absolute/path",
        "C:/outside",
        "assets\\..\\outside",
        "assets//file",
        "./file",
        "assets/.",
        NULL
    };
    int failed = 0;

    size_t size = 0;
    unsigned char *data = make_bundle("assets/terrain.obj", GCB_ENTRY_FILE, &size);
    GcbBundle *bundle = data ? gcb_open_memory(data, size) : NULL;
    free(data);
    if (!bundle || strcmp(gcb_entry_path(bundle, 0), "assets/terrain.obj") != 0) {
        fprintf(stderr, "safe relative file paths must be accepted\n");
        failed = 1;
    }
    gcb_close(bundle);

    for (int i = 0; unsafe_paths[i]; i++) {
        if (!rejects_path(unsafe_paths[i], GCB_ENTRY_FILE)) {
            fprintf(stderr, "unsafe path was accepted: %s\n", unsafe_paths[i]);
            failed = 1;
        }
    }
    if (!rejects_path("", GCB_ENTRY_FILE)) {
        fprintf(stderr, "empty file paths must be rejected\n");
        failed = 1;
    }
    if (!accepts_path("", GCB_ENTRY_DIR)) {
        fprintf(stderr, "the empty root-directory entry must remain valid\n");
        failed = 1;
    }

    data = make_bundle("file", GCB_ENTRY_FILE, &size);
    if (!data) return 1;
    GcbEntryHeader *entry = (GcbEntryHeader *)(data + sizeof(GcbHeader));
    entry->offset = 0;
    bundle = gcb_open_memory(data, size);
    free(data);
    if (bundle) {
        fprintf(stderr, "file data overlapping the header must be rejected\n");
        gcb_close(bundle);
        failed = 1;
    }

    data = make_bundle("file", GCB_ENTRY_FILE, &size);
    if (!data) return 1;
    ((GcbHeader *)data)->entry_offset = UINT32_MAX;
    bundle = gcb_open_memory(data, size);
    free(data);
    if (bundle) {
        fprintf(stderr, "out-of-range entry table offsets must be rejected\n");
        gcb_close(bundle);
        failed = 1;
    }

    data = make_bundle("file", GCB_ENTRY_FILE, &size);
    if (!data) return 1;
    entry = (GcbEntryHeader *)(data + sizeof(GcbHeader));
    memset(entry->path, 'p', sizeof(entry->path));
    bundle = gcb_open_memory(data, size);
    free(data);
    if (bundle) {
        fprintf(stderr, "unterminated entry paths must be rejected\n");
        gcb_close(bundle);
        failed = 1;
    }

    data = make_bundle("file", GCB_ENTRY_FILE, &size);
    if (!data) return 1;
    memset(((GcbHeader *)data)->name, 'N', GCB_NAME_MAX);
    bundle = gcb_open_memory(data, size);
    free(data);
    if (bundle) {
        fprintf(stderr, "unterminated package names must be rejected\n");
        gcb_close(bundle);
        failed = 1;
    }

#ifndef _WIN32
    if (test_extract_symlink() != 0) failed = 1;
    if (test_extract_root_symlink() != 0) failed = 1;
#endif

    return failed;
}
