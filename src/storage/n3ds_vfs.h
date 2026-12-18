/*
 * n3ds_vfs - bounded, quota-backed Documents VFS for the local New3DS
 * compatibility machine, extending phase4/platform's virtual-SD accounting.
 *
 * Guest paths are canonical relative names below one independent Documents
 * root. Host filenames under the private root are numeric blob slots and two
 * checksummed manifest slots; guest names never become host path components.
 * No host user directory is searched and no host path is returned to a guest.
 *
 * Persistence model (single writer, no threads):
 *   open(write) -> private staging blob; read/write/seek operate on it
 *   close(writable) -> finalize working dirty file (not yet published)
 *   commit -> durable staging blob + CRC, write inactive manifest slot with
 *             generation+1 and CRC; old manifest and its blobs stay untouched
 *   reopen/abort -> roll back dirty working changes; init selects highest
 *             valid manifest, falling back to the other valid older slot.
 * An unpublished O_CREAT writer reserves its guest name: mkdir of that name
 * fails E_EXIST until the writer is closed or aborted. Closing a new writer
 * publishes its working file into the namespace; commit then makes the
 * manifest durable. A failed/short write poisons that handle; close returns
 * error and does not publish it. At most one writable handle is permitted;
 * read-only handles may be multiple. commit requires all handles closed.
 * Bounded fixed storage:
 * no malloc, no host directory scan, no network, no threading primitives.
 */
#ifndef N3DS_VFS_H
#define N3DS_VFS_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define N3DS_VFS_PATH_MAX 128
#define N3DS_VFS_MAX_DIRS 64
#define N3DS_VFS_MAX_FILES 128
#define N3DS_VFS_MAX_HANDLES 32
#define N3DS_VFS_HOST_PATH_MAX 512
#define N3DS_VFS_MANIFEST_SLOTS 2
#define N3DS_VFS_MANIFEST_RECORD_BYTES 152
#define N3DS_VFS_MANIFEST_HEADER_BYTES 64
#define N3DS_VFS_MANIFEST_BYTES (64u + N3DS_VFS_MAX_DIRS * N3DS_VFS_PATH_MAX + N3DS_VFS_MAX_FILES * N3DS_VFS_MANIFEST_RECORD_BYTES + 4u)
#define N3DS_VFS_DOCUMENTS_PATH "vsd:/Documents"
#define N3DS_VFS_DEFAULT_CAPACITY_BYTES (256ull << 20)
#define N3DS_VFS_MAX_CAPACITY_BYTES (1ull << 59)
#define N3DS_VFS_GET_DEVICE_FREE_SPACE_PC 0x003ba6fcu

enum n3ds_vfs_status {
    N3DS_VFS_OK = 0,
    N3DS_VFS_NOT_HANDLED = 0,
    N3DS_VFS_HANDLED = 1,
    N3DS_VFS_E_ARG = -1,
    N3DS_VFS_E_STATE = -2,
    N3DS_VFS_E_RANGE = -3,
    N3DS_VFS_E_NOSPC = -4,
    N3DS_VFS_E_NOENT = -5,
    N3DS_VFS_E_EXIST = -6,
    N3DS_VFS_E_ISDIR = -7,
    N3DS_VFS_E_NOTDIR = -8,
    N3DS_VFS_E_INVAL = -9,
    N3DS_VFS_E_BUSY = -10,
    N3DS_VFS_E_BADF = -11,
    N3DS_VFS_E_IO = -12,
    N3DS_VFS_E_ROFS = -13,
    N3DS_VFS_E_CORRUPT = -14,
    N3DS_VFS_E_FAULT = -15,
    N3DS_VFS_E_NAMETOOLONG = -16,
    N3DS_VFS_E_SHORT = -17
};

enum n3ds_vfs_open_flags {
    N3DS_VFS_O_RDONLY = 1, N3DS_VFS_O_WRONLY = 2, N3DS_VFS_O_RDWR = 3,
    N3DS_VFS_O_ACCESS_MASK = 3, N3DS_VFS_O_CREAT = 4, N3DS_VFS_O_TRUNC = 8,
    N3DS_VFS_O_APPEND = 16
};
enum n3ds_vfs_whence { N3DS_VFS_SEEK_SET = 0, N3DS_VFS_SEEK_CUR = 1, N3DS_VFS_SEEK_END = 2 };
enum n3ds_vfs_kind { N3DS_VFS_KIND_FILE = 1, N3DS_VFS_KIND_DIR = 2 };
enum n3ds_vfs_fault {
    N3DS_VFS_FAULT_NONE = 0,
    N3DS_VFS_FAULT_WRITE_SHORT = 1,     /* write fault_after bytes, then poison handle */
    N3DS_VFS_FAULT_COMMIT_EARLY = 2,    /* stop before inactive manifest is opened */
    N3DS_VFS_FAULT_COMMIT_SHORT = 3,    /* leave inactive manifest truncated to fault_after */
    N3DS_VFS_FAULT_COPY_SHORT = 4       /* truncate staging copy of an existing file */
};

typedef struct n3ds_vfs_dir_slot {
    char path[N3DS_VFS_PATH_MAX];
    uint8_t committed; /* 0 = created in current uncommitted transaction */
    uint8_t reserved[3];
} n3ds_vfs_dir_slot_t;

typedef struct n3ds_vfs_file_slot {
    char path[N3DS_VFS_PATH_MAX];
    uint32_t blob_id;
    uint32_t flags;
    uint64_t size;
    uint32_t crc32;
    uint8_t dirty;   /* working metadata differs from active manifest */
    uint8_t deleted; /* tombstone in working namespace; omitted at commit */
    uint8_t reserved[2];
} n3ds_vfs_file_slot_t;

