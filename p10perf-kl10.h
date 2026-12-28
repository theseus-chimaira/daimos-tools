/* KL10 DFKFB class observer: architectural observations only.
 * No cache simulation, extra guest memory accesses or inferred latency.
 */
#ifndef P10PERF_KL10_H
#define P10PERF_KL10_H
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "p10-host.h"

static int kl_active, kl_invalid;
static uint64_t kl_cases[54], kl_unknown[512], kl_total;

void p10kl_perf_start(void)
{
    const char *enable = getenv("P10PERF_KL_V1");
    kl_active = enable && !strcmp(enable, "1");
    kl_invalid = 0;
    kl_total = 0;
    memset(kl_cases, 0, sizeof(kl_cases));
    memset(kl_unknown, 0, sizeof(kl_unknown));
}

/* Deliberately match specific instruction forms, not entire families.
 * Even a class match is not proof of diagnostic fixture equivalence.
 */
static unsigned kl_case(unsigned op, unsigned ac, unsigned ea)
{
    switch (op) {
    case 0201: return 5;                       /* MOVEI */
    case 0200: return ea < 020 ? 6 : 7;         /* MOVE */
    case 0540: return ea >= 020 ? 8 : 0;        /* HRR */
    case 0254: return ac == 0 ? 10 : 0;         /* JRST */
    case 0264: return ea >= 020 ? 11 : 0;       /* JSR */
    case 0270: return ea >= 020 ? 13 : 0;       /* ADD */
    case 0120: return ea >= 020 && ea < 0777777 ? 22 : 0;
    case 0202: return ea >= 020 ? 31 : 0;       /* MOVEM */
    case 0242: return ea == 043 ? 32 : ea == 0777735 ? 33 : 0;
    case 0246: return ea == 0107 ? 34 : ea == 0777671 ? 35 : 0;
    case 0255: return 39;                       /* JFCL */
    case 0300: return 40;                       /* CAI */
    case 0320: return 41;                       /* JUMP */
    case 0310: return 42;                       /* CAM */
    case 0444: return ea < 020 ? 43 : 44;       /* EQV */
    case 0477: return ea >= 020 ? 45 : 0;       /* SETOB */
    case 0350: return ea >= 020 ? 46 : 0;       /* AOS */
    case 0250: return ea < 020 ? 47 : 48;       /* EXCH */
    default: return 0;
    }
}

static void p10kl_perf_record(w10_t instr, vaddr_t ea, unsigned pc,
                              int restricted)
{
    unsigned op, c;
    if (!kl_active)
        return;
    op = iw_op(instr);
    if (restricted || cpu.mr_paging || cpu.mr_usrmode ||
        PC_30 > 0777777ULL || pc > 0777777ULL ||
        va_30(ea) > 0777777ULL || va_isglobal(ea) ||
        op < 0100 || op == 0256 || op >= 0700)
        kl_invalid = 1;
    c = pc >= 020 && !iw_i(instr) && !iw_x(instr) && !restricted ?
        kl_case(op, iw_ac(instr), va_30(ea)) : 0;
    ++kl_total;
    if (c)
        ++kl_cases[c];
    else
        ++kl_unknown[op];
}

void p10kl_perf_finish(const char *reason, p10_ulong steps)
{
    unsigned i;
    if (!kl_active)
        return;
    if (kl_invalid || strcmp(reason, "HALT") || !steps ||
        kl_total != (uint64_t)steps - 1) {
        fprintf(stderr, "\nP10PERF_KL_V1 unavailable\n");
        return;
    }
    fprintf(stderr, "\nP10PERF_KL_V1 %s %" PRIu64 "\n",
            P10PERF_KL_ID, kl_total);
    for (i = 1; i < 54; ++i)
        if (kl_cases[i])
            fprintf(stderr, "P10PERF_KL_CASE_V1 %u %" PRIu64 "\n",
                    i, kl_cases[i]);
    for (i = 0; i < 512; ++i)
        if (kl_unknown[i])
            fprintf(stderr, "P10PERF_KL_UNKNOWN_V1 %03o %" PRIu64 "\n",
                    i, kl_unknown[i]);
    fprintf(stderr, "P10PERF_KL_END_V1\n");
}
#endif
