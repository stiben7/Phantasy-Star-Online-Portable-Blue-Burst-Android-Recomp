// Host crash reporter: on SIGSEGV/SIGBUS/SIGILL/SIGFPE print the guest address (if the fault is
// inside guest memory) and the recompiled function that was executing.
#define _GNU_SOURCE
#include "recomp.h"
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>
#include <unistd.h>

static void on_crash(int sig, siginfo_t *si, void *uc_) {
    ucontext_t *uc = uc_;
    uintptr_t pc = uc->uc_mcontext.pc, lr = uc->uc_mcontext.regs[30];
    uintptr_t a = (uintptr_t)si->si_addr;
    Dl_info d1 = {0}, d2 = {0};
    dladdr((void *)pc, &d1); dladdr((void *)lr, &d2);
    fprintf(stderr, "\n*** signal %d at host pc %p (%s+%#lx), caller %s+%#lx\n", sig, (void *)pc,
            d1.dli_sname ? d1.dli_sname : "?", (unsigned long)(pc - (uintptr_t)d1.dli_saddr),
            d2.dli_sname ? d2.dli_sname : "?", (unsigned long)(lr - (uintptr_t)d2.dli_saddr));
    if (a >= (uintptr_t)G && a < (uintptr_t)G + (1ull << 32))
        fprintf(stderr, "*** guest address %08lx\n", (unsigned long)(a - (uintptr_t)G));
    else fprintf(stderr, "*** host address %p\n", (void *)a);
    usleep(300000);   // let the platform log thread drain stderr
    _exit(128 + sig);
}

__attribute__((constructor)) static void install(void) {
    static uint8_t altstack[65536];
    stack_t ss = {.ss_sp = altstack, .ss_size = sizeof altstack};
    sigaltstack(&ss, NULL);
    struct sigaction sa = {0};
    sa.sa_sigaction = on_crash; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL); sigaction(SIGFPE, &sa, NULL);
}
