// kernel32: threads, synchronization, TLS, time, strings/locale, process & module info.
#define _GNU_SOURCE
#include "win32_kernel.h"
int guest_map(uint32_t addr, uint32_t size);
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

// ---- threads -------------------------------------------------------------------------------
enum { MAX_THREADS = 64, THREAD_STACK_DEFAULT = 1 << 20 };
static int next_thread_index = 1;            // 0 is the main thread
static pthread_mutex_t thread_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread uint32_t my_thread_handle;

typedef struct { uint32_t start, param, handle, stack_top, stack_size; int index; } ThreadStart;

static void *thread_main(void *arg) {
    ThreadStart ts = *(ThreadStart *)arg;
    free(arg);
    Cpu *c = calloc(1, sizeof(Cpu));
    guest_thread_init(c, ts.index, ts.stack_top, ts.stack_size);
    my_thread_handle = ts.handle;
    Obj *o = handle_get(ts.handle);
    pthread_mutex_lock(&wait_lock);
    while (o->suspended) pthread_cond_wait(&wait_cv, &wait_lock);
    pthread_mutex_unlock(&wait_lock);
    uint32_t sp = ts.stack_top - 16;
    ST32(sp + 4, ts.param); ST32(sp, 0xFFFF0001u);
    W32(ESP, sp);
    guest_call(c, ts.start);
    pthread_mutex_lock(&wait_lock);
    o->exit_code = R32(EAX); o->signaled = 1;
    pthread_cond_broadcast(&wait_cv);
    pthread_mutex_unlock(&wait_lock);
    free(c);
    return NULL;
}

static void imp_CreateThread(Cpu *c) {
    uint32_t size = ARG(1) ? (ARG(1) + 0xFFFF) & ~0xFFFFu : THREAD_STACK_DEFAULT;
    ThreadStart *ts = malloc(sizeof *ts);
    ts->start = ARG(2); ts->param = ARG(3);
    ts->stack_size = size;
    ts->stack_top = virtual_alloc(0, size) + size;
    pthread_mutex_lock(&thread_lock);
    ts->index = next_thread_index++;
    pthread_mutex_unlock(&thread_lock);
    Obj *o; uint32_t h = handle_new(OBJ_THREAD, &o);
    o->refs = 2;                              // the thread itself holds one reference
    o->suspended = (ARG(4) & 4) != 0;         // CREATE_SUSPENDED
    o->exit_code = 259;                       // STILL_ACTIVE
    ts->handle = h;
    if (ARG(5)) ST32(ARG(5), (uint32_t)ts->index + 1);
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8 << 20);
    pthread_create(&o->th, &at, thread_main, ts);
    pthread_attr_destroy(&at);
    fprintf(stderr, "[thread] CreateThread start %08x param %08x -> tid %d%s\n", ARG(2), ARG(3), ts->index + 1,
            o->suspended ? " (suspended)" : "");
    W32(EAX, h);
}
static void imp_ResumeThread(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    pthread_mutex_lock(&wait_lock);
    uint32_t prev = o ? (uint32_t)o->suspended : 0;
    if (o) o->suspended = 0;
    pthread_cond_broadcast(&wait_cv);
    pthread_mutex_unlock(&wait_lock);
    W32(EAX, prev);
}
static void imp_ExitThread(Cpu *c) {
    Obj *o = handle_get(my_thread_handle);
    pthread_mutex_lock(&wait_lock);
    if (o) { o->exit_code = ARG(0); o->signaled = 1; }
    pthread_cond_broadcast(&wait_cv);
    pthread_mutex_unlock(&wait_lock);
    pthread_exit(NULL);
}
static void imp_TerminateThread(Cpu *c) { fprintf(stderr, "[thread] TerminateThread ignored\n"); W32(EAX, 1); }
static void imp_SetThreadPriority(Cpu *c) { W32(EAX, 1); }
static void imp_GetCurrentThreadId(Cpu *c) { W32(EAX, current_thread_id(c)); }
static void imp_GetCurrentProcessId(Cpu *c) { W32(EAX, 0x1234); }
static void imp_GetCurrentProcess(Cpu *c) { W32(EAX, 0xFFFFFFFFu); }

