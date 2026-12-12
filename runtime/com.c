#include "com.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define COM_MAGIC 0xC0C0A5A5u
enum { MAX_OBJS = 1 << 16 };
static struct { void *host; ComClass *cls; uint32_t guest; } objs[MAX_OBJS];
static int free_list[MAX_OBJS], nfree, next_obj = 1;
static pthread_mutex_t com_lock = PTHREAD_MUTEX_INITIALIZER;

static void build_vtbl(ComClass *cls) {
    uint32_t v = guest_alloc(4 * (uint32_t)cls->n);
    for (int i = 0; i < cls->n; i++) {
        char name[160];
        snprintf(name, sizeof name, "%s::%s", cls->iface, cls->m[i].name);
        ST32(v + 4 * (uint32_t)i, import_slot_define(name, cls->m[i].nargs, cls->m[i].fn));
    }
    cls->vtbl = v;
}

uint32_t com_new(ComClass *cls, void *host) {
    pthread_mutex_lock(&com_lock);
    if (!cls->vtbl) build_vtbl(cls);
    int i = nfree ? free_list[--nfree] : next_obj++;
    if (i >= MAX_OBJS) { fprintf(stderr, "com: out of objects\n"); abort(); }
    uint32_t g = guest_alloc(16);
    ST32(g, cls->vtbl); ST32(g + 4, COM_MAGIC); ST32(g + 8, (uint32_t)i);
    objs[i].host = host; objs[i].cls = cls; objs[i].guest = g;
    pthread_mutex_unlock(&com_lock);
    return g;
}

static int com_index(uint32_t obj) {
    if (!obj || LD32(obj + 4) != COM_MAGIC) return -1;
    uint32_t i = LD32(obj + 8);
    return i < MAX_OBJS && objs[i].guest == obj ? (int)i : -1;
}
void *com_host(uint32_t obj) { int i = com_index(obj); return i < 0 ? NULL : objs[i].host; }
ComClass *com_class(uint32_t obj) { int i = com_index(obj); return i < 0 ? NULL : objs[i].cls; }

void com_free(uint32_t obj) {
    pthread_mutex_lock(&com_lock);
    int i = com_index(obj);
    if (i >= 0) {
        objs[i].host = NULL; objs[i].guest = 0;
        ST32(obj + 4, 0);
        guest_free(obj);
        free_list[nfree++] = i;
    }
    pthread_mutex_unlock(&com_lock);
}
