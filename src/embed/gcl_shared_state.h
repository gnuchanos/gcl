/*
 * gcl_shared_state.h — GCL cross-process shared state store (real-time).
 *
 * simple_doc.md: "Real-time variable sharing (usable inside a loop)"
 *
 * Memory-mapped shared-memory bridge: real-time data exchange between GCL
 * GCL processes can map the same GCL_SHARED_FILE.
 *
 * The previous file-based version read the full file on every get/set, wrote it
 * back, and renamed it, causing disk I/O lag and race conditions where two
 * processes could overwrite each other with stale snapshots (teleport effect).
 * This version does only one memory access plus a very short spinlock.
 *
 * Dependency: stdio, stdlib, string, stdint. Windows / POSIX.
 */

#ifndef GCL_SHARED_STATE_H
#define GCL_SHARED_STATE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <errno.h>
#include <sched.h>
#endif

#define GCL_SHM_MAX_KEYS 64
#define GCL_SHM_KEY_LEN 64
#define GCL_SHM_VAL_LEN 128
#define GCL_SHM_MAGIC 0x47434C53u  /* "GCLS" */

typedef struct {
    char key[GCL_SHM_KEY_LEN];
    char val[GCL_SHM_VAL_LEN];
    int in_use;
} GclShmEntry;

typedef struct {
    volatile int lock;           /* 0=serbest, 1=kilitli (spinlock) */
    unsigned int magic;
    unsigned int seq;
    GclShmEntry entries[GCL_SHM_MAX_KEYS];
} GclShmState;

static char g_gcl_shared_path[4096] = "";
static int g_gcl_shared_ready = 0;
static GclShmState *g_gcl_shm = NULL;

#ifdef _WIN32
static HANDLE g_gcl_shm_file = NULL;
static HANDLE g_gcl_shm_map = NULL;
#else
static int g_gcl_shm_fd = -1;
#endif

static void gcl_shared_resolve_path(void) {
    if (g_gcl_shared_path[0]) return;
    const char *env = getenv("GCL_SHARED_FILE");
    if (env && env[0]) {
        snprintf(g_gcl_shared_path, sizeof(g_gcl_shared_path), "%s", env);
    } else {
#ifdef _WIN32
        const char *tmp = getenv("TEMP");
        if (!tmp) tmp = getenv("TMP");
        if (!tmp) tmp = ".";
        snprintf(g_gcl_shared_path, sizeof(g_gcl_shared_path), "%s\\gcl_shared.state", tmp);
#else
        snprintf(g_gcl_shared_path, sizeof(g_gcl_shared_path), "/tmp/gcl_shared.state");
#endif
    }
}

/* File locks are released by the OS if a process exits. The on-disk lock
   field is retained for compatibility with the existing state layout. */
static volatile int gcl_shared_local_lock;

static void gcl_shared_local_acquire(void) {
#ifdef _WIN32
    while (InterlockedExchange((volatile LONG *)&gcl_shared_local_lock, 1)) Sleep(1);
#else
    while (__sync_lock_test_and_set(&gcl_shared_local_lock, 1)) sched_yield();
#endif
}

static void gcl_shared_local_release(void) {
#ifdef _WIN32
    InterlockedExchange((volatile LONG *)&gcl_shared_local_lock, 0);
#else
    __sync_lock_release(&gcl_shared_local_lock);
#endif
}

static int gcl_shared_file_lock(void) {
#ifdef _WIN32
    OVERLAPPED ov = {0};
    return LockFileEx(g_gcl_shm_file, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov) != 0;
#else
    int rc;
    do { rc = flock(g_gcl_shm_fd, LOCK_EX); } while (rc < 0 && errno == EINTR);
    return rc == 0;
#endif
}

static void gcl_shared_file_unlock(void) {
#ifdef _WIN32
    OVERLAPPED ov = {0};
    (void)UnlockFileEx(g_gcl_shm_file, 0, 1, 0, &ov);
#else
    (void)flock(g_gcl_shm_fd, LOCK_UN);
#endif
}

