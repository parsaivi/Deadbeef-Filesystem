/*
 * deadbeef_fs_module.c - Linux Kernel Module for Deadbeef Filesystem
 *
 * Full read/write implementation matching filesystem.c on-disk format.
 * Supports: create, unlink, mkdir, rmdir, rename, read, write, chmod, chown, truncate
 *
 * On-disk layout (sequential from offset 0):
 *   SuperBlock | FileEntry[100] | User[50] | Group[50] | ... | Bitmap @ block 10 | Data @ block 11+
 *
 * Compatibility: Linux 6.0+
 */

#include <linux/module.h>
#include <linux/version.h>
#include <linux/fs.h>
#include <linux/fs_context.h>
#include <linux/slab.h>
#include <linux/buffer_head.h>
#include <linux/time.h>
#include <linux/statfs.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OS Project");
MODULE_DESCRIPTION("Deadbeef Filesystem - Full Read/Write LKM");
MODULE_VERSION("3.0");

/* ==================== Constants ==================== */
#define DEADBEEF_MAGIC       0xDEADBEEF
#define DEADBEEF_BLOCK_SIZE  4096
#define MAX_FILENAME         32
#define MAX_FILES            100
#define MAX_USERS            50
#define MAX_GROUPS           50
#define MAX_DIR_ENTRIES      64
#define MAX_GROUPS_PER_USER  10
#define MAX_USERNAME         32
#define MAX_GROUPNAME        32
#define FILE_TYPE_REGULAR    1
#define FILE_TYPE_DIRECTORY  2
#define TOTAL_BLOCKS         (128 * 1024 * 1024 / DEADBEEF_BLOCK_SIZE)
#define BITMAP_SIZE          (TOTAL_BLOCKS / 8)
#define BITMAP_BLOCK         10
#define DATA_START_BLOCK     11

/* ==================== On-disk structures (match filesystem.h) ==================== */

typedef struct {
    uint32_t magic;
    int32_t  version;
    int32_t  file_count;
    int32_t  total_blocks;
    int32_t  used_blocks;
    int32_t  first_free_block;
} __packed DskSuperBlock;

typedef struct {
    char     name[MAX_FILENAME];
    int32_t  size;
    int32_t  start_block;
    int32_t  block_count;
    uint32_t permissions;
    int32_t  owner_uid;
    int32_t  group_gid;
    int64_t  create_time;
    int64_t  modify_time;
    int32_t  is_used;
    int32_t  file_type;
    int32_t  parent_idx;
    int32_t  children[MAX_DIR_ENTRIES];
    int32_t  child_count;
} __packed DskFileEntry;

typedef struct {
    int32_t uid;
    char    username[MAX_USERNAME];
    int32_t primary_gid;
    int32_t groups[MAX_GROUPS_PER_USER];
    int32_t group_count;
    int32_t is_active;
} __packed DskUser;

typedef struct {
    int32_t gid;
    char    groupname[MAX_GROUPNAME];
    int32_t is_active;
} __packed DskGroup;

/* ==================== In-memory structures ==================== */

struct deadbeef_sb_info {
    DskSuperBlock  disk_sb;
    DskFileEntry  *file_table;
    DskUser       *user_table;
    DskGroup      *group_table;
    uint8_t        bitmap[BITMAP_SIZE];
    struct mutex   lock;
};

struct deadbeef_inode_info {
    int32_t file_idx;
};

/* ==================== Forward declarations ==================== */

static struct inode *deadbeef_iget(struct super_block *sb, int idx);

static const struct inode_operations deadbeef_dir_iops;
static const struct inode_operations deadbeef_file_iops;
static const struct file_operations  deadbeef_dir_fops;
static const struct file_operations  deadbeef_file_fops;
static const struct super_operations deadbeef_sops;

/* ==================== Block I/O ==================== */

static int deadbeef_read_block(struct super_block *sb, sector_t blk, void *buf)
{
    struct buffer_head *bh = sb_bread(sb, blk);
    if (!bh)
        return -EIO;
    memcpy(buf, bh->b_data, DEADBEEF_BLOCK_SIZE);
    brelse(bh);
    return 0;
}

static int deadbeef_write_block(struct super_block *sb, sector_t blk, const void *data)
{
    struct buffer_head *bh = sb_bread(sb, blk);
    if (!bh)
        return -EIO;
    memcpy(bh->b_data, data, DEADBEEF_BLOCK_SIZE);
    mark_buffer_dirty(bh);
    sync_dirty_buffer(bh);
    brelse(bh);
    return 0;
}

/* ==================== Metadata I/O ==================== */

/*
 * Sequential layout starting at byte 0:
 *   DskSuperBlock (24B) | DskFileEntry[100] | DskUser[50] | DskGroup[50]
 * Total: 40824 bytes -> blocks 0..9
 * Bitmap: block 10
 */

#define META_TOTAL_SIZE (sizeof(DskSuperBlock) + sizeof(DskFileEntry)*MAX_FILES + \
                         sizeof(DskUser)*MAX_USERS + sizeof(DskGroup)*MAX_GROUPS)
