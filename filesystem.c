#include "filesystem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>

static FILE* disk_file = NULL;
static int disk_fd = -1;  // File descriptor for locking
static SuperBlock super_block;
static FileEntry file_table[MAX_FILES];
static int open_files[MAX_FILES];  // file descriptor table

// Per-file lock file descriptors for file-level locking
static int file_locks[MAX_FILES];  // lock fds for each file

// User and Group tables
static User user_table[MAX_USERS];
static Group group_table[MAX_GROUPS];
static int current_uid = 0;  // Current logged-in user (default: root)
static int current_dir_idx = 0;  // Current working directory (index in file_table, 0 = root)

// ================== Bitmap برای مدیریت فضای آزاد ==================
static uint8_t block_bitmap[BITMAP_SIZE];  // هر بیت یک بلاک را نشان می‌دهد

// توابع کمکی Bitmap
static inline int bitmap_get(int block) {
    return (block_bitmap[block / 8] >> (block % 8)) & 1;
}

static inline void bitmap_set(int block) {
    block_bitmap[block / 8] |= (1 << (block % 8));
}

static inline void bitmap_clear(int block) {
    block_bitmap[block / 8] &= ~(1 << (block % 8));
}

// پروفایلینگ داخلی
static long alloc_calls = 0;
static long free_calls = 0;
static long alloc_bitmap_checks = 0;
static long free_bitmap_ops = 0;
static double alloc_total_time = 0.0;
static double free_total_time = 0.0;

// =============== توابع کمکی ===============

static int get_meta_blocks() {
    int meta_bytes = sizeof(SuperBlock) + sizeof(FileEntry) * MAX_FILES 
                   + sizeof(User) * MAX_USERS + sizeof(Group) * MAX_GROUPS;
    int meta_blocks = (meta_bytes + BLOCK_SIZE - 1) / BLOCK_SIZE;
    return meta_blocks;
}

// Initialize root user and root group
static void init_users_and_groups() {
    memset(user_table, 0, sizeof(user_table));
    memset(group_table, 0, sizeof(group_table));
    
    // Create root group (gid=0)
    group_table[0].gid = 0;
    strcpy(group_table[0].groupname, "root");
    group_table[0].is_active = 1;
    
    // Create root user (uid=0)
    user_table[0].uid = 0;
    strcpy(user_table[0].username, "root");
    user_table[0].primary_gid = 0;  // root group
    user_table[0].group_count = 0;
    for (int i = 0; i < MAX_GROUPS_PER_USER; i++) {
        user_table[0].groups[i] = -1;
    }
    user_table[0].is_active = 1;
    
    current_uid = 0;  // Start as root
}

// ================== توابع مدیریت Bitmap ==================

// مقداردهی اولیه bitmap - همه بلاک‌ها آزاد به جز متادیتا و bitmap
static void init_bitmap() {
    memset(block_bitmap, 0, BITMAP_SIZE);
    
    // بلاک‌های رزرو شده را علامت‌گذاری کن (متادیتا blocks 0-3 و bitmap block 4)
    for (int i = 0; i < DATA_START_BLOCK; i++) {
        bitmap_set(i);
    }
    
    super_block.used_blocks = DATA_START_BLOCK;  // Reserved blocks
}

// یافتن n بلاک پشت سر هم آزاد (First Fit)
static int find_contiguous_free_blocks(int count) {
    int consecutive = 0;
    int start_block = -1;
    
    for (int i = DATA_START_BLOCK; i < TOTAL_BLOCKS; i++) {
        alloc_bitmap_checks++;
        if (bitmap_get(i) == 0) {  // بلاک آزاد
            if (consecutive == 0) {
                start_block = i;
            }
            consecutive++;
            if (consecutive >= count) {
                return start_block;
            }
        } else {
            consecutive = 0;
            start_block = -1;
        }
    }
    
    return -1;  // فضای کافی پیدا نشد
}

