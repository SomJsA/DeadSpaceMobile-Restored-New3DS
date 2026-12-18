#include "font_seq.h"

enum { TABLE = 0x20, BUF = 0x40, INFO = 0x1122, GET = 0x1100,
       SKIP = 0x1203, REWIND = 0x1300, DROP = 0x1401 };
static const uint8_t input[] = {0x31, 0x46, 0x53, 0x45, 0x51, 0x0a, 0xf0};
typedef struct {
    font_seq *obj;
    uint8_t mem[96];
    uint32_t pos, calls, drops, max_read, fault, malicious;
    uint64_t last_delta;
    uint32_t synthetic_sparse;
    font_seq_rc reentrant;
} mock;

static int bound(mock *m, uint32_t ptr, uint32_t n) {
    return ptr <= sizeof m->mem && n <= sizeof m->mem - ptr;
}
static int rd(void *c, uint32_t ptr, uint8_t *out, uint32_t n) {
    mock *m = c;
    if (!bound(m, ptr, n)) return 0;
    for (unsigned i = 0; i < n; ++i) out[i] = m->mem[ptr+i];
    return 1;
}
static int wr(void *c, uint32_t ptr, uint32_t n) { return ptr >= BUF && bound(c, ptr, n); }
static int allow(void *c, uint32_t pc) {
    (void)c;
    return pc == GET || pc == SKIP || pc == REWIND || pc == DROP;
}
static int run(void *c, uint32_t pc, uint32_t r[4]) {
    mock *m = c;
    if (r[0] != INFO) return 0;
    ++m->calls;
    switch (pc) {
    case GET: {
        if (m->fault || r[3] || !wr(c, r[1], r[2])) return 0;
        if (m->malicious) { r[0] = r[2] + 1; return 1; }
        uint32_t n = (uint32_t)sizeof input - m->pos;
        if (n > r[2]) n = r[2];
        if (n > m->max_read) n = m->max_read;
        for (uint32_t i = 0; i < n; ++i) m->mem[r[1]+i] = input[m->pos+i];
        m->pos += n; r[0] = n;
        return 1;
    }
    case SKIP: {
        if (r[3]) return 0;
        uint64_t delta = (uint64_t)r[2] << 32 | r[1];
        m->last_delta = delta;
        uint64_t got = sizeof input - m->pos;
        if (got > delta) got = delta;
        m->pos += (uint32_t)got;
        if (m->synthetic_sparse) got = delta;
        if (m->malicious) got = UINT64_MAX;
        r[0] = (uint32_t)got; r[1] = (uint32_t)(got >> 32);
        return 1;
    }
    case REWIND:
        if (r[1] || r[2] || r[3]) return 0;
        m->pos = 0; return 1;
    case DROP:
        if (r[1] || r[2] || r[3]) return 0;
        ++m->drops;
        m->reentrant = font_seq_release(m->obj);
        return !m->fault;
    default: return 0;
    }
}

static void word(mock *m, uint32_t ptr, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) m->mem[ptr+i] = (uint8_t)(v >> (8u*i));
}
static void table(mock *m) {
    word(m, TABLE, 0); word(m, TABLE+4, GET); word(m, TABLE+8, SKIP);
    word(m, TABLE+12, REWIND); word(m, TABLE+16, DROP);
}

