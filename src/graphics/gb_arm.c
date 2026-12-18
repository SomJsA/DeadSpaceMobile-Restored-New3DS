#include "gb_arm.h"
#include <string.h>

#if defined(__3DS__) && !defined(GB_ARM_SYNTHETIC)
#define SOURCE GB_ARM_GUEST_DISPATCH
#elif !defined(__3DS__) && defined(GB_ARM_SYNTHETIC)
#define SOURCE GB_ARM_HOST_SYNTHETIC
#else
#error Define GB_ARM_SYNTHETIC only for an isolated host build
#endif

#define FNV_OFFSET UINT64_C(14695981039346656037)
#define FNV_PRIME UINT64_C(1099511628211)
static GbArm *owner;

static GbResult stop(GbArm *b,GbArmEdge e,const char *stage,GbResult rc)
{
    if(rc!=GB_OK && b->fault.code==GB_OK)b->fault=(GbArmFault){rc,e,stage};
    return rc;
}

static GbResult enter(GbArm *b,GbArmEdge e,const char *stage)
{
    if(!b || owner!=b || !b->ctx.initialized)return GB_ERR_NOT_INITIALIZED;
    if(b->in_present || b->fault.code!=GB_OK || b->ctx.blocked)return GB_ERR_BLOCKED;
    if(!e.pc || (e.pc&1u) || !e.lr)return stop(b,e,stage,GB_ERR_BAD_VALUE);
    if(b->ctx.counts.clears!=b->clear_count || b->ctx.counts.presents!=b->present_count ||
       b->ctx.counts.draws<b->base_draws || b->ctx.counts.draws-b->base_draws!=b->draws)
        return stop(b,e,stage,GB_ERR_STATE);
    return GB_OK;
}

static bool consume_frame(void *user,const GbPixelFrame *f)
{
    GbArm *b=user;
    if(!b->in_present || !b->consume || !f || f->rgba!=b->pixels.rgba ||
       f->width!=GB_VIEWPORT_W || f->height!=GB_VIEWPORT_H ||
       f->stride!=GB_PIXELS_STRIDE || f->bytes!=GB_PIXELS_BYTES)return false;
    if(!b->latched && b->draws && b->pixels.triangles) {
        uint64_t before=FNV_OFFSET,after=FNV_OFFSET;
        uint32_t diff=0;
        for(size_t i=0;i<f->bytes;i+=4) {
            if(memcmp(f->rgba+i,b->background,4)!=0)++diff;
            for(size_t j=0;j<4;j++) {
                before=(before^b->background[j])*FNV_PRIME;
                after=(after^f->rgba[i+j])*FNV_PRIME;
            }
        }
        if(after!=f->fnv1a64)return false;
        b->candidate.width=f->width;
        b->candidate.height=f->height;
        b->candidate.stride=f->stride;
        b->candidate.triangles=b->pixels.triangles;
        b->candidate.changed_pixels=diff;
        b->candidate.before_fnv1a64=before;
        b->candidate.after_fnv1a64=after;
    }
    return b->consume(b->user,f);
}

GbResult gb_arm_attach(GbArm *b,GbArmLayout layout,GbPixelPresent consume,void *user)
{
    if(!b)return GB_ERR_BAD_POINTER;
    if(!consume)return GB_ERR_SINK;
    if(owner)return GB_ERR_STATE;
    if(layout.width!=GB_VIEWPORT_W || layout.height!=GB_VIEWPORT_H ||
       layout.stride!=GB_PIXELS_STRIDE || layout.format!=GB_ARM_RGBA8)return GB_ERR_UNSUPPORTED;
    memset(b,0,sizeof(*b));
    b->consume=consume;
    b->user=user;
    GbResult rc=gb_pixels_attach(&b->ctx,&b->pixels,consume_frame,b);
    if(rc==GB_OK)owner=b;
    return rc;
}

void gb_arm_shutdown(GbArm *b)
{
    if(b && owner==b && !b->in_present) {
        gb_shutdown(&b->ctx);
        owner=NULL;
    }
}

GbResult gb_arm_clear(GbArm *b,GbArmEdge e,GBbitfield mask)
{
    GbResult rc=enter(b,e,"clear");
    if(rc!=GB_OK)return rc;
    if(b->clear_count==UINT64_MAX)return stop(b,e,"clear",GB_ERR_OUT_OF_RANGE);
    rc=gb_glClear(mask);
    if(rc!=GB_OK)return stop(b,e,"clear",rc);
    b->clear_count=b->ctx.counts.clears;
    b->base_draws=b->ctx.counts.draws;
    b->draws=0;
    memcpy(b->background,b->pixels.rgba,4);
    return GB_OK;
}

/* Check the exclusive host address span without overflowing either size type. */
static bool span(const void *p,size_t bytes,size_t need,size_t align)
{
    return p && (uintptr_t)p%align==0 && need<=bytes && bytes<=UINTPTR_MAX-(uintptr_t)p;
}

static GbResult array(const GbArmArray *a,GBint size,uint32_t max_index)
{
    const size_t packed=(size_t)size*sizeof(float);
    if(!a || !a->ptr)return GB_ERR_BAD_POINTER;
    if(a->size!=size || a->type!=GB_GL_FLOAT || (a->stride!=0 && a->stride!=(GBsizei)packed))
        return GB_ERR_UNSUPPORTED;
    if(max_index>SIZE_MAX/packed-1 ||
       !span(a->ptr,a->bytes,((size_t)max_index+1)*packed,_Alignof(float)))return GB_ERR_OUT_OF_RANGE;
    return GB_OK;
}

