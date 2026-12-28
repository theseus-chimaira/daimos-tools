/* KS10 DSKFA class observation, compiled only in the batch KS10 core.
 * The cases are reference proxies, not calibrated instruction latencies.
 * Keep memory bounded: one counter per diagnostic case and unknown opcode.
 */
#ifndef P10PERF_KS10_H
#define P10PERF_KS10_H
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "p10-host.h"

static int ks_active, ks_invalid;
static uint64_t ks_cases[124], ks_unknown[512], ks_total;

void p10ks_perf_start(void)
{
    const char *enable = getenv("P10PERF_KS_V1");
    ks_active = enable && !strcmp(enable, "1");
    ks_invalid = 0;
    ks_total = 0;
    memset(ks_cases, 0, sizeof(ks_cases));
    memset(ks_unknown, 0, sizeof(ks_unknown));
}

static unsigned ks_case(unsigned op, unsigned ac, unsigned ea)
{
    /* Match only explicit diagnostic labels and direct unindexed forms.
     * Do not derive timings for related opcodes or add the address cases.
     * Memory addresses here are architectural core addresses, not cache state.
     */
    switch (op) {
    case 0201: return 5;              /* MOVEI */
    case 0205: return 6;              /* MOVSI */
    case 0200: return ea < 020 ? 7 : 8;
    case 0202: return ea >= 020 ? 9 : 0;
    case 0540: return ea >= 020 ? 10 : 0;
    case 0550: return ea >= 020 ? 11 : 0;
    case 0554: return ea >= 020 ? 12 : 0;
    case 0400: return 13;
    case 0402: return ea >= 020 ? 14 : 0;
    case 0403: return ea >= 020 ? 15 : 0;
    case 0474: return 16;
    case 0476: return ea >= 020 ? 17 : 0;
    case 0477: return ea >= 020 ? 18 : 0;
    case 0254: return ac == 0 ? 19 : 0;
    case 0324: return 21;             /* JUMPA */
    case 0264: return ea >= 020 ? 24 : 0;
    case 0265: return 25;
    case 0253: return 26;
    case 0271: return 38;
    case 0270: return ea >= 020 ? 39 : 0;
    case 0272: return ea >= 020 ? 40 : 0;
    case 0242: return ea == 043 ? 64 : ea == 0777735 ? 65 : 0;
    case 0255: return 95;
    case 0300: return 96;
    case 0310: return ea < 020 ? 99 : 102;
    case 0444: return ea < 020 ? 117 : 118;
    case 0250: return ea < 020 ? 119 : 120;
    default: return 0;
    }
}

/* Called after successful dispatch only. The batch HALT longjmp bypasses
 * this hook; reconcile the observed outer count with the batch step count.
 */
static void p10ks_perf_record(w10_t instr, vaddr_t ea, unsigned pc,
                              int restricted)
{
    unsigned op, c;
    if (!ks_active)
        return;
    op = iw_op(instr);
    if (restricted || cpu.mr_paging || cpu.mr_usrmode ||
        op < 0100 || op == 0256 || op >= 0700)
        ks_invalid = 1;
    c = pc >= 020 && !iw_i(instr) && !iw_x(instr) && !restricted ?
        ks_case(op, iw_ac(instr), va_30(ea)) : 0;
    ++ks_total;
    if (c)
        ++ks_cases[c];
    else
        ++ks_unknown[op];
}

void p10ks_perf_finish(const char *reason, p10_ulong steps)
{
    unsigned i;
    if (!ks_active)
        return;
    if (ks_invalid || strcmp(reason, "HALT") || !steps ||
        ks_total != (uint64_t)steps - 1) {
        fprintf(stderr, "\nP10PERF_KS_V1 unavailable\n");
        return;
    }
    fprintf(stderr, "\nP10PERF_KS_V1 %s %" PRIu64 "\n",
            P10PERF_KS_ID, ks_total);
    for (i = 1; i < 124; ++i)
        if (ks_cases[i])
            fprintf(stderr, "P10PERF_KS_CASE_V1 %u %" PRIu64 "\n",
                    i, ks_cases[i]);
    for (i = 0; i < 512; ++i)
        if (ks_unknown[i])
            fprintf(stderr, "P10PERF_KS_UNKNOWN_V1 %03o %" PRIu64 "\n",
                    i, ks_unknown[i]);
    fprintf(stderr, "P10PERF_KS_END_V1\n");
}
#endif
