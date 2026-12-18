#include "gb_pixels.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { ++checks; if(!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return false; } } while(0)
#define OK(x) CHECK((x)==GB_OK)

static GbContext ctx;
static struct { uint8_t before[32]; GbPixels fb; uint8_t after[32]; } guard;
#define fb (guard.fb)
static unsigned checks;
static const uint8_t background[4]={0,0,255,255};
static const float left[3][3]={{-.75f,.75f,0},{-.25f,.75f,0},{-.75f,.25f,0}};
static const float right[3][3]={{.25f,-.25f,0},{.25f,-.75f,0},{.75f,-.25f,0}};
static const float rgb[3][4]={{1,0,0,1},{0,1,0,1},{0,0,1,1}};
static const float green[3][4]={{0,1,0,1},{0,1,0,1},{0,1,0,1}};

typedef struct { unsigned attempts,accepted,changed; uint64_t hash; bool refuse; } Receiver;
static Receiver receiver;

static const uint8_t *pixel(unsigned x,unsigned y)
{
    return fb.rgba+y*GB_PIXELS_STRIDE+x*4u;
}

static bool receive(void *user,const GbPixelFrame *f)
{
    Receiver *r=user;
    ++r->attempts;
    if(f->rgba!=fb.rgba || f->width!=240 || f->height!=400 || f->stride!=960 || f->bytes!=384000)
        return false;
    uint64_t hash=UINT64_C(0xcbf29ce484222325);
    unsigned changed=0;
    for(unsigned i=0;i<f->bytes;i++) {
        hash^=f->rgba[i]; hash*=UINT64_C(0x100000001b3);
        if(i%4==0 && memcmp(&f->rgba[i],background,4)!=0)++changed;
    }
    if(r->refuse || hash!=f->fnv1a64)return false;
    ++r->accepted; r->hash=hash; r->changed=changed;
    return true;
}

static bool attach(void)
{
    gb_shutdown(&ctx);
    memset(&receiver,0,sizeof(receiver));
    memset(guard.before,0xA5,sizeof guard.before);
    memset(guard.after,0x5A,sizeof guard.after);
    OK(gb_pixels_attach(&ctx,&fb,receive,&receiver));
    return true;
}

static bool guards_intact(void)
{
    for(unsigned i=0;i<sizeof guard.before;i++)
        if(guard.before[i]!=0xA5 || guard.after[i]!=0x5A)return false;
    return true;
}

static bool clear_blue(void)
{
    OK(gb_glClearColor(0,0,1,1));
    OK(gb_glClear(GB_GL_COLOR_BUFFER_BIT));
    return true;
}

static bool arrays(const float pos[][3],const float col[][4])
{
    OK(gb_glEnableClientState(GB_GL_VERTEX_ARRAY));
    OK(gb_glVertexPointer(3,GB_GL_FLOAT,0,pos));
    if(col) {
        OK(gb_glEnableClientState(GB_GL_COLOR_ARRAY));
        OK(gb_glColorPointer(4,GB_GL_FLOAT,0,col));
    }
    return true;
}

static bool positive(void)
{
    CHECK(attach());
    OK(gb_glViewport(0,0,240,400));
    OK(gb_glLoadIdentity());
    OK(gb_glMatrixMode(GB_GL_PROJECTION));
    OK(gb_glLoadIdentity());
    CHECK(clear_blue());
    OK(gb_glFlush()); OK(gb_present());
    CHECK(receiver.accepted==1 && receiver.changed==0);
    const uint64_t clear_hash=receiver.hash;
    CHECK(clear_hash==UINT64_C(0xb6ce9643eefaa925));
    static const uint16_t ix[3]={0,1,2};
    CHECK(clear_blue()); CHECK(arrays(left,rgb));
    OK(gb_glDrawElements(GB_GL_TRIANGLES,3,GB_GL_UNSIGNED_SHORT,ix));
    const uint8_t mixed[4]={184,45,27,255};
    CHECK(memcmp(pixel(40,60),mixed,4)==0);
    CHECK(memcmp(pixel(210,300),background,4)==0);
    OK(gb_present());
    CHECK(receiver.accepted==2 && receiver.changed==2990 && receiver.hash==UINT64_C(0xe1f6ec59e2ba0dab));
    const unsigned changed_a=receiver.changed;
    const uint64_t hash_a=receiver.hash;
    CHECK(clear_blue()); CHECK(arrays(right,green));
    OK(gb_glDrawArrays(GB_GL_TRIANGLES,0,3));
    const uint8_t solid[4]={0,255,0,255};
    CHECK(memcmp(pixel(190,260),solid,4)==0);
    CHECK(memcmp(pixel(40,60),background,4)==0);
    OK(gb_present());
    CHECK(receiver.accepted==3 && receiver.changed==2990 && receiver.hash==UINT64_C(0x822ceeb8f04c5bc1));
    CHECK(gb_counters(&ctx).draws==2 && gb_counters(&ctx).presents==3 && guards_intact());
    printf("PIXELS clear=%016llx changed=0 A=%016llx changed=%u B=%016llx changed=%u\n",
           (unsigned long long)clear_hash,(unsigned long long)hash_a,changed_a,
           (unsigned long long)receiver.hash,receiver.changed);
    return true;
}

