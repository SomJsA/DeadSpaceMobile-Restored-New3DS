#include "n3ds_vfs.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#define VFS_MAGIC 0x4e33564653303121ull
#define VFS_VERSION 1u
#define VFS_NO_SLOT 0xffffffffu
#define VFS_BLOB_LIMIT 0xfffffff0u
static const unsigned char manifest_magic[8] = {'N','3','V','F','S','0','1','\0'};

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const unsigned char *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}
static void wr32(unsigned char *p, uint32_t x) {
    p[0] = (unsigned char)x; p[1] = (unsigned char)(x >> 8); p[2] = (unsigned char)(x >> 16); p[3] = (unsigned char)(x >> 24);
}
static void wr64(unsigned char *p, uint64_t x) {
    wr32(p, (uint32_t)x); wr32(p + 4, (uint32_t)(x >> 32));
}
static uint32_t crc32_update(uint32_t crc, const unsigned char *p, size_t n) {
    while (n--) {
        crc ^= *p++;
        for (unsigned k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static uint32_t crc32_data(const unsigned char *p, size_t n) {
    return crc32_update(0xffffffffu, p, n) ^ 0xffffffffu;
}
static int vfs_valid(const n3ds_vfs_t *v) {
    return v && v->magic == VFS_MAGIC && v->ready == 1 && v->capacity_bytes >= 1 &&
           v->capacity_bytes <= N3DS_VFS_MAX_CAPACITY_BYTES && v->ndirs <= N3DS_VFS_MAX_DIRS &&
           v->nfiles <= N3DS_VFS_MAX_FILES && v->write_handle >= -1 &&
           v->write_handle < (int32_t)N3DS_VFS_MAX_HANDLES && v->root[0] != '\0';
}
static int host_path(const n3ds_vfs_t *v, const char *leaf, char out[N3DS_VFS_HOST_PATH_MAX]) {
    size_t n = strlen(v->root);
    size_t m = strlen(leaf);
    int slash = n > 0 && v->root[n - 1] != '/' && v->root[n - 1] != '\\';
    if (n + (size_t)slash + m + 1 > N3DS_VFS_HOST_PATH_MAX) return N3DS_VFS_E_NAMETOOLONG;
    memcpy(out, v->root, n);
    if (slash) out[n++] = '/';
    memcpy(out + n, leaf, m + 1);
    return N3DS_VFS_OK;
}
static int blob_host_path(const n3ds_vfs_t *v, uint32_t id, char out[N3DS_VFS_HOST_PATH_MAX]) {
    char leaf[32];
    snprintf(leaf, sizeof leaf, "b%08x.dat", (unsigned)id);
    return host_path(v, leaf, out);
}
static int manifest_host_path(const n3ds_vfs_t *v, uint32_t slot, char out[N3DS_VFS_HOST_PATH_MAX]) {
    char leaf[24];
    snprintf(leaf, sizeof leaf, "manifest.%u", (unsigned)(slot & 1u));
    return host_path(v, leaf, out);
}
static int host_seek(FILE *f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (long long)off, SEEK_SET);
#else
    if (off > (uint64_t)INT64_MAX) return -1;
    return fseeko(f, (off_t)off, SEEK_SET);
#endif
}
static int sync_stream(FILE *f) {
    if (fflush(f) != 0) return -1;
#ifdef _WIN32
    int fd = _fileno(f);
    if (fd < 0) return -1;
    return _commit(fd);
#else
    int fd = fileno(f);
    if (fd < 0) return -1;
    return fsync(fd);
#endif
}
static int file_digest(const char *host, uint32_t *out_crc, uint64_t *out_size) {
    FILE *f = fopen(host, "rb");
    if (!f) return -1;
    unsigned char buf[2048];
    uint32_t crc = 0xffffffffu;
    uint64_t total = 0;
    for (;;) {
        size_t n = fread(buf, 1, sizeof buf, f);
        if (n) { crc = crc32_update(crc, buf, n); total += (uint64_t)n; }
        if (n < sizeof buf) { if (ferror(f)) { fclose(f); return -1; } break; }
    }
    fclose(f);
    if (out_crc) *out_crc = crc ^ 0xffffffffu;
    if (out_size) *out_size = total;
    return 0;
}

const char *n3ds_vfs_status_name(int s) {
    switch (s) {
    case N3DS_VFS_OK: return "OK"; case N3DS_VFS_HANDLED: return "HANDLED";
    case N3DS_VFS_E_ARG: return "E_ARG"; case N3DS_VFS_E_STATE: return "E_STATE";
    case N3DS_VFS_E_RANGE: return "E_RANGE"; case N3DS_VFS_E_NOSPC: return "E_NOSPC";
    case N3DS_VFS_E_NOENT: return "E_NOENT"; case N3DS_VFS_E_EXIST: return "E_EXIST";
    case N3DS_VFS_E_ISDIR: return "E_ISDIR"; case N3DS_VFS_E_NOTDIR: return "E_NOTDIR";
    case N3DS_VFS_E_INVAL: return "E_INVAL"; case N3DS_VFS_E_BUSY: return "E_BUSY";
    case N3DS_VFS_E_BADF: return "E_BADF"; case N3DS_VFS_E_IO: return "E_IO";
    case N3DS_VFS_E_ROFS: return "E_ROFS"; case N3DS_VFS_E_CORRUPT: return "E_CORRUPT";
    case N3DS_VFS_E_FAULT: return "E_FAULT"; case N3DS_VFS_E_NAMETOOLONG: return "E_NAMETOOLONG";
    case N3DS_VFS_E_SHORT: return "E_SHORT"; default: return "E_UNKNOWN";
    }
}

/* Strict guest namespace: relative, forward-slash separated ASCII names.
 * Reject absolute/drive/UNC/colon/backslash/dot-dot/repeated/control paths. */
int n3ds_vfs_normalize_path(const char *input, char out[N3DS_VFS_PATH_MAX]) {
    if (!input || !out) return N3DS_VFS_E_ARG;
    size_t n = 0;
    while (input[n]) { if (n >= N3DS_VFS_PATH_MAX - 1) return N3DS_VFS_E_NAMETOOLONG; ++n; }
    if (n == 0 || input[0] == '/' || input[n - 1] == '/' || input[n - 1] == ' ') return N3DS_VFS_E_INVAL;
    size_t start = 0;
    for (size_t i = 0; i <= n; ++i) {
        unsigned char c = (unsigned char)input[i];
        if (i == n || c == '/') {
            size_t clen = i - start;
            if (clen == 0) return N3DS_VFS_E_INVAL;
            if ((clen == 1 && input[start] == '.') ||
                (clen == 2 && input[start] == '.' && input[start + 1] == '.')) return N3DS_VFS_E_INVAL;
            if (i == n) break;
            start = i + 1;
            continue;
        }
        if (c < 0x20 || c > 0x7e || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return N3DS_VFS_E_INVAL;
    }
    memcpy(out, input, n + 1);
    return N3DS_VFS_OK;
}
static int parent_is_dir(const n3ds_vfs_t *v, const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash) return 1; /* implicit Documents root */
    size_t len = (size_t)(slash - path);
    for (uint32_t i = 0; i < v->ndirs; ++i)
        if (strlen(v->dirs[i].path) == len && memcmp(v->dirs[i].path, path, len) == 0) return 1;
    return 0;
}
static int find_dir(const n3ds_vfs_t *v, const char *path) {
    for (uint32_t i = 0; i < v->ndirs; ++i) if (strcmp(v->dirs[i].path, path) == 0) return (int)i;
    return -1;
}
static int find_file(const n3ds_vfs_t *v, const char *path) {
    for (uint32_t i = 0; i < v->nfiles; ++i)
        if (!v->files[i].deleted && strcmp(v->files[i].path, path) == 0) return (int)i;
    return -1;
}
static int working_files_used(const n3ds_vfs_t *v, uint64_t *out) {
    uint64_t sum = 0;
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        if (v->files[i].deleted) continue;
        if (v->files[i].size > v->capacity_bytes || sum > v->capacity_bytes - v->files[i].size) return N3DS_VFS_E_STATE;
        sum += v->files[i].size;
    }
    *out = sum;
    return N3DS_VFS_OK;
}
static int effective_used(const n3ds_vfs_t *v, uint64_t *out) {
    uint64_t used = 0;
    int rc = working_files_used(v, &used);
    if (rc != N3DS_VFS_OK) return rc;
    if (v->write_handle >= 0) {
        const n3ds_vfs_handle_t *h = &v->handles[v->write_handle];
        if (!h->used || !h->writable) return N3DS_VFS_E_STATE;
        uint64_t delta = h->size > h->base_size ? h->size - h->base_size : 0;
        if (delta > v->capacity_bytes - used) return N3DS_VFS_E_NOSPC;
        used += delta;
    }
    if (used > v->capacity_bytes) return N3DS_VFS_E_STATE;
    *out = used;
    return N3DS_VFS_OK;
}
int n3ds_vfs_space_query(const n3ds_vfs_t *v, n3ds_vfs_space_info_t *out) {
    if (!v || !out) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    uint64_t used = 0;
    int rc = effective_used(v, &used);
    if (rc != N3DS_VFS_OK) return rc;
    out->capacity_bytes = v->capacity_bytes;
    out->used_bytes = used;
    out->free_bytes = v->capacity_bytes - used;
    out->free_mib = out->free_bytes >> 20;
    return N3DS_VFS_OK;
}
uint64_t n3ds_vfs_bytes_to_mib(uint64_t bytes) { return bytes >> 20; }
uint64_t n3ds_vfs_get_device_free_mib(const n3ds_vfs_t *v) {
    n3ds_vfs_space_info_t s;
    return n3ds_vfs_space_query(v, &s) == N3DS_VFS_OK ? s.free_mib : 0;
}
int n3ds_vfs_documents_attributes(const n3ds_vfs_t *v, n3ds_vfs_attributes_t *out) {
    if (!v || !out) return N3DS_VFS_E_ARG;
    n3ds_vfs_space_info_t s;
    int rc = n3ds_vfs_space_query(v, &s);
    if (rc != N3DS_VFS_OK) return rc;
    out->virtual_path = N3DS_VFS_DOCUMENTS_PATH;
    out->exists = 1; out->is_directory = 1;
    out->total_bytes = s.capacity_bytes; out->used_bytes = s.used_bytes; out->free_bytes = s.free_bytes;
    return N3DS_VFS_OK;
}
int n3ds_vfs_try_device_free_space(n3ds_vfs_t *v, uint32_t pc, uint32_t cpsr, uint32_t regs[16]) {
    if (!regs) return N3DS_VFS_E_ARG;
    if (pc != N3DS_VFS_GET_DEVICE_FREE_SPACE_PC || (cpsr & 0x20u) != 0) return N3DS_VFS_NOT_HANDLED;
    uint64_t mib = 0;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    n3ds_vfs_space_info_t s;
    if (n3ds_vfs_space_query(v, &s) != N3DS_VFS_OK) return N3DS_VFS_E_NOSPC;
    mib = s.free_mib;
    regs[0] = (uint32_t)mib; regs[1] = (uint32_t)(mib >> 32); regs[15] = regs[14];
    return N3DS_VFS_HANDLED;
}
void n3ds_vfs_set_fault(n3ds_vfs_t *v, uint32_t kind, uint64_t after) {
    if (v) { v->fault_kind = kind; v->fault_after = after; }
}
/* A newly created file lives only in its writer handle until successful close.
 * Treat that pending name as reserved so mkdir cannot create a second kind
 * with the same guest path in the working namespace. */
static int pending_new_name(const n3ds_vfs_t *v, const char *path) {
    if (v->write_handle < 0) return 0;
    const n3ds_vfs_handle_t *h = &v->handles[v->write_handle];
    return h->used && h->writable && h->is_new && strcmp(h->path, path) == 0;
}
int n3ds_vfs_mkdir(n3ds_vfs_t *v, const char *path) {
    if (!v || !path) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    char p[N3DS_VFS_PATH_MAX];
    int rc = n3ds_vfs_normalize_path(path, p);
    if (rc != N3DS_VFS_OK) return rc;
    if (find_dir(v, p) >= 0 || find_file(v, p) >= 0 || pending_new_name(v, p)) return N3DS_VFS_E_EXIST;
    if (!parent_is_dir(v, p)) return N3DS_VFS_E_NOENT;
    if (v->ndirs >= N3DS_VFS_MAX_DIRS) return N3DS_VFS_E_NOSPC;
    n3ds_vfs_dir_slot_t *d = &v->dirs[v->ndirs++];
    memset(d, 0, sizeof *d); memcpy(d->path, p, strlen(p) + 1); d->committed = 0;
    return N3DS_VFS_OK;
}
int n3ds_vfs_unlink(n3ds_vfs_t *v, const char *path) {
    if (!v || !path) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    char p[N3DS_VFS_PATH_MAX];
    int rc = n3ds_vfs_normalize_path(path, p);
    if (rc != N3DS_VFS_OK) return rc;
    int slot = find_file(v, p);
    if (slot < 0) return find_dir(v, p) >= 0 ? N3DS_VFS_E_ISDIR : N3DS_VFS_E_NOENT;
    if (v->write_handle >= 0 && strcmp(v->handles[v->write_handle].path, p) == 0) return N3DS_VFS_E_BUSY;
    v->files[slot].deleted = 1; v->files[slot].dirty = 1;
    return N3DS_VFS_OK;
}
int n3ds_vfs_stat(n3ds_vfs_t *v, const char *path, n3ds_vfs_stat_t *out) {
    if (!v || !path || !out) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    char p[N3DS_VFS_PATH_MAX];
    int rc = n3ds_vfs_normalize_path(path, p);
    if (rc != N3DS_VFS_OK) return rc;
    int di = find_dir(v, p);
    if (di >= 0) {
        memset(out, 0, sizeof *out); out->kind = N3DS_VFS_KIND_DIR;
        out->is_committed = v->dirs[di].committed; out->is_dirty = !v->dirs[di].committed;
        return N3DS_VFS_OK;
    }
    int fi = find_file(v, p);
    if (fi < 0) return N3DS_VFS_E_NOENT;
    memset(out, 0, sizeof *out); out->kind = N3DS_VFS_KIND_FILE; out->size = v->files[fi].size;
    out->crc32 = v->files[fi].crc32; out->is_dirty = v->files[fi].dirty;
    out->is_committed = !v->files[fi].dirty;
    return N3DS_VFS_OK;
}
static int immediate_child(const char *base, const char *path, const char **name) {
    if (base[0] == '\0') {
        if (strchr(path, '/')) return 0;
        *name = path; return 1;
    }
    size_t n = strlen(base);
    if (strncmp(path, base, n) != 0 || path[n] != '/') return 0;
    const char *r = path + n + 1;
    if (*r == '\0' || strchr(r, '/')) return 0;
    *name = r; return 1;
}
int n3ds_vfs_listdir(n3ds_vfs_t *v, const char *dir_path, n3ds_vfs_dirent_t *out, uint32_t cap, uint32_t *total) {
    if (!v || !dir_path || !total || (cap && !out)) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    char base[N3DS_VFS_PATH_MAX]; base[0] = '\0';
    if (dir_path[0] != '\0') {
        int rc = n3ds_vfs_normalize_path(dir_path, base);
        if (rc != N3DS_VFS_OK) return rc;
        if (find_dir(v, base) < 0) return find_file(v, base) >= 0 ? N3DS_VFS_E_NOTDIR : N3DS_VFS_E_NOENT;
    }
    uint32_t count = 0;
    const char *name;
    for (uint32_t i = 0; i < v->ndirs; ++i) {
        if (!immediate_child(base, v->dirs[i].path, &name)) continue;
        if (count < cap) {
            n3ds_vfs_dirent_t *e = &out[count]; memset(e, 0, sizeof *e);
            memcpy(e->name, name, strlen(name) + 1); e->kind = N3DS_VFS_KIND_DIR; e->is_committed = v->dirs[i].committed;
        }
        ++count;
    }
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        if (v->files[i].deleted || !immediate_child(base, v->files[i].path, &name)) continue;
        if (count < cap) {
            n3ds_vfs_dirent_t *e = &out[count]; memset(e, 0, sizeof *e);
            memcpy(e->name, name, strlen(name) + 1); e->kind = N3DS_VFS_KIND_FILE; e->size = v->files[i].size;
            e->is_committed = !v->files[i].dirty;
        }
        ++count;
    }
    *total = count; return N3DS_VFS_OK;
}

