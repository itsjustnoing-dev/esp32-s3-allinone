// "/code": a read-only drive with the source code of all the programs (packed in codepack.bin,
// made by make_codepack.py at build time). The File Explorer can browse and open it like any folder.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "esp_vfs.h"
#include "esp_heap_caps.h"
#include "miniz.h"

#include "esp_partition.h"
// The pack lives in its own flash slot (the old "launcher" slot, unused since DOOM starts by itself),
// so it doesn't take space from this program. allinone.ps1 "flash ... station" writes it there.
static const uint8_t *pack_start, *pack_end;

typedef struct { const char *path; int plen; uint32_t off, size, csize; } pent_t;
static pent_t *ents;
static int count;

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// ---------------------------------------------------------------- files

#define MAXFD 4
typedef struct { bool used; uint8_t *data; uint32_t size, pos; } ofile_t;
static ofile_t fds[MAXFD];

static int find(const char *path)
{
    while (*path == '/') path++;
    for (int i = 0; i < count; i++)
        if ((int)strlen(path) == ents[i].plen && !memcmp(path, ents[i].path, ents[i].plen)) return i;
    return -1;
}

// a folder exists if some file path starts with "folder/"
static bool is_dir(const char *path)
{
    while (*path == '/') path++;
    int l = strlen(path);
    if (l == 0) return true;
    for (int i = 0; i < count; i++)
        if (ents[i].plen > l && !memcmp(ents[i].path, path, l) && ents[i].path[l] == '/') return true;
    return false;
}

static int v_open(const char *path, int flags, int mode)
{
    if ((flags & O_ACCMODE) != O_RDONLY) { errno = EROFS; return -1; }
    int e = find(path);
    if (e < 0) { errno = ENOENT; return -1; }
    int fd = 0;
    while (fd < MAXFD && fds[fd].used) fd++;
    if (fd == MAXFD) { errno = ENFILE; return -1; }
    uint8_t *out = heap_caps_malloc(ents[e].size + 1, MALLOC_CAP_SPIRAM);
    tinfl_decompressor *d = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    if (!out || !d) { free(out); free(d); errno = ENOMEM; return -1; }
    tinfl_init(d);
    size_t in_len = ents[e].csize, out_len = ents[e].size;
    tinfl_status st = tinfl_decompress(d, pack_start + ents[e].off, &in_len, out, out, &out_len,
                                       TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(d);
    if (st < 0) { free(out); errno = EIO; return -1; }
    fds[fd] = (ofile_t){true, out, (uint32_t)out_len, 0};
    return fd;
}

static ssize_t v_read(int fd, void *dst, size_t n)
{
    if (fd < 0 || fd >= MAXFD || !fds[fd].used) { errno = EBADF; return -1; }
    ofile_t *f = &fds[fd];
    if (n > f->size - f->pos) n = f->size - f->pos;
    memcpy(dst, f->data + f->pos, n);
    f->pos += n;
    return n;
}

static int v_close(int fd)
{
    if (fd < 0 || fd >= MAXFD || !fds[fd].used) { errno = EBADF; return -1; }
    free(fds[fd].data);
    fds[fd].used = false;
    return 0;
}

static off_t v_lseek(int fd, off_t off, int whence)
{
    if (fd < 0 || fd >= MAXFD || !fds[fd].used) { errno = EBADF; return -1; }
    ofile_t *f = &fds[fd];
    off_t p = whence == SEEK_SET ? off : whence == SEEK_CUR ? (off_t)f->pos + off : (off_t)f->size + off;
    if (p < 0) { errno = EINVAL; return -1; }
    f->pos = p > (off_t)f->size ? f->size : p;
    return f->pos;
}

static int v_fstat(int fd, struct stat *st)
{
    if (fd < 0 || fd >= MAXFD || !fds[fd].used) { errno = EBADF; return -1; }
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0444;
    st->st_size = fds[fd].size;
    return 0;
}

static int v_stat(const char *path, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    int e = find(path);
    if (e >= 0) { st->st_mode = S_IFREG | 0444; st->st_size = ents[e].size; return 0; }
    if (is_dir(path)) { st->st_mode = S_IFDIR | 0555; return 0; }
    errno = ENOENT;
    return -1;
}

// ---------------------------------------------------------------- folders

typedef struct {
    DIR dir;                 // must be first
    char prefix[128];
    int plen, next;
    char seen[24][64];       // sub-folders already returned
    int nseen;
    struct dirent de;
} vdir_t;

static DIR *v_opendir(const char *name)
{
    if (!is_dir(name)) { errno = ENOENT; return NULL; }
    vdir_t *d = calloc(1, sizeof(vdir_t));
    if (!d) { errno = ENOMEM; return NULL; }
    while (*name == '/') name++;
    snprintf(d->prefix, sizeof(d->prefix), "%s%s", name, *name ? "/" : "");
    d->plen = strlen(d->prefix);
    return &d->dir;
}

static struct dirent *v_readdir(DIR *pdir)
{
    vdir_t *d = (vdir_t *)pdir;
    while (d->next < count)
    {
        pent_t *e = &ents[d->next++];
        if (e->plen <= d->plen || memcmp(e->path, d->prefix, d->plen)) continue;
        const char *rest = e->path + d->plen;
        int rl = e->plen - d->plen;
        const char *slash = memchr(rest, '/', rl);
        int nl = slash ? slash - rest : rl;
        if (nl <= 0 || nl >= (int)sizeof(d->de.d_name)) continue;
        if (slash)
        {
            bool dup = false;
            for (int i = 0; i < d->nseen; i++)
                if ((int)strlen(d->seen[i]) == nl && !memcmp(d->seen[i], rest, nl)) dup = true;
            if (dup || nl >= 64) continue;
            if (d->nseen < 24) { memcpy(d->seen[d->nseen], rest, nl); d->seen[d->nseen][nl] = 0; d->nseen++; }
        }
        memcpy(d->de.d_name, rest, nl);
        d->de.d_name[nl] = 0;
        d->de.d_type = slash ? DT_DIR : DT_REG;
        d->de.d_ino = d->next;
        return &d->de;
    }
    return NULL;
}

static int v_closedir(DIR *pdir)
{
    free(pdir);
    return 0;
}

bool code_mount(void)
{
    if (!pack_start)
    {
        const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "launcher");
        const void *m;
        esp_partition_mmap_handle_t mh;
        if (!part || esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &m, &mh) != ESP_OK) return false;
        pack_start = m;
        pack_end = pack_start + part->size;
    }
    const uint8_t *p = pack_start;
    if (pack_end - pack_start < 8 || memcmp(p, "CPK1", 4)) return false;
    count = rd32(p + 4);
    ents = heap_caps_calloc(count, sizeof(pent_t), MALLOC_CAP_SPIRAM);
    if (!ents) return false;
    p += 8;
    for (int i = 0; i < count; i++)
    {
        int l = p[0] | p[1] << 8;
        ents[i].path = (const char *)p + 2;
        ents[i].plen = l;
        p += 2 + l;
        ents[i].off = rd32(p);
        ents[i].size = rd32(p + 4);
        ents[i].csize = rd32(p + 8);
        p += 12;
    }
    esp_vfs_t vfs = {
        .flags = ESP_VFS_FLAG_DEFAULT,
        .open = v_open, .read = v_read, .close = v_close, .lseek = v_lseek,
        .fstat = v_fstat, .stat = v_stat,
        .opendir = v_opendir, .readdir = v_readdir, .closedir = v_closedir,
    };
    return esp_vfs_register("/code", &vfs, NULL) == ESP_OK;
}

int code_file_count(void) { return count; }