// ---- waitable objects ----------------------------------------------------------------------
static int is_signaled(Obj *o, uint32_t tid) {
    switch (o->type) {
    case OBJ_EVENT: case OBJ_THREAD: return o->signaled;
    case OBJ_MUTEX: return o->owner == 0 || o->owner == (int)tid;
    case OBJ_SEMAPHORE: return o->signaled > 0;
    default: return 1;
    }
}
static void consume(Obj *o, uint32_t tid) {
    if (o->type == OBJ_EVENT && !o->manual_reset) o->signaled = 0;
    if (o->type == OBJ_MUTEX) { o->owner = (int)tid; o->recursion++; }
    if (o->type == OBJ_SEMAPHORE) o->signaled--;
}
static void deadline_after(struct timespec *ts, uint32_t ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000; ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}
// Returns WAIT_OBJECT_0 + i, WAIT_TIMEOUT (0x102) or WAIT_FAILED.
static uint32_t wait_objects(Cpu *c, uint32_t n, const uint32_t *hs, int all, uint32_t ms) {
    uint32_t tid = current_thread_id(c);
    Obj *os[64];
    for (uint32_t i = 0; i < n; i++)
        if (!(os[i] = handle_get(hs[i]))) {
            if (hs[i] == 0xFFFFFFFFu) { os[i] = NULL; continue; }   // current process: never signaled
            return 0xFFFFFFFFu;
        }
    struct timespec dl; deadline_after(&dl, ms);
    pthread_mutex_lock(&wait_lock);
    for (;;) {
        if (all) {
            uint32_t ok = 1;
            for (uint32_t i = 0; i < n; i++) if (!os[i] || !is_signaled(os[i], tid)) ok = 0;
            if (ok) { for (uint32_t i = 0; i < n; i++) consume(os[i], tid); pthread_mutex_unlock(&wait_lock); return 0; }
        } else
            for (uint32_t i = 0; i < n; i++)
                if (os[i] && is_signaled(os[i], tid)) { consume(os[i], tid); pthread_mutex_unlock(&wait_lock); return i; }
        if (ms == 0) break;
        int r = ms == 0xFFFFFFFFu ? pthread_cond_wait(&wait_cv, &wait_lock) : pthread_cond_timedwait(&wait_cv, &wait_lock, &dl);
        if (r == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&wait_lock);
    return 0x102;
}
static void imp_WaitForSingleObject(Cpu *c) { uint32_t h = ARG(0); W32(EAX, wait_objects(c, 1, &h, 0, ARG(1))); }
static void imp_WaitForMultipleObjects(Cpu *c) {
    uint32_t n = ARG(0) > 64 ? 64 : ARG(0), hs[64];
    for (uint32_t i = 0; i < n; i++) hs[i] = LD32(ARG(1) + 4 * i);
    W32(EAX, wait_objects(c, n, hs, ARG(2) != 0, ARG(3)));
}

static uint32_t find_named(int type, const char *name) {
    for (uint32_t h = 0x1000 + 32; h < 0x1000 + 4 * 4096; h += 4) {
        Obj *o = handle_get(h);
        if (o && o->type == type && o->name[0] && !strcmp(o->name, name)) { o->refs++; return h; }
    }
    return 0;
}
static void imp_CreateEventA(Cpu *c) {
    if (ARG(3)) { uint32_t h = find_named(OBJ_EVENT, GSTR(ARG(3))); if (h) { set_last_error(c, 183); W32(EAX, h); return; } }
    Obj *o; uint32_t h = handle_new(OBJ_EVENT, &o);
    o->manual_reset = ARG(1) != 0; o->signaled = ARG(2) != 0;
    if (ARG(3)) snprintf(o->name, sizeof o->name, "%s", GSTR(ARG(3)));
    set_last_error(c, 0);
    W32(EAX, h);
}
static void imp_OpenEventA(Cpu *c) { uint32_t h = find_named(OBJ_EVENT, GSTR(ARG(2))); if (!h) set_last_error(c, 2); W32(EAX, h); }
void set_event(uint32_t h, int v) {
    Obj *o = handle_get(h);
    pthread_mutex_lock(&wait_lock);
    if (o) o->signaled = v;
    pthread_cond_broadcast(&wait_cv);
    pthread_mutex_unlock(&wait_lock);
}
static void imp_SetEvent(Cpu *c) { set_event(ARG(0), 1); W32(EAX, 1); }
static void imp_ResetEvent(Cpu *c) { set_event(ARG(0), 0); W32(EAX, 1); }
static void imp_CreateMutexA(Cpu *c) {
    if (ARG(2)) { uint32_t h = find_named(OBJ_MUTEX, GSTR(ARG(2))); if (h) { set_last_error(c, 183); W32(EAX, h); return; } }
    Obj *o; uint32_t h = handle_new(OBJ_MUTEX, &o);
    if (ARG(1)) { o->owner = (int)current_thread_id(c); o->recursion = 1; }
    if (ARG(2)) snprintf(o->name, sizeof o->name, "%s", GSTR(ARG(2)));
    set_last_error(c, 0);
    W32(EAX, h);
}
static void imp_OpenMutexA(Cpu *c) { uint32_t h = find_named(OBJ_MUTEX, GSTR(ARG(2))); if (!h) set_last_error(c, 2); W32(EAX, h); }
static void imp_ReleaseMutex(Cpu *c) {
    Obj *o = handle_get(ARG(0));
    pthread_mutex_lock(&wait_lock);
    if (o && o->owner == (int)current_thread_id(c) && --o->recursion == 0) o->owner = 0;
    pthread_cond_broadcast(&wait_cv);
    pthread_mutex_unlock(&wait_lock);
    W32(EAX, 1);
}

// CRITICAL_SECTION: the guest struct's LockSemaphore field (+0x10) holds an index into a table
// of host recursive mutexes. Sections never initialised get one on first use.
enum { MAX_CS = 4096 };
static pthread_mutex_t cs_table[MAX_CS];
static int cs_count = 1;
static pthread_mutex_t cs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t *cs_get(uint32_t cs) {
    uint32_t idx = LD32(cs + 0x10);
    if (idx > 0 && idx < (uint32_t)cs_count && LD32(cs + 0x14) == 0xC5C5C5C5u) return &cs_table[idx];
    pthread_mutex_lock(&cs_lock);
    idx = LD32(cs + 0x10);
    if (!(idx > 0 && idx < (uint32_t)cs_count && LD32(cs + 0x14) == 0xC5C5C5C5u)) {
        idx = (uint32_t)cs_count++;
        pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&cs_table[idx], &a);
        ST32(cs + 0x10, idx); ST32(cs + 0x14, 0xC5C5C5C5u);
    }
    pthread_mutex_unlock(&cs_lock);
    return &cs_table[idx];
}
static void imp_InitializeCriticalSection(Cpu *c) { memset(G + ARG(0), 0, 24); cs_get(ARG(0)); }
static void imp_DeleteCriticalSection(Cpu *c) {}
static void imp_InitializeCriticalSectionAndSpinCount(Cpu *c) { imp_InitializeCriticalSection(c); W32(EAX, 1); }
static void imp_EnterCriticalSection(Cpu *c) { pthread_mutex_lock(cs_get(ARG(0))); }
static void imp_LeaveCriticalSection(Cpu *c) { pthread_mutex_unlock(cs_get(ARG(0))); }

