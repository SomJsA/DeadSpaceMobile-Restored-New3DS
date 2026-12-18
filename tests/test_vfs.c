/* Offline x86_64 tests for the portable C VFS. Synthetic bytes only. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#define TEST_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define TEST_MKDIR(p) mkdir((p), 0700)
#endif
#include "n3ds_vfs.h"

static unsigned checks, failures;
#define CHECK(cond, tag) do { ++checks; if (!(cond)) { ++failures; printf("FAIL %s line %d\n", (tag), __LINE__); } } while (0)
static n3ds_vfs_t va, vb, vc;
static unsigned char buf[8192], oldbuf[8192], newbuf[8192], expect[8192];
static const uint64_t M = 1024ull * 1024ull;

static void path_in(char out[N3DS_VFS_HOST_PATH_MAX], const char *base, const char *name) {
    snprintf(out, N3DS_VFS_HOST_PATH_MAX, "%s/%s", base, name);
}
static void pattern(unsigned char *p, uint32_t n, unsigned seed) {
    for (uint32_t i = 0; i < n; ++i) p[i] = (unsigned char)(((i * 37u + seed) ^ 0xA5u) & 0xffu);
}
static int read_all(n3ds_vfs_t *v, const char *path, unsigned char *out, uint32_t cap, uint32_t *size) {
    int fd = -1; uint32_t got = 0, total = 0;
    int rc = n3ds_vfs_open(v, path, N3DS_VFS_O_RDONLY, &fd);
    if (rc != N3DS_VFS_OK) return rc;
    for (;;) {
        rc = n3ds_vfs_read(v, fd, out + total, cap - total, &got);
        if (rc != N3DS_VFS_OK) break;
        if (got == 0) break;
        total += got;
        if (total == cap) break;
    }
    int cr = n3ds_vfs_close(v, fd);
    if (rc == N3DS_VFS_OK) rc = cr;
    *size = total; return rc;
}
static int make_file(n3ds_vfs_t *v, const char *path, const unsigned char *data, uint32_t len, uint32_t flags) {
    int fd = -1; uint32_t wrote = 0;
    int rc = n3ds_vfs_open(v, path, flags | N3DS_VFS_O_RDWR, &fd);
    if (rc != N3DS_VFS_OK) return rc;
    rc = n3ds_vfs_write(v, fd, data, len, &wrote);
    if (rc == N3DS_VFS_OK && wrote != len) rc = N3DS_VFS_E_SHORT;
    int cr = n3ds_vfs_close(v, fd);
    return rc == N3DS_VFS_OK ? cr : rc;
}

static void test_basic(const char *root) {
    char d[N3DS_VFS_HOST_PATH_MAX]; path_in(d, root, "basic"); CHECK(TEST_MKDIR(d) == 0 || errno == EEXIST, "basic mkdir");
    CHECK(n3ds_vfs_init(&va, d, 8 * M) == N3DS_VFS_OK, "basic init fresh");
    CHECK(va.generation == 0 && va.active_slot == 0xffffffffu && va.ready == 1 && va.write_handle == -1, "fresh state");
    n3ds_vfs_space_info_t s; n3ds_vfs_attributes_t at;
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.capacity_bytes == 8 * M && s.used_bytes == 0 && s.free_bytes == 8 * M && s.free_mib == 8, "fresh space");
    CHECK(n3ds_vfs_documents_attributes(&va, &at) == N3DS_VFS_OK && strcmp(at.virtual_path, "vsd:/Documents") == 0, "documents virtual path");
    CHECK(at.exists && at.is_directory && at.total_bytes == 8 * M && at.used_bytes == 0 && at.free_bytes == 8 * M, "documents raw attrs");
    CHECK(strstr(at.virtual_path, d) == NULL && strstr(at.virtual_path, "C:/") == NULL && strstr(at.virtual_path, "C:\\") == NULL, "no host path leak");
    uint32_t regs[16], copy[16]; for (unsigned i = 0; i < 16; ++i) regs[i] = 0x11110000u + i * 0x101u; regs[14] = 0x005ea448u; memcpy(copy, regs, sizeof regs);
    CHECK(n3ds_vfs_try_device_free_space(&va, 0x003ba6fcu, 0x10u, regs) == N3DS_VFS_HANDLED && regs[0] == 8 && regs[1] == 0 && regs[15] == regs[14] && regs[2] == copy[2], "space hook ARM");
    memcpy(regs, copy, sizeof regs);
    CHECK(n3ds_vfs_try_device_free_space(&va, 0x003ba8f4u, 0x10u, regs) == N3DS_VFS_NOT_HANDLED && memcmp(regs, copy, sizeof regs) == 0, "hook wrong PC untouched");
    CHECK(n3ds_vfs_try_device_free_space(&va, 0x003ba6fcu, 0x30u, regs) == N3DS_VFS_NOT_HANDLED && memcmp(regs, copy, sizeof regs) == 0, "hook thumb untouched");

    CHECK(n3ds_vfs_mkdir(&va, "Saves") == N3DS_VFS_OK, "mkdir Saves");
    CHECK(n3ds_vfs_mkdir(&va, "Saves/slot1") == N3DS_VFS_OK, "mkdir nested");
    CHECK(n3ds_vfs_mkdir(&va, "Saves") == N3DS_VFS_E_EXIST && n3ds_vfs_mkdir(&va, "Saves/slot1") == N3DS_VFS_E_EXIST, "mkdir existing");
    CHECK(n3ds_vfs_mkdir(&va, "Missing/Child") == N3DS_VFS_E_NOENT, "mkdir absent parent");
    n3ds_vfs_stat_t st;
    CHECK(n3ds_vfs_stat(&va, "Saves/slot1", &st) == N3DS_VFS_OK && st.kind == N3DS_VFS_KIND_DIR && !st.is_committed && st.is_dirty, "pending dir stat");
    CHECK(n3ds_vfs_open(&va, "Saves/slot1", N3DS_VFS_O_RDONLY, (int *)regs) == N3DS_VFS_E_ISDIR, "open dir fails");
    int fd = -1; uint32_t n = 0; uint64_t pos = 0;
    CHECK(n3ds_vfs_open(&va, "Saves/slot1/alpha.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT, &fd) == N3DS_VFS_OK && fd >= 0, "open create");
    CHECK(n3ds_vfs_write(&va, fd, "ABCDEFGHIJ", 10, &n) == N3DS_VFS_OK && n == 10, "write10");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 10 && s.free_bytes == 8 * M - 10, "active writer accounted");
    CHECK(n3ds_vfs_seek(&va, fd, 3, N3DS_VFS_SEEK_SET, &pos) == N3DS_VFS_OK && pos == 3, "seek set3");
    CHECK(n3ds_vfs_read(&va, fd, buf, 4, &n) == N3DS_VFS_OK && n == 4 && memcmp(buf, "DEFG", 4) == 0, "read after seek");
    CHECK(n3ds_vfs_seek(&va, fd, -6, N3DS_VFS_SEEK_CUR, &pos) == N3DS_VFS_OK && pos == 1, "seek cur -6");
    CHECK(n3ds_vfs_read(&va, fd, buf, 3, &n) == N3DS_VFS_OK && n == 3 && memcmp(buf, "BCD", 3) == 0, "read cur");
    CHECK(n3ds_vfs_seek(&va, fd, -3, N3DS_VFS_SEEK_END, &pos) == N3DS_VFS_OK && pos == 7, "seek end -3");
    CHECK(n3ds_vfs_read(&va, fd, buf, 9, &n) == N3DS_VFS_OK && n == 3 && memcmp(buf, "HIJ", 3) == 0, "read end bounded");
    CHECK(n3ds_vfs_read(&va, fd, buf, 1, &n) == N3DS_VFS_OK && n == 0, "read EOF");
    CHECK(n3ds_vfs_seek(&va, fd, -1, N3DS_VFS_SEEK_SET, &pos) == N3DS_VFS_E_RANGE, "seek negative range");
    CHECK(n3ds_vfs_seek(&va, fd, 0, N3DS_VFS_SEEK_SET, &pos) == N3DS_VFS_OK && n3ds_vfs_write(&va, fd, "abc", 3, &n) == N3DS_VFS_OK && n == 3, "overwrite prefix");
    CHECK(n3ds_vfs_close(&va, fd) == N3DS_VFS_OK && va.write_handle == -1, "close staged");
    CHECK(va.next_blob == 2, "next blob allocated once");
    CHECK(n3ds_vfs_stat(&va, "Saves/slot1/alpha.bin", &st) == N3DS_VFS_OK && st.kind == N3DS_VFS_KIND_FILE && st.size == 10 && st.is_dirty && !st.is_committed, "dirty stat before commit");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 10, "used before commit");
    CHECK(n3ds_vfs_documents_attributes(&va, &at) == N3DS_VFS_OK && at.free_bytes == 8 * M - 10 && at.used_bytes == 10, "attrs maintain raw bytes");
    CHECK(read_all(&va, "Saves/slot1/alpha.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 10 && memcmp(buf, "abcDEFGHIJ", 10) == 0, "read pending working file");
    n3ds_vfs_dirent_t ents[4];
    CHECK(n3ds_vfs_listdir(&va, "", ents, 4, &n) == N3DS_VFS_OK && n == 1 && ents[0].kind == N3DS_VFS_KIND_DIR && strcmp(ents[0].name, "Saves") == 0, "list root");
    CHECK(n3ds_vfs_listdir(&va, "Saves", ents, 1, &n) == N3DS_VFS_OK && n == 1 && strcmp(ents[0].name, "slot1") == 0 && ents[0].kind == N3DS_VFS_KIND_DIR, "list Saves");
    CHECK(n3ds_vfs_listdir(&va, "Saves/SLOT1", ents, 1, &n) == N3DS_VFS_E_NOENT, "listing is case-sensitive");
    CHECK(va.ndirs == 2, "only two dirs created");
    CHECK(n3ds_vfs_listdir(&va, "Saves/slot1", ents, 4, &n) == N3DS_VFS_OK && n == 1 && strcmp(ents[0].name, "alpha.bin") == 0 && ents[0].kind == N3DS_VFS_KIND_FILE && ents[0].size == 10 && !ents[0].is_committed, "list file working");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1 && va.active_slot == 0, "commit gen1");
    CHECK(n3ds_vfs_stat(&va, "Saves/slot1/alpha.bin", &st) == N3DS_VFS_OK && st.is_committed && !st.is_dirty && st.size == 10, "committed stat");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1, "empty commit no-op");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK && va.ready == 0, "detach gen1");
    CHECK(n3ds_vfs_init(&vb, d, 8 * M) == N3DS_VFS_OK && vb.generation == 1 && vb.active_slot == 0 && vb.recovered_previous == 0, "cold reopen gen1");
    CHECK(read_all(&vb, "Saves/slot1/alpha.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 10 && memcmp(buf, "abcDEFGHIJ", 10) == 0, "cold bytes gen1");
    CHECK(n3ds_vfs_stat(&vb, "Saves/slot1", &st) == N3DS_VFS_OK && st.is_committed && st.kind == N3DS_VFS_KIND_DIR, "cold dirs");
    int fd2 = 0;
    CHECK(n3ds_vfs_open(&vb, "Saves/slot1/alpha.bin", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_OK, "open existing update");
    CHECK(n3ds_vfs_write(&vb, fd, "XYZ", 3, &n) == N3DS_VFS_OK && n == 3, "overwrite existing");
    CHECK(n3ds_vfs_open(&vb, "Saves/slot1/second.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_CREAT, &fd2) == N3DS_VFS_E_BUSY && fd2 == -1, "second writer rejected");
    CHECK(n3ds_vfs_close(&vb, fd) == N3DS_VFS_OK, "close writer update");
    CHECK(n3ds_vfs_commit(&vb) == N3DS_VFS_OK && vb.generation == 2 && vb.active_slot == 1, "commit gen2");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "detach gen2");
    CHECK(n3ds_vfs_init(&vc, d, 8 * M) == N3DS_VFS_OK && vc.generation == 2 && vc.active_slot == 1 && vc.recovered_previous == 0, "cold reopen gen2");
    CHECK(read_all(&vc, "Saves/slot1/alpha.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 10 && memcmp(buf, "XYZDEFGHIJ", 10) == 0, "cold bytes gen2");
    CHECK(n3ds_vfs_open(&vc, "Saves/slot1/alpha.bin", N3DS_VFS_O_RDONLY, &fd) == N3DS_VFS_OK && fd >= 0, "readonly open");
    uint32_t wrote = 7;
    CHECK(n3ds_vfs_write(&vc, fd, "x", 1, &wrote) == N3DS_VFS_E_BADF && wrote == 0, "write on readonly rejected");
    CHECK(n3ds_vfs_read(&vc, fd, buf, 5, &n) == N3DS_VFS_OK && n == 5 && memcmp(buf, "XYZDE", 5) == 0, "readonly read prefix");
    CHECK(n3ds_vfs_seek(&vc, fd, 0, N3DS_VFS_SEEK_END, &pos) == N3DS_VFS_OK && pos == 10, "readonly seek end");
    CHECK(n3ds_vfs_close(&vc, fd) == N3DS_VFS_OK, "readonly close");
    CHECK(n3ds_vfs_open(&vc, "absent.bin", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_NOENT && fd == -1, "open missing no create");
    CHECK(n3ds_vfs_open(&vc, "Saves", N3DS_VFS_O_RDONLY, &fd) == N3DS_VFS_E_ISDIR, "open directory rejected");
    CHECK(n3ds_vfs_close(&vc, 31) == N3DS_VFS_E_BADF && n3ds_vfs_read(&vc, 5, buf, 1, &n) == N3DS_VFS_E_BADF, "invalid fd");
    CHECK(n3ds_vfs_detach(&vc) == N3DS_VFS_OK, "detach gen2 end");
}

static void test_quota(const char *root) {
    char d[N3DS_VFS_HOST_PATH_MAX]; path_in(d, root, "quota"); CHECK(TEST_MKDIR(d) == 0 || errno == EEXIST, "quota mkdir");
    CHECK(n3ds_vfs_init(&va, d, 4096) == N3DS_VFS_OK, "quota init");
    CHECK(n3ds_vfs_get_device_free_mib(&va) == 0, "4096 bytes floors to 0 MiB");
    CHECK(n3ds_vfs_mkdir(&va, "q") == N3DS_VFS_OK, "quota dir");
    pattern(buf, 3000, 11);
    CHECK(make_file(&va, "q/fill.bin", buf, 3000, N3DS_VFS_O_CREAT) == N3DS_VFS_OK, "fill3000");
    n3ds_vfs_space_info_t s; n3ds_vfs_attributes_t at;
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 3000 && s.free_bytes == 1096, "quota accounting3000");
    CHECK(n3ds_vfs_documents_attributes(&va, &at) == N3DS_VFS_OK && at.free_bytes == 1096 && at.used_bytes == 3000, "quota raw attrs");
    int fd = -1; uint32_t n = 0, wrote = 99; uint64_t pos = 0;
    CHECK(n3ds_vfs_open(&va, "q/fill.bin", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_OK, "reopen fill");
    pattern(buf, 2000, 12);
    CHECK(n3ds_vfs_seek(&va, fd, 0, N3DS_VFS_SEEK_END, &pos) == N3DS_VFS_OK && pos == 3000, "seek end for extending write");
    CHECK(n3ds_vfs_write(&va, fd, buf, 2000, &wrote) == N3DS_VFS_E_NOSPC && wrote == 0, "over quota rejected whole");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 3000 && s.free_bytes == 1096, "quota unchanged after reject");
    CHECK(n3ds_vfs_seek(&va, fd, 0, N3DS_VFS_SEEK_END, &pos) == N3DS_VFS_OK && pos == 3000, "rejected write did not extend");
    CHECK(n3ds_vfs_close(&va, fd) == N3DS_VFS_OK, "close unchanged stage");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1, "quota commit");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK, "quota detach");
    pattern(expect, 3000, 11);
    CHECK(n3ds_vfs_init(&vb, d, 4096) == N3DS_VFS_OK && vb.generation == 1, "quota cold reopen");
    CHECK(read_all(&vb, "q/fill.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 3000 && memcmp(buf, expect, 3000) == 0, "quota persisted data exact");
    CHECK(n3ds_vfs_open(&vb, "q/fill.bin", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &fd) == N3DS_VFS_OK, "truncate stage existing");
    CHECK(n3ds_vfs_space_query(&vb, &s) == N3DS_VFS_OK && s.used_bytes == 3000, "committed old extent reserved while shrinking staged");
    pattern(buf, 5000, 13);
    CHECK(n3ds_vfs_write(&vb, fd, buf, 5000, &wrote) == N3DS_VFS_E_NOSPC && wrote == 0, "overwrite over quota rejected");
    CHECK(n3ds_vfs_abort(&vb) == N3DS_VFS_OK && vb.generation == 1 && vb.write_handle == -1, "abort rolls back staging");
    CHECK(read_all(&vb, "q/fill.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 3000 && memcmp(buf, expect, 3000) == 0, "old file survives failed overwrite");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "quota detach2");
    CHECK(n3ds_vfs_init(&vc, d, 4097) == N3DS_VFS_E_CORRUPT && vc.ready == 0, "capacity mismatch rejected");
    CHECK(n3ds_vfs_init(&vc, d, 4096) == N3DS_VFS_OK && vc.generation == 1, "reopen after mismatch");
    CHECK(read_all(&vc, "q/fill.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 3000 && memcmp(buf, expect, 3000) == 0, "cold data after aborted attempt");
    CHECK(n3ds_vfs_detach(&vc) == N3DS_VFS_OK, "quota detach end");
}

static void test_paths_and_high(const char *root) {
    char d[N3DS_VFS_HOST_PATH_MAX]; path_in(d, root, "edges"); CHECK(TEST_MKDIR(d) == 0 || errno == EEXIST, "edges mkdir");
    static const char *bad[] = {"", ".", "..", "../escape.txt", "a/../escape.txt", "a/../../escape.txt", "/absolute",
        "\\absolute", "a\\b", "C:/Windows/leak", "sdmc:/outside", "a//b", "a/./b", "a/..", "trailing/", "trailing ",
        "bad:stream", "bad*", "bad?", "bad\"", "bad<", "bad>", "bad|", "bad\x01" "name", "D:/host"};
    char norm[N3DS_VFS_PATH_MAX];
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i)
        CHECK(n3ds_vfs_normalize_path(bad[i], norm) == N3DS_VFS_E_INVAL, "path escape/malformed rejected");
    char long127[129], long128[129];
    memset(long127, 'a', 127); long127[127] = '\0';
    memset(long128, 'a', 128); long128[128] = '\0';
    CHECK(n3ds_vfs_normalize_path(long127, norm) == N3DS_VFS_OK && strlen(norm) == 127, "127-char path accepted");
    CHECK(n3ds_vfs_normalize_path(long128, norm) == N3DS_VFS_E_NAMETOOLONG, "128-char path rejected");
    CHECK(n3ds_vfs_init(&va, d, 8 * M) == N3DS_VFS_OK, "edges init");
    CHECK(n3ds_vfs_mkdir(&va, "Parent") == N3DS_VFS_OK, "edges dir");
    int fd = 77;
    CHECK(n3ds_vfs_open(&va, "../escape.bin", N3DS_VFS_O_CREAT | N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_INVAL && fd == -1, "open escape rejected");
    CHECK(n3ds_vfs_open(&va, "Parent/../../escape.bin", N3DS_VFS_O_CREAT | N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_INVAL, "nested escape rejected");
    CHECK(n3ds_vfs_open(&va, "D:/escape.bin", N3DS_VFS_O_CREAT | N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_INVAL, "drive path rejected");
    CHECK(n3ds_vfs_open(&va, "name:stream", N3DS_VFS_O_CREAT | N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_INVAL, "alternate stream rejected");
    CHECK(n3ds_vfs_mkdir(&va, "..") == N3DS_VFS_E_INVAL, "mkdir escape rejected");
    char outside[N3DS_VFS_HOST_PATH_MAX]; path_in(outside, d, "escape.bin");
    FILE *hf = fopen(outside, "rb"); CHECK(hf == NULL, "no host file escaped root"); if (hf) fclose(hf);
    path_in(outside, root, "escape.bin"); hf = fopen(outside, "rb"); CHECK(hf == NULL, "no host file escaped parent"); if (hf) fclose(hf);
    CHECK(fd == -1, "rejected opens leave fd untouched sentinel");
    CHECK(n3ds_vfs_init(NULL, d, 8 * M) == N3DS_VFS_E_ARG && n3ds_vfs_init(&va, NULL, 8 * M) == N3DS_VFS_E_ARG, "init null args");
    CHECK(n3ds_vfs_init(&va, d, 0) == N3DS_VFS_E_RANGE && va.ready == 0, "zero capacity rejected");
    CHECK(n3ds_vfs_init(&va, d, N3DS_VFS_MAX_CAPACITY_BYTES + 1) == N3DS_VFS_E_RANGE && va.ready == 0, "over max capacity rejected");
    memset(&va, 0, sizeof va); uint32_t regs[16]; for (unsigned i = 0; i < 16; ++i) regs[i] = 0xA0A00000u + i; memcpy(expect, regs, sizeof regs);
    CHECK(n3ds_vfs_try_device_free_space(&va, 0x003ba6fcu, 0x10u, regs) == N3DS_VFS_E_STATE && memcmp(regs, expect, sizeof regs) == 0, "invalid state hook untouched");
    CHECK(n3ds_vfs_space_query(&va, (n3ds_vfs_space_info_t *)buf) == N3DS_VFS_E_STATE, "query invalid state");

    char h[N3DS_VFS_HOST_PATH_MAX]; path_in(h, root, "high"); CHECK(TEST_MKDIR(h) == 0 || errno == EEXIST, "high mkdir");
    const uint64_t mib = 0x0000000100000005ull;
    const uint64_t cap = (mib << 20) + 0x12345ull;
    CHECK(cap > (4ull << 40) && cap <= N3DS_VFS_MAX_CAPACITY_BYTES, "high capacity representable");
    CHECK(n3ds_vfs_init(&va, h, cap) == N3DS_VFS_OK, "high logical quota init (no allocation)");
    n3ds_vfs_attributes_t at; n3ds_vfs_space_info_t s;
    CHECK(n3ds_vfs_documents_attributes(&va, &at) == N3DS_VFS_OK && at.total_bytes == cap && at.free_bytes == cap && at.used_bytes == 0, "raw64 attributes intact");
    CHECK(n3ds_vfs_bytes_to_mib(at.free_bytes) == mib && n3ds_vfs_get_device_free_mib(&va) == mib, "uint64 >>20 reference");
    for (unsigned i = 0; i < 16; ++i) regs[i] = 0x55000000u + i; regs[14] = 0x005ea448u;
    CHECK(n3ds_vfs_try_device_free_space(&va, 0x003ba6fcu, 0x10u, regs) == N3DS_VFS_HANDLED && regs[0] == 5u && regs[1] == 1u && regs[15] == 0x005ea448u, "uint64 MiB split r0/r1");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.free_bytes == cap && s.free_mib == mib, "space info 64 bit");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK, "high detach");
}

static void test_unlink(const char *root) {
    char d[N3DS_VFS_HOST_PATH_MAX]; path_in(d, root, "unlink"); CHECK(TEST_MKDIR(d) == 0 || errno == EEXIST, "unlink mkdir");
    CHECK(n3ds_vfs_init(&va, d, 1024) == N3DS_VFS_OK && n3ds_vfs_mkdir(&va, "D") == N3DS_VFS_OK, "unlink init");
    pattern(buf, 20, 5); pattern(buf + 20, 7, 8);
    CHECK(make_file(&va, "D/a.bin", buf, 20, N3DS_VFS_O_CREAT) == N3DS_VFS_OK, "create a");
    CHECK(make_file(&va, "D/b.bin", buf + 20, 7, N3DS_VFS_O_CREAT) == N3DS_VFS_OK, "create b");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1 && va.nfiles == 2, "commit two");
    CHECK(n3ds_vfs_unlink(&va, "D/absent") == N3DS_VFS_E_NOENT && n3ds_vfs_unlink(&va, "D") == N3DS_VFS_E_ISDIR, "unlink negatives");
    CHECK(n3ds_vfs_unlink(&va, "D/a.bin") == N3DS_VFS_OK, "unlink a staged");
    n3ds_vfs_stat_t st; uint32_t n = 0; n3ds_vfs_dirent_t ent[3]; n3ds_vfs_space_info_t s;
    CHECK(n3ds_vfs_stat(&va, "D/a.bin", &st) == N3DS_VFS_E_NOENT, "tombstone hidden");
    CHECK(n3ds_vfs_listdir(&va, "D", ent, 3, &n) == N3DS_VFS_OK && n == 1 && strcmp(ent[0].name, "b.bin") == 0, "list hides tombstone");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 7, "unlink releases logical usage");
    int nofd = 99;
    CHECK(n3ds_vfs_open(&va, "D/a.bin", N3DS_VFS_O_RDONLY, &nofd) == N3DS_VFS_E_NOENT && nofd == -1, "unlinked read noent");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 2 && va.nfiles == 1, "commit unlink compact");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK && n3ds_vfs_init(&vb, d, 1024) == N3DS_VFS_OK && vb.generation == 2, "unlink cold");
    pattern(expect + 20, 7, 8);
    CHECK(n3ds_vfs_stat(&vb, "D/a.bin", &st) == N3DS_VFS_E_NOENT && read_all(&vb, "D/b.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 7 && memcmp(buf, expect + 20, 7) == 0, "persisted second file intact");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "unlink detach end");
}

static void test_interrupt(const char *root) {
    char d[N3DS_VFS_HOST_PATH_MAX]; path_in(d, root, "interrupt"); CHECK(TEST_MKDIR(d) == 0 || errno == EEXIST, "interrupt mkdir");
    pattern(oldbuf, 128, 7); pattern(newbuf, 128, 99);
    CHECK(n3ds_vfs_init(&va, d, M) == N3DS_VFS_OK && n3ds_vfs_mkdir(&va, "Save") == N3DS_VFS_OK, "interrupt init");
    CHECK(make_file(&va, "Save/slot.nlab", oldbuf, 128, N3DS_VFS_O_CREAT) == N3DS_VFS_OK, "write old v1");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1 && va.active_slot == 0, "commit old v1");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK, "detach old v1");
    uint32_t n = 0, wrote = 0; int fd = -1; uint64_t pos = 0; n3ds_vfs_space_info_t s; n3ds_vfs_stat_t st;
    CHECK(n3ds_vfs_init(&vb, d, M) == N3DS_VFS_OK && vb.generation == 1 && vb.recovered_previous == 0, "cold old v1");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "old v1 readback");
    /* Short write: only 17 requested bytes reach staging, handle poisoned. */
    pattern(buf, 500, 44);
    n3ds_vfs_set_fault(&vb, N3DS_VFS_FAULT_WRITE_SHORT, 17);
    CHECK(n3ds_vfs_open(&vb, "Save/slot.nlab", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &fd) == N3DS_VFS_OK, "open for short write");
    CHECK(n3ds_vfs_write(&vb, fd, buf, 500, &wrote) == N3DS_VFS_E_SHORT && wrote == 17, "injected short write reports17");
    CHECK(n3ds_vfs_space_query(&vb, &s) == N3DS_VFS_OK && s.used_bytes == 128 && s.free_bytes == M - 128, "short write does not reduce old accounting");
    CHECK(n3ds_vfs_write(&vb, fd, buf, 1, &wrote) == N3DS_VFS_E_IO && wrote == 0, "poisoned writer refuses more bytes");
    CHECK(n3ds_vfs_close(&vb, fd) == N3DS_VFS_E_IO && vb.write_handle == -1, "poisoned close not published");
    CHECK(n3ds_vfs_stat(&vb, "Save/slot.nlab", &st) == N3DS_VFS_OK && !st.is_dirty && st.size == 128, "working old metadata retained");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "old visible after short write");
    CHECK(n3ds_vfs_commit(&vb) == N3DS_VFS_OK && vb.generation == 1, "nothing new to commit after short write");

    /* Complete staging but interrupt before inactive manifest is written. */
    n3ds_vfs_set_fault(&vb, N3DS_VFS_FAULT_COMMIT_EARLY, 0);
    CHECK(n3ds_vfs_open(&vb, "Save/slot.nlab", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_OK, "open for early commit fault");
    CHECK(n3ds_vfs_write(&vb, fd, newbuf, 128, &wrote) == N3DS_VFS_OK && wrote == 128, "stage full new v2");
    CHECK(n3ds_vfs_close(&vb, fd) == N3DS_VFS_OK && n3ds_vfs_stat(&vb, "Save/slot.nlab", &st) == N3DS_VFS_OK && st.is_dirty && st.size == 128, "dirty v2 staged");
    CHECK(n3ds_vfs_commit(&vb) == N3DS_VFS_E_FAULT && vb.generation == 1 && vb.ready == 1, "early fault rolled back");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0 && n3ds_vfs_stat(&vb, "Save/slot.nlab", &st) == N3DS_VFS_OK && !st.is_dirty, "old intact after early fault");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "detach after early fault");

    /* Interrupted manifest write leaves inactive slot truncated; active old slot survives. */
    CHECK(n3ds_vfs_init(&vc, d, M) == N3DS_VFS_OK && vc.generation == 1, "reopen before short manifest");
    n3ds_vfs_set_fault(&vc, N3DS_VFS_FAULT_COMMIT_SHORT, 123);
    CHECK(n3ds_vfs_open(&vc, "Save/slot.nlab", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_OK, "open for manifest fault");
    CHECK(n3ds_vfs_write(&vc, fd, newbuf, 128, &wrote) == N3DS_VFS_OK && n3ds_vfs_close(&vc, fd) == N3DS_VFS_OK, "stage v2 for manifest fault");
    CHECK(n3ds_vfs_commit(&vc) == N3DS_VFS_E_FAULT && vc.ready == 1 && vc.generation == 1 && vc.recovered_previous == 1, "short manifest fault reloads valid old");
    CHECK(read_all(&vc, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "old intact after manifest fault");
    CHECK(n3ds_vfs_detach(&vc) == N3DS_VFS_OK, "detach after manifest fault");
    CHECK(n3ds_vfs_init(&vb, d, M) == N3DS_VFS_OK && vb.generation == 1 && vb.recovered_previous == 1, "cold process equivalent sees old after truncated slot");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "old bytes after cold interrupted commit");

    /* Retry normal update: publishes v2 in repaired inactive slot, keeps previous manifest as backup. */
    CHECK(n3ds_vfs_open(&vb, "Save/slot.nlab", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_OK, "retry open update");
    CHECK(n3ds_vfs_write(&vb, fd, newbuf, 128, &wrote) == N3DS_VFS_OK && n3ds_vfs_close(&vb, fd) == N3DS_VFS_OK, "retry stage v2");
    CHECK(n3ds_vfs_commit(&vb) == N3DS_VFS_OK && vb.generation == 2 && vb.active_slot == 1 && vb.recovered_previous == 0, "commit gen2 after recovery");
    CHECK(n3ds_vfs_seek(&vb, 0, 0, N3DS_VFS_SEEK_SET, &pos) == N3DS_VFS_E_BADF, "closed fd invalid");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, newbuf, 128) == 0, "new v2 visible after commit");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "detach gen2");
    CHECK(n3ds_vfs_init(&vb, d, M) == N3DS_VFS_OK && vb.generation == 2 && vb.active_slot == 1 && vb.recovered_previous == 0, "cold reopen gen2");
    CHECK(read_all(&vb, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, newbuf, 128) == 0, "cold v2 exact");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "detach before host corruption injection");
    char mh[N3DS_VFS_HOST_PATH_MAX]; path_in(mh, d, "manifest.1");
    FILE *mf = fopen(mh, "r+b"); CHECK(mf != NULL, "open active manifest for synthetic corruption");
    if (mf) {
        CHECK(fseek(mf, 100, SEEK_SET) == 0, "seek manifest byte");
        int c = fgetc(mf); CHECK(c != EOF, "read manifest byte");
        CHECK(fseek(mf, 100, SEEK_SET) == 0 && fputc(c ^ 0x5a, mf) != EOF && fflush(mf) == 0, "flip inactive manifest copy byte");
        CHECK(fclose(mf) == 0, "close corrupted copy");
    }
    /* Active manifest CRC is now bad; the untouched older slot must supply v1. */
    CHECK(n3ds_vfs_init(&vc, d, M) == N3DS_VFS_OK && vc.generation == 1 && vc.active_slot == 0 && vc.recovered_previous == 1, "fallback older valid generation");
    CHECK(read_all(&vc, "Save/slot.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "older v1 intact after active manifest corruption");
    CHECK(n3ds_vfs_detach(&vc) == N3DS_VFS_OK, "detach fallback");

    /* Copy fault while opening existing for update: no handle, old remains. */
    char e[N3DS_VFS_HOST_PATH_MAX]; path_in(e, root, "copyshort"); CHECK(TEST_MKDIR(e) == 0 || errno == EEXIST, "copyshort mkdir");
    CHECK(n3ds_vfs_init(&va, e, M) == N3DS_VFS_OK, "copyshort init");
    CHECK(make_file(&va, "r.bin", oldbuf, 128, N3DS_VFS_O_CREAT) == N3DS_VFS_OK && n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1, "copyshort seed commit");
    n3ds_vfs_set_fault(&va, N3DS_VFS_FAULT_COPY_SHORT, 10);
    fd = 55;
    CHECK(n3ds_vfs_open(&va, "r.bin", N3DS_VFS_O_RDWR, &fd) == N3DS_VFS_E_SHORT && fd == -1 && va.write_handle == -1, "short staging copy rejected");
    CHECK(read_all(&va, "r.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "old intact after short staging copy");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1, "copy fault not published");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK && n3ds_vfs_init(&vb, e, M) == N3DS_VFS_OK && vb.generation == 1, "copyshort cold");
    CHECK(read_all(&vb, "r.bin", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 128 && memcmp(buf, oldbuf, 128) == 0, "copyshort cold old exact");
    CHECK(n3ds_vfs_detach(&vb) == N3DS_VFS_OK, "copyshort detach end");
}

static void summarize(const char *mode) {
    printf("{\"mode\":\"%s\",\"checks\":%u,\"failures\":%u,\"status\":\"%s\"}\n", mode, checks, failures, failures == 0 ? "passed" : "failed");
}
static int cold_create(const char *root) {
    CHECK(n3ds_vfs_init(&va, root, M) == N3DS_VFS_OK && va.generation == 0 && va.active_slot == 0xffffffffu, "cold process init fresh");
    CHECK(n3ds_vfs_mkdir(&va, "saves") == N3DS_VFS_OK, "cold mkdir");
    pattern(oldbuf, 96, 31);
    CHECK(make_file(&va, "saves/profile.nlab", oldbuf, 96, N3DS_VFS_O_CREAT) == N3DS_VFS_OK, "cold create committed candidate");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 1, "cold process commit v1");
    n3ds_vfs_space_info_t s; CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 96 && s.free_bytes == M - 96, "cold process space");
    /* Leave a truncated staged update open and exit without commit/close. */
    int fd = -1; uint32_t wrote = 0; pattern(buf, 32, 250);
    CHECK(n3ds_vfs_open(&va, "saves/profile.nlab", N3DS_VFS_O_RDWR | N3DS_VFS_O_TRUNC, &fd) == N3DS_VFS_OK, "cold open uncommitted update");
    CHECK(n3ds_vfs_write(&va, fd, buf, 32, &wrote) == N3DS_VFS_OK && wrote == 32, "cold write only staging");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK && va.ready == 0, "cold process exits without publishing staging");
    summarize("cold_create"); return failures ? 1 : 0;
}
static int cold_verify1(const char *root) {
    CHECK(n3ds_vfs_init(&va, root, M) == N3DS_VFS_OK && va.generation == 1 && va.ready == 1, "second process sees committed gen1");
    pattern(oldbuf, 96, 31);
    uint32_t n = 0; CHECK(read_all(&va, "saves/profile.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 96 && memcmp(buf, oldbuf, 96) == 0, "second process ignores uncommitted staging");
    int fd = -1; uint32_t wrote = 0; const char *marker = "-COLD2";
    CHECK(n3ds_vfs_open(&va, "saves/profile.nlab", N3DS_VFS_O_RDWR | N3DS_VFS_O_APPEND, &fd) == N3DS_VFS_OK, "second process open append");
    CHECK(n3ds_vfs_write(&va, fd, marker, 6, &wrote) == N3DS_VFS_OK && wrote == 6, "second process write marker");
    CHECK(n3ds_vfs_close(&va, fd) == N3DS_VFS_OK, "second process close");
    n3ds_vfs_space_info_t s; CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 102, "second process used102");
    CHECK(n3ds_vfs_commit(&va) == N3DS_VFS_OK && va.generation == 2 && va.active_slot == 1, "second process commit gen2");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK, "second process detach");
    summarize("cold_verify1"); return failures ? 1 : 0;
}
static int cold_verify2(const char *root) {
    CHECK(n3ds_vfs_init(&va, root, M) == N3DS_VFS_OK && va.generation == 2 && va.active_slot == 1 && va.recovered_previous == 0, "third process sees gen2");
    pattern(expect, 96, 31); memcpy(expect + 96, "-COLD2", 6);
    uint32_t n = 0; n3ds_vfs_space_info_t s; n3ds_vfs_attributes_t at;
    CHECK(read_all(&va, "saves/profile.nlab", buf, sizeof buf, &n) == N3DS_VFS_OK && n == 102 && memcmp(buf, expect, 102) == 0, "third process reads updated persisted record");
    CHECK(n3ds_vfs_space_query(&va, &s) == N3DS_VFS_OK && s.used_bytes == 102 && s.free_bytes == M - 102, "third process quota persisted");
    CHECK(n3ds_vfs_documents_attributes(&va, &at) == N3DS_VFS_OK && at.free_bytes == M - 102 && strcmp(at.virtual_path, "vsd:/Documents") == 0, "third process raw attributes");
    CHECK(n3ds_vfs_detach(&va) == N3DS_VFS_OK, "third process detach");
    summarize("cold_verify2"); return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: test_vfs.exe ROOT [cold-create|cold-verify1|cold-verify2]\n"); return 2; }
    const char *root = argv[1], *mode = argc >= 3 ? argv[2] : "selftest";
    if (!strcmp(mode, "cold-create")) return cold_create(root);
    if (!strcmp(mode, "cold-verify1")) return cold_verify1(root);
    if (!strcmp(mode, "cold-verify2")) return cold_verify2(root);
    if (strcmp(mode, "selftest")) { printf("unknown mode\n"); return 2; }
    test_basic(root);
    test_quota(root);
    test_paths_and_high(root);
    test_unlink(root);
    test_interrupt(root);
    summarize(mode);
    return failures ? 1 : 0;
}
