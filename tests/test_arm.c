/* Host-only synthetic geometry and callback probes; never linked for 3DS. */
#include "gb_arm.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GB_ARM_SYNTHETIC
#error This file is synthetic host-only
#endif

static unsigned checks;
#define CHECK(x) do { ++checks; if(!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static GbArm b;
static const GbArmEdge cl={0x1000,0x2001}, d1={0x1100,0x2101}, d2={0x1200,0x2201}, pr={0x1300,0x2301};
static const float vertices[]={-1,1,0, -.5f,1,0, -1,.5f,0};
static const float point[]={0,0,0, 0,0,0, 0,0,0};
static const uint16_t index3[]={0,1,2}, index_oob[]={0,1,65535};
static const GbArmArray positions={vertices,sizeof(vertices),3,GB_GL_FLOAT,12};
static const GbArmIndices indices={index3,sizeof(index3),GB_GL_UNSIGNED_SHORT};
static const GbArmLayout rgba8={240,400,960,GB_ARM_RGBA8};
static GbArmRecord rec;
typedef struct { bool accept; unsigned calls; bool verify; } Consumer;
static Consumer consumer;

static uint8_t expected_pixel(uint32_t x,uint32_t y)
{
    return ((2*x+1)*100+(2*y+1)*60<12000)?255:0;
}

static bool sink(void *user,const GbPixelFrame *f)
{
    Consumer *s=user;
    ++s->calls;
    CHECK(!gb_arm_take(&b,&rec)); /* no record before acceptance/return */
    CHECK(f->width==240 && f->height==400 && f->stride==960 && f->bytes==384000);
    if(s->verify) {
        bool exact=true;
        for(uint32_t y=0;y<f->height;y++)for(uint32_t x=0;x<f->width;x++) {
            const uint8_t v=expected_pixel(x,y);
            const uint8_t *p=f->rgba+y*f->stride+x*4;
            exact=exact && p[0]==v && p[1]==v && p[2]==v && p[3]==255;
        }
        CHECK(exact);
    }
    return s->accept;
}

static void attach(bool accept)
{
    gb_arm_shutdown(&b);
    consumer=(Consumer){accept,0,false};
    CHECK(gb_arm_attach(&b,rgba8,sink,&consumer)==GB_OK);
}

static void clear(void)
{
    CHECK(gb_glClearColor(0,0,0,1)==GB_OK);
    CHECK(gb_arm_clear(&b,cl,GB_GL_COLOR_BUFFER_BIT)==GB_OK);
}

static void draw(void)
{
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&positions,NULL,NULL)==GB_OK);
}

static void blank_present(unsigned calls)
{
    CHECK(gb_arm_present(&b,pr)==GB_OK);
    CHECK(consumer.calls==calls);
    CHECK(!gb_arm_take(&b,&rec));
}

