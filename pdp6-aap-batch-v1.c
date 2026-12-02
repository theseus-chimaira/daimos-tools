/* Standalone C99 host adapter; the CPU and memory bus are AAP's simulator. */
#include "pdp6.h"
#include "p10run-batch-v1.h"

static int batch_pulse(Apr *, Pulse *);
#include "apr-batch-core-v1.c"

FILE *debugfp;
int dotrace;
Channel *rtcchan;
static unsigned long used, limit, pulse_count, blt_words;
static const char *stop_reason;
static int active, program_halt;
static unsigned long stopped_pc;

/* Optional bounded-memory accounting of complete outer IT0 intervals.
 * Scheduler delays are logical units, not calibrated physical time.
 * XCT and continuation pulses belong to their outer instruction.
 * Allocate only for an explicitly requested profile. */
struct perf_bucket {
    uint64_t count, ticks;
};
struct perf_profile {
    uint64_t start, intervals, ticks;
    struct perf_bucket opcode[512];
    /* Fast/core x read/write/read-modify-write request pulses.
     * Pending counts are committed only at the next outer IT0. */
    uint64_t memory[6], pending_memory[6];
    int started, op, invalid, extended;
    /* Optional standard C ABI stack high-water at instruction boundaries. */
    unsigned int stack_entry, stack_base, stack_capacity, stack_peak;
    int stack_profile, stack_state;
};
static struct perf_profile *perf;
static const char *perf_model = P10PERF_MODEL_ID;

/* Only recognize the testkit's MOVEI 17,base-1 / HRLI 17,-size
 * startup. Never invent a stack baseline for arbitrary assembly. */
static void perf_stack_init(Apr *apr, unsigned long entry)
{
    struct perf_profile *q = perf;
    word *first, *second;
    if (entry >= 0777777UL)
        return;
    first = getmemref(&apr->membus, (hword)entry, 1, NULL);
    second = getmemref(&apr->membus, (hword)(entry + 1), 1, NULL);
    if (!first || !second ||
        (*first >> 18) != ((0201U << 9) | (017U << 5)) ||
        (*second >> 18) != ((0505U << 9) | (017U << 5)))
        return;
    q->stack_entry = (unsigned int)entry;
    q->stack_base = (unsigned int)(*first & 0777777);
    q->stack_capacity = 01000000U - (unsigned int)(*second & 0777777);
    if (q->stack_base < 020 || q->stack_capacity > 0400000U ||
        q->stack_base + q->stack_capacity > 0777777U)
        return;
    q->stack_state = 1;
}

static void perf_stack_sample(Apr *apr, Pulse *p)
{
    struct perf_profile *q = perf;
    word sp;
    unsigned int top, depth, count;
    if (q->stack_state <= 0 || (p != &it0 && p != &xct_t0))
        return;
    sp = *getmemref(&apr->membus, 017, 1, NULL);
    top = (unsigned int)(sp & 0777777);
    count = (unsigned int)(sp >> 18);
    if (q->stack_state == 1) {
        if (q->intervals < 2)
            return;
        if (p != &it0 || q->intervals != 2 ||
            apr->pc != q->stack_entry + 2 || top != q->stack_base) {
            q->stack_state = -1;
            return;
        }
        q->stack_state = 2;
    }
    if (top < q->stack_base || top - q->stack_base > q->stack_capacity) {
        q->stack_state = -1;
        return;
    }
    depth = top - q->stack_base;
    if (count != ((depth - q->stack_capacity) & 0777777U)) {
        q->stack_state = -1;
        return;
    }
    if (depth > q->stack_peak)
        q->stack_peak = depth;
}

static void perf_pulse(Apr *apr, Pulse *p)
{
    struct perf_profile *q = perf;
    /* The observer runs before dispatch; use the core's event timestamp. */
    uint64_t delay = (uint64_t)apr->pulse->t;
    uint64_t now = apr->pulse_clock + delay;
    if (apr->pulse->t < 0 || now < apr->pulse_clock) {
        q->invalid = 1;
        return;
    }
    if (p == &iat0 || apr->pi_cyc)
        q->invalid = 1;
    if (p == &it0) {
        if (q->started) {
            uint64_t ticks = now - q->start;
            if (q->op < 0 || !ticks) {
                q->invalid = 1;
            } else {
                ++q->intervals;
                q->ticks += ticks;
                ++q->opcode[q->op].count;
                q->opcode[q->op].ticks += ticks;
                if (q->extended) {
                    unsigned int i;
                    for (i = 0; i < 6; ++i)
                        q->memory[i] += q->pending_memory[i];
                }
            }
        }
        q->started = 1;
        q->start = now;
        q->op = -1;
        if (q->extended)
            memset(q->pending_memory, 0, sizeof(q->pending_memory));
    }
    if (q->stack_profile)
        perf_stack_sample(apr, p);
    if (q->extended && p == &mc_rq_1) {
        unsigned int mode = apr->mc_rd ? (apr->mc_wr ? 2 : 0) : 1;
        unsigned int bank = (apr->membus.c12 & MEMBUS_MA_FMC_SEL1) ? 0 : 3;
        if (!q->started || (!apr->mc_rd && !apr->mc_wr))
            q->invalid = 1;
        else
            ++q->pending_memory[bank + mode];
    }
    if (p == &et0a) {
        if (apr->ex_ir_uuo || !q->started)
            q->invalid = 1;
        if (q->op < 0)
            q->op = apr->inst & 0777;
    }
}

