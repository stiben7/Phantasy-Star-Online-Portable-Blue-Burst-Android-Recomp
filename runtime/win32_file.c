// kernel32 handles, files, directories and path mapping.
// The game sees itself installed at C:\PSOBB; that maps to host_root on the device.
// Android file systems are case-sensitive, Windows is not: each path component is matched
// case-insensitively against the directory listing.
#define _GNU_SOURCE
#include "win32_kernel.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define GUEST_ROOT "C:\\PSOBB"
char host_root[1024] = ".";
char guest_cwd[260] = GUEST_ROOT;

// ---- handle table --------------------------------------------------------------------------
enum { MAX_HANDLES = 4096 };
static Obj objs[MAX_HANDLES];
static pthread_mutex_t handle_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t wait_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t wait_cv = PTHREAD_COND_INITIALIZER;

uint32_t handle_new(int type, Obj **out) {
    pthread_mutex_lock(&handle_lock);
    for (int i = 8; i < MAX_HANDLES; i++)
        if (objs[i].type == OBJ_FREE) {
            memset(&objs[i], 0, sizeof objs[i]);
            objs[i].type = type; objs[i].refs = 1; objs[i].fd = -1; objs[i].map_fd = -1;
            pthread_mutex_unlock(&handle_lock);
            if (out) *out = &objs[i];
            return 0x1000 + 4 * (uint32_t)i;
        }
    pthread_mutex_unlock(&handle_lock);
    fprintf(stderr, "handle table full\n");
    return 0;
}

Obj *handle_get(uint32_t h) {
    if (h >= 0x1000 && h < 0x1000 + 4 * MAX_HANDLES && !(h & 3)) {
        Obj *o = &objs[(h - 0x1000) / 4];
        return o->type == OBJ_FREE ? NULL : o;
    }
    // standard handles: STD_INPUT/OUTPUT/ERROR are handed out as 0x10, 0x14, 0x18
    if (h == 0x10 || h == 0x14 || h == 0x18) {
        Obj *o = &objs[(h - 0x10) / 4];
        if (o->type == OBJ_FREE) { o->type = OBJ_STD; o->fd = (int)(h - 0x10) / 4; o->refs = 1 << 30; }
        return o;
    }
    return NULL;
}

void handle_close(uint32_t h) {
    Obj *o = handle_get(h);
    if (!o || o->type == OBJ_STD) return;
    pthread_mutex_lock(&handle_lock);
    if (--o->refs > 0) { pthread_mutex_unlock(&handle_lock); return; }
    if (o->type == OBJ_FILE && o->fd >= 0) close(o->fd);
    if (o->type == OBJ_FIND && o->dir) closedir(o->dir);
    if (o->type == OBJ_MAPPING && o->map_fd >= 0) close(o->map_fd);
    if (o->type == OBJ_THREAD) pthread_detach(o->th);
    o->type = OBJ_FREE;
    pthread_mutex_unlock(&handle_lock);
}

// ---- paths ---------------------------------------------------------------------------------
// Make an absolute, normalised Windows path from `in` (relative to guest_cwd).
void guest_full_path(const char *in, char *out, size_t outsz) {
    char buf[1024];
    if (in[0] && in[1] == ':') snprintf(buf, sizeof buf, "%s", in);
    else if (in[0] == '\\' || in[0] == '/') snprintf(buf, sizeof buf, "C:%s", in);
    else snprintf(buf, sizeof buf, "%s\\%s", guest_cwd, in);
    for (char *p = buf; *p; p++) if (*p == '/') *p = '\\';
    // collapse . and .. and repeated separators
    char *parts[128]; int n = 0;
    char *save, *tok = strtok_r(buf + 2, "\\", &save);
    for (; tok; tok = strtok_r(NULL, "\\", &save)) {
        if (!strcmp(tok, ".") || !*tok) continue;
        if (!strcmp(tok, "..")) { if (n) n--; continue; }
        if (n < 128) parts[n++] = tok;
    }
    size_t len = (size_t)snprintf(out, outsz, "%c:", toupper((unsigned char)buf[0]));
    for (int i = 0; i < n && len < outsz; i++) len += (size_t)snprintf(out + len, outsz - len, "\\%s", parts[i]);
    if (n == 0) snprintf(out + len, outsz - len, "\\");
}

