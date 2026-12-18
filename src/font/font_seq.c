#include "font_seq.h"

enum { LIVE = 1, DEAD = 2 };

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int code(const font_seq_vm *vm, uint32_t pc) {
    /* A32 word alignment; Thumb needs a nonzero halfword address. */
    return (pc & ~1u) && ((pc & 1u) || !(pc & 3u)) && vm->entry(vm->ctx, pc);
}

font_seq_rc font_seq_open(font_seq *p, const font_seq_vm *vm, uint32_t info, uint32_t table) {
    uint8_t raw[20];
    uint32_t v[4];
    if (!p || !vm || !vm->read_guest || !vm->writable || !vm->entry || !vm->call)
        return FSEQ_ARG;
    if (p->state) return FSEQ_STATE;
    if (!table || (table & 3u)) return FSEQ_ARG;
    /* Read only the version before assuming the v0 structure's length. */
    if (!vm->read_guest(vm->ctx, table, raw, 4)) return FSEQ_MEMORY;
    if (le32(raw)) return FSEQ_VERSION;
    if (table > UINT32_MAX - 19u || !vm->read_guest(vm->ctx, table, raw, 20))
        return FSEQ_MEMORY;
    if (le32(raw)) return FSEQ_VERSION;
    for (unsigned i = 0; i < 4; ++i) {
        v[i] = le32(raw + 4u * (i + 1u));
        if ((v[i] || !i) && !code(vm, v[i])) return FSEQ_TABLE;
    }
    p->vm = *vm;
    p->info = info;
    p->get = v[0]; p->skip = v[1]; p->rewind = v[2]; p->drop = v[3];
    p->refs = 1; p->busy = 0; p->state = LIVE;
    return FSEQ_OK;
}

static int live(const font_seq *p) { return p && p->state == LIVE && !p->busy; }

static font_seq_rc invoke(font_seq *p, uint32_t pc, uint32_t r[4]) {
    if (!pc) return FSEQ_UNAVAILABLE;
    if (!code(&p->vm, pc)) return FSEQ_CALLBACK;
    p->busy = 1;
    int ok = p->vm.call(p->vm.ctx, pc, r);
    p->busy = 0;
    return ok ? FSEQ_OK : FSEQ_CALLBACK;
}

font_seq_rc font_seq_retain(font_seq *p) {
    if (!live(p) || p->refs == UINT32_MAX) return FSEQ_STATE;
    ++p->refs;
    return FSEQ_OK;
}

font_seq_rc font_seq_release(font_seq *p) {
    if (!live(p)) return FSEQ_STATE;
    if (--p->refs) return FSEQ_OK;
    p->state = DEAD; /* mark before calling guest, even on callback failure */
    uint32_t r[4] = {p->info, 0, 0, 0};
    return p->drop ? invoke(p, p->drop, r) : FSEQ_OK;
}

font_seq_rc font_seq_read(font_seq *p, uint32_t dst, uint32_t count, uint32_t *actual) {
    if (!actual) return FSEQ_ARG;
    *actual = 0;
    if (!live(p)) return FSEQ_STATE;
    if (!count) return FSEQ_OK;
    if (!dst || count - 1 > UINT32_MAX - dst || !p->vm.writable(p->vm.ctx, dst, count))
        return FSEQ_MEMORY;
    uint32_t r[4] = {p->info, dst, count, 0};
    font_seq_rc rc = invoke(p, p->get, r);
    if (rc != FSEQ_OK) return rc;
    if (r[0] > count) return FSEQ_RESULT;
    *actual = r[0];
    return FSEQ_OK;
}

font_seq_rc font_seq_skip(font_seq *p, int64_t count, int64_t *reported) {
    if (!reported) return FSEQ_ARG;
    *reported = 0;
    if (!live(p)) return FSEQ_STATE;
    if (count < 0) return FSEQ_ARG;
    if (!count) return FSEQ_OK;
    uint64_t n = (uint64_t)count;
    /* Darwin armv7 packs this 64-bit parameter into r1:r2, unlike AAPCS. */
    uint32_t r[4] = {p->info, (uint32_t)n, (uint32_t)(n >> 32), 0};
    font_seq_rc rc = invoke(p, p->skip, r);
    if (rc != FSEQ_OK) return rc;
    uint64_t got = (uint64_t)r[1] << 32 | r[0];
    if (got > n) return FSEQ_RESULT; /* includes negative off_t encoded in r1:r0 */
    *reported = (int64_t)got;
    return FSEQ_OK;
}

font_seq_rc font_seq_rewind(font_seq *p) {
    if (!live(p)) return FSEQ_STATE;
    uint32_t r[4] = {p->info, 0, 0, 0};
    return invoke(p, p->rewind, r);
}
