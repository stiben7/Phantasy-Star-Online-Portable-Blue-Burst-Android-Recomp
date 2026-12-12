// Host implementations of the Win32 functions PsoBB.exe imports.
#pragma once
#include "recomp.h"

typedef void (*HostFn)(Cpu *c);
// name is "DLL!Function" with the DLL name upper-cased. nargs is the stdcall argument count
// (the runtime pops them). fn == NULL means "not implemented yet: return 0 and log once".
typedef struct ImportDef { const char *name; int nargs; HostFn fn; } ImportDef;

#define ARG(i) LD32(R32(ESP) + 4 + 4 * (i))   // valid inside a HostFn: [ESP] is the return address

#define IMPORT_BASE 0xFE000000u                 // IAT slot i holds IMPORT_BASE + 16 * i
void seh_raise(Cpu *c, uint32_t code, uint32_t eip, int nparams, const uint32_t *params);
int seh_try_resume(Cpu *c, uint32_t target);
void guest_thread_init(Cpu *c, int index, uint32_t stack_top, uint32_t stack_size);
extern uint32_t guest_image_base, guest_image_size;
uint32_t import_slot_addr(const char *name);
const char *import_name(uint32_t addr);
#define GSTR(a) ((char *)G + (uint32_t)(a))
#define GW(a) ((uint16_t *)(G + (uint32_t)(a)))
// guest heap (win32_mem.c)
uint32_t guest_alloc(uint32_t size);
void guest_free(uint32_t p);
uint32_t guest_strdup(const char *s);
uint32_t virtual_alloc(uint32_t addr, uint32_t size);
int import_is_implemented(const char *name);
int import_known_names(const char *prefix, const char **out, int max);
// Call guest code fn(args...) on the current thread's stack below sp; returns EAX.
uint32_t call_guest_fn(Cpu *c, uint32_t fn, uint32_t sp, int n, const uint32_t *args);
uint32_t import_slot_define(const char *name, int nargs, HostFn fn);
