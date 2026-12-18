#ifndef GB_ARM_H
#define GB_ARM_H
#include "gb_pixels.h"

/* Edge tags are supplied by the trusted guest dispatcher, not guest arguments. */
typedef struct { uint32_t pc,lr; } GbArmEdge;
typedef struct { const float *ptr; size_t bytes; GBint size; GBenum type; GBsizei stride; } GbArmArray;
typedef struct { const uint16_t *ptr; size_t bytes; GBenum type; } GbArmIndices;
typedef enum { GB_ARM_RGBA8=1, GB_ARM_RGBA4=2 } GbArmFormat;
typedef struct { uint32_t width,height,stride; GbArmFormat format; } GbArmLayout;
typedef enum { GB_ARM_GUEST_DISPATCH=1, GB_ARM_HOST_SYNTHETIC=2 } GbArmSource;
typedef struct {
    GbArmSource source;
    GbArmEdge first_draw,last_draw,present;
    uint32_t width,height,stride,draws,triangles,changed_pixels;
    uint64_t before_fnv1a64,after_fnv1a64;
} GbArmRecord;
typedef struct { GbResult code; GbArmEdge edge; const char *stage; } GbArmFault;

/* Caller-owned static storage; private members. Single owner, no reentry. */
typedef struct {
    GbContext ctx;
    GbPixels pixels;
    GbPixelPresent consume;
    void *user;
    uint64_t clear_count,base_draws,present_count;
    uint32_t draws;
    GbArmEdge first_draw,last_draw;
    GbArmFault fault;
    bool in_present,latched,taken;
    GbArmRecord candidate,record;
    uint8_t background[4];
} GbArm;

/* Exactly the bridge's actual normalized output layout, not a scaling promise. */
GbResult gb_arm_attach(GbArm *b,GbArmLayout layout,GbPixelPresent consume,void *user);
void gb_arm_shutdown(GbArm *b);
GbResult gb_arm_clear(GbArm *b,GbArmEdge e,GBbitfield mask);
/* Client memory must be a readable, aligned host span of actual typed values,
 * stable until return (not a numeric guest address). NULL indices => arrays. */
GbResult gb_arm_draw(GbArm *b,GbArmEdge e,GBenum mode,GBint first,GBsizei count,
                     const GbArmArray *pos,const GbArmArray *color,const GbArmIndices *indices);
GbResult gb_arm_present(GbArm *b,GbArmEdge e);
bool gb_arm_take(GbArm *b,GbArmRecord *out);

/* RGBA8 byte offset only; logical origin top-left, padded destination rows
 * allowed. For 90 degrees destination dimensions are (height,width). No I/O. */
typedef enum { GB_ARM_0=0, GB_ARM_CW90=1, GB_ARM_180=2, GB_ARM_CCW90=3 } GbArmRotation;
bool gb_arm_rgba_offset(uint32_t width,uint32_t height,uint32_t x,uint32_t y,
                        GbArmRotation rotation,size_t stride,size_t bytes,size_t *out);
#endif
