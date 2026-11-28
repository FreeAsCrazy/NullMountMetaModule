// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * NullMount：VFS 路径重定向 KPM。
 * 参考 NoMount（GPL-2.0-only）和 HidePath；控制入口 /proc/NullMount。
 * 目标：Linux 4.19.325 arm64，源码 4ae1f1e4c。
 */

#include <compiler.h>
#include <kpmodule.h>
#include <ktypes.h>
#include <kputils.h>
#include <linux/printk.h>
#include <linux/kallsyms.h>
#include <hook.h>

/* ------------------------------------------------------------------ */
/* 常量                                                                */
/* ------------------------------------------------------------------ */

#define NM_NAME "NullMount"
#define NM_VER "0.1"

#define NM_PATH_MAX 1024
#define NM_LINK_PATH_MAX 4096
#define NM_LINK_BUF_MAX (2 * NM_LINK_PATH_MAX + 2)
#define NM_NAME_MAX 256
#define NM_HASH 1024

#define NM_O_RDONLY 0
#define NM_O_WRONLY 1
#define NM_O_RDWR 2
#define NM_O_CREAT 0100
#define NM_O_EXCL 0200
#define NM_O_NOCTTY 0400
#define NM_O_DIRECTORY 040000
#define NM_O_LARGEFILE 0100000

#define NM_S_IFMT 0170000
#define NM_S_IFDIR 0040000
#define NM_S_IFREG 0100000
#define NM_S_IFLNK 0120000
#define NM_S_IFCHR 0020000

#define NM_LOOKUP_FOLLOW 0x1
#define NM_LOOKUP_DIRECTORY 0x4

#define NM_GFP_KERNEL 0xcc0

#define NM_EPERM 1
#define NM_ENOENT 2
#define NM_EIO 5
#define NM_ECHILD 10
#define NM_EAGAIN 11
#define NM_ENOMEM 12
#define NM_ENOSPC 28
#define NM_ENODEV 19
#define NM_ELOOP 40
#define NM_EACCES 13
#define NM_ENOTDIR 20
#define NM_EINVAL 22
#define NM_ENOSYS 38
#define NM_EOPNOTSUPP 95
#define NM_SEEK_SET 0
#define NM_SEEK_CUR 1
#define NM_SEEK_END 2
#define NM_ENOTTY 25

#define NM_STATE_MAGIC 0x4e4d5354U
#define NM_GUARD_PREFIX "/data/data/com.termux/files/home/my/Dirty/NullMountMetaModule/"

#define NM_MAX_RULES 8192
#define NM_MAX_TOTAL 8192
#define NM_RECURSE_MAX 8
#define NM_ITER_MAX 1024
#define NM_MAX_SYNTHETIC 8192
#define NM_MAX_SOPS 16
#define NM_MAX_STRING_BYTES (4UL * 1024 * 1024)
/* boot.img 实测：s_type=40, s_op=48, s_magic=96。 */
#define SB_SOP 48
#define SB_MAGIC 96
/* 本内核 sizeof(super_operations)=280：CONFIG_QUOTA 3 个回调，
 * ANDROID_KABI_RESERVE 4 个 u64 槽。 */
#define SOP_COPY_BYTES 280
/* inode 布局：i_op=32, i_sb=40, i_mapping=48。new_inode() 后校验
 * i_sb，truncate 前校验 mapping->host。 */
#define INODE_SB 40
#define INODE_MAPPING 48
#define INODE_OPFLAGS 2
#define INODE_RWSEM 160
#define IOP_FASTPERM 0x0001U
#define NM_MAX_STATES 8192

#define NM_FLAG_HIDE 0x1
#define NM_FLAG_REPLACE 0x2

/* 64 位虚拟位置标记 "nm" */
#define NM_POS_MAGIC 0x6e6dULL
#define NM_POS_DONE 0x80000000U
#define NM_POS_IS_MAGIC(p) ((((u64)(p)) >> 48) == NM_POS_MAGIC)

/* 4.19 file_operations 槽位 */
#define FOP_LLSEEK 1
#define FOP_READ 2
#define FOP_WRITE 3
#define FOP_ITERATE 6
#define FOP_ITERATE_SHARED 7
#define FOP_READ_ITER 4
#define FOP_WRITE_ITER 5
#define FOP_POLL 8
#define FOP_IOCTL 9
#define FOP_COMPAT_IOCTL 10
#define FOP_MMAP 11
#define FOP_OPEN 13
#define FOP_FLUSH 14
#define FOP_RELEASE 15
#define FOP_FSYNC 16
#define FOP_SENDPAGE 19
#define FOP_GET_UNMAPPED_AREA 20
#define FOP_SPLICE_WRITE 23
#define FOP_SPLICE_READ 24
#define FOP_FALLOCATE 26
#define FOP_COPY_FILE_RANGE 28
#define FOP_REMAP_FILE_RANGE 29
#define FOP_FADVISE 30
#define KIOCB_FILP 0
#define KIOCB_COMPLETE 16
#define FOP_SLOTS 32
#define FOP_ALLOC_SLOTS 40

/* 4.19.325 inode_operations 槽位 */
#define IOP_LOOKUP 0
#define IOP_GET_LINK 1
#define IOP_PERMISSION 2
#define IOP_SETATTR 14
#define IOP_SETATTR2 15

#define NM_ATTR_MODE (1U << 0)
#define NM_ATTR_UID (1U << 1)
#define NM_ATTR_GID (1U << 2)
#define NM_ATTR_SIZE (1U << 3)
#define NM_ATTR_ATIME (1U << 4)
#define NM_ATTR_MTIME (1U << 5)
#define NM_ATTR_CTIME (1U << 6)
#define NM_ATTR_ATIME_SET (1U << 7)
#define NM_ATTR_MTIME_SET (1U << 8)
#define NM_ATTR_FORCE (1U << 9)
#define NM_ATTR_KILL_SUID (1U << 11)
#define NM_ATTR_KILL_SGID (1U << 12)
#define NM_ATTR_FILE (1U << 13)
#define NM_ATTR_KILL_PRIV (1U << 14)
#define NM_ATTR_OPEN (1U << 15)
#define NM_ATTR_TIMES_SET (1U << 16)
#define NM_ATTR_TOUCH (1U << 17)
#define NM_ATTR_SIZE_OK \
    (NM_ATTR_SIZE | NM_ATTR_FORCE | NM_ATTR_KILL_SUID | NM_ATTR_KILL_SGID | \
     NM_ATTR_FILE | NM_ATTR_KILL_PRIV | NM_ATTR_OPEN)
#define NM_ATTR_META_OK \
    (NM_ATTR_MODE | NM_ATTR_UID | NM_ATTR_GID | NM_ATTR_SIZE | \
     NM_ATTR_ATIME | NM_ATTR_MTIME | NM_ATTR_CTIME | NM_ATTR_ATIME_SET | \
     NM_ATTR_MTIME_SET | NM_ATTR_FORCE | NM_ATTR_KILL_SUID | \
     NM_ATTR_KILL_SGID | NM_ATTR_FILE | NM_ATTR_KILL_PRIV | NM_ATTR_OPEN | \
     NM_ATTR_TIMES_SET | NM_ATTR_TOUCH)
#define IOP_SLOTS 24
#define IOP_ALLOC_SLOTS 32

/* ------------------------------------------------------------------ */
/* 4.19 固定偏移                                                       */
/* ------------------------------------------------------------------ */

#define D_PARENT 24
#define D_NAME 32   /* qstr: len@36, name@40 */
#define D_INODE 48
#define D_SB 104

#define F_PATH 16
#define F_INODE 32
#define F_OP 40
#define F_FLAGS 64

#define PATH_MNT 0
#define PATH_DENTRY 8

struct dentry;
struct inode;
struct file;
struct super_block;
struct vfsmount;

/* { vfsmount *mnt; dentry *dentry; } */
struct nm_path {
    void *mnt;
    void *dentry;
};

extern unsigned int kpver;

/* 初始化时探测 */
static unsigned int g_off_iop;
static unsigned int g_off_ifop;
static unsigned int g_iop_getattr = 16;
static unsigned int g_off_fpos;   /* file::f_pos，运行时探测 */
static int g_gat_fixed;
static const char *g_gat_src = "default";
static const char *g_iop_src;

/* ------------------------------------------------------------------ */
/* 解析的内核符号                                                      */
/* ------------------------------------------------------------------ */

typedef int (*nm_kern_path_fn)(const char *, unsigned int, void *);
typedef void (*nm_path_put_fn)(const void *);
typedef struct file *(*nm_filp_open_fn)(const char *, int, u16);
typedef void (*nm_fput_fn)(struct file *);
typedef long (*nm_vfs_read_fn)(struct file *, char __user *, size_t, long *);
typedef long (*nm_vfs_write_fn)(struct file *, const char __user *, size_t, long *);
typedef long (*nm_vfs_llseek_fn)(struct file *, long, int);
typedef int (*nm_vfs_getattr_fn)(const void *, void *, u32, unsigned int);
typedef int (*nm_vfs_truncate_fn)(const void *, long long);
typedef const char *(*nm_vfs_get_link_fn)(void *, void *);
typedef char *(*nm_d_path_fn)(const void *, char *, int);
typedef int (*nm_mnt_want_write_fn)(void *);
typedef void (*nm_mnt_drop_write_fn)(void *);
typedef void *(*nm_kthread_create_fn)(int (*)(void *), void *, int,
                                       const char *, ...);
typedef int (*nm_kthread_stop_fn)(void *);
typedef int (*nm_kthread_should_stop_fn)(void);
typedef int (*nm_wake_up_process_fn)(void *);
typedef void (*nm_rwsem_op_fn)(void *);
typedef int (*nm_notify_change_fn)(void *, void *, void **);
typedef int (*nm_notify_change2_fn)(void *, void *, void *, void **);
typedef struct inode *(*nm_new_inode_fn)(void *);

typedef void (*nm_d_add_fn)(struct dentry *, struct inode *);
typedef int (*nm_d_invalidate_fn)(struct dentry *);
typedef void (*nm_iput_fn)(struct inode *);
typedef struct inode *(*nm_igrab_fn)(struct inode *);
typedef struct dentry *(*nm_d_find_alias_fn)(struct inode *);
typedef void (*nm_dput_fn)(struct dentry *);
typedef void (*nm_shrink_dcache_parent_fn)(struct dentry *);

typedef struct dentry *(*nm_d_hash_lookup_fn)(void *, void *);
typedef int (*nm_generic_permission_fn)(void *, int);
typedef int (*nm_inode_getsec_fn)(void *, const char *, void **, int);
typedef int (*nm_inode_setsec_fn)(void *, const char *, const void *, size_t, int);
typedef int (*nm_getsecctx_fn)(void *, void **, u32 *);
typedef int (*nm_notifysecctx_fn)(void *, void *, u32);
typedef void (*nm_release_secctx_fn)(void *, u32);
typedef void (*nm_getsecid_fn)(void *, u32 *);
typedef void *(*nm_proc_create_fn)(const char *, u16, void *, const void *);
typedef void (*nm_proc_remove_fn)(const char *, void *);
typedef void *(*nm_kmalloc_fn)(size_t, u32);
typedef void (*nm_kfree_fn)(const void *);
typedef unsigned long (*nm_spin_lock_fn)(void *);
typedef void (*nm_spin_unlock_fn)(void *, unsigned long);
typedef void (*nm_generic_fillattr_fn)(void *, void *);
typedef void (*nm_msleep_fn)(unsigned int);
typedef void (*nm_make_bad_inode_fn)(struct inode *);
typedef void (*nm_clear_inode_fn)(struct inode *);
typedef void (*nm_truncate_pages_fn)(void *);
typedef void (*nm_mutex_init_fn)(void *, const char *, void *);
typedef void (*nm_mutex_op_fn)(void *);

static nm_kern_path_fn g_kern_path;
static nm_path_put_fn g_path_put;
static nm_filp_open_fn g_filp_open;
static nm_fput_fn g_fput;
static nm_vfs_read_fn g_vfs_read;
static nm_vfs_write_fn g_vfs_write;
static nm_vfs_llseek_fn g_vfs_llseek;
static nm_vfs_getattr_fn g_vfs_getattr;
static nm_vfs_truncate_fn g_vfs_truncate;
static nm_vfs_get_link_fn g_vfs_get_link;
static nm_d_path_fn g_d_path;
static nm_mnt_want_write_fn g_mnt_want_write;
static nm_mnt_drop_write_fn g_mnt_drop_write;
static nm_kthread_create_fn g_kthread_create;
static nm_kthread_stop_fn g_kthread_stop;
static nm_kthread_should_stop_fn g_kthread_should_stop;
static nm_wake_up_process_fn g_wake_up_process;
static void *g_sop_thread;
static nm_rwsem_op_fn g_down_write;
static nm_rwsem_op_fn g_up_write;
static nm_notify_change_fn g_notify_change;
static nm_notify_change2_fn g_notify_change2;
static nm_new_inode_fn g_new_inode;
static nm_d_add_fn g_d_add;
static nm_d_invalidate_fn g_d_invalidate;
static nm_iput_fn g_iput;
static nm_igrab_fn g_igrab;
static nm_d_find_alias_fn g_d_find_alias;
static nm_dput_fn g_dput;
static nm_shrink_dcache_parent_fn g_shrink_dcache_parent;
static nm_d_hash_lookup_fn g_d_hash_lookup;
static nm_generic_permission_fn g_generic_permission;
static nm_inode_getsec_fn g_inode_getsecurity;
static nm_inode_setsec_fn g_inode_setsecurity;
static nm_getsecctx_fn g_getsecctx;
static nm_notifysecctx_fn g_notifysecctx;
static nm_release_secctx_fn g_release_secctx;
static nm_getsecid_fn g_getsecid;
static nm_proc_create_fn g_proc_create;
static nm_proc_remove_fn g_proc_remove;
static nm_kmalloc_fn g_kmalloc;
static nm_kfree_fn g_kfree;
static nm_spin_lock_fn g_spin_lock;
static nm_spin_unlock_fn g_spin_unlock;
static nm_generic_fillattr_fn g_generic_fillattr;
static nm_msleep_fn g_msleep;
static nm_make_bad_inode_fn g_make_bad_inode;
static nm_clear_inode_fn g_clear_inode;
static void *g_evict_fns[4];
static void *g_drop_fns[4];
static void *g_kernfs_sops;
static nm_truncate_pages_fn g_truncate_pages;
static nm_mutex_init_fn g_mutex_init;
static nm_mutex_op_fn g_mutex_lock;
static nm_mutex_op_fn g_mutex_unlock;
static char g_cmd_mutex[64] __attribute__((aligned(16)));
static int g_cmd_mutex_ok;
static unsigned long g_str_bytes;   /* 已发布路径字符串字节数 */
static volatile u32 g_str_lock;

/* ------------------------------------------------------------------ */
/* 最小 libc，不依赖内核函数                                           */
/* ------------------------------------------------------------------ */

static void *nm_memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

static void *nm_memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    while (n--)
        *a++ = *b++;
    return d;
}

static size_t nm_strlen(const char *s)
{
    size_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int nm_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

#ifdef NM_GUARDED
static int nm_strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    if (!n)
        return 0;
    return (unsigned char)*a - (unsigned char)*b;
}
#endif

static char *nm_strdup(const char *s)
{
    size_t n;
    char *p;
    unsigned long fl = 0;
    int over;

    if (!s)
        return 0;
    n = nm_strlen(s) + 1;
    p = (char *)g_kmalloc(n, NM_GFP_KERNEL);
    if (!p)
        return 0;
    nm_memcpy(p, s, n);

    /* 字符串预算作为硬上限；接近满额时返回 NULL，不越过上限。 */
    if (g_spin_lock)
        fl = g_spin_lock((void *)&g_str_lock);
    over = n > NM_MAX_STRING_BYTES ||
           g_str_bytes > NM_MAX_STRING_BYTES - (unsigned long)n;
    if (!over)
        g_str_bytes += (unsigned long)n;
    if (g_spin_unlock)
        g_spin_unlock((void *)&g_str_lock, fl);
    if (over) {
        g_kfree(p);
        return 0;
    }
    return p;
}

static void nm_str_free(char **pp)
{
    char *p;
    unsigned long n, fl = 0;

    if (!pp || !(p = *pp))
        return;
    *pp = 0;
    n = (unsigned long)nm_strlen(p) + 1;
    if (g_spin_lock)
        fl = g_spin_lock((void *)&g_str_lock);
    if (g_str_bytes >= n)
        g_str_bytes -= n;
    if (g_spin_unlock)
        g_spin_unlock((void *)&g_str_lock, fl);
    g_kfree(p);
}

/* ------------------------------------------------------------------ */
/* 锁：优先使用内核 raw spinlock                                      */
/* ------------------------------------------------------------------ */

struct nm_lock {
    volatile u32 v;
};

static struct nm_lock g_rule_lock;
static struct nm_lock g_state_lock;
static struct nm_lock g_out_lock;
static struct nm_lock g_open_lock;

/* UID 例外表：命中后完全不重定向（对应 NoMount 的 nm uid add）。 */
#define NM_MAX_UID_EXCLUDE 256
static u32 g_uid_exclude[NM_MAX_UID_EXCLUDE];
static int g_uid_exclude_count;
static int g_block_isolated;

static unsigned long nm_lock_irqsave(struct nm_lock *l)
{
    if (g_spin_lock)
        return g_spin_lock((void *)&l->v);
    return 0;
}

static void nm_unlock_irqrestore(struct nm_lock *l, unsigned long fl)
{
    if (g_spin_unlock)
        g_spin_unlock((void *)&l->v, fl);
}

/* ------------------------------------------------------------------ */
/* 数据结构                                                            */
/* ------------------------------------------------------------------ */

struct nm_rule {
    struct nm_rule *next;
    char *system_path;
    char *actual_path;
    u32 flags;
    u32 uid_start, uid_end;
    u32 deny_start, deny_end;
    int active;
    void *inode;
    void *pinode;
};

struct nm_child {
    struct nm_child *next;
    char *name;
    char *actual_path;
    u32 flags;
    u32 uid_start, uid_end;
    u32 deny_start, deny_end;
    int active;
};

struct nm_entry {
    struct nm_entry *next;
    char *actual_path;
    void *backing;        /* 当前 UID 条目的 backing inode */
    void *bmnt;           /* xattr/修改使用的 backing 路径 */
    void *bdentry;
    u32 uid_start, uid_end;
    u32 deny_start, deny_end;
    int active;
};

struct nm_child_snap {
    int found;
    u32 flags;
    u32 uid_start, uid_end;
    u32 deny_start, deny_end;
    char actual_path[NM_PATH_MAX];
};

struct nm_state {
    u32 magic;
    u32 reserved;
    struct nm_state *next;
    void *inode;
    void *orig_iop;
    void *fake_iop;
    void *orig_fop;
    void *fake_fop;
    char *actual_path;          /* backing 路径 */
    void *sb;             /* synthetic 父 sb */
    char *system_path;          /* 原始系统路径 */
    void *backing;        /* synthetic DAC backing inode */
    void *parent_inode;   /* 删除规则用的父 inode */
    char name[NM_NAME_MAX]; /* synthetic 子项名 */
    u32 uid_start, uid_end, deny_start, deny_end;
    void *actual_dir_file;      /* replace 目录 backing fd */
    int synthetic;
    int active;
    int passthru;
    int is_dir;
    int replace_dir;
    int evicted;
    void *inode_ref;
    struct nm_entry *entries;
    struct nm_child *children;
};

struct nm_open {
    struct nm_open *next;
    void *file;
    void *rfile;
    void *inode;
    void *orig_fop;
    int refs;
    int dead;
    int synthetic;
};

static struct nm_state *g_states[NM_HASH];
static struct nm_open *g_opens[NM_HASH];
static struct nm_rule *g_rules;
static int g_rule_count;
static int g_internal;
static int g_rule_total;
static int g_child_total;
static int g_state_count;
static int g_open_count;
static int g_proc_open_count;
static struct nm_lock g_gate_lock;
static int g_inflight;
static int g_paused;
static int g_presets_ready;
static void nm_drop_preset_dentries(void);
/* security_inode_* mutation hook + xattr 读写替换 */
#define NM_MUT_HOOKS 12
static void *g_mut_targets[NM_MUT_HOOKS];
static void *g_mut_befores[NM_MUT_HOOKS];
static void *g_mut_afters[NM_MUT_HOOKS];
static int g_mut_count;
static int g_mut_ready;
static int g_unloading;
static int g_finalizing;
static int g_update_total;
static int g_synth_total;
#define NM_MAX_UPDATES 16384

static void nm_cmd_lock(void)
{
    if (g_cmd_mutex_ok)
        g_mutex_lock(g_cmd_mutex);
}

static void nm_cmd_unlock(void)
{
    if (g_cmd_mutex_ok)
        g_mutex_unlock(g_cmd_mutex);
}

static int g_active;
static int g_gat_depth;
static int g_open_depth;
static int g_iter_depth;
static int g_core_ready;
static unsigned int g_getattr_calls;


/* proc 输出 */
static char *g_out;
static unsigned int g_out_len;
static unsigned int g_out_cap;
static unsigned int g_out_pos;

/* 前置声明 */
static struct dentry *nm_lookup(struct inode *dir, struct dentry *dentry, unsigned int flags);
static int nm_getattr(const void *path, void *stat, u32 mask, unsigned int qflags);
static int nm_open(struct inode *inode, struct file *file);
static int nm_release(struct inode *inode, struct file *file);
static long nm_read(struct file *file, char __user *buf, size_t count, long *ppos);
static long nm_write(struct file *file, const char __user *buf, size_t count, long *ppos);
static long nm_llseek(struct file *file, long off, int whence);
static int nm_iterate(struct file *file, void *ctx);
static int nm_mmap(struct file *file, void *vma);
static long nm_read_iter(void *iocb, void *iter);
static long nm_write_iter(void *iocb, void *iter);
static int nm_fsync(struct file *file, long start, long end, int datasync);
static long nm_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
static long nm_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
static long nm_splice_read(struct file *file, long *ppos, void *pipe, size_t len, unsigned int flags);
static long nm_splice_write(void *pipe, struct file *file, long *ppos, size_t len, unsigned int flags);
static long nm_fallocate(struct file *file, int mode, long off, long len);
static long nm_copy_file_range(struct file *in, long in_off, struct file *out,
                               long out_off, size_t len, unsigned int flags);
static unsigned int nm_poll(struct file *file, void *wait);
static int nm_flush(struct file *file, void *id);
static long nm_fadvise(struct file *file, long start, long len, int advice);
static long nm_sendpage(struct file *file, void *page, int offset, size_t size,
                        long *ppos, int more);

/* ------------------------------------------------------------------ */
/* 辅助函数                                                            */
/* ------------------------------------------------------------------ */

static u32 nm_hash_ptr(const void *p)
{
    unsigned long v = (unsigned long)p;
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdUL;
    v ^= v >> 33;
    return (u32)(v & (NM_HASH - 1));
}

static struct nm_state *nm_state_get(void *inode)
{
    struct nm_state *s;
    u32 b = nm_hash_ptr(inode);
    __sync_synchronize();
    for (s = g_states[b]; s; s = s->next)
        if (s->inode == inode)
            return s;
    return 0;
}


static struct nm_state *nm_state_create(void *inode, int pin)
{
    struct nm_state *s;
    unsigned long fl;

    if (g_state_count >= NM_MAX_STATES)
        return 0;
    s = (struct nm_state *)g_kmalloc(sizeof(*s), NM_GFP_KERNEL);
    if (!s)
        return 0;
    nm_memset(s, 0, sizeof(*s));
    s->magic = NM_STATE_MAGIC;
    s->inode = inode;
    if (pin && g_igrab)
        s->inode_ref = g_igrab((struct inode *)inode);
    fl = nm_lock_irqsave(&g_state_lock);
    {
        u32 b = nm_hash_ptr(inode);
        s->next = g_states[b];
        __sync_synchronize();
        g_states[b] = s;
        g_state_count++;
    }
    nm_unlock_irqrestore(&g_state_lock, fl);
    return s;
}


static struct nm_open *nm_open_get(void *file)
{
    struct nm_open *o;
    u32 b = nm_hash_ptr(file);
    unsigned long fl = nm_lock_irqsave(&g_open_lock);

    for (o = g_opens[b]; o; o = o->next) {
        if (o->file == file && !o->dead) {
            o->refs++;
            nm_unlock_irqrestore(&g_open_lock, fl);
            return o;
        }
    }
    nm_unlock_irqrestore(&g_open_lock, fl);
    return 0;
}

static void nm_open_put(struct nm_open *o)
{
    unsigned long fl;
    void *rf = 0;
    int free_it = 0;

    if (!o)
        return;
    fl = nm_lock_irqsave(&g_open_lock);
    if (--o->refs == 0 && o->dead) {
        u32 b = nm_hash_ptr(o->file);
        struct nm_open **pp = &g_opens[b];
        while (*pp) {
            if (*pp == o) {
                *pp = o->next;
                g_open_count--;
                break;
            }
            pp = &(*pp)->next;
        }
        rf = o->rfile;
        free_it = 1;
    }
    nm_unlock_irqrestore(&g_open_lock, fl);
    if (free_it) {
        if (rf)
            g_fput((struct file *)rf);
        g_kfree(o);
    }
}