// تابع alloc جدید: تخصیص بلاک با اندازه مشخص (مبتنی بر Bitmap)
int fs_alloc(int size) {
    int needed_blocks = (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (needed_blocks == 0) needed_blocks = 1;
    
    int start = find_contiguous_free_blocks(needed_blocks);
    if (start < 0) return -1;
    
    // علامت‌گذاری بلاک‌ها به عنوان استفاده شده
    for (int i = 0; i < needed_blocks; i++) {
        bitmap_set(start + i);
    }
    
    super_block.used_blocks += needed_blocks;
    return start;
}

// تابع کمکی برای سازگاری با کد قبلی (مبتنی بر Bitmap)
static int allocate_blocks(int count) {
    struct timespec start_time, end_time;
    clock_gettime(CLOCK_MONOTONIC, &start_time);
    alloc_calls++;
    
    int start = find_contiguous_free_blocks(count);
    if (start < 0) {
        clock_gettime(CLOCK_MONOTONIC, &end_time);
        alloc_total_time += (end_time.tv_sec - start_time.tv_sec) + (end_time.tv_nsec - start_time.tv_nsec) / 1e9;
        return -1;
    }
    
    // علامت‌گذاری بلاک‌ها به عنوان استفاده شده
    for (int i = 0; i < count; i++) {
        bitmap_set(start + i);
    }
    
    super_block.used_blocks += count;
    
    clock_gettime(CLOCK_MONOTONIC, &end_time);
    alloc_total_time += (end_time.tv_sec - start_time.tv_sec) + (end_time.tv_nsec - start_time.tv_nsec) / 1e9;
    return start;
}

// تابع free جدید (مبتنی بر Bitmap)
void fs_free(int start, int size) {
    int block_count = (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (block_count == 0) block_count = 1;
    
    // پاک کردن بیت‌ها (آزاد کردن بلاک‌ها)
    for (int i = 0; i < block_count; i++) {
        if (start + i >= DATA_START_BLOCK && start + i < TOTAL_BLOCKS) {
            bitmap_clear(start + i);
        }
    }
    
    super_block.used_blocks -= block_count;
}

// تابع کمکی برای سازگاری با کد قبلی (مبتنی بر Bitmap)
static void free_blocks(int start, int count) {
    struct timespec start_time, end_time;
    clock_gettime(CLOCK_MONOTONIC, &start_time);
    free_calls++;
    
    // پاک کردن بیت‌ها (آزاد کردن بلاک‌ها)
    for (int i = 0; i < count; i++) {
        free_bitmap_ops++;
        if (start + i >= DATA_START_BLOCK && start + i < TOTAL_BLOCKS) {
            bitmap_clear(start + i);
        }
    }
    
    super_block.used_blocks -= count;
    
    clock_gettime(CLOCK_MONOTONIC, &end_time);
    free_total_time += (end_time.tv_sec - start_time.tv_sec) + (end_time.tv_nsec - start_time.tv_nsec) / 1e9;
}

static void save_metadata() {
    // ذخیره در بلاک 0 (متادیتا)
    fseek(disk_file, 0, SEEK_SET);
    fwrite(&super_block, sizeof(SuperBlock), 1, disk_file);
    
    // ذخیره file table
    fwrite(file_table, sizeof(FileEntry), MAX_FILES, disk_file);
    
    // ذخیره user table
    fwrite(user_table, sizeof(User), MAX_USERS, disk_file);
    
    // ذخیره group table
    fwrite(group_table, sizeof(Group), MAX_GROUPS, disk_file);
    
    // ذخیره bitmap در بلاک 1
    fseek(disk_file, BITMAP_BLOCK * BLOCK_SIZE, SEEK_SET);
    fwrite(block_bitmap, BITMAP_SIZE, 1, disk_file);
    
    fflush(disk_file);
    fsync(fileno(disk_file));  // Force write to disk for multi-process safety
}

static void load_metadata() {
    fseek(disk_file, 0, SEEK_SET);
    fread(&super_block, sizeof(SuperBlock), 1, disk_file);
    fread(file_table, sizeof(FileEntry), MAX_FILES, disk_file);
    
    // بارگذاری user table و group table
    fread(user_table, sizeof(User), MAX_USERS, disk_file);
    fread(group_table, sizeof(Group), MAX_GROUPS, disk_file);
    
    // بارگذاری bitmap از بلاک 1
    fseek(disk_file, BITMAP_BLOCK * BLOCK_SIZE, SEEK_SET);
    fread(block_bitmap, BITMAP_SIZE, 1, disk_file);
}

// =============== File Locking Functions ===============

// Acquire exclusive lock on the disk file
static int fs_lock() {
    if (disk_fd < 0) return -1;
    return flock(disk_fd, LOCK_EX);
}

// Release lock on the disk file
static int fs_unlock() {
    if (disk_fd < 0) return -1;
    return flock(disk_fd, LOCK_UN);
}

// =============== توابع اصلی ===============

int fs_init(const char* disk_path) {
    int is_new_disk = 0;
    
    // First, try to open existing file
    disk_file = fopen(disk_path, "r+b");
    
    if (!disk_file) {
        // فرمت جدید
        disk_file = fopen(disk_path, "w+b");
        if (!disk_file) {
            perror("Error creating disk");
            return -1;
        }
        is_new_disk = 1;
        
        // پر کردن با صفر
        char zero[BLOCK_SIZE] = {0};
        for (int i = 0; i < TOTAL_BLOCKS; i++) {
            fwrite(zero, BLOCK_SIZE, 1, disk_file);
        }
        
        // مقداردهی superblock
        super_block.magic = MAGIC_NUMBER;
        super_block.version = 2;  // نسخه 2 با Bitmap
        super_block.file_count = 0;
        super_block.total_blocks = TOTAL_BLOCKS;
        super_block.used_blocks = DATA_START_BLOCK;  // Reserved blocks (metadata + bitmap)
        
        // مقداردهی file table
        memset(file_table, 0, sizeof(file_table));
        for (int i = 0; i < MAX_FILES; i++) {
            file_table[i].parent_idx = -1;
            file_table[i].child_count = 0;
            for (int j = 0; j < MAX_DIR_ENTRIES; j++) {
                file_table[i].children[j] = -1;
            }
        }
        
        // مقداردهی اولیه کاربران و گروه‌ها (ایجاد root)
        init_users_and_groups();
        
        // مقداردهی bitmap
        init_bitmap();
        
        // ایجاد پوشه root (ایندکس 0)
        strcpy(file_table[0].name, "/");
        file_table[0].file_type = FILE_TYPE_DIRECTORY;
        file_table[0].is_used = 1;
        file_table[0].parent_idx = -1;  // root has no parent
        file_table[0].permissions = 0755;
        file_table[0].owner_uid = 0;
        file_table[0].group_gid = 0;
        file_table[0].create_time = time(NULL);
        file_table[0].modify_time = time(NULL);
        file_table[0].child_count = 0;
        super_block.file_count = 1;  // root directory
        current_dir_idx = 0;
        
        save_metadata();
        
        printf("✅ New disk formatted (%d blocks, 4KB block size, Bitmap-based)\n", super_block.total_blocks);
    } else {
        // بارگذاری دیسک موجود
        load_metadata();
        
        if (super_block.magic != MAGIC_NUMBER) {
            printf("❌ Disk file is not valid!\n");
            fclose(disk_file);
            disk_file = NULL;
            return -1;
        }
        
        printf("✅ Disk loaded (version %d, %d files, Bitmap-based)\n", 
               super_block.version, super_block.file_count);
    }
    
    // Open file descriptor for locking (after disk_file is set up)
    disk_fd = open(disk_path, O_RDWR, 0644);
    
    // مقداردهی open_files and file_locks
    for (int i = 0; i < MAX_FILES; i++) {
        open_files[i] = -1;
        file_locks[i] = -1;
    }
    
    return 0;
}

void fs_close() {
    if (disk_file) {
        save_metadata();
        fclose(disk_file);
        disk_file = NULL;
    }
    if (disk_fd >= 0) {
        close(disk_fd);
        disk_fd = -1;
    }
}

int fs_format() {
    memset(file_table, 0, sizeof(file_table));
    for (int i = 0; i < MAX_FILES; i++) {
        file_table[i].parent_idx = -1;
        file_table[i].child_count = 0;
        for (int j = 0; j < MAX_DIR_ENTRIES; j++) {
            file_table[i].children[j] = -1;
        }
    }
    
    super_block.file_count = 0;
    
    // مقداردهی مجدد bitmap
    init_bitmap();
    
    // ایجاد پوشه root (ایندکس 0)
    strcpy(file_table[0].name, "/");
    file_table[0].file_type = FILE_TYPE_DIRECTORY;
    file_table[0].is_used = 1;
    file_table[0].parent_idx = -1;
    file_table[0].permissions = 0755;
    file_table[0].owner_uid = 0;
    file_table[0].group_gid = 0;
    file_table[0].create_time = time(NULL);
    file_table[0].modify_time = time(NULL);
    file_table[0].child_count = 0;
    super_block.file_count = 1;
    current_dir_idx = 0;
    
    save_metadata();
    printf("🔄 Disk formatted (Bitmap-based)\n");
    return 0;
}

int fs_create(const char* name, uint32_t permissions) {
    char basename[MAX_FILENAME];
    int parent_idx = fs_get_parent_idx(name, basename);
    
    if (parent_idx < 0) {
        printf("❌ Parent directory not found\n");
        return -1;
    }
    
    if (file_table[parent_idx].file_type != FILE_TYPE_DIRECTORY) {
        printf("❌ Parent is not a directory\n");
        return -1;
    }
    
    // چک کردن وجود فایل در پوشه والد
    for (int i = 0; i < file_table[parent_idx].child_count; i++) {
        int child_idx = file_table[parent_idx].children[i];
        if (child_idx >= 0 && file_table[child_idx].is_used &&
            strcmp(file_table[child_idx].name, basename) == 0) {
            printf("❌ File %s already exists\n", basename);
            return -1;
        }
    }
    
    // پیدا کردن جای خالی
    int idx = -1;
    for (int i = 1; i < MAX_FILES; i++) {  // از 1 شروع (0 = root)
        if (!file_table[i].is_used) {
            idx = i;
            break;
        }
    }
    
    if (idx == -1) {
        printf("❌ File table is full\n");
        return -1;
    }
    
    if (file_table[parent_idx].child_count >= MAX_DIR_ENTRIES) {
        printf("❌ Directory is full\n");
        return -1;
    }
    
    // ساخت فایل
    strncpy(file_table[idx].name, basename, MAX_FILENAME - 1);
    file_table[idx].size = 0;
    file_table[idx].start_block = -1;
    file_table[idx].block_count = 0;
    file_table[idx].permissions = permissions;
    file_table[idx].owner_uid = current_uid;
    file_table[idx].group_gid = user_table[current_uid].primary_gid;
    file_table[idx].create_time = time(NULL);
    file_table[idx].modify_time = time(NULL);
    file_table[idx].is_used = 1;
    file_table[idx].file_type = FILE_TYPE_REGULAR;
    file_table[idx].parent_idx = parent_idx;
    file_table[idx].child_count = 0;
    for (int i = 0; i < MAX_DIR_ENTRIES; i++) {
        file_table[idx].children[i] = -1;
    }
    
    // اضافه کردن به والد
    file_table[parent_idx].children[file_table[parent_idx].child_count] = idx;
    file_table[parent_idx].child_count++;
    file_table[parent_idx].modify_time = time(NULL);
    
    super_block.file_count++;
    save_metadata();
    
    printf("📄 File %s created\n", basename);
    return idx;
}

int fs_open(const char* name, int flags) {
    // استفاده از مسیریابی
    int idx = fs_resolve_path(name);
    
    // اگر پیدا نشد و flag CREATE داشت
    if (idx == -1 && (flags & O_CREAT)) {
        idx = fs_create(name, 0644);
        if (idx == -1) return -1;
    }
    
    if (idx == -1) {
        printf("❌ File %s not found\n", name);
        return -1;
    }
    
    // نباید پوشه باشد
    if (file_table[idx].file_type == FILE_TYPE_DIRECTORY) {
        printf("❌ Cannot open directory as file: %s\n", name);
        return -1;
    }
    
    // پیدا کردن fd خالی
    int fd = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (open_files[i] == -1) {
            open_files[i] = idx;
            fd = i;
            break;
        }
    }
    
    if (fd == -1) {
        printf("❌ Too many open files\n");
        return -1;
    }
    
    printf("📂 File %s opened (fd=%d)\n", file_table[idx].name, fd);
    return fd;
}

int fs_read(int fd, int pos, char* buffer, int n_bytes) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        printf("❌ Invalid file descriptor\n");
        return -1;
    }
    
    // Acquire lock before reading
    fs_lock();
    
    // Reload metadata to get latest state from other processes
    load_metadata();
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    if (pos >= file->size) {
        fs_unlock();
        return 0;  // EOF
    }
    
    // محدود کردن به سایز فایل
    if (pos + n_bytes > file->size) {
        n_bytes = file->size - pos;
    }
    
    if (file->start_block == -1) {
        fs_unlock();
        return 0;  // فایل خالی
    }
    
    // خواندن از دیسک
    int offset = file->start_block * BLOCK_SIZE + pos;
    fseek(disk_file, offset, SEEK_SET);
    int bytes_read = fread(buffer, 1, n_bytes, disk_file);
    
    // Release lock after reading
    fs_unlock();
    
    printf("📖 %d bytes read from position %d\n", bytes_read, pos);
    return bytes_read;
}

