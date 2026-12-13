/* Host-only stack Policy over final, ABI-conforming PDP-6 machine code.
 * Ordinary memory accesses must obey the ABI (no SP/code/return-word
 * aliases or unallocated stack writes). This is not a code sandbox.
 * Unknown control flow or stack effects are errors, never estimates. */
#include "dobj.h"
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>

#define STACK_ORIGIN_V2 020UL
#define STACK_HALF_V2 0777777UL
#define STACK_SP_V2 017U
#define STACK_MAX_STACK_V2 1024
#define STACK_RET_REG_V2 6U
#define STACK_RET_ROOT_V2 (-2)
#define STACK_RET_AC6_V2 (-1)
#define STACK_PRED_NONE_V2 (-3L)
#define STACK_PRED_ENTRY_V2 (-2L)
#define STACK_PRED_MULTI_V2 (-1L)

struct stack_insn_v2 {
    unsigned int op, ac, indirect, index;
    unsigned long y;
};
struct stack_summary_v2 {
    unsigned short peak;
    unsigned char state, returns;
};
struct stack_coordinate_v2 {
    short depth, ret;
    unsigned char seen;
};
struct stack_policy_v2 {
    const struct dobj_word *image, *relmap;
    unsigned long size, text, entry;
    struct stack_summary_v2 *summaries;
    long *pred;
    unsigned char *blt;
    unsigned int active;
};
struct stack_walk_v2 {
    struct stack_coordinate_v2 *coords;
    unsigned long *pending;
    unsigned long count;
    int peak, returns;
};

static int stack_fail_v2(unsigned long pc, const char *why)
{
    fprintf(stderr,"stack Policy: %06lo: %s\n",pc,why);
    return -1;
}
static int stack_in_text_v2(const struct stack_policy_v2 *p, unsigned long pc)
{
    return pc >= STACK_ORIGIN_V2 && pc - STACK_ORIGIN_V2 < p->text;
}
static struct stack_insn_v2 stack_decode_v2(const struct stack_policy_v2 *p, unsigned long pc)
{
    struct dobj_word w = p->image[pc-STACK_ORIGIN_V2];
    struct stack_insn_v2 v;
    v.op = (unsigned int)(w.lh >> 9);
    v.ac = (unsigned int)((w.lh >> 5) & 017UL);
    v.indirect = (unsigned int)((w.lh >> 4) & 1UL);
    v.index = (unsigned int)(w.lh & 017UL);
    v.y = w.rh;
    return v;
}
static int stack_match_v2(struct stack_insn_v2 v, unsigned int op, unsigned int ac,
    unsigned int x, unsigned long y)
{
    return v.op == op && v.ac == ac && !v.indirect &&
        v.index == x && v.y == y;
}
static int stack_signed_half_v2(unsigned long n)
{
    return n & 0400000UL ? (int)((long)n - 01000000L) : (int)n;
}
static int stack_relocated_v2(const struct stack_policy_v2 *p, unsigned long pc)
{
    unsigned long n = pc - STACK_ORIGIN_V2, bit = n % 36UL;
    struct dobj_word w = p->relmap[n / 36UL];
    return bit < 18UL ? !!(w.lh & (1UL << (17UL-bit))) :
        !!(w.rh & (1UL << (35UL-bit)));
}
static int stack_stack_constant_v2(const struct stack_policy_v2 *p, unsigned long pc,
    struct stack_insn_v2 v, int *n)
{
    struct dobj_word w;
    if (v.indirect || v.index || !stack_in_text_v2(p,v.y) || stack_relocated_v2(p,v.y))
        return stack_fail_v2(pc,"dynamic/relocated stack adjustment");
    w = p->image[v.y-STACK_ORIGIN_V2];
    if (w.lh != w.rh || w.rh == 0UL || w.rh > STACK_MAX_STACK_V2)
        return stack_fail_v2(pc,"not a bounded equal-half stack adjustment");
    *n = (int)w.rh;
    return 0;
}
/* The two native save/restore BLT setup words must dominate the BLT.
 * A global predecessor check after traversal rejects alternate entry. */
