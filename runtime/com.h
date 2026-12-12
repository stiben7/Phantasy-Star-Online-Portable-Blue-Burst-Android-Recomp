// Guest-visible COM objects implemented on the host.
// A guest object is {vtable, magic, host index}; methods are stdcall slots (this is ARG(0)).
#pragma once
#include "imports.h"

typedef struct { const char *name; int nargs; HostFn fn; } ComMethod;   // nargs includes `this`
typedef struct { const char *iface; int n; const ComMethod *m; uint32_t vtbl; } ComClass;

uint32_t com_new(ComClass *cls, void *host);   // guest address of a new object
void *com_host(uint32_t obj);                  // host data (NULL if not a host COM object)
void com_free(uint32_t obj);
ComClass *com_class(uint32_t obj);

#define S_OK 0u
#define E_NOTIMPL 0x80004001u
#define E_NOINTERFACE 0x80004002u
#define E_FAIL 0x80004005u
#define E_OUTOFMEMORY 0x8007000Eu