static void gcl_shared_init(void) {
    gcl_shared_local_acquire();
    if (g_gcl_shared_ready) { gcl_shared_local_release(); return; }
    gcl_shared_resolve_path();
    int locked = 0;
#ifdef _WIN32
    g_gcl_shm_file = CreateFileA(g_gcl_shared_path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_gcl_shm_file == INVALID_HANDLE_VALUE) { g_gcl_shm_file = NULL; goto done; }
    if (!(locked = gcl_shared_file_lock())) goto done;
    DWORD need = (DWORD)sizeof(GclShmState);
    LARGE_INTEGER size;
    if (!GetFileSizeEx(g_gcl_shm_file, &size)) goto done;
    if (size.QuadPart < need) {
        LARGE_INTEGER end; end.QuadPart = need;
        if (!SetFilePointerEx(g_gcl_shm_file, end, NULL, FILE_BEGIN) ||
            !SetEndOfFile(g_gcl_shm_file)) goto done;
    }
    g_gcl_shm_map = CreateFileMappingA(g_gcl_shm_file, NULL, PAGE_READWRITE, 0, need, NULL);
    if (!g_gcl_shm_map) goto done;
    g_gcl_shm = (GclShmState *)MapViewOfFile(g_gcl_shm_map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
#else
    int flags = O_RDWR | O_CREAT;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    g_gcl_shm_fd = open(g_gcl_shared_path, flags, 0600);
    if (g_gcl_shm_fd < 0) goto done;
    struct stat st;
    if (fstat(g_gcl_shm_fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || st.st_nlink != 1 || fchmod(g_gcl_shm_fd, 0600) != 0)
        goto done;
    if (!(locked = gcl_shared_file_lock())) goto done;
    if (ftruncate(g_gcl_shm_fd, (off_t)sizeof(GclShmState)) != 0) goto done;
    void *p = mmap(NULL, sizeof(GclShmState), PROT_READ | PROT_WRITE, MAP_SHARED, g_gcl_shm_fd, 0);
    if (p == MAP_FAILED) goto done;
    g_gcl_shm = (GclShmState *)p;
#endif
    if (g_gcl_shm && g_gcl_shm->magic != GCL_SHM_MAGIC) {
        memset(g_gcl_shm, 0, sizeof(*g_gcl_shm));
        g_gcl_shm->seq = 1;
        g_gcl_shm->magic = GCL_SHM_MAGIC;
    }
done:
    if (locked) gcl_shared_file_unlock();
    if (!g_gcl_shm) {
#ifdef _WIN32
        if (g_gcl_shm_map) CloseHandle(g_gcl_shm_map);
        if (g_gcl_shm_file) CloseHandle(g_gcl_shm_file);
        g_gcl_shm_map = g_gcl_shm_file = NULL;
#else
        if (g_gcl_shm_fd >= 0) close(g_gcl_shm_fd);
        g_gcl_shm_fd = -1;
#endif
    }
    g_gcl_shared_ready = 1;
    gcl_shared_local_release();
}

static int gcl_shared_lock(void) {
    gcl_shared_local_acquire();
    if (gcl_shared_file_lock()) return 1;
    gcl_shared_local_release();
    return 0;
}

static void gcl_shared_unlock(void) {
    gcl_shared_file_unlock();
    gcl_shared_local_release();
}

static int gcl_shared_set(const char *key, const char *val) {
    gcl_shared_init();
    if (!g_gcl_shm || !key || strlen(key) >= GCL_SHM_KEY_LEN) return 0;
    if (!gcl_shared_lock()) return 0;
    int slot = -1, free_slot = -1;
    for (int i = 0; i < GCL_SHM_MAX_KEYS; i++) {
        GclShmEntry *e = &g_gcl_shm->entries[i];
        if (e->in_use) {
            if (strncmp(e->key, key, GCL_SHM_KEY_LEN) == 0) { slot = i; break; }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (slot < 0) slot = free_slot;
    if (slot < 0) { gcl_shared_unlock(); return 0; }
    GclShmEntry *e = &g_gcl_shm->entries[slot];
    if (!e->in_use) {
        memcpy(e->key, key, strlen(key) + 1);
    }
    e->val[0] = '\0';
    strncpy(e->val, val ? val : "", GCL_SHM_VAL_LEN - 1);
    e->val[GCL_SHM_VAL_LEN - 1] = '\0';
    e->in_use = 1;
    g_gcl_shm->seq++;
    gcl_shared_unlock();
    return 1;
}

static int gcl_shared_get(const char *key, char *out, size_t out_size) {
    gcl_shared_init();
    if (!g_gcl_shm || !key || strlen(key) >= GCL_SHM_KEY_LEN ||
        !out || out_size == 0) return 0;
    if (!gcl_shared_lock()) return 0;
    int found = 0;
    for (int i = 0; i < GCL_SHM_MAX_KEYS; i++) {
        GclShmEntry *e = &g_gcl_shm->entries[i];
        if (e->in_use && strncmp(e->key, key, GCL_SHM_KEY_LEN) == 0) {
            size_t n = 0;
            while (n < GCL_SHM_VAL_LEN && e->val[n]) n++;
            if (n >= out_size) n = out_size - 1;
            memcpy(out, e->val, n);
            out[n] = '\0';
            found = 1;
            break;
        }
    }
    gcl_shared_unlock();
    return found;
}

static void gcl_shared_cleanup(void) {
    if (!g_gcl_shared_ready) return;
#ifdef _WIN32
    if (g_gcl_shm) { UnmapViewOfFile(g_gcl_shm); g_gcl_shm = NULL; }
    if (g_gcl_shm_map) { CloseHandle(g_gcl_shm_map); g_gcl_shm_map = NULL; }
    if (g_gcl_shm_file) { CloseHandle(g_gcl_shm_file); g_gcl_shm_file = NULL; }
#else
    if (g_gcl_shm) { munmap(g_gcl_shm, sizeof(GclShmState)); g_gcl_shm = NULL; }
    if (g_gcl_shm_fd >= 0) { close(g_gcl_shm_fd); g_gcl_shm_fd = -1; }
#endif
    g_gcl_shared_ready = 0;
    g_gcl_shared_path[0] = '\0';
}

#endif /* GCL_SHARED_STATE_H */