static int stack_stack_blt_v2(struct stack_policy_v2 *p, unsigned long pc,
    int depth, int ret, struct stack_insn_v2 v)
{
    struct stack_insn_v2 a,b;
    int lo,hi;
    if (v.ac || v.indirect || pc < STACK_ORIGIN_V2+2 || !stack_in_text_v2(p,pc-2))
        return stack_fail_v2(pc,"unsupported BLT");
    a=stack_decode_v2(p,pc-2); b=stack_decode_v2(p,pc-1);
    if (a.op==0201 && a.ac==0 && !a.indirect && a.index==STACK_SP_V2 &&
        stack_match_v2(b,0505,0,0,010) && v.index==STACK_SP_V2) {
        lo=stack_signed_half_v2(a.y); hi=stack_signed_half_v2(v.y);
        if (lo < 1-depth || lo > hi || hi > 0 || hi-lo >= 7)
            return stack_fail_v2(pc,"BLT save exceeds allocated frame");
        if (ret >= 0 && lo <= ret-depth && ret-depth <= hi)
            return stack_fail_v2(pc,"BLT overwrites saved return address");
    } else if (stack_match_v2(a,0201,0,0,010) && b.op==0505 &&
               b.ac==0 && !b.indirect && b.index==STACK_SP_V2 &&
               v.index==0 && v.y>=010 && v.y<STACK_SP_V2) {
        lo=stack_signed_half_v2(b.y); hi=lo+(int)v.y-010;
        if (lo < 1-depth || lo > hi || hi > 0)
            return stack_fail_v2(pc,"BLT restore exceeds allocated frame");
    } else return stack_fail_v2(pc,"unrecognized BLT frame idiom");
    p->blt[pc-STACK_ORIGIN_V2]=1;
    return 0;
}
static int stack_skip_condition_v2(unsigned int op)
{
    if (op>=0600 && op<=0677) return (int)(op&6U);
    if ((op>=0300 && op<=0317) || (op&0770U)==0330 ||
        (op&0770U)==0350 || (op&0770U)==0370) return (int)(op&7U);
    return 0;
}
static int stack_ordinary_v2(const struct stack_policy_v2 *p,unsigned long pc,int depth,
    int ret,struct stack_insn_v2 v)
{
    unsigned int op=v.op;
    int pair=(op>=0224 && op<=0237) || op==0244 || op==0245 || op==0246;
    int store=(op==0133 || op==0134 || op==0136 || op==0137 || op==0250 ||
        (op>=0200 && op<=0237 && (op&3U)>=2) ||
        (op>=0270 && op<=0277 && (op&3U)>=2) ||
        (op&0770U)==0350 || (op&0770U)==0370 ||
        (op>=0400 && op<=0577 && (op&3U)>=2));
    if (v.ac==STACK_SP_V2 || (pair && v.ac>=STACK_SP_V2-1))
        return stack_fail_v2(pc,"unrecognized SP register effect");
    if (v.index==STACK_SP_V2 && stack_signed_half_v2(v.y)>0)
        return stack_fail_v2(pc,"access above current stack pointer");
    if (store && !v.indirect && v.index==STACK_SP_V2) {
        int pos=depth+stack_signed_half_v2(v.y);
        if (pos<(ret==STACK_RET_ROOT_V2 ? 1:0) || pos==ret)
            return stack_fail_v2(pc,"direct write outside frame or into return address");
    }
    /* DPB does not overwrite the pointer literal. Pointer targets and
     * other indexed data aliases remain the trusted ABI's responsibility. */
    if (store && !v.indirect && !v.index && op!=0137 &&
        (v.y==STACK_SP_V2 || stack_in_text_v2(p,v.y))) return stack_fail_v2(pc,"direct write to SP or TEXT");
    if ((op>=0133 && op<=0137) || (op>=0200 && op<=0237) ||
        op==0240 || op==0241 || op==0242 || op==0244 || op==0245 ||
        op==0246 || op==0250 || (op>=0270 && op<=0277) ||
        (op>=0300 && op<=0317) || (op&0770U)==0330 ||
        (op&0770U)==0350 || (op&0770U)==0370 ||
        (op>=0400 && op<=0677)) return 0;
    return stack_fail_v2(pc,"unsupported instruction");
}
static void stack_predecessor_v2(struct stack_policy_v2 *p,unsigned long dst,long src)
{
    long *prev=&p->pred[dst-STACK_ORIGIN_V2];
    if (*prev==STACK_PRED_NONE_V2) *prev=src;
    else if (*prev!=src) *prev=STACK_PRED_MULTI_V2;
}
/* Each instruction is queued once per function summary. Equal-height
 * loops terminate; any incompatible merge fails before publication. */