static int nm_open_set(void *file, void *rfile, void *orig_fop, int synthetic, void *inode)
{
    struct nm_open *o;
    u32 b;
    unsigned long fl;
    if (!file)
        return -NM_EINVAL;
    o = (struct nm_open *)g_kmalloc(sizeof(*o), NM_GFP_KERNEL);
    if (!o)
        return -NM_ENOMEM;
    o->file = file;
    o->rfile = rfile;
    o->inode = inode;
    o->orig_fop = orig_fop;
    o->synthetic = synthetic;
    o->refs = 1;      /* release() 持有的引用 */
    o->dead = 0;
    b = nm_hash_ptr(file);
    fl = nm_lock_irqsave(&g_open_lock);
    o->next = g_opens[b];
    g_opens[b] = o;
    g_open_count++;
    nm_unlock_irqrestore(&g_open_lock, fl);
    return 0;
}

static void nm_open_del(void *file)
{
    u32 b = nm_hash_ptr(file);
    struct nm_open *o, *found = 0;
    unsigned long fl = nm_lock_irqsave(&g_open_lock);

    for (o = g_opens[b]; o; o = o->next) {
        if (o->file == file && !o->dead) {
            found = o;
            o->dead = 1;
            break;
        }
    }
    nm_unlock_irqrestore(&g_open_lock, fl);
    if (found)
        nm_open_put(found);   /* 释放 release() 引用 */
}

/* fops / iops 访问 */
static void *nm_path_sb(struct nm_path *p)
{
    void *mnt = p ? p->mnt : 0;
    return mnt ? *(void **)((char *)mnt + 8) : 0;   /* mnt_sb */
}

static void *nm_inode_sb(void *inode) { return *(void **)((char *)inode + INODE_SB); }
static void *nm_inode_mapping(void *inode) { return *(void **)((char *)inode + INODE_MAPPING); }

/* 截断页前校验 inode->mapping->host；host 是 address_space 首成员。 */
static void *nm_inode_mapping_checked(void *inode)
{
    void *m = nm_inode_mapping(inode);
    if (!m || (unsigned long)m < 0xffff000000000000UL)
        return 0;
    if (*(void **)m != inode)
        return 0;
    return m;
}
static void *nm_inode_iop(void *inode) { return *(void **)((char *)inode + g_off_iop); }
static void *nm_inode_fop(void *inode) { return *(void **)((char *)inode + g_off_ifop); }
static void nm_inode_set_iop(void *inode, void *p) { *(void **)((char *)inode + g_off_iop) = p; }
static void nm_inode_set_fop(void *inode, void *p) { *(void **)((char *)inode + g_off_ifop) = p; }

static void *nm_fop_slot(void *fop, int slot)
{
    if (!fop)
        return 0;
    return ((void **)fop)[slot];
}

static void nm_fop_setslot(void *fop, int slot, void *fn)
{
    if (fop)
        ((void **)fop)[slot] = fn;
}

static void nm_sync_backing_pos(struct file *file, struct file *rf)
{
    struct nm_state *st = nm_state_get(*(void **)((char *)file + F_INODE));
    void *orig_llseek = st ? nm_fop_slot(st->orig_fop, FOP_LLSEEK) : 0;
    long cur;

    if (!rf || !orig_llseek)
        return;
    cur = ((long (*)(struct file *, long, int))(void *)orig_llseek)
        (file, 0, NM_SEEK_CUR);
    if (cur >= 0)
        g_vfs_llseek(rf, cur, NM_SEEK_SET);
}


static int g_orig_iterate_impl(struct file *file, void *ctx, struct nm_state *st);

static void *nm_iop_slot(void *iop, int slot)
{
    if (!iop)
        return 0;
    return ((void **)iop)[slot];
}

static void nm_iop_setslot(void *iop, int slot, void *fn)
{
    if (iop)
        ((void **)iop)[slot] = fn;
}

static u32 nm_inode_mode(void *inode) { return *(u16 *)inode; }
static u32 nm_inode_uid(void *inode) { return *(u32 *)((char *)inode + 4); }
static u32 nm_inode_gid(void *inode) { return *(u32 *)((char *)inode + 8); }

static void nm_inode_set_mode(void *inode, u32 mode) { *(u16 *)inode = (u16)mode; }
static void nm_inode_set_uid(void *inode, u32 uid) { *(u32 *)((char *)inode + 4) = uid; }
static void nm_inode_set_gid(void *inode, u32 gid) { *(u32 *)((char *)inode + 8) = gid; }

static void *nm_dentry_inode(void *dentry) { return *(void **)((char *)dentry + D_INODE); }
static void *nm_dentry_sb(void *dentry) { return *(void **)((char *)dentry + D_SB); }

/* synthetic inode 挂到 dentry 前，目录 inode、dentry、state 的 sb 必须一致。 */
static void *nm_lookup_sb(struct nm_state *st, void *dir, void *dentry)
{
    void *isb, *dsb;

    if (!dir || !dentry)
        return 0;
    isb = nm_inode_sb(dir);
    dsb = nm_dentry_sb(dentry);
    if (!isb || !dsb || isb != dsb) {
        printk("NullMount: sb mismatch inode=%px dentry=%px st=%px\n",
               isb, dsb, st ? st->sb : 0);
        return 0;
    }
    if (st && st->sb && st->sb != isb) {
        printk("NullMount: stale state sb=%px inode_sb=%px\n", st->sb, isb);
        return 0;
    }
    return isb;
}

static const char *nm_dentry_name(void *dentry)
{
    return *(const char **)((char *)dentry + D_NAME + 8);
}

static unsigned int nm_dentry_namelen(void *dentry)
{
    return *(u32 *)((char *)dentry + D_NAME + 4);
}

static int nm_name_eq(const char *a, unsigned int alen, const char *b)
{
    unsigned int i;
    if (!a || !b)
        return 0;
    for (i = 0; i < alen; i++)
        if (a[i] != b[i] || !b[i])
            return 0;
    return b[alen] == 0;
}

static int nm_uid_match(u32 start, u32 end, u32 deny_start, u32 deny_end, u32 uid)
{
    if (deny_start && uid >= deny_start && uid <= deny_end)
        return 0;
    if (start == 0 && end == 0)
        return 1;   /* NoMount 的 default 作用域：所有 UID */
    return uid >= start && uid <= end;
}

/* 规则作用域优先级：精确 UID > 范围 > all > default。 */
static int nm_uid_score(u32 start, u32 end)
{
    if (start == 0 && end == 0)
        return 0;
    if (start == 0 && end == 0xffffffffU)
        return 1;
    if (start == end)
        return 3;
    return 2;
}

/* 例外表命中或 isolated 屏蔽时，直接视为不重定向。 */
static int nm_uid_excluded(u32 uid)
{
    int i, found = 0;

    if (g_block_isolated && uid >= 90000 && uid <= 99999)
        return 1;
    for (i = 0; i < g_uid_exclude_count; i++) {
        if (g_uid_exclude[i] == uid) {
            found = 1;
            break;
        }
    }
    return found;
}

/* 调用方需持有 g_rule_lock。 */
static struct nm_entry *nm_entry_select_locked(struct nm_state *st, u32 uid)
{
    struct nm_entry *e, *best = 0;
    int best_score = -1;

    for (e = st->entries; e; e = e->next) {
        int score;
        if (!e->active ||
            !nm_uid_match(e->uid_start, e->uid_end, e->deny_start, e->deny_end, uid))
            continue;
        score = nm_uid_score(e->uid_start, e->uid_end);
        if (score >= best_score) {
            best_score = score;
            best = e;
        }
    }
    return best;
}

static struct nm_entry *nm_entry_select(struct nm_state *st, u32 uid)
{
    struct nm_entry *e;
    unsigned long fl;

    if (!st || st->magic != NM_STATE_MAGIC || !st->active)
        return 0;
    if (nm_uid_excluded(uid))
        return 0;
    fl = nm_lock_irqsave(&g_rule_lock);
    e = nm_entry_select_locked(st, uid);
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return e;
}

static int nm_state_has_entry_backing(struct nm_state *st)
{
    struct nm_entry *e;
    unsigned long fl;
    int found = 0;

    if (!st)
        return 0;
    fl = nm_lock_irqsave(&g_rule_lock);
    for (e = st->entries; e; e = e->next)
        if (e->active && e->backing) {
            found = 1;
            break;
        }
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return found;
}

static int nm_entry_copy(struct nm_state *st, u32 uid, char *out, int outlen)
{
    struct nm_entry *e;
    unsigned long fl;
    int ret = -NM_ENOENT;

    if (!st || st->magic != NM_STATE_MAGIC || !st->active)
        return -NM_ENOENT;
    if (nm_uid_excluded(uid))
        return -NM_ENOENT;

    fl = nm_lock_irqsave(&g_rule_lock);
    e = nm_entry_select_locked(st, uid);
    if (!e)
        goto out;
    if (!e->actual_path) {
        ret = -NM_ENOENT;
        goto out;
    }
    {
        int n = (int)nm_strlen(e->actual_path);
        if (n >= outlen) {
            ret = -NM_ENOSPC;
            goto out;
        }
        nm_memcpy(out, e->actual_path, (size_t)n + 1);
        ret = 0;
    }
out:
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return ret;
}

static struct nm_entry *nm_entry_add(struct nm_state *st, const char *actual_path,
                                     u32 uid_start, u32 uid_end,
                                     u32 deny_start, u32 deny_end)
{
    struct nm_entry *e, *ne;
    char *rp;
    void *backing = 0, *bmnt = 0, *bdentry = 0;
    unsigned long fl;

    ne = (struct nm_entry *)g_kmalloc(sizeof(*ne), NM_GFP_KERNEL);
    if (ne)
        nm_memset(ne, 0, sizeof(*ne));
    rp = actual_path ? nm_strdup(actual_path) : 0;

    if (actual_path && g_igrab) {
        int need = 1;
        struct nm_path bp;

        fl = nm_lock_irqsave(&g_rule_lock);
        for (e = st->entries; e; e = e->next)
            if (e->active && e->backing && e->bdentry && e->actual_path &&
                !nm_strcmp(e->actual_path, actual_path)) {
                need = 0;
                break;
            }
        nm_unlock_irqrestore(&g_rule_lock, fl);
        if (need) {
            nm_memset(&bp, 0, sizeof(bp));
            if (!g_kern_path(actual_path, 0, &bp)) {
                void *bi = bp.dentry ? nm_dentry_inode(bp.dentry) : 0;
                if (bi)
                    backing = g_igrab((struct inode *)bi);
                if (bi && backing) {
                    bmnt = bp.mnt;
                    bdentry = bp.dentry;
                } else {
                    g_path_put(&bp);
                }
            }
        }
    }

    fl = nm_lock_irqsave(&g_rule_lock);
    for (e = st->entries; e; e = e->next)
        if (e->uid_start == uid_start && e->uid_end == uid_end)
            break;
    if (!e && ne) {
        e = ne;
        ne = 0;
        e->next = st->entries;
        st->entries = e;
    }
    if (e) {
        if (!(e->actual_path && actual_path && !nm_strcmp(e->actual_path, actual_path))) {
            e->actual_path = rp;   /* 旧字符串保留，避免读者 UAF */
            rp = 0;
        }
        e->uid_start = uid_start;
        e->uid_end = uid_end;
        e->deny_start = deny_start;
        e->deny_end = deny_end;
        e->active = 1;
        if (backing) {
            e->backing = backing;
            backing = 0;
        }
        if (bdentry) {
            e->bmnt = bmnt;
            e->bdentry = bdentry;
            bmnt = bdentry = 0;
        }
    }
    nm_unlock_irqrestore(&g_rule_lock, fl);

    if (ne)
        g_kfree(ne);
    if (rp)
        g_kfree(rp);
    if (backing)
        g_iput((struct inode *)backing);
    if (bdentry) {
        struct nm_path p = { bmnt, bdentry };
        g_path_put(&p);
    }
    return e;
}

/* uid_filter=0 删除全部；=1 精确匹配 UID/deny。返回剩余条目数。 */
static int nm_entry_del(struct nm_state *st, u32 uid_start, u32 uid_end,
                        u32 deny_start, u32 deny_end, int uid_filter)
{
    struct nm_entry *e;
    unsigned long fl;
    int left = 0;

    fl = nm_lock_irqsave(&g_rule_lock);
    for (e = st->entries; e; e = e->next) {
        if (!e->active)
            continue;
        if (!uid_filter ||
            (e->uid_start == uid_start && e->uid_end == uid_end &&
             e->deny_start == deny_start && e->deny_end == deny_end))
            e->active = 0;
        if (e->active)
            left++;
    }
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return left;
}

static int nm_state_ok(const struct nm_state *st, const void *inode)
{
    return st && st->magic == NM_STATE_MAGIC && st->inode == inode;
}

/* 调用方需持有 g_rule_lock。 */
static struct nm_child *nm_child_select_locked(struct nm_state *st, const char *name,
                                               unsigned int len, u32 uid)
{
    struct nm_child *c, *best = 0;
    int best_score = -1;

    for (c = st->children; c; c = c->next) {
        int score;
        if (!c->active || !nm_name_eq(name, len, c->name))
            continue;
        if (!nm_uid_match(c->uid_start, c->uid_end, c->deny_start, c->deny_end, uid))
            continue;
        score = nm_uid_score(c->uid_start, c->uid_end);
        if (score >= best_score) {
            best_score = score;
            best = c;
        }
    }
    return best;
}

static int nm_child_copy(struct nm_state *st, const char *name, unsigned int len,
                         u32 uid, struct nm_child_snap *out)
{
    struct nm_child *c;
    unsigned long fl;

    nm_memset(out, 0, sizeof(*out));
    if (!st || st->magic != NM_STATE_MAGIC || !st->active)
        return -NM_ENOENT;
    if (nm_uid_excluded(uid))
        return -NM_ENOENT;

    fl = nm_lock_irqsave(&g_rule_lock);
    c = nm_child_select_locked(st, name, len, uid);
    if (!c) {
        nm_unlock_irqrestore(&g_rule_lock, fl);
        return -NM_ENOENT;
    }
    out->found = 1;
    out->flags = c->flags;
    out->uid_start = c->uid_start;
    out->uid_end = c->uid_end;
    out->deny_start = c->deny_start;
    out->deny_end = c->deny_end;
    if (c->actual_path) {
        int n = (int)nm_strlen(c->actual_path);
        if (n >= (int)sizeof(out->actual_path)) n = (int)sizeof(out->actual_path) - 1;
        nm_memcpy(out->actual_path, c->actual_path, (size_t)n);
        out->actual_path[n] = 0;
    }
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return 0;
}

static int nm_path_valid(const char *p)
{
    size_t n, i;
    if (!p || p[0] != '/')
        return 0;
    n = nm_strlen(p);
    if (n < 2 || n >= NM_PATH_MAX)
        return 0;
    if (p[n - 1] == '/')
        return 0;
    for (i = 1; i < n; i++) {
        if (p[i] == '/' && p[i - 1] == '/')
            return 0;
    }
    for (i = 0; i < n; ) {
        size_t j = i + 1;
        size_t len;
        while (j < n && p[j] != '/')
            j++;
        len = j - i - 1;
        if (len == 1 && p[i + 1] == '.')
            return 0;
        if (len == 2 && p[i + 1] == '.' && p[i + 2] == '.')
            return 0;
        i = j;
    }
    return 1;
}

static void nm_split_path(const char *path, char *dir, char *base)
{
    int n = (int)nm_strlen(path);
    int i;

    if (n <= 0) {
        dir[0] = '/';
        dir[1] = 0;
        base[0] = 0;
        return;
    }
    for (i = n - 1; i >= 0; i--) {
        if (path[i] == '/') {
            int dn = i ? i : 1;
            int bn = n - i;
            nm_memcpy(dir, path, (size_t)dn);
            dir[dn] = 0;
            if (bn > NM_NAME_MAX)
                bn = NM_NAME_MAX;
            nm_memcpy(base, path + i + 1, (size_t)bn);
            base[bn ? bn - 1 : 0] = 0;
            return;
        }
    }
    dir[0] = '/';
    dir[1] = 0;
    base[0] = 0;
}

static void *nm_path_inode(const void *path)
{
    void *dentry = *(void **)((char *)path + PATH_DENTRY);
    return dentry ? nm_dentry_inode(dentry) : 0;
}

/* ------------------------------------------------------------------ */
/* 输出缓冲                                                            */
/* ------------------------------------------------------------------ */

static int nm_out_reset(void)
{
    unsigned long fl = nm_lock_irqsave(&g_out_lock);
    if (g_out)
        g_kfree(g_out);
    g_out = 0;
    g_out_len = 0;
    g_out_pos = 0;
    g_out_cap = 0;
    nm_unlock_irqrestore(&g_out_lock, fl);
    return 0;
}

static int nm_out_append(const char *s, unsigned int n)
{
    if (!s || !n)
        return 0;
    if (n > 0xffffffffU - g_out_len - 1)
        return -NM_ENOMEM;
    {
        unsigned int need = g_out_len + n + 1;
        if (need > g_out_cap) {
            unsigned int cap = g_out_cap ? g_out_cap : 256;
            char *np;
            while (cap < need) {
                if (cap > 0x7fffffffU) {
                    cap = need;
                    break;
                }
                cap <<= 1;
            }
            np = (char *)g_kmalloc(cap, NM_GFP_KERNEL);
            if (!np)
                return -NM_ENOMEM;
            if (g_out && g_out_len)
                nm_memcpy(np, g_out, g_out_len);
            if (g_out)
                g_kfree(g_out);
            g_out = np;
            g_out_cap = cap;
        }
    }
    nm_memcpy(g_out + g_out_len, s, n);
    g_out_len += n;
    g_out[g_out_len] = 0;
    return 0;
}

static int nm_out_str(const char *s) { return nm_out_append(s, (unsigned int)nm_strlen(s)); }

static int nm_out_hex(unsigned long v)
{
    static const char hex[] = "0123456789abcdef";
    char b[19];
    int i;
    b[0] = '0';
    b[1] = 'x';
    for (i = 0; i < 16; i++)
        b[2 + i] = hex[(v >> (60 - 4 * i)) & 0xf];
    b[18] = 0;
    return nm_out_str(b);
}

static int nm_out_int(unsigned int v)
{
    char b[16];
    int i = 15;
    b[i] = 0;
    if (!v) {
        b[--i] = '0';
    } else {
        while (v && i > 0) {
            b[--i] = (char)('0' + (v % 10));
            v /= 10;
        }
    }
    return nm_out_str(b + i);
}

/* ------------------------------------------------------------------ */
/* 规则表                                                              */
/* ------------------------------------------------------------------ */

static int nm_rule_add_child(struct nm_state *st, const char *name,
                             const char *actual_path, u32 flags,
                             u32 uid_start, u32 uid_end,
                             u32 deny_start, u32 deny_end)
{
    struct nm_child *c, *nc;
    char *nn, *nr;
    unsigned long fl;
    int ret = 0;

    nn = nm_strdup(name);
    nr = actual_path ? nm_strdup(actual_path) : 0;
    nc = (struct nm_child *)g_kmalloc(sizeof(*nc), NM_GFP_KERNEL);
    if (nc)
        nm_memset(nc, 0, sizeof(*nc));

    fl = nm_lock_irqsave(&g_rule_lock);
    for (c = st->children; c; c = c->next) {
        if (nm_name_eq(name, (unsigned int)nm_strlen(name), c->name) &&
            c->uid_start == uid_start && c->uid_end == uid_end)
            break;
    }
    if (c) {
        c->flags = flags;
        c->active = 1;
        c->uid_start = uid_start;
        c->uid_end = uid_end;
        c->deny_start = deny_start;
        c->deny_end = deny_end;
        if (!(c->actual_path && actual_path && !nm_strcmp(c->actual_path, actual_path))) {
            c->actual_path = nr;   /* 旧字符串保留 */
            nr = 0;
        }
    } else if (g_child_total >= NM_MAX_TOTAL) {
        ret = -NM_ENOSPC;
    } else if (nc && nn) {
        nc->name = nn;
        nc->actual_path = nr;
        nc->flags = flags;
        nc->uid_start = uid_start;
        nc->uid_end = uid_end;
        nc->deny_start = deny_start;
        nc->deny_end = deny_end;
        nc->active = 1;
        nc->next = st->children;
        st->children = nc;
        nc = 0;
        nn = 0;
        nr = 0;
        g_child_total++;
    } else {
        ret = -NM_ENOMEM;
    }
    nm_unlock_irqrestore(&g_rule_lock, fl);

    if (nc)
        g_kfree(nc);
    if (nn)
        g_kfree(nn);
    if (nr)
        g_kfree(nr);
    return ret;
}

/* ------------------------------------------------------------------ */
/* 卸载 gate：阻止新 hook，等待在途 hook                              */
/* ------------------------------------------------------------------ */

static int nm_gate_enter(void)
{
    unsigned long fl = nm_lock_irqsave(&g_gate_lock);
    int ret = 0;

    if (g_finalizing || g_paused)
        ret = -NM_EIO;
    else
        g_inflight++;
    nm_unlock_irqrestore(&g_gate_lock, fl);
    return ret;
}

static void nm_gate_leave(void)
{
    unsigned long fl = nm_lock_irqsave(&g_gate_lock);
    if (g_inflight > 0)
        g_inflight--;
    nm_unlock_irqrestore(&g_gate_lock, fl);
}

static void nm_gate_close(void)
{
    unsigned long fl = nm_lock_irqsave(&g_gate_lock);
    g_finalizing = 1;
    nm_unlock_irqrestore(&g_gate_lock, fl);
}

/* ------------------------------------------------------------------ */
/* 命名空间 mutation 保护                                              */
/* ------------------------------------------------------------------ */

static int nm_mut_virtual_inode(void *inode)
{
    struct nm_state *st;

    if (!inode)
        return 0;
    st = nm_state_get(inode);
    if (!nm_state_ok(st, inode) || !st->active)
        return 0;
    return st->synthetic || st->actual_path;
}

static int nm_mut_rule_name(struct nm_state *st, void *dentry)
{
    const char *name;
    unsigned int len;
    struct nm_child *c;
    unsigned long fl;
    int hit = 0;

    if (!st || !dentry)
        return 0;
    name = nm_dentry_name(dentry);
    len = nm_dentry_namelen(dentry);
    if (!name || !len)
        return 0;
    fl = nm_lock_irqsave(&g_rule_lock);
    for (c = st->children; c; c = c->next)
        if (c->active && nm_name_eq(name, len, c->name)) {
            hit = 1;
            break;
        }
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return hit;
}

/* 父 state 可能是仅含文件子项的真实目录、重定向目录或 synthetic 目录；
 * 只有第一种允许普通名字透传到原文件系统。 */
static int nm_mut_parent(void *dir, void *dentry)
{
    struct nm_state *st;

    if (!dir)
        return 0;
    st = nm_state_get(dir);
    if (!nm_state_ok(st, dir) || !st->active)
        return 0;
    if (st->synthetic || (st->is_dir && st->actual_path))
        return 1;
    if (nm_mut_rule_name(st, dentry))
        return 1;
    if (dentry && nm_mut_virtual_inode(nm_dentry_inode(dentry)))
        return 1;
    return 0;
}

static void nm_mut_create(hook_fargs3_t *a, void *u)
{
    int g;
    (void)u;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    if (nm_mut_parent((void *)a->arg0, (void *)a->arg1)) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EPERM;
    }
    nm_gate_leave();
}

static void nm_mut_link(hook_fargs3_t *a, void *u)
{
    int g;
    (void)u;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    if (nm_mut_virtual_inode(nm_dentry_inode((void *)a->arg0)) ||
        nm_mut_parent((void *)a->arg1, (void *)a->arg2)) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EPERM;
    }
    nm_gate_leave();
}

static void nm_mut_remove(hook_fargs2_t *a, void *u)
{
    int g;
    (void)u;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    if (nm_mut_parent((void *)a->arg0, (void *)a->arg1)) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EPERM;
    }
    nm_gate_leave();
}

static void nm_mut_rename(hook_fargs5_t *a, void *u)
{
    int g;
    (void)u;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    if (nm_mut_parent((void *)a->arg0, (void *)a->arg1) ||
        nm_mut_parent((void *)a->arg2, (void *)a->arg3)) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EPERM;
    }
    nm_gate_leave();
}

static void nm_mut_mkdir(hook_fargs3_t *a, void *u)
{
    nm_mut_create(a, u);
}

static void nm_mut_symlink(hook_fargs3_t *a, void *u)
{
    nm_mut_create(a, u);
}

static void nm_mut_mknod(hook_fargs4_t *a, void *u)
{
    int g;
    (void)u;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    if (nm_mut_parent((void *)a->arg0, (void *)a->arg1)) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EPERM;
    }
    nm_gate_leave();
}

