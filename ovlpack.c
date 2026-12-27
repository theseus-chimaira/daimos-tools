/*
 * OVLPACK - construct and check DAIMOS DOVL overlay bundles.
 *
 * The resident and overlays are fixed-address DXRs. Only the reserved
 * manifest may change when the resident is relinked. The host driver
 * links objects at the validated window address, then streams payloads
 * from the resulting files. No whole image or symbol table is retained.
 *
 * Host container I/O and process launch are isolated here; the native
 * frontend uses native word streams, DOBJ symbols and native DLINK.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "dobj.h"
#include "ovlpack-core.h"

#define PATH_SIZE 4096U

struct options {
    const char *placeholder, *map, *image, *bundle, *final_map, *final_image;
    const char *linker, *out, *symbol, *window, *order_spec;
    const char *objects[MAX_COUNT], *tails[MAX_COUNT];
    unsigned int count, objects_count, tail_count;
    word capacity, budget;
    int dynamic;
};
static struct options opt;
static word manifest[MANIFEST], limits[MAX_COUNT];
static unsigned int order[MAX_COUNT];
static char input_path[PATH_SIZE], output_path[PATH_SIZE];

static void die(const char *msg)
{
    fprintf(stderr,"ovlpack: %s\n",msg);
    exit(1);
}
static void file_error(const char *path)
{
    perror(path);
    exit(1);
}
static FILE *open_file(const char *path,const char *mode)
{
    FILE *f=fopen(path,mode);
    if (!f) file_error(path);
    return f;
}
static void close_file(FILE *f)
{
    if (fclose(f)!=0) die("file close failed");
}
int ovl_read(ovl_file f, word *dst, unsigned int n)
{
    struct dobj_word w;
    unsigned int i;
    for (i = 0U; i < n; ++i) {
        if (dobj_read_word(f, &w) != 0)
            return -1;
        dst[i] = ((word)w.lh << 18) | w.rh;
    }
    return 0;
}

int ovl_write(ovl_file f, const word *src, unsigned int n)
{
    unsigned int i;
    word w;
    for (i = 0U; i < n; ++i) {
        w = src[i];
        if (w > MASK ||
            dobj_write_word(f, dobj_word_halves(w >> 18, w & HALF)) != 0)
            return -1;
    }
    return 0;
}

int ovl_seek(ovl_file f, word n)
{
    return n > HALF * 2UL || fseek(f, (long)(n * 8UL), SEEK_SET) != 0 ? -1 : 0;
}

int ovl_end(ovl_file f)
{
    return fgetc(f) != EOF || ferror(f) ? -1 : 0;
}

static void check(const char *error)
{
    if (error != 0)
        die(error);
}

static word number(const char *s,int base)
{
    char *end;
    word n;
    errno=0;
    if (!*s || *s=='-' || *s=='+') die("invalid numeric argument");
    n=strtoull(s,&end,base);
    if (errno || *end || n>MASK) die("invalid numeric argument");
    return n;
}
static int symbol_ok(const char *s)
{
    const unsigned char *p=(const unsigned char *)s;
    if (!(*p=='_' || isalpha(*p))) return 0;
    for (++p;*p;++p)
        if (!(*p=='_' || isalnum(*p))) return 0;
    return strlen(s)<=DOBJ_NAME_MAX;
}
/* Parse one map row without allocating a table. Rescanning maps trades
 * bounded RAM for a modest amount of extra sequential I/O. */