static bool blocked(const char *cmd,GbResult code,uint64_t accepted_before)
{
    GbBlocker b;
    CHECK(gb_first_blocker(&ctx,&b)==code && strcmp(b.command,cmd)==0 && b.call_index==gb_counters(&ctx).calls);
    CHECK(gb_counters(&ctx).accepted==accepted_before && gb_counters(&ctx).rejected==1);
    CHECK(gb_present()==GB_ERR_BLOCKED && gb_counters(&ctx).presents==0);
    return true;
}

static bool refuse_clear(void *user,uint32_t rgba,uint32_t mask)
{
    (void)user; (void)rgba; (void)mask;
    return false;
}

static bool wiring(void)
{
    const GbSinkOps empty={0};
    gb_init(&ctx,&empty);
    CHECK(gb_glClear(GB_GL_COLOR_BUFFER_BIT|GB_GL_DEPTH_BUFFER_BIT)==GB_ERR_SINK);
    CHECK(blocked("glClear",GB_ERR_SINK,0) && gb_counters(&ctx).clears==0);
    gb_init(&ctx,&empty);
    CHECK(gb_present()==GB_ERR_SINK && blocked("ViewGLESPresent",GB_ERR_SINK,0));
    gb_init(&ctx,&empty);
    CHECK(gb_glFlush()==GB_ERR_SINK && blocked("glFlush",GB_ERR_SINK,0) && gb_counters(&ctx).flushes==0);
    gb_init(&ctx,&empty);
    CHECK(gb_glLoadIdentity()==GB_ERR_SINK && blocked("glLoadIdentity",GB_ERR_SINK,0) && gb_counters(&ctx).matrix_emits==0);
    gb_init(&ctx,&empty);
    static const uint8_t tex[GB_TEX_BYTES]={0};
    GBuint name;
    OK(gb_glGenTextures(1,&name)); OK(gb_glBindTexture(GB_GL_TEXTURE_2D,name));
    CHECK(gb_glTexImage2D(GB_GL_TEXTURE_2D,0,GB_GL_RGBA,64,64,0,GB_GL_RGBA,GB_GL_UNSIGNED_BYTE,tex)==GB_ERR_SINK);
    CHECK(blocked("glTexImage2D",GB_ERR_SINK,2) && gb_counters(&ctx).texture_uploads==0);
    CHECK(attach()); ctx.ops.clear=refuse_clear;
    CHECK(gb_glClear(GB_GL_COLOR_BUFFER_BIT)==GB_ERR_SINK);
    CHECK(blocked("glClear",GB_ERR_SINK,0) && gb_counters(&ctx).clears==0);
    for(unsigned missing=0;missing<2;missing++) {
        CHECK(attach()); CHECK(clear_blue()); CHECK(arrays(left,NULL));
        if(missing)ctx.ops.draw_indexed=NULL; else ctx.ops.set_state=NULL;
        CHECK(gb_glDrawArrays(GB_GL_TRIANGLES,0,3)==GB_ERR_SINK);
        CHECK(blocked("glDrawArrays",GB_ERR_SINK,4));
        CHECK(!gb_counters(&ctx).draws && !gb_counters(&ctx).state_emits && fb.triangles==0);
    }
    gb_shutdown(&ctx);
    CHECK(gb_pixels_attach(&ctx,&fb,NULL,NULL)==GB_ERR_SINK && gb_present()==GB_ERR_NOT_INITIALIZED);
    CHECK(attach()); CHECK(clear_blue()); fb.deliver=NULL;
    CHECK(gb_present()==GB_ERR_SINK && blocked("ViewGLESPresent",GB_ERR_SINK,2));
    CHECK(receiver.attempts==0 && receiver.accepted==0);
    CHECK(attach()); CHECK(clear_blue()); receiver.refuse=true;
    CHECK(gb_present()==GB_ERR_SINK && blocked("ViewGLESPresent",GB_ERR_SINK,2));
    CHECK(receiver.attempts==1 && receiver.accepted==0 && fb.last_sink_error==GB_ERR_SINK);
    CHECK(attach());
    CHECK(gb_present()==GB_ERR_SINK && fb.last_sink_error==GB_ERR_STATE);
    CHECK(receiver.attempts==0 && gb_counters(&ctx).presents==0);
    return true;
}