int fs_write(int fd, int pos, const char* buffer, int n_bytes) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        printf("❌ Invalid file descriptor\n");
        return -1;
    }
    
    // Acquire lock before writing
    fs_lock();
    
    // Reload metadata to get latest state from other processes
    load_metadata();
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    // محاسبه بلاک‌های مورد نیاز
    int needed_size = pos + n_bytes;
    int needed_blocks = (needed_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    
    // اگر فایل بلاک نداره، اختصاص بده
    if (file->start_block == -1) {
        file->start_block = allocate_blocks(needed_blocks);
        if (file->start_block == -1) {
            printf("❌ Not enough space\n");
            fs_unlock();
            return -1;
        }
        file->block_count = needed_blocks;
    } else if (needed_blocks > file->block_count) {
        // نیاز به بلاک بیشتر
        int additional = needed_blocks - file->block_count;
        int new_blocks = allocate_blocks(additional);
        
        if (new_blocks == -1) {
            printf("❌ Not enough space\n");
            fs_unlock();
            return -1;
        }
        
        file->block_count = needed_blocks;
    }
    
    // نوشتن در دیسک
    int offset = file->start_block * BLOCK_SIZE + pos;
    fseek(disk_file, offset, SEEK_SET);
    int bytes_written = fwrite(buffer, 1, n_bytes, disk_file);
    fflush(disk_file);
    fsync(fileno(disk_file));  // Force write to disk for multi-process safety
    
    // به‌روزرسانی سایز
    if (pos + bytes_written > file->size) {
        file->size = pos + bytes_written;
    }
    
    file->modify_time = time(NULL);
    save_metadata();
    
    // Release lock after writing
    fs_unlock();
    
    printf("✍️  %d bytes written at position %d\n", bytes_written, pos);
    return bytes_written;
}

int fs_shrink(int fd, int new_size) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        printf("❌ Invalid file descriptor\n");
        return -1;
    }
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    if (new_size >= file->size) {
        printf("⚠️  New size is greater than or equal to current size\n");
        return 0;
    }
    
    int new_blocks = (new_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    int freed_blocks = file->block_count - new_blocks;
    
    if (freed_blocks > 0) {
        free_blocks(file->start_block + new_blocks, freed_blocks);
        file->block_count = new_blocks;
    }
    
    file->size = new_size;
    file->modify_time = time(NULL);
    save_metadata();
    
    printf("✂️  File shrunk to %d bytes\n", new_size);
    return 0;
}

int fs_delete(const char* name) {
    int idx = fs_resolve_path(name);
    
    if (idx == -1) {
        printf("❌ File %s not found\n", name);
        return -1;
    }
    
    if (idx == 0) {
        printf("❌ Cannot delete root directory\n");
        return -1;
    }
    
    // اگر پوشه است، باید خالی باشد
    if (file_table[idx].file_type == FILE_TYPE_DIRECTORY) {
        if (file_table[idx].child_count > 0) {
            printf("❌ Directory not empty. Use rmdir.\n");
            return -1;
        }
    }
    
    // آزاد کردن بلاک‌ها
    if (file_table[idx].start_block != -1) {
        free_blocks(file_table[idx].start_block, file_table[idx].block_count);
    }
    
    // حذف از والد
    int parent_idx = file_table[idx].parent_idx;
    if (parent_idx >= 0) {
        for (int i = 0; i < file_table[parent_idx].child_count; i++) {
            if (file_table[parent_idx].children[i] == idx) {
                for (int j = i; j < file_table[parent_idx].child_count - 1; j++) {
                    file_table[parent_idx].children[j] = file_table[parent_idx].children[j + 1];
                }
                file_table[parent_idx].children[file_table[parent_idx].child_count - 1] = -1;
                file_table[parent_idx].child_count--;
                break;
            }
        }
    }
    
    char deleted_name[MAX_FILENAME];
    strncpy(deleted_name, file_table[idx].name, MAX_FILENAME);
    
    // حذف از جدول
    file_table[idx].is_used = 0;
    super_block.file_count--;
    
    // بستن fd های مربوطه
    for (int i = 0; i < MAX_FILES; i++) {
        if (open_files[i] == idx) {
            open_files[i] = -1;
        }
    }
    
    save_metadata();
    printf("🗑️  File %s deleted\n", deleted_name);
    return 0;
}

void fs_close_file(int fd) {
    if (fd >= 0 && fd < MAX_FILES && open_files[fd] != -1) {
        printf("📪 File closed (fd=%d)\n", fd);
        open_files[fd] = -1;
    }
}

int fs_get_file_size(int fd) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        return -1;
    }
    return file_table[open_files[fd]].size;
}

void fs_get_stats(int* total, int* used, int* free, int* file_count) {
    *total = super_block.total_blocks * BLOCK_SIZE;
    *used = super_block.used_blocks * BLOCK_SIZE;
    *free = *total - *used;
    *file_count = super_block.file_count;
}

int fs_list_files(char files[][MAX_FILENAME], int max_count) {
    int count = 0;
    for (int i = 0; i < MAX_FILES && count < max_count; i++) {
        if (file_table[i].is_used) {
            strcpy(files[count], file_table[i].name);
            count++;
        }
    }
    return count;
}

void fs_visualize_free_list() {
    printf("\n🗂️  Bitmap-based Free Space Visualization:\n");
    printf("══════════════════════════════════════════════════════════════════\n");
    printf("%-8s %-10s %-10s %-12s %-12s\n", "Region", "Start", "End", "Blocks", "Size (KB)");
    printf("──────────────────────────────────────────────────────────────────\n");
    
    int total_free_blocks = 0;
    int region_count = 0;
    int in_free_region = 0;
    int region_start = -1;
    
    for (int i = DATA_START_BLOCK; i <= TOTAL_BLOCKS; i++) {
        int is_free = (i < TOTAL_BLOCKS) ? (bitmap_get(i) == 0) : 0;
        
        if (is_free && !in_free_region) {
            // شروع یک ناحیه آزاد جدید
            in_free_region = 1;
            region_start = i;
        } else if (!is_free && in_free_region) {
            // پایان ناحیه آزاد
            int region_end = i - 1;
            int block_count = region_end - region_start + 1;
            total_free_blocks += block_count;
            
            printf("%-8d %-10d %-10d %-12d %-12.2f\n", 
                   region_count, 
                   region_start, 
                   region_end, 
                   block_count,
                   (block_count * BLOCK_SIZE) / 1024.0);
            
            region_count++;
            in_free_region = 0;
        }
    }
    
    if (region_count == 0 && total_free_blocks == 0) {
        printf("  (No free space available)\n");
    }
    
    printf("══════════════════════════════════════════════════════════════════\n");
    printf("📊 Summary: %d regions, %d free blocks (%.2f KB / %.2f MB)\n", 
           region_count, 
           total_free_blocks,
           (total_free_blocks * BLOCK_SIZE) / 1024.0,
           (total_free_blocks * BLOCK_SIZE) / (1024.0 * 1024.0));
    printf("══════════════════════════════════════════════════════════════════\n");
}