static void nm_xattr_before(hook_fargs4_t *a, unsigned int dentry_arg)
{
    struct nm_state *st;
    struct nm_entry *e;
    struct dentry *d;
    int g;

    a->local.data0 = 0;
    a->local.data1 = 0;
    d = (struct dentry *)a->args[dentry_arg];
    if (!d)
        return;
    st = nm_state_get(nm_dentry_inode(d));
    if (!nm_state_ok(st, nm_dentry_inode(d)) || !st->active)
        return;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    a->local.data0 = 1;
    e = nm_entry_select(st, (u32)current_uid());
    if (e && e->bdentry)
        a->args[dentry_arg] = (uint64_t)e->bdentry;
}

static void nm_xattr_after(hook_fargs4_t *a, void *u)
{
    (void)u;
    if (a->local.data0) {
        /* data0==2 表示 xattr 写；只有写 hook 持有源 mount 写引用。
         * 读 hook 的 data1 是残留栈数据，绝不能读取。 */
        if (a->local.data0 == 2 && a->local.data1) {
            void *mnt = (void *)a->local.data1;
            a->local.data1 = 0;
            if (g_mnt_drop_write)
                g_mnt_drop_write(mnt);
        }
        a->local.data1 = 0;
        a->local.data0 = 0;
        nm_gate_leave();
    }
}

static void nm_xattr_get(hook_fargs4_t *a, void *u)
{
    (void)u;
    nm_xattr_before(a, 0);
}

static void nm_xattr_list(hook_fargs3_t *a, void *u)
{
    (void)u;
    nm_xattr_before(a, 0);
}

/* 选择 xattr 写的 backing entry。同 sb 复用外层写引用；跨 sb 额外取得
 * 源 mount 写引用，避免与 freezer 互等。 */
static int nm_xattr_write_entry(struct nm_state *st, struct dentry *d,
                                struct nm_entry **out, int *need_write)
{
    struct nm_entry *e;
    struct nm_state *bst;
    void *bi;

    if (!st || !d || !out || !need_write)
        return -NM_EOPNOTSUPP;
    *need_write = 0;
    e = nm_entry_select(st, (u32)current_uid());
    if (!e || !e->backing || !e->bdentry || e->backing == st->inode)
        return -NM_EOPNOTSUPP;
    if (nm_dentry_sb(d) != nm_dentry_sb(e->bdentry)) {
        if (!e->bmnt || !g_mnt_want_write || !g_mnt_drop_write)
            return -NM_EOPNOTSUPP;
        *need_write = 1;
    }
    bi = nm_dentry_inode(e->bdentry);
    if (!bi || bi == st->inode)
        return -NM_EOPNOTSUPP;
    bst = nm_state_get(bi);
    if (bst && nm_state_ok(bst, bi) && bst->active)
        return -NM_ELOOP;
    *out = e;
    return 0;
}

static void nm_xattr_write_before(hook_fargs5_t *a, int setting)
{
    struct nm_entry *e = 0;
    struct nm_state *st;
    struct dentry *d;
    const char *name;
    void *inode;
    int g, r, need_write = 0;

    a->local.data0 = 0;
    a->local.data1 = 0;
    d = (struct dentry *)a->args[0];
    if (!d)
        return;
    inode = nm_dentry_inode(d);
    st = nm_state_get(inode);
    if (!nm_state_ok(st, inode) || !st->active)
        return;
    if (a->skip_origin && (long)a->ret < 0)
        return;
    name = (const char *)a->args[1];
    if (!name)
        return;
    g = nm_gate_enter();
    if (g) {
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)g;
        return;
    }
    r = nm_xattr_write_entry(st, d, &e, &need_write);
    if (r) {
        nm_gate_leave();
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)r;
        return;
    }
    /* cap_convert_nscap 只按虚拟 inode 的 sb 转换；跨 sb 不再转发。 */
    if (setting && !nm_strcmp(name, "security.capability") &&
        nm_dentry_sb(d) != nm_dentry_sb(e->bdentry)) {
        nm_gate_leave();
        a->skip_origin = 1;
        a->ret = (uint64_t)(long)-NM_EOPNOTSUPP;
        return;
    }
    if (need_write) {
        r = g_mnt_want_write(e->bmnt);
        if (r) {
            nm_gate_leave();
            a->skip_origin = 1;
            a->ret = (uint64_t)(long)r;
            return;
        }
        a->local.data1 = (uint64_t)e->bmnt;
    }
    a->local.data0 = 2;
    a->args[0] = (uint64_t)e->bdentry;
}

static void nm_xattr_set(hook_fargs5_t *a, void *u)
{
    (void)u;
    nm_xattr_write_before(a, 1);
}

static void nm_xattr_remove(hook_fargs2_t *a, void *u)
{
    (void)u;
    nm_xattr_write_before((hook_fargs5_t *)a, 0);
}

static int nm_mut_install(void)
{
    static const char *const names[NM_MUT_HOOKS] = {
        "security_inode_create", "security_inode_link",
        "security_inode_unlink", "security_inode_symlink",
        "security_inode_mkdir", "security_inode_rmdir",
        "security_inode_mknod", "security_inode_rename",
        "vfs_getxattr", "listxattr", "vfs_setxattr", "vfs_removexattr",
    };
    static const int counts[NM_MUT_HOOKS] = {
        3, 3, 2, 3, 3, 2, 4, 5, 4, 3, 5, 2
    };
    static void *const befores[NM_MUT_HOOKS] = {
        (void *)nm_mut_create, (void *)nm_mut_link,
        (void *)nm_mut_remove, (void *)nm_mut_symlink,
        (void *)nm_mut_mkdir, (void *)nm_mut_remove,
        (void *)nm_mut_mknod, (void *)nm_mut_rename,
        (void *)nm_xattr_get, (void *)nm_xattr_list,
        (void *)nm_xattr_set, (void *)nm_xattr_remove,
    };
    static void *const afters[NM_MUT_HOOKS] = {
        0, 0, 0, 0, 0, 0, 0, 0,
        (void *)nm_xattr_after, (void *)nm_xattr_after,
        (void *)nm_xattr_after, (void *)nm_xattr_after,
    };
    int i;

    if (g_mut_ready)
        return 0;
    for (i = 0; i < NM_MUT_HOOKS; i++) {
        void *t = (void *)kallsyms_lookup_name(names[i]);
        int rc;
        if (!t) {
            printk("NullMount: missing hook target %s\n", names[i]);
            goto fail;
        }
        rc = (int)hook_wrap(t, counts[i], befores[i], afters[i], 0);
        if (rc) {
            printk("NullMount: hook_wrap %s failed %d\n", names[i], rc);
            goto fail;
        }
        g_mut_targets[i] = t;
        g_mut_befores[i] = befores[i];
        g_mut_afters[i] = afters[i];
        g_mut_count = i + 1;
    }
    g_mut_ready = 1;
    printk("NullMount: guards installed (mutation + xattr read/write)\n");
    return 0;
fail:
    for (i = 0; i < g_mut_count; i++)
        hook_unwrap_remove(g_mut_targets[i], g_mut_befores[i],
                           g_mut_afters[i], 1);
    g_mut_count = 0;
    return -NM_ENOSYS;
}

static void nm_mut_uninstall(void)
{
    int i;

    for (i = 0; i < g_mut_count; i++)
        hook_unwrap_remove(g_mut_targets[i], g_mut_befores[i],
                           g_mut_afters[i], 1);
    g_mut_count = 0;
    g_mut_ready = 0;
}

static struct dentry *nm_lookup_gate(struct inode *dir, struct dentry *dentry,
                                     unsigned int flags)
{
    struct dentry *r;
    if (nm_gate_enter())
        return (struct dentry *)(long)(-NM_EIO);
    r = nm_lookup(dir, dentry, flags);
    nm_gate_leave();
    return r;
}

static int nm_getattr_gate(const void *path, void *stat, u32 mask, unsigned int qflags)
{
    int r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_getattr(path, stat, mask, qflags);
    nm_gate_leave();
    return r;
}

static int nm_open_gate(struct inode *inode, struct file *file)
{
    int r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_open(inode, file);
    nm_gate_leave();
    return r;
}

static int nm_release_gate(struct inode *inode, struct file *file)
{
    int r;
    if (nm_gate_enter())
        return 0;
    r = nm_release(inode, file);
    nm_gate_leave();
    return r;
}

static long nm_read_gate(struct file *file, char __user *buf, size_t count, long *ppos)
{
    long r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_read(file, buf, count, ppos);
    nm_gate_leave();
    return r;
}

static long nm_write_gate(struct file *file, const char __user *buf, size_t count, long *ppos)
{
    long r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_write(file, buf, count, ppos);
    nm_gate_leave();
    return r;
}

static long nm_llseek_gate(struct file *file, long off, int whence)
{
    long r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_llseek(file, off, whence);
    nm_gate_leave();
    return r;
}

static int nm_iterate_gate(struct file *file, void *ctx)
{
    int r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_iterate(file, ctx);
    nm_gate_leave();
    return r;
}

static int nm_mmap_gate(struct file *file, void *vma)
{
    int r;
    if (nm_gate_enter())
        return -NM_EIO;
    r = nm_mmap(file, vma);
    nm_gate_leave();
    return r;
}

static void nm_release_entry_backings(struct nm_state *st)
{
    struct nm_entry *e;

    if (!st)
        return;
    for (e = st->entries; e; e = e->next) {
        if (e->backing) {
            g_iput((struct inode *)e->backing);
            e->backing = 0;
        }
        if (e->bdentry) {
            struct nm_path p = { e->bmnt, e->bdentry };
            g_path_put(&p);
            e->bmnt = e->bdentry = 0;
        }
    }
}

static int nm_permission_gate(struct inode *inode, int mask)
{
    struct nm_state *st;
    int r;

    if (mask & 0x80)  /* MAY_NOT_BLOCK：RCU walk 需重试 */
        return -NM_ECHILD;
    if (nm_gate_enter())
        return -NM_EIO;
    st = nm_state_get(inode);
    if (!nm_state_ok(st, inode) || !st->active) {
        r = -NM_EIO;
    } else {
        u32 uid = (u32)current_uid();
        struct nm_entry *e = nm_entry_select(st, uid);
        if (e && e->backing)
            r = g_generic_permission(e->backing, mask);
        else if (st->backing)
            r = g_generic_permission(st->backing, mask);
        else
            r = g_generic_permission(inode, mask);
    }
    nm_gate_leave();
    return r;
}

static int nm_setattr_gate(struct dentry *dentry, void *attr)
{
    struct nm_state *st;
    struct nm_entry *e;
    struct nm_path p;
    u32 valid;
    long long size;
    int r;

    if (!dentry || !attr)
        return -NM_EOPNOTSUPP;
    st = nm_state_get(nm_dentry_inode(dentry));
    if (!nm_state_ok(st, nm_dentry_inode(dentry)) || !st->active)
        return -NM_EOPNOTSUPP;
    valid = *(u32 *)attr;
    if (valid & ~NM_ATTR_META_OK)
        return -NM_EOPNOTSUPP;
    if (!(valid & (NM_ATTR_MODE | NM_ATTR_UID | NM_ATTR_GID | NM_ATTR_SIZE |
                   NM_ATTR_ATIME | NM_ATTR_MTIME | NM_ATTR_CTIME |
                   NM_ATTR_TOUCH)))
        return 0;
    e = nm_entry_select(st, (u32)current_uid());
    if (!e || !e->bmnt || !e->bdentry || e->backing == st->inode)
        return -NM_EOPNOTSUPP;
    if (nm_gate_enter())
        return -NM_EIO;

    if (valid & NM_ATTR_SIZE && !(valid & (NM_ATTR_MODE | NM_ATTR_UID |
                                           NM_ATTR_GID | NM_ATTR_ATIME |
                                           NM_ATTR_MTIME | NM_ATTR_CTIME |
                                           NM_ATTR_TOUCH))) {
        size = *(long long *)((char *)attr + 16);   /* iattr::ia_size */
        if (size < 0) {
            nm_gate_leave();
            return -NM_EINVAL;
        }
        p.mnt = e->bmnt;
        p.dentry = e->bdentry;
        r = g_vfs_truncate(&p, size);
        nm_gate_leave();
        return r;
    }

    if (!g_down_write || !g_up_write ||
        (!g_notify_change && !g_notify_change2)) {
        nm_gate_leave();
        return -NM_EOPNOTSUPP;
    }
    g_down_write((char *)e->backing + INODE_RWSEM);
    if (g_notify_change2)
        r = g_notify_change2(e->bmnt, e->bdentry, attr, 0);
    else
        r = g_notify_change(e->bdentry, attr, 0);
    g_up_write((char *)e->backing + INODE_RWSEM);
    nm_gate_leave();
    return r;
}

static int nm_setattr_gate2(void *mnt, struct dentry *dentry, void *attr)
{
    (void)mnt;
    return nm_setattr_gate(dentry, attr);
}

/* delayed_call 布局：用于移交重写后的 symlink 字符串所有权。 */
struct nm_delayed_call {
    void (*fn)(void *);
    void *arg;
};

static int nm_is_err_ptr(const void *p)
{
    return (unsigned long)p >= (unsigned long)-4095UL;
}

static void nm_put_link_buf(void *p)
{
    if (p)
        g_kfree(p);
}

/* 相对 backing symlink 按 backing 目录解析，返回 delayed_call 持有的
 * 绝对路径；失败时保留原字符串。 */
static const char *nm_link_absolute(struct nm_entry *e, const char *target,
                                    void *done)
{
    struct nm_delayed_call *dc = (struct nm_delayed_call *)done;
    struct nm_path p;
    char *pbuf, *parent, *slash, *out;
    size_t plen, tlen, total, pos;
    int need_slash;

    if (!e || !e->bmnt || !e->bdentry || !target || !target[0] ||
        target[0] == '/' || !dc || !g_d_path)
        return target;
    p.mnt = e->bmnt;
    p.dentry = e->bdentry;
    pbuf = (char *)g_kmalloc(NM_LINK_PATH_MAX, NM_GFP_KERNEL);
    if (!pbuf)
        return target;
    parent = g_d_path(&p, pbuf, NM_LINK_PATH_MAX);
    if (nm_is_err_ptr(parent) || !parent) {
        g_kfree(pbuf);
        return target;
    }
    plen = nm_strlen(parent);
    tlen = nm_strlen(target);
    slash = 0;
    for (pos = 0; pos < plen; pos++)
        if (parent[pos] == '/')
            slash = parent + pos;
    if (!slash || !tlen) {
        g_kfree(pbuf);
        return target;
    }
    *slash = 0;
    plen = (size_t)(slash - parent);
    if (plen == 0) {
        parent[0] = '/';
        parent[1] = 0;
        plen = 1;
    }
    need_slash = !(plen == 1 && parent[0] == '/');
    total = plen + (need_slash ? 1 : 0) + tlen + 1;
    if (total > NM_LINK_BUF_MAX) {
        g_kfree(pbuf);
        return target;
    }
    out = (char *)g_kmalloc(total, NM_GFP_KERNEL);
    if (!out) {
        g_kfree(pbuf);
        return target;
    }
    nm_memcpy(out, parent, plen);
    pos = plen;
    if (need_slash)
        out[pos++] = '/';
    nm_memcpy(out + pos, target, tlen + 1);

    /* backing get_link 可能持有返回页/字符串。 */
    if (dc->fn)
        dc->fn(dc->arg);
    dc->fn = nm_put_link_buf;
    dc->arg = out;
    g_kfree(pbuf);
    return out;
}

static const char *nm_get_link(struct dentry *dentry, struct inode *inode,
                               void *done)
{
    struct nm_state *st;
    struct nm_entry *e;
    const char *r;

    if (!dentry)
        return (const char *)(long)(-NM_ECHILD);   /* RCU walk 重试 ref-walk */
    if (!inode || nm_dentry_inode(dentry) != inode || !g_vfs_get_link) {
        return (const char *)(long)(-NM_EOPNOTSUPP);
    }
    st = nm_state_get(inode);
    if (!nm_state_ok(st, inode) || !st->active) {
        return (const char *)(long)(-NM_EIO);
    }
    e = nm_entry_select(st, (u32)current_uid());
    if (!e || !e->bdentry) {
        return (const char *)(long)(-NM_EOPNOTSUPP);
    }
    if (nm_gate_enter())
        return (const char *)(long)(-NM_EIO);
    r = g_vfs_get_link(e->bdentry, done);
    if (r && !nm_is_err_ptr(r) && r[0] != '/')
        r = nm_link_absolute(e, r, done);
    nm_gate_leave();
    return r;
}

static void nm_install_link(struct nm_state *st)
{
    void *fn = 0;

    if (!st || !st->fake_iop)
        return;
    if (g_vfs_get_link &&
        (nm_inode_mode(st->inode) & NM_S_IFMT) == NM_S_IFLNK &&
        (st->synthetic || nm_state_has_entry_backing(st)))
        fn = (void *)nm_get_link;
    else if (st->orig_iop)
        fn = nm_iop_slot(st->orig_iop, IOP_GET_LINK);
    nm_iop_setslot(st->fake_iop, IOP_GET_LINK, fn);
}

static void nm_install_permission(struct nm_state *st)
{
    void *fn = 0;
    int backed;

    if (!st || !st->fake_iop)
        return;
    backed = st->synthetic || nm_state_has_entry_backing(st);
    if (backed) {
        if (g_generic_permission) {
            fn = (void *)nm_permission_gate;
            /* IOP_FASTPERM 会让 do_inode_permission 绕过 i_op。 */
            *(u16 *)((char *)st->inode + INODE_OPFLAGS) &= ~IOP_FASTPERM;
        } else if (st->orig_iop) {
            fn = nm_iop_slot(st->orig_iop, IOP_PERMISSION);
        }
    } else if (st->orig_iop) {
        fn = nm_iop_slot(st->orig_iop, IOP_PERMISSION);
    }
    nm_iop_setslot(st->fake_iop, IOP_PERMISSION, fn);
    if (backed) {
        /* size 走 backing vfs_truncate；mode/uid/gid/times 走 notify_change。 */
        nm_iop_setslot(st->fake_iop, IOP_SETATTR, (void *)nm_setattr_gate);
        nm_iop_setslot(st->fake_iop, IOP_SETATTR2, (void *)nm_setattr_gate2);
    } else if (st->orig_iop) {
        nm_iop_setslot(st->fake_iop, IOP_SETATTR,
                       nm_iop_slot(st->orig_iop, IOP_SETATTR));
        nm_iop_setslot(st->fake_iop, IOP_SETATTR2,
                       nm_iop_slot(st->orig_iop, IOP_SETATTR2));
    }
}

static void nm_install_dir_ops(struct nm_state *st)
{
    void *inode = st->inode;
    void *orig_iop = nm_inode_iop(inode);
    void *orig_fop = nm_inode_fop(inode);
    void *fake_iop = 0, *fake_fop = 0;

    st->is_dir = 1;
    if (!st->fake_iop) {
        fake_iop = g_kmalloc(IOP_ALLOC_SLOTS * sizeof(void *), NM_GFP_KERNEL);
        if (!fake_iop)
            return;
        nm_memset(fake_iop, 0, IOP_ALLOC_SLOTS * sizeof(void *));
        if (orig_iop)
            nm_memcpy(fake_iop, orig_iop, IOP_SLOTS * sizeof(void *));
        nm_iop_setslot(fake_iop, IOP_LOOKUP, (void *)nm_lookup_gate);
        st->orig_iop = orig_iop;
        st->fake_iop = fake_iop;
    }
    nm_install_permission(st);
    nm_install_link(st);
    nm_inode_set_iop(inode, st->fake_iop);

    if (!st->fake_fop) {
        fake_fop = g_kmalloc(FOP_ALLOC_SLOTS * sizeof(void *), NM_GFP_KERNEL);
        if (!fake_fop)
            return;
        nm_memset(fake_fop, 0, FOP_ALLOC_SLOTS * sizeof(void *));
        if (orig_fop)
            nm_memcpy(fake_fop, orig_fop, FOP_SLOTS * sizeof(void *));
        nm_fop_setslot(fake_fop, FOP_ITERATE, (void *)nm_iterate_gate);
        nm_fop_setslot(fake_fop, FOP_ITERATE_SHARED, (void *)nm_iterate_gate);
        nm_fop_setslot(fake_fop, FOP_OPEN, (void *)nm_open_gate);
        nm_fop_setslot(fake_fop, FOP_RELEASE, (void *)nm_release_gate);
        st->orig_fop = orig_fop;
        st->fake_fop = fake_fop;
    }
    nm_inode_set_fop(inode, st->fake_fop);
}

static void nm_install_file_ops(struct nm_state *st)
{
    void *inode = st->inode;
    void *orig_iop = nm_inode_iop(inode);
    void *orig_fop = nm_inode_fop(inode);
    void *fake_iop = 0, *fake_fop = 0;

    if (!st->fake_iop) {
        fake_iop = g_kmalloc(IOP_ALLOC_SLOTS * sizeof(void *), NM_GFP_KERNEL);
        if (!fake_iop)
            return;
        nm_memset(fake_iop, 0, IOP_ALLOC_SLOTS * sizeof(void *));
        if (orig_iop)
            nm_memcpy(fake_iop, orig_iop, IOP_SLOTS * sizeof(void *));
        nm_iop_setslot(fake_iop, (int)g_iop_getattr, (void *)nm_getattr_gate);
        st->orig_iop = orig_iop;
        st->fake_iop = fake_iop;
    }
    nm_install_permission(st);
    nm_install_link(st);
    nm_inode_set_iop(inode, st->fake_iop);

    if (!st->fake_fop) {
        fake_fop = g_kmalloc(FOP_ALLOC_SLOTS * sizeof(void *), NM_GFP_KERNEL);
        if (!fake_fop)
            return;
        nm_memset(fake_fop, 0, FOP_ALLOC_SLOTS * sizeof(void *));
        if (orig_fop)
            nm_memcpy(fake_fop, orig_fop, FOP_SLOTS * sizeof(void *));
        nm_fop_setslot(fake_fop, FOP_OPEN, (void *)nm_open_gate);
        nm_fop_setslot(fake_fop, FOP_RELEASE, (void *)nm_release_gate);
        nm_fop_setslot(fake_fop, FOP_READ, (void *)nm_read_gate);
        nm_fop_setslot(fake_fop, FOP_WRITE, (void *)nm_write_gate);
        nm_fop_setslot(fake_fop, FOP_LLSEEK, (void *)nm_llseek_gate);
        nm_fop_setslot(fake_fop, FOP_MMAP, (void *)nm_mmap_gate);
        nm_fop_setslot(fake_fop, FOP_READ_ITER, (void *)nm_read_iter);
        nm_fop_setslot(fake_fop, FOP_WRITE_ITER, (void *)nm_write_iter);
        nm_fop_setslot(fake_fop, FOP_FSYNC, (void *)nm_fsync);
        nm_fop_setslot(fake_fop, FOP_IOCTL, (void *)nm_ioctl);
        nm_fop_setslot(fake_fop, FOP_COMPAT_IOCTL, (void *)nm_compat_ioctl);
        nm_fop_setslot(fake_fop, FOP_SPLICE_READ, (void *)nm_splice_read);
        nm_fop_setslot(fake_fop, FOP_SPLICE_WRITE, (void *)nm_splice_write);
        nm_fop_setslot(fake_fop, FOP_FALLOCATE, (void *)nm_fallocate);
        nm_fop_setslot(fake_fop, FOP_COPY_FILE_RANGE, (void *)nm_copy_file_range);
        nm_fop_setslot(fake_fop, FOP_POLL, (void *)nm_poll);
        nm_fop_setslot(fake_fop, FOP_FLUSH, (void *)nm_flush);
        nm_fop_setslot(fake_fop, FOP_FADVISE, (void *)nm_fadvise);
        nm_fop_setslot(fake_fop, FOP_SENDPAGE, (void *)nm_sendpage);
        nm_fop_setslot(fake_fop, FOP_REMAP_FILE_RANGE, 0);
        nm_fop_setslot(fake_fop, 0, 0);   /* KPM 不是 struct module */
        st->orig_fop = orig_fop;
        st->fake_fop = fake_fop;
    }
    nm_inode_set_fop(inode, st->fake_fop);
}

static void nm_release_synthetic(struct nm_state *st)
{
    if (!st || !st->synthetic)
        return;
    if (st->inode) {
        if (g_d_find_alias && g_d_invalidate) {
            struct dentry *d = g_d_find_alias((struct inode *)st->inode);
            if (d) {
                g_d_invalidate(d);
                g_dput(d);
            }
        }
    }
    if (st->actual_dir_file) {
        g_fput((struct file *)st->actual_dir_file);
        st->actual_dir_file = 0;
    }
    st->active = 0;
    /* 保留 inode/synthetic 到 evict；fd 关闭后才回收。 */
    if (!st->inode) {
        st->synthetic = 0;
        st->fake_iop = 0;
        st->fake_fop = 0;
    }
}

/* 目标不存在的 synthetic 规则用父 inode/name 定位并释放 state。 */
static void nm_release_synthetic_for(void *parent_inode, const char *name,
                                     unsigned int len)
{
    int i;

    if (!parent_inode || !name || !len)
        return;
    for (i = 0; i < NM_HASH; i++) {
        struct nm_state *st;
        for (st = g_states[i]; st; st = st->next) {
            if (st->synthetic && st->parent_inode == parent_inode &&
                nm_name_eq(name, len, st->name))
                nm_release_synthetic(st);
        }
    }
}