static int stack_edge_v2(struct stack_policy_v2 *p,struct stack_walk_v2 *w,long src,unsigned long dst,
    int depth,int ret)
{
    struct stack_coordinate_v2 *c;
    if (!stack_in_text_v2(p,dst)) return stack_fail_v2(dst,"control leaves TEXT");
    stack_predecessor_v2(p,dst,src);
    c=&w->coords[dst-STACK_ORIGIN_V2];
    if (c->seen) {
        if (c->depth!=depth || c->ret!=ret)
            return stack_fail_v2(dst,"inconsistent stack heights / stack-changing cycle");
        return 0;
    }
    c->seen=1; c->depth=(short)depth; c->ret=(short)ret;
    w->pending[w->count++]=dst;
    return 0;
}
static int stack_peak_v2(struct stack_walk_v2 *w,unsigned long pc,int n)
{
    if (n>STACK_MAX_STACK_V2) return stack_fail_v2(pc,"stack bound exceeds supported DXR limit");
    if (n>w->peak) w->peak=n;
    return 0;
}
static int stack_summarize_v2(struct stack_policy_v2 *p,unsigned long entry)
{
    struct stack_summary_v2 *s;
    struct stack_walk_v2 w;
    int rc=-1;
    if (!stack_in_text_v2(p,entry)) return stack_fail_v2(entry,"call outside TEXT");
    s=&p->summaries[entry-STACK_ORIGIN_V2];
    if (s->state==1) return stack_fail_v2(entry,"recursive call graph");
    if (s->state==2) return 0;
    if (p->active>=STACK_MAX_STACK_V2) return stack_fail_v2(entry,"call chain exceeds supported DXR limit");
    s->state=1; ++p->active;
    w.count=0; w.peak=0; w.returns=0;
    w.coords=calloc((size_t)p->text,sizeof(*w.coords));
    w.pending=malloc((size_t)p->text*sizeof(*w.pending));
    if (!w.coords || !w.pending) { stack_fail_v2(entry,"out of memory"); goto done; }
    if (stack_edge_v2(p,&w,STACK_PRED_ENTRY_V2,entry,0,entry==p->entry?STACK_RET_ROOT_V2:0)) goto done;
    while (w.count) {
        unsigned long pc=w.pending[--w.count];
        struct stack_coordinate_v2 c=w.coords[pc-STACK_ORIGIN_V2];
        struct stack_insn_v2 v=stack_decode_v2(p,pc);
        unsigned int op=v.op;
        int depth=c.depth,ret=c.ret,cond,n,floor;
        if (stack_peak_v2(&w,pc,depth)) goto done;
        /* KCC register-argument homes temporarily move the return word
         * to AC6. No call or clobber is admitted during that interval. */
        if (ret==STACK_RET_AC6_V2) {
            if (stack_match_v2(v,0254,0,STACK_RET_REG_V2,0)) {
                if (depth!=-1) { stack_fail_v2(pc,"unbalanced KCC register return"); goto done; }
                w.returns=1; continue;
            }
            if (!(((op==0270 || op==0274) && v.ac==STACK_SP_V2) ||
                  (op==0202 && v.ac>=1 && v.ac<=4 && !v.indirect && v.index==STACK_SP_V2) ||
                  stack_match_v2(v,0261,STACK_SP_V2,0,STACK_RET_REG_V2))) {
                stack_fail_v2(pc,"operation while return address is in AC6"); goto done;
            }
        }
        if (op==0260) {
            struct stack_summary_v2 *callee;
            if (v.ac!=STACK_SP_V2 || v.indirect || v.index) { stack_fail_v2(pc,"indirect/nonstandard call"); goto done; }
            if (stack_summarize_v2(p,v.y)) goto done;
            callee=&p->summaries[v.y-STACK_ORIGIN_V2];
            if (stack_peak_v2(&w,pc,depth+1+callee->peak)) goto done;
            if (callee->returns && stack_edge_v2(p,&w,(long)pc,pc+1,depth,ret)) goto done;
            continue;
        }
        if (op==0263) {
            if (!stack_match_v2(v,0263,STACK_SP_V2,0,0) || depth || ret!=0) { stack_fail_v2(pc,"unbalanced/nonstandard return"); goto done; }
            w.returns=1; continue;
        }
        if (op==0261 || op==0262) {
            if (v.ac!=STACK_SP_V2 || (op==0262 && (v.indirect || v.index || v.y>=STACK_SP_V2))) {
                stack_fail_v2(pc,"nonstandard PUSH/POP destination"); goto done;
            }
            if (op==0261 && v.index==STACK_SP_V2 && stack_signed_half_v2(v.y)>0) {
                stack_fail_v2(pc,"PUSH reads above allocated frame"); goto done;
            }
            if (op==0261) { ++depth; if (ret==STACK_RET_AC6_V2) ret=depth; }
            else {
                if (depth==ret) {
                    if (v.y!=STACK_RET_REG_V2) { stack_fail_v2(pc,"POP removes return address without preserving it"); goto done; }
                    ret=STACK_RET_AC6_V2;
                }
                --depth;
            }
        } else if ((op==0270 || op==0274) && v.ac==STACK_SP_V2) {
            if (stack_stack_constant_v2(p,pc,v,&n)) goto done;
            depth+=op==0270?n:-n;
        } else if (op==0251) {
            if (stack_stack_blt_v2(p,pc,depth,ret,v)) goto done;
        } else if (op==040) {
            /* EXIT never returns. HALT is treated as returning because
             * a denied request may fail; kernel uses a separate stack. */
            continue;
        } else if (op>=041 && op<=077 && op!=043 && op!=044 && op!=065) {
            /* Native UUOs return with user AC17 unchanged. */
        } else if (op==0254) {
            if (v.ac==4) continue;
            if (v.ac || v.indirect || v.index) { stack_fail_v2(pc,"computed or nonstandard JRST"); goto done; }
            if (stack_edge_v2(p,&w,(long)pc,v.y,depth,ret)) goto done;
            continue;
        } else if ((op&0770U)==0320 || (op&0770U)==0340 ||
                   (op&0770U)==0360 || op==0252 || op==0253) {
            if (v.ac==STACK_SP_V2 || v.indirect || v.index) { stack_fail_v2(pc,"computed or SP-modifying jump"); goto done; }
            cond=(op==0252 || op==0253)?1:(int)(op&7U);
            if (cond && stack_edge_v2(p,&w,(long)pc,v.y,depth,ret)) goto done;
            if (cond!=4 && stack_edge_v2(p,&w,(long)pc,pc+1,depth,ret)) goto done;
            continue;
        } else if (stack_ordinary_v2(p,pc,depth,ret,v)) goto done;
        floor=ret==STACK_RET_AC6_V2?-1:(ret==STACK_RET_ROOT_V2?0:ret);
        if (depth<floor) { stack_fail_v2(pc,"stack underflow / discarded return address"); goto done; }
        if (stack_peak_v2(&w,pc,depth)) goto done;
        cond=stack_skip_condition_v2(op);
        if (cond!=4 && stack_edge_v2(p,&w,(long)pc,pc+1,depth,ret)) goto done;
        if (cond && stack_edge_v2(p,&w,(long)pc,pc+2,depth,ret)) goto done;
    }
    s->peak=(unsigned short)w.peak; s->returns=(unsigned char)w.returns;
    s->state=2; rc=0;
done:
    free(w.coords); free(w.pending); --p->active;
    return rc;
}
static int p10stack_bound_v2(const struct dobj_word *image,
    const struct dobj_word *relmap,unsigned long image_words,
    unsigned long text_words,unsigned long entry_offset,unsigned long *stack_words)
{
    struct stack_policy_v2 p;
    unsigned long i;
    int rc=-1;
    if (!image || !relmap || !stack_words || !text_words ||
        text_words>image_words || image_words>STACK_HALF_V2+1-STACK_ORIGIN_V2 || entry_offset>=text_words)
        return stack_fail_v2(STACK_ORIGIN_V2,"invalid native DXR extent or entry");
    p.image=image; p.relmap=relmap; p.size=image_words; p.text=text_words;
    p.entry=STACK_ORIGIN_V2+entry_offset; p.active=0;
    p.summaries=calloc((size_t)text_words,sizeof(*p.summaries));
    p.pred=malloc((size_t)text_words*sizeof(*p.pred));
    p.blt=calloc((size_t)text_words,sizeof(*p.blt));
    if (!p.summaries || !p.pred || !p.blt) { stack_fail_v2(p.entry,"out of memory"); goto done; }
    for (i=0;i<text_words;++i) p.pred[i]=STACK_PRED_NONE_V2;
    if (stack_summarize_v2(&p,p.entry)) goto done;
    for (i=0;i<text_words;++i)
        if (p.blt[i] && (i<2 || p.pred[i]!=(long)(STACK_ORIGIN_V2+i-1) ||
                         p.pred[i-1]!=(long)(STACK_ORIGIN_V2+i-2))) {
            stack_fail_v2(STACK_ORIGIN_V2+i,"alternate entry bypasses BLT setup"); goto done;
        }
    *stack_words=p.summaries[entry_offset].peak;
    if (!*stack_words) *stack_words=1;
    rc=0;
done:
    free(p.summaries); free(p.pred); free(p.blt);
    return rc;
}