static void negatives(void)
{
    CHECK(gb_arm_attach(&b,rgba8,NULL,NULL)==GB_ERR_SINK);
    CHECK(gb_arm_attach(&b,(GbArmLayout){240,400,960,GB_ARM_RGBA4},sink,&consumer)==GB_ERR_UNSUPPORTED);
    CHECK(gb_arm_attach(&b,(GbArmLayout){320,480,640,GB_ARM_RGBA4},sink,&consumer)==GB_ERR_UNSUPPORTED);
    CHECK(gb_arm_attach(&b,(GbArmLayout){240,400,959,GB_ARM_RGBA8},sink,&consumer)==GB_ERR_UNSUPPORTED);
    CHECK(!gb_arm_take(&b,&rec));
    attach(true);
    CHECK(gb_arm_present(&b,pr)==GB_ERR_SINK && b.pixels.last_sink_error==GB_ERR_STATE);
    CHECK(consumer.calls==0 && !gb_arm_take(&b,&rec));
    attach(true); clear(); draw();
    CHECK(!gb_arm_take(&b,&rec) && consumer.calls==0); /* frame not presented */
    attach(false); clear(); draw();
    CHECK(gb_arm_present(&b,pr)==GB_ERR_SINK);
    CHECK(consumer.calls==1 && !gb_arm_take(&b,&rec));
    CHECK(gb_arm_present(&b,pr)==GB_ERR_BLOCKED);
    attach(true); clear(); draw(); b.consume=NULL;
    CHECK(gb_arm_present(&b,pr)==GB_ERR_SINK && !gb_arm_take(&b,&rec));

    attach(true); clear(); blank_present(1);
    clear(); draw(); clear(); blank_present(2);
    clear();
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,0,NULL,NULL,NULL)==GB_OK);
    blank_present(3);
    clear();
    const GbArmArray degenerate={point,sizeof(point),3,GB_GL_FLOAT,0};
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&degenerate,NULL,NULL)==GB_OK);
    blank_present(4);
    CHECK(gb_glClearColor(1,1,1,1)==GB_OK);
    CHECK(gb_arm_clear(&b,cl,GB_GL_COLOR_BUFFER_BIT)==GB_OK);
    draw(); blank_present(5); /* coverage, but identical RGBA */

    attach(true); clear(); draw();
    GbArmArray bad=positions; bad.type=GB_GL_UNSIGNED_BYTE;
    CHECK(gb_arm_draw(&b,d2,GB_GL_TRIANGLES,0,3,&bad,NULL,NULL)==GB_ERR_UNSUPPORTED);
    CHECK(b.fault.edge.pc==d2.pc && strcmp(b.fault.stage,"position array")==0);
    CHECK(gb_arm_present(&b,pr)==GB_ERR_BLOCKED && !gb_arm_take(&b,&rec) && consumer.calls==0);
    attach(true); clear(); draw();
    CHECK(gb_glEnable(GB_GL_TEXTURE_2D)==GB_ERR_UNSUPPORTED);
    CHECK(gb_arm_present(&b,pr)==GB_ERR_BLOCKED && !gb_arm_take(&b,&rec));
    GbBlocker blocker;
    CHECK(gb_first_blocker(&b.ctx,&blocker)==GB_ERR_UNSUPPORTED && strcmp(blocker.command,"glEnable")==0);
    attach(true); clear(); draw();
    CHECK(gb_arm_present(&b,(GbArmEdge){0,pr.lr})==GB_ERR_BAD_VALUE);
    CHECK(!gb_arm_take(&b,&rec) && consumer.calls==0);

    attach(true); clear();
    CHECK(gb_glClear(GB_GL_COLOR_BUFFER_BIT)==GB_OK); /* bypass detection */
    CHECK(gb_arm_present(&b,pr)==GB_ERR_STATE && !gb_arm_take(&b,&rec));
    attach(true); clear(); draw();
    CHECK(gb_present()==GB_ERR_SINK); /* no actual adapter present edge */
    CHECK(!gb_arm_take(&b,&rec) && consumer.calls==0);
    puts("PASS synthetic no-frame, empty/rejected callback, clear-only, erased, zero, degenerate, same-color, unsupported, origin");
}