#ifdef NM_GUARDED
static int nm_guard_ok(const char *p)
{
    if (!nm_strncmp(p, NM_GUARD_PREFIX, nm_strlen(NM_GUARD_PREFIX)))
        return 1;
#ifdef NM_GUARD_EXACT
    if (!nm_strcmp(p, NM_GUARD_EXACT))
        return 1;
#endif
    return 0;
}
#endif

static void nm_drop_dentry(void *pdentry, const char *name)
{
    struct {
        u32 hash;
        u32 len;
        const u8 *name;
    } q;
    struct dentry *d;

    if (!pdentry || !g_d_hash_lookup || !g_d_invalidate)
        return;
    q.hash = 0;
    q.len = (u32)nm_strlen(name);
    q.name = (const u8 *)name;
    d = (struct dentry *)g_d_hash_lookup(pdentry, &q);
    if (d && (unsigned long)d < (unsigned long)-4095) {
        g_d_invalidate(d);
        g_dput(d);
    }
}

static int nm_internal_kern_path(const char *p, unsigned int flags, struct nm_path *out);

static int nm_rule_cycle_check(const char *system_path, const char *actual_path)
{
    struct nm_path tp, bp;
    void *ti = 0, *bi = 0;
    int ret = 0;

    nm_memset(&tp, 0, sizeof(tp));
    nm_memset(&bp, 0, sizeof(bp));
    if (!nm_internal_kern_path(system_path, NM_LOOKUP_FOLLOW, &tp))
        ti = nm_path_inode(&tp);
    if (!nm_internal_kern_path(actual_path, NM_LOOKUP_FOLLOW, &bp))
        bi = nm_path_inode(&bp);

    if (ti && bi && ti == bi) {
        ret = -NM_EINVAL;                 /* 自指向 */
    } else if (bi) {
        struct nm_state *bs = nm_state_get(bi);
        if (bs && bs->active && bs->actual_path)
            ret = -NM_EINVAL;             /* backing 也是重定向目标 */
    }
    if (ti)
        g_path_put(&tp);
    if (bi)
        g_path_put(&bp);
    return ret;
}

static void nm_probe_gat(struct nm_state *st, struct nm_path *tp)
{
    void **fi;
    unsigned char kst[256];
    int q;

    if (g_gat_fixed || !st || !st->fake_iop || !st->orig_iop || !tp)
        return;
    fi = (void **)st->fake_iop;
    /* 清默认槽，避免 probe 总命中。 */
    fi[g_iop_getattr] = ((void **)st->orig_iop)[g_iop_getattr];
    for (q = 1; q < IOP_SLOTS; q++) {
        void *saved = fi[q];
        unsigned int before = g_getattr_calls;
        fi[q] = (void *)nm_getattr;
        nm_memset(kst, 0, sizeof(kst));
        g_vfs_getattr(tp, kst, 0x7ff, 0);
        fi[q] = saved;
        if (g_getattr_calls != before) {
            g_iop_getattr = (unsigned int)q;
            g_gat_fixed = 1;
            fi[q] = (void *)nm_getattr;
            printk("NullMount: gat slot probed = %d\n", q);
            return;
        }
    }
    fi[g_iop_getattr] = (void *)nm_getattr; /* 恢复默认槽 */
    g_gat_fixed = 1;
}

static int nm_internal_kern_path(const char *p, unsigned int flags, struct nm_path *out)
{
    int err;

    /* 解析路径时禁用自身 lookup 重定向。 */
    g_internal++;
    err = g_kern_path(p, flags, out);
    g_internal--;
    return err;
}

/* 在真实 target inode 上安装重定向并添加 UID entry。 */
static void nm_target_install(void *tinode, const char *system_path, const char *actual_path,
                              u32 flags, u32 uid_start, u32 uid_end,
                              u32 deny_start, u32 deny_end, struct nm_path *tp,
                              void *sb_hint)
{
    struct nm_state *st;
    const char *old_actual_path;
    u32 mode;

    if (!tinode)
        return;
    mode = nm_inode_mode(tinode);
    st = nm_state_get(tinode);
    if (!st)
        st = nm_state_create(tinode, 1);
    if (!st)
        return;
    if (!st->active) {
        /* inode 地址复用：重建 ops */
        st->fake_iop = 0;
        st->fake_fop = 0;
        st->orig_iop = 0;
        st->orig_fop = 0;
        st->is_dir = 0;
        st->replace_dir = 0;
        st->synthetic = 0;
        if (st->actual_dir_file) {
            g_fput((struct file *)st->actual_dir_file);
            st->actual_dir_file = 0;
        }
    }
    st->active = 1;
    st->synthetic = 0;
    if (tp)
        st->sb = nm_path_sb(tp);
    else if (sb_hint)
        st->sb = sb_hint;
    old_actual_path = st->actual_path;
    nm_entry_add(st, actual_path, uid_start, uid_end, deny_start, deny_end);
    if (!(old_actual_path && actual_path && !nm_strcmp(old_actual_path, actual_path)))
        st->actual_path = nm_strdup(actual_path);   /* 旧字符串保留 */
    if (!st->system_path || nm_strcmp(st->system_path, system_path))
        st->system_path = nm_strdup(system_path);
    st->is_dir = ((mode & NM_S_IFMT) == NM_S_IFDIR);
    st->replace_dir = st->is_dir && !!(flags & NM_FLAG_REPLACE);
    if (st->is_dir) {
        if (st->actual_dir_file && (!old_actual_path || nm_strcmp(old_actual_path, actual_path))) {
            g_fput((struct file *)st->actual_dir_file);
            st->actual_dir_file = 0;
        }
        if (!st->actual_dir_file)
            st->actual_dir_file = g_filp_open(actual_path,
                                        NM_O_RDONLY | NM_O_DIRECTORY | NM_O_LARGEFILE, 0);
        if (st->actual_dir_file && (unsigned long)st->actual_dir_file >= (unsigned long)-4095)
            st->actual_dir_file = 0;
        nm_install_dir_ops(st);
    } else {
        nm_install_file_ops(st);
        if (tp)
            nm_probe_gat(st, tp);
    }
}

static int nm_add_rule_body(const char *system_path, const char *actual_path, u32 flags,
                            u32 uid_start, u32 uid_end,
                            u32 deny_start, u32 deny_end)
{
    char dir[NM_PATH_MAX];
    char base[NM_NAME_MAX];
    struct nm_path pp;
    void *pinode, *tinode = 0, *pinode_ref;
    struct nm_state *pst;
    int err;
    int had_rule = 0;
    int target_dir = 0;
    unsigned long fl;

    if (!nm_path_valid(system_path))
        return -NM_EINVAL;
    if (!(flags & NM_FLAG_HIDE)) {
        struct nm_path ap;
        void *ai;
        int ae;

        if (!nm_path_valid(actual_path))
            return -NM_EINVAL;
        nm_memset(&ap, 0, sizeof(ap));
        ae = nm_internal_kern_path(actual_path, NM_LOOKUP_FOLLOW, &ap);
        if (ae)
            return ae;
        ai = nm_path_inode(&ap);
        if (!ai) {
            g_path_put(&ap);
            return -NM_ENOENT;
        }
        if ((flags & NM_FLAG_REPLACE) &&
            ((nm_inode_mode(ai) & NM_S_IFMT) != NM_S_IFDIR)) {
            g_path_put(&ap);
            return -NM_EINVAL;
        }
        g_path_put(&ap);
    }
#ifdef NM_GUARDED
    if (!nm_guard_ok(system_path) ||
        (!(flags & NM_FLAG_HIDE) && !nm_guard_ok(actual_path)))
        return -NM_EACCES;
#endif
    if (g_rule_count >= NM_MAX_RULES) {
        printk("NullMount: rule limit reached\n");
        return -NM_ENOSPC;
    }
    if (g_str_bytes >= NM_MAX_STRING_BYTES) {
        printk("NullMount: string budget reached (%lu bytes)\n", g_str_bytes);
        return -NM_ENOSPC;
    }
    if (!(flags & NM_FLAG_HIDE)) {
        int cc = nm_rule_cycle_check(system_path, actual_path);
        if (cc) {
            printk("NullMount: reject cycle %s -> %s\n", system_path, actual_path);
            return cc;
        }
    }
    {
        struct nm_rule *old;
        for (old = g_rules; old; old = old->next) {
            if (!nm_strcmp(old->system_path, system_path))
                had_rule = 1;
            if (old->active && !nm_strcmp(old->system_path, system_path) &&
                old->uid_start == uid_start && old->uid_end == uid_end) {
                old->active = 0;
                if (g_rule_count > 0) g_rule_count--;
                break;
            }
        }
    }

    nm_split_path(system_path, dir, base);
    if (!base[0])
        return -NM_EINVAL;

    nm_memset(&pp, 0, sizeof(pp));
    err = g_kern_path(dir, NM_LOOKUP_FOLLOW | NM_LOOKUP_DIRECTORY, &pp);
    if (err) {
        printk("NullMount: parent not found: %s (%d)\n", dir, err);
        return err;
    }
    pinode = nm_path_inode(&pp);
    if (!pinode) {
        g_path_put(&pp);
        return -NM_ENOENT;
    }

    /* 安装 hook 前解析并 pin 真实 target；同一 system_path 共享 target inode。 */
    if (!(flags & NM_FLAG_HIDE)) {
        struct nm_rule *er;
        for (er = g_rules; er; er = er->next)
            if (!nm_strcmp(er->system_path, system_path) && er->inode)
                break;
        if (er) {
            tinode = er->inode;
            nm_target_install(tinode, system_path, actual_path, flags,
                              uid_start, uid_end, deny_start, deny_end, 0,
                              nm_path_sb(&pp));
            if (g_igrab)
                tinode = (void *)g_igrab((struct inode *)tinode);
        } else {
            struct nm_path tp;
            nm_memset(&tp, 0, sizeof(tp));
            if (!nm_internal_kern_path(system_path, NM_LOOKUP_FOLLOW, &tp)) {
                void *ti = nm_path_inode(&tp);
                if (ti) {
                    struct nm_state *tst = nm_state_get(ti);
                    /* 缓存 synthetic 不算真实 target；system_path 仍按缺失处理，
                     * 让 child 表可定位并释放 synthetic state。 */
                    if (tst && tst->synthetic)
                        ti = 0;
                }
                if (ti) {
                    nm_target_install(ti, system_path, actual_path, flags,
                                      uid_start, uid_end, deny_start, deny_end, &tp,
                                      nm_path_sb(&pp));
                    tinode = g_igrab ? (void *)g_igrab((struct inode *)ti) : ti;
                    if (!tinode)
                        tinode = ti;
                    if ((flags & NM_FLAG_REPLACE) && g_shrink_dcache_parent &&
                        (nm_inode_mode(ti) & NM_S_IFMT) == NM_S_IFDIR)
                        g_shrink_dcache_parent((struct dentry *)tp.dentry);
                }
                g_path_put(&tp);
            }
        }
    }

    if (tinode)
        target_dir = ((nm_inode_mode(tinode) & NM_S_IFMT) == NM_S_IFDIR);

    pst = nm_state_get(pinode);
    if (!pst)
        pst = nm_state_create(pinode, 1);
    if (!pst) {
        g_path_put(&pp);
        if (tinode)
            g_iput((struct inode *)tinode);
        return -NM_ENOMEM;
    }
    if (!pst->active) {
        pst->fake_iop = 0;
        pst->fake_fop = 0;
        pst->orig_iop = 0;
        pst->orig_fop = 0;
        pst->is_dir = 0;
        pst->replace_dir = 0;
        pst->synthetic = 0;
    }
    pst->active = 1;
    pst->synthetic = 0;
    {
        void *mnt = *(void **)((char *)&pp + PATH_MNT);
        if (mnt) {
            void *sb = *(void **)((char *)mnt + 8); /* 4.19 mnt_sb */
            if ((unsigned long)sb >= 0xffff000000000000UL)
                pst->sb = sb;
            else
                pst->sb = 0;
        }
    }
    nm_rule_add_child(pst, base, (flags & NM_FLAG_HIDE) ? 0 : actual_path, flags,
                      uid_start, uid_end, deny_start, deny_end);
    nm_install_dir_ops(pst);

    /* 文件规则变更或目标缺失时丢弃缓存 dentry，让下次 lookup 重新选择
     * entry；目录由目标路径侧的 shrink_dcache_parent 处理。 */
    if ((had_rule && !target_dir) || (flags & NM_FLAG_HIDE) || !tinode)
        nm_drop_dentry(*(void **)((char *)&pp + PATH_DENTRY), base);

    pinode_ref = g_igrab ? (void *)g_igrab((struct inode *)pinode) : pinode;
    if (!pinode_ref)
        pinode_ref = pinode;
    g_path_put(&pp);

    {
        struct nm_rule *r;

        /* 复用同 system_path 的 inactive rule，避免 add/del 循环增长。 */
        for (r = g_rules; r; r = r->next)
            if (!r->active && !nm_strcmp(r->system_path, system_path))
                break;

        if (r) {
            char *old_r = r->actual_path;
            if (r->inode)
                g_iput((struct inode *)r->inode);
            if (r->pinode)
                g_iput((struct inode *)r->pinode);
            if (flags & NM_FLAG_HIDE)
                r->actual_path = 0;
            else if (!old_r || nm_strcmp(old_r, actual_path))
                r->actual_path = nm_strdup(actual_path);
            r->flags = flags;
            r->uid_start = uid_start;
            r->uid_end = uid_end;
            r->deny_start = deny_start;
            r->deny_end = deny_end;
            r->inode = tinode;
            r->pinode = pinode_ref;
            r->active = 1;
        } else {
            if (g_rule_total >= NM_MAX_TOTAL) {
                printk("NullMount: rule table full\n");
                if (tinode)
                    g_iput((struct inode *)tinode);
                if (pinode_ref)
                    g_iput((struct inode *)pinode_ref);
                return -NM_ENOSPC;
            }
            r = (struct nm_rule *)g_kmalloc(sizeof(*r), NM_GFP_KERNEL);
            if (!r) {
                if (tinode)
                    g_iput((struct inode *)tinode);
                if (pinode_ref)
                    g_iput((struct inode *)pinode_ref);
                return -NM_ENOMEM;
            }
            nm_memset(r, 0, sizeof(*r));
            r->system_path = nm_strdup(system_path);
            r->actual_path = (flags & NM_FLAG_HIDE) ? 0 : nm_strdup(actual_path);
            r->flags = flags;
            r->uid_start = uid_start;
            r->uid_end = uid_end;
            r->deny_start = deny_start;
            r->deny_end = deny_end;
            r->inode = tinode;
            r->pinode = pinode_ref;
            r->active = 1;
            g_rule_total++;
            fl = nm_lock_irqsave(&g_rule_lock);
            r->next = g_rules;
            g_rules = r;
            nm_unlock_irqrestore(&g_rule_lock, fl);
        }
        g_rule_count++;
    }
    return 0;
}

static int nm_add_rule(const char *system_path, const char *actual_path, u32 flags,
                       u32 uid_start, u32 uid_end,
                       u32 deny_start, u32 deny_end)
{
    int ret;

    nm_cmd_lock();
    if (g_update_total >= NM_MAX_UPDATES)
        ret = -NM_ENOSPC;
    else {
        ret = nm_add_rule_body(system_path, actual_path, flags, uid_start, uid_end,
                               deny_start, deny_end);
        if (!ret)
            g_update_total++;
    }
    nm_cmd_unlock();
    return ret;
}

static void nm_drop_rule_dentry(struct nm_rule *r)
{
    char dir[NM_PATH_MAX];
    char base[NM_NAME_MAX];
    void *pd;

    if (!r || !r->pinode || !g_d_find_alias)
        return;
    nm_split_path(r->system_path, dir, base);
    if (!base[0])
        return;
    pd = (void *)g_d_find_alias((struct inode *)r->pinode);
    if (pd) {
        nm_drop_dentry(pd, base);
        g_dput((struct dentry *)pd);
    }
}

static void nm_unbind_rule(struct nm_rule *r, u32 uid_start, u32 uid_end,
                           u32 deny_start, u32 deny_end, int uid_filter)
{
    char dir[NM_PATH_MAX];
    char base[NM_NAME_MAX];
    struct nm_state *pst, *st;

    if (!r)
        return;
    nm_split_path(r->system_path, dir, base);

    pst = r->pinode ? nm_state_get(r->pinode) : 0;
    st = r->inode ? nm_state_get(r->inode) : 0;
    if (pst && base[0]) {
        struct nm_child *c;
        unsigned int blen = (unsigned int)nm_strlen(base);
        int any = 0;
        unsigned long fl = nm_lock_irqsave(&g_rule_lock);
        for (c = pst->children; c; c = c->next) {
            if (!nm_name_eq(base, blen, c->name))
                continue;
            if (!uid_filter ||
                (c->uid_start == uid_start && c->uid_end == uid_end &&
                 c->deny_start == deny_start && c->deny_end == deny_end))
                c->active = 0;
        }
        for (c = pst->children; c; c = c->next)
            if (c->active) {
                any = 1;
                break;
            }
        nm_unlock_irqrestore(&g_rule_lock, fl);
        if (!any && pst != st && pst->inode) {
            if (pst->fake_iop)
                nm_inode_set_iop(pst->inode, pst->orig_iop);
            if (pst->fake_fop)
                nm_inode_set_fop(pst->inode, pst->orig_fop);
            pst->active = 0;
            pst->fake_iop = 0;
            pst->fake_fop = 0;
        }
    }
    if (!r->inode && r->pinode)
        nm_release_synthetic_for(r->pinode, base, (unsigned int)nm_strlen(base));
    nm_drop_rule_dentry(r);

    if (st && !st->synthetic) {
        if (!nm_entry_del(st, uid_start, uid_end, deny_start, deny_end, uid_filter)) {
            int children = 0;
            struct nm_child *c;
            unsigned long fl;
            st->actual_path = 0;   /* 旧字符串保留 */
            if (st->actual_dir_file) {
                g_fput((struct file *)st->actual_dir_file);
                st->actual_dir_file = 0;
            }
            fl = nm_lock_irqsave(&g_rule_lock);
            for (c = st->children; c; c = c->next)
                if (c->active) {
                    children = 1;
                    break;
                }
            nm_unlock_irqrestore(&g_rule_lock, fl);
            if (!children) {
                if (st->fake_iop)
                    nm_inode_set_iop(st->inode, st->orig_iop);
                if (st->fake_fop)
                    nm_inode_set_fop(st->inode, st->orig_fop);
                st->active = 0;
                st->fake_iop = 0;
                st->fake_fop = 0;
            }
        }
    } else if (st) {
        nm_release_synthetic(st);
    }
}

static int nm_del_rule_body(const char *system_path, u32 uid_start, u32 uid_end,
                            u32 deny_start, u32 deny_end, int uid_filter)
{
    struct nm_rule *r;
    int found = 0;

    for (r = g_rules; r; r = r->next) {
        if (!r->active)
            continue;
        if (nm_strcmp(r->system_path, system_path))
            continue;
        if (uid_filter &&
            (r->uid_start != uid_start || r->uid_end != uid_end ||
             r->deny_start != deny_start || r->deny_end != deny_end))
            continue;
        nm_unbind_rule(r, uid_start, uid_end, deny_start, deny_end, uid_filter);
        r->active = 0;
        if (g_rule_count > 0) g_rule_count--;
        if (r->inode) {
            g_iput((struct inode *)r->inode);
            r->inode = 0;
        }
        if (r->pinode) {
            g_iput((struct inode *)r->pinode);
            r->pinode = 0;
        }
        found = 1;
    }
    return found ? 0 : -NM_ENOENT;
}

static void nm_sop_restore_idle(void);

static int nm_del_rule(const char *system_path, u32 uid_start, u32 uid_end,
                       u32 deny_start, u32 deny_end, int uid_filter)
{
    int ret;
    nm_cmd_lock();
    ret = nm_del_rule_body(system_path, uid_start, uid_end,
                           deny_start, deny_end, uid_filter);
    nm_sop_restore_idle();
    nm_cmd_unlock();
    return ret;
}

static void nm_clear_rule_body(void)
{
    struct nm_rule *r;
    int i;

    for (r = g_rules; r; r = r->next)
        if (r->active)
            nm_drop_rule_dentry(r);

    for (i = 0; i < NM_HASH; i++) {
        struct nm_state *st, *nx;
        for (st = g_states[i]; st; st = nx) {
            struct nm_child *c;
            unsigned long fl = nm_lock_irqsave(&g_rule_lock);
            nx = st->next;
            for (c = st->children; c; c = c->next) {
                c->active = 0;
                nm_str_free(&c->actual_path);
            }
            nm_unlock_irqrestore(&g_rule_lock, fl);
            if (!st->synthetic && st->inode) {
                if (st->actual_dir_file) {
                    g_fput((struct file *)st->actual_dir_file);
                    st->actual_dir_file = 0;
                }
                if (st->fake_iop)
                    nm_inode_set_iop(st->inode, st->orig_iop);
                if (st->fake_fop)
                    nm_inode_set_fop(st->inode, st->orig_fop);
                st->active = 0;
                st->fake_iop = 0;
                st->fake_fop = 0;
                /* state/inode 引用留到卸载，hash 只增 */
            } else if (st->synthetic) {
                nm_release_synthetic(st);
            }
        }
    }

    for (r = g_rules; r; r = r->next) {
        unsigned long fl = nm_lock_irqsave(&g_rule_lock);
        if (r->active) {
            r->active = 0;
            if (g_rule_count > 0) g_rule_count--;
        }
        nm_str_free(&r->actual_path);
        nm_unlock_irqrestore(&g_rule_lock, fl);
        if (r->inode) {
            g_iput((struct inode *)r->inode);
            r->inode = 0;
        }
        if (r->pinode) {
            g_iput((struct inode *)r->pinode);
            r->pinode = 0;
        }
    }
    g_update_total = 0;
    g_rule_count = 0;
}

static void nm_wait_inflight(void);

/* quiescent 时回收 inactive state；回收期间暂停 gate。 */
static void nm_state_reclaim(void)
{
    int i;
    unsigned long fl;

    if (g_open_count || g_synth_total)
        return;
    if (!g_state_count && !g_rule_total)
        return;
    fl = nm_lock_irqsave(&g_gate_lock);
    g_paused = 1;
    nm_unlock_irqrestore(&g_gate_lock, fl);
    nm_wait_inflight();

    for (i = 0; i < NM_HASH; i++) {
        struct nm_state *st = g_states[i];
        struct nm_state *prev = 0;
        while (st) {
            struct nm_state *next = st->next;
            struct nm_entry *e, *en;
            struct nm_child *c, *cn;

            if (st->synthetic || st->active) {
                prev = st;
                st = next;
                continue;
            }

            if (st->inode_ref) {
                void *ref = st->inode_ref;
                st->inode_ref = 0;
                g_iput((struct inode *)ref);
            }
            if (st->backing) {
                void *b = st->backing;
                st->backing = 0;
                g_iput((struct inode *)b);
            }
            nm_release_entry_backings(st);
            if (st->actual_dir_file) {
                g_fput((struct file *)st->actual_dir_file);
                st->actual_dir_file = 0;
            }
            for (e = st->entries; e; e = en) {
                en = e->next;
                nm_str_free(&e->actual_path);
                g_kfree(e);
            }
            st->entries = 0;
            for (c = st->children; c; c = cn) {
                cn = c->next;
                nm_str_free(&c->name);
                nm_str_free(&c->actual_path);
                g_kfree(c);
                if (g_child_total > 0)
                    g_child_total--;
            }
            st->children = 0;
            nm_str_free(&st->actual_path);
            nm_str_free(&st->system_path);
            if (prev)
                prev->next = next;
            else
                g_states[i] = next;
            if (g_state_count > 0)
                g_state_count--;
            g_kfree(st);
            st = next;
        }
    }

    /* 无在途 hook 时释放 rule 对象和路径。 */
    {
        struct nm_rule *r = g_rules;
        g_rules = 0;
        g_rule_count = 0;
        while (r) {
            struct nm_rule *n = r->next;
            if (r->inode) {
                g_iput((struct inode *)r->inode);
                r->inode = 0;
            }
            if (r->pinode) {
                g_iput((struct inode *)r->pinode);
                r->pinode = 0;
            }
            nm_str_free(&r->system_path);
            nm_str_free(&r->actual_path);
            g_kfree(r);
            if (g_rule_total > 0)
                g_rule_total--;
            r = n;
        }
        g_update_total = 0;
    }

    fl = nm_lock_irqsave(&g_gate_lock);
    g_paused = 0;
    nm_unlock_irqrestore(&g_gate_lock, fl);
}

static void nm_clear_rule(void)
{
    nm_cmd_lock();
    nm_clear_rule_body();
    nm_sop_restore_idle();
    nm_state_reclaim();
    nm_cmd_unlock();
}

/* ------------------------------------------------------------------ */
/* VFS 回调                                                            */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* s_op 代理：synthetic inode 跳过 fs evict                           */
/* ------------------------------------------------------------------ */