static int handle_clear(n3ds_vfs_t *v, int fd) {
    if (!v || fd < 0 || fd >= (int)N3DS_VFS_MAX_HANDLES || !v->handles[fd].used) return N3DS_VFS_E_BADF;
    memset(&v->handles[fd], 0, sizeof v->handles[fd]);
    if (v->write_handle == fd) v->write_handle = -1;
    return N3DS_VFS_OK;
}
int n3ds_vfs_detach(n3ds_vfs_t *v) {
    if (!v) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    for (uint32_t i = 0; i < N3DS_VFS_MAX_HANDLES; ++i) {
        if (v->handles[i].used && v->handles[i].stream) { fclose((FILE *)v->handles[i].stream); }
        memset(&v->handles[i], 0, sizeof v->handles[i]);
    }
    v->write_handle = -1; v->ready = 0; v->magic = 0;
    return N3DS_VFS_OK;
}

int n3ds_vfs_open(n3ds_vfs_t *v, const char *path, uint32_t flags, int *fd) {
    if (!v || !path || !fd) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    *fd = -1;
    if (flags & ~(uint32_t)(N3DS_VFS_O_ACCESS_MASK | N3DS_VFS_O_CREAT | N3DS_VFS_O_TRUNC | N3DS_VFS_O_APPEND)) return N3DS_VFS_E_INVAL;
    uint32_t access = flags & N3DS_VFS_O_ACCESS_MASK;
    if (access < N3DS_VFS_O_RDONLY || access > N3DS_VFS_O_RDWR) return N3DS_VFS_E_INVAL;
    char p[N3DS_VFS_PATH_MAX];
    int rc = n3ds_vfs_normalize_path(path, p);
    if (rc != N3DS_VFS_OK) return rc;
    if (find_dir(v, p) >= 0) return N3DS_VFS_E_ISDIR;
    int slot = find_file(v, p);
    int writable = access == N3DS_VFS_O_WRONLY || access == N3DS_VFS_O_RDWR;
    if (!writable) {
        if (flags & (N3DS_VFS_O_CREAT | N3DS_VFS_O_TRUNC | N3DS_VFS_O_APPEND)) return N3DS_VFS_E_INVAL;
        if (slot < 0) return N3DS_VFS_E_NOENT;
        int hi = -1;
        for (int i = 0; i < (int)N3DS_VFS_MAX_HANDLES; ++i) if (!v->handles[i].used) { hi = i; break; }
        if (hi < 0) return N3DS_VFS_E_NOSPC;
        char hp[N3DS_VFS_HOST_PATH_MAX];
        rc = blob_host_path(v, v->files[slot].blob_id, hp);
        if (rc != N3DS_VFS_OK) return rc;
        FILE *f = fopen(hp, "rb");
        if (!f) return N3DS_VFS_E_IO;
        n3ds_vfs_handle_t *h = &v->handles[hi]; memset(h, 0, sizeof *h);
        h->stream = f; h->used = 1; h->file_slot = slot; h->blob_id = v->files[slot].blob_id;
        h->flags = flags; h->size = v->files[slot].size; h->base_size = h->size; h->pos = 0;
        memcpy(h->path, p, strlen(p) + 1); *fd = hi; return N3DS_VFS_OK;
    }
    if (v->write_handle >= 0) return N3DS_VFS_E_BUSY;
    if (slot < 0) {
        if (!(flags & N3DS_VFS_O_CREAT)) return N3DS_VFS_E_NOENT;
        if (!parent_is_dir(v, p)) return N3DS_VFS_E_NOENT;
        if (v->nfiles >= N3DS_VFS_MAX_FILES) return N3DS_VFS_E_NOSPC;
    }
    int hi = -1;
    for (int i = 0; i < (int)N3DS_VFS_MAX_HANDLES; ++i) if (!v->handles[i].used) { hi = i; break; }
    if (hi < 0) return N3DS_VFS_E_NOSPC;
    if (v->next_blob == 0 || v->next_blob >= VFS_BLOB_LIMIT) return N3DS_VFS_E_NOSPC;
    uint32_t new_id = v->next_blob;
    uint64_t base_size = slot >= 0 ? v->files[slot].size : 0;
    char new_hp[N3DS_VFS_HOST_PATH_MAX];
    rc = blob_host_path(v, new_id, new_hp);
    if (rc != N3DS_VFS_OK) return rc;
    FILE *dst = fopen(new_hp, "w+b");
    if (!dst) return N3DS_VFS_E_IO;
    uint64_t newsize = 0;
    if (slot >= 0 && !(flags & N3DS_VFS_O_TRUNC)) {
        char old_hp[N3DS_VFS_HOST_PATH_MAX];
        rc = blob_host_path(v, v->files[slot].blob_id, old_hp);
        FILE *src = rc == N3DS_VFS_OK ? fopen(old_hp, "rb") : NULL;
        if (!src) { fclose(dst); return N3DS_VFS_E_IO; }
        uint64_t allowed = base_size;
        if (v->fault_kind == N3DS_VFS_FAULT_COPY_SHORT) {
            if (v->fault_after >= base_size) { fclose(src); fclose(dst); return N3DS_VFS_E_NOSPC; }
            allowed = v->fault_after;
        }
        unsigned char buf[2048];
        uint64_t copied = 0;
        while (copied < allowed) {
            uint64_t remain = allowed - copied;
            size_t want = remain < sizeof buf ? (size_t)remain : sizeof buf;
            size_t got = fread(buf, 1, want, src);
            if (got != want) break;
            if (fwrite(buf, 1, got, dst) != got) { copied += got; break; }
            copied += got;
        }
        int bad = ferror(src) || copied != base_size;
        fclose(src);
        if (bad) { fclose(dst); return copied < base_size ? N3DS_VFS_E_SHORT : N3DS_VFS_E_IO; }
        newsize = base_size;
    }
    n3ds_vfs_handle_t *h = &v->handles[hi]; memset(h, 0, sizeof *h);
    h->stream = dst; h->used = 1; h->writable = 1; h->is_new = slot < 0 ? 1 : 0;
    h->file_slot = slot; h->blob_id = new_id; h->flags = flags; h->size = newsize; h->base_size = base_size; h->pos = 0;
    memcpy(h->path, p, strlen(p) + 1);
    v->next_blob = new_id + 1u; v->write_handle = hi; *fd = hi;
    return N3DS_VFS_OK;
}

