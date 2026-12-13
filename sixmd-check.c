/* SIXMD V1 command profile validator. No inference from descriptive prose.
 * Ordinary OPTIONS/OPERANDS headings deliberately describe grammars that
 * are not representable by the semantic V1 subset. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sixmd-bundle-v192.h"

#define LINE_MAX_CHARS 255U
#define IF_OPTIONS 1U
#define IF_OPERANDS 2U

static const char *const sections[] = {
        "OPTIONS", "OPERANDS", "ENVIRONMENT", "FILES", "EXIT STATUS",
        "SEE ALSO", "SUBCOMMANDS", "DIAGNOSTICS"
};

static unsigned int
section_bit(const char *s)
{
        unsigned int i;
        if (!strcmp(s,"OPTIONS ONCE") || !strcmp(s,"OPTIONS ANYWHERE"))
                return IF_OPTIONS;
        for (i = 0; i < sizeof(sections) / sizeof(sections[0]); ++i)
                if (strcmp(s, sections[i]) == 0)
                        return 1U << i;
        return 0;
}

static int
name_char(int c)
{
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static int
name_valid(const char *p, size_t n)
{
        size_t i;
        if (!n) return 0;
        for (i = 0; i < n; ++i)
                if (!name_char(p[i]) && p[i] != '.' && p[i] != '-' && p[i] != '_')
                        return 0;
        return 1;
}

static int
class_valid(const char *p, size_t n)
{
        static const char *const classes[] = {
                "FILE", "DIR", "PATH", "COMMAND", "USER", "DEVICE",
                "PROCESS", "NUMBER", "STRING"
        };
        size_t i;
        for (i = 0; i < sizeof(classes) / sizeof(classes[0]); ++i)
                if (strlen(classes[i]) == n && !memcmp(p, classes[i], n))
                        return (int)i + 1;
        return 0;
}

static int
heading_level(const char *s)
{
        int n = 0;
        while (n < 3 && s[n] == '#') ++n;
        return n && s[n] == ' ' ? n : 0;
}

static int
validate_case_escapes(const char *s, int level)
{
        size_t i;
        for (i = 0; s[i]; ++i) {
                unsigned char c = (unsigned char)s[i];
                if (c < 040U || c > 0137U) return 0;
                if (c == '\\' && s[i + 1U]) {
                        c = (unsigned char)s[++i];
                        if (c < 040U || c > 0137U) return 0;
                        continue;
                }
                if (c != '@') continue;
                if (s[i + 1U] == '@' || (s[i + 1U] >= 'A' && s[i + 1U] <= 'Z') ||
                    (s[i + 1U] == '?' && level && i == (size_t)level + 1U)) {
                        ++i;
                        continue;
                }
                return 0;
        }
        return 1;
}

/* A one-letter/digit spelling, or the real end-of-options marker. */
static int
validate_option(const char *p, unsigned char *seen, unsigned int *cell)
{
        const char *dash = strstr(p, " - ");
        size_t n;
        unsigned int key;
        int kind = 0;
        if (!dash || !dash[3] || p[0] != '-' || !p[1]) return 0;
        n = (size_t)(dash - p);
        if (n < 2U) return 0;
        if (p[1] == '-') {
                if (n != 2U) return 0;
        } else if (!name_char(p[1])) return 0;
        if (n > 2U && (p[2] != ' ' || !(kind = class_valid(p + 3, n - 3U)))) return 0;
        key = (unsigned char)p[1];
        if (seen[key]) return 0;
        seen[key] = 1U;
        *cell = SCD_OPTION_CELL_V189(key, (unsigned int)kind);
        return 1;
}

/* CLASS or NAME CLASS, optionally enclosed in brackets and/or with a
 * final ellipsis inside the brackets. Optional operands follow required
 * operands; only the last operand can repeat. */
