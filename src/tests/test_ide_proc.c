#include "../ide/gcl_ide_internal.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#ifndef NOGDI
#define NOGDI
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define CloseWindow CloseWindow_
#define ShowCursor ShowCursor_
#undef DrawText
#define DrawText DrawText_
#include <windows.h>
#undef CloseWindow
#undef ShowCursor
#undef DrawText
#else
#include <time.h>
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "IDE process test failed at line %d: %s\n", \
                __LINE__, #condition); \
        return 1; \
    } \
} while (0)

double GetTime(void) {
    return 0.0;
}

static void wait_a_millisecond(void) {
#ifdef _WIN32
    Sleep(1);
#else
    struct timespec delay = { 0, 1000000 };
    nanosleep(&delay, NULL);
#endif
}

static int wait_for_process(Editor *editor) {
    int i;
    for (i = 0; i < 5000 && editor->run_proc; ++i) {
        gcl_ide_proc_poll(editor);
        if (editor->run_proc) wait_a_millisecond();
    }
    if (editor->run_proc) {
        gcl_ide_proc_kill(editor);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    static const char payload[] = "space ; $HOME & quote=\"ok\" tail\\";
    Editor editor;
    const char *child_argv[4];
    const char *missing_argv[2];

    if (argc == 3 && strcmp(argv[1], "--echo-argument") == 0) {
        fputs(argv[2], stdout);
        fputc('\n', stdout);
        return 0;
    }
    CHECK(argc > 0 && argv[0] && argv[0][0]);
    memset(&editor, 0, sizeof(editor));

    child_argv[0] = argv[0];
    child_argv[1] = "--echo-argument";
    child_argv[2] = payload;
    child_argv[3] = NULL;
    gcl_ide_proc_start_argv(&editor, child_argv, "argv smoke", NULL);
    CHECK(editor.run_proc != NULL);
    CHECK(wait_for_process(&editor));
    CHECK(strstr(editor.output, payload) != NULL);

#ifdef _WIN32
    missing_argv[0] = "Z:\\gcl-missing-preview.exe";
#else
    missing_argv[0] = "/tmp/gcl-missing-preview-executable";
#endif
    missing_argv[1] = NULL;
    gcl_ide_proc_start_argv(&editor, missing_argv, "missing process", NULL);
#ifdef _WIN32
    CHECK(editor.run_proc == NULL);
    CHECK(strstr(editor.output, "could not start process") != NULL);
#else
    CHECK(editor.run_proc != NULL);
    CHECK(wait_for_process(&editor));
    CHECK(strstr(editor.output, "could not execute child process") != NULL);
#endif
    return 0;
}