#define META_BLOCKS     ((META_TOTAL_SIZE + DEADBEEF_BLOCK_SIZE - 1) / DEADBEEF_BLOCK_SIZE)

static int deadbeef_load_metadata(struct super_block *sb, struct deadbeef_sb_info *sbi)
{
    char *raw;
    int i, ret;
    size_t off;

    raw = kzalloc(META_BLOCKS * DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
    if (!raw)
        return -ENOMEM;

    for (i = 0; i < (int)META_BLOCKS; i++) {
        ret = deadbeef_read_block(sb, i, raw + i * DEADBEEF_BLOCK_SIZE);
        if (ret) { kfree(raw); return ret; }
    }

    off = 0;
    memcpy(&sbi->disk_sb, raw + off, sizeof(DskSuperBlock));
    off += sizeof(DskSuperBlock);
    memcpy(sbi->file_table, raw + off, sizeof(DskFileEntry) * MAX_FILES);
    off += sizeof(DskFileEntry) * MAX_FILES;
    memcpy(sbi->user_table, raw + off, sizeof(DskUser) * MAX_USERS);
    off += sizeof(DskUser) * MAX_USERS;
    memcpy(sbi->group_table, raw + off, sizeof(DskGroup) * MAX_GROUPS);

    kfree(raw);

    /* Read bitmap */
    {
        char *bm_buf = kmalloc(DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
        if (!bm_buf)
            return -ENOMEM;
        ret = deadbeef_read_block(sb, BITMAP_BLOCK, bm_buf);
        if (ret) { kfree(bm_buf); return ret; }
        memcpy(sbi->bitmap, bm_buf, BITMAP_SIZE);
        kfree(bm_buf);
    }

    return 0;
}

static int deadbeef_save_metadata(struct super_block *sb)
{
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    char *raw;
    int i, ret;
    size_t off;

    raw = kzalloc(META_BLOCKS * DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
    if (!raw)
        return -ENOMEM;

    off = 0;
    memcpy(raw + off, &sbi->disk_sb, sizeof(DskSuperBlock));
    off += sizeof(DskSuperBlock);
    memcpy(raw + off, sbi->file_table, sizeof(DskFileEntry) * MAX_FILES);
    off += sizeof(DskFileEntry) * MAX_FILES;
    memcpy(raw + off, sbi->user_table, sizeof(DskUser) * MAX_USERS);
    off += sizeof(DskUser) * MAX_USERS;
    memcpy(raw + off, sbi->group_table, sizeof(DskGroup) * MAX_GROUPS);

    for (i = 0; i < (int)META_BLOCKS; i++) {
        ret = deadbeef_write_block(sb, i, raw + i * DEADBEEF_BLOCK_SIZE);
        if (ret) { kfree(raw); return ret; }
    }
    kfree(raw);

    /* Write bitmap */
    {
        char *bm_buf = kzalloc(DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
        if (!bm_buf) return -ENOMEM;
        memcpy(bm_buf, sbi->bitmap, BITMAP_SIZE);
        ret = deadbeef_write_block(sb, BITMAP_BLOCK, bm_buf);
        kfree(bm_buf);
        if (ret) return ret;
    }

    return 0;
}

/* ==================== Bitmap helpers ==================== */

static inline int bm_get(const uint8_t *bm, int b) { return (bm[b/8] >> (b%8)) & 1; }
static inline void bm_set(uint8_t *bm, int b)      { bm[b/8] |= (1 << (b%8)); }
static inline void bm_clr(uint8_t *bm, int b)      { bm[b/8] &= ~(1 << (b%8)); }

/* Allocate 'count' contiguous free blocks. Returns start block or -1. */
static int deadbeef_alloc_blocks(struct deadbeef_sb_info *sbi, int count)
{
    int consec = 0, start = -1, i;

    for (i = DATA_START_BLOCK; i < TOTAL_BLOCKS; i++) {
        if (!bm_get(sbi->bitmap, i)) {
            if (consec == 0) start = i;
            if (++consec >= count) {
                int j;
                for (j = 0; j < count; j++)
                    bm_set(sbi->bitmap, start + j);
                sbi->disk_sb.used_blocks += count;
                return start;
            }
        } else {
            consec = 0;
            start = -1;
        }
    }
    return -1;
}

static void deadbeef_free_blocks(struct deadbeef_sb_info *sbi, int start, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        if (start + i >= DATA_START_BLOCK && start + i < TOTAL_BLOCKS)
            bm_clr(sbi->bitmap, start + i);
    }
    sbi->disk_sb.used_blocks -= count;
}

/* ==================== Inode helpers ==================== */

static inline int idx_from_ino(unsigned long ino) { return (int)ino - 1; }
static inline unsigned long ino_from_idx(int idx)  { return (unsigned long)idx + 1; }

static struct inode *deadbeef_iget(struct super_block *sb, int idx)
{
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    DskFileEntry *e;
    struct inode *inode;
    struct deadbeef_inode_info *ii;

    if (idx < 0 || idx >= MAX_FILES)
        return ERR_PTR(-ENOENT);
    e = &sbi->file_table[idx];
    if (!e->is_used)
        return ERR_PTR(-ENOENT);

    inode = iget_locked(sb, ino_from_idx(idx));
    if (!inode)
        return ERR_PTR(-ENOMEM);
    if (!(inode->i_state & I_NEW))
        return inode;

    ii = kmalloc(sizeof(*ii), GFP_KERNEL);
    if (!ii) { iget_failed(inode); return ERR_PTR(-ENOMEM); }
    ii->file_idx = idx;
    inode->i_private = ii;

    inode->i_size  = e->size;
    inode->i_uid   = make_kuid(&init_user_ns, e->owner_uid);
    inode->i_gid   = make_kgid(&init_user_ns, e->group_gid);
    inode->i_blocks = e->block_count * (DEADBEEF_BLOCK_SIZE / 512);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 7, 0)
    simple_inode_init_ts(inode);
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(6, 6, 0)
    simple_inode_init_ts(inode);
#else
    inode->i_atime = inode->i_mtime = inode->i_ctime = current_time(inode);
#endif

    if (e->file_type == FILE_TYPE_DIRECTORY) {
        inode->i_mode = S_IFDIR | (e->permissions & 0777);
        inode->i_op  = &deadbeef_dir_iops;
        inode->i_fop = &deadbeef_dir_fops;
        set_nlink(inode, 2);
    } else {
        inode->i_mode = S_IFREG | (e->permissions & 0777);
        inode->i_op  = &deadbeef_file_iops;
        inode->i_fop = &deadbeef_file_fops;
        set_nlink(inode, 1);
    }

    unlock_new_inode(inode);
    return inode;
}

/* Sync inode fields back to file_table entry */
static void deadbeef_sync_inode(struct inode *inode)
{
    struct deadbeef_sb_info *sbi = inode->i_sb->s_fs_info;
    struct deadbeef_inode_info *ii = inode->i_private;
    DskFileEntry *e;
    if (!ii) return;
    e = &sbi->file_table[ii->file_idx];
    e->size        = (int32_t)inode->i_size;
    e->permissions = inode->i_mode & 0777;
    e->owner_uid   = from_kuid(&init_user_ns, inode->i_uid);
    e->group_gid   = from_kgid(&init_user_ns, inode->i_gid);
    e->modify_time = ktime_get_real_seconds();
}

/* ==================== Directory operations ==================== */

static struct dentry *deadbeef_lookup(struct inode *dir, struct dentry *dentry,
                                      unsigned int flags)
{
    struct deadbeef_sb_info *sbi = dir->i_sb->s_fs_info;
    struct deadbeef_inode_info *di = dir->i_private;
    DskFileEntry *de, *ce;
    struct inode *inode = NULL;
    int i;

    if (!di) return ERR_PTR(-ENOENT);
    de = &sbi->file_table[di->file_idx];

    for (i = 0; i < de->child_count && i < MAX_DIR_ENTRIES; i++) {
        int ci = de->children[i];
        if (ci < 0 || ci >= MAX_FILES) continue;
        ce = &sbi->file_table[ci];
        if (!ce->is_used) continue;
        if (strncmp(ce->name, dentry->d_name.name, MAX_FILENAME) == 0) {
            inode = deadbeef_iget(dir->i_sb, ci);
            if (IS_ERR(inode))
                return ERR_CAST(inode);
            break;
        }
    }
    return d_splice_alias(inode, dentry);
}

static int deadbeef_iterate(struct file *file, struct dir_context *ctx)
{
    struct inode *inode = file_inode(file);
    struct deadbeef_sb_info *sbi = inode->i_sb->s_fs_info;
    struct deadbeef_inode_info *di = inode->i_private;
    DskFileEntry *de, *ce;
    int i;

    if (!di) return -ENOENT;
    de = &sbi->file_table[di->file_idx];

    if (!dir_emit_dots(file, ctx))
        return 0;

    for (i = 0; i < de->child_count && i < MAX_DIR_ENTRIES; i++) {
        int ci = de->children[i];
        unsigned char dt;
        if (ctx->pos > i + 2) continue;
        if (ci < 0 || ci >= MAX_FILES) continue;
        ce = &sbi->file_table[ci];
        if (!ce->is_used) continue;
        dt = (ce->file_type == FILE_TYPE_DIRECTORY) ? DT_DIR : DT_REG;
        if (!dir_emit(ctx, ce->name, strnlen(ce->name, MAX_FILENAME),
                      ino_from_idx(ci), dt))
            return 0;
        ctx->pos = i + 2 + 1;
    }
    return 0;
}

/* Find a free slot in file_table. Returns index or -1. */
static int find_free_entry(struct deadbeef_sb_info *sbi)
{
    int i;
    for (i = 1; i < MAX_FILES; i++)
        if (!sbi->file_table[i].is_used)
            return i;
    return -1;
}

/* ==================== create ==================== */

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int deadbeef_create(struct mnt_idmap *idmap, struct inode *dir,
                           struct dentry *dentry, umode_t mode, bool excl)
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
static int deadbeef_create(struct user_namespace *ns, struct inode *dir,
                           struct dentry *dentry, umode_t mode, bool excl)
#else
static int deadbeef_create(struct inode *dir, struct dentry *dentry,
                           umode_t mode, bool excl)
#endif
{
    struct super_block *sb = dir->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct deadbeef_inode_info *di = dir->i_private;
    DskFileEntry *parent, *entry;
    struct inode *inode;
    int idx;

    mutex_lock(&sbi->lock);

    parent = &sbi->file_table[di->file_idx];
    if (parent->child_count >= MAX_DIR_ENTRIES) {
        mutex_unlock(&sbi->lock);
        return -ENOSPC;
    }

    idx = find_free_entry(sbi);
    if (idx < 0) { mutex_unlock(&sbi->lock); return -ENOSPC; }

    entry = &sbi->file_table[idx];
    memset(entry, 0, sizeof(*entry));
    strncpy(entry->name, dentry->d_name.name, MAX_FILENAME - 1);
    entry->size        = 0;
    entry->start_block = -1;
    entry->block_count = 0;
    entry->permissions = mode & 0777;
    entry->owner_uid   = from_kuid(&init_user_ns, current_fsuid());
    entry->group_gid   = from_kgid(&init_user_ns, current_fsgid());
    entry->create_time = ktime_get_real_seconds();
    entry->modify_time = entry->create_time;
    entry->is_used     = 1;
    entry->file_type   = FILE_TYPE_REGULAR;
    entry->parent_idx  = di->file_idx;
    entry->child_count = 0;
    { int j; for (j = 0; j < MAX_DIR_ENTRIES; j++) entry->children[j] = -1; }

    parent->children[parent->child_count++] = idx;
    parent->modify_time = ktime_get_real_seconds();
    sbi->disk_sb.file_count++;

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);

    inode = deadbeef_iget(sb, idx);
    if (IS_ERR(inode))
        return PTR_ERR(inode);
    d_instantiate(dentry, inode);
    return 0;
}

/* ==================== unlink ==================== */

static int deadbeef_unlink(struct inode *dir, struct dentry *dentry)
{
    struct super_block *sb = dir->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct inode *victim = d_inode(dentry);
    struct deadbeef_inode_info *di = dir->i_private;
    struct deadbeef_inode_info *vi = victim->i_private;
    DskFileEntry *parent, *entry;
    int i;

    mutex_lock(&sbi->lock);

    parent = &sbi->file_table[di->file_idx];
    entry  = &sbi->file_table[vi->file_idx];

    /* Free data blocks */
    if (entry->start_block >= 0 && entry->block_count > 0)
        deadbeef_free_blocks(sbi, entry->start_block, entry->block_count);

    /* Remove from parent's children */
    for (i = 0; i < parent->child_count; i++) {
        if (parent->children[i] == vi->file_idx) {
            int j;
            for (j = i; j < parent->child_count - 1; j++)
                parent->children[j] = parent->children[j + 1];
            parent->children[parent->child_count - 1] = -1;
            parent->child_count--;
            break;
        }
    }

    entry->is_used = 0;
    sbi->disk_sb.file_count--;
    parent->modify_time = ktime_get_real_seconds();

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);

    drop_nlink(victim);
    return 0;
}