int fs_useradd(const char* username) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can add users\n");
        return -1;
    }
    
    // Check if username already exists
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && strcmp(user_table[i].username, username) == 0) {
            printf("❌ User '%s' already exists\n", username);
            return -1;
        }
    }
    
    // Find empty slot
    int idx = -1;
    int new_uid = 1;  // Start from 1 (0 is root)
    for (int i = 0; i < MAX_USERS; i++) {
        if (!user_table[i].is_active) {
            if (idx == -1) idx = i;
        } else {
            if (user_table[i].uid >= new_uid) {
                new_uid = user_table[i].uid + 1;
            }
        }
    }
    
    if (idx == -1) {
        printf("❌ User table is full\n");
        return -1;
    }
    
    // Create a group with the same name as the user
    int gid = fs_groupadd(username);
    if (gid < 0) {
        printf("❌ Failed to create user group\n");
        return -1;
    }
    
    // Create user
    user_table[idx].uid = new_uid;
    strncpy(user_table[idx].username, username, MAX_USERNAME - 1);
    user_table[idx].primary_gid = gid;
    user_table[idx].group_count = 0;
    for (int i = 0; i < MAX_GROUPS_PER_USER; i++) {
        user_table[idx].groups[i] = -1;
    }
    user_table[idx].is_active = 1;
    
    save_metadata();
    printf("👤 User '%s' created (uid=%d, gid=%d)\n", username, new_uid, gid);
    return new_uid;
}

int fs_userdel(const char* username) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can delete users\n");
        return -1;
    }
    
    if (strcmp(username, "root") == 0) {
        printf("❌ Cannot delete root user\n");
        return -1;
    }
    
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && strcmp(user_table[i].username, username) == 0) {
            user_table[i].is_active = 0;
            save_metadata();
            printf("🗑️  User '%s' deleted\n", username);
            return 0;
        }
    }
    
    printf("❌ User '%s' not found\n", username);
    return -1;
}

int fs_get_uid(const char* username) {
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && strcmp(user_table[i].username, username) == 0) {
            return user_table[i].uid;
        }
    }
    return -1;
}

const char* fs_get_username(int uid) {
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && user_table[i].uid == uid) {
            return user_table[i].username;
        }
    }
    return NULL;
}

int fs_user_exists(const char* username) {
    return fs_get_uid(username) >= 0;
}

void fs_list_users() {
    printf("\n👥 Users:\n");
    printf("──────────────────────────────────\n");
    printf("%-8s %-20s %-8s\n", "UID", "Username", "GID");
    printf("──────────────────────────────────\n");
    
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active) {
            printf("%-8d %-20s %-8d\n", 
                   user_table[i].uid, 
                   user_table[i].username,
                   user_table[i].primary_gid);
        }
    }
    printf("──────────────────────────────────\n");
}

int fs_groupadd(const char* groupname) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can add groups\n");
        return -1;
    }
    
    // Check if group already exists
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (group_table[i].is_active && strcmp(group_table[i].groupname, groupname) == 0) {
            printf("❌ Group '%s' already exists\n", groupname);
            return -1;
        }
    }
    
    // Find empty slot
    int idx = -1;
    int new_gid = 1;  // Start from 1 (0 is root)
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (!group_table[i].is_active) {
            if (idx == -1) idx = i;
        } else {
            if (group_table[i].gid >= new_gid) {
                new_gid = group_table[i].gid + 1;
            }
        }
    }
    
    if (idx == -1) {
        printf("❌ Group table is full\n");
        return -1;
    }
    
    // Create group
    group_table[idx].gid = new_gid;
    strncpy(group_table[idx].groupname, groupname, MAX_GROUPNAME - 1);
    group_table[idx].is_active = 1;
    
    save_metadata();
    printf("👥 Group '%s' created (gid=%d)\n", groupname, new_gid);
    return new_gid;
}

int fs_groupdel(const char* groupname) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can delete groups\n");
        return -1;
    }
    
    if (strcmp(groupname, "root") == 0) {
        printf("❌ Cannot delete root group\n");
        return -1;
    }
    
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (group_table[i].is_active && strcmp(group_table[i].groupname, groupname) == 0) {
            group_table[i].is_active = 0;
            save_metadata();
            printf("🗑️  Group '%s' deleted\n", groupname);
            return 0;
        }
    }
    
    printf("❌ Group '%s' not found\n", groupname);
    return -1;
}

int fs_get_gid(const char* groupname) {
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (group_table[i].is_active && strcmp(group_table[i].groupname, groupname) == 0) {
            return group_table[i].gid;
        }
    }
    return -1;
}

const char* fs_get_groupname(int gid) {
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (group_table[i].is_active && group_table[i].gid == gid) {
            return group_table[i].groupname;
        }
    }
    return NULL;
}

int fs_group_exists(const char* groupname) {
    return fs_get_gid(groupname) >= 0;
}

void fs_list_groups() {
    printf("\n👥 Groups:\n");
    printf("──────────────────────────────────\n");
    printf("%-8s %-20s\n", "GID", "Groupname");
    printf("──────────────────────────────────\n");
    
    for (int i = 0; i < MAX_GROUPS; i++) {
        if (group_table[i].is_active) {
            printf("%-8d %-20s\n", 
                   group_table[i].gid, 
                   group_table[i].groupname);
        }
    }
    printf("──────────────────────────────────\n");
}

int fs_usermod_add_group(const char* username, const char* groupname) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can modify users\n");
        return -1;
    }
    
    int gid = fs_get_gid(groupname);
    if (gid < 0) {
        printf("❌ Group '%s' not found\n", groupname);
        return -1;
    }
    
    // Find user
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && strcmp(user_table[i].username, username) == 0) {
            // Check if already in group
            for (int j = 0; j < user_table[i].group_count; j++) {
                if (user_table[i].groups[j] == gid) {
                    printf("⚠️  User '%s' is already in group '%s'\n", username, groupname);
                    return 0;
                }
            }
            
            // Check if already primary group
            if (user_table[i].primary_gid == gid) {
                printf("⚠️  '%s' is already the primary group of '%s'\n", groupname, username);
                return 0;
            }
            
            // Add to groups
            if (user_table[i].group_count >= MAX_GROUPS_PER_USER) {
                printf("❌ User '%s' is already in maximum number of groups\n", username);
                return -1;
            }
            
            user_table[i].groups[user_table[i].group_count] = gid;
            user_table[i].group_count++;
            
            save_metadata();
            printf("✅ User '%s' added to group '%s'\n", username, groupname);
            return 0;
        }
    }
    
    printf("❌ User '%s' not found\n", username);
    return -1;
}

int fs_user_in_group(int uid, int gid) {
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].is_active && user_table[i].uid == uid) {
            // Check primary group
            if (user_table[i].primary_gid == gid) return 1;
            
            // Check secondary groups
            for (int j = 0; j < user_table[i].group_count; j++) {
                if (user_table[i].groups[j] == gid) return 1;
            }
            return 0;
        }
    }
    return 0;
}

void fs_set_current_user(int uid) {
    current_uid = uid;
}

int fs_get_current_user() {
    return current_uid;
}