struct nm_sop_entry {
    void *sb;
    const void *orig;
    void *fake;
    void *pin_inode;      /* 恢复前保持 sb 存活 */
    int evict_off;
    int drop_off;
    int live;             /* 使用此代理的 synthetic 数 */
    int active;           /* fake s_op 是否已发布 */
};
static struct nm_sop_entry g_sops[NM_MAX_SOPS];
static int g_sop_count;
static int g_sop_building;    /* ensure 到 publish 之间的创建数 */
static int g_sop_quiescing;   /* 正在检查/更新 s_op 数组 */
static int g_sop_restore_wanted;
static struct nm_lock g_sop_lock;

static struct nm_sop_entry *nm_sop_find_any(void *sb)
{
    int i;
    for (i = 0; i < g_sop_count; i++)
        if (g_sops[i].sb == sb)
            return &g_sops[i];
    return 0;
}

static struct nm_sop_entry *nm_sop_find(void *sb)
{
    int i;
    for (i = 0; i < g_sop_count; i++)
        if (g_sops[i].sb == sb && g_sops[i].active)
            return &g_sops[i];
    return 0;
}

static int nm_sop_slot(const void *orig, void **candidates, int count)
{
    int i, j;
    for (i = 0; i < 32; i++) {
        void *fn = ((void **)orig)[i];
        if (!fn)
            continue;
        for (j = 0; j < count; j++)
            if (candidates[j] && fn == candidates[j])
                return i * 8;
    }
    return -1;
}

/* 64 位 CAS：避免 libatomic 的 __aarch64_cas8_*；指针自然对齐。 */
static int nm_cas_ptr(void **p, void *old, void *newv)
{
    unsigned long expected = (unsigned long)old;
    unsigned long val;
    unsigned int fail;

    do {
        fail = 0;
        __asm__ __volatile__(
            "ldaxr %0, [%2]\n"
            "cmp %0, %3\n"
            "b.ne 1f\n"
            "stlxr %w1, %4, [%2]\n"
            "1:\n"
            : "=&r"(val), "+r"(fail)
            : "r"(p), "r"(expected), "r"((unsigned long)newv)
            : "memory");
        if (val != expected)
            return 0;
    } while (fail);
    return 1;
}

static void nm_sop_evict(void *inode);

static void nm_sop_call_evict(void *inode)
{
    struct nm_state *st = nm_state_get(inode);
    void *sb = nm_inode_sb(inode);
    struct nm_sop_entry *e = nm_sop_find(sb);
    void *cur, *fn = 0;
    int off;

    if (st && st->synthetic && st->inode == inode) {
        /* synthetic inode 绝不能进入文件系统 evict。 */
        printk("NullMount: synthetic evict without proxy inode=%px, leak\n", inode);
        return;
    }
    if (e && e->orig && e->evict_off >= 0)
        fn = ((void **)e->orig)[e->evict_off / 8];
    if (!fn && sb) {
        /* 真实 inode 可能在 restore 前读到旧 fake；当前 s_op 已恢复，
         * 用其 evict 槽兜底。 */
        cur = *(void **)((char *)sb + SB_SOP);
        off = cur ? nm_sop_slot(cur, g_evict_fns, 4) : -1;
        if (off >= 0)
            fn = ((void **)cur)[off / 8];
    }
    if (!fn || fn == (void *)nm_sop_evict) {
        printk("NullMount: evict without original inode=%px, leak\n", inode);
        return;
    }
    ((void (*)(void *))fn)(inode);
}

static int nm_sop_drop(void *inode)
{
    struct nm_state *st = nm_state_get(inode);
    void *sb = nm_inode_sb(inode);
    struct nm_sop_entry *e;
    void *cur, *fn = 0;
    int off;

    if (st && st->synthetic && st->inode == inode)
        return 1;
    e = nm_sop_find(sb);
    if (e && e->orig && e->drop_off >= 0)
        fn = ((void **)e->orig)[e->drop_off / 8];
    if (!fn && sb) {
        cur = *(void **)((char *)sb + SB_SOP);
        off = cur ? nm_sop_slot(cur, g_drop_fns, 4) : -1;
        if (off < 0 && cur) {
            int eo = nm_sop_slot(cur, g_evict_fns, 4);
            if (eo >= 8)
                off = eo - 8;
        }
        if (off >= 0)
            fn = ((void **)cur)[off / 8];
    }
    if (!fn || fn == (void *)nm_sop_drop)
        return 0;
    return ((int (*)(void *))fn)(inode);
}

static void nm_sop_live_drop(void *sb)
{
    struct nm_sop_entry *e;
    unsigned long fl;

    if (!sb)
        return;
    fl = nm_lock_irqsave(&g_sop_lock);
    e = nm_sop_find(sb);
    if (e && e->live > 0) {
        e->live--;
        if (e->live == 0 && !g_sop_building)
            g_sop_restore_wanted = 1;
    }
    nm_unlock_irqrestore(&g_sop_lock, fl);
    if (g_sop_restore_wanted && g_sop_thread && g_wake_up_process)
        g_wake_up_process(g_sop_thread);
}

static void nm_sop_evict(void *inode)
{
    struct nm_state *st = nm_state_get(inode);
    void *sb = nm_inode_sb(inode);

    if (st && st->synthetic && st->inode == inode) {
        if (st->evicted) {
            printk("NullMount: evict again inode=%px st=%px\n", inode, st);
            return;
        }
        if (st->fake_iop && nm_inode_iop(inode) != st->fake_iop) {
            printk("NullMount: evict stale inode=%px st=%px iop=%px fake=%px\n",
                   inode, st, nm_inode_iop(inode), st->fake_iop);
            /* 保留 live 计数：state 仍是 synthetic，禁止提前卸载代理。 */
            nm_sop_call_evict(inode);
            return;
        }
        st->evicted = 1;
        st->active = 0;
        st->synthetic = 0;
        st->inode = 0;
        st->inode_ref = 0;
        st->fake_iop = 0;
        st->fake_fop = 0;
        if (st->backing) {
            g_iput((struct inode *)st->backing);
            st->backing = 0;
        }
        nm_release_entry_backings(st);
        if (st->actual_dir_file) {
            g_fput((struct file *)st->actual_dir_file);
            st->actual_dir_file = 0;
        }
        {
            void *m = nm_inode_mapping_checked(inode);
            if (!m) {
                printk("NullMount: evict synthetic invalid i_mapping inode=%px, skip clear\n",
                       inode);
                if (g_synth_total > 0)
                    g_synth_total--;
                nm_sop_live_drop(sb);
                return;
            }
            if (g_truncate_pages)
                g_truncate_pages(m);
        }
        if (g_clear_inode)
            g_clear_inode((struct inode *)inode);
        if (g_synth_total > 0)
            g_synth_total--;
        nm_sop_live_drop(sb);
        return;
    }
    nm_sop_call_evict(inode);
}

static int nm_ensure_sop(void *sb, void *pin_inode)
{
    const void *orig;
    unsigned long magic;
    void *fake;
    void *pin = 0;
    unsigned long fl;
    int evict_off = -1, drop_off = -1;
    struct nm_sop_entry *e, *any;

    if (!sb || (unsigned long)sb < 0xffff000000000000UL)
        return -NM_EINVAL;
    if (!pin_inode || !g_igrab)
        return -NM_EINVAL;
    if (nm_inode_sb(pin_inode) != sb)
        return -NM_EINVAL;
    orig = *(void **)((char *)sb + SB_SOP);
    if (!orig || (unsigned long)orig < 0xffff000000000000UL)
        return -NM_EINVAL;
    e = nm_sop_find(sb);
    if (e) {
        fl = nm_lock_irqsave(&g_sop_lock);
        if (g_sop_quiescing) {
            nm_unlock_irqrestore(&g_sop_lock, fl);
            return -NM_EAGAIN;
        }
        e = nm_sop_find(sb);
        if (e) {
            g_sop_building++;
            nm_unlock_irqrestore(&g_sop_lock, fl);
            return 0;
        }
        nm_unlock_irqrestore(&g_sop_lock, fl);
    }
    if (!g_kernfs_sops) {
        printk("NullMount: kernfs_sops unresolved, reject synthetic sb=%px\n", sb);
        return -NM_EOPNOTSUPP;
    }
    if (orig == g_kernfs_sops) {
        printk("NullMount: refuse kernfs s_op sb=%px\n", sb);
        return -NM_EOPNOTSUPP;
    }
    magic = *(unsigned long *)((char *)sb + SB_MAGIC);
    switch (magic) {
    case 0x01021994UL:  /* TMPFS */
    case 0x64626720UL:  /* DEBUGFS */
    case 0x74726163UL:  /* TRACEFS */
    case 0xcafe4a11UL:  /* BPF_FS */
    case 0x73636673UL:  /* SECURITYFS */
        printk("NullMount: refuse synthetic inode on pseudo fs magic=0x%lx\n", magic);
        return -NM_EOPNOTSUPP;
    default:
        break;
    }
    {
        evict_off = nm_sop_slot(orig, g_evict_fns, 4);
        drop_off = nm_sop_slot(orig, g_drop_fns, 4);
        /* 4.19/4.19.325 的 drop 紧邻 evict；找不到 CFI thunk 时推导。 */
        if (drop_off < 0 && evict_off >= 8)
            drop_off = evict_off - 8;
        if (evict_off < 0) {
            printk("NullMount: no known evict_inode slot for sb=%px, reject\n", sb);
            return -NM_EOPNOTSUPP;
        }
        fake = g_kmalloc(SOP_COPY_BYTES, NM_GFP_KERNEL);
        if (!fake)
            return -NM_ENOMEM;
        nm_memset(fake, 0, SOP_COPY_BYTES);
        nm_memcpy(fake, orig, SOP_COPY_BYTES);
        ((void **)fake)[evict_off / 8] = (void *)nm_sop_evict;
        if (drop_off >= 0)
            ((void **)fake)[drop_off / 8] = (void *)nm_sop_drop;
        printk("NullMount: slots evict=%d drop=%d\n", evict_off, drop_off);
    }

    pin = g_igrab(pin_inode);
    if (!pin) {
        g_kfree(fake);
        return -NM_ENOENT;
    }

    fl = nm_lock_irqsave(&g_sop_lock);
    if (g_sop_quiescing) {
        nm_unlock_irqrestore(&g_sop_lock, fl);
        g_kfree(fake);
        g_iput((struct inode *)pin);
        return -NM_EAGAIN;
    }
    if (nm_sop_find(sb)) {
        g_sop_building++;
        nm_unlock_irqrestore(&g_sop_lock, fl);
        g_kfree(fake);
        g_iput((struct inode *)pin);
        return 0;
    }
    any = nm_sop_find_any(sb);
    if (any && !any->active && any->fake && any->orig == orig &&
        any->live == 0) {
        /* idle restore 后复用保留的 fake 表。 */
        any->pin_inode = pin;
        any->active = 1;
        g_sop_building++;
        if (!nm_cas_ptr((void **)((char *)sb + SB_SOP), (void *)orig,
                        any->fake)) {
            any->active = 0;
            any->pin_inode = 0;
            g_sop_building--;
            nm_unlock_irqrestore(&g_sop_lock, fl);
            g_kfree(fake);
            g_iput((struct inode *)pin);
            printk("NullMount: s_op reactivate lost race sb=%px\n", sb);
            return -NM_EIO;
        }
        nm_unlock_irqrestore(&g_sop_lock, fl);
        g_kfree(fake);
        printk("NullMount: s_op reactivated sb=%px\n", sb);
        return 0;
    }
    if (g_sop_count >= NM_MAX_SOPS) {
        nm_unlock_irqrestore(&g_sop_lock, fl);
        g_kfree(fake);
        g_iput((struct inode *)pin);
        return -NM_ENOSPC;
    }
    e = &g_sops[g_sop_count];
    nm_memset(e, 0, sizeof(*e));
    e->sb = sb;
    e->orig = orig;
    e->fake = fake;
    e->pin_inode = pin;
    e->evict_off = evict_off;
    e->drop_off = drop_off;
    e->active = 1;
    g_sop_count++;
    g_sop_building++;
    if (!nm_cas_ptr((void **)((char *)sb + SB_SOP), (void *)orig, fake)) {
        g_sop_count--;
        g_sop_building--;
        nm_unlock_irqrestore(&g_sop_lock, fl);
        g_kfree(fake);
        g_iput((struct inode *)pin);
        printk("NullMount: s_op publish lost race sb=%px\n", sb);
        return -NM_EIO;
    }
    nm_unlock_irqrestore(&g_sop_lock, fl);
    printk("NullMount: s_op proxy sb=%px magic=0x%lx size=%d\n",
           sb, magic, SOP_COPY_BYTES);
    return 0;
}

static void nm_sop_build_end(void *sb, int success)
{
    struct nm_sop_entry *e;
    unsigned long fl;

    fl = nm_lock_irqsave(&g_sop_lock);
    if (g_sop_building > 0)
        g_sop_building--;
    if (success) {
        e = nm_sop_find(sb);
        if (e)
            e->live++;
    }
    nm_unlock_irqrestore(&g_sop_lock, fl);
}

static void nm_sop_restore_idle(void)
{
    void *pins[NM_MAX_SOPS];
    unsigned long fl;
    int i, n = 0;

    if (!g_sop_count) {
        g_sop_restore_wanted = 0;
        return;
    }
    fl = nm_lock_irqsave(&g_sop_lock);
    g_sop_restore_wanted = 0;
    if (g_sop_building || g_synth_total) {
        nm_unlock_irqrestore(&g_sop_lock, fl);
        return;
    }
    g_sop_quiescing = 1;
    for (i = 0; i < g_sop_count; i++) {
        struct nm_sop_entry *e = &g_sops[i];
        if (!e->active || !e->sb || !e->orig || !e->fake || e->live)
            continue;
        if (!nm_cas_ptr((void **)((char *)e->sb + SB_SOP),
                        e->fake, (void *)e->orig)) {
            printk("NullMount: s_op idle restore lost race sb=%px\n", e->sb);
            continue;
        }
        e->active = 0;
        pins[n++] = e->pin_inode;
        e->pin_inode = 0;
        printk("NullMount: s_op restored sb=%px\n", e->sb);
    }
    g_sop_quiescing = 0;
    nm_unlock_irqrestore(&g_sop_lock, fl);
    for (i = 0; i < n; i++)
        if (pins[i])
            g_iput((struct inode *)pins[i]);
}

static int nm_sop_thread_fn(void *unused)
{
    (void)unused;
    while (!g_kthread_should_stop || !g_kthread_should_stop()) {
        if (g_sop_restore_wanted) {
            g_sop_restore_wanted = 0;
            nm_sop_restore_idle();
        }
        nm_drop_preset_dentries();
        if (g_msleep)
            g_msleep(100);
        else
            break;
    }
    return 0;
}

static void nm_restore_sops(void)
{
    int i;
    for (i = 0; i < g_sop_count; i++) {
        if (!g_sops[i].active)
            continue;
        if (g_sops[i].sb && g_sops[i].orig && g_sops[i].fake &&
            !nm_cas_ptr((void **)((char *)g_sops[i].sb + SB_SOP),
                        g_sops[i].fake, (void *)g_sops[i].orig))
            printk("NullMount: s_op restore lost race sb=%px\n", g_sops[i].sb);
        g_sops[i].active = 0;
    }
    for (i = 0; i < g_sop_count; i++) {
        if (g_sops[i].pin_inode)
            g_iput((struct inode *)g_sops[i].pin_inode);
        g_sops[i].pin_inode = 0;
        g_sops[i].live = 0;
    }
    g_sop_count = 0;
}

static int nm_count_live_synthetic(void)
{
    int i, n = 0;
    for (i = 0; i < NM_HASH; i++) {
        struct nm_state *st;
        for (st = g_states[i]; st; st = st->next)
            if (st->synthetic && st->inode)
                n++;
    }
    return n;
}

static void nm_wait_synthetic_gone(void)
{
    int ticks = 0;
    for (;;) {
        int n = nm_count_live_synthetic();
        if (!n)
            return;
        if ((ticks++ % 10) == 0)
            printk("NullMount: unload waiting synthetic=%d\n", n);
        if (g_msleep)
            g_msleep(100);
    }
}

/* synthetic 可见前复制 backing LSM 上下文；优先 getsecctx/notifysecctx，
 * getsecurity/setsecurity 仅作回退。 */
static int nm_copy_inode_security(void *dst, void *src)
{
    if (!dst)
        return -NM_EINVAL;
    if (!src)
        return 0;

    if (g_getsecctx && g_notifysecctx && g_release_secctx && g_getsecid) {
        void *ctx = 0;
        u32 len = 0;
        int rc = g_getsecctx(src, &ctx, &len);
        if (rc == 0 && ctx && len) {
            u32 ssid = 0, dsid = 0;
            rc = g_notifysecctx(dst, ctx, len);
            if (rc == 0) {
                g_getsecid(src, &ssid);
                g_getsecid(dst, &dsid);
                if (!ssid || ssid != dsid) {
                    printk("NullMount: security sid mismatch src=%u dst=%u\n",
                           ssid, dsid);
                    rc = -NM_EACCES;
                }
            }
            g_release_secctx(ctx, len);
            return rc;
        }
        if (ctx)
            g_release_secctx(ctx, len);
    }

    if (g_inode_getsecurity && g_inode_setsecurity) {
        void *ctx = 0;
        int n = g_inode_getsecurity(src, "selinux", &ctx, 1);
        if (n > 0 && ctx) {
            int rc = g_inode_setsecurity(dst, "selinux", ctx, (size_t)n, 0);
            g_kfree(ctx);
            return rc ? -NM_EIO : 0;
        }
    }
    return -NM_EOPNOTSUPP;
}

/* s_op 代理必须由真实 inode pin；向上找最近的 real 祖先，避免 pinned
 * synthetic 阻止卸载。 */
static void *nm_sb_pin_inode(void *inode)
{
    int i;

    for (i = 0; i < NM_RECURSE_MAX && inode; i++) {
        struct nm_state *st = nm_state_get(inode);
        if (!st || !nm_state_ok(st, inode) || !st->synthetic)
            return inode;
        if (!st->parent_inode)
            return 0;
        inode = st->parent_inode;
    }
    return 0;
}

static int nm_synthetic_lookup(struct dentry *dentry, void *sb, const char *actual_path,
                               u32 uid_start, u32 uid_end, u32 deny_start, u32 deny_end,
                               struct nm_state *parent, const char *name,
                               unsigned int name_len, int seed_dir_entries)
{
    struct nm_path rp;
    void *rinode = 0;
    void *ino;
    struct nm_state *ist;
    u32 mode;
    int sop_held = 0;

    if ((unsigned long)sb < 0xffff000000000000UL)
        return -NM_EIO;

    nm_memset(&rp, 0, sizeof(rp));
    if (actual_path && !g_kern_path(actual_path, 0, &rp))
        rinode = nm_path_inode(&rp);

    if (g_synth_total >= NM_MAX_SYNTHETIC) {
        if (rinode)
            g_path_put(&rp);
        return -NM_ENOSPC;
    }
    if (g_str_bytes >= NM_MAX_STRING_BYTES) {
        if (rinode)
            g_path_put(&rp);
        return -NM_ENOSPC;
    }
    {
        int rc = nm_ensure_sop(sb, nm_sb_pin_inode(parent ? parent->inode : 0));
        if (rc) {
            if (rinode)
                g_path_put(&rp);
            return rc;
        }
        sop_held = 1;
    }
    ino = g_new_inode(sb);
    if (!ino) {
        if (rinode)
            g_path_put(&rp);
        if (sop_held)
            nm_sop_build_end(sb, 0);
        return -NM_ENOMEM;
    }

    if (nm_inode_sb(ino) != sb) {
        /* 布局无法校验时失败关闭，不 iput。 */
        printk("NullMount: synthetic i_sb mismatch ino=%px got=%px want=%px\n",
               ino, nm_inode_sb(ino), sb);
        if (rinode)
            g_path_put(&rp);
        if (sop_held)
            nm_sop_build_end(sb, 0);
        return -NM_EIO;
    }

    mode = rinode ? nm_inode_mode(rinode) : (NM_S_IFREG | 0644);
    nm_inode_set_mode(ino, mode);
    nm_inode_set_uid(ino, rinode ? nm_inode_uid(rinode) : 0);
    nm_inode_set_gid(ino, rinode ? nm_inode_gid(rinode) : 0);

    ist = nm_state_get(ino);
    if (!ist)
        ist = nm_state_create(ino, 0);
    if (!ist) {
        /* 无 state 时绝不能 iput，否则触发 fs evict。 */
        printk("NullMount: synthetic state alloc failed, leaking inode\n");
        if (rinode)
            g_path_put(&rp);
        if (sop_held)
            nm_sop_build_end(sb, 0);
        return -NM_ENOMEM;
    }
    g_synth_total++;
    ist->synthetic = 1;
    ist->evicted = 0;
    ist->inode_ref = 0;
    ist->active = 1;
    ist->sb = sb;
    if (ist->backing) {
        g_iput((struct inode *)ist->backing);
        ist->backing = 0;
    }
    if (rinode && g_igrab)
        ist->backing = g_igrab((struct inode *)rinode);
    ist->parent_inode = parent ? parent->inode : 0;
    nm_memset(ist->name, 0, sizeof(ist->name));
    if (name && name_len) {
        unsigned int n = name_len;
        if (n >= sizeof(ist->name))
            n = sizeof(ist->name) - 1;
        nm_memcpy(ist->name, name, n);
    }
    if (!seed_dir_entries)
        nm_entry_add(ist, actual_path, uid_start, uid_end, deny_start, deny_end);

    /* synthetic inode 共享；子项按 UID 分别播种。 */
    if (seed_dir_entries && parent && name && name_len) {
        struct nm_entry *pe;
        for (pe = parent->entries; pe; pe = pe->next) {
            char rp[NM_PATH_MAX];
            u32 us, ue, ds, de;
            unsigned long fl;
            int valid = 0;

            nm_memset(rp, 0, sizeof(rp));
            fl = nm_lock_irqsave(&g_rule_lock);
            if (pe->active && pe->actual_path) {
                int n = (int)nm_strlen(pe->actual_path);
                if (n > 0 && n + 1 + (int)name_len < (int)sizeof(rp)) {
                    nm_memcpy(rp, pe->actual_path, (size_t)n);
                    rp[n] = '/';
                    nm_memcpy(rp + n + 1, name, name_len);
                    rp[n + 1 + (int)name_len] = 0;
                    us = pe->uid_start;
                    ue = pe->uid_end;
                    ds = pe->deny_start;
                    de = pe->deny_end;
                    valid = 1;
                }
            }
            nm_unlock_irqrestore(&g_rule_lock, fl);
            if (valid)
                nm_entry_add(ist, rp, us, ue, ds, de);
        }
    } else if (parent && name && name_len) {
        struct nm_child *c;
        for (c = parent->children; c; c = c->next) {
            char rp[NM_PATH_MAX];
            u32 us, ue, ds, de;
            unsigned long fl;
            int valid = 0;

            nm_memset(rp, 0, sizeof(rp));
            fl = nm_lock_irqsave(&g_rule_lock);
            if (c->active && !(c->flags & NM_FLAG_HIDE) && c->actual_path &&
                nm_name_eq(name, name_len, c->name)) {
                int n = (int)nm_strlen(c->actual_path);
                if (n < (int)sizeof(rp)) {
                    nm_memcpy(rp, c->actual_path, (size_t)n + 1);
                    us = c->uid_start;
                    ue = c->uid_end;
                    ds = c->deny_start;
                    de = c->deny_end;
                    valid = 1;
                }
            }
            nm_unlock_irqrestore(&g_rule_lock, fl);
            if (valid)
                nm_entry_add(ist, rp, us, ue, ds, de);
        }
    }
    ist->is_dir = ((mode & NM_S_IFMT) == NM_S_IFDIR);
    ist->replace_dir = 0;
    ist->uid_start = uid_start;
    ist->uid_end = uid_end;
    ist->deny_start = deny_start;
    ist->deny_end = deny_end;
    ist->actual_path = actual_path ? nm_strdup(actual_path) : 0;   /* 旧字符串保留 */
    if (ist->is_dir)
        nm_install_dir_ops(ist);
    else
        nm_install_file_ops(ist);

    {
        int secrc = nm_copy_inode_security(ino, rinode);
        if (secrc) {
            printk("NullMount: synthetic security init failed %d ino=%px\n",
                   secrc, ino);
            if (g_synth_total > 0)
                g_synth_total--;
            ist->active = 0;
            ist->synthetic = 0;
            ist->inode = 0;
            ist->fake_iop = 0;
            ist->fake_fop = 0;
            if (ist->backing) {
                g_iput((struct inode *)ist->backing);
                ist->backing = 0;
            }
            nm_release_entry_backings(ist);
            if (rinode)
                g_path_put(&rp);
            if (sop_held)
                nm_sop_build_end(sb, 0);
            return secrc;
        }
    }

    /* new_inode() 不返回 I_NEW，无需 unlock_new_inode()。 */
    g_d_add(dentry, (struct inode *)ino);
    if (rinode)
        g_path_put(&rp);
    if (sop_held)
        nm_sop_build_end(sb, 1);
    return 0;
}

