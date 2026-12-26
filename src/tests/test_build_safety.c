#define main gcl_cli_main_for_test
#include "../gcl_main.c"
#undef main

#include <limits.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>

static int file_contains(const char *path, const char *expected) {
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    char content[256] = { 0 };
    size_t length = fread(content, 1, sizeof(content) - 1, file);
    int ok = !ferror(file) && fclose(file) == 0 &&
        length == strlen(expected) && strcmp(content, expected) == 0;
    return ok;
}

static int test_cleanup_symlink(void) {
    char root[160], out[192], target[192], payload[224], link_path[224];
    char root_link[224];
    snprintf(root, sizeof(root), "src/tests/build_safety_%ld", (long)getpid());
    snprintf(out, sizeof(out), "%s/out", root);
    snprintf(target, sizeof(target), "%s/target", root);
    snprintf(payload, sizeof(payload), "%s/payload", target);
    snprintf(link_path, sizeof(link_path), "%s/escape", out);
    snprintf(root_link, sizeof(root_link), "%s_link", root);

    if (mkdir(root, 0700) != 0 || mkdir(out, 0700) != 0 ||
        mkdir(target, 0700) != 0) return 1;
    FILE *file = fopen(payload, "w");
    if (!file) return 1;
    int write_ok = fputs("preserve", file) >= 0 && fclose(file) == 0;
    if (!write_ok || symlink(target, link_path) != 0) return 1;

    int failed = 0;
    if (gcl_clear_dir_contents(out) != 0 || access(link_path, F_OK) == 0 ||
        !file_contains(payload, "preserve")) {
        fprintf(stderr, "cleanup must remove a symlink without touching its target\n");
        failed = 1;
    }

    if (symlink(target, root_link) != 0) {
        failed = 1;
    } else if (gcl_clear_dir_contents(root_link) == 0 ||
               !file_contains(payload, "preserve")) {
        fprintf(stderr, "cleanup must reject a symlink output directory\n");
        failed = 1;
    }

    unlink(link_path);
    unlink(root_link);
    unlink(payload);
    rmdir(out);
    rmdir(target);
    rmdir(root);
    return failed;
}

#endif

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    int failed = 0;
    if (!project_name_is_single_basename("safe-name")) failed = 1;
    if (project_name_is_single_basename("../outside") ||
        project_name_is_single_basename("nested\\outside") ||
        project_name_is_single_basename(".") ||
        project_name_is_single_basename("..")) {
        fprintf(stderr, "project names containing path components must be rejected\n");
        failed = 1;
    }
#ifndef _WIN32
    failed |= test_cleanup_symlink();
#endif
    return failed;
}