// TLS slots live in the TEB (+0xE10, 64 slots), so each guest thread has its own.
static uint8_t tls_used[64];
static void imp_TlsAlloc(Cpu *c) {
    pthread_mutex_lock(&thread_lock);
    uint32_t i;
    for (i = 0; i < 64 && tls_used[i]; i++);
    if (i < 64) tls_used[i] = 1;
    pthread_mutex_unlock(&thread_lock);
    W32(EAX, i < 64 ? i : 0xFFFFFFFFu);
}
static void imp_TlsFree(Cpu *c) { if (ARG(0) < 64) tls_used[ARG(0)] = 0; W32(EAX, 1); }
static void imp_TlsGetValue(Cpu *c) { set_last_error(c, 0); W32(EAX, ARG(0) < 64 ? LD32(R32(FS_BASE) + 0xE10 + 4 * ARG(0)) : 0); }
static void imp_TlsSetValue(Cpu *c) { if (ARG(0) < 64) ST32(R32(FS_BASE) + 0xE10 + 4 * ARG(0), ARG(1)); W32(EAX, ARG(0) < 64); }

// ---- time ----------------------------------------------------------------------------------
static uint64_t mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void imp_Sleep(Cpu *c) { if (ARG(0)) usleep(ARG(0) * 1000u); else sched_yield(); }
static void imp_SleepEx(Cpu *c) { imp_Sleep(c); W32(EAX, 0); }
static void imp_GetTickCount(Cpu *c) { W32(EAX, (uint32_t)(mono_ns() / 1000000ull)); }
static void imp_timeGetTime(Cpu *c) { W32(EAX, (uint32_t)(mono_ns() / 1000000ull)); }
static void imp_timePeriod(Cpu *c) { W32(EAX, 0); }
static void imp_QueryPerformanceCounter(Cpu *c) { uint64_t t = mono_ns() / 100; ST32(ARG(0), (uint32_t)t); ST32(ARG(0) + 4, (uint32_t)(t >> 32)); W32(EAX, 1); }
static void imp_QueryPerformanceFrequency(Cpu *c) { ST32(ARG(0), 10000000); ST32(ARG(0) + 4, 0); W32(EAX, 1); }
static void put_systemtime(uint32_t p, const struct tm *t, int ms) {
    uint16_t v[8] = {(uint16_t)(t->tm_year + 1900), (uint16_t)(t->tm_mon + 1), (uint16_t)t->tm_wday, (uint16_t)t->tm_mday,
                     (uint16_t)t->tm_hour, (uint16_t)t->tm_min, (uint16_t)t->tm_sec, (uint16_t)ms};
    memcpy(G + p, v, 16);
}
static void imp_GetLocalTime(Cpu *c) {
    struct timeval tv; gettimeofday(&tv, NULL);
    struct tm t; localtime_r(&tv.tv_sec, &t);
    put_systemtime(ARG(0), &t, (int)(tv.tv_usec / 1000));
}
static void imp_GetSystemTimeAsFileTime(Cpu *c) {
    struct timeval tv; gettimeofday(&tv, NULL);
    uint64_t ft = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10;
    ST32(ARG(0), (uint32_t)ft); ST32(ARG(0) + 4, (uint32_t)(ft >> 32));
}
static void imp_FileTimeToSystemTime(Cpu *c) {
    uint64_t ft = LD32(ARG(0)) | (uint64_t)LD32(ARG(0) + 4) << 32;
    time_t s = (time_t)(ft / 10000000ull - 11644473600ull);
    struct tm t; gmtime_r(&s, &t);
    put_systemtime(ARG(1), &t, (int)(ft / 10000 % 1000));
    W32(EAX, 1);
}
static void imp_FileTimeToLocalFileTime(Cpu *c) {
    uint64_t ft = LD32(ARG(0)) | (uint64_t)LD32(ARG(0) + 4) << 32;
    time_t now = time(NULL); struct tm t; localtime_r(&now, &t);
    ft += (uint64_t)(int64_t)t.tm_gmtoff * 10000000ull;
    ST32(ARG(1), (uint32_t)ft); ST32(ARG(1) + 4, (uint32_t)(ft >> 32));
    W32(EAX, 1);
}
static void imp_GetTimeZoneInformation(Cpu *c) {
    memset(G + ARG(0), 0, 172);
    time_t now = time(NULL); struct tm t; localtime_r(&now, &t);
    ST32(ARG(0), (uint32_t)(int32_t)(-t.tm_gmtoff / 60));
    W32(EAX, 0);
}
static void imp_GetTimeFormatA(Cpu *c) {
    time_t now = time(NULL); struct tm t; localtime_r(&now, &t);
    char b[32]; int n = snprintf(b, sizeof b, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec) + 1;
    if (ARG(5) >= (uint32_t)n) memcpy(GSTR(ARG(4)), b, (size_t)n);
    W32(EAX, (uint32_t)n);
}
static void imp_GetDateFormatA(Cpu *c) {
    time_t now = time(NULL); struct tm t; localtime_r(&now, &t);
    char b[32]; int n = snprintf(b, sizeof b, "%02d/%02d/%04d", t.tm_mon + 1, t.tm_mday, t.tm_year + 1900) + 1;
    if (ARG(5) >= (uint32_t)n) memcpy(GSTR(ARG(4)), b, (size_t)n);
    W32(EAX, (uint32_t)n);
}