GbResult gb_arm_draw(GbArm *b,GbArmEdge e,GBenum mode,GBint first,GBsizei count,
                     const GbArmArray *pos,const GbArmArray *color,const GbArmIndices *indices)
{
    GbResult rc=enter(b,e,"draw");
    if(rc!=GB_OK)return rc;
    if(mode!=GB_GL_TRIANGLES || (indices && indices->type!=GB_GL_UNSIGNED_SHORT))
        return stop(b,e,"draw format",GB_ERR_UNSUPPORTED);
    if(first<0 || count<0 || count%3 || (indices && first))return stop(b,e,"draw shape",GB_ERR_BAD_VALUE);
    if(!count)return GB_OK;
    if(!b->pixels.frame_open)return stop(b,e,"draw without clear",GB_ERR_STATE);
    if((uint32_t)count>GB_MAX_DRAW_INDICES || b->ctx.counts.draws==UINT64_MAX)
        return stop(b,e,"draw count",GB_ERR_OUT_OF_RANGE);
    uint32_t max_index=0;
    if(indices) {
        if(!span(indices->ptr,indices->bytes,(size_t)count*sizeof(uint16_t),_Alignof(uint16_t)))
            return stop(b,e,"index span",GB_ERR_OUT_OF_RANGE);
        for(GBsizei i=0;i<count;i++)if(indices->ptr[i]>max_index)max_index=indices->ptr[i];
    } else {
        if((uint32_t)first>GB_MAX_CLIENT_VERTICES-(uint32_t)count)
            return stop(b,e,"array range",GB_ERR_OUT_OF_RANGE);
        max_index=(uint32_t)first+(uint32_t)count-1;
    }
    rc=array(pos,3,max_index);
    if(rc!=GB_OK)return stop(b,e,"position array",rc);
    if(color) {
        rc=array(color,4,max_index);
        if(rc!=GB_OK)return stop(b,e,"color array",rc);
    }
    if(b->ctx.texcoord_array.enabled)return stop(b,e,"texture array",GB_ERR_UNSUPPORTED);
    if((rc=gb_glVertexPointer(3,GB_GL_FLOAT,pos->stride,pos->ptr))!=GB_OK ||
       (rc=gb_glEnableClientState(GB_GL_VERTEX_ARRAY))!=GB_OK ||
       (rc=(color?gb_glEnableClientState(GB_GL_COLOR_ARRAY):gb_glDisableClientState(GB_GL_COLOR_ARRAY)))!=GB_OK ||
       (color && (rc=gb_glColorPointer(4,GB_GL_FLOAT,color->stride,color->ptr))!=GB_OK))
        return stop(b,e,"client state",rc);
    rc=indices?gb_glDrawElements(mode,count,indices->type,indices->ptr):gb_glDrawArrays(mode,first,count);
    /* The adapter owns these normalized client descriptors, not the guest. */
    b->ctx.vertex_array=(GbArray){0};
    b->ctx.color_array=(GbArray){0};
    if(rc!=GB_OK)return stop(b,e,"raster",rc);
    if(b->draws==0)b->first_draw=e;
    ++b->draws;
    b->last_draw=e;
    return GB_OK;
}

GbResult gb_arm_present(GbArm *b,GbArmEdge e)
{
    GbResult rc=enter(b,e,"present");
    if(rc!=GB_OK)return rc;
    if(b->present_count==UINT64_MAX)return stop(b,e,"present",GB_ERR_OUT_OF_RANGE);
    b->candidate=(GbArmRecord){0};
    b->in_present=true;
    rc=gb_present();
    b->in_present=false;
    if(rc!=GB_OK)return stop(b,e,"present",rc);
    b->present_count=b->ctx.counts.presents;
    if(!b->latched && b->candidate.changed_pixels) {
        b->record=b->candidate;
        b->record.source=SOURCE;
        b->record.first_draw=b->first_draw;
        b->record.last_draw=b->last_draw;
        b->record.present=e;
        b->record.draws=b->draws;
        b->latched=true;
    }
    return GB_OK;
}

bool gb_arm_take(GbArm *b,GbArmRecord *out)
{
    if(!b || !out || b->in_present || !b->latched || b->taken)return false;
    *out=b->record;
    b->taken=true;
    return true;
}

bool gb_arm_rgba_offset(uint32_t w,uint32_t h,uint32_t x,uint32_t y,
                        GbArmRotation rotation,size_t stride,size_t bytes,size_t *out)
{
    if(!out || x>=w || y>=h)return false;
    uint32_t dx,dy,dw=w,dh=h;
    switch(rotation) {
    case GB_ARM_0: dx=x;dy=y;break;
    case GB_ARM_CW90: dx=h-1-y;dy=x;dw=h;dh=w;break;
    case GB_ARM_180: dx=w-1-x;dy=h-1-y;break;
    case GB_ARM_CCW90: dx=y;dy=w-1-x;dw=h;dh=w;break;
    default: return false;
    }
    const size_t max_pixels=SIZE_MAX/4;
    if((size_t)dw>max_pixels)return false;
    const size_t row=(size_t)dw*4;
    if(stride<row || (size_t)(dh-1)>(SIZE_MAX-row)/stride ||
       (size_t)(dh-1)*stride+row>bytes)return false;
    *out=(size_t)dy*stride+(size_t)dx*4;
    return true;
}
