#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "gcl_ide_internal.h"
#include <errno.h>
#ifdef _WIN32
#ifndef NOGDI
#define NOGDI
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define CloseWindow CloseWindow_
#define ShowCursor ShowCursor_
#include <windows.h>
#undef CloseWindow
#undef ShowCursor
#undef DrawText
#undef Rectangle
int gcl_ide_windows_command_line(const char *const argv[], char *output, size_t capacity);
#else
#include <sys/wait.h>
#endif

/* The visual editor runs independently of the program being debugged. */
#ifndef _WIN32
#include <spawn.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char **environ;
#endif
#endif

struct GclIdeUiProcess {
#ifdef _WIN32
    HANDLE handle;
#else
    pid_t pid;
#endif
    char project[2048];
    time_t include_mtime;
    int include_exists;
    double next_check;
};

static void ui_editor_status(Editor *ed, const char *message) {
    snprintf(ed->status_msg, sizeof(ed->status_msg), "%s", message);
    ed->status_msg_time = GetTime();
}

static void ui_editor_error(Editor *ed, const char *message) {
    snprintf(ed->warning_msg, sizeof(ed->warning_msg), "%s", message);
    ed->warning_open = 1;
}

void gcl_ide_ui_editor_open(Editor *ed) {
    if (!ed->current_project[0]) {
        ui_editor_error(ed, "Open a project before starting UI Editor.");
        return;
    }
    if (ed->ui_editor_proc) {
        ui_editor_status(ed, "UI Editor is already open.");
        return;
    }

    GclIdeUiProcess *p = calloc(1, sizeof(*p));
    if (!p) {
        ui_editor_error(ed, "Could not allocate UI Editor process.");
        return;
    }
    snprintf(p->project, sizeof(p->project), "%s", ed->current_project);
    char executable[4096] = {0};
#ifdef _WIN32
    DWORD length = GetModuleFileNameA(NULL, executable, sizeof(executable));
    if (!length || length >= sizeof(executable)) goto failed;
    const char *argv[] = { executable, "-ui_editor", p->project, NULL };
    char command[8192];
    if (!gcl_ide_windows_command_line(argv, command, sizeof(command))) goto failed;
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof(si);
    if (!CreateProcessA(executable, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        goto failed;
    CloseHandle(pi.hThread);
    p->handle = pi.hProcess;
#else
#ifdef __linux__
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length > 0 && (size_t)length < sizeof(executable) - 1) executable[length] = 0;
    else executable[0] = 0;
#endif
    if (!executable[0]) {
        const char *self = getenv("GCL_EXE_PATH");
        snprintf(executable, sizeof(executable), "%s", self && *self ? self : "gcl");
    }
    char *argv[] = { executable, "-ui_editor", p->project, NULL };
#ifdef __APPLE__
    char **environment = *_NSGetEnviron();
#else
    char **environment = environ;
#endif
    if (posix_spawnp(&p->pid, executable, NULL, NULL, argv, environment) != 0) goto failed;
#endif
    ed->ui_editor_proc = p;
    ui_editor_status(ed, "UI Editor opened for the current project.");
    return;

failed:
    free(p);
    ui_editor_error(ed, "Could not start UI Editor.");
}

void gcl_ide_ui_editor_poll(Editor *ed) {
    GclIdeUiProcess *p = ed->ui_editor_proc;
    if (!p) return;
    int finished = 0, failed = 0;
#ifdef _WIN32
    DWORD state = WaitForSingleObject(p->handle, 0);
    if (state == WAIT_OBJECT_0) {
        DWORD code = 1;
        GetExitCodeProcess(p->handle, &code);
        finished = 1;
        failed = code != 0;
    } else if (state == WAIT_FAILED) {
        finished = failed = 1;
    }
#else
    int status = 0;
    pid_t result = waitpid(p->pid, &status, WNOHANG);
    if (result == p->pid) {
        finished = 1;
        failed = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    } else if (result < 0 && errno != EINTR) {
        finished = failed = 1;
    }
#endif
    int active_project = strcmp(p->project, ed->current_project) == 0;
    double now = GetTime();
    if (finished || now >= p->next_check) {
        char path[4096];
        struct stat st;
        int n = snprintf(path, sizeof(path), "%s/include", p->project);
        int exists = n > 0 && (size_t)n < sizeof(path) && stat(path, &st) == 0;
        time_t mtime = exists ? st.st_mtime : 0;
        if (active_project && (finished || exists != p->include_exists || mtime != p->include_mtime))
            tree_rescan(ed);
        p->include_exists = exists;
        p->include_mtime = mtime;
        p->next_check = now + 1.0;
    }
    if (finished) {
        gcl_ide_ui_editor_detach(ed);
        if (failed) ui_editor_error(ed, "UI Editor exited with an error.");
        else ui_editor_status(ed, "UI Editor closed. Project files refreshed.");
    }
}

void gcl_ide_ui_editor_detach(Editor *ed) {
    GclIdeUiProcess *p = ed->ui_editor_proc;
    if (!p) return;
#ifdef _WIN32
    CloseHandle(p->handle);
#else
    /* The editor may contain unsaved work. Leave it running if the IDE closes. */
    int status;
    (void)waitpid(p->pid, &status, WNOHANG);
#endif
    free(p);
    ed->ui_editor_proc = NULL;
}
