/* KL10 section-zero adapter, included by klh10.c in a temporary build copy. */
#ifndef P10RUN_KN10_KL_BATCH_V1_H
#define P10RUN_KN10_KL_BATCH_V1_H
#include <stdint.h>
#include <unistd.h>

#if !KLH10_CPU_KL || !KLH10_EXTADR
#error This adapter requires an extended KL10 build
#endif

/* Keep all legacy CPU diagnostics off the protocol stream. */
static FILE *p10kl_output;
#define printf(...) fprintf(p10kl_output, __VA_ARGS__)
#include "p10run-batch-v1.h"
#undef printf

static int p10kl_deposit(void *ctx, unsigned long addr, uint64_t word)
{
    (void)ctx;
    if (addr > 0777777UL)
        return 0;
    LRHSET(cpu.physmem[addr], (unsigned long)(word >> 18),
           (unsigned long)(word & 0777777));
    return 1;
}

static int p10kl_examine(void *ctx, unsigned long addr, uint64_t *word)
{
    w10_t w;
    (void)ctx;
    if (addr > 0777777UL)
        return 0;
    w = addr < 020 ? ac_get(addr) : cpu.physmem[addr];
    *word = ((uint64_t)LHGET(w) << 18) | RHGET(w);
    return 1;
}

static const char *p10kl_execute(void *ctx, unsigned long entry,
                               unsigned long budget, unsigned long *pc,
                               unsigned long *count)
{
    const char *reason = "STEP_LIMIT";
    (void)ctx;
    extern void p10kl_perf_start(void);
    extern void p10kl_perf_finish(const char *, unsigned long);
    p10kl_perf_start();
    PC_SET30(entry);
    *count = 0;
    /* The native FE supports N-step execution and a PC breakpoint.
     * Keep its instruction counter and trap handling, avoiding a host
     * clock suspend/resume and two setjmps for every guest instruction. */
    cpu.mr_bkpt = 020;
    while (*count < budget) {
        unsigned long remaining = budget - *count;
        int nsteps = remaining > INT_MAX ? INT_MAX : (int)remaining;
        int stop;
        if (PC_30 > 0777777UL) {
            reason = "ERROR";
            break;
        }
        if (PC_30 == 020) {
            reason = "LOW_CORE";
            break;
        }
        cpu.mr_1step = nsteps;
        cpu.mr_running = TRUE;
        stop = apr_run();
        cpu.mr_running = FALSE;
        clk_suspend();
        if (cpu.mr_1step < 0 || cpu.mr_1step > nsteps) {
            reason = "ERROR";
            break;
        }
        *count += (unsigned long)(nsteps - cpu.mr_1step);
        /* A program HALT exits through apr_halt before the creep loop
         * decrements mr_1step. Count that instruction, as in single-step. */
        if (stop == HALT_PROG) {
            if (cpu.mr_1step)
                ++*count;
            reason = "HALT";
            break;
        }
        if (PC_30 == 020 && (stop == HALT_BKPT || stop == HALT_STEP)) {
            reason = "LOW_CORE";
            break;
        }
        if (stop != HALT_STEP || cpu.mr_1step) {
            if (stop != HALT_BKPT && cpu.mr_1step)
                ++*count;
            fprintf(stderr, "p10run KL10: apr_run stop %d\n", stop);
            reason = "ERROR";
            break;
        }
    }
    cpu.mr_bkpt = 0;
    cpu.mr_1step = 0;
    p10kl_perf_finish(reason, *count);
    *pc = PC_30;
    return reason;
}

static int p10kl_batch(const char *request)
{
    int result, fd;
    const struct p10batch_ops ops = {
        p10kl_deposit, p10kl_execute, p10kl_examine
    };
    fd = dup(STDOUT_FILENO);
    if (fd < 0)
        return 125;
    p10kl_output = fdopen(fd, "w");
    if (!p10kl_output) {
        close(fd);
        return 125;
    }
    if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
        fclose(p10kl_output);
        return 125;
    }
    os_init();
    memset(&cpu, 0, sizeof(cpu));
    cpu.physmem = calloc(01000000UL, sizeof(w10_t));
    if (!cpu.physmem) {
        fprintf(stderr, "p10run KL10: cannot allocate memory\n");
        fclose(p10kl_output);
        return 125;
    }
    op_init();
#if KLH10_SYS_T10 || KLH10_SYS_T20
    {
        extern void inexts_init(void);
        inexts_init();
    }
#endif
    apr_init();
    cpu.mr_exsafe = 2;
    result = p10batch_run(request, NULL, &ops);
    if (fclose(p10kl_output) == EOF)
        result = 125;
    free(cpu.physmem);
    cpu.physmem = NULL;
    return result;
}
#endif
