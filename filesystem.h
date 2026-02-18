#ifndef FILESYSTEM_H
#define FILESYSTEM_H

#include <stdint.h>
#include <time.h>

#define DISK_SIZE (128 * 1024 * 1024)  // 128MB برای 32K بلاک با اندازه 4KB
#define BLOCK_SIZE 4096                 // 4KB
#define TOTAL_BLOCKS (DISK_SIZE / BLOCK_SIZE)  // 32768 = 32K بلاک
#define BITMAP_SIZE (TOTAL_BLOCKS / 8)          // 4096 bytes = 4KB = 1 بلاک
#define METADATA_BLOCKS 10              // Metadata needs 10 blocks (40824 bytes)
#define METADATA_BLOCK 0
#define BITMAP_BLOCK 10                 // Bitmap after metadata (block 10)
#define DATA_START_BLOCK 11             // Data starts at block 11
#define MAX_FILENAME 32
#define MAX_FILES 100
#define MAX_USERS 50
#define MAX_GROUPS 50
#define MAX_USERNAME 32
#define MAX_GROUPNAME 32
#define MAX_GROUPS_PER_USER 10
#define MAGIC_NUMBER ((uint32_t)0xDEADBEEF)
#define MAX_PATH 256
#define MAX_DIR_ENTRIES 64

// File types
#define FILE_TYPE_REGULAR   1
#define FILE_TYPE_DIRECTORY 2

// Permission bits (like Unix)
#define PERM_READ  4
#define PERM_WRITE 2
#define PERM_EXEC  1

// ساختار کاربر
typedef struct {
    int32_t uid;                        // User ID (0 = root)
    char username[MAX_USERNAME];
    int32_t primary_gid;                // Primary group ID
    int32_t groups[MAX_GROUPS_PER_USER]; // Secondary groups (-1 = empty)
    int32_t group_count;                // Number of secondary groups
    int32_t is_active;                  // 1 = active, 0 = deleted
} User;

// ساختار گروه
typedef struct {
    int32_t gid;                        // Group ID
    char groupname[MAX_GROUPNAME];
    int32_t is_active;                  // 1 = active, 0 = deleted
} Group;

// ساختار SuperBlock
typedef struct {
    uint32_t magic;
    int32_t version;
    int32_t file_count;
    int32_t total_blocks;
    int32_t used_blocks;
    int32_t first_free_block;
} SuperBlock;

// ساختار فایل (همچنین برای پوشه‌ها استفاده می‌شود)
typedef struct {
    char name[MAX_FILENAME];
    int32_t size;
    int32_t start_block;
    int32_t block_count;
    uint32_t permissions;  // 0644, etc (owner:group:others, 3 bits each)
    int32_t owner_uid;     // Owner user ID
    int32_t group_gid;     // Owner group ID
    time_t create_time;
    time_t modify_time;
    int32_t is_used;       // 1 = استفاده شده, 0 = پاک شده
    int32_t file_type;     // FILE_TYPE_REGULAR or FILE_TYPE_DIRECTORY
    int32_t parent_idx;    // Index of parent directory (-1 for root)
    int32_t children[MAX_DIR_ENTRIES];  // برای پوشه‌ها: ایندکس فرزندان
    int32_t child_count;   // تعداد فرزندان
} FileEntry;

// ساختار بلاک آزاد - با شروع و پایان بلاک
typedef struct FreeBlockNode {
    int32_t start_block;    // شروع ناحیه آزاد
    int32_t end_block;      // پایان ناحیه آزاد (شامل این بلاک)
    struct FreeBlockNode* next;
} FreeBlockNode;

// توابع اصلی
int fs_init(const char* disk_path);
void fs_close();
int fs_format();

// عملیات فایل
int fs_create(const char* name, uint32_t permissions);
int fs_open(const char* name, int flags);
int fs_read(int fd, int pos, char* buffer, int n_bytes);
int fs_write(int fd, int pos, const char* buffer, int n_bytes);
int fs_shrink(int fd, int new_size);
int fs_delete(const char* name);
void fs_close_file(int fd);

// عملیات پوشه
int fs_mkdir(const char* path, uint32_t permissions);
int fs_rmdir(const char* path);
int fs_chdir(const char* path);
char* fs_getcwd(char* buffer, int size);
int fs_get_cwd_idx();
int fs_list_dir(const char* path, char files[][MAX_FILENAME], int* types, int max_count);

// کپی و انتقال
int fs_copy(const char* src, const char* dst);
int fs_move(const char* src, const char* dst);

// مسیریابی
int fs_resolve_path(const char* path);
int fs_get_parent_idx(const char* path, char* basename);

// اطلاعات
int fs_get_file_size(int fd);
void fs_get_stats(int* total, int* used, int* free, int* file_count);
int fs_list_files(char files[][MAX_FILENAME], int max_count);

// مدیریت فضای آزاد
int fs_alloc(int size);
void fs_free(int start, int size);
void fs_visualize_free_list();

// مدیریت کاربران
int fs_useradd(const char* username);
int fs_userdel(const char* username);
int fs_get_uid(const char* username);
const char* fs_get_username(int uid);
int fs_user_exists(const char* username);
void fs_list_users();

// مدیریت گروه‌ها
int fs_groupadd(const char* groupname);
int fs_groupdel(const char* groupname);
int fs_get_gid(const char* groupname);
const char* fs_get_groupname(int gid);
int fs_group_exists(const char* groupname);
void fs_list_groups();

// عضویت کاربر در گروه
int fs_usermod_add_group(const char* username, const char* groupname);
int fs_user_in_group(int uid, int gid);

// کاربر فعلی
void fs_set_current_user(int uid);
int fs_get_current_user();
void fs_switch_user(const char* username);

// سطح دسترسی فایل
int fs_chmod(const char* path, uint32_t mode);
int fs_chown(const char* path, const char* username);
int fs_chgrp(const char* path, const char* groupname);
void fs_getfacl(const char* path);

// بررسی دسترسی
int fs_check_permission(const char* path, int required_perm);

// تست استرس
void fs_stress_test(int num_files, int num_operations);

// پروفایلینگ داخلی
void fs_print_profile_stats();
void fs_reset_profile_stats();

// File locking for concurrent access
int fs_lock_file(const char* name);
int fs_unlock_file(const char* name);

#endif
