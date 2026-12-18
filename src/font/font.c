#include "font.h"
#include <string.h>

#define TAG(a,b,c,d) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(c)<<8)|(uint32_t)(d))
static uint32_t u16(const uint8_t *p) { return ((uint32_t)p[0]<<8)|p[1]; }
static uint32_t u32(const uint8_t *p) { return (u16(p)<<16)|u16(p+2); }
static int16_t s16(const uint8_t *p)
{
    const uint32_t a=u16(p);
    return (int16_t)((int32_t)a-(a>=32768u?65536:0));
}
static int scalar(uint32_t c) { return c<=0x10ffffu && (c<0xd800u || c>0xdfffu); }
static int range(size_t n,size_t a,size_t b) { return a<=n && b<=n-a; }
static uint32_t checksum(const uint8_t *p,uint32_t n,int head)
{
    uint32_t sum=0,i=0;
    for(;i+4<=n;i+=4) if(!(head && i==8)) sum+=u32(p+i);
    for(unsigned sh=24;i<n;i++,sh-=8)sum+=(uint32_t)p[i]<<sh;
    return sum;
}
static uint32_t loc(const uint8_t *p,uint16_t width,uint32_t i)
{
    return width==2?2*u16(p+2*i):u32(p+4*i);
}

static uint32_t end4(const uint8_t *p,uint32_t i) { return u16(p+14+2*i); }
static uint32_t start4(const uint8_t *p,uint32_t n,uint32_t i) { return u16(p+16+2*n+2*i); }
static uint32_t slot4(uint32_t n,uint32_t i) { return 16+6*n+2*i; }
static uint32_t glyph4(const uint8_t *p,uint32_t n,uint32_t i,uint32_t c)
{
    const uint32_t d=u16(p+16+4*n+2*i), off=slot4(n,i), r=u16(p+off);
    if(!r)return (c+d)&0xffffu;
    const uint32_t raw=u16(p+off+r+2*(c-start4(p,n,i)));
    return raw?(raw+d)&0xffffu:0;
}
static NfResult check4(const uint8_t *p,uint32_t len,uint32_t glyphs)
{
    if(len<24 || (len&1u))return NF_CORRUPT;
    const uint32_t twice=u16(p+6), n=twice/2;
    if(!n || (twice&1u) || 16+8*n>len || u16(p+14+2*n))return NF_CORRUPT;
    uint32_t prev=0;
    for(uint32_t i=0;i<n;i++) {
        const uint32_t a=start4(p,n,i), b=end4(p,i), off=slot4(n,i), r=u16(p+off);
        if((i && a<=prev) || a>b)return NF_CORRUPT;
        if(r && ((r&1u) || off+r<16+8*n || !range(len,off+r,2*(b-a+1))))return NF_CORRUPT;
        for(uint32_t c=a;c<=b;c++)if(glyph4(p,n,i,c)>=glyphs)return NF_CORRUPT;
        prev=b;
    }
    return prev==0xffffu?NF_OK:NF_CORRUPT;
}
static NfResult check12(const uint8_t *p,uint32_t len,uint32_t glyphs)
{
    if(len<16 || u16(p+2))return NF_CORRUPT;
    const uint32_t n=u32(p+12);
    if(n>NF_MAX_GROUPS)return NF_LIMIT;
    if(len!=16+12*n)return NF_CORRUPT;
    uint32_t prev=0;
    for(uint32_t i=0;i<n;i++) {
        const uint8_t *g=p+16+12*i;
        const uint32_t a=u32(g), b=u32(g+4), gid=u32(g+8);
        if(!scalar(a)||!scalar(b)||a>b||(a<0xd800u && b>=0xe000u)||
           (i && a<=prev)||gid>=glyphs||b-a>=glyphs-gid)return NF_CORRUPT;
        prev=b;
    }
    return NF_OK;
}
static NfResult cmap_select(NfFont *f,NfSlice cm)
{
    const uint8_t *p=f->data+cm.off;
    if(cm.len<4 || u16(p))return NF_CORRUPT;
    const uint32_t n=u16(p+2);
    if(n>NF_MAX_TABLES)return NF_LIMIT;
    if(!range(cm.len,4,8*n))return NF_CORRUPT;
    unsigned best=0;
    for(uint32_t i=0;i<n;i++) {
        const uint8_t *r=p+4+8*i;
        const uint32_t platform=u16(r), enc=u16(r+2), off=u32(r+4);
        if(off<4+8*n || !range(cm.len,off,2))return NF_CORRUPT;
        const uint32_t fmt=u16(p+off);
        const unsigned rank=fmt==12? (platform==3 && enc==10?4u:platform==0 && (enc==4 || enc==6)?3u:0u)
                           :fmt==4? (platform==3 && enc==1?2u:platform==0 && enc==3?1u:0u):0u;
        if(!rank)continue;
        if(!range(cm.len,off,fmt==12?16u:4u))return NF_CORRUPT;
        const uint32_t len=fmt==12?u32(p+off+4):u16(p+off+2);
        if(!range(cm.len,off,len))return NF_CORRUPT;
        if(rank==best && f->cmap.off!=cm.off+off)return NF_UNSUPPORTED;
        if(rank>best){ best=rank; f->cmap=(NfSlice){cm.off+off,len}; f->cmap_format=(uint16_t)fmt; }
    }
    if(!best)return NF_UNSUPPORTED;
    const uint8_t *q=f->data+f->cmap.off;
    return f->cmap_format==4?check4(q,f->cmap.len,f->glyphs):check12(q,f->cmap.len,f->glyphs);
}

