/* Included in the native CPU translation unit. C99, no CPU emulation. */
#include <unistd.h>
extern int36 *p10_Memory;
static FILE *p10batch_output;
#define printf(...) fprintf(p10batch_output, __VA_ARGS__)
#include "p10run-batch-v1.h"
#undef printf

static int ks_batch_deposit(void *ctx, unsigned long a, uint64_t w)
{
    (void)ctx;
    if (a < 020 || a > 0777777) return 0;
    p10_Memory[a] = SXT36((int36)w);
    return 1;
}
static int ks_batch_examine(void *ctx, unsigned long a, uint64_t *w)
{
    (void)ctx;
    if (a > 0777777) return 0;
    *w = (uint64_t)(a < 020 ? curAC[a] : p10_Memory[a]) &
         ((UINT64_C(1) << 36) - 1);
    return 1;
}
static const char *ks_batch_execute(void *ctx, unsigned long entry,
    unsigned long budget, unsigned long *pc, unsigned long *cycles)
{
    int status;
    (void)ctx;
    PC = entry;
    p10batch_budget = budget;
    p10batch_cycles = 0;
    p10batch_reason = NULL;
    status = p10_Go(NULL);
    if (!p10batch_reason) p10batch_reason = "ERROR";
    (void)status;
    *pc = !strcmp(p10batch_reason, "LOW_CORE") ? 020 : (PC & 0777777);
    *cycles = p10batch_cycles;
    return p10batch_reason;
}
int p10batch_main(const char *request)
{
    P10_CPU cpu = {0};
    int result, fd;
    static const struct p10batch_ops ops = {
        ks_batch_deposit, ks_batch_execute, ks_batch_examine
    };
    /* Native diagnostics, including legacy device messages, go to stderr. */
    fflush(stdout);
    fd = dup(STDOUT_FILENO);
    if (fd < 0 || !(p10batch_output = fdopen(fd, "w")) ||
        dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 125;
    p10batch_active = 1;
    cpu.cnfFlags = CNF_KS10;
    p10_InitMemory(01000000);
    if (!p10_Memory) return 125;
    p10_Initialize(&cpu);
    p10_ResetCPU();
    result = p10batch_run(request, NULL, &ops);
    if (fclose(p10batch_output) == EOF) result = 125;
    p10_ReleaseMemory();
    return result;
}