static bool bounds(void)
{
    static const float square[6][3]={{-1,1,0},{1,1,0},{-1,-1,0},{1,1,0},{-1,-1,0},{1,-1,0}};
    CHECK(attach()); CHECK(clear_blue()); CHECK(arrays(square,NULL));
    OK(gb_glDrawArrays(GB_GL_TRIANGLES,0,6)); OK(gb_present());
    CHECK(receiver.changed==96000 && guards_intact());
    for(unsigned y=0;y<400;y++)for(unsigned x=0;x<240;x++) {
        const uint8_t white[4]={255,255,255,255};
        if(memcmp(pixel(x,y),white,4)!=0)CHECK(false);
    }
    CHECK(gb_present()==GB_ERR_SINK && gb_counters(&ctx).presents==1 && receiver.attempts==1);
    CHECK(attach()); CHECK(clear_blue()); CHECK(arrays(left,NULL));
    CHECK(gb_glDrawArrays(GB_GL_TRIANGLES,0,GB_MAX_DRAW_INDICES+3)==GB_ERR_OUT_OF_RANGE);
    CHECK(blocked("glDrawArrays",GB_ERR_OUT_OF_RANGE,4) && guards_intact());
    CHECK(attach()); CHECK(clear_blue());
    GbHardwareState hw={0xffffu,0,0,GB_BLEND_OPAQUE,0,240,400};
    const GbVertex v[3]={{-0.75f,0.75f,0,0,0,1,1,1,1},{-0.25f,0.75f,0,0,0,1,1,1,1},{-0.75f,0.25f,0,0,0,1,1,1,1}};
    const uint16_t bad_index[6]={0,1,2,0,1,3};
    CHECK(!ctx.ops.draw_indexed(&fb,&hw,v,3,bad_index,6) && fb.last_sink_error==GB_ERR_OUT_OF_RANGE);
    CHECK(!ctx.ops.draw_indexed(&fb,&hw,v,3,bad_index,(GB_PIXELS_MAX_TRIANGLES+1)*3) && fb.last_sink_error==GB_ERR_OUT_OF_RANGE);
    OK(gb_present()); CHECK(receiver.changed==0 && guards_intact());
    static float bad_pos[6][3];
    memcpy(bad_pos,square,sizeof bad_pos);
    const float bad_values[]={1.01f,-1.01f,NAN,INFINITY};
    for(unsigned i=0;i<sizeof bad_values/sizeof bad_values[0];i++) {
        bad_pos[5][0]=bad_values[i];
        CHECK(attach()); CHECK(clear_blue()); CHECK(arrays(bad_pos,NULL));
        CHECK(gb_glDrawArrays(GB_GL_TRIANGLES,0,6)==GB_ERR_SINK && fb.last_sink_error==GB_ERR_BAD_VALUE);
        CHECK(blocked("glDrawArrays",GB_ERR_SINK,4) && gb_counters(&ctx).draws==0);
        CHECK(receiver.attempts==0);
        for(unsigned j=0;j<GB_PIXELS_BYTES;j+=4)if(memcmp(fb.rgba+j,background,4)!=0)CHECK(false);
        CHECK(guards_intact());
    }
    CHECK(attach()); CHECK(clear_blue()); CHECK(arrays(left,NULL));
    for(unsigned i=0;i<GB_PIXELS_MAX_TRIANGLES;i++)OK(gb_glDrawArrays(GB_GL_TRIANGLES,0,3));
    CHECK(gb_glDrawArrays(GB_GL_TRIANGLES,0,3)==GB_ERR_SINK && fb.last_sink_error==GB_ERR_OUT_OF_RANGE);
    CHECK(gb_counters(&ctx).draws==GB_PIXELS_MAX_TRIANGLES && guards_intact());
    return true;
}

static bool unsupported(void)
{
    const GBenum caps[]={GB_GL_DEPTH_TEST,GB_GL_BLEND,GB_GL_TEXTURE_2D,GB_GL_CULL_FACE};
    for(unsigned i=0;i<sizeof caps/sizeof caps[0];i++) {
        CHECK(attach()); CHECK(gb_glEnable(caps[i])==GB_ERR_UNSUPPORTED);
        CHECK(blocked("glEnable",GB_ERR_UNSUPPORTED,0));
    }
    CHECK(attach()); CHECK(gb_glClear(GB_GL_DEPTH_BUFFER_BIT)==GB_ERR_UNSUPPORTED);
    CHECK(blocked("glClear",GB_ERR_UNSUPPORTED,0));
    CHECK(attach()); CHECK(gb_glDrawArrays(1,0,0)==GB_ERR_UNSUPPORTED);
    CHECK(blocked("glDrawArrays",GB_ERR_UNSUPPORTED,0));
    CHECK(attach()); CHECK(gb_glViewport(1,0,240,400)==GB_ERR_UNSUPPORTED);
    CHECK(blocked("glViewport",GB_ERR_UNSUPPORTED,0));
    CHECK(attach());
    const float transform[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0.5f,0,0,1};
    CHECK(gb_glLoadMatrixf(transform)==GB_ERR_SINK && fb.last_sink_error==GB_ERR_UNSUPPORTED);
    CHECK(blocked("glLoadMatrixf",GB_ERR_SINK,0) && gb_counters(&ctx).matrix_emits==0);
    return true;
}

int main(void)
{
    if(!positive() || !wiring() || !bounds() || !unsupported())return 1;
    gb_shutdown(&ctx);
    printf("PASS 4 offline groups; checks=%u; context=%zu; sink=%zu; rgba=%u bytes\n",
           checks,sizeof ctx,sizeof fb,GB_PIXELS_BYTES);
    return 0;
}
