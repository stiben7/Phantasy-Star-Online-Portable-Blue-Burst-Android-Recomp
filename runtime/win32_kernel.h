// Shared state of the kernel32 emulation: handle table, waitable objects, paths, last error.
#pragma once
#include "imports.h"
#include <pthread.h>
#include <dirent.h>

enum ObjType { OBJ_FREE, OBJ_FILE, OBJ_STD, OBJ_EVENT, OBJ_MUTEX, OBJ_THREAD, OBJ_FIND, OBJ_MAPPING, OBJ_SEMAPHORE };

typedef struct Obj {
    int type, refs;
    char name[128];               // for named events / mutexes / mappings
    // file / std
    int fd;
    // waitables (protected by wait_lock)
    int signaled, manual_reset;   // event; thread (signaled = exited)
    int owner, recursion;         // mutex: owning thread id
    uint32_t exit_code;
    // thread
    pthread_t th;
    int suspended;
    // find
    DIR *dir;
    char pattern[260], dirpath[1024];
    // mapping
    int map_fd;
    uint32_t map_size;
} Obj;

extern pthread_mutex_t wait_lock;
extern pthread_cond_t wait_cv;

uint32_t handle_new(int type, Obj **out);
Obj *handle_get(uint32_t h);
void handle_close(uint32_t h);

#define INVALID_HANDLE 0xFFFFFFFFu
void set_last_error(Cpu *c, uint32_t e);
uint32_t current_thread_id(Cpu *c);

// paths: guest "C:\PSOBB\..." <-> host game directory
extern char host_root[1024];
int guest_to_host(const char *gpath, char *out, size_t outsz, int must_exist);
void guest_full_path(const char *in, char *out, size_t outsz);
extern char guest_cwd[260];
