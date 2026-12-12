// Win32 structured exception handling for recompiled guest code: a TEB per guest thread,
// exception dispatch through the fs:[0] registration chain (as ntdll's RtlDispatchException
// does on x86), RtlUnwind, and resuming into __except blocks.
#include "recomp.h"
#include "imports.h"
#include <stdio.h>
#include <stdlib.h>

int guest_map(uint32_t addr, uint32_t size);

enum { TEB_BASE = 0x7FFD0000, PEB_ADDR = 0x7FFDF000, CHAIN_END = 0xFFFFFFFFu };
enum { EXC_NONCONTINUABLE = 1, EXC_UNWINDING = 2, EXC_EXIT_UNWIND = 4 };
enum { ER_CODE = 0, ER_FLAGS = 4, ER_RECORD = 8, ER_ADDRESS = 0xC, ER_NPARAMS = 0x10, ER_INFO = 0x14, ER_SIZE = 0x50 };
enum { CX_FLAGS = 0, CX_EDI = 0x9C, CX_ESI = 0xA0, CX_EBX = 0xA4, CX_EDX = 0xA8, CX_ECX = 0xAC, CX_EAX = 0xB0,
       CX_EBP = 0xB4, CX_EIP = 0xB8, CX_CS = 0xBC, CX_EFLAGS = 0xC0, CX_ESP = 0xC4, CX_SS = 0xC8, CX_SIZE = 0x2CC };

// One TEB per guest thread: fs:[0] = SEH chain, [4] stack base, [8] stack limit, [0x18] self, [0x30] PEB.
void guest_thread_init(Cpu *c, int index, uint32_t stack_top, uint32_t stack_size) {
    uint32_t teb = TEB_BASE + (uint32_t)index * 0x1000;
    static int peb_done;
    if (!peb_done) { guest_map(PEB_ADDR, 0x1000); peb_done = 1; }
    guest_map(teb, 0x1000);
    memset(G + teb, 0, 0x1000);
    ST32(teb + 0x00, CHAIN_END);
    ST32(teb + 0x04, stack_top);
    ST32(teb + 0x08, stack_top - stack_size);
    ST32(teb + 0x18, teb);
    ST32(teb + 0x24, (uint32_t)index + 1);   // thread id
    ST32(teb + 0x30, PEB_ADDR);
    W32(FS_BASE, teb);
    W16(FPU_CW, 0x027F);
    c->frames = NULL;
}

static uint32_t teb(Cpu *c) { return R32(FS_BASE); }

// Call a guest function with cdecl/stdcall arguments, below the current stack pointer.
// Restores ESP afterwards (so both conventions work) and returns EAX.
static uint32_t call_guest_fn(Cpu *c, uint32_t fn, uint32_t sp, int n, const uint32_t *args) {
    uint32_t saved_esp = R32(ESP), saved_ebp = R32(EBP), saved_ebx = R32(EBX), saved_esi = R32(ESI), saved_edi = R32(EDI);
    sp &= ~3u;
    for (int i = n - 1; i >= 0; i--) { sp -= 4; ST32(sp, args[i]); }
    sp -= 4; ST32(sp, 0xFFFF0000u);              // return address (never used: C returns)
    W32(ESP, sp);
    guest_call(c, fn);
    uint32_t r = R32(EAX);
    W32(ESP, saved_esp); W32(EBP, saved_ebp); W32(EBX, saved_ebx); W32(ESI, saved_esi); W32(EDI, saved_edi);
    return r;
}

static void save_context(Cpu *c, uint32_t ctx, uint32_t eip) {
    memset(G + ctx, 0, CX_SIZE);
    ST32(ctx + CX_FLAGS, 0x10007);              // CONTEXT_FULL
    ST32(ctx + CX_EAX, R32(EAX)); ST32(ctx + CX_ECX, R32(ECX)); ST32(ctx + CX_EDX, R32(EDX));
    ST32(ctx + CX_EBX, R32(EBX)); ST32(ctx + CX_ESI, R32(ESI)); ST32(ctx + CX_EDI, R32(EDI));
    ST32(ctx + CX_EBP, R32(EBP)); ST32(ctx + CX_ESP, R32(ESP)); ST32(ctx + CX_EIP, eip);
    ST32(ctx + CX_EFLAGS, 0x202); ST32(ctx + CX_CS, 0x1B); ST32(ctx + CX_SS, 0x23);
}

static const char *code_name(uint32_t code) {
    switch (code) {
    case 0xC0000005: return "access violation";
    case 0x80000003: return "breakpoint";
    case 0xC000001D: return "illegal instruction";
    case 0xC0000094: return "integer divide by zero";
    default: return "exception";
    }
}

