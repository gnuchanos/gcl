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

static int test_pyhost_bind_argv(const char *executable) {
    char root[160], fake_python[224], capture[224];
    snprintf(root, sizeof(root), "src/tests/pyhost_safety_%ld", (long)getpid());
    snprintf(fake_python, sizeof(fake_python), "%s/python3", root);
    snprintf(capture, sizeof(capture), "%s/argv.txt", root);
    if (mkdir(root, 0700) != 0 || symlink(executable, fake_python) != 0)
        return 1;

    const char *old_path = getenv("PATH");
    char path[PATH_MAX * 2];
    int path_length = snprintf(path, sizeof(path), "%s:%s", root, old_path ? old_path : "");
    if (path_length < 0 || (size_t)path_length >= sizeof(path) ||
        setenv("PATH", path, 1) != 0 || setenv("GCL_PYHOST_CAPTURE", capture, 1) != 0) {
        unlink(fake_python);
        rmdir(root);
        return 1;
    }

    int failed = pyhost("8080") != 0 ||
        !file_contains(capture, "-m\nhttp.server\n8080\n--bind\n127.0.0.1\n");
    if (failed) fprintf(stderr, "pyhost must pass an explicit loopback bind address\n");
    unlink(fake_python);
    unlink(capture);
    rmdir(root);
    return failed;
}
#endif

int main(int argc, char **argv) {
#ifndef _WIN32
    const char *capture = getenv("GCL_PYHOST_CAPTURE");
    if (argc == 6 && strcmp(argv[1], "-m") == 0 &&
        strcmp(argv[2], "http.server") == 0 && capture) {
        FILE *file = fopen(capture, "w");
        if (!file) return 2;
        int ok = fprintf(file, "%s\n%s\n%s\n%s\n%s\n",
                         argv[1], argv[2], argv[3], argv[4], argv[5]) >= 0;
        return fclose(file) == 0 && ok ? 0 : 3;
    }
#else
    (void)argc;
    (void)argv;
#endif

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
    char executable[PATH_MAX];
    if (!realpath(argv[0], executable) ||
        test_cleanup_symlink() != 0 ||
        test_pyhost_bind_argv(executable) != 0)
        failed = 1;
#endif
    return failed;
}
