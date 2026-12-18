/* Offline transaction checks. Pass a fresh, nonexistent temporary directory. */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#include "n3ds_vfs.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define host_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
static int host_mkdir(const char *p) { return mkdir(p, 0700); }
#endif

#define WR_CREAT_TRUNC (N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT | N3DS_VFS_O_TRUNC)
#define TEST_CAPACITY 64u
#define TEST_CAPACITY_LARGE 128u
#define MAX_ROOT 512

static n3ds_vfs_t v;
static char g_root[MAX_ROOT];
static int g_checks;
static int g_failed;

static unsigned char g_snap_manifest[N3DS_VFS_MANIFEST_BYTES];
static unsigned char g_snap_blob[N3DS_VFS_MANIFEST_BYTES];
static unsigned char g_read_buf[N3DS_VFS_MANIFEST_BYTES];
static size_t g_snap_manifest_len;
static size_t g_snap_blob_len;

static const char ORIGINAL[] = "ORIGINAL-CONTENT-0123456789ABCDEF";

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { \
        ++g_failed; \
        printf("    check_failed source_line=%d expr=%s\n", __LINE__, #cond); \
    } \
} while (0)

static void sub_path(char out[MAX_ROOT], const char *leaf) {
    snprintf(out, MAX_ROOT, "%s/%s", g_root, leaf);
}