void fs_switch_user(const char* username) {
    int uid = fs_get_uid(username);
    if (uid < 0) {
        printf("❌ User '%s' not found\n", username);
        return;
    }
    current_uid = uid;
    printf("🔄 Switched to user '%s' (uid=%d)\n", username, uid);
}

static int find_file_index(const char* path) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (file_table[i].is_used && strcmp(file_table[i].name, path) == 0) {
            return i;
        }
    }
    return -1;
}

int fs_chmod(const char* path, uint32_t mode) {
    int idx = find_file_index(path);
    if (idx < 0) {
        printf("❌ File '%s' not found\n", path);
        return -1;
    }
    
    // Only owner or root can chmod
    if (current_uid != 0 && file_table[idx].owner_uid != current_uid) {
        printf("❌ Permission denied: you are not the owner\n");
        return -1;
    }
    
    file_table[idx].permissions = mode;
    save_metadata();
    printf("✅ Permissions of '%s' changed to %03o\n", path, mode);
    return 0;
}

int fs_chown(const char* path, const char* username) {
    if (current_uid != 0) {
        printf("❌ Permission denied: only root can change owner\n");
        return -1;
    }
    
    int idx = find_file_index(path);
    if (idx < 0) {
        printf("❌ File '%s' not found\n", path);
        return -1;
    }
    
    int new_uid = fs_get_uid(username);
    if (new_uid < 0) {
        printf("❌ User '%s' not found\n", username);
        return -1;
    }
    
    file_table[idx].owner_uid = new_uid;
    save_metadata();
    printf("✅ Owner of '%s' changed to '%s'\n", path, username);
    return 0;
}

int fs_chgrp(const char* path, const char* groupname) {
    int idx = find_file_index(path);
    if (idx < 0) {
        printf("❌ File '%s' not found\n", path);
        return -1;
    }
    
    // Only owner or root can chgrp
    if (current_uid != 0 && file_table[idx].owner_uid != current_uid) {
        printf("❌ Permission denied: you are not the owner\n");
        return -1;
    }
    
    int new_gid = fs_get_gid(groupname);
    if (new_gid < 0) {
        printf("❌ Group '%s' not found\n", groupname);
        return -1;
    }
    
    file_table[idx].group_gid = new_gid;
    save_metadata();
    printf("✅ Group of '%s' changed to '%s'\n", path, groupname);
    return 0;
}

static void permission_to_string(uint32_t perm, char* str) {
    str[0] = (perm & PERM_READ) ? 'r' : '-';
    str[1] = (perm & PERM_WRITE) ? 'w' : '-';
    str[2] = (perm & PERM_EXEC) ? 'x' : '-';
    str[3] = '\0';
}

void fs_getfacl(const char* path) {
    int idx = find_file_index(path);
    if (idx < 0) {
        printf("❌ File '%s' not found\n", path);
        return;
    }
    
    FileEntry* file = &file_table[idx];
    uint32_t perm = file->permissions;
    
    char owner_perm[4], group_perm[4], other_perm[4];
    permission_to_string((perm >> 6) & 0x7, owner_perm);
    permission_to_string((perm >> 3) & 0x7, group_perm);
    permission_to_string(perm & 0x7, other_perm);
    
    const char* owner_name = fs_get_username(file->owner_uid);
    const char* group_name = fs_get_groupname(file->group_gid);
    
    printf("\n📋 Access Control List for '%s':\n", path);
    printf("──────────────────────────────────\n");
    printf("  File:    %s\n", path);
    printf("  Owner:   %s (uid=%d)\n", owner_name ? owner_name : "unknown", file->owner_uid);
    printf("  Group:   %s (gid=%d)\n", group_name ? group_name : "unknown", file->group_gid);
    printf("  Mode:    %03o\n", perm);
    printf("──────────────────────────────────\n");
    printf("  user::%s\n", owner_perm);
    printf("  group::%s\n", group_perm);
    printf("  other::%s\n", other_perm);
    printf("──────────────────────────────────\n");
}

int fs_check_permission(const char* path, int required_perm) {
    int idx = find_file_index(path);
    if (idx < 0) {
        return 0;  // File not found
    }
    
    // Root has all permissions
    if (current_uid == 0) {
        return 1;
    }
    
    FileEntry* file = &file_table[idx];
    uint32_t perm = file->permissions;
    
    int effective_perm;
    
    // Check if current user is owner
    if (file->owner_uid == current_uid) {
        effective_perm = (perm >> 6) & 0x7;
    }
    // Check if current user is in file's group
    else if (fs_user_in_group(current_uid, file->group_gid)) {
        effective_perm = (perm >> 3) & 0x7;
    }
    // Others
    else {
        effective_perm = perm & 0x7;
    }
    
    return (effective_perm & required_perm) == required_perm;
}

// =============== تست استرس ===============

// تابع کمکی برای ایجاد فایل بدون چاپ پیام
static int fs_create_silent(const char* name, uint32_t permissions) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (file_table[i].is_used && strcmp(file_table[i].name, name) == 0) {
            return -1;
        }
    }
    
    int idx = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!file_table[i].is_used) {
            idx = i;
            break;
        }
    }
    
    if (idx == -1) return -1;
    
    strncpy(file_table[idx].name, name, MAX_FILENAME - 1);
    file_table[idx].size = 0;
    file_table[idx].start_block = -1;
    file_table[idx].block_count = 0;
    file_table[idx].permissions = permissions;
    file_table[idx].owner_uid = current_uid;
    file_table[idx].group_gid = user_table[current_uid].primary_gid;
    file_table[idx].create_time = time(NULL);
    file_table[idx].modify_time = time(NULL);
    file_table[idx].is_used = 1;
    
    super_block.file_count++;
    return idx;
}

// تابع کمکی برای حذف فایل بدون چاپ پیام
static int fs_delete_silent(const char* name) {
    int idx = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (file_table[i].is_used && strcmp(file_table[i].name, name) == 0) {
            idx = i;
            break;
        }
    }
    
    if (idx == -1) return -1;
    
    if (file_table[idx].start_block != -1) {
        free_blocks(file_table[idx].start_block, file_table[idx].block_count);
    }
    
    file_table[idx].is_used = 0;
    super_block.file_count--;
    
    for (int i = 0; i < MAX_FILES; i++) {
        if (open_files[i] == idx) {
            open_files[i] = -1;
        }
    }
    
    return 0;
}

// تابع کمکی برای خواندن فایل بدون چاپ پیام
static int fs_read_silent(int fd, int pos, char* buffer, int n_bytes) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        return -1;
    }
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    if (pos >= file->size) return 0;
    if (pos + n_bytes > file->size) n_bytes = file->size - pos;
    if (file->start_block == -1) return 0;
    
    int offset = file->start_block * BLOCK_SIZE + pos;
    fseek(disk_file, offset, SEEK_SET);
    return fread(buffer, 1, n_bytes, disk_file);
}

// تابع کمکی برای نوشتن فایل بدون چاپ پیام
static int fs_write_silent(int fd, int pos, const char* buffer, int n_bytes) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        return -1;
    }
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    int needed_size = pos + n_bytes;
    int needed_blocks = (needed_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    
    if (file->start_block == -1) {
        file->start_block = allocate_blocks(needed_blocks);
        if (file->start_block == -1) return -1;
        file->block_count = needed_blocks;
    } else if (needed_blocks > file->block_count) {
        int additional = needed_blocks - file->block_count;
        int new_blocks = allocate_blocks(additional);
        if (new_blocks == -1) return -1;
        file->block_count = needed_blocks;
    }
    
    int offset = file->start_block * BLOCK_SIZE + pos;
    fseek(disk_file, offset, SEEK_SET);
    int bytes_written = fwrite(buffer, 1, n_bytes, disk_file);
    
    if (pos + bytes_written > file->size) {
        file->size = pos + bytes_written;
    }
    
    file->modify_time = time(NULL);
    return bytes_written;
}