static struct dentry *nm_lookup(struct inode *dir, struct dentry *dentry, unsigned int flags)
{
    struct nm_state *st;
    const char *name;
    unsigned int len;
    u32 uid;
    void *orig_iop;

    (void)flags;
    name = nm_dentry_name(dentry);
    len = nm_dentry_namelen(dentry);
    if (!name || !len)
        return 0;

    uid = (u32)current_uid();
    st = nm_state_get(dir);
    if (g_internal) {
        void *fn = (st && st->orig_iop) ? nm_iop_slot(st->orig_iop, IOP_LOOKUP) : 0;
        if (fn)
            return ((struct dentry *(*)(struct inode *, struct dentry *, unsigned int))fn)
                (dir, dentry, flags);
        return 0;
    }
    if (!g_active || !nm_state_ok(st, dir) || !st->active) {
        if (st && st->orig_iop) {
            void *fn = nm_iop_slot(st->orig_iop, IOP_LOOKUP);
            if (fn)
                return ((struct dentry *(*)(struct inode *, struct dentry *, unsigned int))fn)
                    (dir, dentry, flags);
        }
        return 0;
    }

    {
        struct nm_child_snap cs;
        if (!nm_child_copy(st, name, len, uid, &cs)) {
            if (cs.flags & NM_FLAG_HIDE) {
                /* 返回 ERR_PTR 丢弃 dentry，避免缓存 negative。 */
                return (struct dentry *)(long)(-NM_ENOENT);
            }
            {
                void *sb = nm_lookup_sb(st, dir, dentry);
                int rr;
                if (!sb)
                    return (struct dentry *)(long)(-NM_EIO);
                rr = nm_synthetic_lookup(dentry, sb, cs.actual_path,
                                         cs.uid_start, cs.uid_end,
                                         cs.deny_start, cs.deny_end,
                                         st, name, len, 0);
                return rr ? (struct dentry *)(long)rr : 0;
            }
        }
    }

    /* 无显式子项：replace 隐藏未知名字，普通目录从 backing 动态解析。 */
    if (st->is_dir) {
        char dpath[NM_PATH_MAX];
        if (nm_entry_copy(st, uid, dpath, sizeof(dpath)) != 0)
            goto nm_orig_lookup;
        {
            char rpb[NM_PATH_MAX];
            int n = (int)nm_strlen(dpath);
            if (n > 0 && n + 1 + (int)len < NM_PATH_MAX) {
                struct nm_path bp;
                nm_memcpy(rpb, dpath, (size_t)n);
                rpb[n] = '/';
                nm_memcpy(rpb + n + 1, name, len);
                rpb[n + 1 + (int)len] = 0;
                nm_memset(&bp, 0, sizeof(bp));
                if (!g_kern_path(rpb, 0, &bp)) {
                    {
                    void *bi = nm_path_inode(&bp);
                    struct nm_state *bs = bi ? nm_state_get(bi) : 0;
                    int cyc = bs && bs->active && bs->actual_path;
                    g_path_put(&bp);
                    if (cyc)
                        return (struct dentry *)(long)(-NM_ELOOP);
                    {
                        void *sb = nm_lookup_sb(st, dir, dentry);
                        int rr;
                        if (!sb)
                            return (struct dentry *)(long)(-NM_EIO);
                        rr = nm_synthetic_lookup(dentry, sb,
                                                 rpb, uid, uid, 0, 0,
                                                 st, name, len, 1);
                        if (!rr)
                            return 0;
                    }
                    }
                }
            }
        }
        if (st->replace_dir)
            return (struct dentry *)(long)(-NM_ENOENT);
    }

    /* 回退原 lookup */
nm_orig_lookup:
    orig_iop = st->orig_iop;
    if (orig_iop) {
        void *fn = nm_iop_slot(orig_iop, IOP_LOOKUP);
        if (fn)
            return ((struct dentry *(*)(struct inode *, struct dentry *, unsigned int))fn)
                (dir, dentry, flags);
    }
    return 0;

    return 0;
}

static int nm_getattr(const void *path, void *stat, u32 mask, unsigned int qflags)
{
    void *inode;
    struct nm_state *st;
    struct nm_path rp;
    char actual_path[NM_PATH_MAX];
    int err;
    u32 uid;

    g_getattr_calls++;
    uid = (u32)current_uid();
    if (!g_active)
        return -NM_EIO;
    inode = nm_path_inode(path);
    if (!inode)
        return -NM_EIO;
    st = nm_state_get(inode);
    if (!nm_state_ok(st, inode) || !st->active)
        return -NM_EIO;
    if (nm_entry_copy(st, uid, actual_path, sizeof(actual_path)) != 0) {
        void *fn = nm_iop_slot(st->orig_iop, (int)g_iop_getattr);
        if (fn)
            return ((int (*)(const void *, void *, u32, unsigned int))fn)(path, stat, mask, qflags);
        if (g_generic_fillattr)
            g_generic_fillattr(inode, stat);
        return 0;
    }

    nm_memset(&rp, 0, sizeof(rp));
    err = g_kern_path(actual_path, 0, &rp);
    if (err)
        return err;
    if (nm_path_inode(&rp) == inode) {
        void *fn;
        g_path_put(&rp);
        fn = nm_iop_slot(st->orig_iop, (int)g_iop_getattr);
        if (fn)
            return ((int (*)(const void *, void *, u32, unsigned int))fn)(path, stat, mask, qflags);
        if (g_generic_fillattr)
            g_generic_fillattr(inode, stat);
        return 0;
    }
    if ((++g_gat_depth) > NM_RECURSE_MAX) {
        void *fn;
        g_gat_depth--;
        g_path_put(&rp);
        fn = nm_iop_slot(st->orig_iop, (int)g_iop_getattr);
        if (fn)
            return ((int (*)(const void *, void *, u32, unsigned int))fn)(path, stat, mask, qflags);
        if (g_generic_fillattr)
            g_generic_fillattr(inode, stat);
        return 0;
    }
    err = g_vfs_getattr(&rp, stat, mask, qflags);
    g_gat_depth--;
    g_path_put(&rp);
    return err;
}

static int nm_open(struct inode *inode, struct file *file)
{
    struct nm_state *st;
    struct file *rf;
    char actual_path[NM_PATH_MAX];
    int flags;
    u32 uid;

    if (!g_active || g_unloading)
        return -NM_EIO;

    uid = (u32)current_uid();
    st = nm_state_get(inode);

    if (st && nm_state_ok(st, inode) && st->active && st->is_dir) {
        void *fn = st->orig_fop ? nm_fop_slot(st->orig_fop, FOP_OPEN) : 0;
        int ret = 0;
        if (fn)
            ret = ((int (*)(struct inode *, struct file *))fn)(inode, file);
        if (!ret)
            ret = nm_open_set(file, 0, st->orig_fop, 0, inode);
        return ret;
    }

    if (st && st->passthru) {
        if (st && st->orig_fop) {
            void *fn = nm_fop_slot(st->orig_fop, FOP_OPEN);
            if (fn)
                return ((int (*)(struct inode *, struct file *))fn)(inode, file);
        }
        return 0;
    }

    {
    int have = (nm_entry_copy(st, uid, actual_path, sizeof(actual_path)) == 0);
    if (!nm_state_ok(st, inode) || !st->active || !have) {
        if (nm_state_ok(st, inode) && st->active && !have) {
            if (st->synthetic || !st->system_path || !st->orig_fop)
                return -NM_ENOENT;
            flags = (int)(*(u32 *)((char *)file + F_FLAGS));
            if (flags < 0 || flags > 0x00ffffff)
                flags = NM_O_RDONLY;
            flags &= ~(NM_O_CREAT | NM_O_EXCL | NM_O_NOCTTY);
            st->passthru++;
            rf = g_filp_open(st->system_path, flags ? flags : NM_O_RDONLY, 0);
            st->passthru--;
            if (!rf || (unsigned long)rf >= (unsigned long)-4095)
                return -NM_ENOENT;
            /* 使用原 ops，绕过重定向。 */
            *(void **)((char *)rf + F_OP) = st->orig_fop;
            nm_open_set(file, rf, st->orig_fop, st->synthetic, inode);
            return 0;
        }
        if (st && st->orig_fop) {
            void *fn = nm_fop_slot(st->orig_fop, FOP_OPEN);
            if (fn)
                return ((int (*)(struct inode *, struct file *))fn)(inode, file);
        }
        return 0;
    }
    }
    if (!actual_path[0])
        return -NM_ENOENT;
    {
        struct nm_path bp;
        nm_memset(&bp, 0, sizeof(bp));
        if (!g_kern_path(actual_path, 0, &bp)) {
            void *bi = nm_path_inode(&bp);
            g_path_put(&bp);
            if (bi == inode) {
                void *fn = nm_fop_slot(st->orig_fop, FOP_OPEN);
                if (fn)
                    return ((int (*)(struct inode *, struct file *))fn)(inode, file);
                return 0;
            }
        }
    }

    flags = (int)(*(u32 *)((char *)file + F_FLAGS));
    if (flags < 0 || flags > 0x00ffffff)
        flags = NM_O_RDONLY;
    flags &= ~(NM_O_CREAT | NM_O_EXCL | NM_O_NOCTTY);
    if ((++g_open_depth) > NM_RECURSE_MAX) {
        g_open_depth--;
        return -NM_ELOOP;
    }
    rf = g_filp_open(actual_path, flags ? flags : NM_O_RDONLY, 0);
    g_open_depth--;
    if (!rf || (unsigned long)rf >= (unsigned long)-4095)
        return -NM_ENOENT;
    nm_open_set(file, rf, st->orig_fop, st->synthetic, inode);
    return 0;
}

static int nm_release(struct inode *inode, struct file *file)
{
    (void)inode;
    nm_open_del(file);
    return 0;
}

static long nm_read(struct file *file, char __user *buf, size_t count, long *ppos)
{
    struct nm_open *o;
    if (!g_active)
        return -NM_EIO;
    o = nm_open_get(file);
    if (!o) {
        struct nm_state *st = nm_state_get(*(void **)((char *)file + F_INODE));
        void *fn = st ? nm_fop_slot(st->orig_fop, FOP_READ) : 0;
        if (fn)
            return ((long (*)(struct file *, char __user *, size_t, long *))fn)
                (file, buf, count, ppos);
        return -NM_EIO;
    }
    {
        struct file *rf = (struct file *)o->rfile;
        long ret = g_vfs_read(rf, buf, count, ppos);
        nm_open_put(o);
        return ret;
    }
}

static long nm_write(struct file *file, const char __user *buf, size_t count, long *ppos)
{
    struct nm_open *o;
    if (!g_active)
        return -NM_EIO;
    o = nm_open_get(file);
    if (!o) {
        struct nm_state *st = nm_state_get(*(void **)((char *)file + F_INODE));
        void *fn = st ? nm_fop_slot(st->orig_fop, FOP_WRITE) : 0;
        if (fn)
            return ((long (*)(struct file *, const char __user *, size_t, long *))fn)
                (file, buf, count, ppos);
        return -NM_EIO;
    }
    {
        struct file *rf = (struct file *)o->rfile;
        long ret = g_vfs_write(rf, buf, count, ppos);
        nm_open_put(o);
        return ret;
    }
}

static long nm_file_pos_get(struct file *file)
{
    if (!file || !g_off_fpos)
        return -1;
    return *(long *)((char *)file + g_off_fpos);
}

static void nm_file_pos_set(struct file *file, long pos)
{
    if (file && g_off_fpos)
        *(long *)((char *)file + g_off_fpos) = pos;
}

static long nm_llseek(struct file *file, long off, int whence)
{
    struct nm_open *o;
    struct nm_state *st;
    struct file *rf;
    void *orig_llseek;
    long pos;

    if (!g_active)
        return -NM_EIO;
    st = nm_state_get(*(void **)((char *)file + F_INODE));
    orig_llseek = st ? nm_fop_slot(st->orig_fop, FOP_LLSEEK) : 0;
    o = nm_open_get(file);
    if (!o) {
        if (orig_llseek)
            return ((long (*)(struct file *, long, int))(void *)orig_llseek)
                (file, off, whence);
        return -NM_EIO;
    }
    rf = (struct file *)o->rfile;
    if (!rf) {
        nm_open_put(o);
        return -NM_EINVAL;
    }

    if (whence == NM_SEEK_SET) {
        pos = off;
    } else if (whence == NM_SEEK_CUR) {
        long cur = nm_file_pos_get(file);
        if (cur < 0 && orig_llseek)
            cur = ((long (*)(struct file *, long, int))(void *)orig_llseek)
                (file, 0, NM_SEEK_CUR);
        if (cur < 0)
            cur = 0;
        pos = cur + off;
    } else if (whence == NM_SEEK_END) {
        pos = g_vfs_llseek(rf, off, NM_SEEK_END);
    } else {
        pos = g_vfs_llseek(rf, off, whence);
    }
    if (pos >= 0) {
        g_vfs_llseek(rf, pos, NM_SEEK_SET);
        if (g_off_fpos)
            nm_file_pos_set(file, pos);
        else if (orig_llseek)
            ((long (*)(struct file *, long, int))(void *)orig_llseek)
                (file, pos, NM_SEEK_SET);
    }
    nm_open_put(o);
    return pos;
}


static void *nm_orig_slot(struct file *file, int slot)
{
    struct nm_state *st = nm_state_get(*(void **)((char *)file + F_INODE));
    return st ? nm_fop_slot(st->orig_fop, slot) : 0;
}

static long nm_read_iter(void *iocb, void *iter)
{
    struct file *file = *(struct file **)((char *)iocb + KIOCB_FILP);
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    if (!g_active) {
        nm_gate_leave();
        return -NM_EIO;
    }
    if (*(void **)((char *)iocb + KIOCB_COMPLETE)) {
        /* 异步完成期间不能安全替换 ki_filp */
        nm_gate_leave();
        return -NM_EOPNOTSUPP;
    }
    o = nm_open_get(file);
    if (!o) {
        fn = nm_orig_slot(file, FOP_READ_ITER);
        ret = fn ? ((long (*)(void *, void *))fn)(iocb, iter) : -NM_EINVAL;
        nm_gate_leave();
        return ret;
    }
    fn = o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_READ_ITER) : 0;
    if (fn) {
        void *saved = *(void **)((char *)iocb + KIOCB_FILP);
        *(void **)((char *)iocb + KIOCB_FILP) = o->rfile;
        ret = ((long (*)(void *, void *))fn)(iocb, iter);
        *(void **)((char *)iocb + KIOCB_FILP) = saved;
    } else {
        ret = -NM_EINVAL;
    }
    nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_write_iter(void *iocb, void *iter)
{
    struct file *file = *(struct file **)((char *)iocb + KIOCB_FILP);
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    if (!g_active) {
        nm_gate_leave();
        return -NM_EIO;
    }
    if (*(void **)((char *)iocb + KIOCB_COMPLETE)) {
        nm_gate_leave();
        return -NM_EOPNOTSUPP;
    }
    o = nm_open_get(file);
    if (!o) {
        fn = nm_orig_slot(file, FOP_WRITE_ITER);
        ret = fn ? ((long (*)(void *, void *))fn)(iocb, iter) : -NM_EINVAL;
        nm_gate_leave();
        return ret;
    }
    fn = o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_WRITE_ITER) : 0;
    if (fn) {
        void *saved = *(void **)((char *)iocb + KIOCB_FILP);
        *(void **)((char *)iocb + KIOCB_FILP) = o->rfile;
        ret = ((long (*)(void *, void *))fn)(iocb, iter);
        *(void **)((char *)iocb + KIOCB_FILP) = saved;
    } else {
        ret = -NM_EINVAL;
    }
    nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_forward_file(struct file *file, int slot, int nargs, long a1, long a2, long a3)
{
    struct nm_open *o;
    void *fn;
    long ret;

    (void)nargs;
    o = nm_open_get(file);
    if (o) {
        fn = o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), slot) : 0;
        if (fn && slot == FOP_FSYNC)
            ret = ((long (*)(struct file *, long, long, int))(void *)fn)
                ((struct file *)o->rfile, a1, a2, (int)a3);
        else if (fn)
            ret = ((long (*)(struct file *, long, long))fn)((struct file *)o->rfile, a1, a2);
        else
            ret = -NM_EINVAL;
        nm_open_put(o);
        return ret;
    }
    fn = nm_orig_slot(file, slot);
    if (!fn)
        return -NM_EINVAL;
    if (slot == FOP_FSYNC)
        return ((long (*)(struct file *, long, long, int))(void *)fn)(file, a1, a2, (int)a3);
    return ((long (*)(struct file *, long, long))fn)(file, a1, a2);
}

static int nm_fsync(struct file *file, long start, long end, int datasync)
{
    long ret;
    if (nm_gate_enter())
        return -NM_EIO;
    ret = nm_forward_file(file, FOP_FSYNC, 1, start, end, datasync);
    nm_gate_leave();
    return (int)ret;
}

static long nm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_IOCTL) : 0)
           : nm_orig_slot(file, FOP_IOCTL);
    if (!fn)
        ret = -NM_ENOTTY;
    else if (o)
        ret = ((long (*)(struct file *, unsigned int, unsigned long))(void *)fn)
            ((struct file *)o->rfile, cmd, arg);
    else
        ret = ((long (*)(struct file *, unsigned int, unsigned long))(void *)fn)(file, cmd, arg);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_COMPAT_IOCTL) : 0)
           : nm_orig_slot(file, FOP_COMPAT_IOCTL);
    if (!fn)
        ret = -NM_ENOTTY;
    else if (o)
        ret = ((long (*)(struct file *, unsigned int, unsigned long))(void *)fn)
            ((struct file *)o->rfile, cmd, arg);
    else
        ret = ((long (*)(struct file *, unsigned int, unsigned long))(void *)fn)(file, cmd, arg);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_splice_read(struct file *file, long *ppos, void *pipe, size_t len, unsigned int flags)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_SPLICE_READ) : 0)
           : nm_orig_slot(file, FOP_SPLICE_READ);
    if (!fn)
        ret = -NM_EINVAL;
    else if (o) {
        if (!ppos)
            nm_sync_backing_pos(file, (struct file *)o->rfile);
        ret = ((long (*)(struct file *, long *, void *, size_t, unsigned int))(void *)fn)
            ((struct file *)o->rfile, ppos, pipe, len, flags);
    }
    else
        ret = ((long (*)(struct file *, long *, void *, size_t, unsigned int))(void *)fn)
            (file, ppos, pipe, len, flags);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_splice_write(void *pipe, struct file *file, long *ppos, size_t len, unsigned int flags)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_SPLICE_WRITE) : 0)
           : nm_orig_slot(file, FOP_SPLICE_WRITE);
    if (!fn)
        ret = -NM_EINVAL;
    else if (o)
        ret = ((long (*)(void *, struct file *, long *, size_t, unsigned int))(void *)fn)
            (pipe, (struct file *)o->rfile, ppos, len, flags);
    else
        ret = ((long (*)(void *, struct file *, long *, size_t, unsigned int))(void *)fn)
            (pipe, file, ppos, len, flags);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_fallocate(struct file *file, int mode, long off, long len)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_FALLOCATE) : 0)
           : nm_orig_slot(file, FOP_FALLOCATE);
    if (!fn)
        ret = -NM_EINVAL;
    else if (o)
        ret = ((long (*)(struct file *, int, long, long))(void *)fn)
            ((struct file *)o->rfile, mode, off, len);
    else
        ret = ((long (*)(struct file *, int, long, long))(void *)fn)(file, mode, off, len);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_copy_file_range(struct file *in, long in_off, struct file *out,
                               long out_off, size_t len, unsigned int flags)
{
    struct nm_open *oi, *oo;
    struct file *ri = in, *ro = out;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    oi = nm_open_get(in);
    oo = nm_open_get(out);
    if (oi && oi->rfile)
        ri = (struct file *)oi->rfile;
    if (oo && oo->rfile)
        ro = (struct file *)oo->rfile;
    fn = nm_fop_slot(*(void **)((char *)ri + F_OP), FOP_COPY_FILE_RANGE);
    ret = fn ? ((long (*)(struct file *, long, struct file *, long, size_t, unsigned int))(void *)fn)
        (ri, in_off, ro, out_off, len, flags) : -NM_EINVAL;
    if (oi)
        nm_open_put(oi);
    if (oo)
        nm_open_put(oo);
    nm_gate_leave();
    return ret;
}

static unsigned int nm_poll(struct file *file, void *wait)
{
    struct nm_open *o;
    void *fn;
    unsigned int ret;

    if (nm_gate_enter())
        return 0;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_POLL) : 0)
           : nm_orig_slot(file, FOP_POLL);
    if (!fn)
        ret = 0;
    else if (o)
        ret = ((unsigned int (*)(struct file *, void *))(void *)fn)((struct file *)o->rfile, wait);
    else
        ret = ((unsigned int (*)(struct file *, void *))(void *)fn)(file, wait);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}


static int nm_flush(struct file *file, void *id)
{
    struct nm_open *o;
    void *fn;
    int ret;

    if (nm_gate_enter())
        return 0;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_FLUSH) : 0)
           : nm_orig_slot(file, FOP_FLUSH);
    if (!fn)
        ret = 0;
    else if (o)
        ret = ((int (*)(struct file *, void *))(void *)fn)((struct file *)o->rfile, id);
    else
        ret = ((int (*)(struct file *, void *))(void *)fn)(file, id);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_fadvise(struct file *file, long start, long len, int advice)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_FADVISE) : 0)
           : nm_orig_slot(file, FOP_FADVISE);
    if (!fn)
        ret = -NM_EINVAL;
    else if (o)
        ret = ((long (*)(struct file *, long, long, int))(void *)fn)
            ((struct file *)o->rfile, start, len, advice);
    else
        ret = ((long (*)(struct file *, long, long, int))(void *)fn)(file, start, len, advice);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static long nm_sendpage(struct file *file, void *page, int offset, size_t size,
                        long *ppos, int more)
{
    struct nm_open *o;
    void *fn;
    long ret;

    if (nm_gate_enter())
        return -NM_EIO;
    o = nm_open_get(file);
    fn = o ? (o->rfile ? nm_fop_slot(*(void **)((char *)o->rfile + F_OP), FOP_SENDPAGE) : 0)
           : nm_orig_slot(file, FOP_SENDPAGE);
    if (!fn)
        ret = -NM_EINVAL;
    else if (o) {
        if (!ppos)
            nm_sync_backing_pos(file, (struct file *)o->rfile);
        ret = ((long (*)(struct file *, void *, int, size_t, long *, int))(void *)fn)
            ((struct file *)o->rfile, page, offset, size, ppos, more);
    }
    else
        ret = ((long (*)(struct file *, void *, int, size_t, long *, int))(void *)fn)
            (file, page, offset, size, ppos, more);
    if (o)
        nm_open_put(o);
    nm_gate_leave();
    return ret;
}

static int nm_mmap(struct file *file, void *vma)
{
    struct nm_open *o;
    struct nm_state *st;
    struct file *mf;
    int off, ret;
    unsigned int flags;

    if (!g_active)
        return -NM_EIO;
    o = nm_open_get(file);
    if (!o)
        return -NM_EIO;
    nm_open_put(o);

    st = nm_state_get(*(void **)((char *)file + F_INODE));
    if (!st || st->magic != NM_STATE_MAGIC)
        return -NM_EIO;
    {
        char actual_path[NM_PATH_MAX];
        if (nm_entry_copy(st, (u32)current_uid(), actual_path, sizeof(actual_path)) != 0)
            return -NM_EIO;
        flags = (*(u32 *)((char *)file + F_FLAGS)) & ~(u32)(NM_O_CREAT | NM_O_EXCL | NM_O_NOCTTY);
        mf = g_filp_open(actual_path, flags ? (int)flags : NM_O_RDONLY, 0);
    }
    if (!mf || (unsigned long)mf >= (unsigned long)-4095)
        return -NM_ENOENT;

    /* 扫描 vma 找唯一原 file 指针，避免误命中 vm_private_data。 */
    {
        int hits = 0;
        off = -1;
        for (int q = 0; q + (int)sizeof(void *) <= 512; q += sizeof(void *)) {
            if (*(void **)((char *)vma + q) == (void *)file) {
                hits++;
                off = q;
            }
        }
        if (hits != 1) {
            g_fput(mf);
            return -NM_EIO;
        }
    }

    *(void **)((char *)vma + off) = mf;
    {
        void *fop = *(void **)((char *)mf + F_OP);
        void *mfn = nm_fop_slot(fop, FOP_MMAP);
        if (!mfn) {
            *(void **)((char *)vma + off) = file;
            g_fput(mf);
            return -NM_ENODEV;
        }
        ret = ((int (*)(struct file *, void *))mfn)(mf, vma);
    }
    if (ret) {
        *(void **)((char *)vma + off) = file;
        g_fput(mf);
    } else {
        /* VMA 持有原 file 引用；替换后释放，避免 open 表泄漏。 */
        g_fput((struct file *)file);
    }
    return ret;
}