// Raise a guest exception at guest address eip. Never returns if a handler takes it.
int seh_trace;
void seh_raise(Cpu *c, uint32_t code, uint32_t eip, int nparams, const uint32_t *params) {
    if (seh_trace) fprintf(stderr, "seh: raise %08x at %08x esp %08x ret %08x chain %08x\n", code, eip, R32(ESP), LD32(R32(ESP)), LD32(teb(c)));
    uint32_t sp = (R32(ESP) - 0x100) & ~0xFu;
    uint32_t ctx = sp - CX_SIZE - 0x10 & ~0xFu, rec = ctx - ER_SIZE, dctx = rec - 8;
    save_context(c, ctx, eip);
    memset(G + rec, 0, ER_SIZE);
    ST32(rec + ER_CODE, code); ST32(rec + ER_ADDRESS, eip); ST32(rec + ER_NPARAMS, (uint32_t)nparams);
    for (int i = 0; i < nparams && i < 15; i++) ST32(rec + ER_INFO + 4 * i, params[i]);
    ST32(dctx, 0);
    uint32_t lo = LD32(teb(c) + 8), hi = LD32(teb(c) + 4);
    for (uint32_t frame = LD32(teb(c)); frame != CHAIN_END; frame = LD32(frame)) {
        if (frame < lo || frame + 8 > hi || (frame & 3)) {
            fprintf(stderr, "seh: bad registration record %08x (stack %08x-%08x)\n", frame, lo, hi);
            break;
        }
        uint32_t handler = LD32(frame + 4);
        uint32_t args[4] = {rec, frame, ctx, dctx};
        uint32_t disp = call_guest_fn(c, handler, dctx, 4, args);
        if (disp == 0) {                            // ExceptionContinueExecution
            W32(EAX, LD32(ctx + CX_EAX)); W32(ECX, LD32(ctx + CX_ECX)); W32(EDX, LD32(ctx + CX_EDX));
            W32(EBX, LD32(ctx + CX_EBX)); W32(ESI, LD32(ctx + CX_ESI)); W32(EDI, LD32(ctx + CX_EDI));
            W32(EBP, LD32(ctx + CX_EBP)); W32(ESP, LD32(ctx + CX_ESP));
            uint32_t to = LD32(ctx + CX_EIP);
            guest_call(c, to);                      // only works if `to` is a resume point
            fprintf(stderr, "seh: cannot continue execution at %08x\n", to);
            abort();
        }
        // 1 = ContinueSearch; 2/3 (nested / collided) are treated the same
    }
    fprintf(stderr, "unhandled guest %s %08x at %08x (esp %08x)\n", code_name(code), code, eip, R32(ESP));
    abort();
}

// kernel32!RtlUnwind(TargetFrame, TargetIp, ExceptionRecord, ReturnValue), stdcall.
// Calls each registered handler above TargetFrame with EXCEPTION_UNWINDING and unlinks it.
static void imp_RtlUnwind(Cpu *c) {
    uint32_t target = ARG(0), rec_in = ARG(2), retval = ARG(3);
    uint32_t sp = (R32(ESP) - 0x100) & ~0xFu;
    uint32_t ctx = sp - CX_SIZE - 0x10 & ~0xFu, rec = ctx - ER_SIZE, dctx = rec - 8;
    save_context(c, ctx, 0);
    if (rec_in) memcpy(G + rec, G + rec_in, ER_SIZE);
    else { memset(G + rec, 0, ER_SIZE); ST32(rec + ER_CODE, 0xC0000027); }   // STATUS_UNWIND
    ST32(rec + ER_FLAGS, LD32(rec + ER_FLAGS) | EXC_UNWINDING | (target ? 0 : EXC_EXIT_UNWIND));
    ST32(dctx, 0);
    uint32_t frame = LD32(teb(c));
    while (frame != CHAIN_END && frame != target) {
        uint32_t args[4] = {rec, frame, ctx, dctx};
        call_guest_fn(c, LD32(frame + 4), dctx, 4, args);
        frame = LD32(frame);
        ST32(teb(c), frame);
    }
    W32(EAX, retval);
}

void guest_bad_resume(Cpu *c, uint32_t target) {
    fprintf(stderr, "seh: resumed frame has no block at %08x\n", target);
    abort();
}

// Jump into the __except block at `target`: unwind host frames to the innermost active C frame
// of its owner function. Returns 0 if `target` is not a resume point.
int seh_try_resume(Cpu *c, uint32_t target) {
    uint32_t owner = 0;
    for (const ResumePoint *r = resume_table; r->addr; r++)
        if (r->addr == target) { owner = r->owner; break; }
    if (!owner) return 0;
    for (ResumeFrame *f = c->frames; f; f = f->prev)
        if (f->fn == owner) {
            f->target = target;
            c->frames = f;
            _longjmp(f->jb, 1);
        }
    fprintf(stderr, "seh: no active frame of %08x for __except block %08x\n", owner, target);
    abort();
}

const ImportDef seh_imports[] = {
    {"KERNEL32.DLL!RtlUnwind", 4, imp_RtlUnwind},
    {0, 0, 0},
};
