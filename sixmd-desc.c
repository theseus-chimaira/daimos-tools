/* Decode one already read compact description; no allocation or I/O. */
#include "sixmd-desc.h"

unsigned int
sixmd_desc_option(const sixmd_word *words, unsigned int i)
{
        return (unsigned int)((words[1U + i / 3U] >>
            (24U - 12U * (i % 3U))) & 07777UL);
}

unsigned int
sixmd_desc_operand(const sixmd_word *words, unsigned int i)
{
        return (unsigned int)((words[1U + (SCD_OPTIONS(words[0]) + 2U) / 3U + i / 6U] >>
            (30U - 6U * (i % 6U))) & 077UL);
}

int
sixmd_desc_validate(const sixmd_word *words, unsigned int n)
{
        sixmd_word h, seen = 0;
        unsigned int i, o, a, cell, ch, k, previous = 0U;
        if (!words || !n || n > SCD_MAX_WORDS) return 0;
        h = words[0];
        if ((h >> 18) != SCD_MAGIC ||
            ((h >> 14) & 017UL) != SCD_VERSION || (h & 06UL) == 06UL) return 0;
        o = SCD_OPTIONS(h); a = SCD_OPERANDS(h);
        if ((!o && (h & 06UL)) || o > SCD_MAX_OPTIONS || a > SCD_MAX_OPERANDS ||
            n != SCD_WORDS(o,a)) return 0;
        for (i = 0; i < n; ++i)
                if (words[i] & ~SCD_WORD_MASK) return 0;
        for (i = 0; i < o; ++i) {
                cell = sixmd_desc_option(words,i);
                ch = (cell >> 6) + 040U;
                k = cell & 077U;
                if (k > SCD_STRING) return 0;
                if (ch >= 'A' && ch <= 'Z') ch -= 'A';
                else if (ch >= '0' && ch <= '9') ch = ch - '0' + 26U;
                else return 0;
                if (seen & ((sixmd_word)1 << ch)) return 0;
                seen |= (sixmd_word)1 << ch;
        }
        for (; i % 3U; ++i)
                if (sixmd_desc_option(words,i)) return 0;
        for (i = 0; i < a; ++i) {
                cell = sixmd_desc_operand(words,i);
                k = cell & 017U;
                if (!k || k > SCD_STRING ||
                    ((previous & SCD_OPTIONAL) && !(cell & SCD_OPTIONAL)) ||
                    (previous & SCD_REPEAT)) return 0;
                previous = cell;
        }
        for (; i % 6U; ++i)
                if (sixmd_desc_operand(words,i)) return 0;
        return 1;
}