#define CHECK(num, expr) do { if (!(expr)) return num; } while (0)
static uint32_t tests(void) {
    font_seq p = {0}, q = {0}, r = {0};
    mock m = {0};
    m.obj = &p; m.max_read = 32;
    const font_seq_vm vm = {&m, rd, wr, allow, run};
    uint32_t n;
    int64_t skip;
    word(&m, 92, 1);
    CHECK(1, font_seq_open(&p, &vm, INFO, 92) == FSEQ_VERSION);
    CHECK(2, font_seq_open(&p, &vm, INFO, 0x100) == FSEQ_MEMORY);
    CHECK(3, font_seq_open(&p, &vm, INFO, TABLE+1) == FSEQ_ARG);
    CHECK(4, font_seq_open(&p, &vm, INFO, TABLE) == FSEQ_TABLE); /* null read */
    table(&m); word(&m, TABLE+8, 0x1202);
    CHECK(5, font_seq_open(&p, &vm, INFO, TABLE) == FSEQ_TABLE); /* A32 misalignment */
    word(&m, TABLE+8, 0x1501);
    CHECK(6, font_seq_open(&p, &vm, INFO, TABLE) == FSEQ_TABLE); /* unmapped entry */
    word(&m, 92, 0);
    CHECK(7, font_seq_open(&p, &vm, INFO, 92) == FSEQ_MEMORY); /* truncated v0 */
    CHECK(8, m.calls == 0 && m.drops == 0);
    table(&m);
    CHECK(9, font_seq_open(&p, &vm, INFO, TABLE) == FSEQ_OK && p.refs == 1 && !m.calls);
    word(&m, TABLE+4, 0); word(&m, TABLE+16, 0); /* simulated return overwrites stack */
    CHECK(10, font_seq_read(&p, BUF, 3, &n) == FSEQ_OK && n == 3 && m.pos == 3);
    CHECK(11, m.mem[BUF] == input[0] && m.mem[BUF+2] == input[2]);
    m.max_read = 2; m.mem[BUF+2] = 0xba;
    CHECK(12, font_seq_read(&p, BUF, 4, &n) == FSEQ_OK && n == 2 && m.pos == 5);
    CHECK(13, m.mem[BUF] == input[3] && m.mem[BUF+1] == input[4] && m.mem[BUF+2] == 0xba);
    CHECK(14, font_seq_read(&p, BUF, 4, &n) == FSEQ_OK && n == 2 && m.pos == 7);
    CHECK(15, font_seq_read(&p, BUF, 4, &n) == FSEQ_OK && n == 0);
    uint32_t calls = m.calls;
    CHECK(16, font_seq_read(&p, 0, 0, &n) == FSEQ_OK && n == 0 && m.calls == calls);
    CHECK(17, font_seq_read(&p, BUF, 33, &n) == FSEQ_MEMORY && n == 0);
    CHECK(18, font_seq_read(&p, 0xfffffffeu, 3, &n) == FSEQ_MEMORY && m.calls == calls);
    CHECK(19, font_seq_skip(&p, -1, &skip) == FSEQ_ARG && skip == 0 && m.calls == calls);
    CHECK(20, font_seq_rewind(&p) == FSEQ_OK && m.pos == 0);
    CHECK(21, font_seq_skip(&p, 2, &skip) == FSEQ_OK && skip == 2 && m.pos == 2);
    CHECK(22, font_seq_skip(&p, INT64_C(0x312345678), &skip) == FSEQ_OK &&
              m.last_delta == UINT64_C(0x312345678) && skip == 5 && m.pos == 7);
    m.synthetic_sparse = 1;
    CHECK(23, font_seq_skip(&p, INT64_C(0x512345678), &skip) == FSEQ_OK && skip == INT64_C(0x512345678));
    m.malicious = 1;
    CHECK(24, font_seq_skip(&p, 1, &skip) == FSEQ_RESULT && skip == 0);
    CHECK(25, font_seq_read(&p, BUF, 1, &n) == FSEQ_RESULT && n == 0);
    m.malicious = 0; m.fault = 1;
    CHECK(26, font_seq_read(&p, BUF, 1, &n) == FSEQ_CALLBACK && n == 0);
    m.fault = 0;
    CHECK(27, font_seq_rewind(&p) == FSEQ_OK && font_seq_read(&p, BUF, 1, &n) == FSEQ_OK && n == 1 && m.mem[BUF] == input[0]);
    CHECK(28, font_seq_retain(&p) == FSEQ_OK && font_seq_release(&p) == FSEQ_OK && p.refs == 1 && m.drops == 0);
    CHECK(29, font_seq_release(&p) == FSEQ_OK && m.drops == 1 && m.reentrant == FSEQ_STATE);
    CHECK(30, font_seq_release(&p) == FSEQ_STATE && m.drops == 1 && font_seq_retain(&p) == FSEQ_STATE);
    CHECK(31, font_seq_read(&p, BUF, 1, &n) == FSEQ_STATE && font_seq_open(&p, &vm, INFO, TABLE) == FSEQ_STATE);
    table(&m); word(&m, TABLE+8, 0); word(&m, TABLE+12, 0); word(&m, TABLE+16, 0);
    CHECK(32, font_seq_open(&q, &vm, INFO, TABLE) == FSEQ_OK);
    CHECK(33, font_seq_skip(&q, 1, &skip) == FSEQ_UNAVAILABLE && font_seq_rewind(&q) == FSEQ_UNAVAILABLE);
    CHECK(34, font_seq_release(&q) == FSEQ_OK && m.drops == 1);
    table(&m); m.obj = &r; m.fault = 1;
    CHECK(35, font_seq_open(&r, &vm, INFO, TABLE) == FSEQ_OK && font_seq_release(&r) == FSEQ_CALLBACK);
    CHECK(36, font_seq_release(&r) == FSEQ_STATE && m.drops == 2);
    return 0;
}

int main(void) { return (int)tests(); }
