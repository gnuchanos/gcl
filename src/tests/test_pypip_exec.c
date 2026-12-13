#define main gcl_cli_main_for_test
#include "../gcl_main.c"
#undef main

#include <limits.h>

#ifndef _WIN32
static int verify_capture(const char *capture, const char *const *expected, size_t count) {
    FILE *file = fopen(capture, "r");
    if (!file) return 0;
    char line[256];
    size_t index = 0;
    while (fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        if (length && line[length - 1] == '\n') line[length - 1] = '\0';
        if (index >= count || strcmp(line, expected[index]) != 0) {
            fclose(file);
            return 0;
        }
        index++;
    }
    int close_ok = fclose(file) == 0;
    return index == count && close_ok;
}

int main(int argc, char **argv) {
    const char *capture = getenv("GCL_PYPIP_CAPTURE");
    if (argc >= 3 && strcmp(argv[1], "-m") == 0 &&
        strcmp(argv[2], "pip") == 0 && capture) {
        FILE *file = fopen(capture, "w");
        if (!file) return 2;
        for (int i = 1; i < argc; ++i) {
            if (fprintf(file, "%s\n", argv[i]) < 0) {
                fclose(file);
                return 3;
            }
        }
        return fclose(file) == 0 ? 0 : 4;
    }

    char directory[] = "/tmp/gcl-pypip-test.XXXXXX";
    if (!mkdtemp(directory)) return 1;
    char executable[PATH_MAX], fake_python[PATH_MAX], capture_path[PATH_MAX];
    if (!realpath(argv[0], executable) ||
        snprintf(fake_python, sizeof(fake_python), "%s/python3", directory) >= (int)sizeof(fake_python) ||
        snprintf(capture_path, sizeof(capture_path), "%s/args.txt", directory) >= (int)sizeof(capture_path) ||
        symlink(executable, fake_python) != 0) {
        rmdir(directory);
        return 1;
    }

    const char *old_path = getenv("PATH");
    char path[PATH_MAX * 2];
    int path_length = snprintf(path, sizeof(path), "%s:%s", directory, old_path ? old_path : "");
    if (path_length < 0 || (size_t)path_length >= sizeof(path) ||
        setenv("PATH", path, 1) != 0 || setenv("GCL_PYPIP_CAPTURE", capture_path, 1) != 0) {
        unlink(fake_python);
        rmdir(directory);
        return 1;
    }

    char *many_args[20];
    many_args[0] = "install";
    for (size_t i = 1; i < sizeof(many_args) / sizeof(many_args[0]); ++i)
        many_args[i] = "sample-package";
    if (pypip((int)(sizeof(many_args) / sizeof(many_args[0])), many_args) != 0) {
        unlink(fake_python);
        unlink(capture_path);
        rmdir(directory);
        return 1;
    }
    const char *expected_many[22] = {"-m", "pip", "install"};
    for (size_t i = 3; i < sizeof(expected_many) / sizeof(expected_many[0]); ++i)
        expected_many[i] = "sample-package";
    if (!verify_capture(capture_path, expected_many,
                        sizeof(expected_many) / sizeof(expected_many[0]))) {
        unlink(fake_python);
        unlink(capture_path);
        rmdir(directory);
        return 1;
    }

    char *remove_args[] = {"remove", "sample-package"};
    const char *expected_remove[] = {"-m", "pip", "uninstall", "sample-package"};
    int ok = pypip(2, remove_args) == 0 &&
        verify_capture(capture_path, expected_remove,
                       sizeof(expected_remove) / sizeof(expected_remove[0]));
    unlink(fake_python);
    unlink(capture_path);
    rmdir(directory);
    return ok ? 0 : 1;
}
#else
int main(void) {
    return 0;
}
#endif
