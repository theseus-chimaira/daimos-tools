#ifndef DAIMOS_SIXMD_DESC_H
#define DAIMOS_SIXMD_DESC_H

/* Experimental packed syntax, not an installed-file ABI. All fields are
 * unsigned 36-bit words. No host struct layout is written to the medium. */
#define SCD_MAGIC 0634344UL /* SIXBIT SCD */
#define SCD_VERSION 2U /* V193 policy bits; reject version 1. */
#define SCD_FILE 1U
#define SCD_DIR 2U
#define SCD_PATH 3U
#define SCD_COMMAND 4U
#define SCD_USER 5U
#define SCD_DEVICE 6U
#define SCD_PROCESS 7U
#define SCD_NUMBER 8U
#define SCD_STRING 9U
#define SCD_OPTIONAL 020U
#define SCD_REPEAT 040U
#define SCD_ENDOPT 1U
#define SCD_ONCE 2U
#define SCD_ANYWHERE 4U
#define SCD_MAX_OPTIONS 36U
#define SCD_MAX_OPERANDS 23U
/* 1 header, 12 option words, 4 operand words. */
#define SCD_MAX_WORDS 17U
#define SCD_WORD_MASK 0777777777777UL

/* Header RH: version(4), option count(6), operand count(5), flags(3).
 * Options: three 12-bit cells/word; SIXBIT option character in high six,
 * required class in low four; intervening two bits zero. Operands: six
 * 6-bit cells/word, class/optional/repeat. High cell first; zero padding. */
#define SCD_HEADER(o,a,f) ((SCD_MAGIC << 18) | \
    ((unsigned long)SCD_VERSION << 14) | \
    ((unsigned long)(o) << 8) | ((unsigned long)(a) << 3) | (f))
#define SCD_OPTIONS(h) ((unsigned int)(((h) >> 8) & 077U))
#define SCD_OPERANDS(h) ((unsigned int)(((h) >> 3) & 037U))
#define SCD_WORDS(o,a) (1U + ((o) + 2U) / 3U + ((a) + 5U) / 6U)
#define SCD_OPTION_CELL(c,k) ((((unsigned int)(c) - 040U) << 6) | (k))

/* The decoder uses native unsigned long words, also usable on the host. */
int sixmd_desc_validate(const unsigned long *words, unsigned int n);
unsigned int sixmd_desc_option(const unsigned long *words, unsigned int i);
unsigned int sixmd_desc_operand(const unsigned long *words, unsigned int i);

#endif
