#include "gb_pixels.h"
#include <string.h>

#define SUB 256

typedef struct { int32_t x,y; uint8_t rgba[4]; } Point;

static bool reject(GbPixels *p,GbResult error)
{
    p->last_sink_error=error;
    return false;
}

static bool state(void *user,const GbHardwareState *s)
{
    GbPixels *p=user;
    if(!s)return reject(p,GB_ERR_BAD_POINTER);
    if(s->viewport_width!=GB_VIEWPORT_W || s->viewport_height!=GB_VIEWPORT_H ||
       s->depth_test || s->depth_write || s->blend_mode!=GB_BLEND_OPAQUE ||
       s->texture_enabled || s->texture_slot!=0xffffu)
        return reject(p,GB_ERR_UNSUPPORTED);
    return true;
}

static bool matrix(void *user,GbMatrixSpace space,const float *m)
{
    GbPixels *p=user;
    if(!m)return reject(p,GB_ERR_BAD_POINTER);
    if(space!=GB_MATRIX_MODELVIEW && space!=GB_MATRIX_PROJECTION)
        return reject(p,GB_ERR_UNSUPPORTED);
    for(unsigned i=0;i<16;i++)
        if(m[i]!=(i%5==0 ? 1.0f : 0.0f))return reject(p,GB_ERR_UNSUPPORTED);
    return true;
}

static bool clear(void *user,uint32_t rgba,uint32_t mask)
{
    GbPixels *p=user;
    if(mask!=GB_GL_COLOR_BUFFER_BIT)return reject(p,GB_ERR_UNSUPPORTED);
    for(uint32_t i=0;i<GB_PIXELS_BYTES;i+=4) {
        p->rgba[i]=(uint8_t)(rgba>>24); p->rgba[i+1]=(uint8_t)(rgba>>16);
        p->rgba[i+2]=(uint8_t)(rgba>>8); p->rgba[i+3]=(uint8_t)rgba;
    }
    p->triangles=0;
    p->frame_open=true;
    return true;
}

static bool ndc(float x) { return x>=-1.0f && x<=1.0f; }
static bool unit(float x) { return x>=0.0f && x<=1.0f; }
static uint8_t color8(float x) { return (uint8_t)((double)x*255.0+0.5); }

static bool project(const GbVertex *v,Point *q)
{
    if(!ndc(v->x) || !ndc(v->y) || !ndc(v->z) ||
       !unit(v->r) || !unit(v->g) || !unit(v->b) || !unit(v->a))return false;
    q->x=(int32_t)(((double)v->x+1.0)*(GB_VIEWPORT_W*SUB/2)+0.5);
    q->y=(int32_t)((1.0-(double)v->y)*(GB_VIEWPORT_H*SUB/2)+0.5);
    q->rgba[0]=color8(v->r); q->rgba[1]=color8(v->g);
    q->rgba[2]=color8(v->b); q->rgba[3]=color8(v->a);
    return true;
}

static int64_t edge(Point a,Point b,int32_t x,int32_t y)
{
    return (int64_t)(b.x-a.x)*(y-a.y)-(int64_t)(b.y-a.y)*(x-a.x);
}

static bool top_left(Point a,Point b) { return b.y<a.y || (b.y==a.y && b.x>a.x); }
static int32_t min2(int32_t a,int32_t b) { return a<b?a:b; }
static int32_t max2(int32_t a,int32_t b) { return a>b?a:b; }