static int map_row(FILE *f,char *name,word *value)
{
    char line[256], num[32], extra;
    if (!fgets(line,sizeof(line),f)) {
        if (ferror(f)) die("map read failed");
        return 0;
    }
    if (!strchr(line,'\n') && !feof(f)) die("oversized map row");
    if (sscanf(line,"%63s %31s %c",name,num,&extra)!=2)
        die("unexpected DLINK map row");
    *value=number(num,8);
    return 1;
}
static int map_find(FILE *f,const char *name,word *value)
{
    char n[DOBJ_NAME_MAX+1];
    word v;
    int found=0;
    rewind(f);
    while (map_row(f,n,&v)) if (!strcmp(n,name)) {
        if (found) die("duplicate map symbol");
        *value=v;
        found=1;
    }
    return found;
}
static word map_required(FILE *f,const char *name)
{
    word v=0;
    if (!map_find(f,name,&v)) die("required resident symbol missing");
    return v;
}
static void validate_map(const char *path,word base,word cap)
{
    FILE *a=open_file(path,"r"), *b=open_file(path,"r");
    char name[DOBJ_NAME_MAX+1];
    word v,found;
    while (map_row(a,name,&v)) {
        if (!map_find(b,name,&found) || found!=v) die("inconsistent map");
        if ((opt.dynamic || strcmp(name,opt.window)) && v>=base &&
            v<base+cap) die("resident symbol overlaps window");
    }
    close_file(a); close_file(b);
}
static void compare_maps(void)
{
    FILE *a=open_file(opt.map,"r"), *b=open_file(opt.final_map,"r");
    char name[DOBJ_NAME_MAX+1];
    word v,found,n=0,m=0;
    while (map_row(a,name,&v)) {
        ++n;
        if (!map_find(b,name,&found) || found!=v)
            die("resident symbols moved after manifest replacement");
    }
    rewind(b);
    while (map_row(b,name,&v)) ++m;
    if (n!=m) die("resident symbol count changed");
    close_file(a); close_file(b);
}
static struct layout resident_layout(const char *map, const char *image,
                                     word cap, unsigned int count)
{
    FILE *f = open_file(image, "rb"), *m = open_file(map, "r");
    struct layout l;
    word mark = map_required(m, opt.symbol);
    word origin = map_required(m, "_start");
    word base = opt.dynamic ? 0UL : map_required(m, opt.window);
    check(ovl_dxr_layout(f, 1, &l, 0));
    check(ovl_resident_layout(&l, origin, mark, base, cap, count, opt.dynamic));
    if (l.extent > opt.budget) {
        fprintf(stderr, "ovlpack: rounded resident extent %llu exceeds user budget %llu\n",
                (unsigned long long)l.extent, (unsigned long long)opt.budget);
        exit(1);
    }
    close_file(f); close_file(m);
    validate_map(map, l.base, cap);
    return l;
}
static void hash_map(struct ovlhash *s)
{
    FILE *f=open_file(opt.map,"rb");
    int c;
    while ((c=fgetc(f))!=EOF) ovlhash_byte(s,(unsigned int)c);
    if (ferror(f)) die("map hash read failed");
    close_file(f);
}
static void configure_order(unsigned int count,word cap)
{
    unsigned int i,j,seen=0;
    const char *p;
    char *end;
    word n,tail;
    for (i=0;i<count;++i) { order[i]=i; limits[i]=cap; }
    if (opt.order_spec) {
        p=opt.order_spec;
        for (i=0;i<count;++i) {
            if (!isdigit((unsigned char)*p)) die("invalid stream order");
            n=strtoul(p,&end,10);
            if (n>=count || (seen&(1U<<(unsigned int)n)))
                die("stream order is not a permutation");
            seen|=1U<<(unsigned int)n; order[i]=(unsigned int)n;
            if (i+1U==count ? *end!=0 : *end!=',')
                die("invalid stream order length");
            p=end+1;
        }
    }
    seen=0;
    for (j=0;j<opt.tail_count;++j) {
        p=opt.tails[j];
        if (!isdigit((unsigned char)*p)) die("invalid live tail");
        n=strtoul(p,&end,10);
        if (*end!=':' || n>=count || (seen&(1U<<(unsigned int)n)))
            die("invalid or duplicate live tail");
        tail=number(end+1,10);
        if (!tail || tail>=cap) die("invalid live tail size");
        seen|=1U<<(unsigned int)n;
        limits[n]=cap-tail;
    }
}
static void write_manifest(const char *path,unsigned int count)
{
    FILE *f=open_file(path,"w");
    unsigned int i;
    if (fprintf(f,"\t.data\n\t.globl %s\n%s:\n",opt.symbol,opt.symbol)<0)
        die("manifest write failed");
    for (i=0;i<HEADER+count*RECORD;++i)
        if (fprintf(f,"\t.word 0o%012llo\n",(unsigned long long)manifest[i])<0)
            die("manifest write failed");
    close_file(f);
}
static void path_join(char *dst,const char *dir,const char *name)
{
    size_t a=strlen(dir), b=strlen(name);
    if (a+b+2U>PATH_SIZE) die("path too long");
    memcpy(dst,dir,a); dst[a]='/'; memcpy(dst+a+1U,name,b+1U);
}
static void overlay_path(char *dst,unsigned int id,const char *suffix)
{
    char name[32];
    (void)snprintf(name,sizeof(name),"overlay-%u.%s",id,suffix);
    path_join(dst,opt.out,name);
}
static void link_overlay(unsigned int id,word base)
{
    char radix[16];
    pid_t pid, got;
    int status;
    overlay_path(input_path,id,"dxr");
    overlay_path(output_path,id,"map");
    (void)snprintf(radix,sizeof(radix),"%llo",(unsigned long long)base);
    pid=fork();
    if (pid<0) die("cannot start DLINK");
    if (!pid) {
        execlp(opt.linker,opt.linker,"-b",radix,"-A",opt.map,"--pure",
               "-o",input_path,"-M",output_path,opt.objects[id],(char *)0);
        perror(opt.linker); _exit(127);
    }
    do { got=waitpid(pid,&status,0); } while (got<0 && errno==EINTR);
    if (got!=pid || !WIFEXITED(status) || WEXITSTATUS(status))
        die("overlay link failed");
}
static void measure_overlay(unsigned int id)
{
    FILE *f;
    struct layout l;
    word *r = manifest + HEADER + id * RECORD;
    overlay_path(input_path, id, "dxr");
    f = open_file(input_path, "rb");
    check(ovl_dxr_layout(f, 0, &l, &r[3]));
    if (l.image > limits[id])
        die("overlay exceeds allowed live-tail bound");
    r[2] = l.entry;
    r[1] = l.image;
    close_file(f);
}