/* dir_context：4.19 actor 返回 int */
struct nm_dctx {
    int (*actor)(struct nm_dctx *, const char *, int, loff_t, u64, unsigned int);
    long long pos;
};

struct nm_proxy {
    struct nm_dctx ctx;
    void *orig;
    struct nm_state *st;
    int emitted;
};

static int nm_dctx_emit(struct nm_dctx *ctx, const char *name, int len, u64 ino, unsigned int type)
{
    if (!ctx->actor)
        return -1;
    return ctx->actor(ctx, name, len, ctx->pos, ino, type);
}

static int nm_proxy_actor(struct nm_dctx *ctx, const char *name, int namelen, loff_t offset,
                          u64 ino, unsigned int d_type)
{
    struct nm_proxy *p = (struct nm_proxy *)((char *)ctx - __builtin_offsetof(struct nm_proxy, ctx));
    struct nm_dctx *orig = (struct nm_dctx *)p->orig;
    u32 uid = (u32)current_uid();
    int ret;

    if (namelen > 0 && !(namelen <= 2 && name[0] == '.' && (namelen == 1 || name[1] == '.'))) {
        struct nm_child_snap cs;
        if (!nm_child_copy(p->st, name, (unsigned int)namelen, uid, &cs)) {
            orig->pos = offset;
            return 0; /* 过滤 */
        }
    }
    ((struct nm_dctx *)orig)->pos = offset;
    ret = orig->actor(orig, name, namelen, offset, ino, d_type);
    ctx->pos = orig->pos;
    p->emitted = 1;
    return ret;
}

static int nm_call_iterate(void *rfile, void *ctx)
{
    void *fop = *(void **)((char *)rfile + F_OP);
    void *fn = nm_fop_slot(fop, FOP_ITERATE_SHARED);
    if (!fn)
        fn = nm_fop_slot(fop, FOP_ITERATE);
    if (!fn)
        return -NM_ENOTDIR;
    return ((int (*)(struct file *, void *))fn)((struct file *)rfile, ctx);
}

static int nm_iterate(struct file *file, void *ctx)
{
    struct nm_state *st;
    struct nm_dctx *dc = (struct nm_dctx *)ctx;
    u32 uid;

    if (!g_active)
        return -NM_EIO;
    uid = (u32)current_uid();
    st = nm_state_get(*(void **)((char *)file + F_INODE));
    if (!nm_state_ok(st, *(void **)((char *)file + F_INODE)))
        return -NM_ENOTDIR;
    if (nm_uid_excluded(uid))
        return g_orig_iterate_impl(file, ctx, st);
    if (!st->active)
        return g_orig_iterate_impl(file, ctx, st);

    /* 目录规则只列当前 UID 的 backing 目录；未命中的 UID 保持原目录。 */
    if (st->actual_dir_file) {
        int r;
        if (!nm_entry_select(st, uid))
            return g_orig_iterate_impl(file, ctx, st);
        if ((++g_iter_depth) > NM_RECURSE_MAX) {
            g_iter_depth--;
            return 0;
        }
        r = nm_call_iterate(st->actual_dir_file, ctx);
        g_iter_depth--;
        return r;
    }

    /* 继续虚拟子项 */
    if (NM_POS_IS_MAGIC(dc->pos)) {
        u32 idx = (u32)dc->pos;
        if (idx & NM_POS_DONE)
            return 0;
        goto emit_virtual;
    }

    /* 阶段 1：原目录项，按 hide/注入过滤 */
    {
        struct nm_proxy proxy;
        int res;
        nm_memset(&proxy, 0, sizeof(proxy));
        proxy.ctx.actor = nm_proxy_actor;
        proxy.ctx.pos = dc->pos;
        proxy.orig = ctx;
        proxy.st = st;
        res = g_orig_iterate_impl(file, &proxy.ctx, st);
        dc->pos = proxy.ctx.pos;
        if (res < 0 || proxy.emitted)
            return res;
    }

    dc->pos = (long long)((u64)NM_POS_MAGIC << 48);

emit_virtual:
    {
        u32 idx = (u32)dc->pos;
        u32 seen = 0, total = 0, i;
        struct nm_iter_item { char name[NM_NAME_MAX]; };
        struct nm_iter_item *items = 0;
        unsigned long fl;
        struct nm_child *c;

        fl = nm_lock_irqsave(&g_rule_lock);
        for (c = st->children; c; c = c->next) {
            if (!c->active || (c->flags & NM_FLAG_HIDE))
                continue;
            if (!nm_uid_match(c->uid_start, c->uid_end, c->deny_start, c->deny_end, uid))
                continue;
            if (nm_child_select_locked(st, c->name, (unsigned int)nm_strlen(c->name), uid) != c)
                continue;
            if (total < NM_ITER_MAX)
                total++;
        }
        nm_unlock_irqrestore(&g_rule_lock, fl);

        if (total) {
            items = g_kmalloc(total * sizeof(*items), NM_GFP_KERNEL);
            if (items) {
                u32 n = 0;
                fl = nm_lock_irqsave(&g_rule_lock);
                for (c = st->children; c && n < total; c = c->next) {
                    int ln;
                    if (!c->active || (c->flags & NM_FLAG_HIDE))
                        continue;
                    if (!nm_uid_match(c->uid_start, c->uid_end, c->deny_start, c->deny_end, uid))
                        continue;
                    if (nm_child_select_locked(st, c->name, (unsigned int)nm_strlen(c->name), uid) != c)
                        continue;
                    ln = (int)nm_strlen(c->name);
                    if (ln >= NM_NAME_MAX)
                        ln = NM_NAME_MAX - 1;
                    nm_memcpy(items[n].name, c->name, (size_t)ln);
                    items[n].name[ln] = 0;
                    n++;
                }
                nm_unlock_irqrestore(&g_rule_lock, fl);
                total = n;
            } else {
                total = 0;
            }
        }

        for (i = 0; i < total; i++) {
            u64 pos;
            if (seen++ < idx)
                continue;
            pos = ((u64)NM_POS_MAGIC << 48) | idx;
            dc->pos = (long long)pos;
            if (nm_dctx_emit(dc, items[i].name, (int)nm_strlen(items[i].name), 0, NM_S_IFREG) != 0) {
                dc->pos = (long long)pos; /* 重试当前项 */
                g_kfree(items);
                return 0;
            }
            dc->pos = (long long)(pos + 1);
            idx++;
        }
        if (items)
            g_kfree(items);
        dc->pos = (long long)(((u64)NM_POS_MAGIC << 48) | NM_POS_DONE);
        return 0;
    }
}

/* 用保存的 state 调原 iterate，避免递归进入 fake fops。 */
static int g_orig_iterate_impl(struct file *file, void *ctx, struct nm_state *st)
{
    void *fop = st ? st->orig_fop : 0;
    void *fn = nm_fop_slot(fop, FOP_ITERATE_SHARED);
    if (!fn)
        fn = nm_fop_slot(fop, FOP_ITERATE);
    if (!fn)
        return -NM_ENOTDIR;
    return ((int (*)(struct file *, void *))fn)(file, ctx);
}

/* ------------------------------------------------------------------ */
/* 命令处理                                                            */
/* ------------------------------------------------------------------ */

static int nm_parse_uint(const char *s, u32 *out)
{
    u32 v = 0;
    int any = 0;
    if (!s)
        return -1;
    while (*s >= '0' && *s <= '9') {
        u32 d = (u32)(*s - '0');
        if (v > (0xffffffffU - d) / 10)
            return -1;
        v = v * 10 + d;
        s++;
        any = 1;
    }
    if (!any || *s)
        return -1;
    *out = v;
    return 0;
}

static int nm_parse_range(const char *s, u32 *a, u32 *b)
{
    u32 first = 0, last = 0;
    const char *dash;
    char buf[16];
    unsigned int n;

    if (!s || !*s)
        return -1;
    dash = s;
    while (*dash && *dash != '-')
        dash++;
    n = (unsigned int)(dash - s);
    if (!n || n >= sizeof(buf))
        return -1;
    nm_memcpy(buf, s, n);
    buf[n] = 0;
    if (nm_parse_uint(buf, &first))
        return -1;
    if (!*dash) {
        last = first;
    } else {
        if (!dash[1] || nm_parse_uint(dash + 1, &last))
            return -1;
    }
    if (last < first) {
        u32 t = first;
        first = last;
        last = t;
    }
    *a = first;
    *b = last;
    return 0;
}

static void nm_out_json_str(const char *s)
{
    nm_out_str("\"");
    if (s) {
        while (*s) {
            char c = *s++;
            if (c == '"' || c == '\\') {
                char b[2];
                b[0] = '\\';
                b[1] = c;
                nm_out_append(b, 2);
            } else if ((unsigned char)c < 0x20) {
                nm_out_str("\\u00");
                nm_out_hex((unsigned long)(unsigned char)c);
            } else {
                nm_out_append(&c, 1);
            }
        }
    }
    nm_out_str("\"");
}

static int nm_uid_exclude_add(u32 uid)
{
    int i, ret = 0;
    unsigned long fl = nm_lock_irqsave(&g_rule_lock);
    for (i = 0; i < g_uid_exclude_count; i++) {
        if (g_uid_exclude[i] == uid)
            goto out;
    }
    if (g_uid_exclude_count >= NM_MAX_UID_EXCLUDE) {
        ret = -NM_ENOSPC;
        goto out;
    }
    g_uid_exclude[g_uid_exclude_count++] = uid;
out:
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return ret;
}

static int nm_uid_exclude_del(u32 uid)
{
    int i, j, found = 0;
    unsigned long fl = nm_lock_irqsave(&g_rule_lock);
    for (i = 0; i < g_uid_exclude_count; i++) {
        if (g_uid_exclude[i] == uid) {
            for (j = i; j + 1 < g_uid_exclude_count; j++)
                g_uid_exclude[j] = g_uid_exclude[j + 1];
            g_uid_exclude_count--;
            found = 1;
            break;
        }
    }
    nm_unlock_irqrestore(&g_rule_lock, fl);
    return found ? 0 : -NM_ENOENT;
}

static void nm_uid_exclude_clear(void)
{
    unsigned long fl = nm_lock_irqsave(&g_rule_lock);
    g_uid_exclude_count = 0;
    nm_unlock_irqrestore(&g_rule_lock, fl);
}

static int nm_cmd_rule_add(int argc, char **argv)
{
    int i, hide = 0, opaque = 0;
    u32 flags = 0, uid_start = 0, uid_end = 0;
    u32 deny_start = 0, deny_end = 0;
    char *paths[64];
    int np = 0;
    int ret = 0;

    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (!nm_strcmp(a, "--whiteout")) {
            hide = 1;
        } else if (!nm_strcmp(a, "--opaque")) {
            opaque = 1;
        } else if (!nm_strcmp(a, "--uid")) {
            if (i + 1 >= argc)
                return -NM_EINVAL;
            a = argv[++i];
            if (!nm_strcmp(a, "all")) {
                uid_start = 0;
                uid_end = 0;
            } else if (nm_parse_uint(a, &uid_start)) {
                return -NM_EINVAL;
            } else {
                uid_end = uid_start;
            }
        } else if (!nm_strcmp(a, "--uid-range")) {
            if (i + 1 >= argc)
                return -NM_EINVAL;
            a = argv[++i];
            if (!nm_strcmp(a, "all")) {
                uid_start = 0;
                uid_end = 0xffffffffU;
            } else if (nm_parse_range(a, &uid_start, &uid_end)) {
                return -NM_EINVAL;
            }
        } else if (!nm_strcmp(a, "--uid-excluded")) {
            if (i + 1 >= argc)
                return -NM_EINVAL;
            if (nm_parse_range(argv[++i], &deny_start, &deny_end))
                return -NM_EINVAL;
        } else if (a[0] == '/') {
            if (np >= 64)
                return -NM_EINVAL;
            paths[np++] = (char *)a;
        } else {
            return -NM_EINVAL;
        }
    }

    if (hide && opaque)
        return -NM_EINVAL;
    if ((deny_start || deny_end) &&
        (!deny_start || !deny_end ||
         deny_start < uid_start || deny_end > uid_end))
        return -NM_EINVAL;
    if (hide)
        flags = NM_FLAG_HIDE;
    else if (opaque)
        flags = NM_FLAG_REPLACE;
    if (!np)
        return -NM_EINVAL;
    if (hide) {
        for (i = 0; i < np; i++)
            if (nm_add_rule(paths[i], 0, flags, uid_start, uid_end,
                            deny_start, deny_end))
                ret = -NM_EINVAL;
        return ret;
    }
    if (np & 1)
        return -NM_EINVAL;
    for (i = 0; i + 1 < np; i += 2)
        if (nm_add_rule(paths[i], paths[i + 1], flags, uid_start, uid_end,
                        deny_start, deny_end))
            ret = -NM_EINVAL;
    return ret;
}

static void nm_cmd_rule_list(int json)
{
    struct nm_rule *r;
    int first = 1;

    if (json)
        nm_out_str("[\n");

    for (r = g_rules; r; r = r->next) {
        char vp[NM_PATH_MAX], rp[NM_PATH_MAX];
        u32 flags = 0, us = 0, ue = 0, ds = 0, de = 0;
        int active = 0, has_rp = 0;
        unsigned long fl;

        vp[0] = 0;
        rp[0] = 0;
        fl = nm_lock_irqsave(&g_rule_lock);
        if (r->active) {
            int n;
            active = 1;
            flags = r->flags;
            us = r->uid_start;
            ue = r->uid_end;
            ds = r->deny_start;
            de = r->deny_end;
            if (r->system_path) {
                n = (int)nm_strlen(r->system_path);
                if (n >= (int)sizeof(vp)) n = (int)sizeof(vp) - 1;
                nm_memcpy(vp, r->system_path, (size_t)n);
                vp[n] = 0;
            }
            if (r->actual_path) {
                n = (int)nm_strlen(r->actual_path);
                if (n >= (int)sizeof(rp)) n = (int)sizeof(rp) - 1;
                nm_memcpy(rp, r->actual_path, (size_t)n);
                rp[n] = 0;
                has_rp = 1;
            }
        }
        nm_unlock_irqrestore(&g_rule_lock, fl);
        if (!active)
            continue;

        if (json) {
            nm_out_str(first ? "  {\"virtual\":" : ",\n  {\"virtual\":");
            nm_out_json_str(vp);
            if (flags & NM_FLAG_HIDE) {
                nm_out_str(",\"whiteout\":true");
            } else {
                nm_out_str(",\"real\":");
                nm_out_json_str(has_rp ? rp : "");
                if (flags & NM_FLAG_REPLACE)
                    nm_out_str(",\"opaque\":true");
            }
            if (us || ue || ds || de) {
                if (us == 0 && ue == 0) {
                    nm_out_str(",\"default\":true");
                } else {
                    nm_out_str(",\"uid\":");
                    nm_out_int(us);
                    nm_out_str(",\"uid_end\":");
                    nm_out_int(ue);
                }
                if (ds) {
                    nm_out_str(",\"deny_start\":");
                    nm_out_int(ds);
                    nm_out_str(",\"deny_end\":");
                    nm_out_int(de);
                }
            }
            nm_out_str("}");
            first = 0;
        } else {
            nm_out_str(vp);
            if (flags & NM_FLAG_HIDE) {
                nm_out_str(" (whiteout)");
            } else {
                nm_out_str(" -> ");
                nm_out_str(has_rp ? rp : "?");
                if (flags & NM_FLAG_REPLACE)
                    nm_out_str(" (opaque)");
            }
            if (us || ue) {
                nm_out_str(" [UID: ");
                if (us == ue) {
                    nm_out_int(us);
                } else {
                    nm_out_int(us);
                    nm_out_str("-");
                    nm_out_int(ue);
                }
                if (ds) {
                    nm_out_str(" excl ");
                    if (ds == de) {
                        nm_out_int(ds);
                    } else {
                        nm_out_int(ds);
                        nm_out_str("-");
                        nm_out_int(de);
                    }
                }
                nm_out_str("]");
            }
            nm_out_str("\n");
        }
    }

    if (json)
        nm_out_str(first ? "]\n" : "\n]\n");
}

static void nm_cmd_rule_del(int argc, char **argv)
{
    int i, have_uid = 0, filter;
    u32 uid_start = 0, uid_end = 0, deny_start = 0, deny_end = 0;
    char *paths[64];
    int np = 0;

    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (!nm_strcmp(a, "--uid")) {
            if (i + 1 >= argc)
                return;
            a = argv[++i];
            if (!nm_strcmp(a, "all")) {
                uid_start = 0;
                uid_end = 0;
            } else if (nm_parse_uint(a, &uid_start)) {
                return;
            } else {
                uid_end = uid_start;
            }
            have_uid = 1;
        } else if (!nm_strcmp(a, "--uid-range")) {
            if (i + 1 >= argc)
                return;
            a = argv[++i];
            if (!nm_strcmp(a, "all")) {
                uid_start = 0;
                uid_end = 0xffffffffU;
            } else if (nm_parse_range(a, &uid_start, &uid_end)) {
                return;
            }
            have_uid = 1;
        } else if (!nm_strcmp(a, "--uid-excluded")) {
            if (i + 1 >= argc)
                return;
            if (nm_parse_range(argv[++i], &deny_start, &deny_end))
                return;
            have_uid = 1;
        } else if (a[0] == '/') {
            if (np >= 64)
                return;
            paths[np++] = (char *)a;
        } else {
            return;
        }
    }

    if ((deny_start || deny_end) &&
        (!deny_start || !deny_end ||
         deny_start < uid_start || deny_end > uid_end)) {
        nm_out_str("error: invalid uid scope\n");
        return;
    }

    filter = have_uid ? 1 : 0;
    for (i = 0; i < np; i++) {
        if (nm_del_rule(paths[i], uid_start, uid_end,
                        deny_start, deny_end, filter))
            nm_out_str("error: no such rule\n");
    }
}

static void nm_cmd_rule(int argc, char **argv)
{
    if (argc < 1)
        return;

    if (!nm_strcmp(argv[0], "add")) {
        if (nm_cmd_rule_add(argc - 1, argv + 1))
            nm_out_str("error: rule add failed\n");
    } else if (!nm_strcmp(argv[0], "del")) {
        nm_cmd_rule_del(argc - 1, argv + 1);
    } else if (!nm_strcmp(argv[0], "list")) {
        int json = 0;
        int i;
        for (i = 1; i < argc; i++) {
            if (!nm_strcmp(argv[i], "--json") || !nm_strcmp(argv[i], "json"))
                json = 1;
        }
        nm_cmd_rule_list(json);
    } else if (!nm_strcmp(argv[0], "clear")) {
        nm_clear_rule();
    }
}

static void nm_cmd_uid(int argc, char **argv)
{
    int i;
    u32 uid;

    if (argc < 1)
        return;

    if (!nm_strcmp(argv[0], "add") || !nm_strcmp(argv[0], "del")) {
        int add = !nm_strcmp(argv[0], "add");
        for (i = 1; i < argc; i++) {
            if (nm_parse_uint(argv[i], &uid)) {
                nm_out_str("error: invalid uid\n");
                return;
            }
            if (add)
                nm_uid_exclude_add(uid);
            else
                nm_uid_exclude_del(uid);
        }
    } else if (!nm_strcmp(argv[0], "list")) {
        int first = 1;
        unsigned long fl = nm_lock_irqsave(&g_rule_lock);
        nm_out_str("[");
        for (i = 0; i < g_uid_exclude_count; i++) {
            if (!first)
                nm_out_str(",");
            nm_out_int(g_uid_exclude[i]);
            first = 0;
        }
        nm_out_str("]\n");
        nm_unlock_irqrestore(&g_rule_lock, fl);
    } else if (!nm_strcmp(argv[0], "clear")) {
        nm_uid_exclude_clear();
    } else if (!nm_strcmp(argv[0], "block_isolated")) {
        if (argc < 2) {
            nm_out_str(g_block_isolated ? "1\n" : "0\n");
        } else if (!nm_strcmp(argv[1], "on") || !nm_strcmp(argv[1], "1")) {
            g_block_isolated = 1;
        } else if (!nm_strcmp(argv[1], "off") || !nm_strcmp(argv[1], "0")) {
            g_block_isolated = 0;
        }
    }
}

static void nm_cmd_clear(int argc, char **argv)
{
    if (argc >= 2 && !nm_strcmp(argv[1], "rules")) {
        nm_clear_rule();
    } else if (argc >= 2 && !nm_strcmp(argv[1], "uid")) {
        nm_uid_exclude_clear();
    } else {
        nm_clear_rule();
        nm_uid_exclude_clear();
    }
}

/* 支持单/双引号和反斜杠的空格分词。 */
static int nm_tokenize(char *line, char **argv, int max)
{
    char *p = line;
    int argc = 0;

    while (*p && argc < max) {
        char *w;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        argv[argc++] = w = p;
        while (*p && *p != ' ' && *p != '\t') {
            if (*p == '\'' || *p == '"') {
                char q = *p++;
                while (*p && *p != q)
                    *w++ = *p++;
                if (*p == q)
                    p++;
            } else if (*p == '\\' && p[1]) {
                p++;
                *w++ = *p++;
            } else {
                *w++ = *p++;
            }
        }
        if (*p)
            p++;
        *w = 0;
    }
    return argc;
}

static void nm_cmd_exec(char *line)
{
    char *argv[64];
    int argc = nm_tokenize(line, argv, 64);

    if (!argc)
        return;

    if (!nm_strcmp(argv[0], "rule")) {
        nm_cmd_rule(argc - 1, argv + 1);
        return;
    }
    if (!nm_strcmp(argv[0], "uid")) {
        nm_cmd_uid(argc - 1, argv + 1);
        return;
    }
    if (!nm_strcmp(argv[0], "clear")) {
        nm_cmd_clear(argc, argv);
        return;
    }
    if (!nm_strcmp(argv[0], "version")) {
        nm_out_str("1 " NM_VER "\n");
        return;
    }
}

/* ------------------------------------------------------------------ */
/* proc 节点                                                           */
/* ------------------------------------------------------------------ */

static long nm_proc_read(void *file, char __user *buf, unsigned long count, long *ppos)
{
    char tmp[512];
    unsigned long n = 0;
    unsigned long fl;
    int copied;
    (void)file;
    (void)ppos;

    if (current_uid() != 0)
        return -NM_EPERM;
    if (g_paused)
        return -NM_EIO;

    fl = nm_lock_irqsave(&g_out_lock);
    if (g_out && g_out_pos < g_out_len) {
        n = g_out_len - g_out_pos;
        if (n > count)
            n = count;
        if (n > sizeof(tmp))
            n = sizeof(tmp);
        nm_memcpy(tmp, g_out + g_out_pos, n);
        g_out_pos += (unsigned int)n;
        if (g_out_pos >= g_out_len) {
            g_out_len = 0;
            g_out_pos = 0;
        }
    }
    nm_unlock_irqrestore(&g_out_lock, fl);

    if (!n)
        return 0;
    copied = compat_copy_to_user(buf, tmp, (int)n);
    return copied > 0 ? copied : -NM_EIO;
}

static long nm_proc_write(void *file, const char __user *buf, unsigned long count, long *ppos)
{
    char *cmd;
    long n;
    char *line;
    (void)file;
    (void)ppos;

    if (current_uid() != 0)
        return -NM_EPERM;
    if (g_paused)
        return -NM_EIO;
    if (!count)
        return 0;
    if (count > 65536)
        return -NM_EINVAL;

    cmd = (char *)g_kmalloc(count + 1, NM_GFP_KERNEL);
    if (!cmd)
        return -NM_ENOMEM;
    n = compat_strncpy_from_user(cmd, buf, (long)count);
    if (n <= 0) {
        g_kfree(cmd);
        return -NM_EIO;
    }
    cmd[count] = 0;

    nm_out_reset();
    line = cmd;
    while (*line) {
        char *end = line;
        while (*end && *end != '\n')
            end++;
        if (*end)
            *end++ = 0;
        while (*line == ' ' || *line == '\t')
            line++;
        if (*line)
            nm_cmd_exec(line);
        line = end;
    }
    g_kfree(cmd);
    return (long)count;
}

static int nm_proc_open(void *inode, void *file)
{
    unsigned long fl;
    if (g_unloading)
        return -NM_EIO;
    fl = nm_lock_irqsave(&g_open_lock);
    g_proc_open_count++;
    nm_unlock_irqrestore(&g_open_lock, fl);
    (void)inode;
    (void)file;
    return 0;
}

static void nm_drop_proc_dentry(void)
{
    struct nm_path pp;

    if (!g_active)
        return;
    nm_memset(&pp, 0, sizeof(pp));
    if (g_kern_path("/proc", NM_LOOKUP_FOLLOW | NM_LOOKUP_DIRECTORY, &pp))
        return;
    nm_drop_dentry(pp.dentry, NM_NAME);
    g_path_put(&pp);
}

static int nm_proc_release(void *inode, void *file)
{
    unsigned long fl = nm_lock_irqsave(&g_open_lock);
    if (g_proc_open_count > 0)
        g_proc_open_count--;
    nm_unlock_irqrestore(&g_open_lock, fl);
    nm_drop_proc_dentry();
    (void)inode;
    (void)file;
    return 0;
}