NfResult nf_open(NfFont *out,const uint8_t *p,size_t n)
{
    if(!out)return NF_ARGUMENT;
    *out=(NfFont){0};
    if(!p)return NF_ARGUMENT;
    if(n>NF_MAX_FONT)return NF_LIMIT;
    if(n<12)return NF_TRUNCATED;
    if(u32(p)!=0x10000u)return NF_UNSUPPORTED;
    const uint32_t count=u16(p+4), dir=12+16*count;
    if(!count)return NF_CORRUPT;
    if(count>NF_MAX_TABLES)return NF_LIMIT;
    if(n<dir)return NF_TRUNCATED;
    NfSlice head={0},maxp={0},hhea={0},cm={0};
    NfFont f={0};f.data=p;
    int variable=0;
    for(uint32_t i=0;i<count;i++) {
        const uint8_t *r=p+12+16*i;
        const uint32_t tag=u32(r), off=u32(r+8),len=u32(r+12);
        if(!range(n,off,len))return NF_TRUNCATED;
        if((off&3u) || off<dir)return NF_CORRUPT;
        for(uint32_t j=0;j<i;j++) {
            const uint8_t *s=p+12+16*j;
            const uint32_t a=u32(s+8), b=u32(s+12);
            if(tag==u32(s) || (len && b && off<a+b && a<off+len))return NF_CORRUPT;
        }
        if(checksum(p+off,len,tag==TAG('h','e','a','d'))!=u32(r+4))return NF_CORRUPT;
        const NfSlice s={off,len};
        switch(tag) {
        case TAG('h','e','a','d'): head=s;break;
        case TAG('m','a','x','p'): maxp=s;break;
        case TAG('h','h','e','a'): hhea=s;break;
        case TAG('h','m','t','x'): f.hmtx=s;break;
        case TAG('c','m','a','p'): cm=s;break;
        case TAG('l','o','c','a'): f.loca=s;break;
        case TAG('g','l','y','f'): f.glyf=s;break;
        case TAG('f','v','a','r'):variable=1;break;
        default:break;
        }
    }
    if(variable || !head.off||!maxp.off||!hhea.off||!cm.off||!f.hmtx.off||!f.loca.off||!f.glyf.off)
        return NF_UNSUPPORTED;
    if(head.len<54 || maxp.len<32 || hhea.len<36)return NF_CORRUPT;
    const uint8_t *h=p+head.off, *hh=p+hhea.off, *m=p+maxp.off;
    if(u32(h)!=0x10000u || u32(h+12)!=0x5f0f3cf5u || u32(hh)!=0x10000u ||
       u16(hh+32) || u32(m)!=0x10000u || u16(h+52))return NF_CORRUPT;
    const uint32_t l=u16(h+50);
    if(l>1)return NF_CORRUPT;
    f.units=(uint16_t)u16(h+18); f.glyphs=(uint16_t)u16(m+4);
    f.long_metrics=(uint16_t)u16(hh+34); f.loca_width=(uint16_t)(2+2*l);
    if(f.units<16 || f.units>16384 || !f.glyphs || !f.long_metrics || f.long_metrics>f.glyphs ||
       !range(f.hmtx.len,4u*f.long_metrics,2u*((uint32_t)f.glyphs-f.long_metrics)) ||
       f.loca.len!=((uint32_t)f.glyphs+1)*f.loca_width)return NF_CORRUPT;
    uint32_t prev=loc(p+f.loca.off,f.loca_width,0);
    if(prev)return NF_CORRUPT;
    for(uint32_t i=1;i<=f.glyphs;i++) {
        const uint32_t end=loc(p+f.loca.off,f.loca_width,i);
        if(end<prev || end>f.glyf.len || (end!=prev && end-prev<10u))return NF_CORRUPT;
        prev=end;
    }
    const NfResult r=cmap_select(&f,cm);
    if(r!=NF_OK)return r;
    *out=f; return NF_OK;
}