/* ==================== mkdir ==================== */

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int deadbeef_mkdir(struct mnt_idmap *idmap, struct inode *dir,
                          struct dentry *dentry, umode_t mode)
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
static int deadbeef_mkdir(struct user_namespace *ns, struct inode *dir,
                          struct dentry *dentry, umode_t mode)
#else
static int deadbeef_mkdir(struct inode *dir, struct dentry *dentry, umode_t mode)
#endif
{
    struct super_block *sb = dir->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct deadbeef_inode_info *di = dir->i_private;
    DskFileEntry *parent, *entry;
    struct inode *inode;
    int idx, j;

    mutex_lock(&sbi->lock);

    parent = &sbi->file_table[di->file_idx];
    if (parent->child_count >= MAX_DIR_ENTRIES) {
        mutex_unlock(&sbi->lock);
        return -ENOSPC;
    }

    idx = find_free_entry(sbi);
    if (idx < 0) { mutex_unlock(&sbi->lock); return -ENOSPC; }

    entry = &sbi->file_table[idx];
    memset(entry, 0, sizeof(*entry));
    strncpy(entry->name, dentry->d_name.name, MAX_FILENAME - 1);
    entry->size        = 0;
    entry->start_block = -1;
    entry->block_count = 0;
    entry->permissions = mode & 0777;
    entry->owner_uid   = from_kuid(&init_user_ns, current_fsuid());
    entry->group_gid   = from_kgid(&init_user_ns, current_fsgid());
    entry->create_time = ktime_get_real_seconds();
    entry->modify_time = entry->create_time;
    entry->is_used     = 1;
    entry->file_type   = FILE_TYPE_DIRECTORY;
    entry->parent_idx  = di->file_idx;
    entry->child_count = 0;
    for (j = 0; j < MAX_DIR_ENTRIES; j++) entry->children[j] = -1;

    parent->children[parent->child_count++] = idx;
    parent->modify_time = ktime_get_real_seconds();
    sbi->disk_sb.file_count++;

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);

    inode = deadbeef_iget(sb, idx);
    if (IS_ERR(inode))
        return PTR_ERR(inode);
    inc_nlink(dir);
    d_instantiate(dentry, inode);
    return 0;
}

