#ifndef DAIMOS_SIXMD_DESC_V189_H
#define DAIMOS_SIXMD_DESC_V189_H

/* Experimental packed syntax, not an installed-file ABI. All fields are
 * unsigned 36-bit words. No host struct layout is written to the medium. */
#define SCD_MAGIC_V189 0634344UL /* SIXBIT SCD */
#define SCD_VERSION_V189 2U /* V193 policy bits; reject version 1. */
#define SCD_FILE_V189 1U
#define SCD_DIR_V189 2U
#define SCD_PATH_V189 3U
#define SCD_COMMAND_V189 4U
#define SCD_USER_V189 5U
#define SCD_DEVICE_V189 6U
#define SCD_PROCESS_V189 7U
#define SCD_NUMBER_V189 8U
#define SCD_STRING_V189 9U
#define SCD_OPTIONAL_V189 020U
#define SCD_REPEAT_V189 040U
#define SCD_ENDOPT_V189 1U
#define SCD_ONCE_V193 2U
#define SCD_ANYWHERE_V193 4U
#define SCD_MAX_OPTIONS_V189 36U
#define SCD_MAX_OPERANDS_V189 23U
/* 1 header, 12 option words, 4 operand words. */
#define SCD_MAX_WORDS_V189 17U
#define SCD_WORD_MASK_V189 0777777777777UL

/* Header RH: version(4), option count(6), operand count(5), flags(3).
 * Options: three 12-bit cells/word; SIXBIT option character in high six,
 * required class in low four; intervening two bits zero. Operands: six
 * 6-bit cells/word, class/optional/repeat. High cell first; zero padding. */
#define SCD_HEADER_V189(o,a,f) ((SCD_MAGIC_V189 << 18) | \
    ((unsigned long)SCD_VERSION_V189 << 14) | \
    ((unsigned long)(o) << 8) | ((unsigned long)(a) << 3) | (f))
#define SCD_OPTIONS_V189(h) ((unsigned int)(((h) >> 8) & 077U))
#define SCD_OPERANDS_V189(h) ((unsigned int)(((h) >> 3) & 037U))
#define SCD_WORDS_V189(o,a) (1U + ((o) + 2U) / 3U + ((a) + 5U) / 6U)
#define SCD_OPTION_CELL_V189(c,k) ((((unsigned int)(c) - 040U) << 6) | (k))

/* The decoder uses native unsigned long words, also usable on the host. */
int sixmd_desc_validate_v189(const unsigned long *words, unsigned int n);
unsigned int sixmd_desc_option_v189(const unsigned long *words, unsigned int i);
unsigned int sixmd_desc_operand_v189(const unsigned long *words, unsigned int i);

#endif