NfResult nf_lookup(const NfFont *f,uint32_t c,uint16_t *gid)
{
    if(!gid)return NF_ARGUMENT;
    *gid=0;
    if(!f || !f->data || !scalar(c))return NF_ARGUMENT;
    const uint8_t *p=f->data+f->cmap.off;
    uint32_t found=0;
    if(f->cmap_format==12) {
        uint32_t a=0,b=u32(p+12);
        while(a<b) {
            const uint32_t i=a+(b-a)/2; const uint8_t *g=p+16+12*i;
            const uint32_t lo=u32(g),hi=u32(g+4);
            if(c<lo)b=i;else if(c>hi)a=i+1;else {found=u32(g+8)+c-lo;break;}
        }
    } else if(c<=0xffffu) {
        const uint32_t n=u16(p+6)/2;
        uint32_t a=0,b=n;
        while(a<b) { const uint32_t i=a+(b-a)/2; if(end4(p,i)<c)a=i+1;else b=i; }
        if(a<n && c>=start4(p,n,a))found=glyph4(p,n,a,c);
    }
    *gid=(uint16_t)found;return found?NF_OK:NF_MISSING;
}
NfResult nf_metrics(const NfFont *f,uint16_t gid,NfMetrics *out)
{
    if(!out)return NF_ARGUMENT;
    *out=(NfMetrics){0};
    if(!f || !f->data || gid>=f->glyphs)return NF_ARGUMENT;
    const uint8_t *p=f->data+f->hmtx.off;
    if(gid<f->long_metrics){out->advance=(uint16_t)u16(p+4u*gid);out->lsb=s16(p+4u*gid+2);}
    else {out->advance=(uint16_t)u16(p+4u*((uint32_t)f->long_metrics-1));
          out->lsb=s16(p+4u*f->long_metrics+2u*((uint32_t)gid-f->long_metrics));}
    return NF_OK;
}
NfResult nf_outline(const NfFont *f,uint16_t gid,const uint8_t **bytes,size_t *size)
{
    if(!bytes || !size)return NF_ARGUMENT;
    *bytes=NULL;*size=0;
    if(!f || !f->data || gid>=f->glyphs)return NF_ARGUMENT;
    const uint8_t *l=f->data+f->loca.off;
    const uint32_t a=loc(l,f->loca_width,gid),b=loc(l,f->loca_width,(uint32_t)gid+1);
    if(a==b)return NF_EMPTY;
    *bytes=f->data+f->glyf.off+a;*size=b-a;
    return NF_OK;
}

static NfResult image(const uint8_t *p,size_t bytes,size_t stride,uint32_t w,uint32_t h,size_t cap,size_t *span)
{
    /* Called only with nonzero bounded dimensions. Check before multiplying. */
    if(!p || stride<w)return NF_ARGUMENT;
    if(h>1 && stride>(cap-w)/(h-1))return NF_LIMIT;
    *span=(h-1)*stride+w;
    if(*span>bytes)return NF_TRUNCATED;
    if(*span>UINTPTR_MAX-(uintptr_t)p)return NF_LIMIT;
    return NF_OK;
}
NfResult nf_copy_mask(const NfMask *s,const NfAtlas *d,int32_t x,int32_t y,NfStamp *out)
{
    if(!out)return NF_ARGUMENT;
    *out=(NfStamp){0};
    if(!s || !d || !d->w || !d->h)return NF_ARGUMENT;
    if(s->w>NF_MAX_GLYPH_SIDE || s->h>NF_MAX_GLYPH_SIDE || d->w>NF_MAX_ATLAS_SIDE || d->h>NF_MAX_ATLAS_SIDE)
        return NF_LIMIT;
    size_t ss,ds;
    NfResult r=image(d->data,d->bytes,d->stride,d->w,d->h,NF_MAX_ATLAS_SPAN,&ds);
    if(r!=NF_OK)return r;
    if(!s->w || !s->h)return NF_EMPTY;
    r=image(s->data,s->bytes,s->stride,s->w,s->h,NF_MAX_GLYPH_SPAN,&ss);
    if(r!=NF_OK)return r;
    const uintptr_t sa=(uintptr_t)s->data,da=(uintptr_t)d->data;
    if(sa<da+ds && da<sa+ss)return NF_ARGUMENT;
    const int64_t xx=(int64_t)x+s->w,yy=(int64_t)y+s->h;
    if(xx<=0 || yy<=0 || x>=(int32_t)d->w || y>=(int32_t)d->h)return NF_EMPTY;
    const uint32_t x0=x>0?(uint32_t)x:0, y0=y>0?(uint32_t)y:0;
    const uint32_t x1=xx<d->w?(uint32_t)xx:d->w,y1=yy<d->h?(uint32_t)yy:d->h;
    *out=(NfStamp){x0,y0,x1-x0,y1-y0,0};
    for(uint32_t j=y0;j<y1;j++) {
        const uint8_t *p=s->data+(size_t)((int32_t)j-y)*s->stride+(uint32_t)((int32_t)x0-x);
        uint8_t *q=d->data+(size_t)j*d->stride+x0;
        for(uint32_t i=0;i<out->w;i++){q[i]=p[i];out->ink+=(p[i]!=0);}
    }
    return out->ink?NF_OK:NF_EMPTY;
}
