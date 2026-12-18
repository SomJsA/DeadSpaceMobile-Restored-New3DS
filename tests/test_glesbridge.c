/* Host-only diagnostics. All geometry/colors/textures below are synthetic. */
#include "glesbridge.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;} }while(0)
typedef struct {
    uint32_t count;
    GbHardwareState last_state;
    GbVertex last_vertices[GB_MAX_DRAW_INDICES];
    uint16_t last_indices[GB_MAX_DRAW_INDICES];
    uint32_t last_vn,last_in,draws,states,mats,tex,clears,flushes,presents;
    float mat[2][16]; uint32_t mat_seen;
    uint32_t clear_rgba;
    uint64_t hash;
} Recorder;
static void H(Recorder *r,const void *p,size_t n)
{
    const uint8_t *b=p; r->hash^=0x9e3779b97f4a7c15ULL;
    for(size_t i=0;i<n;i++){r->hash^=(uint64_t)b[i];r->hash*=0x100000001b3ULL;}
}
static void tag(Recorder *r,uint8_t t){H(r,&t,1);}
static bool rs(void *u,const GbHardwareState *s)
{
    Recorder *r=u; tag(r,1); H(r,s,sizeof(*s)); r->last_state=*s; ++r->states; ++r->count;
    return true;
}
static bool rm(void *u,GbMatrixSpace sp,const float *m)
{
    Recorder *r=u; uint8_t t=(uint8_t)sp; tag(r,2); H(r,&t,1); H(r,m,64); memcpy(r->mat[sp],m,64);
    r->mat_seen|=(1u<<(unsigned)sp); ++r->mats; ++r->count; return true;
}
static bool rt(void *u,uint16_t slot,const GbTextureView *t)
{
    Recorder *r=u; uint32_t sz=t->width*t->height*4u; tag(r,3); H(r,&slot,2); H(r,&t->width,2); H(r,&t->height,2);
    H(r,t->rgba,sz); ++r->tex; ++r->count; return true;
}
static bool rc(void *u,uint32_t rgba,uint32_t mask)
{
    Recorder *r=u; tag(r,4); H(r,&rgba,4); H(r,&mask,4); r->clear_rgba=rgba; ++r->clears; ++r->count; return true;
}
static bool rd(void *u,const GbHardwareState *s,const GbVertex *v,uint32_t vn,const uint16_t *ix,uint32_t in)
{
    Recorder *r=u; CHECK(vn<=GB_MAX_DRAW_INDICES && in<=GB_MAX_DRAW_INDICES);
    tag(r,5); H(r,s,sizeof(*s)); H(r,&vn,4); H(r,v,vn*sizeof(*v)); H(r,&in,4); H(r,ix,in*2);
    r->last_state=*s; memcpy(r->last_vertices,v,vn*sizeof(*v)); memcpy(r->last_indices,ix,in*2);
    r->last_vn=vn; r->last_in=in; ++r->draws; ++r->states; ++r->count; return true;
}
static bool rf(void *u){Recorder *r=u;tag(r,6);++r->flushes;++r->count;return true;}
static bool rp(void *u){Recorder *r=u;tag(r,7);++r->presents;++r->count;return true;}
static GbSinkOps ops(Recorder *r)
{
    GbSinkOps o={r,rs,rm,rt,rc,rd,rf,rp}; return o;
}
static int bind_basic(Recorder *r,GbContext *c,uint8_t *pixel)
{
    GbSinkOps o=ops(r); gb_init(c,&o);
    for(unsigned i=0;i<GB_TEX_BYTES;i++)pixel[i]=(uint8_t)((i*37u+11u)&255u);
    GBuint names[2]={0,0}; CHECK(gb_glGenTextures(2,names)==GB_OK && names[0]==1 && names[1]==2);
    CHECK(gb_glActiveTexture(GB_GL_TEXTURE0)==GB_OK);
    CHECK(gb_glBindTexture(GB_GL_TEXTURE_2D,1)==GB_OK);
    CHECK(gb_glTexImage2D(GB_GL_TEXTURE_2D,0,GB_GL_RGBA,64,64,0,GB_GL_RGBA,GB_GL_UNSIGNED_BYTE,pixel)==GB_OK);
    CHECK(gb_glTexParameteri(GB_GL_TEXTURE_2D,GB_GL_TEXTURE_MIN_FILTER,GB_GL_NEAREST)==GB_OK);
    CHECK(gb_glTexParameteri(GB_GL_TEXTURE_2D,GB_GL_TEXTURE_MAG_FILTER,GB_GL_NEAREST)==GB_OK);
    CHECK(gb_glViewport(0,0,240,400)==GB_OK);
    CHECK(gb_glDepthFunc(GB_GL_LEQUAL)==GB_OK);
    CHECK(gb_glEnable(GB_GL_DEPTH_TEST)==GB_OK);
    CHECK(gb_glEnable(GB_GL_TEXTURE_2D)==GB_OK);
    CHECK(gb_glBindFramebuffer(GB_GL_FRAMEBUFFER,0)==GB_OK);
    return 0;
}
static int vector_baseline(void)
{
    static Recorder r; static GbContext c; static uint8_t pixels[GB_TEX_BYTES];
    memset(&r,0,sizeof(r)); r.hash=0xcbf29ce484222325ULL;
    bind_basic(&r,&c,pixels);
    CHECK(gb_glColorMask(GB_GL_TRUE,GB_GL_TRUE,GB_GL_TRUE,GB_GL_TRUE)==GB_OK);
    CHECK(gb_glClearColor(0.1f,0.2f,0.3f,0.4f)==GB_OK);
    CHECK(gb_glClear(GB_GL_COLOR_BUFFER_BIT|GB_GL_DEPTH_BUFFER_BIT)==GB_OK);
    CHECK(r.clears==1 && r.clear_rgba==0x1A334D66u);
    float proj[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float mv[16]={1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16};
    CHECK(gb_glMatrixMode(GB_GL_PROJECTION)==GB_OK && gb_glLoadMatrixf(proj)==GB_OK);
    CHECK(gb_glMatrixMode(GB_GL_MODELVIEW)==GB_OK && gb_glLoadMatrixf(mv)==GB_OK);
    CHECK(r.mat_seen==3 && memcmp(r.mat[GB_MATRIX_MODELVIEW],mv,64)==0 && memcmp(r.mat[GB_MATRIX_PROJECTION],proj,64)==0);
    float pos[12]={-0.5f,-0.5f,0, 0.5f,-0.5f,0, 0.5f,0.5f,0, 0,0.8f,-0.2f};
    float uv[8]={0,0, 1,0, 1,1, 0.5f,1};
    float col[16]={1,0,0,1, 0,1,0,1, 0,0,1,1, 1,1,1,1};
    const uint16_t ix[6]={0,1,2,0,2,3};
    CHECK(gb_glEnableClientState(GB_GL_VERTEX_ARRAY)==GB_OK && gb_glVertexPointer(3,GB_GL_FLOAT,0,pos)==GB_OK);
    CHECK(gb_glEnableClientState(GB_GL_TEXTURE_COORD_ARRAY)==GB_OK && gb_glTexCoordPointer(2,GB_GL_FLOAT,0,uv)==GB_OK);
    CHECK(gb_glEnableClientState(GB_GL_COLOR_ARRAY)==GB_OK && gb_glColorPointer(4,GB_GL_FLOAT,0,col)==GB_OK);
    CHECK(gb_glDepthMask(GB_GL_TRUE)==GB_OK);
    CHECK(gb_glDrawElements(GB_GL_TRIANGLES,6,GB_GL_UNSIGNED_SHORT,ix)==GB_OK);
    CHECK(r.draws==1 && r.last_vn==6 && r.last_in==6);
    for(unsigned i=0;i<6;i++) {
        uint32_t k=ix[i]; CHECK(r.last_indices[i]==i);
        CHECK(r.last_vertices[i].x==pos[k*3] && r.last_vertices[i].y==pos[k*3+1] && r.last_vertices[i].z==pos[k*3+2]);
        CHECK(r.last_vertices[i].u==uv[k*2] && r.last_vertices[i].v==uv[k*2+1]);
        CHECK(r.last_vertices[i].a==col[k*4+3]);
    }
    GbHardwareState st=r.last_state;
    CHECK(st.texture_slot==0 && st.depth_test==1 && st.depth_write==1 && st.blend_mode==GB_BLEND_OPAQUE && st.viewport_width==240 && st.viewport_height==400);
    /* Real state transition: depth writes off + standard alpha blend. */
    CHECK(gb_glEnable(GB_GL_BLEND)==GB_OK);
    CHECK(gb_glBlendFunc(GB_GL_SRC_ALPHA,GB_GL_ONE_MINUS_SRC_ALPHA)==GB_OK);
    CHECK(gb_glDepthMask(GB_GL_FALSE)==GB_OK);
    CHECK(gb_glDrawArrays(GB_GL_TRIANGLES,1,3)==GB_OK);
    st=r.last_state;
    CHECK(r.draws==2 && r.last_vn==3 && st.depth_test==1 && st.depth_write==0 && st.blend_mode==GB_BLEND_ALPHA);
    CHECK(r.last_vertices[0].y==pos[4] && r.last_vertices[2].z==pos[11] && r.last_vertices[2].a==1.0f);
    CHECK(gb_glFlush()==GB_OK && gb_present()==GB_OK && r.flushes==1 && r.presents==1);
    GbCounters k=gb_counters(&c);
    printf("COUNTERS calls=%llu accepted=%llu rejected=%llu states=%llu mats=%llu tex=%u rec_events=%u draws=%llu\n",(unsigned long long)k.calls,(unsigned long long)k.accepted,(unsigned long long)k.rejected,(unsigned long long)k.state_emits,(unsigned long long)k.matrix_emits,r.tex,r.count,(unsigned long long)k.draws);
    CHECK(k.rejected==0 && k.draws==2 && k.expanded_vertices==9 && k.submitted_indices==9 && k.triangles==3 && k.texture_uploads==1 && k.clears==1 && k.presents==1);
    CHECK(k.calls==k.accepted && k.accepted==32 && k.matrix_emits==2 && k.state_emits==2 && r.tex==1 && r.count==10);
    printf("vector baseline digest=%016llx calls=%llu sink_events=%u\n",(unsigned long long)r.hash,(unsigned long long)k.calls,r.count);
    printf("VECTOR_DIGEST %016llx\n",(unsigned long long)r.hash);
    /* Unrecorded key-state mutation for an otherwise identical first draw. */
    static Recorder m; static GbContext mc; memset(&m,0,sizeof(m)); m.hash=0xcbf29ce484222325ULL;
    bind_basic(&m,&mc,pixels);
    CHECK(gb_glClearColor(0.1f,0.2f,0.3f,0.4f)==GB_OK && gb_glClear(0x4100u)==GB_OK);
    CHECK(gb_glMatrixMode(GB_GL_PROJECTION)==GB_OK && gb_glLoadMatrixf(proj)==GB_OK);
    CHECK(gb_glMatrixMode(GB_GL_MODELVIEW)==GB_OK && gb_glLoadMatrixf(mv)==GB_OK);
    CHECK(gb_glEnableClientState(GB_GL_VERTEX_ARRAY)==GB_OK && gb_glVertexPointer(3,GB_GL_FLOAT,0,pos)==GB_OK);
    CHECK(gb_glEnableClientState(GB_GL_TEXTURE_COORD_ARRAY)==GB_OK && gb_glTexCoordPointer(2,GB_GL_FLOAT,0,uv)==GB_OK);
    CHECK(gb_glEnableClientState(GB_GL_COLOR_ARRAY)==GB_OK && gb_glColorPointer(4,GB_GL_FLOAT,0,col)==GB_OK);
    CHECK(gb_glDepthMask(GB_GL_FALSE)==GB_OK); /* changed key state */
    CHECK(gb_glDrawElements(GB_GL_TRIANGLES,6,GB_GL_UNSIGNED_SHORT,ix)==GB_OK);
    CHECK(m.last_state.depth_write==0 && m.mat_seen==3 && m.draws==1 && m.hash!=r.hash);
    printf("CHANGED_STATE depth_write=0 digest=%016llx differs=1\n",(unsigned long long)m.hash);
    gb_shutdown(&mc); gb_shutdown(&c); return 0;
}
static int negative_pointers(void)
{
    static Recorder r; static GbContext c; static uint8_t pixels[GB_TEX_BYTES];
    memset(&r,0,sizeof(r)); bind_basic(&r,&c,pixels);
    CHECK(gb_glClearColor(0,0,0,1)==GB_OK);
    uint64_t before=r.hash;
    CHECK(gb_glLoadMatrixf(NULL)==GB_ERR_BAD_POINTER);
    GbBlocker b; CHECK(gb_first_blocker(&c,&b)==GB_ERR_BAD_POINTER);
    CHECK(strcmp(b.command,"glLoadMatrixf")==0 && b.call_index==13 && b.code==GB_ERR_BAD_POINTER);
    CHECK(gb_glEnable(GB_GL_DEPTH_TEST)==GB_ERR_BLOCKED);
    GbBlocker b2; CHECK(gb_first_blocker(&c,&b2)==GB_ERR_BAD_POINTER && b2.call_index==b.call_index);
    GbCounters k=gb_counters(&c); CHECK(k.accepted==12 && k.rejected==2 && k.calls==14 && r.hash==before && r.count==1);
    gb_shutdown(&c);
    static GbContext tc; static Recorder tr; memset(&tr,0,sizeof(tr)); GbSinkOps o=ops(&tr); gb_init(&tc,&o);
    GBuint n=0; CHECK(gb_glGenTextures(1,&n)==GB_OK && gb_glBindTexture(GB_GL_TEXTURE_2D,n)==GB_OK);
    CHECK(gb_glTexImage2D(GB_GL_TEXTURE_2D,0,GB_GL_RGBA,64,64,0,GB_GL_RGBA,GB_GL_UNSIGNED_BYTE,NULL)==GB_ERR_BAD_POINTER);
    GbBlocker tb; CHECK(tr.tex==0 && gb_counters(&tc).texture_uploads==0 && gb_first_blocker(&tc,&tb)==GB_ERR_BAD_POINTER && strcmp(tb.command,"glTexImage2D")==0);
    gb_shutdown(&tc); return 0;
}
static int rejections(void)
{
    static Recorder r; static GbContext c; static uint8_t pixels[GB_TEX_BYTES],zero[GB_TEX_BYTES];
    memset(&r,0,sizeof(r)); bind_basic(&r,&c,pixels); memset(zero,0,sizeof(zero));
    CHECK(gb_glEnable(GB_GL_CULL_FACE)==GB_ERR_UNSUPPORTED);
    GbBlocker b; CHECK(gb_first_blocker(&c,&b)==GB_ERR_UNSUPPORTED && strcmp(b.command,"glEnable")==0 && b.argument==GB_GL_CULL_FACE);
    CHECK(gb_glTexImage2D(GB_GL_TEXTURE_2D,0,GB_GL_RGBA,64,64,0,GB_GL_RGBA,GB_GL_UNSIGNED_BYTE,zero)==GB_ERR_BLOCKED);
    GbCounters k=gb_counters(&c); CHECK(k.accepted==11 && k.rejected==2 && r.tex==1);
    CHECK(memcmp(c.textures[0].rgba,pixels,GB_TEX_BYTES)==0);
    gb_shutdown(&c);
    memset(&r,0,sizeof(r)); gb_init(&c,&(GbSinkOps){0}); GBuint names[5]={0};
    CHECK(gb_glGenTextures(5,names)==GB_ERR_OUT_OF_RANGE);
    CHECK(gb_first_blocker(&c,&b)==GB_ERR_OUT_OF_RANGE && c.next_texture==0 && strcmp(b.command,"glGenTextures")==0);
    gb_shutdown(&c);
    memset(&r,0,sizeof(r)); gb_init(&c,&(GbSinkOps){0}); CHECK(gb_glFinish()==GB_ERR_UNSUPPORTED);
    CHECK(gb_first_blocker(&c,&b)==GB_ERR_UNSUPPORTED && strcmp(b.command,"glFinish")==0);
    printf("NEGATIVES null_pointer=caught sticky=caught unsupported_enum=caught no_partial_upload=1 out_of_range=caught\n");
    gb_shutdown(&c); return 0;
}
int main(void)
{
    if(negative_pointers() || rejections() || vector_baseline())return 1;
    printf("supported_import_names=%u context_bytes=%u\n",(unsigned)gb_supported_import_count,(unsigned)sizeof(GbContext));
    printf("PASS 3 offline groups: baseline/state-change, bad pointers/sticky, unsupported/no partial effects\n"); return 0;
}