/* 静态 proc fops（4.19: read@16, write@24） */
static void *g_proc_fops[FOP_SLOTS];

/* ------------------------------------------------------------------ */
/* offset 探测                                                         */
/* ------------------------------------------------------------------ */

/* probe 路径可能使用的目录 iops；按数据符号地址匹配，无需解引用。 */
static const char *const nm_dir_ops_syms[] = {
    "ext4_dir_inode_operations",
    "erofs_dir_inode_operations",
    "f2fs_dir_inode_operations",
    "proc_dir_inode_operations",
    "shmem_dir_inode_operations",
    "simple_dir_inode_operations",
    "tmpfs_dir_inode_operations",
    "devtmpfs_dir_inode_operations",
    0,
};

static int nm_match_ptr(void *inode, unsigned long val, unsigned int *off)
{
    unsigned int o;
    if (!val)
        return 0;
    for (o = 0; o + sizeof(void *) <= 512; o += sizeof(void *)) {
        if (*(unsigned long *)((char *)inode + o) == val) {
            *off = o;
            return 1;
        }
    }
    return 0;
}

/* 有界指针追踪：只解引用真实内核镜像范围内的候选。 */
static int nm_match_iop_table(void *inode, unsigned long lo, unsigned long hi,
                              unsigned long lookup, unsigned int *off)
{
    unsigned int o;
    if (!lo || !hi || lo >= hi)
        return 0;
    for (o = 0; o + sizeof(void *) <= 512; o += sizeof(void *)) {
        unsigned long p = *(unsigned long *)((char *)inode + o);
        if (p < lo || p >= hi || (p & 7))
            continue;
        if (*(unsigned long *)p == lookup) {
            *off = o;
            return 1;
        }
    }
    return 0;
}

static void nm_detect_getattr_slot(void *inode)
{
    static const char *const getattr_syms[] = {
        "ext4_getattr", "ext4_getattr.cfi_jt",
        "f2fs_getattr", "f2fs_getattr.cfi_jt",
        "erofs_getattr", "erofs_getattr.cfi_jt",
        "shmem_getattr", "shmem_getattr.cfi_jt",
        "simple_getattr", "simple_getattr.cfi_jt",
        0,
    };
    void *iop;
    int k, i;

    if (!g_off_iop || !inode)
        return;
    iop = *(void **)((char *)inode + g_off_iop);
    if (!iop)
        return;
    for (k = 0; getattr_syms[k]; k++) {
        unsigned long a = kallsyms_lookup_name(getattr_syms[k]);
        if (!a)
            continue;
        for (i = 0; i < IOP_SLOTS; i++) {
            if (((unsigned long *)iop)[i] == a) {
                g_iop_getattr = (unsigned int)i;
                g_gat_src = getattr_syms[k];
                return;
            }
        }
    }
}

static int nm_discover(void)
{
    struct file *f = 0;
    void *inode;
    void *fop;
    const char *probe[] = { "/system/build.prop", "/system/etc/hosts",
                            "/vendor/build.prop", "/product/build.prop", 0 };
    const char *dirprobe[] = { "/system", "/vendor", "/product", "/proc", "/dev", 0 };
    const char *lookup_syms[] = { "ext4_lookup", "erofs_lookup", "f2fs_lookup", "proc_lookup",
                                  "simple_lookup", "shmem_lookup", 0 };
    unsigned long stext, kend;
    int i, j, k;

    for (i = 0; probe[i] && !f; i++) {
        struct file *t = g_filp_open ? g_filp_open(probe[i], NM_O_RDONLY, 0) : 0;
        if (t && (unsigned long)t < (unsigned long)-4095)
            f = t;
    }
    if (!f) {
        printk("NullMount: discovery: no probe file\n");
        return -NM_ENOENT;
    }
    inode = *(void **)((char *)f + F_INODE);
    fop = *(void **)((char *)f + F_OP);
    if (!inode || !fop) {
        g_fput(f);
        return -NM_ENOENT;
    }
    if (!nm_match_ptr(inode, (unsigned long)fop, &g_off_ifop)) {
        printk("NullMount: discovery: i_fop not found\n");
        g_fput(f);
        return -NM_ENOENT;
    }

    stext = kallsyms_lookup_name("_stext");
    kend = kallsyms_lookup_name("_end");

    for (i = 0; dirprobe[i] && !g_off_iop; i++) {
        void *dirf = g_filp_open ? g_filp_open(dirprobe[i], NM_O_RDONLY | NM_O_DIRECTORY, 0) : 0;
        void *dinode;
        if (!dirf || (unsigned long)dirf >= (unsigned long)-4095)
            continue;
        dinode = *(void **)((char *)dirf + F_INODE);

        /* 1) 符号匹配，不解引用 */
        for (k = 0; nm_dir_ops_syms[k] && !g_off_iop; k++) {
            unsigned long a = kallsyms_lookup_name(nm_dir_ops_syms[k]);
            if (a && nm_match_ptr(dinode, a, &g_off_iop)) {
                g_iop_src = nm_dir_ops_syms[k];
                break;
            }
        }
        /* 2) 对已知 lookup 做有界追踪 */
        for (j = 0; lookup_syms[j] && !g_off_iop; j++) {
            unsigned long fn = kallsyms_lookup_name(lookup_syms[j]);
            if (fn)
                nm_match_iop_table(dinode, stext, kend, fn, &g_off_iop);
        }
        g_fput(dirf);
    }
    if (!g_off_iop) {
        printk("NullMount: discovery: i_op not found\n");
        g_fput(f);
        return -NM_ENOENT;
    }
    nm_detect_getattr_slot(inode);

    /* 探测 file::f_pos。 */
    {
        long end = g_vfs_llseek(f, 0, NM_SEEK_END);
        if (end > 1) {
            long p = end / 2;
            unsigned int o;
            if (g_vfs_llseek(f, p, NM_SEEK_SET) == p) {
                for (o = 0; o + sizeof(long) <= 256; o += sizeof(long)) {
                    if (*(long *)((char *)f + o) != p)
                        continue;
                    if (g_vfs_llseek(f, p + 1, NM_SEEK_SET) != p + 1)
                        break;
                    if (*(long *)((char *)f + o) == p + 1) {
                        g_off_fpos = o;
                        break;
                    }
                }
                g_vfs_llseek(f, 0, NM_SEEK_SET);
            }
        }
    }

    /* 注入 inode 的 SELinux 标签在 nm_lookup() 复制。 */
    g_fput(f);
    if ((g_off_iop & 7) || (g_off_ifop & 7) || g_off_iop >= 512 || g_off_ifop >= 512) {
        printk("NullMount: discovery: bad offsets %u/%u\n", g_off_iop, g_off_ifop);
        return -NM_ENOENT;
    }
    printk("NullMount: offsets iop=%u ifop=%u fpos=%u gat=%u(%s) src=%s\n",
           g_off_iop, g_off_ifop, g_off_fpos, g_iop_getattr, g_gat_src,
           g_iop_src ? g_iop_src : "bounded-chase");
    return 0;
}

/* ------------------------------------------------------------------ */
/* 初始化 / 退出                                                       */
/* ------------------------------------------------------------------ */

static int nm_resolve(void)
{
#define RES(fn, name, type)                              \
    do {                                                 \
        fn = (type)kallsyms_lookup_name(name);           \
        if (!fn) {                                       \
            printk("NullMount: missing symbol %s\n", name); \
            return -NM_ENOSYS;                           \
        }                                                \
    } while (0)

    if (!kallsyms_lookup_name) {
        printk("NullMount: kallsyms_lookup_name unavailable\n");
        return -NM_ENOSYS;
    }
    RES(g_kern_path, "kern_path", nm_kern_path_fn);
    RES(g_path_put, "path_put", nm_path_put_fn);
    RES(g_filp_open, "filp_open", nm_filp_open_fn);
    RES(g_fput, "fput", nm_fput_fn);
    RES(g_vfs_read, "vfs_read", nm_vfs_read_fn);
    RES(g_vfs_write, "vfs_write", nm_vfs_write_fn);
    RES(g_vfs_llseek, "vfs_llseek", nm_vfs_llseek_fn);
    RES(g_vfs_getattr, "vfs_getattr_nosec", nm_vfs_getattr_fn);
    RES(g_vfs_truncate, "vfs_truncate", nm_vfs_truncate_fn);
    g_vfs_get_link = (nm_vfs_get_link_fn)kallsyms_lookup_name("vfs_get_link");
    g_d_path = (nm_d_path_fn)kallsyms_lookup_name("d_path");
    g_mnt_want_write = (nm_mnt_want_write_fn)kallsyms_lookup_name("mnt_want_write");
    g_mnt_drop_write = (nm_mnt_drop_write_fn)kallsyms_lookup_name("mnt_drop_write");
    g_kthread_create = (nm_kthread_create_fn)kallsyms_lookup_name("kthread_create_on_node");
    g_kthread_stop = (nm_kthread_stop_fn)kallsyms_lookup_name("kthread_stop");
    g_kthread_should_stop = (nm_kthread_should_stop_fn)kallsyms_lookup_name("kthread_should_stop");
    g_wake_up_process = (nm_wake_up_process_fn)kallsyms_lookup_name("wake_up_process");
    g_down_write = (nm_rwsem_op_fn)kallsyms_lookup_name("down_write");
    g_up_write = (nm_rwsem_op_fn)kallsyms_lookup_name("up_write");
    g_notify_change = (nm_notify_change_fn)kallsyms_lookup_name("notify_change");
    g_notify_change2 = (nm_notify_change2_fn)kallsyms_lookup_name("notify_change2");
    RES(g_new_inode, "new_inode", nm_new_inode_fn);
    RES(g_d_add, "d_add", nm_d_add_fn);
    RES(g_d_invalidate, "d_invalidate", nm_d_invalidate_fn);
    RES(g_iput, "iput", nm_iput_fn);
    g_igrab = (nm_igrab_fn)kallsyms_lookup_name("igrab");
    g_d_find_alias = (nm_d_find_alias_fn)kallsyms_lookup_name("d_find_alias");
    RES(g_dput, "dput", nm_dput_fn);
    g_shrink_dcache_parent = (nm_shrink_dcache_parent_fn)
        kallsyms_lookup_name("shrink_dcache_parent");
    g_d_hash_lookup = (nm_d_hash_lookup_fn)kallsyms_lookup_name("d_hash_and_lookup");
    g_generic_fillattr = (nm_generic_fillattr_fn)kallsyms_lookup_name("generic_fillattr");
    g_generic_permission = (nm_generic_permission_fn)kallsyms_lookup_name("generic_permission");
    g_inode_getsecurity = (nm_inode_getsec_fn)kallsyms_lookup_name("security_inode_getsecurity");
    g_inode_setsecurity = (nm_inode_setsec_fn)kallsyms_lookup_name("security_inode_setsecurity");
    g_getsecctx = (nm_getsecctx_fn)kallsyms_lookup_name("security_inode_getsecctx");
    g_notifysecctx = (nm_notifysecctx_fn)kallsyms_lookup_name("security_inode_notifysecctx");
    g_release_secctx = (nm_release_secctx_fn)kallsyms_lookup_name("security_release_secctx");
    g_getsecid = (nm_getsecid_fn)kallsyms_lookup_name("security_inode_getsecid");
    RES(g_proc_create, "proc_create", nm_proc_create_fn);
    RES(g_proc_remove, "remove_proc_entry", nm_proc_remove_fn);
    g_kmalloc = (nm_kmalloc_fn)kallsyms_lookup_name("__kmalloc");
    if (!g_kmalloc)
        g_kmalloc = (nm_kmalloc_fn)kallsyms_lookup_name("kmalloc");
    if (!g_kmalloc) {
        printk("NullMount: missing symbol kmalloc\n");
        return -NM_ENOSYS;
    }
    RES(g_kfree, "kfree", nm_kfree_fn);
#undef RES
    g_mutex_init = (nm_mutex_init_fn)kallsyms_lookup_name("__mutex_init");
    g_mutex_lock = (nm_mutex_op_fn)kallsyms_lookup_name("mutex_lock");
    g_mutex_unlock = (nm_mutex_op_fn)kallsyms_lookup_name("mutex_unlock");
    g_msleep = (nm_msleep_fn)kallsyms_lookup_name("msleep");
    g_make_bad_inode = (nm_make_bad_inode_fn)kallsyms_lookup_name("make_bad_inode");
    g_clear_inode = (nm_clear_inode_fn)kallsyms_lookup_name("clear_inode");
    g_evict_fns[0] = (void *)kallsyms_lookup_name("f2fs_evict_inode");
    g_evict_fns[1] = (void *)kallsyms_lookup_name("f2fs_evict_inode.cfi_jt");
    g_evict_fns[2] = (void *)kallsyms_lookup_name("ext4_evict_inode");
    g_evict_fns[3] = (void *)kallsyms_lookup_name("ext4_evict_inode.cfi_jt");
    g_drop_fns[0] = (void *)kallsyms_lookup_name("f2fs_drop_inode");
    g_drop_fns[1] = (void *)kallsyms_lookup_name("f2fs_drop_inode.cfi_jt");
    g_drop_fns[2] = (void *)kallsyms_lookup_name("ext4_drop_inode");
    g_drop_fns[3] = (void *)kallsyms_lookup_name("ext4_drop_inode.cfi_jt");
    g_kernfs_sops = (void *)kallsyms_lookup_name("kernfs_sops");
    g_truncate_pages = (nm_truncate_pages_fn)kallsyms_lookup_name("truncate_inode_pages_final");
    g_spin_lock = (nm_spin_lock_fn)kallsyms_lookup_name("_raw_spin_lock_irqsave");
    g_spin_unlock = (nm_spin_unlock_fn)kallsyms_lookup_name("_raw_spin_unlock_irqrestore");
    return 0;
}

static int nm_path_present(const char *path)
{
    struct nm_path p;

    if (g_kern_path(path, 0, &p))
        return 0;
    g_path_put(&p);
    return 1;
}

static int nm_uninstall_pending(void)
{
    /* APatch 先加载 KPM、后执行卸载；有 remove 标记时拒绝加载。 */
    if (nm_path_present("/data/adb/modules_update/NullMountMetaModule"))
        return 0;

    return nm_path_present("/data/adb/modules/NullMountMetaModule/remove");
}

#ifndef NM_GUARDED
struct nm_preset {
    int own_proc;
    const char *path;
    u32 flags;
    u32 uid_start, uid_end;
    u32 deny_start, deny_end;
};

static const struct nm_preset nm_presets[] = {
    /* 对普通应用隐藏 /proc/<模块名>；系统和 root 可见。 */
    { 1, 0, NM_FLAG_HIDE, 10000, 0xffffffffU, 0, 0 },
    /* 伪装内核的 KPM 控制接口 */
    { 0, "/proc/KernelSpoof", NM_FLAG_HIDE, 10000, 0xffffffffU, 0, 0 },
    /* 后续条目示例：{ 0, "/system/example", NM_FLAG_HIDE, 0, 0, 0, 0 }, */
};

static int nm_build_proc_path(char *out, unsigned int size)
{
    const char *prefix = "/proc/";
    unsigned int plen = (unsigned int)nm_strlen(prefix);
    unsigned int nlen = (unsigned int)nm_strlen(NM_NAME);

    if (plen + nlen + 1 > size)
        return -NM_ENOSPC;
    nm_memcpy(out, prefix, plen);
    nm_memcpy(out + plen, NM_NAME, nlen + 1);
    return 0;
}
#endif

static int nm_apply_presets(void)
{
#ifdef NM_GUARDED
    return 0;
#else
    char path[NM_PATH_MAX];
    unsigned int i;
    int ret;

    for (i = 0; i < (unsigned int)(sizeof(nm_presets) / sizeof(nm_presets[0])); i++) {
        const struct nm_preset *p = &nm_presets[i];
        const char *target = p->path;

        if (p->own_proc) {
            ret = nm_build_proc_path(path, NM_PATH_MAX);
            if (ret)
                return ret;
            target = path;
        }
        if (!target)
            continue;
        ret = nm_add_rule(target, 0, p->flags, p->uid_start, p->uid_end,
                          p->deny_start, p->deny_end);
        if (ret) {
            printk("NullMount: preset %s failed %d\n", target, ret);
            return ret;
        }
        printk("NullMount: preset applied %s\n", target);
    }
    return 0;
#endif
}

static void nm_drop_preset_dentries(void)
{
#ifdef NM_GUARDED
    return;
#else
    char path[NM_PATH_MAX];
    char dir[NM_PATH_MAX];
    char base[NM_NAME_MAX];
    struct nm_path pp;
    unsigned int i;

    if (!g_active || !g_presets_ready)
        return;
    for (i = 0; i < (unsigned int)(sizeof(nm_presets) / sizeof(nm_presets[0])); i++) {
        const struct nm_preset *p = &nm_presets[i];
        const char *target = p->path;

        if (p->own_proc) {
            if (nm_build_proc_path(path, NM_PATH_MAX))
                continue;
            target = path;
        }
        if (!target)
            continue;
        nm_split_path(target, dir, base);
        if (!base[0])
            continue;
        nm_memset(&pp, 0, sizeof(pp));
        if (g_kern_path(dir, NM_LOOKUP_FOLLOW | NM_LOOKUP_DIRECTORY, &pp))
            continue;
        nm_drop_dentry(pp.dentry, base);
        g_path_put(&pp);
    }
#endif
}

static int nm_start(void)
{
    int i, err;

    nm_memset(g_states, 0, sizeof(g_states));
    nm_memset(g_opens, 0, sizeof(g_opens));
    g_rules = 0;
    g_rule_count = 0;
    g_rule_total = 0;
    g_inflight = 0;
    g_unloading = 0;
    g_finalizing = 0;
    g_proc_open_count = 0;
    g_update_total = 0;
    g_synth_total = 0;
    if (g_mutex_init && g_mutex_lock && g_mutex_unlock) {
        g_mutex_init(g_cmd_mutex, NM_NAME, 0);
        g_cmd_mutex_ok = 1;
    } else {
        g_cmd_mutex_ok = 0;
    }
    g_child_total = 0;
    g_state_count = 0;
    g_str_bytes = 0;
    g_open_count = 0;
    g_gat_depth = g_open_depth = g_iter_depth = 0;
    g_out = 0;
    g_out_len = g_out_pos = 0;
    g_active = 0;
    g_core_ready = 0;
    g_presets_ready = 0;
    g_sop_thread = 0;
    g_sop_restore_wanted = 0;

    err = nm_resolve();
    if (err)
        return err;
    err = nm_discover();
    if (err)
        return err;

#ifdef NM_PROBE
    printk("NullMount: probe ok iop=%u ifop=%u src=%s stext=%lx end=%lx\n",
           g_off_iop, g_off_ifop, g_iop_src ? g_iop_src : "bounded-chase",
           kallsyms_lookup_name("_stext"), kallsyms_lookup_name("_end"));
    g_active = 0;
    g_core_ready = 0;
    return 0;
#endif

    if (nm_uninstall_pending()) {
        printk("NullMount: uninstall pending, refusing load\n");
        return -NM_ENOENT;
    }

    for (i = 0; i < FOP_SLOTS; i++)
        g_proc_fops[i] = 0;
    g_proc_fops[FOP_READ] = (void *)nm_proc_read;
    g_proc_fops[FOP_WRITE] = (void *)nm_proc_write;
    g_proc_fops[FOP_OPEN] = (void *)nm_proc_open;
    g_proc_fops[FOP_RELEASE] = (void *)nm_proc_release;

    if (!g_proc_create(NM_NAME, 0600, 0, g_proc_fops)) {
        printk("NullMount: proc node create failed\n");
        return -NM_ENOSYS;
    }
    err = nm_mut_install();
    if (err) {
        printk("NullMount: mutation guard install failed %d\n", err);
        g_proc_remove(NM_NAME, 0);
        return err;
    }
    g_core_ready = 1;
    if (g_kthread_create && g_kthread_stop && g_kthread_should_stop &&
        g_wake_up_process && g_msleep) {
        void *t = g_kthread_create(nm_sop_thread_fn, 0, -1, "nm-sop");
        if (t && !nm_is_err_ptr(t)) {
            g_sop_thread = t;
            g_wake_up_process(t);
            printk("NullMount: s_op restore thread started\n");
        }
    }
    g_active = 1;
    err = nm_apply_presets();
    if (err) {
        printk("NullMount: preset install failed %d\n", err);
        return err;
    }
    g_presets_ready = 1;
#ifdef NM_PROBE
    printk("NullMount: probe build\n");
#elif defined(NM_GUARDED)
    printk("NullMount: loaded (%s) guarded\n", NM_VER);
#else
    printk("NullMount: loaded (%s)\n", NM_VER);
#endif
    return 0;
}

static void nm_wait_refs(void)
{
    int ticks = 0;

    for (;;) {
        unsigned long fl;
        int opens, procs;

        fl = nm_lock_irqsave(&g_open_lock);
        opens = g_open_count;
        procs = g_proc_open_count;
        nm_unlock_irqrestore(&g_open_lock, fl);
        if (!opens && !procs)
            return;
        if ((ticks++ % 10) == 0)
            printk("NullMount: unload waiting opens=%d proc=%d\n", opens, procs);
        if (g_msleep)
            g_msleep(1000);
    }
}

static void nm_wait_inflight(void)
{
    int ticks = 0;

    for (;;) {
        unsigned long fl;
        int inflight;

        fl = nm_lock_irqsave(&g_gate_lock);
        inflight = g_inflight;
        nm_unlock_irqrestore(&g_gate_lock, fl);
        if (!inflight)
            return;
        if ((ticks++ % 10) == 0)
            printk("NullMount: unload waiting inflight=%d\n", inflight);
        if (g_msleep)
            g_msleep(10);
    }
}

static void nm_drain_opens(void)
{
    int i;

    for (i = 0; i < NM_HASH; i++) {
        struct nm_open *o = g_opens[i];
        g_opens[i] = 0;
        while (o) {
            struct nm_open *nx = o->next;
            void *file = o->file;

            if (file) {
                if (o->synthetic && o->inode && g_make_bad_inode) {
                    g_make_bad_inode((struct inode *)o->inode);
                    *(void **)((char *)file + F_OP) = nm_inode_fop(o->inode);
                } else if (o->orig_fop) {
                    *(void **)((char *)file + F_OP) = o->orig_fop;
                }
            }
            if (o->rfile)
                g_fput((struct file *)o->rfile);
            o->rfile = 0;
            o->dead = 1;
            o = nx;
        }
    }
    g_open_count = 0;
}

static void nm_restore_states(void)
{
    int i;
    for (i = 0; i < NM_HASH; i++) {
        struct nm_state *st = g_states[i];
        while (st) {
            struct nm_state *nx = st->next;
            if (!st->synthetic && st->inode) {
                if (st->fake_iop)
                    nm_inode_set_iop(st->inode, st->orig_iop);
                if (st->fake_fop)
                    nm_inode_set_fop(st->inode, st->orig_fop);
            }
            if (!st->synthetic && st->inode_ref) {
                g_iput((struct inode *)st->inode_ref);
                st->inode_ref = 0;
            }
            if (st->backing) {
                g_iput((struct inode *)st->backing);
                st->backing = 0;
            }
            nm_release_entry_backings(st);
            if (st->actual_dir_file)
                g_fput((struct file *)st->actual_dir_file);
            st->active = 0;
            st = nx;
        }
    }
}

static void nm_stop(void)
{
    if (!g_core_ready) {
        g_active = 0;
        g_presets_ready = 0;
        return;
    }
    g_presets_ready = 0;
    g_unloading = 1;
    g_sop_restore_wanted = 0;
    if (g_sop_thread && g_kthread_stop) {
        g_kthread_stop(g_sop_thread);
        g_sop_thread = 0;
    }
    g_proc_remove(NM_NAME, 0);
    printk("NullMount: unload waiting for holders\n");
    nm_wait_refs();
    g_active = 0;
    nm_gate_close();
    nm_wait_inflight();
    nm_drain_opens();
    nm_clear_rule();
    nm_wait_synthetic_gone();
    nm_restore_states();
    nm_restore_sops();
    nm_mut_uninstall();
    nm_out_reset();
    g_core_ready = 0;
    printk("NullMount: unloaded\n");
}

static long nm_init(const char *args, const char *event, void *reserved)
{
    int err;
    (void)args;
    (void)event;
    (void)reserved;
    printk("NullMount: init kpver=0x%x\n", (unsigned int)kpver);
    err = nm_start();
    if (err) {
        printk("NullMount: init failed %d\n", err);
        nm_stop();
        return err;
    }
    return 0;
}

static long nm_exit(void *reserved)
{
    (void)reserved;
    nm_stop();
    return 0;
}

KPM_NAME(NM_NAME);
KPM_VERSION("0.1");
KPM_LICENSE("GPL v2");
KPM_AUTHOR("FreeAsCrazy");
KPM_DESCRIPTION("VFS 路径重定向 KPM：由/proc/NullMount控制，随时热更新，按 UID应用规则，支持白化、目录替换和合成 inode，不暴露mount痕迹");

KPM_INIT(nm_init);
KPM_EXIT(nm_exit);