static int write_all_zero(FILE *f, uint64_t count) {
    unsigned char zeros[512]; memset(zeros, 0, sizeof zeros);
    while (count) {
        size_t n = count < sizeof zeros ? (size_t)count : sizeof zeros;
        if (fwrite(zeros, 1, n, f) != n) return -1;
        count -= (uint64_t)n;
    }
    return 0;
}
int n3ds_vfs_write(n3ds_vfs_t *v, int fd, const void *buf, uint32_t len, uint32_t *written) {
    if (!written) return N3DS_VFS_E_ARG;
    *written = 0;
    if (!v || (!buf && len)) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    if (fd < 0 || fd >= (int)N3DS_VFS_MAX_HANDLES || !v->handles[fd].used) return N3DS_VFS_E_BADF;
    n3ds_vfs_handle_t *h = &v->handles[fd];
    if (!h->writable) return N3DS_VFS_E_BADF;
    if (h->poisoned) return N3DS_VFS_E_IO;
    if (len == 0) return N3DS_VFS_OK;
    uint64_t target = (h->flags & N3DS_VFS_O_APPEND) ? h->size : h->pos;
    if (target > UINT64_MAX - (uint64_t)len) return N3DS_VFS_E_RANGE;
    uint64_t end = target + (uint64_t)len;
    uint64_t newsize = end > h->size ? end : h->size;
    uint64_t files_used = 0;
    int rc = working_files_used(v, &files_used);
    if (rc != N3DS_VFS_OK) return rc;
    uint64_t delta = newsize > h->base_size ? newsize - h->base_size : 0;
    if (delta > v->capacity_bytes - files_used) return N3DS_VFS_E_NOSPC;
    FILE *f = (FILE *)h->stream;
    /* Sparse-style forward seek is represented by explicit zero-filled extension. */
    if (target > h->size) {
        if (host_seek(f, h->size) != 0 || write_all_zero(f, target - h->size) != 0 || fflush(f) != 0) {
            h->poisoned = 1; return N3DS_VFS_E_IO;
        }
        h->size = target;
    }
    if (host_seek(f, target) != 0) { h->poisoned = 1; return N3DS_VFS_E_IO; }
    size_t want = len;
    int injected = v->fault_kind == N3DS_VFS_FAULT_WRITE_SHORT && v->fault_after < (uint64_t)len;
    if (injected) want = (size_t)v->fault_after;
    size_t n = fwrite(buf, 1, want, f);
    int flush_bad = fflush(f) != 0;
    uint64_t advanced = target + (uint64_t)n;
    if (advanced > h->size) h->size = advanced;
    h->pos = advanced; *written = (uint32_t)n;
    if (injected) { h->poisoned = 1; return N3DS_VFS_E_SHORT; }
    if (n != want || flush_bad) { h->poisoned = 1; return n ? N3DS_VFS_E_SHORT : N3DS_VFS_E_IO; }
    return N3DS_VFS_OK;
}
int n3ds_vfs_read(n3ds_vfs_t *v, int fd, void *buf, uint32_t len, uint32_t *got) {
    if (!got || !v) return N3DS_VFS_E_ARG;
    *got = 0;
    if (!buf && len) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    if (fd < 0 || fd >= (int)N3DS_VFS_MAX_HANDLES || !v->handles[fd].used) return N3DS_VFS_E_BADF;
    n3ds_vfs_handle_t *h = &v->handles[fd];
    uint32_t access = h->flags & N3DS_VFS_O_ACCESS_MASK;
    if (access != N3DS_VFS_O_RDONLY && access != N3DS_VFS_O_RDWR) return N3DS_VFS_E_BADF;
    if (len == 0 || h->pos >= h->size) return N3DS_VFS_OK;
    uint64_t remain = h->size - h->pos;
    size_t want = remain < (uint64_t)len ? (size_t)remain : (size_t)len;
    FILE *f = (FILE *)h->stream;
    if (host_seek(f, h->pos) != 0) return N3DS_VFS_E_IO;
    size_t n = fread(buf, 1, want, f);
    if (n < want && ferror(f)) return N3DS_VFS_E_IO;
    h->pos += (uint64_t)n; *got = (uint32_t)n;
    return N3DS_VFS_OK;
}
int n3ds_vfs_seek(n3ds_vfs_t *v, int fd, int64_t offset, int whence, uint64_t *new_pos) {
    if (!v || !new_pos) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    if (fd < 0 || fd >= (int)N3DS_VFS_MAX_HANDLES || !v->handles[fd].used) return N3DS_VFS_E_BADF;
    n3ds_vfs_handle_t *h = &v->handles[fd];
    uint64_t result;
    if (whence == N3DS_VFS_SEEK_SET) {
        if (offset < 0) return N3DS_VFS_E_RANGE;
        result = (uint64_t)offset;
    } else {
        uint64_t base;
        if (whence == N3DS_VFS_SEEK_CUR) base = h->pos;
        else if (whence == N3DS_VFS_SEEK_END) base = h->size;
        else return N3DS_VFS_E_INVAL;
        if (offset >= 0) {
            uint64_t add = (uint64_t)offset;
            if (add > UINT64_MAX - base) return N3DS_VFS_E_RANGE;
            result = base + add;
        } else {
            uint64_t sub = (uint64_t)(-(offset + 1)) + 1u; /* also handles INT64_MIN */
            if (sub > base) return N3DS_VFS_E_RANGE;
            result = base - sub;
        }
    }
    h->pos = result; *new_pos = result; return N3DS_VFS_OK;
}
int n3ds_vfs_close(n3ds_vfs_t *v, int fd) {
    if (!v) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    if (fd < 0 || fd >= (int)N3DS_VFS_MAX_HANDLES || !v->handles[fd].used) return N3DS_VFS_E_BADF;
    n3ds_vfs_handle_t *h = &v->handles[fd];
    FILE *f = (FILE *)h->stream;
    if (!h->writable) {
        int bad = fclose(f) != 0;
        handle_clear(v, fd);
        return bad ? N3DS_VFS_E_IO : N3DS_VFS_OK;
    }
    if (h->poisoned) {
        fclose(f); handle_clear(v, fd); return N3DS_VFS_E_IO;
    }
    if (sync_stream(f) != 0) {
        fclose(f); handle_clear(v, fd); return N3DS_VFS_E_IO;
    }
    if (fclose(f) != 0) { handle_clear(v, fd); return N3DS_VFS_E_IO; }
    char hp[N3DS_VFS_HOST_PATH_MAX];
    int rc = blob_host_path(v, h->blob_id, hp);
    uint32_t crc = 0; uint64_t size = 0;
    if (rc != N3DS_VFS_OK || file_digest(hp, &crc, &size) != 0 || size != h->size) {
        handle_clear(v, fd); return N3DS_VFS_E_IO;
    }
    if (h->is_new) {
        /* Defensive publish check: the mkdir reservation above should make a
         * directory/file collision unreachable through the public API. */
        if (find_file(v, h->path) >= 0 || find_dir(v, h->path) >= 0) { handle_clear(v, fd); return N3DS_VFS_E_EXIST; }
        if (!parent_is_dir(v, h->path)) { handle_clear(v, fd); return N3DS_VFS_E_NOENT; }
        if (v->nfiles >= N3DS_VFS_MAX_FILES) { handle_clear(v, fd); return N3DS_VFS_E_NOSPC; }
        n3ds_vfs_file_slot_t *s = &v->files[v->nfiles++];
        memset(s, 0, sizeof *s); memcpy(s->path, h->path, strlen(h->path) + 1);
        s->blob_id = h->blob_id; s->size = h->size; s->crc32 = crc; s->dirty = 1;
    } else {
        if (h->file_slot < 0 || (uint32_t)h->file_slot >= v->nfiles) { handle_clear(v, fd); return N3DS_VFS_E_STATE; }
        n3ds_vfs_file_slot_t *s = &v->files[h->file_slot];
        if (s->deleted || strcmp(s->path, h->path) != 0) { handle_clear(v, fd); return N3DS_VFS_E_STATE; }
        s->blob_id = h->blob_id; s->size = h->size; s->crc32 = crc; s->dirty = 1;
    }
    handle_clear(v, fd);
    return N3DS_VFS_OK;
}