static int host_exists(const char *dir, const char *leaf) {
    char p[MAX_ROOT];
    snprintf(p, sizeof p, "%s/%s", dir, leaf);
    FILE *f = fopen(p, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

static int host_read(const char *path, unsigned char *buf, size_t cap, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap, f);
    int extra = fgetc(f);
    int bad = ferror(f) || extra != EOF;
    if (fclose(f) != 0) bad = 1;
    if (bad) return -1;
    *len = n;
    return 0;
}

/* Snapshot the active slot-0 manifest and one published blob verbatim. */
static int snapshot_gen1(const char *root, uint32_t blob_id) {
    char mp[MAX_ROOT], bp[MAX_ROOT];
    snprintf(mp, sizeof mp, "%s/manifest.0", root);
    snprintf(bp, sizeof bp, "%s/b%08x.dat", root, (unsigned)blob_id);
    if (host_read(mp, g_snap_manifest, sizeof g_snap_manifest, &g_snap_manifest_len) != 0) return 0;
    if (host_read(bp, g_snap_blob, sizeof g_snap_blob, &g_snap_blob_len) != 0) return 0;
    return g_snap_manifest_len == N3DS_VFS_MANIFEST_BYTES && g_snap_blob_len == strlen(ORIGINAL);
}

static int snapshot_matches(const char *root, uint32_t blob_id) {
    char mp[MAX_ROOT], bp[MAX_ROOT];
    size_t mlen = 0, blen = 0;
    snprintf(mp, sizeof mp, "%s/manifest.0", root);
    snprintf(bp, sizeof bp, "%s/b%08x.dat", root, (unsigned)blob_id);
    if (host_read(mp, g_read_buf, sizeof g_read_buf, &mlen) != 0) return 0;
    if (mlen != g_snap_manifest_len || memcmp(g_read_buf, g_snap_manifest, mlen) != 0) return 0;
    if (host_read(bp, g_read_buf, sizeof g_read_buf, &blen) != 0) return 0;
    return blen == g_snap_blob_len && memcmp(g_read_buf, g_snap_blob, blen) == 0;
}

/* Read a whole guest file through a read-only handle and require exact bytes. */
static int guest_file_equals(const char *path, const unsigned char *want, size_t want_len) {
    int fd = -1;
    unsigned char got[256];
    uint32_t n = 0;
    if (want_len > sizeof got) return 0;
    if (n3ds_vfs_open(&v, path, N3DS_VFS_O_RDONLY, &fd) != N3DS_VFS_OK) return 0;
    memset(got, 0, sizeof got);
    int rc = n3ds_vfs_read(&v, fd, got, (uint32_t)sizeof got, &n);
    int crc = n3ds_vfs_close(&v, fd);
    return rc == N3DS_VFS_OK && crc == N3DS_VFS_OK && (size_t)n == want_len && memcmp(got, want, want_len) == 0;
}

static int dir_has_entry(const char *name, uint32_t kind, uint64_t size, uint32_t committed) {
    n3ds_vfs_dirent_t ents[8];
    uint32_t total = 0;
    memset(ents, 0, sizeof ents);
    if (n3ds_vfs_listdir(&v, "", ents, 8, &total) != N3DS_VFS_OK) return 0;
    for (uint32_t i = 0; i < 8; ++i) {
        if (strcmp(ents[i].name, name) == 0)
            return ents[i].kind == kind && ents[i].size == size && ents[i].is_committed == committed;
    }
    return 0;
}

static void fill_pattern(unsigned char *buf, size_t n, unsigned char first) {
    for (size_t i = 0; i < n; ++i) buf[i] = (unsigned char)(first + (i % 26u));
}

/* 1. Required happy path: fresh root, O_CREAT writer, close, commit, reopen. */
static void t01_fresh_create_close_commit_reopen(void) {
    char root[MAX_ROOT];
    sub_path(root, "t01_fresh_create_close_commit_reopen");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.ready == 1 && v.generation == 0 && v.ndirs == 0 && v.nfiles == 0);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
    CHECK(sp.capacity_bytes == cap && sp.used_bytes == 0 && sp.free_bytes == cap && sp.free_mib == 0);

    static const char payload[] = "fresh-root-bytes";
    const uint32_t plen = (uint32_t)strlen(payload);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "temp", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        rc = n3ds_vfs_write(&v, fd, payload, plen, &wrote);
        CHECK(rc == N3DS_VFS_OK && wrote == plen);
        CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
        CHECK(sp.used_bytes == plen && sp.free_bytes == cap - plen);
        rc = n3ds_vfs_close(&v, fd);
        CHECK(rc == N3DS_VFS_OK);
    }
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "temp", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == plen && st.is_dirty == 1 && st.is_committed == 0);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
    CHECK(sp.used_bytes == plen && sp.free_bytes == cap - plen);

    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.nfiles == 1 && v.ndirs == 0);
    printf("  info fresh_commit_generation=%u active_slot=%u\n", (unsigned)v.generation, (unsigned)v.active_slot);
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "temp", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == plen && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(guest_file_equals("temp", (const unsigned char *)payload, plen));
    CHECK(dir_has_entry("temp", N3DS_VFS_KIND_FILE, plen, 1));

    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.recovered_previous == 0);
    CHECK(v.nfiles == 1 && v.ndirs == 0 && v.files[0].dirty == 0 && v.files[0].size == plen);
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "temp", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == plen && st.is_dirty == 0 && st.is_committed == 1);
    int rfd = -1;
    rc = n3ds_vfs_open(&v, "temp", N3DS_VFS_O_RDONLY, &rfd);
    CHECK(rc == N3DS_VFS_OK && rfd >= 0);
    if (rc == N3DS_VFS_OK) {
        char got[32];
        uint32_t n = 0;
        memset(got, 0, sizeof got);
        CHECK(n3ds_vfs_read(&v, rfd, got, (uint32_t)sizeof got, &n) == N3DS_VFS_OK);
        CHECK(n == plen && memcmp(got, payload, plen) == 0);
        uint32_t eof = 99;
        CHECK(n3ds_vfs_read(&v, rfd, got, (uint32_t)sizeof got, &eof) == N3DS_VFS_OK && eof == 0);
        CHECK(n3ds_vfs_close(&v, rfd) == N3DS_VFS_OK);
    }
    CHECK(guest_file_equals("temp", (const unsigned char *)payload, plen));
    CHECK(dir_has_entry("temp", N3DS_VFS_KIND_FILE, plen, 1));
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
    CHECK(sp.used_bytes == plen && sp.free_bytes == cap - plen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 2. F1 fresh root: mkdir must refuse the pending O_CREAT name and the writer
 *    must still commit a single valid file namespace. */
static void t02_pending_name_mkdir_rejected_fresh(void) {
    char root[MAX_ROOT];
    sub_path(root, "t02_pending_name_mkdir_rejected_fresh");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    int fd = -1;
    rc = n3ds_vfs_open(&v, "same", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc != N3DS_VFS_OK) return;
    CHECK(n3ds_vfs_commit(&v) == N3DS_VFS_E_BUSY);
    CHECK(v.ready == 1 && v.generation == 0 && host_exists(root, "manifest.0") == 0);
    rc = n3ds_vfs_mkdir(&v, "same");
    CHECK(rc == N3DS_VFS_E_EXIST);
    CHECK(v.ndirs == 0);
    printf("  info pending_mkdir_rc=%d (expected %d) working_ndirs=%u\n", rc, N3DS_VFS_E_EXIST, (unsigned)v.ndirs);
    CHECK(host_exists(root, "manifest.0") == 0);

    static const char payload[] = "payload";
    const uint32_t plen = (uint32_t)strlen(payload);
    uint32_t wrote = 0;
    rc = n3ds_vfs_write(&v, fd, payload, plen, &wrote);
    CHECK(rc == N3DS_VFS_OK && wrote == plen);
    rc = n3ds_vfs_close(&v, fd);
    CHECK(rc == N3DS_VFS_OK);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "same", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == plen && st.is_dirty == 1 && st.is_committed == 0);
    CHECK(dir_has_entry("same", N3DS_VFS_KIND_FILE, plen, 0));
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK);
    printf("  info fresh_collision_commit_rc=%d post_ready=%u post_generation=%u\n", rc, (unsigned)v.ready, (unsigned)v.generation);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.nfiles == 1 && v.ndirs == 0);
    if (!v.ready) return;
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    printf("  info fresh_collision_reinit_rc=%d (expected %d)\n", rc, N3DS_VFS_OK);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.ready == 1 && v.generation == 1 && v.recovered_previous == 0 && v.nfiles == 1 && v.ndirs == 0);
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "same", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == plen && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(guest_file_equals("same", (const unsigned char *)payload, plen));
    CHECK(dir_has_entry("same", N3DS_VFS_KIND_FILE, plen, 1));
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
    CHECK(sp.used_bytes == plen && sp.free_bytes == cap - plen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 3. F1 existing root: refusal happens before any in-memory/on-disk change;
 *    an explicit later commit publishes only the file and retains old data. */
static void t03_pending_name_mkdir_preserves_committed(void) {
    char root[MAX_ROOT];
    sub_path(root, "t03_pending_name_mkdir_preserves_committed");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY_LARGE;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    CHECK(n3ds_vfs_mkdir(&v, "keep") == N3DS_VFS_OK);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "keep/orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    uint32_t wrote = 0;
    if (rc == N3DS_VFS_OK) {
        rc = n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote);
        CHECK(rc == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1 && v.active_slot == 0);
    if (rc != N3DS_VFS_OK) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(v.ndirs == 1 && v.nfiles == 1 && v.files[0].blob_id == 1u);
    CHECK(snapshot_gen1(root, 1u) == 1);

    rc = n3ds_vfs_open(&v, "new", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc != N3DS_VFS_OK) { n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_matches(root, 1u) == 1);
    rc = n3ds_vfs_mkdir(&v, "new");
    CHECK(rc == N3DS_VFS_E_EXIST);
    printf("  info existing_pending_mkdir_rc=%d (expected %d) working_ndirs=%u gen=%u ready=%u\n",
           rc, N3DS_VFS_E_EXIST, (unsigned)v.ndirs, (unsigned)v.generation, (unsigned)v.ready);
    CHECK(v.ndirs == 1 && v.generation == 1 && v.ready == 1);
    CHECK(host_exists(root, "manifest.1") == 0);
    CHECK(snapshot_matches(root, 1u) == 1);

    static const char replacement[] = "NEW";
    const uint32_t rlen = (uint32_t)strlen(replacement);
    rc = n3ds_vfs_write(&v, fd, replacement, rlen, &wrote);
    CHECK(rc == N3DS_VFS_OK && wrote == rlen);
    rc = n3ds_vfs_close(&v, fd);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(snapshot_matches(root, 1u) == 1);
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 2 && v.active_slot == 1 && v.recovered_previous == 0);
    if (v.ready) CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 2 && v.active_slot == 1 && v.recovered_previous == 0 && v.ndirs == 1 && v.nfiles == 2);
    CHECK(snapshot_matches(root, 1u) == 1);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "keep/orig.bin", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == olen && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(guest_file_equals("keep/orig.bin", (const unsigned char *)ORIGINAL, olen));
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "new", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == rlen && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(guest_file_equals("new", (const unsigned char *)replacement, rlen));
    n3ds_vfs_dirent_t ents[4];
    uint32_t total = 0;
    memset(ents, 0, sizeof ents);
    CHECK(n3ds_vfs_listdir(&v, "", ents, 4, &total) == N3DS_VFS_OK && total == 2);
    CHECK(dir_has_entry("keep", N3DS_VFS_KIND_DIR, 0, 1));
    CHECK(dir_has_entry("new", N3DS_VFS_KIND_FILE, rlen, 1));
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK);
    CHECK(sp.used_bytes == olen + rlen && sp.free_bytes == cap - olen - rlen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 4. F1 guard lifetime: aborting the pending writer releases the reserved name. */
static void t04_reservation_released_on_abort(void) {
    char root[MAX_ROOT];
    sub_path(root, "t04_reservation_released_on_abort");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    int fd = -1;
    rc = n3ds_vfs_open(&v, "slot", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        rc = n3ds_vfs_write(&v, fd, "discard", 7, &wrote);
        CHECK(rc == N3DS_VFS_OK && wrote == 7);
        rc = n3ds_vfs_mkdir(&v, "slot");
        CHECK(rc == N3DS_VFS_E_EXIST);
        CHECK(v.ndirs == 0);
        CHECK(n3ds_vfs_abort(&v) == N3DS_VFS_OK);
    }
    CHECK(v.ready == 1 && v.generation == 0 && v.nfiles == 0 && v.ndirs == 0);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "slot", &st) == N3DS_VFS_E_NOENT);
    CHECK(host_exists(root, "manifest.0") == 0 && host_exists(root, "manifest.1") == 0);
    rc = n3ds_vfs_mkdir(&v, "slot");
    CHECK(rc == N3DS_VFS_OK && v.ndirs == 1);
    int badfd = -1;
    CHECK(n3ds_vfs_open(&v, "slot", N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT, &badfd) == N3DS_VFS_E_ISDIR);
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1 && v.active_slot == 0);
    if (v.ready) CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "slot", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_DIR && st.is_committed == 1 && st.is_dirty == 0);
    CHECK(v.nfiles == 0 && v.ndirs == 1);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 5. Injected short write poisons the handle; failed close does not publish. */