// Find `name` in host directory `dir` ignoring case; writes the real name. 0 if not found.
static int match_ci(const char *dir, const char *name, char *real, size_t realsz) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    if (access(p, F_OK) == 0) { snprintf(real, realsz, "%s", name); return 1; }
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)))
        if (!strcasecmp(e->d_name, name)) { snprintf(real, realsz, "%s", e->d_name); found = 1; break; }
    closedir(d);
    return found;
}

// Map a guest path to a host path. must_exist: 1 = file must exist, 0 = only its directory.
// Returns 0 on success, else a Win32 error (2 file not found, 3 path not found).
int guest_to_host(const char *gpath, char *out, size_t outsz, int must_exist) {
    char full[1024];
    guest_full_path(gpath, full, sizeof full);
    size_t rl = strlen(GUEST_ROOT);
    if (strncasecmp(full, GUEST_ROOT, rl) || (full[rl] && full[rl] != '\\')) return 3;
    char cur[1200];
    snprintf(cur, sizeof cur, "%s", host_root);
    char *rest = full + rl;
    char *save, *tok = strtok_r(rest, "\\", &save);
    while (tok) {
        char *next = strtok_r(NULL, "\\", &save);
        char real[256];
        if (match_ci(cur, tok, real, sizeof real)) {
            size_t l = strlen(cur); snprintf(cur + l, sizeof cur - l, "/%s", real);
        } else if (!next && !must_exist) {
            size_t l = strlen(cur); snprintf(cur + l, sizeof cur - l, "/%s", tok);
        } else return next ? 3 : 2;
        tok = next;
    }
    snprintf(out, outsz, "%s", cur);
    return 0;
}

// ---- last error / thread id ----------------------------------------------------------------
void set_last_error(Cpu *c, uint32_t e) { ST32(R32(FS_BASE) + 0x34, e); }
uint32_t current_thread_id(Cpu *c) { return LD32(R32(FS_BASE) + 0x24); }
static void imp_GetLastError(Cpu *c) { W32(EAX, LD32(R32(FS_BASE) + 0x34)); }
static void imp_SetLastError(Cpu *c) { set_last_error(c, ARG(0)); }

static uint32_t errno_to_win(int e) {
    switch (e) {
    case ENOENT: return 2;
    case ENOTDIR: return 3;
    case EACCES: case EPERM: return 5;
    case EEXIST: return 80;
    case ENOSPC: return 112;
    default: return 31;   // ERROR_GEN_FAILURE
    }
}

// ---- files ---------------------------------------------------------------------------------
int file_trace;
static void imp_CreateFileA(Cpu *c) {
    const char *name = GSTR(ARG(0));
    uint32_t access_ = ARG(1), disp = ARG(4);
    char host[1200];
    int err = guest_to_host(name, host, sizeof host, disp == 3 || disp == 5);
    if (file_trace) fprintf(stderr, "  [file] CreateFileA(%s, %x, disp %u) -> %s %s\n", name, access_, disp, err ? "ERR" : "", err ? "" : host);
    if (err) { set_last_error(c, err); W32(EAX, INVALID_HANDLE); return; }
    int flags = (access_ & 0x40000000u) ? ((access_ & 0x80000000u) ? O_RDWR : O_WRONLY) : O_RDONLY;
    struct stat st;
    int exists = stat(host, &st) == 0;
    if (exists && S_ISDIR(st.st_mode)) { flags = O_RDONLY | O_DIRECTORY; }
    switch (disp) {
    case 1: flags |= O_CREAT | O_EXCL; break;     // CREATE_NEW
    case 2: flags |= O_CREAT | O_TRUNC; break;    // CREATE_ALWAYS
    case 4: flags |= O_CREAT; break;              // OPEN_ALWAYS
    case 5: flags |= O_TRUNC; break;              // TRUNCATE_EXISTING
    }
    if (flags & (O_CREAT | O_TRUNC)) { if ((flags & 3) == O_RDONLY) flags |= O_RDWR; }
    int fd = open(host, flags | O_CLOEXEC, 0644);
    if (fd < 0) { set_last_error(c, errno_to_win(errno)); W32(EAX, INVALID_HANDLE); return; }
    Obj *o; uint32_t h = handle_new(OBJ_FILE, &o);
    o->fd = fd;
    set_last_error(c, (exists && (disp == 2 || disp == 4)) ? 183 : 0);   // ERROR_ALREADY_EXISTS
    W32(EAX, h);
}