static void perf_finish(const char *reason)
{
    unsigned int i;
    struct perf_profile *q = perf;
    if (q->invalid || strcmp(reason, "HALT") || q->op < 0) {
        fprintf(stderr, "P10PERF_INVALID_V1 %s\n", reason);
    } else {
        /* HALT is deliberately excluded: it has no next IT0. */
        fprintf(stderr, "P10PERF_V%d %s %llu %llu\n",
                q->stack_profile ? 3 : q->extended ? 2 : 1, perf_model, (unsigned long long)q->intervals,
                (unsigned long long)q->ticks);
        for (i = 0; i < 512; ++i)
            if (q->opcode[i].count)
                fprintf(stderr, "P10PERF_OP_V1 %03o %llu %llu\n", i,
                        (unsigned long long)q->opcode[i].count,
                        (unsigned long long)q->opcode[i].ticks);
        if (q->extended) {
            fputs("P10PERF_MEM_V2", stderr);
            for (i = 0; i < 6; ++i)
                fprintf(stderr, " %llu", (unsigned long long)q->memory[i]);
            fputc('\n', stderr);
        }
        if (q->stack_profile) {
            if (q->stack_state == 2)
                fprintf(stderr, "P10PERF_STACK_V3 %u %u\n",
                        q->stack_capacity, q->stack_peak);
            else
                fputs("P10PERF_STACK_V3 unavailable\n", stderr);
        }
        fputs("P10PERF_END_V1\n", stderr);
    }
    free(q);
    perf = NULL;
}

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
        blt_words = 0;
    }
    /* BLT T6 starts another word transfer, not another instruction.
     * An 18-bit destination permits at most 2**18 transferred words.
     * Bound both the number of transfers and the pulses between them. */
    if (p == &blt_t6) {
        if (++blt_words >= 01000000UL) {
            stop_reason = "ERROR";
            fprintf(stderr, "AAP batch: BLT continuation limit reached\n");
            return 0;
        }
        pulse_count = 0;
    }
    /* Bound indirect chains and stalled microcode independently of wall
     * time; these are errors, never HALTs. */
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
    if (perf)
        perf_pulse(apr, p);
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
    used = pulse_count = blt_words = 0;
    limit = budget;
    stop_reason = NULL;
    program_halt = 0;
    stopped_pc = ULONG_MAX;
    apr->pc = (hword)entry;
    apr->run = 1;
    pulse(apr, &it0, 1);
    if ((getenv("P10PERF_AAP_V3") &&
         !strcmp(getenv("P10PERF_AAP_V3"), "1")) ||
        (getenv("P10PERF_AAP_V1") &&
         !strcmp(getenv("P10PERF_AAP_V1"), "1")) ||
        (getenv("P10PERF_AAP_V2") &&
         !strcmp(getenv("P10PERF_AAP_V2"), "1"))) {
        perf = calloc(1, sizeof(*perf));
        if (!perf)
            err("AAP batch: cannot allocate performance counters");
        perf->op = -1;
        perf->stack_profile = getenv("P10PERF_AAP_V3") &&
                              !strcmp(getenv("P10PERF_AAP_V3"), "1");
        perf->extended = perf->stack_profile ||
                         (getenv("P10PERF_AAP_V2") &&
                          !strcmp(getenv("P10PERF_AAP_V2"), "1"));
        if (perf->stack_profile)
            perf_stack_init(apr, entry);
    }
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
    if (perf)
        perf_finish(stop_reason);
    return stop_reason;
}

int threadmain(int argc, char **argv)
{
    Apr *apr;
    Mem *core, *fast;
    unsigned int bank, startup = 0;
    const char *interleave = getenv("P10_AAP_INTERLEAVE_V1");
    const struct p10batch_ops ops = { deposit, execute, examine };
    if (argc != 2) {
        fprintf(stderr, "usage: %s <request-path>\n", argv[0]);
        return 125;
    }
    debugfp = stderr;
    rtcchan = chancreate(sizeof(RtcMsg), 20);
    apr = (Apr *)makeapr(0, NULL);
    /* Sixteen independent Type 161C modules, not one Moby memory. */
    for (bank = 0; bank < 16; ++bank) {
        core = makecoremem("/dev/null", 040000);
        core->poweron(core);
        attachmem(core, 0, &apr->membus, bank);
    }
    if (interleave && strcmp(interleave, "0")) {
        if (strcmp(interleave, "1") || !interleavemem(&apr->membus, 0377))
            err("AAP batch: invalid P10_AAP_INTERLEAVE_V1 (use 0 or 1)");
        perf_model = P10PERF_INTERLEAVE_ID;
    }
    fast = makefastmem(0);
    fast->poweron(fast);
    attachmem(fast, 0, &apr->membus, -1);
    apr_set_power(apr, 1);
    aprcycle(apr);
    while (apr->pulse && ++startup < 10000)
        aprcycle(apr);
    if (apr->pulse)
        err("AAP batch: power clear did not settle");
    return p10batch_run(argv[1], apr, &ops);
}