static void triangle(GbPixels *p,Point a,Point b,Point c)
{
    int64_t area=edge(a,b,c.x,c.y);
    if(!area)return;
    if(area<0) { Point swap=b; b=c; c=swap; area=-area; }
    const int32_t left=max2(0,min2(a.x,min2(b.x,c.x))/SUB);
    const int32_t top=max2(0,min2(a.y,min2(b.y,c.y))/SUB);
    const int32_t right=min2(GB_VIEWPORT_W-1,max2(a.x,max2(b.x,c.x))/SUB);
    const int32_t bottom=min2(GB_VIEWPORT_H-1,max2(a.y,max2(b.y,c.y))/SUB);
    const int64_t ta=top_left(b,c)?0:1,tb=top_left(c,a)?0:1,tc=top_left(a,b)?0:1;
    for(int32_t y=top;y<=bottom;y++) {
        for(int32_t x=left;x<=right;x++) {
            const int32_t sx=x*SUB+SUB/2,sy=y*SUB+SUB/2;
            const int64_t wa=edge(b,c,sx,sy),wb=edge(c,a,sx,sy),wc=edge(a,b,sx,sy);
            if(wa<ta || wb<tb || wc<tc)continue;
            uint8_t *d=p->rgba+(uint32_t)y*GB_PIXELS_STRIDE+(uint32_t)x*4u;
            for(unsigned k=0;k<4;k++)
                d[k]=(uint8_t)((wa*a.rgba[k]+wb*b.rgba[k]+wc*c.rgba[k]+area/2)/area);
        }
    }
}

static bool draw(void *user,const GbHardwareState *s,const GbVertex *v,uint32_t nv,
                 const uint16_t *ix,uint32_t ni)
{
    GbPixels *p=user;
    Point projected[GB_PIXELS_MAX_TRIANGLES*3u];
    if(!state(user,s))return false;
    if(!p->frame_open)return reject(p,GB_ERR_STATE);
    if(!v || !ix)return reject(p,GB_ERR_BAD_POINTER);
    if(ni==0 || ni%3u!=0)return reject(p,GB_ERR_BAD_VALUE);
    if(nv==0 || nv>GB_MAX_DRAW_INDICES || p->triangles>GB_PIXELS_MAX_TRIANGLES ||
       ni/3u>GB_PIXELS_MAX_TRIANGLES-p->triangles)return reject(p,GB_ERR_OUT_OF_RANGE);
    /* Validate the entire submission before touching any framebuffer pixel. */
    for(uint32_t i=0;i<ni;i++) {
        if(ix[i]>=nv)return reject(p,GB_ERR_OUT_OF_RANGE);
        if(!project(&v[ix[i]],&projected[i]))return reject(p,GB_ERR_BAD_VALUE);
    }
    for(uint32_t i=0;i<ni;i+=3u)triangle(p,projected[i],projected[i+1],projected[i+2]);
    p->triangles+=ni/3u;
    return true;
}

static bool flush(void *user)
{
    GbPixels *p=user;
    /* Rasterization is synchronous. Only an initialized frame can flush. */
    return p->frame_open || reject(p,GB_ERR_STATE);
}

static bool present(void *user)
{
    GbPixels *p=user;
    if(!p->deliver)return reject(p,GB_ERR_SINK);
    if(!p->frame_open)return reject(p,GB_ERR_STATE);
    uint64_t hash=UINT64_C(14695981039346656037);
    for(uint32_t i=0;i<GB_PIXELS_BYTES;i++)hash=(hash^p->rgba[i])*UINT64_C(1099511628211);
    const GbPixelFrame frame={p->rgba,GB_VIEWPORT_W,GB_VIEWPORT_H,GB_PIXELS_STRIDE,GB_PIXELS_BYTES,hash};
    if(!p->deliver(p->user,&frame))return reject(p,GB_ERR_SINK);
    p->frame_open=false;
    return true;
}

GbResult gb_pixels_attach(GbContext *ctx,GbPixels *sink,GbPixelPresent deliver,void *user)
{
    if(!ctx || !sink)return GB_ERR_BAD_POINTER;
    if(!deliver)return GB_ERR_SINK;
    memset(sink,0,sizeof(*sink));
    sink->deliver=deliver;
    sink->user=user;
    const GbSinkOps ops={sink,state,matrix,NULL,clear,draw,flush,present};
    gb_init(ctx,&ops);
    ctx->color_only=true;
    return GB_OK;
}