// ---- strings & locale (code page 1252: bytes map to U+0000-U+00FF) -----------------------------
static void imp_lstrlenA(Cpu *c) { W32(EAX, ARG(0) ? (uint32_t)strlen(GSTR(ARG(0))) : 0); }
static void imp_lstrcpyA(Cpu *c) { strcpy(GSTR(ARG(0)), GSTR(ARG(1))); W32(EAX, ARG(0)); }
static void imp_lstrcatA(Cpu *c) { strcat(GSTR(ARG(0)), GSTR(ARG(1))); W32(EAX, ARG(0)); }
static void imp_lstrcmpA(Cpu *c) { int r = strcmp(GSTR(ARG(0)), GSTR(ARG(1))); W32(EAX, (uint32_t)(r < 0 ? -1 : r > 0)); }
static void imp_MultiByteToWideChar(Cpu *c) {
    const uint8_t *s = (uint8_t *)GSTR(ARG(2));
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen((char *)s) + 1;
    if (ARG(5) == 0) { W32(EAX, (uint32_t)n); return; }
    if ((int32_t)ARG(5) < n) { set_last_error(c, 122); W32(EAX, 0); return; }
    for (int32_t i = 0; i < n; i++) GW(ARG(4))[i] = s[i];
    W32(EAX, (uint32_t)n);
}
static void imp_WideCharToMultiByte(Cpu *c) {
    const uint16_t *s = GW(ARG(2));
    int32_t n = (int32_t)ARG(3);
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    if (ARG(5) == 0) { W32(EAX, (uint32_t)n); return; }
    if ((int32_t)ARG(5) < n) { set_last_error(c, 122); W32(EAX, 0); return; }
    for (int32_t i = 0; i < n; i++) GSTR(ARG(4))[i] = (char)(s[i] < 256 ? s[i] : '?');
    W32(EAX, (uint32_t)n);
}
static void imp_GetACP(Cpu *c) { W32(EAX, 1252); }
static void imp_GetOEMCP(Cpu *c) { W32(EAX, 437); }
static void imp_IsValidCodePage(Cpu *c) { W32(EAX, 1); }
static void imp_GetCPInfo(Cpu *c) { memset(G + ARG(1), 0, 20); ST32(ARG(1), 1); ST8(ARG(1) + 4, '?'); W32(EAX, 1); }
static void imp_GetUserDefaultLCID(Cpu *c) { W32(EAX, 0x409); }
static void imp_IsValidLocale(Cpu *c) { W32(EAX, 1); }
static void imp_EnumSystemLocalesA(Cpu *c) { W32(EAX, 1); }
static const char *locale_info(uint32_t type) {
    switch (type & 0xFFFF) {
    case 0x1: return "0409";          // LOCALE_ILANGUAGE
    case 0x3: return "ENU";           // LOCALE_SABBREVLANGNAME
    case 0x7: return "USA";           // LOCALE_SABBREVCTRYNAME
    case 0xB: return "437";           // LOCALE_IDEFAULTCODEPAGE
    case 0x1004: return "1252";       // LOCALE_IDEFAULTANSICODEPAGE
    case 0x5: return "1";             // LOCALE_ICOUNTRY
    case 0xE: return ".";             // LOCALE_SDECIMAL
    case 0xF: return ",";             // LOCALE_STHOUSAND
    case 0x10: return "3;0";          // LOCALE_SGROUPING
    case 0x1001: return "English";
    case 0x1002: return "United States";
    default: return "";
    }
}
static void imp_GetLocaleInfoA(Cpu *c) {
    const char *s = locale_info(ARG(1)); uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(3) == 0) { W32(EAX, n); return; }
    if (ARG(3) < n) { W32(EAX, 0); return; }
    memcpy(GSTR(ARG(2)), s, n); W32(EAX, n);
}
static void imp_GetLocaleInfoW(Cpu *c) {
    const char *s = locale_info(ARG(1)); uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(3) == 0) { W32(EAX, n); return; }
    if (ARG(3) < n) { W32(EAX, 0); return; }
    for (uint32_t i = 0; i < n; i++) GW(ARG(2))[i] = (uint8_t)s[i];
    W32(EAX, n);
}
static uint16_t ctype1(unsigned ch) {
    uint16_t t = 0;
    if (ch < 128) {
        if (isupper((int)ch)) t |= 0x001; if (islower((int)ch)) t |= 0x002; if (isdigit((int)ch)) t |= 0x004;
        if (isspace((int)ch)) t |= 0x008; if (ispunct((int)ch)) t |= 0x010; if (iscntrl((int)ch)) t |= 0x020;
        if (ch == ' ' || ch == '\t') t |= 0x040; if (isxdigit((int)ch)) t |= 0x080; if (isalpha((int)ch)) t |= 0x100;
    } else if (ch >= 0xC0 && ch != 0xD7 && ch != 0xF7 && ch < 0x100) t = 0x100 | (ch < 0xE0 ? 1 : 2);
    else t = ch >= 0x3000 ? 0x100 : 0x010;
    return t;
}
static void imp_GetStringTypeW(Cpu *c) {   // (dwInfoType, lpSrcStr, cchSrc, lpCharType)
    int32_t n = (int32_t)ARG(2);
    if (n < 0) { n = 0; while (GW(ARG(1))[n]) n++; n++; }
    for (int32_t i = 0; i < n; i++) GW(ARG(3))[i] = ARG(0) == 1 ? ctype1(GW(ARG(1))[i]) : 0;
    W32(EAX, 1);
}
static void imp_GetStringTypeA(Cpu *c) {   // (Locale, dwInfoType, lpSrcStr, cchSrc, lpCharType)
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen(GSTR(ARG(2))) + 1;
    for (int32_t i = 0; i < n; i++) GW(ARG(4))[i] = ARG(1) == 1 ? ctype1((uint8_t)GSTR(ARG(2))[i]) : 0;
    W32(EAX, 1);
}
static unsigned map_case(unsigned ch, uint32_t flags) {
    if (flags & 0x200) return ch < 128 ? (unsigned)toupper((int)ch) : (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7) ? ch - 32 : ch;
    if (flags & 0x100) return ch < 128 ? (unsigned)tolower((int)ch) : (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) ? ch + 32 : ch;
    return ch;
}
static void imp_LCMapStringW(Cpu *c) {   // (Locale, dwMapFlags, src, cchSrc, dest, cchDest)
    int32_t n = (int32_t)ARG(3);
    if (n < 0) { n = 0; while (GW(ARG(2))[n]) n++; n++; }
    if (ARG(5) == 0) { W32(EAX, (uint32_t)n); return; }
    if ((int32_t)ARG(5) < n) { W32(EAX, 0); return; }
    for (int32_t i = 0; i < n; i++) GW(ARG(4))[i] = (uint16_t)map_case(GW(ARG(2))[i], ARG(1));
    W32(EAX, (uint32_t)n);
}
static void imp_LCMapStringA(Cpu *c) {
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen(GSTR(ARG(2))) + 1;
    if (ARG(5) == 0) { W32(EAX, (uint32_t)n); return; }
    if ((int32_t)ARG(5) < n) { W32(EAX, 0); return; }
    for (int32_t i = 0; i < n; i++) GSTR(ARG(4))[i] = (char)map_case((uint8_t)GSTR(ARG(2))[i], ARG(1));
    W32(EAX, (uint32_t)n);
}
static int cmp_result(int r) { return r < 0 ? 1 : r > 0 ? 3 : 2; }   // CSTR_LESS_THAN / EQUAL / GREATER_THAN
static void imp_CompareStringA(Cpu *c) {
    int32_t n1 = (int32_t)ARG(3), n2 = (int32_t)ARG(5);
    const char *a = GSTR(ARG(2)), *b = GSTR(ARG(4));
    if (n1 < 0) n1 = (int32_t)strlen(a);
    if (n2 < 0) n2 = (int32_t)strlen(b);
    int n = n1 < n2 ? n1 : n2;
    int r = (ARG(1) & 1) ? strncasecmp(a, b, (size_t)n) : strncmp(a, b, (size_t)n);
    W32(EAX, (uint32_t)cmp_result(r ? r : n1 - n2));
}
static void imp_CompareStringW(Cpu *c) {
    int32_t n1 = (int32_t)ARG(3), n2 = (int32_t)ARG(5);
    const uint16_t *a = GW(ARG(2)), *b = GW(ARG(4));
    if (n1 < 0) { n1 = 0; while (a[n1]) n1++; }
    if (n2 < 0) { n2 = 0; while (b[n2]) n2++; }
    int r = 0;
    for (int i = 0; i < n1 && i < n2 && !r; i++) {
        unsigned x = a[i], y = b[i];
        if (ARG(1) & 1) { x = map_case(x, 0x100); y = map_case(y, 0x100); }
        r = (int)x - (int)y;
    }
    W32(EAX, (uint32_t)cmp_result(r ? r : n1 - n2));
}

