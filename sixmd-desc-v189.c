/* Decode one already read compact description; no allocation or I/O. */
#include "sixmd-desc-v189.h"

unsigned int
sixmd_desc_option_v189(const unsigned long *words, unsigned int i)
{
        return (unsigned int)((words[1U + i / 3U] >>
            (24U - 12U * (i % 3U))) & 07777UL);
}

unsigned int
sixmd_desc_operand_v189(const unsigned long *words, unsigned int i)
{
        return (unsigned int)((words[1U + (SCD_OPTIONS_V189(words[0]) + 2U) / 3U + i / 6U] >>
            (30U - 6U * (i % 6U))) & 077UL);
}

int
sixmd_desc_validate_v189(const unsigned long *words, unsigned int n)
{
        unsigned long h, seen = 0UL;
        unsigned int i, o, a, cell, ch, k, previous = 0U;
        if (!words || !n || n > SCD_MAX_WORDS_V189) return 0;
        h = words[0];
        if ((h >> 18) != SCD_MAGIC_V189 ||
            ((h >> 14) & 017UL) != SCD_VERSION_V189 || (h & 06UL) == 06UL) return 0;
        o = SCD_OPTIONS_V189(h); a = SCD_OPERANDS_V189(h);
        if ((!o && (h & 06UL)) || o > SCD_MAX_OPTIONS_V189 || a > SCD_MAX_OPERANDS_V189 ||
            n != SCD_WORDS_V189(o,a)) return 0;
        for (i = 0; i < n; ++i)
                if (words[i] & ~SCD_WORD_MASK_V189) return 0;
        for (i = 0; i < o; ++i) {
                cell = sixmd_desc_option_v189(words,i);
                ch = (cell >> 6) + 040U;
                k = cell & 077U;
                if (k > SCD_STRING_V189) return 0;
                if (ch >= 'A' && ch <= 'Z') ch -= 'A';
                else if (ch >= '0' && ch <= '9') ch = ch - '0' + 26U;
                else return 0;
                if (seen & (1UL << ch)) return 0;
                seen |= 1UL << ch;
        }
        for (; i % 3U; ++i)
                if (sixmd_desc_option_v189(words,i)) return 0;
        for (i = 0; i < a; ++i) {
                cell = sixmd_desc_operand_v189(words,i);
                k = cell & 017U;
                if (!k || k > SCD_STRING_V189 ||
                    ((previous & SCD_OPTIONAL_V189) && !(cell & SCD_OPTIONAL_V189)) ||
                    (previous & SCD_REPEAT_V189)) return 0;
                previous = cell;
        }
        for (; i % 6U; ++i)
                if (sixmd_desc_operand_v189(words,i)) return 0;
        return 1;
}