static void t05_failed_existing_write_preserves_original(void) {
    char root[MAX_ROOT];
    sub_path(root, "t05_failed_existing_write_preserves_original");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY_LARGE;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote) == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1 && v.files[0].blob_id == 1u);
    if (rc != N3DS_VFS_OK) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_gen1(root, 1u) == 1);

    n3ds_vfs_set_fault(&v, N3DS_VFS_FAULT_WRITE_SHORT, 5);
    int wfd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT, &wfd);
    CHECK(rc == N3DS_VFS_OK && wfd >= 0);
    if (rc != N3DS_VFS_OK) { n3ds_vfs_detach(&v); return; }
    uint32_t wrote = 99, wrote2 = 99;
    rc = n3ds_vfs_write(&v, wfd, "XXXXXXXX", 8, &wrote);
    CHECK(rc == N3DS_VFS_E_SHORT && wrote == 5);
    int rc2 = n3ds_vfs_write(&v, wfd, "YYYY", 4, &wrote2);
    CHECK(rc2 == N3DS_VFS_E_IO && wrote2 == 0);
    printf("  info injected_write_rc=%d written=%u failed_retry_rc=%d close_rc=", rc, (unsigned)wrote, rc2);
    rc = n3ds_vfs_close(&v, wfd);
    printf("%d\n", rc);
    CHECK(rc == N3DS_VFS_E_IO);
    CHECK(v.write_handle == -1 && v.ready == 1 && v.generation == 1 && v.nfiles == 1);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "orig.bin", &st) == N3DS_VFS_OK);
    CHECK(st.kind == N3DS_VFS_KIND_FILE && st.size == olen && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1 && v.nfiles == 1);
    CHECK(snapshot_matches(root, 1u) == 1);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 1 && v.nfiles == 1 && v.files[0].blob_id == 1u && v.files[0].size == olen);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 6. A poisoned new O_CREAT writer never enters the namespace or a manifest. */