/* ==================== rmdir ==================== */

static int deadbeef_rmdir(struct inode *dir, struct dentry *dentry)
{
    struct super_block *sb = dir->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct inode *victim = d_inode(dentry);
    struct deadbeef_inode_info *di = dir->i_private;
    struct deadbeef_inode_info *vi = victim->i_private;
    DskFileEntry *parent, *entry;
    int i;

    mutex_lock(&sbi->lock);

    entry = &sbi->file_table[vi->file_idx];
    if (entry->child_count > 0) {
        mutex_unlock(&sbi->lock);
        return -ENOTEMPTY;
    }

    parent = &sbi->file_table[di->file_idx];
    for (i = 0; i < parent->child_count; i++) {
        if (parent->children[i] == vi->file_idx) {
            int j;
            for (j = i; j < parent->child_count - 1; j++)
                parent->children[j] = parent->children[j + 1];
            parent->children[parent->child_count - 1] = -1;
            parent->child_count--;
            break;
        }
    }

    entry->is_used = 0;
    sbi->disk_sb.file_count--;
    parent->modify_time = ktime_get_real_seconds();

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);

    clear_nlink(victim);
    drop_nlink(dir);
    return 0;
}

/* ==================== rename ==================== */

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int deadbeef_rename(struct mnt_idmap *idmap,
                           struct inode *old_dir, struct dentry *old_dentry,
                           struct inode *new_dir, struct dentry *new_dentry,
                           unsigned int flags)
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
static int deadbeef_rename(struct user_namespace *ns,
                           struct inode *old_dir, struct dentry *old_dentry,
                           struct inode *new_dir, struct dentry *new_dentry,
                           unsigned int flags)