static int field_string(const unsigned char *r, char out[N3DS_VFS_PATH_MAX]) {
    const unsigned char *z = memchr(r, 0, N3DS_VFS_PATH_MAX);
    if (!z) return -1;
    size_t len = (size_t)(z - r);
    for (size_t i = len + 1; i < N3DS_VFS_PATH_MAX; ++i) if (r[i] != 0) return -1;
    memcpy(out, r, len + 1);
    return len == 0 ? -1 : (int)len;
}
static int manifest_valid(n3ds_vfs_t *v, uint32_t slot) {
    char hp[N3DS_VFS_HOST_PATH_MAX];
    if (manifest_host_path(v, slot, hp) != N3DS_VFS_OK) return -1;
    FILE *f = fopen(hp, "rb");
    if (!f) return errno == ENOENT ? 0 : -1;
    unsigned char *buf = v->scratch;
    size_t n = fread(buf, 1, N3DS_VFS_MANIFEST_BYTES, f);
    int extra = fgetc(f);
    int readerr = ferror(f);
    fclose(f);
    if (readerr || n != N3DS_VFS_MANIFEST_BYTES || extra != EOF) return -1;
    if (memcmp(buf, manifest_magic, 8) != 0 || rd32(buf + 8) != VFS_VERSION || rd32(buf + 12) != 0) return -1;
    if (crc32_data(buf, N3DS_VFS_MANIFEST_BYTES - 4) != rd32(buf + N3DS_VFS_MANIFEST_BYTES - 4)) return -1;
    uint32_t generation = rd32(buf + 16), ndirs = rd32(buf + 20), nfiles = rd32(buf + 24), next = rd32(buf + 28);
    uint64_t capacity = rd64(buf + 32);
    if (generation == 0 || ndirs > N3DS_VFS_MAX_DIRS || nfiles > N3DS_VFS_MAX_FILES || next == 0 || next >= VFS_BLOB_LIMIT ||
        capacity != v->capacity_bytes) return -1;
    for (unsigned i = 0; i < 24; ++i) if (buf[40 + i] != 0) return -1;
    size_t doff = N3DS_VFS_MANIFEST_HEADER_BYTES;
    char norm[N3DS_VFS_PATH_MAX];
    for (uint32_t i = 0; i < ndirs; ++i) {
        const unsigned char *r = buf + doff + (size_t)i * N3DS_VFS_PATH_MAX;
        char raw[N3DS_VFS_PATH_MAX];
        if (field_string(r, raw) < 0) return -1;
        if (n3ds_vfs_normalize_path(raw, norm) != N3DS_VFS_OK || strcmp(raw, norm) != 0) return -1;
        for (uint32_t j = 0; j < i; ++j) {
            char prev[N3DS_VFS_PATH_MAX];
            if (field_string(buf + doff + (size_t)j * N3DS_VFS_PATH_MAX, prev) > 0 && strcmp(raw, prev) == 0) return -1;
        }
        /* Parent must be another serialized directory (implicit root for depth1). */
        if (strchr(raw, '/')) {
            int found = 0;
            for (uint32_t j = 0; j < ndirs; ++j) {
                size_t plen = (size_t)(strrchr(raw, '/') - raw);
                char prev[N3DS_VFS_PATH_MAX];
                if (field_string(buf + doff + (size_t)j * N3DS_VFS_PATH_MAX, prev) > 0 &&
                    strlen(prev) == plen && memcmp(prev, raw, plen) == 0) { found = 1; break; }
            }
            if (!found) return -1;
        }
    }
    size_t foff = doff + (size_t)N3DS_VFS_MAX_DIRS * N3DS_VFS_PATH_MAX;
    for (uint32_t i = 0; i < nfiles; ++i) {
        const unsigned char *r = buf + foff + (size_t)i * N3DS_VFS_MANIFEST_RECORD_BYTES;
        char raw[N3DS_VFS_PATH_MAX];
        if (field_string(r, raw) < 0) return -1;
        if (n3ds_vfs_normalize_path(raw, norm) != N3DS_VFS_OK || strcmp(raw, norm) != 0) return -1;
        uint32_t blob = rd32(r + 128), flags = rd32(r + 132);
        uint64_t size = rd64(r + 136);
        uint32_t crc = rd32(r + 144);
        if (blob == 0 || blob >= next || flags != 0 || size > capacity || r[149] || r[150] || r[151]) return -1;
        if (r[148] != 0) return -1;
        for (uint32_t j = 0; j < ndirs; ++j) {
            char prev[N3DS_VFS_PATH_MAX];
            if (field_string(buf + doff + (size_t)j * N3DS_VFS_PATH_MAX, prev) > 0 && strcmp(raw, prev) == 0) return -1;
        }
        for (uint32_t j = 0; j < i; ++j) {
            char prev[N3DS_VFS_PATH_MAX];
            if (field_string(buf + foff + (size_t)j * N3DS_VFS_MANIFEST_RECORD_BYTES, prev) > 0 && strcmp(raw, prev) == 0) return -1;
        }
        if (strchr(raw, '/')) {
            const char *slash = strrchr(raw, '/');
            size_t plen = (size_t)(slash - raw); int found = 0;
            for (uint32_t j = 0; j < ndirs; ++j) {
                char prev[N3DS_VFS_PATH_MAX];
                if (field_string(buf + doff + (size_t)j * N3DS_VFS_PATH_MAX, prev) > 0 &&
                    strlen(prev) == plen && memcmp(prev, raw, plen) == 0) { found = 1; break; }
            }
            if (!found) return -1;
        }
        char bp[N3DS_VFS_HOST_PATH_MAX];
        if (blob_host_path(v, blob, bp) != N3DS_VFS_OK) return -1;
        uint32_t actual_crc = 0; uint64_t actual_size = 0;
        if (file_digest(bp, &actual_crc, &actual_size) != 0 || actual_size != size || actual_crc != crc) return -1;
    }
    return 1;
}
static void manifest_encode(n3ds_vfs_t *v) {
    unsigned char *buf = v->scratch;
    memset(buf, 0, N3DS_VFS_MANIFEST_BYTES);
    memcpy(buf, manifest_magic, 8);
    uint32_t nl = 0, nf = 0;
    for (uint32_t i = 0; i < v->nfiles; ++i) if (!v->files[i].deleted) ++nf;
    nl = v->ndirs;
    wr32(buf + 8, VFS_VERSION); wr32(buf + 16, v->generation + 1u); wr32(buf + 20, nl); wr32(buf + 24, nf);
    wr32(buf + 28, v->next_blob); wr64(buf + 32, v->capacity_bytes);
    size_t doff = N3DS_VFS_MANIFEST_HEADER_BYTES;
    for (uint32_t i = 0; i < nl; ++i) memcpy(buf + doff + (size_t)i * N3DS_VFS_PATH_MAX, v->dirs[i].path, strlen(v->dirs[i].path) + 1);
    size_t foff = doff + (size_t)N3DS_VFS_MAX_DIRS * N3DS_VFS_PATH_MAX;
    uint32_t k = 0;
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        if (v->files[i].deleted) continue;
        unsigned char *r = buf + foff + (size_t)k++ * N3DS_VFS_MANIFEST_RECORD_BYTES;
        memcpy(r, v->files[i].path, strlen(v->files[i].path) + 1);
        wr32(r + 128, v->files[i].blob_id); wr32(r + 132, v->files[i].flags);
        wr64(r + 136, v->files[i].size); wr32(r + 144, v->files[i].crc32);
    }
    wr32(buf + N3DS_VFS_MANIFEST_BYTES - 4, crc32_data(buf, N3DS_VFS_MANIFEST_BYTES - 4));
}
static void manifest_decode(n3ds_vfs_t *v) {
    unsigned char *buf = v->scratch;
    uint32_t ndirs = rd32(buf + 20), nfiles = rd32(buf + 24);
    v->generation = rd32(buf + 16); v->next_blob = rd32(buf + 28);
    v->ndirs = ndirs; v->nfiles = nfiles;
    size_t doff = N3DS_VFS_MANIFEST_HEADER_BYTES;
    for (uint32_t i = 0; i < ndirs; ++i) {
        memcpy(v->dirs[i].path, buf + doff + (size_t)i * N3DS_VFS_PATH_MAX, N3DS_VFS_PATH_MAX);
        v->dirs[i].committed = 1;
    }
    size_t foff = doff + (size_t)N3DS_VFS_MAX_DIRS * N3DS_VFS_PATH_MAX;
    for (uint32_t i = 0; i < nfiles; ++i) {
        const unsigned char *r = buf + foff + (size_t)i * N3DS_VFS_MANIFEST_RECORD_BYTES;
        memcpy(v->files[i].path, r, N3DS_VFS_PATH_MAX);
        v->files[i].blob_id = rd32(r + 128); v->files[i].flags = rd32(r + 132);
        v->files[i].size = rd64(r + 136); v->files[i].crc32 = rd32(r + 144);
        v->files[i].dirty = 0; v->files[i].deleted = 0;
    }
}
static int root_copy(const char *root, char dst[N3DS_VFS_HOST_PATH_MAX]) {
    if (!root || !dst) return N3DS_VFS_E_ARG;
    size_t n = 0;
    while (root[n]) {
        unsigned char c = (unsigned char)root[n];
        if (n >= N3DS_VFS_HOST_PATH_MAX - 1) return N3DS_VFS_E_NAMETOOLONG;
        if (c < 0x20 || c == 0x7f) return N3DS_VFS_E_INVAL;
        ++n;
    }
    if (n == 0) return N3DS_VFS_E_ARG;
    memcpy(dst, root, n + 1);
    return N3DS_VFS_OK;
}
int n3ds_vfs_init(n3ds_vfs_t *v, const char *private_root, uint64_t capacity_bytes) {
    if (!v || !private_root) return N3DS_VFS_E_ARG;
    char root[N3DS_VFS_HOST_PATH_MAX];
    int rc = root_copy(private_root, root);
    if (rc != N3DS_VFS_OK) { memset(v, 0, sizeof *v); return rc; }
    if (capacity_bytes == 0 || capacity_bytes > N3DS_VFS_MAX_CAPACITY_BYTES) { memset(v, 0, sizeof *v); return N3DS_VFS_E_RANGE; }
    memset(v, 0, sizeof *v);
    memcpy(v->root, root, strlen(root) + 1); v->capacity_bytes = capacity_bytes; v->write_handle = -1; v->active_slot = VFS_NO_SLOT;
    int a = manifest_valid(v, 0);
    int b = manifest_valid(v, 1);
    int chosen = -1, state = 0;
    if (a == 1 && b == 1) {
        uint32_t ga = rd32(v->scratch + 16); /* scratch currently slot1 */
        uint32_t gb = ga;
        (void)ga; (void)gb;
        /* Read generation of each slot cheaply from header with bounded fread. */
        uint32_t gens[2] = {0,0};
        for (uint32_t s = 0; s < 2; ++s) {
            char hp[N3DS_VFS_HOST_PATH_MAX]; unsigned char hdr[20];
            manifest_host_path(v, s, hp);
            FILE *hf = fopen(hp, "rb");
            if (hf) { if (fread(hdr, 1, 20, hf) == 20) gens[s] = rd32(hdr + 16); fclose(hf); }
        }
        chosen = gens[0] >= gens[1] ? 0 : 1; state = 11;
    } else if (a == 1) { chosen = 0; state = b == -1 ? 1 : 10; }
    else if (b == 1) { chosen = 1; state = a == -1 ? 1 : 10; }
    else if (a == 0 && b == 0) { state = 0; }
    else { memset(v, 0, sizeof *v); return N3DS_VFS_E_CORRUPT; }
    if (chosen < 0) {
        v->magic = VFS_MAGIC; v->ready = 1; v->generation = 0; v->active_slot = VFS_NO_SLOT;
        v->next_blob = 1; v->write_handle = -1; v->recovered_previous = 0;
        return N3DS_VFS_OK;
    }
    char hp[N3DS_VFS_HOST_PATH_MAX]; manifest_host_path(v, (uint32_t)chosen, hp);
    FILE *f = fopen(hp, "rb");
    if (!f || fread(v->scratch, 1, N3DS_VFS_MANIFEST_BYTES, f) != N3DS_VFS_MANIFEST_BYTES) { if (f) fclose(f); memset(v, 0, sizeof *v); return N3DS_VFS_E_IO; }
    fclose(f);
    manifest_decode(v);
    v->active_slot = (uint32_t)chosen; v->recovered_previous = state == 1 ? 1u : 0u;
    v->ready = 1; v->magic = VFS_MAGIC; v->write_handle = -1;
    return N3DS_VFS_OK;
}
int n3ds_vfs_abort(n3ds_vfs_t *v) {
    if (!v) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    char root[N3DS_VFS_HOST_PATH_MAX]; uint64_t cap = v->capacity_bytes;
    memcpy(root, v->root, strlen(v->root) + 1);
    for (uint32_t i = 0; i < N3DS_VFS_MAX_HANDLES; ++i)
        if (v->handles[i].used && v->handles[i].stream) fclose((FILE *)v->handles[i].stream);
    return n3ds_vfs_init(v, root, cap);
}
/* Preflight the complete live working namespace before commit is allowed to
 * open/write a manifest slot. The on-disk manifest checker remains the final
 * gate; this in-memory check prevents a bad working graph from replacing the
 * only valid fresh-root slot in the first place. */