// ---- process, modules, environment -------------------------------------------------------------
static uint32_t cmdline_a, env_a, env_w;
static void imp_GetCommandLineA(Cpu *c) { if (!cmdline_a) cmdline_a = guest_strdup("\"C:\\PSOBB\\PsoBB.exe\""); W32(EAX, cmdline_a); }
static void imp_GetStartupInfoA(Cpu *c) { memset(G + ARG(0), 0, 68); ST32(ARG(0), 68); }
static void imp_GetVersionExA(Cpu *c) {   // Windows XP SP3
    uint32_t p = ARG(0);
    ST32(p + 4, 5); ST32(p + 8, 1); ST32(p + 12, 2600); ST32(p + 16, 2);
    snprintf(GSTR(p + 20), 128, "Service Pack 3");
    W32(EAX, 1);
}
static void imp_GetEnvironmentStrings(Cpu *c) { if (!env_a) { env_a = guest_alloc(4); } W32(EAX, env_a); }
static void imp_GetEnvironmentStringsW(Cpu *c) { if (!env_w) { env_w = guest_alloc(4); } W32(EAX, env_w); }
static void imp_FreeEnvironmentStrings(Cpu *c) { W32(EAX, 1); }
static void imp_SetEnvironmentVariableA(Cpu *c) { W32(EAX, 1); }

#define MOD_BASE 0x00400000u
// System DLLs are minimal PE images built in guest memory: headers plus an export table whose
// entries point at import slots, so code that walks export tables by hand works as on Windows.
#define SYSMOD_BASE 0x7F000000u
static const char *fake_modules[] = {"KERNEL32.DLL", "USER32.DLL", "GDI32.DLL", "ADVAPI32.DLL", "D3D8.DLL", "DINPUT8.DLL",
                                     "DSOUND.DLL", "WSOCK32.DLL", "WS2_32.DLL", "WINMM.DLL", "IMM32.DLL", "SHELL32.DLL",
                                     "SNMPAPI.DLL", "NTDLL.DLL", "INETMIB1.DLL"};
enum { NMOD = sizeof fake_modules / sizeof *fake_modules, SYSMOD_SIZE = 0x10000 };
static uint8_t sysmod_built[NMOD];
static pthread_mutex_t sysmod_lock = PTHREAD_MUTEX_INITIALIZER;
static int cmp_name(const void *a, const void *b) { return strcmp(strchr(*(char *const *)a, '!') + 1, strchr(*(char *const *)b, '!') + 1); }

