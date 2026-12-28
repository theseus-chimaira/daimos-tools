/*
 * Native emulator adapter for the P10RUN_BATCH_V1 host test protocol.
 * C99, header-only: the CPU backend owns memory, execution and reset.
 * No architectural emulation or stop inference occurs in this loader.
 */
#ifndef P10RUN_BATCH_H
#define P10RUN_BATCH_H
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

struct p10batch_ops {
    int (*deposit)(void *, unsigned long long, uint64_t);
    const char *(*execute)(void *, unsigned long long, unsigned long long,
                          unsigned long long *, unsigned long long *);
    int (*examine)(void *, unsigned long long, uint64_t *);
};

static int p10batch_line(FILE *f, char *line, size_t size)
{
    size_t n;
    if (!fgets(line, size, f))
        return 0;
    n = strlen(line);
    if (!n || line[n - 1] != '\n')
        return -1;
    line[n - 1] = 0;
    return 1;
}

static int p10batch_number(const char *s, int radix, unsigned long long *out)
{
    char *end;
    const char *digits = radix == 8 ? "01234567" : "0123456789";
    if (!*s || s[strspn(s, digits)])
        return 0;
    errno = 0;
    *out = strtoull(s, &end, radix);
    return !errno && !*end;
}

static int p10batch_word(FILE *f, uint64_t *w)
{
    unsigned char b[8];
    unsigned int i;
    if (fread(b, 1, sizeof(b), f) != sizeof(b) || b[4] > 15 ||
        b[5] || b[6] || b[7])
        return 0;
    *w = 0;
    for (i = 0; i < 5; ++i)
        *w |= (uint64_t)b[i] << (8 * i);
    return 1;
}

static int p10batch_run(const char *request, void *ctx,
                        const struct p10batch_ops *ops)
{
    FILE *f = NULL, *image = NULL;
    char line[4096];
    unsigned long long base, entry, budget, count, bss, i, pc, cycles, addr;
    uint64_t h, size, meta, w;
    const char *reason;
    int r, result = 125;
    f = fopen(request, "r");
    if (!f || p10batch_line(f, line, sizeof(line)) != 1 ||
        strcmp(line, "P10RUN_BATCH_V1") ||
        p10batch_line(f, line, sizeof(line)) != 1)
        goto done;
    image = fopen(line, "rb");
    if (!image || p10batch_line(f, line, sizeof(line)) != 1 ||
        !p10batch_number(line, 8, &base) ||
        p10batch_line(f, line, sizeof(line)) != 1 ||
        !p10batch_number(line, 8, &entry) ||
        p10batch_line(f, line, sizeof(line)) != 1 ||
        !p10batch_number(line, 10, &budget) || !budget ||
        base < 16 || base > 0777777ULL || entry > 0777777ULL)
        goto done;
    if (!p10batch_word(image, &h) || !p10batch_word(image, &size) ||
        !p10batch_word(image, &meta))
        goto done;
    count = (unsigned long long)(size >> 18);
    bss = (unsigned long long)(size & 0177777);
    if (h >> 18 != 0447062 || (meta & 0777777) == 0 || (meta & 0777777) > 1024 ||
        meta >> 18 > count || (h & 0777777) >= count ||
        entry != base + (h & 0777777) ||
        base + count + bss > 01000000ULL)
        goto done;
    for (i = 0; i < count; ++i)
        if (!p10batch_word(image, &w) || !ops->deposit(ctx, base + i, w))
            goto done;
    for (i = 0; i < (count + 35) / 36; ++i)
        if (!p10batch_word(image, &w) || w)
            goto done;
    if (fgetc(image) != EOF || ferror(image))
        goto done;
    fclose(image);
    image = NULL;
    for (i = 0; i < bss; ++i)
        if (!ops->deposit(ctx, base + count + i, 0))
            goto done;
    reason = ops->execute(ctx, entry, budget, &pc, &cycles);
    if (!reason || pc > 0777777ULL || cycles > budget)
        goto done;
    printf("P10RUN_STOP_V1 %s %06llo %llu\n", reason, pc, cycles);
    for (i = 0; (r = p10batch_line(f, line, sizeof(line))) == 1; ++i) {
        if (!p10batch_number(line, 8, &addr) || addr > 0777777ULL ||
            !ops->examine(ctx, addr, &w) || w >= (UINT64_C(1) << 36))
            goto done;
        printf("P10RUN_WORD_V1 %llu %06llo %012llo\n", i, addr,
               (unsigned long long)w);
    }
    if (r < 0 || ferror(f) || fflush(stdout) == EOF)
        goto done;
    result = 0;
done:
    if (image)
        fclose(image);
    if (f)
        fclose(f);
    if (result)
        fprintf(stderr, "p10run native batch: invalid request or backend error\n");
    return result;
}
#endif
