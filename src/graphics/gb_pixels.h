#ifndef GB_PIXELS_H
#define GB_PIXELS_H

#include "glesbridge.h"

#define GB_PIXELS_STRIDE (GB_VIEWPORT_W * 4u)
#define GB_PIXELS_BYTES (GB_PIXELS_STRIDE * GB_VIEWPORT_H)
#define GB_PIXELS_MAX_TRIANGLES 64u    /* cumulative between clear/present */

typedef struct {
    const uint8_t *rgba;        /* top row first; byte order R,G,B,A */
    uint32_t width,height,stride,bytes;
    uint64_t fnv1a64;           /* all bytes in row order, diagnostic only */
} GbPixelFrame;

/* Synchronous. Borrow only until return; true only after consuming the frame.
 * Do not reenter the bridge or modify the buffers. No OS display is implied. */
typedef bool (*GbPixelPresent)(void *user,const GbPixelFrame *frame);

typedef struct {
    uint8_t rgba[GB_PIXELS_BYTES];
    GbPixelPresent deliver;
    void *user;
    bool frame_open;
    uint32_t triangles;
    GbResult last_sink_error;   /* detail when a bridge sink callback returned false */
} GbPixels;

/* Both objects are caller-owned; keep them alive and out of the stack. A
 * failed attach does not change the current context; always check the return. */
GbResult gb_pixels_attach(GbContext *ctx,GbPixels *sink,GbPixelPresent deliver,void *user);

#endif