static void t06_failed_new_write_not_published(void) {
    char root[MAX_ROOT];
    sub_path(root, "t06_failed_new_write_not_published");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    n3ds_vfs_set_fault(&v, N3DS_VFS_FAULT_WRITE_SHORT, 2);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "ghost", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 99, wrote2 = 99;
        rc = n3ds_vfs_write(&v, fd, "abcdef", 6, &wrote);
        CHECK(rc == N3DS_VFS_E_SHORT && wrote == 2);
        CHECK(n3ds_vfs_write(&v, fd, "zz", 2, &wrote2) == N3DS_VFS_E_IO && wrote2 == 0);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_E_IO);
    }
    CHECK(v.ready == 1 && v.generation == 0 && v.nfiles == 0 && v.ndirs == 0 && v.write_handle == -1);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "ghost", &st) == N3DS_VFS_E_NOENT);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 0 && sp.free_bytes == cap);
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 0);
    CHECK(host_exists(root, "manifest.0") == 0 && host_exists(root, "manifest.1") == 0);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 0 && v.nfiles == 0 && v.ndirs == 0);
    CHECK(n3ds_vfs_stat(&v, "ghost", &st) == N3DS_VFS_E_NOENT);
    uint32_t total = 99;
    n3ds_vfs_dirent_t ents[4];
    CHECK(n3ds_vfs_listdir(&v, "", ents, 4, &total) == N3DS_VFS_OK && total == 0);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 0 && sp.free_bytes == cap);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 7. Aborting a staged overwrite (writer still open, or closed dirty) leaves
 *    bytes, manifest, CRC/size metadata and quota at the committed state. */
