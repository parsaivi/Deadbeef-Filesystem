#include "filesystem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>

/**
 * mkfs.deadbeef - ابزار فرمت کردن دیسک برای فایل‌سیستم deadbeef
 * 
 * استفاده: mkfs.deadbeef <disk_image> [size_in_mb]
 * 
 * این ابزار:
 * 1. یک فایل دیسک خام ایجاد می‌کند (یا بر روی فایل موجود نوشتن می‌کند)
 * 2. superblock را مقداردهی می‌کند
 * 3. bitmap را مقداردهی می‌کند
 * 4. پوشه ریشه را ایجاد می‌کند
 * 5. جداول کاربران و گروه‌ها را مقداردهی می‌کند
 */

/**
 * نوشتن یک بلاک در فایل دیسک
 */
static int write_block(FILE* disk_file, int block_num, void* data) {
    if (fseek(disk_file, block_num * BLOCK_SIZE, SEEK_SET) != 0) {
        perror("fseek");
        return -1;
    }
    
    if (fwrite(data, BLOCK_SIZE, 1, disk_file) != 1) {
        perror("fwrite");
        return -1;
    }
    
    return 0;
}

/**
 * نوشتن superblock و جداول متادیتا
 * 
 * ترتیب نوشتن:
 * 1. SuperBlock
 * 2. FileEntry table (MAX_FILES entries)
 * 3. User table (MAX_USERS entries)
 * 4. Group table (MAX_GROUPS entries)
 * 5. Bitmap (block 4)
 */