// تابع کمکی برای تغییر اندازه فایل بدون چاپ پیام
static int fs_shrink_silent(int fd, int new_size) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        return -1;
    }
    
    int idx = open_files[fd];
    FileEntry* file = &file_table[idx];
    
    if (new_size >= file->size) return 0;
    
    int new_blocks = (new_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    int freed_blocks = file->block_count - new_blocks;
    
    if (freed_blocks > 0) {
        free_blocks(file->start_block + new_blocks, freed_blocks);
        file->block_count = new_blocks;
    }
    
    file->size = new_size;
    file->modify_time = time(NULL);
    return 0;
}

// تابع کمکی برای باز کردن فایل بدون چاپ پیام
static int fs_open_silent(const char* name, int flags) {
    int idx = -1;
    
    for (int i = 0; i < MAX_FILES; i++) {
        if (file_table[i].is_used && strcmp(file_table[i].name, name) == 0) {
            idx = i;
            break;
        }
    }
    
    if (idx == -1) return -1;
    
    int fd = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (open_files[i] == -1) {
            open_files[i] = idx;
            fd = i;
            break;
        }
    }
    
    return fd;
}

// تابع کمکی برای بستن فایل بدون چاپ پیام
static void fs_close_silent(int fd) {
    if (fd >= 0 && fd < MAX_FILES && open_files[fd] != -1) {
        open_files[fd] = -1;
    }
}

void fs_stress_test(int num_files, int num_operations) {
    printf("\n🔥 Starting Stress Test\n");
    printf("══════════════════════════════════════════════════════════════════\n");
    
    // فرمت دیسک جدید
    printf("📀 Formatting disk...\n");
    fs_format();
    
    // آرایه برای نگهداری نام فایل‌ها
    char** file_names = (char**)malloc(num_files * sizeof(char*));
    int* file_fds = (int*)malloc(num_files * sizeof(int));
    int file_count = 0;
    
    for (int i = 0; i < num_files; i++) {
        file_names[i] = (char*)malloc(MAX_FILENAME);
        file_fds[i] = -1;
    }
    
    // ایجاد فایل‌های اولیه
    printf("📁 Creating %d initial files...\n", num_files);
    struct timespec start_time, end_time;
    clock_gettime(CLOCK_MONOTONIC, &start_time);
    
    for (int i = 0; i < num_files && i < MAX_FILES - 1; i++) {
        snprintf(file_names[i], MAX_FILENAME, "file_%d.dat", i);
        int idx = fs_create_silent(file_names[i], 0644);
        if (idx >= 0) {
            file_count++;
        }
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end_time);
    double create_time = (end_time.tv_sec - start_time.tv_sec) + 
                         (end_time.tv_nsec - start_time.tv_nsec) / 1e9;
    printf("   ✅ Created %d files in %.3f seconds\n", file_count, create_time);
    
    // انجام عملیات تصادفی
    printf("⚡ Performing %d random operations...\n", num_operations);
    
    int read_ops = 0, write_ops = 0, resize_ops = 0, create_ops = 0, delete_ops = 0;
    char buffer[1024];
    memset(buffer, 'A', sizeof(buffer));
    
    clock_gettime(CLOCK_MONOTONIC, &start_time);
    
    for (int i = 0; i < num_operations; i++) {
        if (file_count == 0) break;
        
        int op = rand() % 5;  // 0=read, 1=write, 2=resize, 3=create, 4=delete
        int file_idx = rand() % file_count;
        
        switch (op) {
            case 0: {  // Read
                int fd = fs_open_silent(file_names[file_idx], O_RDONLY);
                if (fd >= 0) {
                    char read_buf[256];
                    fs_read_silent(fd, 0, read_buf, 256);
                    fs_close_silent(fd);
                    read_ops++;
                }
                break;
            }
            case 1: {  // Write
                int fd = fs_open_silent(file_names[file_idx], O_RDWR);
                if (fd >= 0) {
                    int write_size = (rand() % 512) + 1;
                    fs_write_silent(fd, 0, buffer, write_size);
                    fs_close_silent(fd);
                    write_ops++;
                }
                break;
            }
            case 2: {  // Resize (shrink)
                int fd = fs_open_silent(file_names[file_idx], O_RDWR);
                if (fd >= 0) {
                    int current_size = fs_get_file_size(fd);
                    if (current_size > 0) {
                        int new_size = rand() % current_size;
                        fs_shrink_silent(fd, new_size);
                        resize_ops++;
                    }
                    fs_close_silent(fd);
                }
                break;
            }
            case 3: {  // Create new file
                if (file_count < num_files && file_count < MAX_FILES - 1) {
                    snprintf(file_names[file_count], MAX_FILENAME, "file_%d.dat", file_count + num_files);
                    int idx = fs_create_silent(file_names[file_count], 0644);
                    if (idx >= 0) {
                        file_count++;
                        create_ops++;
                    }
                }
                break;
            }
            case 4: {  // Delete file
                if (file_count > 1) {
                    fs_delete_silent(file_names[file_idx]);
                    // جابجایی آخرین فایل به جای فایل حذف شده
                    free(file_names[file_idx]);
                    file_names[file_idx] = file_names[file_count - 1];
                    file_names[file_count - 1] = (char*)malloc(MAX_FILENAME);
                    file_count--;
                    delete_ops++;
                }
                break;
            }
        }
        
        // نمایش پیشرفت هر 100000 عملیات
        if ((i + 1) % 100000 == 0) {
            printf("   ... %d operations completed\n", i + 1);
        }
    }
    
    clock_gettime(CLOCK_MONOTONIC, &end_time);
    double ops_time = (end_time.tv_sec - start_time.tv_sec) + 
                      (end_time.tv_nsec - start_time.tv_nsec) / 1e9;
    
    // ذخیره متادیتا
    save_metadata();
    
    // نمایش نتایج
    printf("\n══════════════════════════════════════════════════════════════════\n");
    printf("📊 Stress Test Results:\n");
    printf("──────────────────────────────────────────────────────────────────\n");
    printf("   Total operations: %d\n", num_operations);
    printf("   Time: %.3f seconds\n", ops_time);
    printf("   Throughput: %.2f ops/sec\n", num_operations / ops_time);
    printf("──────────────────────────────────────────────────────────────────\n");
    printf("   Read operations: %d\n", read_ops);
    printf("   Write operations: %d\n", write_ops);
    printf("   Resize operations: %d\n", resize_ops);
    printf("   Create operations: %d\n", create_ops);
    printf("   Delete operations: %d\n", delete_ops);
    printf("══════════════════════════════════════════════════════════════════\n");
    
    // آزادسازی حافظه
    for (int i = 0; i < num_files; i++) {
        free(file_names[i]);
    }
    free(file_names);
    free(file_fds);
}

void fs_print_profile_stats() {
    printf("\n══════════════════════════════════════════════════════════════════\n");
    printf("📈 Bitmap Profiling Statistics:\n");
    printf("──────────────────────────────────────────────────────────────────\n");
    printf("   Allocation calls:       %ld\n", alloc_calls);
    printf("   Bitmap checks:          %ld\n", alloc_bitmap_checks);
    printf("   Avg checks/alloc:       %.2f\n", alloc_calls > 0 ? (double)alloc_bitmap_checks / alloc_calls : 0);
    printf("   Allocation total time:  %.6f seconds\n", alloc_total_time);
    printf("   Avg time per alloc:     %.6f ms\n", alloc_calls > 0 ? (alloc_total_time / alloc_calls) * 1000 : 0);
    printf("──────────────────────────────────────────────────────────────────\n");
    printf("   Free calls:             %ld\n", free_calls);
    printf("   Bitmap operations:      %ld\n", free_bitmap_ops);
    printf("   Avg ops/free:           %.2f\n", free_calls > 0 ? (double)free_bitmap_ops / free_calls : 0);
    printf("   Free total time:        %.6f seconds\n", free_total_time);
    printf("   Avg time per free:      %.6f ms\n", free_calls > 0 ? (free_total_time / free_calls) * 1000 : 0);
    printf("══════════════════════════════════════════════════════════════════\n");
}