static void limits(void)
{
    GbArmArray bad=positions;
    attach(true); clear(); bad.stride=16;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&bad,NULL,NULL)==GB_ERR_UNSUPPORTED);
    attach(true); clear(); bad=positions; --bad.bytes;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&bad,NULL,NULL)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear(); bad=positions; bad.bytes=SIZE_MAX;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&bad,NULL,NULL)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear();
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,INT_MAX,3,&positions,NULL,NULL)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear();
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,INT_MAX-1,&positions,NULL,NULL)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear();
    GbArmIndices ix=indices; --ix.bytes;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&positions,NULL,&ix)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear(); ix=indices; ix.ptr=index_oob;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&positions,NULL,&ix)==GB_ERR_OUT_OF_RANGE);
    attach(true); clear(); ix=indices; ix.type=GB_GL_UNSIGNED_BYTE;
    CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&positions,NULL,&ix)==GB_ERR_UNSUPPORTED);
    attach(true); clear();
    const GbArmArray degenerate={point,sizeof(point),3,GB_GL_FLOAT,0};
    for(unsigned i=0;i<GB_PIXELS_MAX_TRIANGLES;i++)
        CHECK(gb_arm_draw(&b,d1,GB_GL_TRIANGLES,0,3,&degenerate,NULL,NULL)==GB_OK);
    CHECK(gb_arm_draw(&b,d2,GB_GL_TRIANGLES,0,3,&degenerate,NULL,NULL)==GB_ERR_SINK);
    CHECK(b.pixels.last_sink_error==GB_ERR_OUT_OF_RANGE);
    CHECK(gb_arm_present(&b,pr)==GB_ERR_BLOCKED && !gb_arm_take(&b,&rec));

    size_t off=999;
    CHECK(gb_arm_rgba_offset(3,2,0,0,GB_ARM_0,16,28,&off) && off==0);
    CHECK(gb_arm_rgba_offset(3,2,2,1,GB_ARM_0,16,28,&off) && off==24);
    CHECK(gb_arm_rgba_offset(3,2,0,0,GB_ARM_CW90,12,32,&off) && off==4);
    CHECK(gb_arm_rgba_offset(3,2,2,1,GB_ARM_CW90,12,32,&off) && off==24);
    CHECK(gb_arm_rgba_offset(3,2,0,0,GB_ARM_CCW90,12,32,&off) && off==24);
    CHECK(gb_arm_rgba_offset(3,2,2,1,GB_ARM_CCW90,12,32,&off) && off==4);
    CHECK(gb_arm_rgba_offset(3,2,0,0,GB_ARM_180,16,28,&off) && off==24);
    CHECK(gb_arm_rgba_offset(240,400,0,0,GB_ARM_CW90,1600,384000,&off) && off==1596);
    CHECK(gb_arm_rgba_offset(240,400,239,399,GB_ARM_CW90,1600,384000,&off) && off==382400);
    CHECK(!gb_arm_rgba_offset(240,400,0,0,GB_ARM_CW90,1599,384000,&off));
    CHECK(!gb_arm_rgba_offset(3,2,0,0,GB_ARM_CW90,12,31,&off));
    CHECK(!gb_arm_rgba_offset(3,2,3,0,GB_ARM_0,16,28,&off));
    CHECK(!gb_arm_rgba_offset(3,2,0,0,(GbArmRotation)4,16,28,&off));
    CHECK(!gb_arm_rgba_offset(0,2,0,0,GB_ARM_0,16,28,&off));
    CHECK(!gb_arm_rgba_offset(1,2,0,0,GB_ARM_0,SIZE_MAX,SIZE_MAX,&off));
    CHECK(!gb_arm_rgba_offset(UINT32_MAX,UINT32_MAX,0,0,GB_ARM_0,SIZE_MAX,SIZE_MAX,&off));
    CHECK(off==382400);
    puts("PASS synthetic rotation, row padding, span bounds, format/stride and arithmetic limits");
}

static void positive(void)
{
    attach(true); clear(); blank_present(1);
    clear(); draw();
    CHECK(gb_arm_draw(&b,d2,GB_GL_TRIANGLES,0,3,&positions,NULL,&indices)==GB_OK);
    CHECK(gb_glFlush()==GB_OK && !gb_arm_take(&b,&rec));
    consumer.verify=true;
    CHECK(gb_arm_present(&b,pr)==GB_OK && consumer.calls==2);
    CHECK(gb_arm_take(&b,&rec));
    CHECK(rec.source==GB_ARM_HOST_SYNTHETIC && rec.first_draw.pc==d1.pc && rec.last_draw.lr==d2.lr && rec.present.pc==pr.pc);
    CHECK(rec.width==240 && rec.height==400 && rec.stride==960 && rec.draws==2 && rec.triangles==2);
    uint32_t changed=0;
    uint64_t before=UINT64_C(14695981039346656037),after=before;
    for(uint32_t y=0;y<400;y++)for(uint32_t x=0;x<240;x++) {
        const uint8_t v=expected_pixel(x,y);
        changed+=(v!=0);
        for(unsigned channel=0;channel<4;channel++) {
            before=(before^(channel==3?255u:0u))*UINT64_C(1099511628211);
            after=(after^(channel==3?255u:v))*UINT64_C(1099511628211);
        }
    }
    CHECK(changed>0 && rec.changed_pixels==changed && rec.before_fnv1a64==before && rec.after_fnv1a64==after);
    printf("HOST_SYNTHETIC_ONLY width=%" PRIu32 " height=%" PRIu32 " stride=%" PRIu32
           " draws=%" PRIu32 " triangles=%" PRIu32 " changed_pixels=%" PRIu32
           " before=%016" PRIx64 " after=%016" PRIx64 "\n",rec.width,rec.height,rec.stride,
           rec.draws,rec.triangles,rec.changed_pixels,rec.before_fnv1a64,rec.after_fnv1a64);
    CHECK(!gb_arm_take(&b,&rec));
    clear(); draw();
    CHECK(gb_arm_present(&b,pr)==GB_OK && consumer.calls==3);
    CHECK(!gb_arm_take(&b,&rec));
}

int main(void)
{
    negatives(); limits(); positive();
    gb_arm_shutdown(&b);
    printf("PASS host-synthetic checks=%u\n",checks);
    return 0;
}