static void build(void)
{
    unsigned int n = opt.objects_count, i, j;
    struct layout l = resident_layout(opt.map, opt.image, opt.capacity, n);
    word zero[HEADER] = {0, 0, 0, 0};
    FILE *f, *in;
    struct ovlhash sha;

    configure_order(n, opt.capacity);
    if (mkdir(opt.out, 0777) != 0)
        file_error(opt.out);
    for (i = 0U; i < n; ++i) {
        link_overlay(i, l.base);
        measure_overlay(i);
    }
    check(ovl_directory(manifest, order, n, l.base, opt.capacity));
    ovlhash_init(&sha); hash_map(&sha);
    for (i = HEADER; i < HEADER + n * RECORD; ++i)
        ovl_hash_word(&sha, manifest[i]);
    path_join(output_path, opt.out, "DOVL");
    f = open_file(output_path, "wb");
    if (ovl_write(f, zero, HEADER) != 0)
        die("word write failed");
    for (i = 0U; i < n; ++i) {
        j = order[i];
        overlay_path(input_path, j, "dxr");
        in = open_file(input_path, "rb");
        check(ovl_emit_payload(in, f, manifest + HEADER + j * RECORD, &sha));
        close_file(in);
    }
    manifest[1] = ovlhash_identity(&sha);
    if (ovl_seek(f, 0UL) != 0 || ovl_write(f, manifest, HEADER) != 0)
        die("header write failed");
    close_file(f);
    path_join(output_path, opt.out, "manifest.s");
    write_manifest(output_path, n);
    printf("DOVL: base=%06llo capacity=%llu overlays=%u file_words=%llu identity=%012llo\n",
           (unsigned long long)l.base, (unsigned long long)opt.capacity, n, (unsigned long long)(manifest[3] & HALF), (unsigned long long)manifest[1]);
}