void fs_reset_profile_stats() {
    alloc_calls = 0;
    free_calls = 0;
    alloc_bitmap_checks = 0;
    free_bitmap_ops = 0;
    alloc_total_time = 0.0;
    free_total_time = 0.0;
}

// Debug function to get file info
void fs_debug_file_info(int fd) {
    if (fd < 0 || fd >= MAX_FILES || open_files[fd] == -1) {
        printf("DEBUG: Invalid fd\n");
        return;
    }
    int idx = open_files[fd];
    printf("DEBUG: fd=%d, idx=%d, start_block=%d, size=%d, block_count=%d\n",
           fd, idx, file_table[idx].start_block, file_table[idx].size, file_table[idx].block_count);
}

// Debug function - write directly to disk
void fs_debug_write_raw(int offset, const char* data, int len) {
    if (!disk_file) {
        printf("DEBUG: disk_file is NULL!\n");
        return;
    }
    printf("DEBUG: Writing %d bytes at offset %d\n", len, offset);
    fseek(disk_file, offset, SEEK_SET);
    int ret = fwrite(data, 1, len, disk_file);
    fflush(disk_file);
    printf("DEBUG: fwrite returned %d\n", ret);
}

// =============== File-level Locking ===============

// Static variable to hold the current lock fd (works before fs_init)
static int current_lock_fd = -1;

// Lock a specific file by name (exclusive lock for read-modify-write operations)
// This works across processes using a separate lock file in /tmp
int fs_lock_file(const char* name) {
    // Create a lock file path
    char lock_path[256];
    snprintf(lock_path, sizeof(lock_path), "/tmp/myfs_lock_%s", name);
    
    // Open/create lock file
    current_lock_fd = open(lock_path, O_RDWR | O_CREAT, 0644);
    if (current_lock_fd < 0) {
        perror("Failed to create lock file");
        return -1;
    }
    
    // Acquire exclusive lock (blocks until lock is available)
    if (flock(current_lock_fd, LOCK_EX) < 0) {
        perror("Failed to acquire lock");
        close(current_lock_fd);
        current_lock_fd = -1;
        return -1;
    }
    
    return 0;
}

// Unlock a specific file by name
int fs_unlock_file(const char* name) {
    (void)name;  // Unused, we use current_lock_fd
    
    if (current_lock_fd >= 0) {
        flock(current_lock_fd, LOCK_UN);
        close(current_lock_fd);
        current_lock_fd = -1;
        return 0;
    }
    
    return -1;
}

// =============== Directory Operations ===============

// گرفتن ایندکس پوشه فعلی
int fs_get_cwd_idx() {
    return current_dir_idx;
}

// تبدیل مسیر به ایندکس فایل/پوشه
int fs_resolve_path(const char* path) {
    if (!path || strlen(path) == 0) {
        return current_dir_idx;
    }
    
    char path_copy[MAX_PATH];
    strncpy(path_copy, path, MAX_PATH - 1);
    path_copy[MAX_PATH - 1] = '\0';
    
    int current_idx;
    char* token;
    char* rest = path_copy;
    
    // مسیر مطلق یا نسبی؟
    if (path_copy[0] == '/') {
        current_idx = 0;  // شروع از root
        rest++;  // رد شدن از /
    } else {
        current_idx = current_dir_idx;  // شروع از cwd
    }
    
    // پیمایش مسیر
    while ((token = strtok_r(rest, "/", &rest)) != NULL) {
        if (strlen(token) == 0) continue;
        
        // پردازش . و ..
        if (strcmp(token, ".") == 0) {
            continue;  // همین پوشه
        } else if (strcmp(token, "..") == 0) {
            // رفتن به والد
            if (file_table[current_idx].parent_idx >= 0) {
                current_idx = file_table[current_idx].parent_idx;
            }
            continue;
        }
        
        // جستجوی فرزند با این نام
        int found = -1;
        for (int i = 0; i < file_table[current_idx].child_count; i++) {
            int child_idx = file_table[current_idx].children[i];
            if (child_idx >= 0 && file_table[child_idx].is_used &&
                strcmp(file_table[child_idx].name, token) == 0) {
                found = child_idx;
                break;
            }
        }
        
        if (found < 0) {
            return -1;  // مسیر پیدا نشد
        }
        
        current_idx = found;
    }
    
    return current_idx;
}

// گرفتن ایندکس والد و نام فایل از مسیر
int fs_get_parent_idx(const char* path, char* basename) {
    if (!path || strlen(path) == 0) {
        return -1;
    }
    
    char path_copy[MAX_PATH];
    strncpy(path_copy, path, MAX_PATH - 1);
    path_copy[MAX_PATH - 1] = '\0';
    
    // پیدا کردن آخرین /
    char* last_slash = strrchr(path_copy, '/');
    
    if (!last_slash) {
        // فقط نام فایل، والد = cwd
        strncpy(basename, path_copy, MAX_FILENAME - 1);
        basename[MAX_FILENAME - 1] = '\0';
        return current_dir_idx;
    }
    
    // جدا کردن نام فایل
    strncpy(basename, last_slash + 1, MAX_FILENAME - 1);
    basename[MAX_FILENAME - 1] = '\0';
    
    if (last_slash == path_copy) {
        // مسیر /filename - والد = root
        return 0;
    }
    
    // مسیر والد
    *last_slash = '\0';
    return fs_resolve_path(path_copy);
}

// تغییر پوشه فعلی
int fs_chdir(const char* path) {
    int idx = fs_resolve_path(path);
    
    if (idx < 0) {
        printf("❌ Directory not found: %s\n", path);
        return -1;
    }
    
    if (file_table[idx].file_type != FILE_TYPE_DIRECTORY) {
        printf("❌ Not a directory: %s\n", path);
        return -1;
    }
    
    current_dir_idx = idx;
    return 0;
}

// گرفتن مسیر پوشه فعلی
char* fs_getcwd(char* buffer, int size) {
    if (!buffer || size <= 0) return NULL;
    
    // ساخت مسیر از پایین به بالا
    char temp[MAX_PATH];
    char result[MAX_PATH] = "";
    int idx = current_dir_idx;
    
    if (idx == 0) {
        strncpy(buffer, "/", size);
        return buffer;
    }
    
    while (idx > 0) {
        snprintf(temp, MAX_PATH, "/%s%s", file_table[idx].name, result);
        strncpy(result, temp, MAX_PATH);
        idx = file_table[idx].parent_idx;
    }
    
    strncpy(buffer, result, size - 1);
    buffer[size - 1] = '\0';
    return buffer;
}

// ایجاد پوشه جدید
int fs_mkdir(const char* path, uint32_t permissions) {
    char basename[MAX_FILENAME];
    int parent_idx = fs_get_parent_idx(path, basename);
    
    if (parent_idx < 0) {
        printf("❌ Parent directory not found\n");
        return -1;
    }
    
    if (file_table[parent_idx].file_type != FILE_TYPE_DIRECTORY) {
        printf("❌ Parent is not a directory\n");
        return -1;
    }
    
    // چک کردن وجود قبلی
    for (int i = 0; i < file_table[parent_idx].child_count; i++) {
        int child_idx = file_table[parent_idx].children[i];
        if (child_idx >= 0 && file_table[child_idx].is_used &&
            strcmp(file_table[child_idx].name, basename) == 0) {
            printf("❌ Directory already exists: %s\n", basename);
            return -1;
        }
    }
    
    // پیدا کردن جای خالی
    int idx = -1;
    for (int i = 1; i < MAX_FILES; i++) {  // از 1 شروع (0 = root)
        if (!file_table[i].is_used) {
            idx = i;
            break;
        }
    }
    
    if (idx < 0) {
        printf("❌ File table is full\n");
        return -1;
    }
    
    if (file_table[parent_idx].child_count >= MAX_DIR_ENTRIES) {
        printf("❌ Directory is full\n");
        return -1;
    }
    
    // ساخت پوشه
    strncpy(file_table[idx].name, basename, MAX_FILENAME - 1);
    file_table[idx].file_type = FILE_TYPE_DIRECTORY;
    file_table[idx].is_used = 1;
    file_table[idx].parent_idx = parent_idx;
    file_table[idx].permissions = permissions;
    file_table[idx].owner_uid = current_uid;
    file_table[idx].group_gid = user_table[current_uid].primary_gid;
    file_table[idx].create_time = time(NULL);
    file_table[idx].modify_time = time(NULL);
    file_table[idx].child_count = 0;
    file_table[idx].size = 0;
    file_table[idx].start_block = -1;
    file_table[idx].block_count = 0;
    for (int i = 0; i < MAX_DIR_ENTRIES; i++) {
        file_table[idx].children[i] = -1;
    }
    
    // اضافه کردن به والد
    file_table[parent_idx].children[file_table[parent_idx].child_count] = idx;
    file_table[parent_idx].child_count++;
    file_table[parent_idx].modify_time = time(NULL);
    
    super_block.file_count++;
    save_metadata();
    
    printf("📁 Directory created: %s\n", basename);
    return idx;
}