#else
static int deadbeef_rename(struct inode *old_dir, struct dentry *old_dentry,
                           struct inode *new_dir, struct dentry *new_dentry,
                           unsigned int flags)
#endif
{
    struct super_block *sb = old_dir->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct deadbeef_inode_info *odi = old_dir->i_private;
    struct deadbeef_inode_info *ndi = new_dir->i_private;
    struct inode *src = d_inode(old_dentry);
    struct deadbeef_inode_info *si = src->i_private;
    DskFileEntry *old_parent, *new_parent, *src_entry;
    int i;

    if (flags & ~RENAME_NOREPLACE)
        return -EINVAL;

    /* If target exists, remove it first */
    if (d_inode(new_dentry)) {
        struct inode *target = d_inode(new_dentry);
        if (S_ISDIR(target->i_mode))
            deadbeef_rmdir(new_dir, new_dentry);
        else
            deadbeef_unlink(new_dir, new_dentry);
    }

    mutex_lock(&sbi->lock);

    old_parent = &sbi->file_table[odi->file_idx];
    new_parent = &sbi->file_table[ndi->file_idx];
    src_entry  = &sbi->file_table[si->file_idx];

    /* Remove from old parent */
    for (i = 0; i < old_parent->child_count; i++) {
        if (old_parent->children[i] == si->file_idx) {
            int j;
            for (j = i; j < old_parent->child_count - 1; j++)
                old_parent->children[j] = old_parent->children[j + 1];
            old_parent->children[old_parent->child_count - 1] = -1;
            old_parent->child_count--;
            break;
        }
    }

    /* Add to new parent */
    if (new_parent->child_count >= MAX_DIR_ENTRIES) {
        mutex_unlock(&sbi->lock);
        return -ENOSPC;
    }
    new_parent->children[new_parent->child_count++] = si->file_idx;
    src_entry->parent_idx = ndi->file_idx;

    /* Update name */
    memset(src_entry->name, 0, MAX_FILENAME);
    strncpy(src_entry->name, new_dentry->d_name.name, MAX_FILENAME - 1);

    old_parent->modify_time = ktime_get_real_seconds();
    new_parent->modify_time = ktime_get_real_seconds();
    src_entry->modify_time  = ktime_get_real_seconds();

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);
    return 0;
}

/* ==================== setattr (chmod, chown, truncate) ==================== */

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int deadbeef_setattr(struct mnt_idmap *idmap, struct dentry *dentry,
                            struct iattr *iattr)
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
static int deadbeef_setattr(struct user_namespace *ns, struct dentry *dentry,
                            struct iattr *iattr)