static int
validate_operand(const char *p, int *optional, int *repeated, unsigned int *cell)
{
        size_t n = strlen(p), classn;
        int opt = n >= 2U && p[0] == '[' && p[n - 1U] == ']';
        int rep, kind;
        const char *space;
        if (*repeated || (*optional && !opt)) return 0;
        if (opt) { ++p; n -= 2U; }
        rep = n >= 3U && !memcmp(p + n - 3U, "...", 3U);
        if (rep) n -= 3U;
        space = memchr(p, ' ', n);
        if (space) {
                if (!name_valid(p, (size_t)(space - p))) return 0;
                classn = n - (size_t)(space + 1 - p);
                p = space + 1;
        } else classn = n;
        if (!(kind = class_valid(p, classn))) return 0;
        *optional = opt;
        *repeated = rep;
        *cell = (unsigned int)kind | (opt ? SCD_OPTIONAL_V189 : 0U) |
            (rep ? SCD_REPEAT_V189 : 0U);
        return 1;
}

static int
fail(const char *path, unsigned long line, const char *why)
{
        fprintf(stderr, "%s:%lu: %s\n", path, line, why);
        return 1;
}

static int
interface_ok(unsigned int section, unsigned int entries, int none)
{
        if (section != IF_OPTIONS && section != IF_OPERANDS) return 1;
        return (entries != 0U) != (none != 0);
}

/* Pack only a complete semantic interface, after validating the page. */
static unsigned int
pack_descriptor_v192(unsigned long *words, const unsigned int *opts,
    unsigned int o, const unsigned int *args, unsigned int a,
    unsigned int flags)
{
        unsigned int i, n = SCD_WORDS_V189(o,a);
        memset(words,0,n*sizeof(*words));
        words[0] = SCD_HEADER_V189(o,a,flags);
        for (i = 0; i < o; ++i)
                words[1U+i/3U] |= (unsigned long)opts[i] << (24U-12U*(i%3U));
        for (i = 0; i < a; ++i)
                words[1U+(o+2U)/3U+i/6U] |= (unsigned long)args[i] << (30U-6U*(i%6U));
        return sixmd_desc_validate_v189(words,n) ? n : 0U;
}

static int
emit_word_v192(unsigned long w)
{
        unsigned int j;
        for (j = 0; j < 8U; ++j) {
                if (putchar((int)(w & 0377UL)) == EOF) return 1;
                w >>= 8U;
        }
        return 0;
}