static void imp_CreateFileW(Cpu *c) {
    char name[520]; int i;
    for (i = 0; i < 519 && GW(ARG(0))[i]; i++) name[i] = (char)GW(ARG(0))[i];
    name[i] = 0;
    uint32_t tmp = guest_strdup(name), save = LD32(R32(ESP) + 4);
    ST32(R32(ESP) + 4, tmp);
    imp_CreateFileA(c);
    ST32(R32(ESP) + 4, save);
    guest_free(tmp);
}

static void imp_ReadFile(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    uint32_t buf = ARG(1), n = ARG(2), pread_ = ARG(3);
    if (!o || o->fd < 0) { set_last_error(c, 6); W32(EAX, 0); return; }
    ssize_t r = n ? read(o->fd, G + buf, n) : 0;
    if (r < 0) { set_last_error(c, errno_to_win(errno)); W32(EAX, 0); return; }
    if (pread_) ST32(pread_, (uint32_t)r);
    W32(EAX, 1);
}

static void imp_WriteFile(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    uint32_t buf = ARG(1), n = ARG(2), pw = ARG(3);
    if (!o || o->fd < 0) { set_last_error(c, 6); W32(EAX, 0); return; }
    int fd = o->type == OBJ_STD ? (o->fd == 0 ? 1 : o->fd) : o->fd;
    ssize_t r = write(fd, G + buf, n);
    if (r < 0) { set_last_error(c, errno_to_win(errno)); W32(EAX, 0); return; }
    if (pw) ST32(pw, (uint32_t)r);
    W32(EAX, 1);
}