static void t07_abort_overwrite_preserves_original(void) {
    char root[MAX_ROOT];
    sub_path(root, "t07_abort_overwrite_preserves_original");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY_LARGE;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote) == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1 && v.files[0].blob_id == 1u);
    if (rc != N3DS_VFS_OK) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_gen1(root, 1u) == 1);

    /* Phase A: abort with a writable handle still open. */
    int wfd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &wfd);
    CHECK(rc == N3DS_VFS_OK && wfd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        rc = n3ds_vfs_write(&v, wfd, "REPLACED", 8, &wrote);
        CHECK(rc == N3DS_VFS_OK && wrote == 8);
        CHECK(v.handles[wfd].used == 1 && v.handles[wfd].writable == 1 && v.handles[wfd].is_new == 0);
    }
    rc = n3ds_vfs_abort(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.write_handle == -1);
    CHECK(v.nfiles == 1 && v.files[0].blob_id == 1u && v.files[0].size == olen && v.files[0].dirty == 0);
    CHECK(snapshot_matches(root, 1u) == 1);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));

    /* Phase B: close publishes the working copy as dirty, then abort discards it. */
    wfd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &wfd);
    CHECK(rc == N3DS_VFS_OK && wfd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        rc = n3ds_vfs_write(&v, wfd, "REPLACED", 8, &wrote);
        CHECK(rc == N3DS_VFS_OK && wrote == 8);
        CHECK(n3ds_vfs_close(&v, wfd) == N3DS_VFS_OK);
        n3ds_vfs_stat_t dirty;
        memset(&dirty, 0, sizeof dirty);
        CHECK(n3ds_vfs_stat(&v, "orig.bin", &dirty) == N3DS_VFS_OK && dirty.size == 8 && dirty.is_dirty == 1 && dirty.is_committed == 0);
        CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 8 && sp.free_bytes == cap - 8);
    }
    rc = n3ds_vfs_abort(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.write_handle == -1);
    CHECK(v.nfiles == 1 && v.files[0].blob_id == 1u && v.files[0].size == olen && v.files[0].dirty == 0);
    CHECK(snapshot_matches(root, 1u) == 1);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));

    /* The rolled-back store is still usable for a real later commit. */
    wfd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &wfd);
    CHECK(rc == N3DS_VFS_OK && wfd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, wfd, "NEXT", 4, &wrote) == N3DS_VFS_OK && wrote == 4);
        CHECK(n3ds_vfs_close(&v, wfd) == N3DS_VFS_OK);
        rc = n3ds_vfs_commit(&v);
        CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 2 && v.active_slot == 1);
    }
    if (v.ready) CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 2 && v.recovered_previous == 0 && v.files[0].size == 4);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)"NEXT", 4));
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 8. Aborting a closed-but-dirty new file on a fresh root publishes nothing. */
static void t08_abort_fresh_dirty_new_discarded(void) {
    char root[MAX_ROOT];
    sub_path(root, "t08_abort_fresh_dirty_new_discarded");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t dlen = (uint32_t)strlen("not-published");
    int fd = -1;
    rc = n3ds_vfs_open(&v, "never", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, "not-published", dlen, &wrote) == N3DS_VFS_OK && wrote == dlen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "never", &st) == N3DS_VFS_OK && st.size == dlen && st.is_dirty == 1 && st.is_committed == 0);
    CHECK(v.generation == 0 && v.nfiles == 1);
    CHECK(n3ds_vfs_abort(&v) == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 0 && v.nfiles == 0 && v.ndirs == 0);
    CHECK(n3ds_vfs_stat(&v, "never", &st) == N3DS_VFS_E_NOENT);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 0 && sp.free_bytes == cap);
    CHECK(host_exists(root, "manifest.0") == 0 && host_exists(root, "manifest.1") == 0);

    fd = -1;
    rc = n3ds_vfs_open(&v, "kept", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, "ok", 2, &wrote) == N3DS_VFS_OK && wrote == 2);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1);
    if (v.ready) CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 1 && v.nfiles == 1);
    CHECK(n3ds_vfs_stat(&v, "never", &st) == N3DS_VFS_E_NOENT);
    CHECK(guest_file_equals("kept", (const unsigned char *)"ok", 2));
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 2 && sp.free_bytes == cap - 2);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 9. Required capacity path: ENOSPC on a new file changes no committed bytes,
 *    consuming no quota; abort restores the full free quota and original. */
