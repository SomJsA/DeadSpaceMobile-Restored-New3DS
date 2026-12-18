#ifndef N3_FONT_H
#define N3_FONT_H
#include <stddef.h>
#include <stdint.h>

#define NF_MAX_FONT (2u*1024u*1024u)
#define NF_MAX_TABLES 128u
#define NF_MAX_GROUPS 16384u
#define NF_MAX_GLYPH_SIDE 256u
#define NF_MAX_ATLAS_SIDE 1024u
#define NF_MAX_GLYPH_SPAN (256u*1024u)
#define NF_MAX_ATLAS_SPAN (2u*1024u*1024u)
typedef enum { NF_OK, NF_MISSING, NF_EMPTY, NF_ARGUMENT, NF_TRUNCATED,
               NF_CORRUPT, NF_UNSUPPORTED, NF_LIMIT } NfResult;
/* Parsed, borrowed view. Treat members as private; bytes immutable and alive
 * until all retained consumers are gone. Never project these layouts to guest.
 * Caller must pass genuinely accessible spans; outputs must not alias inputs,
 * except the returned borrowed span from nf_outline. */
typedef struct { uint32_t off, len; } NfSlice;
typedef struct {
    const uint8_t *data;
    NfSlice cmap,hmtx,loca,glyf;
    uint16_t units, glyphs, long_metrics, cmap_format, loca_width;
} NfFont;
typedef struct { uint16_t advance; int16_t lsb; } NfMetrics;
NfResult nf_open(NfFont *out,const uint8_t *data,size_t size);
NfResult nf_lookup(const NfFont *f,uint32_t scalar,uint16_t *gid);
NfResult nf_metrics(const NfFont *f,uint16_t gid,NfMetrics *out);
/* Structural outline span only; not glyph program/contour validation.
 * An empty loca interval yields NF_EMPTY, not NF_MISSING. */
NfResult nf_outline(const NfFont *f,uint16_t gid,const uint8_t **bytes,size_t *size);

typedef struct { const uint8_t *data; size_t bytes,stride; uint32_t w,h; } NfMask;
typedef struct { uint8_t *data; size_t bytes,stride; uint32_t w,h; } NfAtlas;
typedef struct { uint32_t x,y,w,h,ink; } NfStamp;
/* Grey A8 top-down rows, 0 transparent / 255 opaque. Copies only clipped
 * rectangle (including transparent bytes), not source-over compositing.
 * Caller allocates and clears a dedicated atlas slot, handles bearings and
 * texture upload separately. Source must be a real raster backend's output.
 * No intersect/zero-size: NF_EMPTY and no write. With intersect but no ink,
 * zero rectangle is copied, NF_EMPTY and stamp.ink==0. Errors don't touch atlas. */
NfResult nf_copy_mask(const NfMask *src,const NfAtlas *dst,int32_t x,int32_t y,NfStamp *out);
#endif
