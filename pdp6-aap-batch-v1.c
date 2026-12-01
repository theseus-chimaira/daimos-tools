/* Standalone C99 host adapter; the CPU and memory bus are AAP's simulator. */
#include "pdp6.h"
#include "p10run-batch-v1.h"

static int batch_pulse(Apr *, Pulse *);
#include "apr-batch-core-v1.c"

FILE *debugfp;
int dotrace;
Channel *rtcchan;
static unsigned long used, limit, pulse_count;
static const char *stop_reason;
static int active, program_halt;
static unsigned long stopped_pc;

void trace(char *fmt, ...) { (void)fmt; }
void debug(char *fmt, ...) { (void)fmt; }
void err(char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(125);
}
void addtask(Task t) { (void)t; }

/* Called before each pulse, including pulses sharing a simulated timestamp.
 * Refusing a pulse leaves it queued and commits prior simultaneous writes. */
static int batch_pulse(Apr *apr, Pulse *p)
{
    if (!active)
        return 1;
    if (stop_reason)
        return 0;
    if (p == &it0 || p == &xct_t0) {
        /* Match p10run's low-core break and also guard AC execution. */
        if ((p == &it0 && apr->pc <= 020) ||
            (p == &xct_t0 && apr->ma <= 020)) {
            stopped_pc = p == &it0 ? apr->pc : apr->ma;
            stop_reason = stopped_pc == 020 ? "LOW_CORE" : "ERROR";
            return 0;
        }
        if (used == limit) {
            stop_reason = "STEP_LIMIT";
            return 0;
        }
        ++used;
        pulse_count = 0;
    }
    /* A fixed per-boundary ceiling bounds indirect chains, BLT, and stalled
     * microcode independently of wall time; these are errors, never HALTs. */
    if (++pulse_count > 1000000UL) {
        stop_reason = "ERROR";
        fprintf(stderr, "AAP batch: internal pulse limit reached\n");
        return 0;
    }
    /* Observe precisely the CPU's HALT condition, not panel instruction stop. */
    if (p == &et0a && apr->ir_jrst && (apr->ir & H10) && !apr->ex_user)
        program_halt = 1;
    if (p == &st7 && program_halt) {
        stop_reason = "HALT";
        return 0;
    }
    return 1;
}

static int deposit(void *ctx, unsigned long a, uint64_t w)
{
    word *m = getmemref(&((Apr *)ctx)->membus, (hword)a, 1, NULL);
    if (!m || a > 0777777UL)
        return 0;
    *m = w;
    return 1;
}

static int examine(void *ctx, unsigned long a, uint64_t *w)
{
    word *m = getmemref(&((Apr *)ctx)->membus, (hword)a, 1, NULL);
    if (!m || a > 0777777UL)
        return 0;
    *w = *m;
    return 1;
}

static const char *execute(void *ctx, unsigned long entry, unsigned long budget,
                           unsigned long *pc, unsigned long *count)
{
    Apr *apr = ctx;
    used = pulse_count = 0;
    limit = budget;
    stop_reason = NULL;
    program_halt = 0;
    stopped_pc = ULONG_MAX;
    apr->pc = (hword)entry;
    apr->run = 1;
    pulse(apr, &it0, 1);
    active = 1;
    while (!stop_reason && apr->pulse)
        aprcycle(apr);
    active = 0;
    if (!stop_reason) {
        fprintf(stderr, "AAP batch: pulse queue empty without program HALT\n");
        stop_reason = "ERROR";
    }
    *pc = stopped_pc == ULONG_MAX ? apr->pc : stopped_pc;
    *count = used;
    return stop_reason;
}

int threadmain(int argc, char **argv)
{
    Apr *apr;
    Mem *core, *fast;
    unsigned int startup = 0;
    const struct p10batch_ops ops = { deposit, execute, examine };
    if (argc != 2) {
        fprintf(stderr, "usage: %s <request-path>\n", argv[0]);
        return 125;
    }
    debugfp = stderr;
    rtcchan = chancreate(sizeof(RtcMsg), 20);
    apr = (Apr *)makeapr(0, NULL);
    core = makecoremem("/dev/null", 01000000);
    fast = makefastmem(0);
    core->poweron(core);
    fast->poweron(fast);
    attachmem(core, 0, &apr->membus, 0);
    attachmem(fast, 0, &apr->membus, -1);
    apr_set_power(apr, 1);
    aprcycle(apr);
    while (apr->pulse && ++startup < 10000)
        aprcycle(apr);
    if (apr->pulse)
        err("AAP batch: power clear did not settle");
    return p10batch_run(argv[1], apr, &ops);
}