static void t09_capacity_enospc_new_abort_cleanup(void) {
    char root[MAX_ROOT];
    sub_path(root, "t09_capacity_enospc_new_abort_cleanup");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY_LARGE;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote) == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
        rc = n3ds_vfs_commit(&v);
        CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1);
    }
    if (v.ready != 1 || v.generation != 1) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_gen1(root, 1u) == 1);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);

    fd = -1;
    rc = n3ds_vfs_open(&v, "extra.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc != N3DS_VFS_OK) { n3ds_vfs_detach(&v); return; }
    unsigned char big[128];
    fill_pattern(big, sizeof big, (unsigned char)'A');
    uint32_t wrote = 99;
    rc = n3ds_vfs_write(&v, fd, big, 96, &wrote);
    printf("  info capacity_new_overfree_write_rc=%d requested=96 wrote=%u free=%llu\n", rc, (unsigned)wrote, (unsigned long long)(cap - olen));
    CHECK(rc == N3DS_VFS_E_NOSPC && wrote == 0);
    CHECK(v.handles[fd].used == 1 && v.handles[fd].writable == 1 && v.handles[fd].poisoned == 0);
    CHECK(v.handles[fd].size == 0 && v.handles[fd].pos == 0);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "extra.bin", &st) == N3DS_VFS_E_NOENT);
    CHECK(snapshot_matches(root, 1u) == 1);

    rc = n3ds_vfs_abort(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.nfiles == 1 && v.ndirs == 0 && v.write_handle == -1);
    CHECK(v.files[0].blob_id == 1u && v.files[0].size == olen && v.files[0].dirty == 0);
    CHECK(snapshot_matches(root, 1u) == 1);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(n3ds_vfs_stat(&v, "extra.bin", &st) == N3DS_VFS_E_NOENT);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    n3ds_vfs_dirent_t ents[4];
    uint32_t total = 99;
    CHECK(n3ds_vfs_listdir(&v, "", ents, 4, &total) == N3DS_VFS_OK && total == 1);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 1 && v.recovered_previous == 0 && v.nfiles == 1 && v.ndirs == 0);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    CHECK(n3ds_vfs_stat(&v, "extra.bin", &st) == N3DS_VFS_E_NOENT);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 10. Capacity failure while replacing an existing committed file: ENOSPC is
 *     atomic, abort preserves original bytes/metadata and returns its quota. */
static void t10_capacity_enospc_overwrite_preserves_original(void) {
    char root[MAX_ROOT];
    sub_path(root, "t10_capacity_enospc_overwrite_preserves_original");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote) == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
        rc = n3ds_vfs_commit(&v);
        CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1);
    }
    if (v.ready != 1 || v.generation != 1) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_gen1(root, 1u) == 1);

    int wfd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &wfd);
    CHECK(rc == N3DS_VFS_OK && wfd >= 0);
    if (rc != N3DS_VFS_OK) { n3ds_vfs_detach(&v); return; }
    unsigned char big[65];
    fill_pattern(big, sizeof big, (unsigned char)'a');
    uint32_t wrote = 99;
    rc = n3ds_vfs_write(&v, wfd, big, 65, &wrote);
    printf("  info capacity_overwrite_write_rc=%d requested=65 wrote=%u capacity=%llu\n", rc, (unsigned)wrote, (unsigned long long)cap);
    CHECK(rc == N3DS_VFS_E_NOSPC && wrote == 0);
    CHECK(v.handles[wfd].used == 1 && v.handles[wfd].poisoned == 0);
    CHECK(v.handles[wfd].size == 0 && v.handles[wfd].pos == 0);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(snapshot_matches(root, 1u) == 1);

    rc = n3ds_vfs_abort(&v);
    CHECK(rc == N3DS_VFS_OK);
    CHECK(v.ready == 1 && v.generation == 1 && v.active_slot == 0 && v.write_handle == -1);
    CHECK(v.nfiles == 1 && v.files[0].blob_id == 1u && v.files[0].size == olen && v.files[0].dirty == 0);
    CHECK(snapshot_matches(root, 1u) == 1);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 1 && v.recovered_previous == 0 && v.nfiles == 1 && v.files[0].blob_id == 1u && v.files[0].size == olen);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == cap - olen);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 11. After ENOSPC the same unpoisoned handle can retry with exactly the
 *     remaining quota; only the successful bytes are committed, old data stays. */
