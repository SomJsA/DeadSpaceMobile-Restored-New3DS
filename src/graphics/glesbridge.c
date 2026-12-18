#include "glesbridge.h"
#include <float.h>
#include <string.h>

/* One current context, like the original wrapper: no allocation, no hidden state. */
static GbContext *g_active;

#define GB_COLOR_DEPTH_MASK (GB_GL_COLOR_BUFFER_BIT|GB_GL_DEPTH_BUFFER_BIT)

static GbResult fail(GbContext *c,GbResult r,const char *cmd,uint32_t arg)
{
    ++c->counts.rejected;
    if(!c->blocked) {
        c->blocked=true; c->blocker.code=r; c->blocker.call_index=(uint32_t)c->counts.calls;
        c->blocker.command=cmd; c->blocker.argument=arg;
    }
    return r;
}
#define BEGIN(cmd) GbContext *c=g_active; if(!c || !c->initialized)return GB_ERR_NOT_INITIALIZED; \
    ++c->counts.calls; if(c->blocked){++c->counts.rejected;return GB_ERR_BLOCKED;}
#define ACCEPT() (++c->counts.accepted,GB_OK)

void gb_init(GbContext *c,const GbSinkOps *ops)
{
    if(!c)return;
    memset(c,0,sizeof(*c));
    if(ops)c->ops=*ops;
    c->initialized=true;
    /* GLES defaults. Fixed-function depth LESS is intentionally not silently
     * translated: the PICA slice needs an explicit glDepthFunc(GL_LEQUAL). */
    c->depth_func=GB_GL_LESS; c->blend_src=GB_GL_ONE; c->blend_dst=GB_GL_ZERO;
    c->depth_mask=GB_GL_TRUE; c->matrix_mode=GB_GL_MODELVIEW;
    c->hardware.viewport_width=GB_VIEWPORT_W; c->hardware.viewport_height=GB_VIEWPORT_H;
    c->hardware.texture_slot=0xFFFFu;
    g_active=c;
}
void gb_shutdown(GbContext *c)
{
    if(!c)return;
    if(g_active==c)g_active=0;
    c->initialized=false;
}
GbResult gb_first_blocker(const GbContext *c,GbBlocker *out)
{
    if(!c || !out)return GB_ERR_BAD_POINTER;
    *out=c->blocker; return c->blocked?c->blocker.code:GB_OK;
}
GbCounters gb_counters(const GbContext *c)
{
    GbCounters z; memset(&z,0,sizeof(z));
    return c?c->counts:z;
}
GBenum gb_glGetError(void)
{
    /* This restricted slice has no asynchronously queued GL error flag;
     * deterministic first blockers are read with gb_first_blocker instead. */
    return GB_GL_NO_ERROR;
}