#else
static int deadbeef_setattr(struct dentry *dentry, struct iattr *iattr)
#endif
{
    struct inode *inode = d_inode(dentry);
    struct super_block *sb = inode->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct deadbeef_inode_info *ii = inode->i_private;
    DskFileEntry *entry;
    int ret;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
    ret = setattr_prepare(idmap, dentry, iattr);
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
    ret = setattr_prepare(ns, dentry, iattr);
#else
    ret = setattr_prepare(dentry, iattr);
#endif
    if (ret) return ret;

    mutex_lock(&sbi->lock);
    entry = &sbi->file_table[ii->file_idx];

    if (iattr->ia_valid & ATTR_SIZE) {
        loff_t new_size = iattr->ia_size;
        int new_blocks = (new_size + DEADBEEF_BLOCK_SIZE - 1) / DEADBEEF_BLOCK_SIZE;
        if (new_blocks == 0 && new_size == 0) new_blocks = 0;

        if (new_size < inode->i_size) {
            /* Shrink: free excess blocks */
            if (entry->start_block >= 0 && new_blocks < entry->block_count) {
                int freed = entry->block_count - new_blocks;
                if (new_blocks == 0) {
                    deadbeef_free_blocks(sbi, entry->start_block, entry->block_count);
                    entry->start_block = -1;
                    entry->block_count = 0;
                } else {
                    deadbeef_free_blocks(sbi, entry->start_block + new_blocks, freed);
                    entry->block_count = new_blocks;
                }
            }
        }
        /* Growing handled in write */

        entry->size = (int32_t)new_size;
        i_size_write(inode, new_size);
        inode->i_blocks = entry->block_count * (DEADBEEF_BLOCK_SIZE / 512);
    }

    if (iattr->ia_valid & ATTR_MODE) {
        inode->i_mode = iattr->ia_mode;
        entry->permissions = iattr->ia_mode & 0777;
    }
    if (iattr->ia_valid & ATTR_UID) {
        inode->i_uid = iattr->ia_uid;
        entry->owner_uid = from_kuid(&init_user_ns, iattr->ia_uid);
    }
    if (iattr->ia_valid & ATTR_GID) {
        inode->i_gid = iattr->ia_gid;
        entry->group_gid = from_kgid(&init_user_ns, iattr->ia_gid);
    }

    entry->modify_time = ktime_get_real_seconds();

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
    setattr_copy(idmap, inode, iattr);
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
    setattr_copy(ns, inode, iattr);
#else
    setattr_copy(inode, iattr);
#endif

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);
    return 0;
}

/* ==================== File read ==================== */

