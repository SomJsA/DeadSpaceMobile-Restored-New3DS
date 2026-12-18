#ifndef N3DS_GLESBRIDGE_H
#define N3DS_GLESBRIDGE_H
/*
 * glesbridge: small, allocation-free GLES1/2-ABI -> abstract N3D/PICA sink.
 * It is a compatibility slice, not a complete GLES driver and not a game hook.
 * Actual GL argument widths follow Khronos GLES C ABI on 32-bit ARM AAPCS.
 * Define GLESBRIDGE_RAW_GL_NAMES to redirect source-level gl* calls to gb_gl*
 * (source compatibility only; this is not loader/ELF interposition).
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define GB_MAX_TEXTURES 4u
#define GB_MAX_CLIENT_VERTICES 65536u
#define GB_MAX_DRAW_INDICES 3072u      /* 1024 independent triangles */
#define GB_TEX_DIM 64u
#define GB_TEX_BYTES (GB_TEX_DIM*GB_TEX_DIM*4u)
#define GB_VIEWPORT_W 240
#define GB_VIEWPORT_H 400

typedef uint32_t GBbitfield;
typedef uint8_t GBboolean;
typedef uint32_t GBenum;
typedef int32_t GBint;
typedef int32_t GBsizei;
typedef float GBfloat;
typedef uint32_t GBuint;
typedef char GBchar;
typedef GBboolean Gbboolean; /* spelling used by implementation internals */
typedef GBenum Gbenum;
typedef GBfloat Gbfloat;
typedef GBuint Gbuint;
typedef GBsizei Gbsizei;

/* Subset of GL_* numeric constants from the public GLES ABI. */
#define GB_GL_FALSE 0u
#define GB_GL_TRUE 1u
#define GB_GL_NO_ERROR 0u
#define GB_GL_TRIANGLES 0x0004u
#define GB_GL_FLOAT 0x1406u
#define GB_GL_UNSIGNED_BYTE 0x1401u
#define GB_GL_UNSIGNED_SHORT 0x1403u
#define GB_GL_DEPTH_BUFFER_BIT 0x00000100u
#define GB_GL_STENCIL_BUFFER_BIT 0x00000400u
#define GB_GL_COLOR_BUFFER_BIT 0x00004000u
#define GB_GL_ALWAYS 0x0207u
#define GB_GL_LESS 0x0201u
#define GB_GL_LEQUAL 0x0203u
#define GB_GL_ZERO 0u
#define GB_GL_ONE 1u
#define GB_GL_SRC_ALPHA 0x0302u
#define GB_GL_ONE_MINUS_SRC_ALPHA 0x0303u
#define GB_GL_TEXTURE_2D 0x0DE1u
#define GB_GL_TEXTURE0 0x84C0u
#define GB_GL_TEXTURE_MIN_FILTER 0x2801u
#define GB_GL_TEXTURE_MAG_FILTER 0x2800u
#define GB_GL_NEAREST 0x2600u
#define GB_GL_RGBA 0x1908u
#define GB_GL_DEPTH_TEST 0x0B71u
#define GB_GL_BLEND 0x0BE2u
#define GB_GL_CULL_FACE 0x0B44u
#define GB_GL_VERTEX_ARRAY 0x8074u
#define GB_GL_NORMAL_ARRAY 0x8075u
#define GB_GL_COLOR_ARRAY 0x8076u
#define GB_GL_TEXTURE_COORD_ARRAY 0x8078u
#define GB_GL_MODELVIEW 0x1700u
#define GB_GL_PROJECTION 0x1701u
#define GB_GL_TEXTURE 0x1702u
#define GB_GL_FRAMEBUFFER 0x8D40u
#define GB_GL_FRAMEBUFFER_OES 0x8D40u

typedef enum {
    GB_OK=0,
    GB_ERR_UNSUPPORTED=-1001,
    GB_ERR_BAD_POINTER=-1002,
    GB_ERR_BAD_VALUE=-1003,
    GB_ERR_OUT_OF_RANGE=-1004,
    GB_ERR_STATE=-1005,
    GB_ERR_SINK=-1006,
    GB_ERR_BLOCKED=-1007,
    GB_ERR_NOT_INITIALIZED=-1008
} GbResult;

