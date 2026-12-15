/*
 * OVLPACK - construct and check DAIMOS DOVL overlay bundles.
 *
 * The resident and overlays are fixed-address DXRs. Only the reserved
 * manifest may change when the resident is relinked. The host driver
 * links objects at the validated window address, then streams payloads
 * from the resulting files. No whole image or symbol table is retained.
 *
 * Host container I/O and process launch are isolated here; the native
 * port must use word streams, S6REC maps and native DLINK.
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
#include "ovlhash.h"

#define MASK 0777777777777UL
#define HALF 0777777UL
#define MAGIC 0445766540000UL
#define DXR 0447062UL
#define ORIGIN 020UL
#define MAX_COUNT 16U
#define HEADER 4U
#define RECORD 4U
#define MANIFEST (HEADER+MAX_COUNT*RECORD)
#define PATH_SIZE 4096U

typedef unsigned long word;
struct options {
    const char *placeholder, *map, *image, *bundle, *final_map, *final_image;
    const char *linker, *out, *symbol, *window, *order_spec;
    const char *objects[MAX_COUNT], *tails[MAX_COUNT];
    unsigned int count, objects_count, tail_count;
    word capacity, budget;
    int dynamic;
};
struct layout {
    word image, bss, text, stack, extent, base, manifest, words;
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
static word read_word(FILE *f)
{
    struct dobj_word w;
    if (dobj_read_word(f,&w)!=0) die("short or noncanonical container word");
    return (w.lh<<18)|w.rh;
}
static void write_word(FILE *f,word w)
{
    if (w>MASK || dobj_write_word(f,dobj_word_halves(w>>18,w&HALF))!=0)
        die("word write failed");
}
static void seek_word(FILE *f,word n)
{
    if (n>HALF*2UL || fseek(f,(long)(n*8UL),SEEK_SET)!=0)
        die("word seek failed");
}
static void end_file(FILE *f)
{
    if (fgetc(f)!=EOF || ferror(f)) die("unexpected file tail");
}
static word number(const char *s,int base)
{
    char *end;
    word n;
    errno=0;
    if (!*s || *s=='-' || *s=='+') die("invalid numeric argument");
    n=strtoul(s,&end,base);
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
static struct layout dxr_layout(FILE *f,int resident)
{
    struct layout l;
    word h=read_word(f), sizes=read_word(f), ts=read_word(f), i;
    if ((h>>18)!=DXR) die("invalid DXR magic");
    l.image=sizes>>18; l.bss=sizes&077777UL;
    l.text=ts>>18; l.stack=ts&HALF;
    if (!l.image || l.text>l.image || !l.stack || l.stack>1024UL)
        die("invalid DXR extent");
    if (resident) {
        if (sizes&(HALF^077777UL)) die("resident must be private");
    } else if ((h&HALF)>=l.image || l.bss || l.text!=l.image)
        die("overlay must contain fixed-base TEXT only");
    l.words=3+l.image+(l.image+35)/36;
    /* Check every container word and exact zero relocation map. */
    for (i=0;i<l.image;++i) (void)read_word(f);
    for (;i<l.words-3;++i)
        if (read_word(f)) die("DXR contains relocation bits");
    end_file(f);
    l.extent=l.base=l.manifest=0;
    return l;
}
static struct layout resident_layout(const char *map,const char *image,
                                     word cap,unsigned int count)
{
    FILE *f=open_file(image,"rb"), *m=open_file(map,"r");
    struct layout l=dxr_layout(f,1);
    word mark=map_required(m,opt.symbol);
    if (map_required(m,"_start")!=ORIGIN || mark<ORIGIN)
        die("resident must have origin 020 and a valid manifest");
    l.manifest=mark-ORIGIN+3UL;
    if (l.manifest+HEADER+count*RECORD>l.image+3UL)
        die("manifest outside resident image");
    l.extent=(ORIGIN+l.image+l.bss+l.stack+1023UL)&~1023UL;
    l.base=opt.dynamic?l.extent:map_required(m,opt.window);
    if (!cap || l.base>=040000UL || cap>040000UL-l.base)
        die("overlay window exceeds logical limit");
    if (!opt.dynamic && (l.base<ORIGIN+l.image ||
                         l.base+cap>ORIGIN+l.image+l.bss))
        die("window outside resident BSS");
    if (opt.dynamic) l.extent=(l.base+cap+1023UL)&~1023UL;
    if (l.extent>opt.budget) {
        fprintf(stderr,"ovlpack: rounded resident extent %lu exceeds user budget %lu\n",
                l.extent,opt.budget);
        exit(1);
    }
    close_file(f); close_file(m);
    validate_map(map,l.base,cap);
    return l;
}
static word checksum_step(word h,word v)
{
    return (((((h<<5)|(h>>31))&MASK)^v)+010001UL)&MASK;
}
static void hash_word(struct ovlhash *s,word v)
{
    unsigned int i;
    for (i=0;i<8U;++i) {
        ovlhash_byte(s,(unsigned int)(v&255UL));
        v>>=8;
    }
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
        if (fprintf(f,"\t.word 0o%012lo\n",manifest[i])<0)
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
    (void)snprintf(radix,sizeof(radix),"%lo",base);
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
    word *r=manifest+HEADER+id*RECORD, i,h=1;
    overlay_path(input_path,id,"dxr");
    f=open_file(input_path,"rb");
    l=dxr_layout(f,0);
    if (l.image>limits[id]) die("overlay exceeds allowed live-tail bound");
    rewind(f); r[2]=read_word(f)&HALF; r[1]=l.image;
    seek_word(f,3);
    for (i=0;i<l.image;++i) h=checksum_step(h,read_word(f));
    r[3]=h;
    close_file(f);
}
static void build(void)
{
    unsigned int n=opt.objects_count,i,j;
    struct layout l=resident_layout(opt.map,opt.image,opt.capacity,n);
    word pos=HEADER,*r,h,v,k;
    FILE *f,*in;
    struct ovlhash sha;
    configure_order(n,opt.capacity);
    if (mkdir(opt.out,0777)!=0) file_error(opt.out);
    for (i=0;i<n;++i) { link_overlay(i,l.base); measure_overlay(i); }
    for (i=0;i<n;++i) {
        r=manifest+HEADER+order[i]*RECORD;
        pos+=RECORD; r[0]=pos; pos+=r[1];
    }
    if (pos>HALF) die("bundle too large");
    manifest[0]=MAGIC; manifest[2]=(l.base<<18)|opt.capacity;
    manifest[3]=((word)n<<18)|pos;
    ovlhash_init(&sha); hash_map(&sha);
    for (i=HEADER;i<HEADER+n*RECORD;++i) hash_word(&sha,manifest[i]);
    path_join(output_path,opt.out,"DOVL");
    f=open_file(output_path,"wb");
    for (i=0;i<HEADER;++i) write_word(f,0);
    for (i=0;i<n;++i) {
        j=order[i]; r=manifest+HEADER+j*RECORD;
        for (k=0;k<RECORD;++k) { write_word(f,r[k]); hash_word(&sha,r[k]); }
        overlay_path(input_path,j,"dxr");
        in=open_file(input_path,"rb"); seek_word(in,3); h=1;
        for (k=0;k<r[1];++k) {
            v=read_word(in); h=checksum_step(h,v);
            write_word(f,v); hash_word(&sha,v);
        }
        if (h!=r[3]) die("overlay changed while packing");
        close_file(in);
    }
    manifest[1]=ovlhash_identity(&sha);
    seek_word(f,0);
    for (i=0;i<HEADER;++i) write_word(f,manifest[i]);
    close_file(f);
    path_join(output_path,opt.out,"manifest.s");
    write_manifest(output_path,n);
    printf("DOVL: base=%06lo capacity=%lu overlays=%u file_words=%lu identity=%012lo\n",
           l.base,opt.capacity,n,pos,manifest[1]);
}
static void verify(void)
{
    FILE *f=open_file(opt.bundle,"rb"), *a,*b;
    unsigned int i,j,n,k;
    word pos=HEADER,total,cap,*r,h,v,x,y,idx;
    struct layout l,m;
    for (i=0;i<HEADER;++i) manifest[i]=read_word(f);
    n=(unsigned int)(manifest[3]>>18); total=manifest[3]&HALF;
    cap=manifest[2]&HALF;
    if (manifest[0]!=MAGIC || !n || n>MAX_COUNT || !cap ||
        total<=HEADER+n*RECORD) die("invalid bundle header");
    configure_order(n,cap);
    for (i=0;i<n;++i) {
        j=order[i]; r=manifest+HEADER+j*RECORD;
        for (k=0;k<RECORD;++k) r[k]=read_word(f);
        pos+=RECORD;
        if (r[0]!=pos || !r[1] || r[1]>limits[j] ||
            r[2]>=r[1] || pos+r[1]>total) die("invalid bundle extent");
        h=1;
        for (idx=0;idx<r[1];++idx) h=checksum_step(h,read_word(f));
        if (h!=r[3]) die("invalid bundle checksum");
        pos+=r[1];
    }
    if (pos!=total) die("unexpected bundle tail");
    end_file(f); close_file(f);
    compare_maps();
    l=resident_layout(opt.map,opt.image,cap,n);
    m=resident_layout(opt.final_map,opt.final_image,cap,n);
    if (manifest[2]>>18!=l.base || l.base!=m.base ||
        l.manifest!=m.manifest || l.extent!=m.extent || l.words!=m.words)
        die("resident layout changed");
    a=open_file(opt.image,"rb"); b=open_file(opt.final_image,"rb");
    for (idx=0;idx<l.words;++idx) {
        x=read_word(a); y=read_word(b);
        if (idx>=l.manifest && idx<l.manifest+HEADER+n*RECORD) {
            v=manifest[idx-l.manifest];
            if (x || y!=v) die("incorrect resident manifest");
        } else if (x!=y) die("resident relink changed more than manifest words");
    }
    end_file(a); end_file(b); close_file(a); close_file(b);
    printf("DOVL resident verified: rounded user extent %lu words\n",l.extent);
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