static uint32_t sysmod_image(int k) {
    uint32_t b = SYSMOD_BASE + SYSMOD_SIZE * (uint32_t)k;
    pthread_mutex_lock(&sysmod_lock);
    if (!sysmod_built[k]) {
        guest_map(b, SYSMOD_SIZE);
        char prefix[64]; snprintf(prefix, sizeof prefix, "%s!", fake_modules[k]);
        const char *names[600];
        int n = import_known_names(prefix, names, 600);
        qsort(names, (size_t)n, sizeof *names, cmp_name);
        uint32_t pe = b + 0x80, opt = pe + 0x18, ed = b + 0x200;
        ST16(b, 0x5A4D); ST32(b + 0x3C, 0x80);
        ST32(pe, 0x4550); ST16(pe + 4, 0x14C); ST16(pe + 0x14, 0xE0); ST16(pe + 0x16, 0x2102);
        ST16(opt, 0x10B); ST32(opt + 0x1C, b); ST32(opt + 0x20, 0x1000); ST32(opt + 0x24, 0x200);
        ST32(opt + 0x38, SYSMOD_SIZE); ST32(opt + 0x3C, 0x200); ST32(opt + 0x5C, 16);
        uint32_t funcs = ed + 0x28, namep = funcs + 4 * (uint32_t)n, ords = namep + 4 * (uint32_t)n, str = ords + 2 * (uint32_t)n;
        str = (str + 3) & ~3u;
        uint32_t dllname = str;
        str += (uint32_t)strlen(fake_modules[k]) + 1;
        memcpy(GSTR(dllname), fake_modules[k], strlen(fake_modules[k]) + 1);
        for (int i = 0; i < n; i++) {
            const char *fn = strchr(names[i], '!') + 1;
            size_t l = strlen(fn) + 1;
            if (str + l >= b + SYSMOD_SIZE) { n = i; break; }
            memcpy(GSTR(str), fn, l);
            ST32(funcs + 4 * (uint32_t)i, import_slot_addr(names[i]) - b);   // RVA (wraps past the image)
            ST32(namep + 4 * (uint32_t)i, str - b);
            ST16(ords + 2 * (uint32_t)i, (uint16_t)i);
            str += (uint32_t)l;
        }
        ST32(ed + 0x0C, dllname - b); ST32(ed + 0x10, 1); ST32(ed + 0x14, (uint32_t)n); ST32(ed + 0x18, (uint32_t)n);
        ST32(ed + 0x1C, funcs - b); ST32(ed + 0x20, namep - b); ST32(ed + 0x24, ords - b);
        ST32(opt + 0x60, ed - b); ST32(opt + 0x64, str - ed);   // export directory
        sysmod_built[k] = 1;
    }
    pthread_mutex_unlock(&sysmod_lock);
    return b;
}

static uint32_t module_handle(const char *name) {
    char up[128]; int i;
    const char *base = strrchr(name, '\\'); base = base ? base + 1 : name;
    for (i = 0; base[i] && i < 120; i++) up[i] = (char)toupper((unsigned char)base[i]);
    up[i] = 0;
    if (!strchr(up, '.')) strcat(up, ".DLL");
    if (!strcmp(up, "PSOBB.EXE")) return MOD_BASE;
    for (int k = 0; k < NMOD; k++) if (!strcmp(up, fake_modules[k])) return sysmod_image(k);
    return 0;
}
static void imp_GetModuleHandleA(Cpu *c) { W32(EAX, ARG(0) ? module_handle(GSTR(ARG(0))) : MOD_BASE); }
static void imp_LoadLibraryA(Cpu *c) {
    uint32_t h = module_handle(GSTR(ARG(0)));
    fprintf(stderr, "[module] LoadLibrary(%s) -> %08x\n", GSTR(ARG(0)), h);
    if (!h) set_last_error(c, 126);
    W32(EAX, h);
}
static void imp_FreeLibrary(Cpu *c) { W32(EAX, 1); }
static void imp_GetProcAddress(Cpu *c) {
    uint32_t h = ARG(0), k = (h - SYSMOD_BASE) / SYSMOD_SIZE;
    if (h < SYSMOD_BASE || k >= NMOD) { set_last_error(c, 127); W32(EAX, 0); return; }
    char name[200];
    if (ARG(1) < 0x10000) snprintf(name, sizeof name, "%s!#%u", fake_modules[k], ARG(1));
    else snprintf(name, sizeof name, "%s!%s", fake_modules[k], GSTR(ARG(1)));
    int ok = import_is_implemented(name);
    fprintf(stderr, "[module] GetProcAddress(%s)%s\n", name, ok ? "" : " -> NULL (not implemented)");
    if (!ok) { set_last_error(c, 127); W32(EAX, 0); return; }
    W32(EAX, import_slot_addr(name));
}

// Debug hooks (recomp/hooks.txt).
void guest_hook(Cpu *c, uint32_t entry) {
    uint32_t sp = R32(ESP);
    if (entry == 0x8C5C80u) {   // Ephinea: resolve export (module, name-or-ordinal) by walking the export table
        uint32_t m = LD32(sp + 4), nm = LD32(sp + 8);
        uint32_t k = (m - SYSMOD_BASE) / SYSMOD_SIZE;
        fprintf(stderr, "[hook] export lookup %s!%s\n", m >= SYSMOD_BASE && k < NMOD ? fake_modules[k] : "?",
                nm >= 0x10000 ? GSTR(nm) : "#ord");
        return;
    }
    fprintf(stderr, "[hook] %08x\n", entry);
}