static void imp_SetFilePointer(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    if (!o || o->fd < 0) { set_last_error(c, 6); W32(EAX, INVALID_HANDLE); return; }
    int64_t off = (int32_t)ARG(1);
    if (ARG(2)) off = (int64_t)(((uint64_t)LD32(ARG(2)) << 32) | ARG(1));
    off_t r = lseek(o->fd, (off_t)off, ARG(3) == 0 ? SEEK_SET : ARG(3) == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { set_last_error(c, 131); W32(EAX, INVALID_HANDLE); return; }
    if (ARG(2)) ST32(ARG(2), (uint32_t)((uint64_t)r >> 32));
    set_last_error(c, 0);
    W32(EAX, (uint32_t)r);
}

static void imp_GetFileSize(Cpu *c) {
    Obj *o = handle_get(ARG(0)); struct stat st;
    if (!o || o->fd < 0 || fstat(o->fd, &st)) { W32(EAX, INVALID_HANDLE); return; }
    if (ARG(1)) ST32(ARG(1), (uint32_t)((uint64_t)st.st_size >> 32));
    W32(EAX, (uint32_t)st.st_size);
}

static void imp_SetEndOfFile(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    W32(EAX, o && o->fd >= 0 && ftruncate(o->fd, lseek(o->fd, 0, SEEK_CUR)) == 0);
}
static void imp_FlushFileBuffers(Cpu *c) { Obj *o = handle_get(ARG(0)); if (o && o->fd > 2) fsync(o->fd); W32(EAX, 1); }
static void imp_CloseHandle(Cpu *c) { handle_close(ARG(0)); W32(EAX, 1); }
static void imp_GetFileType(Cpu *c) { Obj *o = handle_get(ARG(0)); W32(EAX, !o ? 0 : o->type == OBJ_STD ? 2 : 1); }
static void imp_GetStdHandle(Cpu *c) { uint32_t n = ARG(0); W32(EAX, n == 0xFFFFFFF6u ? 0x10 : n == 0xFFFFFFF5u ? 0x14 : 0x18); }
static void imp_SetStdHandle(Cpu *c) { W32(EAX, 1); }
static void imp_SetHandleCount(Cpu *c) { W32(EAX, ARG(0)); }
static void imp_DuplicateHandle(Cpu *c) {
    Obj *o = handle_get(ARG(1));
    if (o && o->type != OBJ_STD) o->refs++;
    if (ARG(3)) ST32(ARG(3), ARG(1));
    W32(EAX, 1);
}

static void imp_GetFileAttributesA(Cpu *c) {
    char host[1200]; struct stat st;
    int err = guest_to_host(GSTR(ARG(0)), host, sizeof host, 1);
    if (err || stat(host, &st)) { set_last_error(c, err ? err : 2); W32(EAX, INVALID_HANDLE); return; }
    W32(EAX, S_ISDIR(st.st_mode) ? 0x10 : 0x80);
}
static void imp_SetFileAttributesA(Cpu *c) { W32(EAX, 1); }

static void imp_DeleteFileA(Cpu *c) {
    char host[1200];
    int err = guest_to_host(GSTR(ARG(0)), host, sizeof host, 1);
    if (err || unlink(host)) { set_last_error(c, err ? err : errno_to_win(errno)); W32(EAX, 0); return; }
    W32(EAX, 1);
}
static void move_file(Cpu *c, int copy) {
    char a[1200], b[1200];
    int e1 = guest_to_host(GSTR(ARG(0)), a, sizeof a, 1), e2 = guest_to_host(GSTR(ARG(1)), b, sizeof b, 0);
    if (e1 || e2) { set_last_error(c, e1 ? e1 : e2); W32(EAX, 0); return; }
    if (!copy) { W32(EAX, rename(a, b) == 0); return; }
    FILE *in = fopen(a, "rb"), *out = in ? fopen(b, "wb") : NULL;
    char buf[65536]; size_t n;
    while (in && out && (n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
    if (in) fclose(in);
    if (out) fclose(out);
    W32(EAX, in && out);
}
static void imp_MoveFileA(Cpu *c) { move_file(c, 0); }
static void imp_MoveFileExA(Cpu *c) { move_file(c, 0); }
static void imp_CopyFileA(Cpu *c) { move_file(c, 1); }

static void imp_CreateDirectoryA(Cpu *c) {
    char host[1200];
    int err = guest_to_host(GSTR(ARG(0)), host, sizeof host, 0);
    if (err) { set_last_error(c, err); W32(EAX, 0); return; }
    if (mkdir(host, 0755)) { set_last_error(c, errno == EEXIST ? 183 : errno_to_win(errno)); W32(EAX, 0); return; }
    W32(EAX, 1);
}

static void imp_GetCurrentDirectoryA(Cpu *c) {
    uint32_t n = (uint32_t)strlen(guest_cwd);
    if (ARG(0) > n) memcpy(GSTR(ARG(1)), guest_cwd, n + 1);
    W32(EAX, ARG(0) > n ? n : n + 1);
}
static void imp_SetCurrentDirectoryA(Cpu *c) {
    char host[1200], full[260]; struct stat st;
    int err = guest_to_host(GSTR(ARG(0)), host, sizeof host, 1);
    if (err || stat(host, &st) || !S_ISDIR(st.st_mode)) { set_last_error(c, 3); W32(EAX, 0); return; }
    guest_full_path(GSTR(ARG(0)), full, sizeof full);
    snprintf(guest_cwd, sizeof guest_cwd, "%s", full);
    W32(EAX, 1);
}
static void imp_GetFullPathNameA(Cpu *c) {
    char full[1024];
    guest_full_path(GSTR(ARG(0)), full, sizeof full);
    uint32_t n = (uint32_t)strlen(full);
    if (ARG(1) > n) {
        memcpy(GSTR(ARG(2)), full, n + 1);
        if (ARG(3)) { char *s = strrchr(GSTR(ARG(2)), '\\'); ST32(ARG(3), s ? ARG(2) + (uint32_t)(s + 1 - GSTR(ARG(2))) : 0); }
        W32(EAX, n);
    } else W32(EAX, n + 1);
}
static void imp_GetDriveTypeA(Cpu *c) { W32(EAX, 3); }   // DRIVE_FIXED
static void imp_GetTempPathA(Cpu *c) {
    const char *t = GUEST_ROOT "\\tmp\\";
    char host[1200];
    if (!guest_to_host(GUEST_ROOT "\\tmp", host, sizeof host, 0)) mkdir(host, 0755);
    uint32_t n = (uint32_t)strlen(t);
    if (ARG(0) > n) memcpy(GSTR(ARG(1)), t, n + 1);
    W32(EAX, n);
}
static void imp_GetTempFileNameA(Cpu *c) {
    static int counter;
    snprintf(GSTR(ARG(3)), 260, "%s\\%.3s%04X.tmp", GSTR(ARG(0)), GSTR(ARG(1)), ++counter & 0xFFFF);
    W32(EAX, (uint32_t)counter);
}

// ---- find ----------------------------------------------------------------------------------
static void fill_find(Obj *o, const char *name, uint32_t fd) {
    char p[2048]; struct stat st;
    snprintf(p, sizeof p, "%s/%s", o->dirpath, name);
    memset(G + fd, 0, 320);
    if (stat(p, &st)) return;
    ST32(fd, S_ISDIR(st.st_mode) ? 0x10 : 0x80);
    uint64_t ft = ((uint64_t)st.st_mtime + 11644473600ull) * 10000000ull;
    for (int k = 0; k < 3; k++) { ST32(fd + 4 + 8 * k, (uint32_t)ft); ST32(fd + 8 + 8 * k, (uint32_t)(ft >> 32)); }
    ST32(fd + 0x1C, (uint32_t)((uint64_t)st.st_size >> 32));
    ST32(fd + 0x20, (uint32_t)st.st_size);
    snprintf(GSTR(fd + 0x2C), 260, "%s", name);
}
static int find_next(Obj *o, uint32_t fd) {
    struct dirent *e;
    while ((e = readdir(o->dir)))
        if (!fnmatch(o->pattern, e->d_name, FNM_CASEFOLD) ||
            (!strcmp(o->pattern, "*.*"))) { fill_find(o, e->d_name, fd); return 1; }
    return 0;
}
static void imp_FindFirstFileA(Cpu *c) {
    char full[1024];
    guest_full_path(GSTR(ARG(0)), full, sizeof full);
    char *slash = strrchr(full, '\\');
    char pat[260]; snprintf(pat, sizeof pat, "%s", slash ? slash + 1 : full);
    if (slash) *slash = 0;
    Obj *o; uint32_t h = handle_new(OBJ_FIND, &o);
    snprintf(o->pattern, sizeof o->pattern, "%s", pat);
    if (guest_to_host(full, o->dirpath, sizeof o->dirpath, 1) || !(o->dir = opendir(o->dirpath)) || !find_next(o, ARG(1))) {
        handle_close(h); set_last_error(c, 2); W32(EAX, INVALID_HANDLE); return;
    }
    W32(EAX, h);
}
static void imp_FindNextFileA(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    if (!o || o->type != OBJ_FIND || !find_next(o, ARG(1))) { set_last_error(c, 18); W32(EAX, 0); return; }
    W32(EAX, 1);
}
static void imp_FindClose(Cpu *c) { handle_close(ARG(0)); W32(EAX, 1); }

// ---- file mappings (read-only snapshot copies; writes are not written back) ------------------
static void imp_CreateFileMappingA(Cpu *c) {
    Obj *f = handle_get(ARG(0)), *o;
    uint32_t h = handle_new(OBJ_MAPPING, &o);
    if (ARG(5)) snprintf(o->name, sizeof o->name, "%s", GSTR(ARG(5)));
    if (f && f->fd >= 0) o->map_fd = dup(f->fd);
    o->map_size = ARG(4);
    W32(EAX, h);
}
static void imp_OpenFileMappingA(Cpu *c) { set_last_error(c, 2); W32(EAX, 0); }
static void imp_MapViewOfFile(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    if (!o || o->type != OBJ_MAPPING) { W32(EAX, 0); return; }
    uint32_t off = ARG(3), n = ARG(4);
    struct stat st;
    if (!n) n = o->map_fd >= 0 && !fstat(o->map_fd, &st) ? (uint32_t)st.st_size - off : o->map_size;
    uint32_t p = virtual_alloc(0, n ? n : 1);
    if (p && o->map_fd >= 0) pread(o->map_fd, G + p, n, off);
    W32(EAX, p);
}
static void imp_UnmapViewOfFile(Cpu *c) { W32(EAX, 1); }

const ImportDef file_imports[] = {
    {"KERNEL32.DLL!GetLastError", 0, imp_GetLastError},
    {"KERNEL32.DLL!SetLastError", 1, imp_SetLastError},
    {"KERNEL32.DLL!CreateFileA", 7, imp_CreateFileA},
    {"KERNEL32.DLL!CreateFileW", 7, imp_CreateFileW},
    {"KERNEL32.DLL!ReadFile", 5, imp_ReadFile},
    {"KERNEL32.DLL!WriteFile", 5, imp_WriteFile},
    {"KERNEL32.DLL!SetFilePointer", 4, imp_SetFilePointer},
    {"KERNEL32.DLL!GetFileSize", 2, imp_GetFileSize},
    {"KERNEL32.DLL!SetEndOfFile", 1, imp_SetEndOfFile},
    {"KERNEL32.DLL!FlushFileBuffers", 1, imp_FlushFileBuffers},
    {"KERNEL32.DLL!CloseHandle", 1, imp_CloseHandle},
    {"KERNEL32.DLL!GetFileType", 1, imp_GetFileType},
    {"KERNEL32.DLL!GetStdHandle", 1, imp_GetStdHandle},
    {"KERNEL32.DLL!SetStdHandle", 2, imp_SetStdHandle},
    {"KERNEL32.DLL!SetHandleCount", 1, imp_SetHandleCount},
    {"KERNEL32.DLL!DuplicateHandle", 7, imp_DuplicateHandle},
    {"KERNEL32.DLL!GetFileAttributesA", 1, imp_GetFileAttributesA},
    {"KERNEL32.DLL!SetFileAttributesA", 2, imp_SetFileAttributesA},
    {"KERNEL32.DLL!DeleteFileA", 1, imp_DeleteFileA},
    {"KERNEL32.DLL!MoveFileA", 2, imp_MoveFileA},
    {"KERNEL32.DLL!MoveFileExA", 3, imp_MoveFileExA},
    {"KERNEL32.DLL!CopyFileA", 3, imp_CopyFileA},
    {"KERNEL32.DLL!CreateDirectoryA", 2, imp_CreateDirectoryA},
    {"KERNEL32.DLL!GetCurrentDirectoryA", 2, imp_GetCurrentDirectoryA},
    {"KERNEL32.DLL!SetCurrentDirectoryA", 1, imp_SetCurrentDirectoryA},
    {"KERNEL32.DLL!GetFullPathNameA", 4, imp_GetFullPathNameA},
    {"KERNEL32.DLL!GetDriveTypeA", 1, imp_GetDriveTypeA},
    {"KERNEL32.DLL!GetTempPathA", 2, imp_GetTempPathA},
    {"KERNEL32.DLL!GetTempFileNameA", 4, imp_GetTempFileNameA},
    {"KERNEL32.DLL!FindFirstFileA", 2, imp_FindFirstFileA},
    {"KERNEL32.DLL!FindNextFileA", 2, imp_FindNextFileA},
    {"KERNEL32.DLL!FindClose", 1, imp_FindClose},
    {"KERNEL32.DLL!CreateFileMappingA", 6, imp_CreateFileMappingA},
    {"KERNEL32.DLL!OpenFileMappingA", 3, imp_OpenFileMappingA},
    {"KERNEL32.DLL!MapViewOfFile", 5, imp_MapViewOfFile},
    {"KERNEL32.DLL!UnmapViewOfFile", 1, imp_UnmapViewOfFile},
    {0, 0, 0},
};