static void t11_capacity_retry_exact_free_and_commit(void) {
    char root[MAX_ROOT];
    sub_path(root, "t11_capacity_retry_exact_free_and_commit");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    const uint32_t olen = (uint32_t)strlen(ORIGINAL);
    int fd = -1;
    rc = n3ds_vfs_open(&v, "orig.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        uint32_t wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, ORIGINAL, olen, &wrote) == N3DS_VFS_OK && wrote == olen);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
        rc = n3ds_vfs_commit(&v);
        CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1);
    }
    if (v.ready != 1 || v.generation != 1) { if (v.ready) n3ds_vfs_detach(&v); return; }
    CHECK(snapshot_gen1(root, 1u) == 1);
    const uint32_t free_bytes = (uint32_t)(cap - olen);
    CHECK(free_bytes == 31u);

    fd = -1;
    rc = n3ds_vfs_open(&v, "fit.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc != N3DS_VFS_OK) { n3ds_vfs_detach(&v); return; }
    unsigned char buf[64];
    uint32_t wrote = 99;
    memset(buf, 'B', sizeof buf);
    rc = n3ds_vfs_write(&v, fd, buf, 32, &wrote);
    CHECK(rc == N3DS_VFS_E_NOSPC && wrote == 0);
    CHECK(v.handles[fd].used == 1 && v.handles[fd].poisoned == 0 && v.handles[fd].size == 0 && v.handles[fd].pos == 0);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == olen && sp.free_bytes == free_bytes);
    CHECK(snapshot_matches(root, 1u) == 1);

    memset(buf, 'C', sizeof buf);
    wrote = 0;
    rc = n3ds_vfs_write(&v, fd, buf, free_bytes, &wrote);
    CHECK(rc == N3DS_VFS_OK && wrote == free_bytes);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == cap && sp.free_bytes == 0);
    CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 2 && v.active_slot == 1 && v.nfiles == 2);
    if (!v.ready) return;
    CHECK(snapshot_matches(root, 1u) == 1);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == cap && sp.free_bytes == 0 && sp.free_mib == 0);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 2 && v.recovered_previous == 0 && v.active_slot == 1 && v.nfiles == 2);
    CHECK(guest_file_equals("orig.bin", (const unsigned char *)ORIGINAL, olen));
    CHECK(guest_file_equals("fit.bin", buf, free_bytes));
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "fit.bin", &st) == N3DS_VFS_OK && st.size == free_bytes && st.is_dirty == 0 && st.is_committed == 1);
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == cap && sp.free_bytes == 0);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

/* 12. Extra F1 coverage: regular kind checks plus reservation for a nested
 *     pending O_CREAT name under an existing directory. */