static ssize_t deadbeef_read_file(struct file *file, char __user *buf,
                                   size_t count, loff_t *ppos)
{
    struct inode *inode = file_inode(file);
    struct deadbeef_sb_info *sbi = inode->i_sb->s_fs_info;
    struct deadbeef_inode_info *ii = inode->i_private;
    DskFileEntry *entry;
    char *blk_buf;
    ssize_t total = 0;

    if (!ii) return -ENOENT;

    mutex_lock(&sbi->lock);
    entry = &sbi->file_table[ii->file_idx];

    if (*ppos >= entry->size || entry->start_block < 0) {
        mutex_unlock(&sbi->lock);
        return 0;
    }
    if (*ppos + count > (size_t)entry->size)
        count = entry->size - *ppos;

    blk_buf = kmalloc(DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
    if (!blk_buf) { mutex_unlock(&sbi->lock); return -ENOMEM; }

    while (count > 0) {
        sector_t blk = entry->start_block + (*ppos / DEADBEEF_BLOCK_SIZE);
        size_t off = *ppos % DEADBEEF_BLOCK_SIZE;
        size_t chunk = min(count, (size_t)(DEADBEEF_BLOCK_SIZE - off));
        int ret = deadbeef_read_block(inode->i_sb, blk, blk_buf);
        if (ret) { kfree(blk_buf); mutex_unlock(&sbi->lock); return ret; }
        if (copy_to_user(buf + total, blk_buf + off, chunk)) {
            kfree(blk_buf); mutex_unlock(&sbi->lock); return -EFAULT;
        }
        *ppos += chunk;
        total += chunk;
        count -= chunk;
    }

    kfree(blk_buf);
    mutex_unlock(&sbi->lock);
    return total;
}

/* ==================== File write ==================== */

static ssize_t deadbeef_write_file(struct file *file, const char __user *buf,
                                    size_t count, loff_t *ppos)
{
    struct inode *inode = file_inode(file);
    struct super_block *sb = inode->i_sb;
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    struct deadbeef_inode_info *ii = inode->i_private;
    DskFileEntry *entry;
    char *blk_buf;
    ssize_t total = 0;
    int needed_blocks, new_start;

    if (!ii) return -ENOENT;

    mutex_lock(&sbi->lock);
    entry = &sbi->file_table[ii->file_idx];

    /* Calculate blocks needed */
    {
        loff_t end = *ppos + count;
        needed_blocks = (int)((end + DEADBEEF_BLOCK_SIZE - 1) / DEADBEEF_BLOCK_SIZE);
        if (needed_blocks == 0) needed_blocks = 1;
    }

    /* Allocate or grow */
    if (entry->start_block < 0) {
        /* No blocks yet */
        new_start = deadbeef_alloc_blocks(sbi, needed_blocks);
        if (new_start < 0) { mutex_unlock(&sbi->lock); return -ENOSPC; }
        entry->start_block = new_start;
        entry->block_count = needed_blocks;
    } else if (needed_blocks > entry->block_count) {
        /* Need more blocks: reallocate */
        int i;
        new_start = deadbeef_alloc_blocks(sbi, needed_blocks);
        if (new_start < 0) { mutex_unlock(&sbi->lock); return -ENOSPC; }

        blk_buf = kmalloc(DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
        if (!blk_buf) {
            deadbeef_free_blocks(sbi, new_start, needed_blocks);
            mutex_unlock(&sbi->lock);
            return -ENOMEM;
        }
        /* Copy old data to new location */
        for (i = 0; i < entry->block_count; i++) {
            deadbeef_read_block(sb, entry->start_block + i, blk_buf);
            deadbeef_write_block(sb, new_start + i, blk_buf);
        }
        /* Zero new blocks */
        memset(blk_buf, 0, DEADBEEF_BLOCK_SIZE);
        for (i = entry->block_count; i < needed_blocks; i++)
            deadbeef_write_block(sb, new_start + i, blk_buf);
        kfree(blk_buf);

        deadbeef_free_blocks(sbi, entry->start_block, entry->block_count);
        entry->start_block = new_start;
        entry->block_count = needed_blocks;
    }

    /* Write data */
    blk_buf = kmalloc(DEADBEEF_BLOCK_SIZE, GFP_KERNEL);
    if (!blk_buf) { mutex_unlock(&sbi->lock); return -ENOMEM; }

    while (count > 0) {
        sector_t blk = entry->start_block + (*ppos / DEADBEEF_BLOCK_SIZE);
        size_t off = *ppos % DEADBEEF_BLOCK_SIZE;
        size_t chunk = min(count, (size_t)(DEADBEEF_BLOCK_SIZE - off));
        int ret;

        /* Read-modify-write */
        ret = deadbeef_read_block(sb, blk, blk_buf);
        if (ret) { kfree(blk_buf); mutex_unlock(&sbi->lock); return ret; }

        if (copy_from_user(blk_buf + off, buf + total, chunk)) {
            kfree(blk_buf); mutex_unlock(&sbi->lock); return -EFAULT;
        }

        ret = deadbeef_write_block(sb, blk, blk_buf);
        if (ret) { kfree(blk_buf); mutex_unlock(&sbi->lock); return ret; }

        *ppos += chunk;
        total += chunk;
        count -= chunk;
    }

    kfree(blk_buf);

    /* Update size */
    if (*ppos > entry->size) {
        entry->size = (int32_t)*ppos;
        inode->i_size = *ppos;
    }
    inode->i_blocks = entry->block_count * (DEADBEEF_BLOCK_SIZE / 512);
    entry->modify_time = ktime_get_real_seconds();

    deadbeef_save_metadata(sb);
    mutex_unlock(&sbi->lock);
    return total;
}

/* ==================== Super operations ==================== */

static int deadbeef_statfs(struct dentry *dentry, struct kstatfs *buf)
{
    struct deadbeef_sb_info *sbi = dentry->d_sb->s_fs_info;
    buf->f_type    = DEADBEEF_MAGIC;
    buf->f_bsize   = DEADBEEF_BLOCK_SIZE;
    buf->f_blocks  = sbi->disk_sb.total_blocks;
    buf->f_bfree   = sbi->disk_sb.total_blocks - sbi->disk_sb.used_blocks;
    buf->f_bavail  = buf->f_bfree;
    buf->f_files   = MAX_FILES;
    buf->f_ffree   = MAX_FILES - sbi->disk_sb.file_count;
    buf->f_namelen = MAX_FILENAME;
    return 0;
}

static void deadbeef_evict_inode(struct inode *inode)
{
    truncate_inode_pages_final(&inode->i_data);
    clear_inode(inode);
    kfree(inode->i_private);
    inode->i_private = NULL;
}

static void deadbeef_put_super(struct super_block *sb)
{
    struct deadbeef_sb_info *sbi = sb->s_fs_info;
    if (sbi) {
        kfree(sbi->file_table);
        kfree(sbi->user_table);
        kfree(sbi->group_table);
        kfree(sbi);
    }
    sb->s_fs_info = NULL;
    pr_info("deadbeef_fs: unmounted\n");
}

/* ==================== Operations tables ==================== */

static const struct inode_operations deadbeef_dir_iops = {
    .lookup  = deadbeef_lookup,
    .create  = deadbeef_create,
    .unlink  = deadbeef_unlink,
    .mkdir   = deadbeef_mkdir,
    .rmdir   = deadbeef_rmdir,
    .rename  = deadbeef_rename,
    .setattr = deadbeef_setattr,
};

static const struct inode_operations deadbeef_file_iops = {
    .setattr = deadbeef_setattr,
};

static const struct file_operations deadbeef_dir_fops = {
    .iterate_shared = deadbeef_iterate,
    .read           = generic_read_dir,
    .llseek         = default_llseek,
};

static const struct file_operations deadbeef_file_fops = {
    .read    = deadbeef_read_file,
    .write   = deadbeef_write_file,
    .llseek  = default_llseek,
};

static const struct super_operations deadbeef_sops = {
    .statfs       = deadbeef_statfs,
    .evict_inode  = deadbeef_evict_inode,
    .put_super    = deadbeef_put_super,
};

/* ==================== Mount ==================== */

static int deadbeef_fill_super(struct super_block *sb, struct fs_context *fc)
{
    struct deadbeef_sb_info *sbi;
    struct inode *root_inode;
    int ret;

    if (!sb_set_blocksize(sb, DEADBEEF_BLOCK_SIZE)) {
        pr_err("deadbeef_fs: cannot set block size\n");
        return -EINVAL;
    }

    sbi = kzalloc(sizeof(*sbi), GFP_KERNEL);
    if (!sbi) return -ENOMEM;

    mutex_init(&sbi->lock);

    sbi->file_table = kzalloc(sizeof(DskFileEntry) * MAX_FILES, GFP_KERNEL);
    sbi->user_table = kzalloc(sizeof(DskUser) * MAX_USERS, GFP_KERNEL);
    sbi->group_table = kzalloc(sizeof(DskGroup) * MAX_GROUPS, GFP_KERNEL);
    if (!sbi->file_table || !sbi->user_table || !sbi->group_table) {
        kfree(sbi->file_table); kfree(sbi->user_table);
        kfree(sbi->group_table); kfree(sbi);
        return -ENOMEM;
    }

    sb->s_fs_info = sbi;

    ret = deadbeef_load_metadata(sb, sbi);
    if (ret) {
        pr_err("deadbeef_fs: failed to load metadata\n");
        goto fail;
    }

    if (sbi->disk_sb.magic != DEADBEEF_MAGIC) {
        pr_err("deadbeef_fs: bad magic 0x%X\n", sbi->disk_sb.magic);
        ret = -EINVAL;
        goto fail;
    }

    pr_info("deadbeef_fs: loaded v%d, %d files, %d/%d blocks used\n",
            sbi->disk_sb.version, sbi->disk_sb.file_count,
            sbi->disk_sb.used_blocks, sbi->disk_sb.total_blocks);

    sb->s_maxbytes  = MAX_LFS_FILESIZE;
    sb->s_magic     = DEADBEEF_MAGIC;
    sb->s_op        = &deadbeef_sops;
    sb->s_time_gran = 1;

    root_inode = deadbeef_iget(sb, 0);
    if (IS_ERR(root_inode)) {
        ret = PTR_ERR(root_inode);
        goto fail;
    }

    sb->s_root = d_make_root(root_inode);
    if (!sb->s_root) {
        ret = -ENOMEM;
        goto fail;
    }

    pr_info("deadbeef_fs: mounted successfully (rw)\n");
    return 0;

fail:
    kfree(sbi->file_table);
    kfree(sbi->user_table);
    kfree(sbi->group_table);
    kfree(sbi);
    sb->s_fs_info = NULL;
    return ret;
}

static int deadbeef_get_tree(struct fs_context *fc)
{
    return get_tree_bdev(fc, deadbeef_fill_super);
}

static void deadbeef_kill_sb(struct super_block *sb)
{
    kill_block_super(sb);
}

static const struct fs_context_operations deadbeef_ctx_ops = {
    .get_tree = deadbeef_get_tree,
};

static int deadbeef_init_fs_context(struct fs_context *fc)
{
    fc->ops = &deadbeef_ctx_ops;
    return 0;
}

static struct file_system_type deadbeef_fs_type = {
    .name             = "deadbeef",
    .init_fs_context  = deadbeef_init_fs_context,
    .kill_sb          = deadbeef_kill_sb,
    .fs_flags         = FS_REQUIRES_DEV,
    .owner            = THIS_MODULE,
};

/* ==================== Module init/exit ==================== */

static int __init deadbeef_init(void)
{
    int ret;
    pr_info("deadbeef_fs: loading v3.0 (full read/write)\n");
    pr_info("deadbeef_fs: DskFileEntry=%zu DskSuperBlock=%zu META_TOTAL=%zu\n",
            sizeof(DskFileEntry), sizeof(DskSuperBlock), (size_t)META_TOTAL_SIZE);

    ret = register_filesystem(&deadbeef_fs_type);
    if (ret)
        pr_err("deadbeef_fs: register failed: %d\n", ret);
    else
        pr_info("deadbeef_fs: registered\n");
    return ret;
}

static void __exit deadbeef_exit(void)
{
    unregister_filesystem(&deadbeef_fs_type);
    pr_info("deadbeef_fs: unloaded\n");
}

module_init(deadbeef_init);
module_exit(deadbeef_exit);