static int
check_manual_v192(const char *path, const char *expected,
    unsigned long *descriptor, unsigned int *length)
{
        FILE *fp;
        char buf[512], command[64];
        unsigned char options[128], exits[256];
        unsigned long line = 0;
        unsigned int section = 0, seen = 0, headings = 0, entries = 0;
        unsigned int opts[SCD_MAX_OPTIONS_V189], args[SCD_MAX_OPERANDS_V189];
        unsigned int o = 0, a = 0, flags = 0, semantic = 0, cell;
        int unsupported = 0;
        int optional = 0, repeated = 0, none = 0, rc = 0;

        fp = fopen(path, "rb");
        if (!fp) { perror(path); return 1; }
        memset(options, 0, sizeof(options));
        memset(exits, 0, sizeof(exits));
        command[0] = 0;
        for (;;) {
                size_t n = 0;
                int level, anchored, c;
                const char *p;
                /* Reject embedded NULs and overlong records instead of
                 * letting strlen silently truncate malformed input. */
                while ((c = fgetc(fp)) != EOF && c != '\n') {
                        if (!c || n == sizeof(buf) - 1U) {
                                rc = fail(path, line + 1UL, "invalid or overlong source record");
                                break;
                        }
                        buf[n++] = (char)c;
                }
                if (rc || (c == EOF && n == 0U)) break;
                ++line;
                if (n && buf[n - 1U] == '\r') --n;
                buf[n] = 0;
                if (n > LINE_MAX_CHARS) {
                        rc = fail(path, line, "record exceeds 255 characters"); break;
                }
                level = heading_level(buf);
                if (!validate_case_escapes(buf, level)) {
                        rc = fail(path, line, "invalid SIXBIT character or case escape"); break;
                }
                if (line == 1UL) {
                        if (strcmp(buf, "%SIXMD 1")) {
                                rc = fail(path, line, "first record must be %SIXMD 1"); break;
                        }
                        continue;
                }
                p = level ? buf + level + 1 : buf;
                anchored = level && p[0] == '@' && p[1] == '?';
                if (anchored) p += 2;
                if (level && level <= 2) {
                        if (!interface_ok(section, entries, none)) {
                                rc = fail(path, line, "semantic interface needs declarations or NONE."); break;
                        }
                        section = entries = 0; none = 0;
                        if (level == 1 && anchored) {
                                const char *dash = strstr(p, " - ");
                                size_t len = dash ? (size_t)(dash - p) : 0;
                                if (++headings != 1U || !dash || !dash[3] ||
                                    len >= sizeof(command) || !name_valid(p, len)) {
                                        rc = fail(path, line, "command heading needs unique NAME - SUMMARY"); break;
                                }
                                memcpy(command, p, len); command[len] = 0;
                        } else if (level == 2) {
                                unsigned int bit = section_bit(p);
                                if (anchored && (!headings || !bit)) {
                                        rc = fail(path, line, "unknown or misplaced semantic section"); break;
                                }
                                if (anchored || bit == IF_OPTIONS || bit == IF_OPERANDS) {
                                        if (seen & bit) {
                                                rc = fail(path, line, "duplicate interface or semantic section"); break;
                                        }
                                        seen |= bit;
                                }
                                if (anchored) {
                                        section = bit; semantic |= bit;
                                        if (!strcmp(p,"OPTIONS ONCE")) flags |= SCD_ONCE_V193;
                                        if (!strcmp(p,"OPTIONS ANYWHERE")) flags |= SCD_ANYWHERE_V193;
                                }
                        }
                        continue;
                }
                if (level == 3 && anchored) {
                        if (!section || !*p || none) {
                                rc = fail(path, line, "semantic entry outside semantic section"); break;
                        }
                        if (section == IF_OPTIONS) {
                                if (!validate_option(p, options, &cell)) {
                                        rc = fail(path, line, "invalid or duplicate option declaration"); break;
                                }
                                if (p[1] == '-') flags |= SCD_ENDOPT_V189;
                                else if (o < SCD_MAX_OPTIONS_V189) opts[o++] = cell;
                                else unsupported = 1;
                        }
                        if (section == IF_OPERANDS) {
                                if (!validate_operand(p, &optional, &repeated, &cell)) {
                                        rc = fail(path, line, "invalid operand class or ordering"); break;
                                }
                                if (a < SCD_MAX_OPERANDS_V189) args[a++] = cell;
                                else unsupported = 1;
                        }
                        if (section == section_bit("EXIT STATUS")) {
                                char *end;
                                unsigned long status = strtoul(p, &end, 10);
                                if (p[0] < '0' || p[0] > '9' || status > 255UL ||
                                    strncmp(end, " - ", 3U) || !end[3] || exits[status]) {
                                        rc = fail(path, line, "invalid or duplicate exit status"); break;
                                }
                                exits[status] = 1U;
                        }
                        ++entries;
                } else if (section == IF_OPTIONS || section == IF_OPERANDS) {
                        if (level == 3 || (!entries && *p && strcmp(p, "NONE.")) ||
                            (none && *p)) {
                                rc = fail(path, line, "unanchored interface entry or invalid NONE."); break;
                        }
                        if (!entries && !strcmp(p, "NONE.")) none = 1;
                }
        }
        if (!rc && ferror(fp)) { perror(path); rc = 1; }
        fclose(fp);
        if (!rc && !interface_ok(section, entries, none))
                rc = fail(path, line, "semantic interface needs declarations or NONE.");
        if (!rc && headings != 1U)
                rc = fail(path, line, "manual must contain exactly one command heading");
        if (!rc && expected && strcmp(command, expected))
                rc = fail(path, line, "command heading does not match file target");
        if (!rc && !o && (flags & 6U))
                rc = fail(path,line,"option placement policy requires options");
        if (!rc && descriptor) {
                if (unsupported || (semantic & 3U) != 3U) return 3;
                *length = pack_descriptor_v192(descriptor,opts,o,args,a,flags);
                return *length ? 0 : 1;
        }
        return rc;
}