static void t12_namespace_kind_guards_and_nested_pending(void) {
    char root[MAX_ROOT];
    sub_path(root, "t12_namespace_kind_guards_and_nested_pending");
    CHECK(host_mkdir(root) == 0);
    const uint64_t cap = TEST_CAPACITY;
    int rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    int fd = -1;
    CHECK(n3ds_vfs_mkdir(&v, "dir") == N3DS_VFS_OK);
    CHECK(n3ds_vfs_open(&v, "dir", WR_CREAT_TRUNC, &fd) == N3DS_VFS_E_ISDIR);
    rc = n3ds_vfs_open(&v, "file.bin", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    uint32_t wrote = 0;
    if (rc == N3DS_VFS_OK) {
        CHECK(n3ds_vfs_write(&v, fd, "x", 1, &wrote) == N3DS_VFS_OK && wrote == 1);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    CHECK(n3ds_vfs_mkdir(&v, "file.bin") == N3DS_VFS_E_EXIST);
    CHECK(n3ds_vfs_mkdir(&v, "file.bin/child") == N3DS_VFS_E_NOENT);
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 1);
    if (!v.ready) return;
    CHECK(n3ds_vfs_mkdir(&v, "dir") == N3DS_VFS_E_EXIST);
    CHECK(n3ds_vfs_open(&v, "dir", N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT, &fd) == N3DS_VFS_E_ISDIR);
    CHECK(n3ds_vfs_mkdir(&v, "file.bin") == N3DS_VFS_E_EXIST);
    CHECK(guest_file_equals("file.bin", (const unsigned char *)"x", 1));

    rc = n3ds_vfs_open(&v, "dir/pending", WR_CREAT_TRUNC, &fd);
    CHECK(rc == N3DS_VFS_OK && fd >= 0);
    if (rc == N3DS_VFS_OK) {
        rc = n3ds_vfs_mkdir(&v, "dir/pending");
        CHECK(rc == N3DS_VFS_E_EXIST);
        printf("  info nested_pending_mkdir_rc=%d (expected %d) working_ndirs=%u\n", rc, N3DS_VFS_E_EXIST, (unsigned)v.ndirs);
        CHECK(v.ndirs == 1);
        CHECK(n3ds_vfs_mkdir(&v, "dir/pending/child") == N3DS_VFS_E_NOENT);
        wrote = 0;
        CHECK(n3ds_vfs_write(&v, fd, "z", 1, &wrote) == N3DS_VFS_OK && wrote == 1);
        CHECK(n3ds_vfs_close(&v, fd) == N3DS_VFS_OK);
    }
    rc = n3ds_vfs_commit(&v);
    CHECK(rc == N3DS_VFS_OK && v.ready == 1 && v.generation == 2 && v.active_slot == 1 && v.ndirs == 1 && v.nfiles == 2);
    if (v.ready) CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
    rc = n3ds_vfs_init(&v, root, cap);
    CHECK(rc == N3DS_VFS_OK);
    if (rc != N3DS_VFS_OK) return;
    CHECK(v.generation == 2 && v.recovered_previous == 0 && v.ndirs == 1 && v.nfiles == 2);
    CHECK(guest_file_equals("file.bin", (const unsigned char *)"x", 1));
    CHECK(guest_file_equals("dir/pending", (const unsigned char *)"z", 1));
    n3ds_vfs_stat_t st;
    memset(&st, 0, sizeof st);
    CHECK(n3ds_vfs_stat(&v, "dir", &st) == N3DS_VFS_OK && st.kind == N3DS_VFS_KIND_DIR && st.is_committed == 1);
    n3ds_vfs_space_info_t sp;
    CHECK(n3ds_vfs_space_query(&v, &sp) == N3DS_VFS_OK && sp.used_bytes == 2 && sp.free_bytes == cap - 2);
    CHECK(n3ds_vfs_detach(&v) == N3DS_VFS_OK);
}

typedef struct test_case {
    const char *id;
    void (*run)(void);
} test_case_t;

static const test_case_t CASES[] = {
    {"fresh_create_close_commit_reopen", t01_fresh_create_close_commit_reopen},
    {"pending_name_mkdir_rejected_fresh", t02_pending_name_mkdir_rejected_fresh},
    {"pending_name_mkdir_preserves_committed", t03_pending_name_mkdir_preserves_committed},
    {"reservation_released_on_abort", t04_reservation_released_on_abort},
    {"failed_existing_write_preserves_original", t05_failed_existing_write_preserves_original},
    {"failed_new_write_not_published", t06_failed_new_write_not_published},
    {"abort_overwrite_preserves_original", t07_abort_overwrite_preserves_original},
    {"abort_fresh_dirty_new_discarded", t08_abort_fresh_dirty_new_discarded},
    {"capacity_enospc_new_abort_cleanup", t09_capacity_enospc_new_abort_cleanup},
    {"capacity_enospc_overwrite_preserves_original", t10_capacity_enospc_overwrite_preserves_original},
    {"capacity_retry_exact_free_and_commit", t11_capacity_retry_exact_free_and_commit},
    {"namespace_kind_guards_and_nested_pending", t12_namespace_kind_guards_and_nested_pending},
};

int main(int argc, char **argv) {
    if (argc != 2 || !argv[1] || !argv[1][0]) {
        fprintf(stderr, "usage: vfs_f1_tests.exe <fresh-run-root>\n");
        return 2;
    }
    snprintf(g_root, sizeof g_root, "%s", argv[1]);
    if (host_mkdir(g_root) != 0) {
        fprintf(stderr, "run root must not already exist; pass a new directory inside your temporary directory\n");
        return 2;
    }
    printf("VFS_F1_TESTS sizeof_n3ds_vfs_t=%zu manifest_bytes=%u cases=%u\n",
           sizeof(n3ds_vfs_t), (unsigned)N3DS_VFS_MANIFEST_BYTES, (unsigned)(sizeof CASES / sizeof CASES[0]));
    unsigned passed = 0, failed = 0;
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; ++i) {
        int before = g_checks, before_fail = g_failed;
        CASES[i].run();
        int checks = g_checks - before;
        int bad = g_failed - before_fail;
        if (bad == 0) { ++passed; printf("RESULT %s PASS checks=%d\n", CASES[i].id, checks); }
        else { ++failed; printf("RESULT %s FAIL checks=%d failed=%d\n", CASES[i].id, checks, bad); }
        fflush(stdout);
    }
    printf("SUMMARY total=%u passed=%u failed=%u checks=%d check_failures=%d\n",
           passed + failed, passed, failed, g_checks, g_failed);
    return failed == 0 ? 0 : 1;
}
