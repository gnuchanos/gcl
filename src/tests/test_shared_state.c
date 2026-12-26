#include "../embed/gcl_shared_state.h"
#ifndef _WIN32
#include <sys/wait.h>
#endif

#ifdef _WIN32
#define GCL_TEST_STATE_PATH "src\\tests\\gcl_shared_state_test.state"
#define SET_ENV(name, value) _putenv_s(name, value)
#else
#define GCL_TEST_STATE_PATH "src/tests/gcl_shared_state_test.state"
#define GCL_TEST_TARGET_PATH "src/tests/gcl_shared_state_target.state"
#define SET_ENV(name, value) setenv(name, value, 1)
#endif

int main(void) {
    char value[32] = { 0 };
    char boundary_key[GCL_SHM_KEY_LEN];
    char long_key[GCL_SHM_KEY_LEN + 1];
    int failed = 0;

    remove(GCL_TEST_STATE_PATH);
    if (SET_ENV("GCL_SHARED_FILE", GCL_TEST_STATE_PATH) != 0) {
        return 1;
    }

#ifndef _WIN32
    {
        FILE *existing = fopen(GCL_TEST_STATE_PATH, "wb");
        if (!existing) return 1;
        if (fclose(existing) != 0 || chmod(GCL_TEST_STATE_PATH, 0644) != 0) {
            remove(GCL_TEST_STATE_PATH);
            return 1;
        }
    }
#endif

    if (!gcl_shared_set("short-key", "42") ||
        !gcl_shared_get("short-key", value, sizeof(value)) ||
        strcmp(value, "42") != 0) {
        fprintf(stderr, "short keys must round-trip\n");
        failed = 1;
    }

#ifndef _WIN32
    {
        struct stat st;
        if (stat(GCL_TEST_STATE_PATH, &st) != 0 ||
            (st.st_mode & 0777) != 0600) {
            fprintf(stderr, "shared state files must be private to the user\n");
            failed = 1;
        }
    }
#endif

    memset(boundary_key, 'k', sizeof(boundary_key) - 1);
    boundary_key[sizeof(boundary_key) - 1] = '\0';
    memset(long_key, 'k', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    if (!gcl_shared_set(boundary_key, "boundary") ||
        !gcl_shared_get(boundary_key, value, sizeof(value)) ||
        strcmp(value, "boundary") != 0) {
        fprintf(stderr, "maximum-length keys must round-trip\n");
        failed = 1;
    }

    if (gcl_shared_set(long_key, "too long") ||
        gcl_shared_get(long_key, value, sizeof(value)) ||
        !gcl_shared_get(boundary_key, value, sizeof(value)) ||
        strcmp(value, "boundary") != 0) {
        fprintf(stderr, "overlong keys must be rejected\n");
        failed = 1;
    }

#ifndef _WIN32
    /* An abandoned file lock must not block subsequent writers. */
    pid_t child = fork();
    if (child == 0) {
        int fd = open(GCL_TEST_STATE_PATH, O_RDWR);
        if (fd < 0 || flock(fd, LOCK_EX) != 0) _exit(1);
        _exit(0); /* the OS releases the independently opened file lock */
    }
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 0) failed = 1;
    else {
        alarm(5);
        if (!gcl_shared_set("after-crash", "ok")) failed = 1;
        alarm(0);
    }
#endif
    gcl_shared_cleanup();
    remove(GCL_TEST_STATE_PATH);
#ifndef _WIN32
    {
        FILE *target = fopen(GCL_TEST_TARGET_PATH, "wb");
        if (!target) {
            remove(GCL_TEST_TARGET_PATH);
            return 1;
        }
        int write_ok = fputs("preserve", target) >= 0;
        int close_ok = fclose(target) == 0;
        if (!write_ok || !close_ok) {
            remove(GCL_TEST_TARGET_PATH);
            return 1;
        }
        if (symlink(GCL_TEST_TARGET_PATH, GCL_TEST_STATE_PATH) != 0 ||
            SET_ENV("GCL_SHARED_FILE", GCL_TEST_STATE_PATH) != 0 ||
            gcl_shared_set("symlink", "must not overwrite target")) {
            fprintf(stderr, "shared state must not follow symbolic links\n");
            failed = 1;
        }
        gcl_shared_cleanup();
        remove(GCL_TEST_STATE_PATH);
        target = fopen(GCL_TEST_TARGET_PATH, "rb");
        char preserved[16] = { 0 };
        if (!target) {
            fprintf(stderr, "refusing a symlink must leave its target untouched\n");
            failed = 1;
        } else {
            size_t got = fread(preserved, 1, sizeof(preserved) - 1, target);
            close_ok = fclose(target) == 0;
            if (got != 8 || !close_ok || strcmp(preserved, "preserve") != 0) {
                fprintf(stderr, "refusing a symlink must leave its target untouched\n");
                failed = 1;
            }
        }
        remove(GCL_TEST_TARGET_PATH);
    }
#endif
    return failed;
}
