#include "ovlhash.h"
#define MASK32 0xffffffffUL
#define R(x,n) (((x) >> (n)) | (((x) << (32U-(n))) & MASK32))
static const unsigned long k[64] = {
    0x428a2f98UL,0x71374491UL,0xb5c0fbcfUL,0xe9b5dba5UL,
    0x3956c25bUL,0x59f111f1UL,0x923f82a4UL,0xab1c5ed5UL,
    0xd807aa98UL,0x12835b01UL,0x243185beUL,0x550c7dc3UL,
    0x72be5d74UL,0x80deb1feUL,0x9bdc06a7UL,0xc19bf174UL,
    0xe49b69c1UL,0xefbe4786UL,0x0fc19dc6UL,0x240ca1ccUL,
    0x2de92c6fUL,0x4a7484aaUL,0x5cb0a9dcUL,0x76f988daUL,
    0x983e5152UL,0xa831c66dUL,0xb00327c8UL,0xbf597fc7UL,
    0xc6e00bf3UL,0xd5a79147UL,0x06ca6351UL,0x14292967UL,
    0x27b70a85UL,0x2e1b2138UL,0x4d2c6dfcUL,0x53380d13UL,
    0x650a7354UL,0x766a0abbUL,0x81c2c92eUL,0x92722c85UL,
    0xa2bfe8a1UL,0xa81a664bUL,0xc24b8b70UL,0xc76c51a3UL,
    0xd192e819UL,0xd6990624UL,0xf40e3585UL,0x106aa070UL,
    0x19a4c116UL,0x1e376c08UL,0x2748774cUL,0x34b0bcb5UL,
    0x391c0cb3UL,0x4ed8aa4aUL,0x5b9cca4fUL,0x682e6ff3UL,
    0x748f82eeUL,0x78a5636fUL,0x84c87814UL,0x8cc70208UL,
    0x90befffaUL,0xa4506cebUL,0xbef9a3f7UL,0xc67178f2UL
};

static void transform(struct ovlhash *s)
{
    unsigned long w[16], a,b,c,d,e,f,g,h,t,u,x,y;
    unsigned int i,j;
    for (i=0;i<16U;++i) {
        j=4U*i;
        w[i]=((unsigned long)s->block[j]<<24) |
            ((unsigned long)s->block[j+1U]<<16) |
            ((unsigned long)s->block[j+2U]<<8) | s->block[j+3U];
    }
    a=s->h[0]; b=s->h[1]; c=s->h[2]; d=s->h[3];
    e=s->h[4]; f=s->h[5]; g=s->h[6]; h=s->h[7];
    for (i=0;i<64U;++i) {
        j=i&15U;
        if (i>=16U) {
            x=w[(i-15U)&15U]; y=w[(i-2U)&15U];
            w[j]=(w[j]+(R(x,7)^R(x,18)^(x>>3))+
                w[(i-7U)&15U]+(R(y,17)^R(y,19)^(y>>10)))&MASK32;
        }
        t=(h+(R(e,6)^R(e,11)^R(e,25))+((e&f)^((~e)&g))+
            k[i]+w[j])&MASK32;
        u=((R(a,2)^R(a,13)^R(a,22))+((a&b)^(a&c)^(b&c)))&MASK32;
        h=g; g=f; f=e; e=(d+t)&MASK32;
        d=c; c=b; b=a; a=(t+u)&MASK32;
    }
    s->h[0]=(s->h[0]+a)&MASK32; s->h[1]=(s->h[1]+b)&MASK32;
    s->h[2]=(s->h[2]+c)&MASK32; s->h[3]=(s->h[3]+d)&MASK32;
    s->h[4]=(s->h[4]+e)&MASK32; s->h[5]=(s->h[5]+f)&MASK32;
    s->h[6]=(s->h[6]+g)&MASK32; s->h[7]=(s->h[7]+h)&MASK32;
}
void ovlhash_init(struct ovlhash *s)
{
    s->h[0]=0x6a09e667UL; s->h[1]=0xbb67ae85UL;
    s->h[2]=0x3c6ef372UL; s->h[3]=0xa54ff53aUL;
    s->h[4]=0x510e527fUL; s->h[5]=0x9b05688cUL;
    s->h[6]=0x1f83d9abUL; s->h[7]=0x5be0cd19UL;
    s->bytes_lo=s->bytes_hi=0; s->used=0;
}
void ovlhash_byte(struct ovlhash *s, unsigned int b)
{
    s->bytes_lo=(s->bytes_lo+1UL)&MASK32;
    if (!s->bytes_lo) s->bytes_hi=(s->bytes_hi+1UL)&MASK32;
    s->block[s->used++]=(unsigned char)(b&255U);
    if (s->used==64U) { transform(s); s->used=0; }
}
ovl_word ovlhash_identity(struct ovlhash *s)
{
    unsigned long hi,lo;
    int i;
    hi=((s->bytes_hi<<3)|(s->bytes_lo>>29))&MASK32;
    lo=(s->bytes_lo<<3)&MASK32;
    ovlhash_byte(s,128U);
    while (s->used!=56U) ovlhash_byte(s,0U);
    for (i=24;i>=0;i-=8) ovlhash_byte(s,(unsigned int)(hi>>i)&255U);
    for (i=24;i>=0;i-=8) ovlhash_byte(s,(unsigned int)(lo>>i)&255U);
    /* Low 36 bits of the first five digest octets. */
    return ((ovl_word)(s->h[0]&0x0fffffffUL)<<8)|(s->h[1]>>24);
}