typedef struct n3ds_vfs_handle {
    void *stream; /* private FILE*, valid only while used */
    uint64_t pos;
    uint64_t size;
    uint64_t base_size;
    uint32_t blob_id;
    int32_t file_slot; /* -1 for a not-yet-published O_CREAT file */
    uint32_t flags;
    uint8_t used, writable, is_new, poisoned;
    uint8_t reserved[3];
    char path[N3DS_VFS_PATH_MAX];
} n3ds_vfs_handle_t;

typedef struct n3ds_vfs {
    uint64_t magic;
    uint64_t capacity_bytes;
    uint32_t ready;
    uint32_t generation;         /* active manifest generation, 0 = fresh */
    uint32_t active_slot;        /* 0/1, or 0xffffffff for fresh root */
    uint32_t next_blob;          /* monotonically allocated blob id */
    uint32_t recovered_previous; /* init used valid older slot as fallback */
    uint32_t ndirs;
    uint32_t nfiles;
    int32_t write_handle;        /* handle index or -1 */
    uint32_t fault_kind;
    uint64_t fault_after;
    char root[N3DS_VFS_HOST_PATH_MAX]; /* caller-owned private host root */
    n3ds_vfs_dir_slot_t dirs[N3DS_VFS_MAX_DIRS];
    n3ds_vfs_file_slot_t files[N3DS_VFS_MAX_FILES];
    n3ds_vfs_handle_t handles[N3DS_VFS_MAX_HANDLES];
    uint8_t scratch[N3DS_VFS_MANIFEST_BYTES]; /* reusable serialization buffer */
} n3ds_vfs_t;

typedef struct n3ds_vfs_space_info {
    uint64_t capacity_bytes;
    uint64_t used_bytes; /* effective: working files + growth reserved by open writer */
    uint64_t free_bytes;
    uint64_t free_mib;   /* free_bytes >> 20, integer floor */
} n3ds_vfs_space_info_t;

typedef struct n3ds_vfs_attributes {
    const char *virtual_path; /* constant N3DS_VFS_DOCUMENTS_PATH, never host root */
    uint32_t exists;
    uint32_t is_directory;
    uint64_t total_bytes;
    uint64_t used_bytes;
    uint64_t free_bytes; /* raw 64-bit NSNumber-style value, NOT shifted */
} n3ds_vfs_attributes_t;

typedef struct n3ds_vfs_stat {
    uint32_t kind;
    uint32_t is_committed;
    uint32_t is_dirty;
    uint64_t size;
    uint32_t crc32;
} n3ds_vfs_stat_t;

typedef struct n3ds_vfs_dirent {
    char name[N3DS_VFS_PATH_MAX];
    uint32_t kind;
    uint32_t is_committed;
    uint64_t size;
} n3ds_vfs_dirent_t;

const char *n3ds_vfs_status_name(int status);
/* Initialize a caller-owned state from private root + fixed logical capacity.
 * No host volume size is queried. Existing valid manifests must have the same
 * capacity; two corrupt existing manifest slots fail E_CORRUPT without write. */
int n3ds_vfs_init(n3ds_vfs_t *vfs, const char *private_root, uint64_t capacity_bytes);
/* Close handles, discard uncommitted working changes, reload active manifest. */
int n3ds_vfs_abort(n3ds_vfs_t *vfs);
/* Release streams only; committed disk state is untouched. */
int n3ds_vfs_detach(n3ds_vfs_t *vfs);
void n3ds_vfs_set_fault(n3ds_vfs_t *vfs, uint32_t kind, uint64_t after);

int n3ds_vfs_space_query(const n3ds_vfs_t *vfs, n3ds_vfs_space_info_t *out);
int n3ds_vfs_documents_attributes(const n3ds_vfs_t *vfs, n3ds_vfs_attributes_t *out);
uint64_t n3ds_vfs_bytes_to_mib(uint64_t bytes);
uint64_t n3ds_vfs_get_device_free_mib(const n3ds_vfs_t *vfs);
/* Minimal immediately hookable leaf: ARM PC0x003ba6fc, result r0:r1=freeMiB. */
int n3ds_vfs_try_device_free_space(n3ds_vfs_t *vfs, uint32_t pc, uint32_t cpsr, uint32_t regs[16]);

/* Normalized relative virtual path utilities. */
int n3ds_vfs_normalize_path(const char *input, char out[N3DS_VFS_PATH_MAX]);
int n3ds_vfs_mkdir(n3ds_vfs_t *vfs, const char *path);
int n3ds_vfs_unlink(n3ds_vfs_t *vfs, const char *path);
int n3ds_vfs_stat(n3ds_vfs_t *vfs, const char *path, n3ds_vfs_stat_t *out);
/* Stateless bounded listing. total receives all matching children; out[0..min(cap,total)) are filled. */
int n3ds_vfs_listdir(n3ds_vfs_t *vfs, const char *dir_path, n3ds_vfs_dirent_t *out, uint32_t cap, uint32_t *total);

int n3ds_vfs_open(n3ds_vfs_t *vfs, const char *path, uint32_t flags, int *fd);
int n3ds_vfs_read(n3ds_vfs_t *vfs, int fd, void *buf, uint32_t len, uint32_t *got);
int n3ds_vfs_write(n3ds_vfs_t *vfs, int fd, const void *buf, uint32_t len, uint32_t *written);
int n3ds_vfs_seek(n3ds_vfs_t *vfs, int fd, int64_t offset, int whence, uint64_t *new_pos);
int n3ds_vfs_close(n3ds_vfs_t *vfs, int fd);
/* Publish all dirty working state atomically by manifest ping-pong. */
int n3ds_vfs_commit(n3ds_vfs_t *vfs);

#ifdef __cplusplus
}
#endif
#endif
