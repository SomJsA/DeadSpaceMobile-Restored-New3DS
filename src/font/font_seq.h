#ifndef N3_FONT_SEQ_H
#define N3_FONT_SEQ_H

#include <stdint.h>

/* Bridge contract, not a CGFont or a parser. Single scheduler, synchronous.
 * The VM owns memory checks, executable-entry admission and callback dispatch.
 * call must preserve the caller's VM state and propagate callback failures. */
typedef struct {
    void *ctx;
    int (*read_guest)(void *, uint32_t, uint8_t *, uint32_t);
    int (*writable)(void *, uint32_t, uint32_t);
    int (*entry)(void *, uint32_t); /* raw PC, including Thumb bit */
    int (*call)(void *, uint32_t, uint32_t r[4]); /* in/out registers */
} font_seq_vm;

typedef enum {
    FSEQ_OK, FSEQ_ARG, FSEQ_STATE, FSEQ_MEMORY, FSEQ_VERSION,
    FSEQ_TABLE, FSEQ_UNAVAILABLE, FSEQ_CALLBACK, FSEQ_RESULT
} font_seq_rc;

/* Caller-provided storage, initially zero; don't copy live objects or recycle
 * a dead record under the same externally visible handle. One ref on success.
 * The callback table is copied; info is opaque, not copied/freed by this code. */
typedef struct {
    font_seq_vm vm;
    uint32_t info, get, skip, rewind, drop, refs, state, busy;
} font_seq;

font_seq_rc font_seq_open(font_seq *, const font_seq_vm *, uint32_t info, uint32_t table);
font_seq_rc font_seq_retain(font_seq *);
font_seq_rc font_seq_release(font_seq *);
font_seq_rc font_seq_read(font_seq *, uint32_t dst, uint32_t count, uint32_t *actual);
font_seq_rc font_seq_skip(font_seq *, int64_t count, int64_t *reported);
font_seq_rc font_seq_rewind(font_seq *);

#endif