struct bundle_entry_v192 {
        char name[SCB_NAME_CHARS_V192+1U];
        unsigned long desc[SCD_MAX_WORDS_V189];
        unsigned int length;
};

static int
entry_compare_v192(const void *a, const void *b)
{
        return strcmp(((const struct bundle_entry_v192 *)a)->name,
            ((const struct bundle_entry_v192 *)b)->name);
}

/* Complete validation, including duplicate names, before writing stdout. */
static int
bundle_v192(int argc, char **argv)
{
        struct bundle_entry_v192 *entries;
        unsigned int i,j,n=0U,off;
        int rc=1;
        if (argc < 1 || (unsigned int)argc > SCB_COUNT_MASK_V192) return 2;
        entries=calloc((size_t)argc,sizeof(*entries));
        if (!entries) return 1;
        for (i=0U;i<(unsigned int)argc;++i) {
                const char *name=strrchr(argv[i],'/');
                size_t len;
                int result;
                name=name?name+1:argv[i];len=strlen(name);
                if (len<=6U || strcmp(name+len-6U,".SIXMD") ||
                    len-6U>SCB_NAME_CHARS_V192) {
                        fprintf(stderr,"invalid bundle manual name: %s\n",name);
                        goto done;
                }
                memcpy(entries[i].name,name,len-6U);
                result=check_manual_v192(argv[i],entries[i].name,
                    entries[i].desc,&entries[i].length);
                if (result==0) ++n;
                else if (result!=3) goto done;
        }
        qsort(entries,(size_t)argc,sizeof(*entries),entry_compare_v192);
        for (i=1U;i<(unsigned int)argc;++i) {
                if (!strcmp(entries[i-1U].name,entries[i].name)) {
                        fprintf(stderr,"duplicate bundle name: %s\n",entries[i].name);
                        goto done;
                }
        }
        off=1U+n*SCB_ENTRY_WORDS_V192;
        for (i=0U;i<(unsigned int)argc;++i) off+=entries[i].length;
        if (off>SCB_FILE_MAX_V192) goto done;
        if (emit_word_v192(SCB_HEADER_V192(n))) goto done;
        off=1U+n*SCB_ENTRY_WORDS_V192;
        for (i=0U;i<(unsigned int)argc;++i) {
                unsigned int k;
                if (!entries[i].length) continue;
                for (j=0U;j<SCB_NAME_WORDS_V192;++j) {
                        unsigned long word=0UL;
                        for (k=0U;k<6U;++k) {
                                unsigned int pos=6U*j+k;
                                if (pos<strlen(entries[i].name))
                                        word|=(unsigned long)(entries[i].name[pos]-040)<<(30U-6U*k);
                        }
                        if (emit_word_v192(word)) goto done;
                }
                if (emit_word_v192(((unsigned long)entries[i].length<<18)|off)) goto done;
                off+=entries[i].length;
        }
        for (i=0U;i<(unsigned int)argc;++i)
                for (j=0U;j<entries[i].length;++j)
                        if (emit_word_v192(entries[i].desc[j])) goto done;
        rc=fflush(stdout)==EOF;
done:
        free(entries);
        return rc;
}

int
main(int argc, char **argv)
{
        unsigned long words[SCD_MAX_WORDS_V189];
        unsigned int i,n=0U;
        int emit=0,rc;
        if (argc>1 && !strcmp(argv[1],"--bundle-v192"))
                return bundle_v192(argc-2,argv+2);
        if (argc>1 && !strcmp(argv[1],"--descriptor-v189")) {
                emit=1;++argv;--argc;
        }
        if (argc<2 || argc>3) {
                fprintf(stderr,"usage: sixmd-check [--descriptor-v189] FILE [COMMAND] | --bundle-v192 FILE...\n");
                return 2;
        }
        rc=check_manual_v192(argv[1],argc==3?argv[2]:0,emit?words:0,&n);
        if (rc || !emit) return rc;
        for (i=0U;i<n;++i) if (emit_word_v192(words[i])) return 1;
        return fflush(stdout)==EOF;
}