static void verify(void)
{
    FILE *f = open_file(opt.bundle, "rb"), *a, *b;
    unsigned int n;
    word cap;
    struct layout l, m;

    check(ovl_bundle_header(f, manifest));
    n = (unsigned int)(manifest[3] >> 18);
    cap = manifest[2] & HALF;
    configure_order(n, cap);
    check(ovl_verify_payloads(f, manifest, order, limits));
    close_file(f);
    compare_maps();
    l = resident_layout(opt.map, opt.image, cap, n);
    m = resident_layout(opt.final_map, opt.final_image, cap, n);
    if (manifest[2] >> 18 != l.base || l.base != m.base ||
        l.manifest != m.manifest || l.extent != m.extent || l.words != m.words)
        die("resident layout changed");
    a = open_file(opt.image, "rb"); b = open_file(opt.final_image, "rb");
    check(ovl_verify_relink(a, b, &l, manifest));
    close_file(a); close_file(b);
    printf("DOVL resident verified: rounded user extent %llu words\n", (unsigned long long)l.extent);
}
static const char *value(int argc,char **argv,int *i)
{
    if (++*i>=argc) die("missing option value");
    return argv[*i];
}
static void usage(void)
{
    puts("usage: ovlpack --placeholder FILE --count N [--manifest-symbol NAME]\n"
         "       ovlpack --resident-map MAP --resident-image DXR --capacity WORDS\n"
         "           --dlink LINKER --out DIR [options] OBJECT ...\n"
         "       ovlpack --verify-bundle DOVL --resident-map MAP --resident-image DXR\n"
         "           --final-map MAP --final-image DXR [options]\n"
         "options: --manifest-symbol NAME --window-symbol NAME --dynamic-window\n"
         "         --stream-order IDS --live-tail ID:WORDS --max-user-words WORDS");
}
int main(int argc,char **argv)
{
    int i;
    const char *a;
    word n;
    opt.budget=16384; opt.symbol="overlay_manifest"; opt.window="overlay_window";
    for (i=1;i<argc;++i) {
        a=argv[i];
#define ARG(s,field) if (!strcmp(a,s)) opt.field=value(argc,argv,&i)
        if (!strcmp(a,"--help")) { usage(); return 0; }
        else ARG("--placeholder",placeholder);
        else ARG("--resident-map",map);
        else ARG("--resident-image",image);
        else ARG("--verify-bundle",bundle);
        else ARG("--final-map",final_map);
        else ARG("--final-image",final_image);
        else ARG("--dlink",linker);
        else ARG("--out",out);
        else ARG("--manifest-symbol",symbol);
        else ARG("--window-symbol",window);
        else ARG("--stream-order",order_spec);
        else if (!strcmp(a,"--count")) {
            n=number(value(argc,argv,&i),10);
            if (!n || n>MAX_COUNT) die("invalid overlay count");
            opt.count=(unsigned int)n;
        } else if (!strcmp(a,"--capacity"))
            opt.capacity=number(value(argc,argv,&i),10);
        else if (!strcmp(a,"--max-user-words"))
            opt.budget=number(value(argc,argv,&i),10);
        else if (!strcmp(a,"--dynamic-window")) opt.dynamic=1;
        else if (!strcmp(a,"--live-tail")) {
            if (opt.tail_count==MAX_COUNT) die("too many tail reservations");
            opt.tails[opt.tail_count++]=value(argc,argv,&i);
        } else if (*a=='-') die("unknown option");
        else {
            if (opt.objects_count==MAX_COUNT) die("too many overlays");
            opt.objects[opt.objects_count++]=a;
        }
#undef ARG
    }
    if (!symbol_ok(opt.symbol) || !symbol_ok(opt.window)) die("invalid symbol name");
    if (opt.budget<1024 || opt.budget>16384 || opt.budget%1024)
        die("user budget must be a whole 1K allocation within 16K");
    if (opt.placeholder) {
        if (!opt.count || opt.objects_count || opt.bundle)
            die("placeholder requires count 1..16 and no objects");
        write_manifest(opt.placeholder,opt.count);
    } else if (opt.bundle) {
        if (!opt.map || !opt.image || !opt.final_map || !opt.final_image)
            die("verify requires old and final resident map/image");
        verify();
    } else {
        if (!opt.map || !opt.image || !opt.capacity || !opt.linker ||
            !opt.out || !opt.objects_count) { usage(); return 1; }
        build();
    }
    return 0;
}