static void imp_GetModuleFileNameA(Cpu *c) {
    const char *p = "C:\\PSOBB\\PsoBB.exe"; uint32_t n = (uint32_t)strlen(p);
    if (ARG(2) <= n) n = ARG(2) - 1;
    memcpy(GSTR(ARG(1)), p, n); GSTR(ARG(1))[n] = 0;
    W32(EAX, n);
}
static void imp_GetModuleFileNameW(Cpu *c) {
    const char *p = "C:\\PSOBB\\PsoBB.exe"; uint32_t n = (uint32_t)strlen(p);
    if (ARG(2) <= n) n = ARG(2) - 1;
    for (uint32_t i = 0; i < n; i++) GW(ARG(1))[i] = (uint8_t)p[i];
    GW(ARG(1))[n] = 0;
    W32(EAX, n);
}
static void imp_GetSystemDirectoryA(Cpu *c) {
    const char *p = "C:\\WINDOWS\\system32"; uint32_t n = (uint32_t)strlen(p);
    if (ARG(1) > n) memcpy(GSTR(ARG(0)), p, n + 1);
    W32(EAX, n);
}
static void imp_GetComputerNameA(Cpu *c) { snprintf(GSTR(ARG(0)), 16, "ANDROID"); ST32(ARG(1), 7); W32(EAX, 1); }
static void imp_GetSystemInfo(Cpu *c) {
    uint32_t p = ARG(0); memset(G + p, 0, 36);
    ST32(p + 4, 4096); ST32(p + 8, 0x10000); ST32(p + 12, 0x7FFEFFFF); ST32(p + 16, 0xF);
    ST32(p + 20, 4); ST32(p + 24, 586); ST32(p + 28, 0x10000); ST16(p + 32, 6);
}
static void imp_IsProcessorFeaturePresent(Cpu *c) { uint32_t f = ARG(0); W32(EAX, f == 6 || f == 10 || f == 3 || f == 2); }
static void imp_ExitProcess(Cpu *c) { fprintf(stderr, "[process] ExitProcess(%u)\n", ARG(0)); fflush(NULL); _exit((int)ARG(0)); }
static void imp_TerminateProcess(Cpu *c) {
    if (ARG(0) == 0xFFFFFFFFu) { fprintf(stderr, "[process] TerminateProcess(self, %u)\n", ARG(1)); fflush(NULL); _exit((int)ARG(1)); }
    W32(EAX, 0);
}
static void imp_CreateProcessA(Cpu *c) {
    fprintf(stderr, "[process] CreateProcessA(%s, %s) refused\n", ARG(0) ? GSTR(ARG(0)) : "", ARG(1) ? GSTR(ARG(1)) : "");
    set_last_error(c, 2); W32(EAX, 0);
}
static void imp_GetExitCodeProcess(Cpu *c) { ST32(ARG(1), 0); W32(EAX, 1); }
static void imp_OutputDebugStringA(Cpu *c) { fprintf(stderr, "[debug] %s", GSTR(ARG(0))); }
static uint32_t unhandled_filter;
static void imp_SetUnhandledExceptionFilter(Cpu *c) { uint32_t old = unhandled_filter; unhandled_filter = ARG(0); W32(EAX, old); }
static void imp_UnhandledExceptionFilter(Cpu *c) { fprintf(stderr, "[process] UnhandledExceptionFilter\n"); W32(EAX, 1); }
static void imp_CreatePipe(Cpu *c) { W32(EAX, 0); }
static void imp_PeekNamedPipe(Cpu *c) { W32(EAX, 0); }