GbResult gb_glEnable(Gbenum cap)
{
    const char *cmd="glEnable"; BEGIN(cmd);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,cap);
    if(cap==GB_GL_DEPTH_TEST)c->depth_enabled=1;
    else if(cap==GB_GL_BLEND)c->blend_enabled=1;
    else if(cap==GB_GL_TEXTURE_2D)c->texture2d_enabled=1;
    else return fail(c,GB_ERR_UNSUPPORTED,cmd,cap);
    return ACCEPT();
}
GbResult gb_glDisable(Gbenum cap)
{
    const char *cmd="glDisable"; BEGIN(cmd);
    if(cap==GB_GL_DEPTH_TEST)c->depth_enabled=0;
    else if(cap==GB_GL_BLEND)c->blend_enabled=0;
    else if(cap==GB_GL_TEXTURE_2D)c->texture2d_enabled=0;
    else return fail(c,GB_ERR_UNSUPPORTED,cmd,cap);
    return ACCEPT();
}
GbResult gb_glDepthFunc(Gbenum func)
{
    const char *cmd="glDepthFunc"; BEGIN(cmd);
    if(c->color_only || func!=GB_GL_LEQUAL)return fail(c,GB_ERR_UNSUPPORTED,cmd,func);
    c->depth_func=func; return ACCEPT();
}
GbResult gb_glDepthMask(GBboolean flag)
{
    BEGIN("glDepthMask");
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,"glDepthMask",flag);
    c->depth_mask=flag?1:0; return ACCEPT();
}
GbResult gb_glBlendFunc(Gbenum sf,Gbenum df)
{
    const char *cmd="glBlendFunc"; BEGIN(cmd);
    if(c->color_only || !((sf==GB_GL_SRC_ALPHA && df==GB_GL_ONE_MINUS_SRC_ALPHA) ||
         (sf==GB_GL_ONE && df==GB_GL_ZERO)))
        return fail(c,GB_ERR_UNSUPPORTED,cmd,sf);
    c->blend_src=sf; c->blend_dst=df; return ACCEPT();
}
GbResult gb_glColorMask(GBboolean r,GBboolean g,GBboolean b,GBboolean a)
{
    const char *cmd="glColorMask"; BEGIN(cmd);
    if(!r || !g || !b || !a)return fail(c,GB_ERR_UNSUPPORTED,cmd,0);
    return ACCEPT();
}
GbResult gb_glClearColor(GBfloat r,GBfloat g,GBfloat b,GBfloat a)
{
    const char *cmd="glClearColor"; BEGIN(cmd);
    if(!(r==r) || !(g==g) || !(b==b) || !(a==a))return fail(c,GB_ERR_BAD_VALUE,cmd,0);
    if(c->color_only && (!(r>=-FLT_MAX && r<=FLT_MAX) || !(g>=-FLT_MAX && g<=FLT_MAX) ||
                         !(b>=-FLT_MAX && b<=FLT_MAX) || !(a>=-FLT_MAX && a<=FLT_MAX)))
        return fail(c,GB_ERR_BAD_VALUE,cmd,0);
    c->clear_r=r; c->clear_g=g; c->clear_b=b; c->clear_a=a; return ACCEPT();
}
static uint8_t clamp8(GBfloat v)
{
    if(v<=0.0f)return 0;
    if(v>=1.0f)return 255;
    return (uint8_t)(v*255.0f+0.5f);
}
GbResult gb_glClear(GBbitfield mask)
{
    const char *cmd="glClear"; BEGIN(cmd);
    if(mask!=(c->color_only?GB_GL_COLOR_BUFFER_BIT:GB_COLOR_DEPTH_MASK))
        return fail(c,GB_ERR_UNSUPPORTED,cmd,mask);
    uint32_t rgba=((uint32_t)clamp8(c->clear_r)<<24)|((uint32_t)clamp8(c->clear_g)<<16)|
                  ((uint32_t)clamp8(c->clear_b)<<8)|(uint32_t)clamp8(c->clear_a);
    if(!c->ops.clear || !c->ops.clear(c->ops.user,rgba,mask))return fail(c,GB_ERR_SINK,cmd,mask);
    ++c->counts.clears; return ACCEPT();
}
GbResult gb_glViewport(GBint x,GBint y,GBsizei w,GBsizei h)
{
    const char *cmd="glViewport"; BEGIN(cmd);
    if(x!=0 || y!=0 || w!=GB_VIEWPORT_W || h!=GB_VIEWPORT_H)
        return fail(c,GB_ERR_UNSUPPORTED,cmd,((uint32_t)(uint16_t)w<<16)|(uint16_t)h);
    c->hardware.viewport_width=(uint16_t)w; c->hardware.viewport_height=(uint16_t)h; return ACCEPT();
}
GbResult gb_glMatrixMode(Gbenum mode)
{
    const char *cmd="glMatrixMode"; BEGIN(cmd);
    if(mode!=GB_GL_MODELVIEW && mode!=GB_GL_PROJECTION)return fail(c,GB_ERR_UNSUPPORTED,cmd,mode);
    c->matrix_mode=mode; return ACCEPT();
}
static GbResult emit_matrix(GbContext *c,const float *m,const char *cmd)
{
    GbMatrixSpace sp=c->matrix_mode==GB_GL_PROJECTION?GB_MATRIX_PROJECTION:GB_MATRIX_MODELVIEW;
    if(!c->ops.set_matrix || !c->ops.set_matrix(c->ops.user,sp,m))return fail(c,GB_ERR_SINK,cmd,0);
    ++c->counts.matrix_emits; return ACCEPT();
}
GbResult gb_glLoadIdentity(void)
{
    static const float ident[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const char *cmd="glLoadIdentity"; BEGIN(cmd); return emit_matrix(c,ident,cmd);
}
GbResult gb_glLoadMatrixf(const GBfloat *m)
{
    const char *cmd="glLoadMatrixf"; BEGIN(cmd);
    if(!m)return fail(c,GB_ERR_BAD_POINTER,cmd,0);
    for(unsigned i=0;i<16;i++)if(!(m[i]==m[i]) || m[i]>1.0e6f || m[i]<-1.0e6f)
        return fail(c,GB_ERR_BAD_VALUE,cmd,i);
    return emit_matrix(c,m,cmd);
}
GbResult gb_glBindFramebuffer(Gbenum target,GBuint fbo)
{
    const char *cmd="glBindFramebuffer"; BEGIN(cmd);
    if(target!=GB_GL_FRAMEBUFFER || fbo!=0)return fail(c,GB_ERR_UNSUPPORTED,cmd,fbo);
    return ACCEPT();
}
GbResult gb_glActiveTexture(Gbenum texture)
{
    const char *cmd="glActiveTexture"; BEGIN(cmd);
    if(texture!=GB_GL_TEXTURE0)return fail(c,GB_ERR_UNSUPPORTED,cmd,texture);
    c->active_unit=0; return ACCEPT();
}
GbResult gb_glGenTextures(GBsizei n,GBuint *names)
{
    const char *cmd="glGenTextures"; BEGIN(cmd);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)n);
    if(n<0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)n);
    if(n==0)return ACCEPT();
    if(!names)return fail(c,GB_ERR_BAD_POINTER,cmd,(uint32_t)n);
    if(c->next_texture+(uint32_t)n>GB_MAX_TEXTURES)return fail(c,GB_ERR_OUT_OF_RANGE,cmd,(uint32_t)n);
    for(GBsizei i=0;i<n;i++) {
        uint32_t id=++c->next_texture; names[i]=id;
        c->textures[id-1].generated=1;
    }
    return ACCEPT();
}
GbResult gb_glBindTexture(Gbenum target,GBuint tex)
{
    const char *cmd="glBindTexture"; BEGIN(cmd);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,tex);
    if(target!=GB_GL_TEXTURE_2D)return fail(c,GB_ERR_UNSUPPORTED,cmd,target);
    if(tex==0) { c->hardware.texture_slot=0xFFFFu; return ACCEPT(); }
    if(tex>c->next_texture || !c->textures[tex-1].generated)return fail(c,GB_ERR_BAD_VALUE,cmd,tex);
    c->hardware.texture_slot=(uint16_t)(tex-1); return ACCEPT();
}
GbResult gb_glTexImage2D(Gbenum target,GBint level,GBint internal,GBsizei w,GBsizei h,
                         GBint border,Gbenum format,GBenum type,const void *pixels)
{
    const char *cmd="glTexImage2D"; BEGIN(cmd);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,target);
    if(!pixels)return fail(c,GB_ERR_BAD_POINTER,cmd,0);
    if(target!=GB_GL_TEXTURE_2D || level!=0 || internal!=GB_GL_RGBA || w!=(GBsizei)GB_TEX_DIM ||
       h!=(GBsizei)GB_TEX_DIM || border!=0 || format!=GB_GL_RGBA || type!=GB_GL_UNSIGNED_BYTE)
        return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)internal);
    if(c->hardware.texture_slot>=GB_MAX_TEXTURES || !c->textures[c->hardware.texture_slot].generated)
        return fail(c,GB_ERR_STATE,cmd,0);
    if(!c->ops.define_texture)return fail(c,GB_ERR_SINK,cmd,0);
    GbTexture *t=&c->textures[c->hardware.texture_slot];
    memcpy(t->rgba,pixels,GB_TEX_BYTES); t->width=GB_TEX_DIM; t->height=GB_TEX_DIM; t->defined=1;
    GbTextureView v={t->rgba,t->width,t->height};
    if(!c->ops.define_texture(c->ops.user,c->hardware.texture_slot,&v))
        return fail(c,GB_ERR_SINK,cmd,0);
    ++c->counts.texture_uploads; return ACCEPT();
}
GbResult gb_glTexParameteri(Gbenum target,GBenum pname,GBint param)
{
    const char *cmd="glTexParameteri"; BEGIN(cmd);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,target);
    if(target!=GB_GL_TEXTURE_2D || c->hardware.texture_slot>=GB_MAX_TEXTURES ||
       !c->textures[c->hardware.texture_slot].generated)return fail(c,GB_ERR_UNSUPPORTED,cmd,target);
    if(param!=GB_GL_NEAREST)return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)param);
    if(pname==GB_GL_TEXTURE_MIN_FILTER)c->textures[c->hardware.texture_slot].min_nearest=1;
    else if(pname==GB_GL_TEXTURE_MAG_FILTER)c->textures[c->hardware.texture_slot].mag_nearest=1;
    else return fail(c,GB_ERR_UNSUPPORTED,cmd,pname);
    return ACCEPT();
}
static GbArray *choose_array(GbContext *c,Gbenum array)
{
    if(array==GB_GL_VERTEX_ARRAY)return &c->vertex_array;
    if(array==GB_GL_TEXTURE_COORD_ARRAY)return &c->texcoord_array;
    if(array==GB_GL_COLOR_ARRAY)return &c->color_array;
    return 0;
}
GbResult gb_glEnableClientState(Gbenum array)
{
    const char *cmd="glEnableClientState"; BEGIN(cmd); GbArray *a=choose_array(c,array);
    if(c->color_only && array==GB_GL_TEXTURE_COORD_ARRAY)return fail(c,GB_ERR_UNSUPPORTED,cmd,array);
    if(!a)return fail(c,GB_ERR_UNSUPPORTED,cmd,array);
    a->enabled=1; return ACCEPT();
}
GbResult gb_glDisableClientState(Gbenum array)
{
    const char *cmd="glDisableClientState"; BEGIN(cmd); GbArray *a=choose_array(c,array);
    if(!a)return fail(c,GB_ERR_UNSUPPORTED,cmd,array);
    a->enabled=0; return ACCEPT();
}
static GbResult set_pointer(GbContext *c,GbArray *a,const char *cmd,GBint size,GBenum type,GBsizei stride,const void *p)
{
    (void)c;
    if(!p)return fail(c,GB_ERR_BAD_POINTER,cmd,0);
    if(stride<0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)stride);
    uint32_t packed=(uint32_t)size*4u;
    if(type!=GB_GL_FLOAT || (stride!=0 && (uint32_t)stride!=packed) || ((uintptr_t)p&3u)!=0)
        return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)stride);
    a->size=(uint16_t)size; a->type=(uint16_t)type; a->stride=(uint16_t)(stride ? (uint32_t)stride : packed); a->pointer=p; a->defined=1;
    return ACCEPT();
}
GbResult gb_glVertexPointer(GBint size,GBenum type,GBsizei stride,const void *p)
{
    const char *cmd="glVertexPointer"; BEGIN(cmd); if(size!=3)return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)size);
    return set_pointer(c,&c->vertex_array,cmd,size,type,stride,p);
}
GbResult gb_glTexCoordPointer(GBint size,GBenum type,GBsizei stride,const void *p)
{
    const char *cmd="glTexCoordPointer"; BEGIN(cmd); if(size!=2)return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)size);
    if(c->color_only)return fail(c,GB_ERR_UNSUPPORTED,cmd,0);
    return set_pointer(c,&c->texcoord_array,cmd,size,type,stride,p);
}
GbResult gb_glColorPointer(GBint size,GBenum type,GBsizei stride,const void *p)
{
    const char *cmd="glColorPointer"; BEGIN(cmd); if(size!=4)return fail(c,GB_ERR_UNSUPPORTED,cmd,(uint32_t)size);
    return set_pointer(c,&c->color_array,cmd,size,type,stride,p);
}
static const float *array_at(const GbArray *a,uint32_t index)
{
    return (const float *)((const uint8_t *)a->pointer+(size_t)index*a->stride);
}
static GbResult prepare_state(GbContext *c,const char *cmd,GbHardwareState *hw)
{
    if(c->depth_enabled && c->depth_func!=GB_GL_LEQUAL)return fail(c,GB_ERR_UNSUPPORTED,cmd,c->depth_func);
    uint8_t blend=GB_BLEND_OPAQUE;
    if(c->blend_enabled) {
        if(c->blend_src==GB_GL_SRC_ALPHA && c->blend_dst==GB_GL_ONE_MINUS_SRC_ALPHA)blend=GB_BLEND_ALPHA;
        else if(!(c->blend_src==GB_GL_ONE && c->blend_dst==GB_GL_ZERO))return fail(c,GB_ERR_UNSUPPORTED,cmd,c->blend_src);
    }
    if(!c->color_only) {
        if(!c->texture2d_enabled)return fail(c,GB_ERR_UNSUPPORTED,cmd,0);
        if(c->hardware.texture_slot>=GB_MAX_TEXTURES)return fail(c,GB_ERR_STATE,cmd,0);
        GbTexture *t=&c->textures[c->hardware.texture_slot];
        if(!t->generated || !t->defined || !t->min_nearest || !t->mag_nearest)return fail(c,GB_ERR_STATE,cmd,0);
    }
    if(!c->vertex_array.enabled || !c->vertex_array.defined || !c->vertex_array.pointer)
        return fail(c,GB_ERR_STATE,cmd,0);
    if(c->texcoord_array.enabled && (!c->texcoord_array.defined || !c->texcoord_array.pointer))
        return fail(c,GB_ERR_STATE,cmd,0);
    if(c->color_array.enabled && (!c->color_array.defined || !c->color_array.pointer))
        return fail(c,GB_ERR_STATE,cmd,0);
    *hw=c->hardware; hw->depth_test=c->depth_enabled?1:0; hw->depth_write=c->color_only?0:c->depth_mask;
    hw->blend_mode=blend; hw->texture_enabled=c->texture2d_enabled;
    return GB_OK;
}
static void gather_one(const GbContext *c,uint32_t src,GbVertex *v)
{
    const float *p=array_at(&c->vertex_array,src); v->x=p[0];v->y=p[1];v->z=p[2];
    if(c->texcoord_array.enabled) { const float *t=array_at(&c->texcoord_array,src);v->u=t[0];v->v=t[1]; }
    else {v->u=0;v->v=0;}
    if(c->color_array.enabled) { const float *q=array_at(&c->color_array,src);v->r=q[0];v->g=q[1];v->b=q[2];v->a=q[3]; }
    else {v->r=v->g=v->b=v->a=1;}
}
static GbResult finish_draw(GbContext *c,const char *cmd,uint32_t count,uint32_t first,const uint16_t *indices)
{
    GbHardwareState hw;
    GbResult r=prepare_state(c,cmd,&hw); if(r!=GB_OK)return r;
    if(!c->ops.set_state || !c->ops.draw_indexed)return fail(c,GB_ERR_SINK,cmd,0);
    for(uint32_t i=0;i<count;i++) {
        uint32_t src=indices?indices[i]:first+i;
        gather_one(c,src,&c->scratch_vertices[i]); c->scratch_indices[i]=(uint16_t)i;
    }
    if(!c->ops.set_state(c->ops.user,&hw))return fail(c,GB_ERR_SINK,cmd,0);
    ++c->counts.state_emits;
    if(!c->ops.draw_indexed(c->ops.user,&hw,c->scratch_vertices,count,c->scratch_indices,count))
        return fail(c,GB_ERR_SINK,cmd,0);
    ++c->counts.draws; c->counts.expanded_vertices+=count; c->counts.submitted_indices+=count; c->counts.triangles+=count/3;
    return ACCEPT();
}
GbResult gb_glDrawElements(Gbenum mode,GBsizei count,GBenum type,const void *indices)
{
    const char *cmd="glDrawElements"; BEGIN(cmd);
    if(count<0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)count);
    if(mode!=GB_GL_TRIANGLES || type!=GB_GL_UNSIGNED_SHORT)return fail(c,GB_ERR_UNSUPPORTED,cmd,mode);
    if(!indices)return fail(c,GB_ERR_BAD_POINTER,cmd,0);
    if(count==0)return ACCEPT();
    if((count%3)!=0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)count);
    if((uint32_t)count>GB_MAX_DRAW_INDICES)return fail(c,GB_ERR_OUT_OF_RANGE,cmd,(uint32_t)count);
    if(((uintptr_t)indices&1u)!=0)return fail(c,GB_ERR_BAD_VALUE,cmd,0);
    /* Every u16 index is within the documented caller-owned 65,536-entry max. */
    return finish_draw(c,cmd,(uint32_t)count,0,(const uint16_t *)indices);
}
GbResult gb_glDrawArrays(Gbenum mode,GBint first,GBsizei count)
{
    const char *cmd="glDrawArrays"; BEGIN(cmd);
    if(first<0 || count<0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)first);
    if(mode!=GB_GL_TRIANGLES)return fail(c,GB_ERR_UNSUPPORTED,cmd,mode);
    if(count==0)return ACCEPT();
    if((count%3)!=0)return fail(c,GB_ERR_BAD_VALUE,cmd,(uint32_t)count);
    if((uint32_t)count>GB_MAX_DRAW_INDICES)return fail(c,GB_ERR_OUT_OF_RANGE,cmd,(uint32_t)count);
    if((uint32_t)first>(uint32_t)(GB_MAX_CLIENT_VERTICES-(uint32_t)count))return fail(c,GB_ERR_OUT_OF_RANGE,cmd,(uint32_t)first);
    return finish_draw(c,cmd,(uint32_t)count,(uint32_t)first,0);
}
GbResult gb_glFlush(void)
{
    BEGIN("glFlush");
    if(!c->ops.flush || !c->ops.flush(c->ops.user))return fail(c,GB_ERR_SINK,"glFlush",0);
    ++c->counts.flushes; return ACCEPT();
}
GbResult gb_glFinish(void)
{
    BEGIN("glFinish"); return fail(c,GB_ERR_UNSUPPORTED,"glFinish",0);
}
GbResult gb_present(void)
{
    BEGIN("ViewGLESPresent");
    if(!c->ops.present || !c->ops.present(c->ops.user))return fail(c,GB_ERR_SINK,"ViewGLESPresent",0);
    ++c->counts.presents; return ACCEPT();
}

const char *const gb_supported_import_names[]={
    "glEnable","glDisable","glDepthFunc","glDepthMask","glBlendFunc","glColorMask",
    "glClearColor","glClear","glViewport","glMatrixMode","glLoadIdentity","glLoadMatrixf",
    "glBindFramebuffer","glBindFramebufferOES","glActiveTexture","glGenTextures","glBindTexture",
    "glTexImage2D","glTexParameteri","glEnableClientState","glDisableClientState",
    "glVertexPointer","glTexCoordPointer","glColorPointer","glDrawElements","glDrawArrays",
    "glFlush","glGetError"
};
const uint32_t gb_supported_import_count=(uint32_t)(sizeof(gb_supported_import_names)/sizeof(gb_supported_import_names[0]));