static int working_namespace_valid(const n3ds_vfs_t *v) {
    char norm[N3DS_VFS_PATH_MAX];
    if (!v || v->ndirs > N3DS_VFS_MAX_DIRS || v->nfiles > N3DS_VFS_MAX_FILES ||
        v->next_blob == 0 || v->next_blob >= VFS_BLOB_LIMIT) return 0;
    for (uint32_t i = 0; i < v->ndirs; ++i) {
        const char *path = v->dirs[i].path;
        if (n3ds_vfs_normalize_path(path, norm) != N3DS_VFS_OK || strcmp(path, norm) != 0) return 0;
        for (uint32_t j = 0; j < i; ++j) if (strcmp(path, v->dirs[j].path) == 0) return 0;
        if (strchr(path, '/')) {
            size_t plen = (size_t)(strrchr(path, '/') - path);
            int found = 0;
            for (uint32_t j = 0; j < v->ndirs; ++j) {
                if (j != i && strlen(v->dirs[j].path) == plen && memcmp(v->dirs[j].path, path, plen) == 0) { found = 1; break; }
            }
            if (!found) return 0;
        }
    }
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        const n3ds_vfs_file_slot_t *s = &v->files[i];
        if (s->deleted) continue;
        const char *path = s->path;
        if (n3ds_vfs_normalize_path(path, norm) != N3DS_VFS_OK || strcmp(path, norm) != 0) return 0;
        for (uint32_t j = 0; j < v->ndirs; ++j) if (strcmp(path, v->dirs[j].path) == 0) return 0;
        for (uint32_t j = 0; j < i; ++j) if (!v->files[j].deleted && strcmp(path, v->files[j].path) == 0) return 0;
        if (strchr(path, '/')) {
            size_t plen = (size_t)(strrchr(path, '/') - path);
            int found = 0;
            for (uint32_t j = 0; j < v->ndirs; ++j) {
                if (strlen(v->dirs[j].path) == plen && memcmp(v->dirs[j].path, path, plen) == 0) { found = 1; break; }
            }
            if (!found) return 0;
        }
        if (s->blob_id == 0 || s->blob_id >= v->next_blob || s->flags != 0 || s->size > v->capacity_bytes) return 0;
    }
    return 1;
}
int n3ds_vfs_commit(n3ds_vfs_t *v) {
    if (!v) return N3DS_VFS_E_ARG;
    if (!vfs_valid(v)) return N3DS_VFS_E_STATE;
    if (v->write_handle >= 0) return N3DS_VFS_E_BUSY;
    for (uint32_t i = 0; i < N3DS_VFS_MAX_HANDLES; ++i) if (v->handles[i].used) return N3DS_VFS_E_BUSY;
    uint64_t used = 0;
    int rc = working_files_used(v, &used);
    if (rc != N3DS_VFS_OK) return rc;
    if (used > v->capacity_bytes) return N3DS_VFS_E_NOSPC;
    /* Namespace validation is side-effect free: on failure no manifest slot is
     * touched, the object stays live, and the caller may abort to roll back. */
    if (!working_namespace_valid(v)) return N3DS_VFS_E_STATE;
    int dirty = 0;
    for (uint32_t i = 0; i < v->ndirs; ++i) if (!v->dirs[i].committed) dirty = 1;
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        if (v->files[i].dirty || v->files[i].deleted) dirty = 1;
        if (v->files[i].deleted) continue;
        if (!parent_is_dir(v, v->files[i].path)) return N3DS_VFS_E_STATE;
        char hp[N3DS_VFS_HOST_PATH_MAX];
        rc = blob_host_path(v, v->files[i].blob_id, hp);
        uint32_t crc = 0; uint64_t size = 0;
        if (rc != N3DS_VFS_OK || file_digest(hp, &crc, &size) != 0) return N3DS_VFS_E_IO;
        if (size != v->files[i].size || crc != v->files[i].crc32) return N3DS_VFS_E_CORRUPT;
    }
    if (!dirty) return N3DS_VFS_OK;
    char root[N3DS_VFS_HOST_PATH_MAX]; memcpy(root, v->root, strlen(v->root) + 1);
    if (v->fault_kind == N3DS_VFS_FAULT_COMMIT_EARLY) return n3ds_vfs_abort(v) == N3DS_VFS_OK ? N3DS_VFS_E_FAULT : N3DS_VFS_E_IO;
    if (v->generation == 0xffffffffu) return N3DS_VFS_E_RANGE;
    uint32_t target = v->generation == 0 ? 0u : (v->active_slot ^ 1u);
    uint32_t newgen = v->generation + 1u;
    manifest_encode(v);
    char hp[N3DS_VFS_HOST_PATH_MAX];
    rc = manifest_host_path(v, target, hp);
    if (rc != N3DS_VFS_OK) return rc;
    FILE *f = fopen(hp, "wb");
    if (!f) return n3ds_vfs_abort(v) == N3DS_VFS_OK ? N3DS_VFS_E_IO : N3DS_VFS_E_STATE;
    int injected = v->fault_kind == N3DS_VFS_FAULT_COMMIT_SHORT && v->fault_after < N3DS_VFS_MANIFEST_BYTES;
    size_t want = injected ? (size_t)v->fault_after : N3DS_VFS_MANIFEST_BYTES;
    size_t wrote = fwrite(v->scratch, 1, want, f);
    int good = wrote == want && (!injected);
    if (good && (fflush(f) != 0 || sync_stream(f) != 0)) good = 0;
    if (fclose(f) != 0) good = 0;
    if (!good) {
        /* Injected interruption leaves target partial/invalid; live old slot is intact. */
        int ar = n3ds_vfs_abort(v);
        return ar == N3DS_VFS_OK ? (injected ? N3DS_VFS_E_FAULT : N3DS_VFS_E_IO) : N3DS_VFS_E_STATE;
    }
    /* Verify full CRC and referenced blobs before declaring publication. */
    if (manifest_valid(v, target) != 1) {
        int ar = n3ds_vfs_abort(v);
        return ar == N3DS_VFS_OK ? N3DS_VFS_E_CORRUPT : N3DS_VFS_E_STATE;
    }
    /* Commit is durable: compact tombstones and clear working dirty bits. */
    uint32_t out = 0;
    for (uint32_t i = 0; i < v->nfiles; ++i) {
        if (v->files[i].deleted) continue;
        if (out != i) v->files[out] = v->files[i];
        v->files[out].dirty = 0; v->files[out].deleted = 0; ++out;
    }
    v->nfiles = out;
    for (uint32_t i = 0; i < v->ndirs; ++i) { v->dirs[i].committed = 1; }
    v->generation = newgen; v->active_slot = target; v->recovered_previous = 0; v->fault_kind = 0; v->fault_after = 0;
    (void)root;
    return N3DS_VFS_OK;
}