// حذف پوشه خالی
int fs_rmdir(const char* path) {
    int idx = fs_resolve_path(path);
    
    if (idx < 0) {
        printf("❌ Directory not found: %s\n", path);
        return -1;
    }
    
    if (idx == 0) {
        printf("❌ Cannot remove root directory\n");
        return -1;
    }
    
    if (file_table[idx].file_type != FILE_TYPE_DIRECTORY) {
        printf("❌ Not a directory: %s\n", path);
        return -1;
    }
    
    if (file_table[idx].child_count > 0) {
        printf("❌ Directory not empty\n");
        return -1;
    }
    
    int parent_idx = file_table[idx].parent_idx;
    
    // حذف از والد
    for (int i = 0; i < file_table[parent_idx].child_count; i++) {
        if (file_table[parent_idx].children[i] == idx) {
            // جابجایی بقیه
            for (int j = i; j < file_table[parent_idx].child_count - 1; j++) {
                file_table[parent_idx].children[j] = file_table[parent_idx].children[j + 1];
            }
            file_table[parent_idx].children[file_table[parent_idx].child_count - 1] = -1;
            file_table[parent_idx].child_count--;
            break;
        }
    }
    
    file_table[idx].is_used = 0;
    super_block.file_count--;
    save_metadata();
    
    printf("🗑️  Directory removed: %s\n", file_table[idx].name);
    return 0;
}

// لیست کردن محتویات پوشه
int fs_list_dir(const char* path, char files[][MAX_FILENAME], int* types, int max_count) {
    int idx;
    
    if (!path || strlen(path) == 0) {
        idx = current_dir_idx;
    } else {
        idx = fs_resolve_path(path);
    }
    
    if (idx < 0) {
        return -1;
    }
    
    if (file_table[idx].file_type != FILE_TYPE_DIRECTORY) {
        return -1;
    }
    
    int count = 0;
    for (int i = 0; i < file_table[idx].child_count && count < max_count; i++) {
        int child_idx = file_table[idx].children[i];
        if (child_idx >= 0 && file_table[child_idx].is_used) {
            strncpy(files[count], file_table[child_idx].name, MAX_FILENAME - 1);
            if (types) {
                types[count] = file_table[child_idx].file_type;
            }
            count++;
        }
    }
    
    return count;
}

// کپی فایل
int fs_copy(const char* src, const char* dst) {
    int src_idx = fs_resolve_path(src);
    
    if (src_idx < 0) {
        printf("❌ Source not found: %s\n", src);
        return -1;
    }
    
    if (file_table[src_idx].file_type == FILE_TYPE_DIRECTORY) {
        printf("❌ Cannot copy directory (use recursive copy)\n");
        return -1;
    }
    
    // ایجاد فایل مقصد
    char dst_basename[MAX_FILENAME];
    int dst_parent = fs_get_parent_idx(dst, dst_basename);
    
    if (dst_parent < 0) {
        printf("❌ Destination parent not found\n");
        return -1;
    }
    
    // پیدا کردن جای خالی
    int dst_idx = -1;
    for (int i = 1; i < MAX_FILES; i++) {
        if (!file_table[i].is_used) {
            dst_idx = i;
            break;
        }
    }
    
    if (dst_idx < 0) {
        printf("❌ File table is full\n");
        return -1;
    }
    
    // کپی اطلاعات
    memcpy(&file_table[dst_idx], &file_table[src_idx], sizeof(FileEntry));
    strncpy(file_table[dst_idx].name, dst_basename, MAX_FILENAME - 1);
    file_table[dst_idx].parent_idx = dst_parent;
    file_table[dst_idx].create_time = time(NULL);
    file_table[dst_idx].modify_time = time(NULL);
    file_table[dst_idx].owner_uid = current_uid;
    file_table[dst_idx].group_gid = user_table[current_uid].primary_gid;
    
    // کپی داده‌ها
    if (file_table[src_idx].size > 0 && file_table[src_idx].start_block >= 0) {
        int new_start = allocate_blocks(file_table[src_idx].block_count);
        if (new_start < 0) {
            printf("❌ Not enough space\n");
            file_table[dst_idx].is_used = 0;
            return -1;
        }
        
        file_table[dst_idx].start_block = new_start;
        
        // کپی بلاک به بلاک
        char* buffer = malloc(BLOCK_SIZE);
        for (int i = 0; i < file_table[src_idx].block_count; i++) {
            fseek(disk_file, (file_table[src_idx].start_block + i) * BLOCK_SIZE, SEEK_SET);
            fread(buffer, BLOCK_SIZE, 1, disk_file);
            fseek(disk_file, (new_start + i) * BLOCK_SIZE, SEEK_SET);
            fwrite(buffer, BLOCK_SIZE, 1, disk_file);
        }
        free(buffer);
    } else {
        file_table[dst_idx].start_block = -1;
        file_table[dst_idx].block_count = 0;
    }
    
    // اضافه به والد
    file_table[dst_parent].children[file_table[dst_parent].child_count] = dst_idx;
    file_table[dst_parent].child_count++;
    
    super_block.file_count++;
    save_metadata();
    
    printf("📋 Copied %s -> %s\n", src, dst);
    return 0;
}

// انتقال/تغییر نام فایل
int fs_move(const char* src, const char* dst) {
    int src_idx = fs_resolve_path(src);
    
    if (src_idx < 0) {
        printf("❌ Source not found: %s\n", src);
        return -1;
    }
    
    if (src_idx == 0) {
        printf("❌ Cannot move root directory\n");
        return -1;
    }
    
    char dst_basename[MAX_FILENAME];
    int dst_parent = fs_get_parent_idx(dst, dst_basename);
    
    if (dst_parent < 0) {
        printf("❌ Destination parent not found\n");
        return -1;
    }
    
    int old_parent = file_table[src_idx].parent_idx;
    
    // حذف از والد قدیم
    for (int i = 0; i < file_table[old_parent].child_count; i++) {
        if (file_table[old_parent].children[i] == src_idx) {
            for (int j = i; j < file_table[old_parent].child_count - 1; j++) {
                file_table[old_parent].children[j] = file_table[old_parent].children[j + 1];
            }
            file_table[old_parent].children[file_table[old_parent].child_count - 1] = -1;
            file_table[old_parent].child_count--;
            break;
        }
    }
    
    // تغییر نام و والد
    strncpy(file_table[src_idx].name, dst_basename, MAX_FILENAME - 1);
    file_table[src_idx].parent_idx = dst_parent;
    file_table[src_idx].modify_time = time(NULL);
    
    // اضافه به والد جدید
    file_table[dst_parent].children[file_table[dst_parent].child_count] = src_idx;
    file_table[dst_parent].child_count++;
    
    save_metadata();
    
    printf("📦 Moved %s -> %s\n", src, dst);
    return 0;
}