typedef enum { GB_MATRIX_MODELVIEW=0, GB_MATRIX_PROJECTION=1 } GbMatrixSpace;
typedef enum { GB_BLEND_OPAQUE=0, GB_BLEND_ALPHA=1 } GbBlendMode;

/* Exactly the N3D_DrawVertex layout used by phase4/draw and renderloop. */
typedef struct {
    float x,y,z;
    float u,v;
    float r,g,b,a;
} GbVertex;

/* Normalized hardware state; four fields are N3D_DrawState-compatible. */
typedef struct {
    uint16_t texture_slot;  /* 0..GB_MAX_TEXTURES-1, generated name minus one */
    uint8_t depth_test;     /* enabled && depth func maps to fixed GREATER */
    uint8_t depth_write;    /* glDepthMask */
    uint8_t blend_mode;     /* GbBlendMode; opaque or SRC_ALPHA/1-SRC_ALPHA */
    uint8_t texture_enabled;
    uint16_t viewport_width,viewport_height;
} GbHardwareState;

typedef struct {
    const uint8_t *rgba; uint16_t width,height;
} GbTextureView;

/*
 * Thin backend-neutral sink. All pointers are borrowed only for the duration
 * of a callback. Operations must be forwarded in order. Existing N3D backend
 * mapping: set_state -> dirty N3D state, set_matrix -> projection/modelView,
 * draw_indexed -> N3D vertices+u16 indices, present -> C3D_FrameEnd.
 * A missing callback fails the operation that requires it, just like false.
 */
typedef struct {
    void *user;
    bool (*set_state)(void *user,const GbHardwareState *state);
    bool (*set_matrix)(void *user,GbMatrixSpace space,const float *gl_column_major_16);
    bool (*define_texture)(void *user,uint16_t slot,const GbTextureView *texture);
    bool (*clear)(void *user,uint32_t rgba8,uint32_t depth_and_color_bits);
    bool (*draw_indexed)(void *user,const GbHardwareState *state,
                         const GbVertex *compact_vertices,uint32_t vertex_count,
                         const uint16_t *sequential_indices,uint32_t index_count);
    bool (*flush)(void *user);
    bool (*present)(void *user);
} GbSinkOps;

typedef struct {
    GbResult code;
    uint32_t call_index;      /* 1-based across all ABI calls */
    const char *command;      /* static literal; valid for context lifetime */
    uint32_t argument;        /* rejected enum/mask/range when applicable */
} GbBlocker;

/* Public counters useful in diagnostics; no hidden heap allocation. */
typedef struct {
    uint64_t calls, accepted, rejected;
    uint64_t state_emits,matrix_emits,texture_uploads,clears,draws,flushes,presents;
    uint64_t expanded_vertices,submitted_indices,triangles;
} GbCounters;

typedef struct {
    uint16_t size,type,stride; const void *pointer; uint8_t enabled; uint8_t defined;
} GbArray;

typedef struct {
    uint8_t rgba[GB_TEX_BYTES];
    uint8_t generated,defined,min_nearest,mag_nearest;
    uint16_t width,height;
} GbTexture;

/* Caller-owned. Put in BSS/static storage on bounded devices; ~179 KiB. */
typedef struct {
    GbSinkOps ops;
    bool initialized,blocked;
    bool color_only;          /* private profile flag set by gb_pixels_attach */
    GbBlocker blocker;
    GbCounters counts;
    /* Normalized GL state. */
    Gbboolean depth_enabled,blend_enabled,texture2d_enabled;
    GBenum depth_func,blend_src,blend_dst;
    Gbboolean depth_mask;
    GBfloat clear_r;
    GBfloat clear_g;
    GBfloat clear_b;
    GBfloat clear_a;
    GBenum matrix_mode;
    GbHardwareState hardware;
    /* Named textures and client arrays. */
    GbTexture textures[GB_MAX_TEXTURES];
    uint32_t next_texture,active_unit;
    GbArray vertex_array,texcoord_array,color_array;
    /* Scratch emitted to sink; compact duplicate vertices in index order. */
    GbVertex scratch_vertices[GB_MAX_DRAW_INDICES];
    uint16_t scratch_indices[GB_MAX_DRAW_INDICES];
} GbContext;

