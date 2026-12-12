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