const ImportDef kernel_imports[] = {
    {"KERNEL32.DLL!CreateThread", 6, imp_CreateThread},
    {"KERNEL32.DLL!ResumeThread", 1, imp_ResumeThread},
    {"KERNEL32.DLL!ExitThread", 1, imp_ExitThread},
    {"KERNEL32.DLL!TerminateThread", 2, imp_TerminateThread},
    {"KERNEL32.DLL!SetThreadPriority", 2, imp_SetThreadPriority},
    {"KERNEL32.DLL!GetCurrentThreadId", 0, imp_GetCurrentThreadId},
    {"KERNEL32.DLL!GetCurrentProcessId", 0, imp_GetCurrentProcessId},
    {"KERNEL32.DLL!GetCurrentProcess", 0, imp_GetCurrentProcess},
    {"KERNEL32.DLL!WaitForSingleObject", 2, imp_WaitForSingleObject},
    {"KERNEL32.DLL!WaitForMultipleObjects", 4, imp_WaitForMultipleObjects},
    {"KERNEL32.DLL!CreateEventA", 4, imp_CreateEventA},
    {"KERNEL32.DLL!OpenEventA", 3, imp_OpenEventA},
    {"KERNEL32.DLL!SetEvent", 1, imp_SetEvent},
    {"KERNEL32.DLL!ResetEvent", 1, imp_ResetEvent},
    {"KERNEL32.DLL!CreateMutexA", 3, imp_CreateMutexA},
    {"KERNEL32.DLL!OpenMutexA", 3, imp_OpenMutexA},
    {"KERNEL32.DLL!ReleaseMutex", 1, imp_ReleaseMutex},
    {"KERNEL32.DLL!InitializeCriticalSection", 1, imp_InitializeCriticalSection},
    {"KERNEL32.DLL!DeleteCriticalSection", 1, imp_DeleteCriticalSection},
    {"KERNEL32.DLL!InitializeCriticalSectionAndSpinCount", 2, imp_InitializeCriticalSectionAndSpinCount},
    {"KERNEL32.DLL!EnterCriticalSection", 1, imp_EnterCriticalSection},
    {"KERNEL32.DLL!LeaveCriticalSection", 1, imp_LeaveCriticalSection},
    {"KERNEL32.DLL!TlsAlloc", 0, imp_TlsAlloc},
    {"KERNEL32.DLL!TlsFree", 1, imp_TlsFree},
    {"KERNEL32.DLL!TlsGetValue", 1, imp_TlsGetValue},
    {"KERNEL32.DLL!TlsSetValue", 2, imp_TlsSetValue},
    {"KERNEL32.DLL!Sleep", 1, imp_Sleep},
    {"KERNEL32.DLL!SleepEx", 2, imp_SleepEx},
    {"KERNEL32.DLL!GetTickCount", 0, imp_GetTickCount},
    {"WINMM.DLL!timeGetTime", 0, imp_timeGetTime},
    {"WINMM.DLL!timeBeginPeriod", 1, imp_timePeriod},
    {"WINMM.DLL!timeEndPeriod", 1, imp_timePeriod},
    {"KERNEL32.DLL!QueryPerformanceCounter", 1, imp_QueryPerformanceCounter},
    {"KERNEL32.DLL!QueryPerformanceFrequency", 1, imp_QueryPerformanceFrequency},
    {"KERNEL32.DLL!GetLocalTime", 1, imp_GetLocalTime},
    {"KERNEL32.DLL!GetSystemTimeAsFileTime", 1, imp_GetSystemTimeAsFileTime},
    {"KERNEL32.DLL!FileTimeToSystemTime", 2, imp_FileTimeToSystemTime},
    {"KERNEL32.DLL!FileTimeToLocalFileTime", 2, imp_FileTimeToLocalFileTime},
    {"KERNEL32.DLL!GetTimeZoneInformation", 1, imp_GetTimeZoneInformation},
    {"KERNEL32.DLL!GetTimeFormatA", 6, imp_GetTimeFormatA},
    {"KERNEL32.DLL!GetDateFormatA", 6, imp_GetDateFormatA},
    {"KERNEL32.DLL!lstrlenA", 1, imp_lstrlenA},
    {"KERNEL32.DLL!lstrcpyA", 2, imp_lstrcpyA},
    {"KERNEL32.DLL!lstrcatA", 2, imp_lstrcatA},
    {"KERNEL32.DLL!lstrcmpA", 2, imp_lstrcmpA},
    {"KERNEL32.DLL!MultiByteToWideChar", 6, imp_MultiByteToWideChar},
    {"KERNEL32.DLL!WideCharToMultiByte", 8, imp_WideCharToMultiByte},
    {"KERNEL32.DLL!GetACP", 0, imp_GetACP},
    {"KERNEL32.DLL!GetOEMCP", 0, imp_GetOEMCP},
    {"KERNEL32.DLL!IsValidCodePage", 1, imp_IsValidCodePage},
    {"KERNEL32.DLL!GetCPInfo", 2, imp_GetCPInfo},
    {"KERNEL32.DLL!GetUserDefaultLCID", 0, imp_GetUserDefaultLCID},
    {"KERNEL32.DLL!IsValidLocale", 2, imp_IsValidLocale},
    {"KERNEL32.DLL!EnumSystemLocalesA", 2, imp_EnumSystemLocalesA},
    {"KERNEL32.DLL!GetLocaleInfoA", 4, imp_GetLocaleInfoA},
    {"KERNEL32.DLL!GetLocaleInfoW", 4, imp_GetLocaleInfoW},
    {"KERNEL32.DLL!GetStringTypeA", 5, imp_GetStringTypeA},
    {"KERNEL32.DLL!GetStringTypeW", 4, imp_GetStringTypeW},
    {"KERNEL32.DLL!LCMapStringA", 6, imp_LCMapStringA},
    {"KERNEL32.DLL!LCMapStringW", 6, imp_LCMapStringW},
    {"KERNEL32.DLL!CompareStringA", 6, imp_CompareStringA},
    {"KERNEL32.DLL!CompareStringW", 6, imp_CompareStringW},
    {"KERNEL32.DLL!GetCommandLineA", 0, imp_GetCommandLineA},
    {"KERNEL32.DLL!GetStartupInfoA", 1, imp_GetStartupInfoA},
    {"KERNEL32.DLL!GetVersionExA", 1, imp_GetVersionExA},
    {"KERNEL32.DLL!GetEnvironmentStrings", 0, imp_GetEnvironmentStrings},
    {"KERNEL32.DLL!GetEnvironmentStringsW", 0, imp_GetEnvironmentStringsW},
    {"KERNEL32.DLL!FreeEnvironmentStringsA", 1, imp_FreeEnvironmentStrings},
    {"KERNEL32.DLL!FreeEnvironmentStringsW", 1, imp_FreeEnvironmentStrings},
    {"KERNEL32.DLL!SetEnvironmentVariableA", 2, imp_SetEnvironmentVariableA},
    {"KERNEL32.DLL!GetModuleHandleA", 1, imp_GetModuleHandleA},
    {"KERNEL32.DLL!LoadLibraryA", 1, imp_LoadLibraryA},
    {"KERNEL32.DLL!LoadLibraryExA", 3, imp_LoadLibraryA},
    {"KERNEL32.DLL!FreeLibrary", 1, imp_FreeLibrary},
    {"KERNEL32.DLL!GetProcAddress", 2, imp_GetProcAddress},
    {"KERNEL32.DLL!GetModuleFileNameA", 3, imp_GetModuleFileNameA},
    {"KERNEL32.DLL!GetModuleFileNameW", 3, imp_GetModuleFileNameW},
    {"KERNEL32.DLL!GetSystemDirectoryA", 2, imp_GetSystemDirectoryA},
    {"KERNEL32.DLL!GetComputerNameA", 2, imp_GetComputerNameA},
    {"KERNEL32.DLL!GetSystemInfo", 1, imp_GetSystemInfo},
    {"KERNEL32.DLL!IsProcessorFeaturePresent", 1, imp_IsProcessorFeaturePresent},
    {"KERNEL32.DLL!ExitProcess", 1, imp_ExitProcess},
    {"KERNEL32.DLL!TerminateProcess", 2, imp_TerminateProcess},
    {"KERNEL32.DLL!CreateProcessA", 10, imp_CreateProcessA},
    {"KERNEL32.DLL!GetExitCodeProcess", 2, imp_GetExitCodeProcess},
    {"KERNEL32.DLL!OutputDebugStringA", 1, imp_OutputDebugStringA},
    {"KERNEL32.DLL!SetUnhandledExceptionFilter", 1, imp_SetUnhandledExceptionFilter},
    {"KERNEL32.DLL!UnhandledExceptionFilter", 1, imp_UnhandledExceptionFilter},
    {"KERNEL32.DLL!CreatePipe", 4, imp_CreatePipe},
    {"KERNEL32.DLL!PeekNamedPipe", 6, imp_PeekNamedPipe},
    {0, 0, 0},
};