void gb_init(GbContext *ctx,const GbSinkOps *ops);
void gb_shutdown(GbContext *ctx);
GbResult gb_first_blocker(const GbContext *ctx,GbBlocker *out);
GbCounters gb_counters(const GbContext *ctx);

/* Supported ABI slice. Every rejection is sticky at the first failure. */
GBenum gb_glGetError(void);
GbResult gb_glEnable(Gbenum cap);
GbResult gb_glDisable(Gbenum cap);
GbResult gb_glDepthFunc(Gbenum func);
GbResult gb_glDepthMask(GBboolean flag);
GbResult gb_glBlendFunc(Gbenum sfactor,Gbenum dfactor);
GbResult gb_glColorMask(GBboolean r,GBboolean g,GBboolean b,GBboolean a);
GbResult gb_glClearColor(GBfloat r,GBfloat g,GBfloat b,GBfloat a);
GbResult gb_glClear(GBbitfield mask);
GbResult gb_glViewport(GBint x,GBint y,GBsizei width,GBsizei height);
GbResult gb_glMatrixMode(Gbenum mode);
GbResult gb_glLoadIdentity(void);
GbResult gb_glLoadMatrixf(const GBfloat *m);
GbResult gb_glBindFramebuffer(Gbenum target,GBuint framebuffer);
GbResult gb_glActiveTexture(Gbenum texture);
GbResult gb_glGenTextures(GBsizei n,GBuint *names);
GbResult gb_glBindTexture(Gbenum target,GBuint texture);
GbResult gb_glTexImage2D(Gbenum target,GBint level,GBint internalformat,GBsizei width,GBsizei height,
                         GBint border,Gbenum format,GBenum type,const void *pixels);
GbResult gb_glTexParameteri(Gbenum target,GBenum pname,GBint param);
GbResult gb_glEnableClientState(Gbenum array);
GbResult gb_glDisableClientState(Gbenum array);
GbResult gb_glVertexPointer(GBint size,GBenum type,GBsizei stride,const void *pointer);
GbResult gb_glTexCoordPointer(GBint size,GBenum type,GBsizei stride,const void *pointer);
GbResult gb_glColorPointer(GBint size,GBenum type,GBsizei stride,const void *pointer);
GbResult gb_glDrawElements(Gbenum mode,GBsizei count,GBenum type,const void *indices);
GbResult gb_glDrawArrays(Gbenum mode,GBint first,GBsizei count);
GbResult gb_glFlush(void);
GbResult gb_glFinish(void);
/* Non-GL presentation edge: engine's actual ViewGLESPresent() should call this. */
GbResult gb_present(void);

extern const char *const gb_supported_import_names[];
extern const uint32_t gb_supported_import_count;

#ifdef GLESBRIDGE_RAW_GL_NAMES
#define glGetError gb_glGetError
#define glEnable gb_glEnable
#define glDisable gb_glDisable
#define glDepthFunc gb_glDepthFunc
#define glDepthMask gb_glDepthMask
#define glBlendFunc gb_glBlendFunc
#define glColorMask gb_glColorMask
#define glClearColor gb_glClearColor
#define glClear gb_glClear
#define glViewport gb_glViewport
#define glMatrixMode gb_glMatrixMode
#define glLoadIdentity gb_glLoadIdentity
#define glLoadMatrixf gb_glLoadMatrixf
#define glBindFramebuffer gb_glBindFramebuffer
#define glBindFramebufferOES gb_glBindFramebuffer
#define glActiveTexture gb_glActiveTexture
#define glGenTextures gb_glGenTextures
#define glBindTexture gb_glBindTexture
#define glTexImage2D gb_glTexImage2D
#define glTexParameteri gb_glTexParameteri
#define glEnableClientState gb_glEnableClientState
#define glDisableClientState gb_glDisableClientState
#define glVertexPointer gb_glVertexPointer
#define glTexCoordPointer gb_glTexCoordPointer
#define glColorPointer gb_glColorPointer
#define glDrawElements gb_glDrawElements
#define glDrawArrays gb_glDrawArrays
#define glFlush gb_glFlush
#define glFinish gb_glFinish
#endif
#endif