static int write_all_metadata(FILE* disk_file) {
    printf("\n🔧 نوشتن metadata...\n");
    
    // Initialize superblock
    SuperBlock sb = {
        .magic = MAGIC_NUMBER,
        .version = 2,  // Version 2 with bitmap
        .file_count = 1,  // فقط root directory
        .total_blocks = TOTAL_BLOCKS,
        .used_blocks = DATA_START_BLOCK,  // بلاک‌های رزرو شده
        .first_free_block = DATA_START_BLOCK
    };
    
    printf("✍️  نوشتن SuperBlock:\n");
    printf("   - Magic: 0x%X\n", sb.magic);
    printf("   - Version: %d\n", sb.version);
    printf("   - Total blocks: %d\n", sb.total_blocks);
    printf("   - Used blocks: %d\n", sb.used_blocks);
    
    // Write superblock sequentially (matching save_metadata format)
    fseek(disk_file, 0, SEEK_SET);
    if (fwrite(&sb, sizeof(SuperBlock), 1, disk_file) != 1) {
        perror("❌ خطا در نوشتن superblock");
        return -1;
    }
    
    // Initialize file table
    FileEntry* file_table = (FileEntry*)malloc(sizeof(FileEntry) * MAX_FILES);
    memset(file_table, 0, sizeof(FileEntry) * MAX_FILES);
    
    // root directory
    strcpy(file_table[0].name, "/");
    file_table[0].size = 0;
    file_table[0].start_block = -1;  // پوشه‌ها بلاک نمی‌خواهند
    file_table[0].block_count = 0;
    file_table[0].permissions = 0755;
    file_table[0].owner_uid = 0;  // root
    file_table[0].group_gid = 0;  // root group
    file_table[0].create_time = time(NULL);
    file_table[0].modify_time = time(NULL);
    file_table[0].is_used = 1;
    file_table[0].file_type = FILE_TYPE_DIRECTORY;
    file_table[0].parent_idx = -1;  // root's parent
    file_table[0].child_count = 0;
    
    // Initialize children array
    for (int i = 0; i < MAX_DIR_ENTRIES; i++) {
        file_table[0].children[i] = -1;
    }
    
    printf("✍️  نوشتن جدول فایل‌ها:\n");
    printf("   - Root directory ایجاد شد\n");
    printf("   - Permissions: 0%o\n", file_table[0].permissions);
    printf("   - Owner: uid=%d (root)\n", file_table[0].owner_uid);
    printf("   - FileEntry size: %zu bytes\n", sizeof(FileEntry));
    
    // Write file table sequentially after superblock (matching save_metadata format)
    size_t file_table_size = sizeof(FileEntry) * MAX_FILES;
    int file_table_blocks = (file_table_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    
    printf("   - File table size: %zu bytes (%d blocks)\n", file_table_size, file_table_blocks);
    if (fwrite(file_table, sizeof(FileEntry), MAX_FILES, disk_file) != MAX_FILES) {
        perror("❌ خطا در نوشتن جدول فایل‌ها");
        free(file_table);
        return -1;
    }
    free(file_table);
    
    // Initialize and write user table
    User* user_table = (User*)malloc(sizeof(User) * MAX_USERS);
    memset(user_table, 0, sizeof(User) * MAX_USERS);
    
    // root user
    user_table[0].uid = 0;
    strcpy(user_table[0].username, "root");
    user_table[0].primary_gid = 0;
    user_table[0].group_count = 0;
    user_table[0].is_active = 1;
    
    // Initialize groups array
    for (int i = 0; i < MAX_GROUPS_PER_USER; i++) {
        user_table[0].groups[i] = -1;
    }
    
    printf("✍️  نوشتن جدول کاربران:\n");
    printf("   - Root user ایجاد شد (uid=0)\n");
    
    if (fwrite(user_table, sizeof(User), MAX_USERS, disk_file) != MAX_USERS) {
        perror("❌ خطا در نوشتن جدول کاربران");
        free(user_table);
        return -1;
    }
    free(user_table);
    
    // Initialize and write group table
    Group* group_table = (Group*)malloc(sizeof(Group) * MAX_GROUPS);
    memset(group_table, 0, sizeof(Group) * MAX_GROUPS);
    
    // root group
    group_table[0].gid = 0;
    strcpy(group_table[0].groupname, "root");
    group_table[0].is_active = 1;
    
    printf("✍️  نوشتن جدول گروه‌ها:\n");
    printf("   - Root group ایجاد شد (gid=0)\n");
    
    if (fwrite(group_table, sizeof(Group), MAX_GROUPS, disk_file) != MAX_GROUPS) {
        perror("❌ خطا در نوشتن جدول گروه‌ها");
        free(group_table);
        return -1;
    }
    free(group_table);
    
    // Write bitmap to block BITMAP_BLOCK
    fseek(disk_file, BITMAP_BLOCK * BLOCK_SIZE, SEEK_SET);
    unsigned char bitmap[BLOCK_SIZE];
    memset(bitmap, 0, BLOCK_SIZE);
    
    // بلاک‌های رزرو شده را علامت‌گذاری کن
    // 0-4: metadata + bitmap
    for (int i = 0; i < DATA_START_BLOCK; i++) {
        bitmap[i / 8] |= (1 << (i % 8));
    }
    
    printf("✍️  نوشتن Bitmap:\n");
    printf("   - Reserved blocks: 0-%d\n", DATA_START_BLOCK - 1);
    printf("   - Free blocks: %d-%d\n", DATA_START_BLOCK, TOTAL_BLOCKS - 1);
    
    if (fwrite(bitmap, BITMAP_SIZE, 1, disk_file) != 1) {
        perror("❌ خطا در نوشتن bitmap");
        return -1;
    }
    
    return 0;
}

/**
 * پر کردن بقیه بلاک‌های دیسک با صفر
 */
static int fill_remaining_blocks(FILE* disk_file, int total_blocks) {
    unsigned char zero_block[BLOCK_SIZE];
    memset(zero_block, 0, BLOCK_SIZE);
    
    printf("🔄 پر کردن بقیه بلاک‌ها...\n");
    
    for (int i = DATA_START_BLOCK; i < total_blocks; i++) {
        if (i % 1000 == 0 && i > 0) {
            printf("   - %d بلاک نوشته شد...\n", i);
        }
        
        if (write_block(disk_file, i, zero_block) != 0) {
            fprintf(stderr, "❌ خطا در نوشتن بلاک %d\n", i);
            return -1;
        }
    }
    
    printf("✅ تمام بلاک‌ها پر شدند\n");
    return 0;
}

/**
 * حذف فایل دیسک قدیمی
 */
static void remove_old_disk(const char* disk_path) {
    if (access(disk_path, F_OK) == 0) {
        printf("⚠️  فایل موجود حذف می‌شود: %s\n", disk_path);
        unlink(disk_path);
    }
}

/**
 * تابع اصلی mkfs
 */
static int mkfs(const char* disk_path, int size_mb) {
    FILE* disk_file;
    int total_blocks = (size_mb * 1024 * 1024) / BLOCK_SIZE;
    
    printf("🔧 mkfs.deadbeef - فرمت‌کننده دیسک deadbeef\n");
    printf("================================================\n");
    printf("📁 مسیر دیسک: %s\n", disk_path);
    printf("💾 حجم: %d MB (%d بلاک 4KB)\n", size_mb, total_blocks);
    printf("================================================\n\n");
    
    // حذف فایل قدیمی
    remove_old_disk(disk_path);
    
    // ایجاد فایل جدید
    disk_file = fopen(disk_path, "w+b");
    if (disk_file == NULL) {
        perror("❌ خطا: نمی‌توان فایل دیسک را ایجاد کرد");
        return -1;
    }
    
    printf("📄 فایل دیسک ایجاد شد\n\n");
    
    // نوشتن metadata
    if (write_all_metadata(disk_file) != 0) {
        fclose(disk_file);
        return -1;
    }
    
    // پر کردن بقیه بلاک‌ها
    printf("\n");
    if (fill_remaining_blocks(disk_file, total_blocks) != 0) {
        fclose(disk_file);
        return -1;
    }
    
    // تکمیل
    if (fflush(disk_file) != 0) {
        perror("❌ خطا در fflush");
        fclose(disk_file);
        return -1;
    }
    
    fclose(disk_file);
    
    printf("\n✅ دیسک با موفقیت فرمت شد!\n");
    printf("================================================\n");
    printf("📊 خلاصه:\n");
    printf("   - Total blocks: %d\n", total_blocks);
    printf("   - Metadata blocks: %d (superblock + files + users + groups + bitmap)\n", DATA_START_BLOCK);
    printf("   - Data blocks: %d\n", total_blocks - DATA_START_BLOCK);
    printf("   - Block size: 4KB\n");
    printf("   - Magic: 0xDEADBEEF\n");
    printf("================================================\n");
    
    return 0;
}

int main(int argc, char* argv[]) {
    const char* disk_path;
    int size_mb = 128;  // اندازه پیش‌فرض: 128MB
    
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "استفاده: mkfs.deadbeef <disk_image> [size_in_mb]\n");
        fprintf(stderr, "مثال: mkfs.deadbeef filesys.db 128\n");
        return 1;
    }
    
    disk_path = argv[1];
    
    if (argc == 3) {
        size_mb = atoi(argv[2]);
        if (size_mb <= 0 || size_mb > 512) {
            fprintf(stderr, "❌ خطا: اندازه باید بین 1 تا 512 MB باشد\n");
            return 1;
        }
    }
    
    if (mkfs(disk_path, size_mb) != 0) {
        fprintf(stderr, "❌ خطا در فرمت کردن دیسک\n");
        return 1;
    }
    
    return 0;
}
