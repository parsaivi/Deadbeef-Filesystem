# گزارش تحویل پروژه ششم: سامانه مدیریت پرونده Deadbeef

## مقدمه

این پروژه شامل طراحی و پیاده‌سازی یک فایل‌سیستم سفارشی به نام **Deadbeef** است که در سه بخش مجزا توسعه یافته و در نهایت به صورت یک ماژول هسته لینوکس (LKM) به سیستم‌عامل متصل شده است.

---

## بخش اول: CLI تعاملی و پشتیبانی از پوشه‌ها

### اهداف
افزودن ساختار پوشه (dirent)، آدرس‌دهی سلسله‌مراتبی فایل‌ها، و پیاده‌سازی یک محیط خط فرمان تعاملی.

### پیاده‌سازی‌ها

| قابلیت | توضیح |
|--------|-------|
| ساختار `dirent` | پیاده‌سازی نوع فایل جدید برای نگهداری فایل‌های فرزند هر پوشه |
| دایرکتوری ریشه | مقداردهی اولیه root در آدرس ثابت |
| اشاره‌گر `cwd` | متغیر نگهدارنده پوشه فعلی کاربر |
| آدرس‌دهی مسیر | پشتیبانی از مسیر مطلق (`/home/user/file.txt`) و نسبی |
| مدیریت فضای آزاد | Bitmap-based freelist |
| سیستم دسترسی Unix | پیاده‌سازی `chmod`، `chown`، `chgrp` |
| مدیریت کاربران | دستورات `useradd`، `groupadd` |
| قفل فایل | پشتیبانی از قفل برای دسترسی همزمان |

### دستورات CLI پیاده‌سازی شده
`ls` · `mkdir` · `rmdir` · `cd` · `pwd` · `cp` · `mv` · `create` · `open` · `read` · `write` · `shrink` · `close` · `rm` · `stat`

---

## بخش دوم: ابزار mkfs.deadbeef

### هدف
ساخت ابزاری مستقل برای فرمت‌کردن یک disk image خام و آماده‌سازی آن برای استفاده توسط فایل‌سیستم Deadbeef.

### پیاده‌سازی‌ها

- فایل `mkfs.deadbeef.c` برای مقداردهی اولیه دیسک مجازی (پیش‌فرض ۱۲۸ مگابایت)
- نوشتن **SuperBlock** با Magic Number: `0xDEADBEEF`
- مقداردهی جدول FileEntry (حداکثر ۱۰۰ فایل)
- مقداردهی جداول User و Group (ساخت کاربر و گروه root)
- مقداردهی Bitmap برای ردیابی فضای آزاد

### چیدمان متادیتا روی دیسک

```
Offset 0        → SuperBlock (24 bytes)
Offset 24       → FileEntry Table
سپس             → User Table, Group Table
Block 10        → Bitmap
Block 11+       → Data Blocks
```

---

## بخش سوم: ماژول هسته لینوکس (LKM) و FUSE

### هدف
اتصال فایل‌سیستم به هسته لینوکس به گونه‌ای که بتوان آن را مانند یک درایو استاندارد mount کرد.

### ماژول هسته (`deadbeef_fs_module.c`)

پشتیبانی کامل خواندن/نوشتن با یکپارچه‌سازی در لایه VFS لینوکس.

#### Callbackهای VFS پیاده‌سازی شده

| تابع | عملکرد |
|------|--------|
| `init_fs_context` | مقداردهی اولیه context فایل‌سیستم |
| `get_tree` | دریافت درخت superblock |
| `fill_super` | راه‌اندازی ساختار superblock |
| `iget` | ساخت inode از FileEntry |
| `lookup` | جستجوی ورودی در دایرکتوری |
| `iterate_shared` | لیست کردن محتویات دایرکتوری |
| `read_file` / `write_file` | عملیات خواندن و نوشتن فایل |
| `setattr` | پشتیبانی از `chmod`، `chown`، `truncate` |
| `statfs` | ارائه آمار فایل‌سیستم |
| `evict_inode` | پاکسازی حافظه |

### پیاده‌سازی FUSE (`deadbeef_fuse.c`)

نسخه فضای کاربر (userspace) فایل‌سیستم برای تست ایمن‌تر در محیط ماشین مجازی، شامل عملیات `getattr`، `readdir`، `open`، `read`، `write` و غیره.

---

## فایل‌های تحویلی

### کد منبع

| فایل | توضیح |
|------|-------|
| `filesystem.c` / `filesystem.h` | منطق اصلی فایل‌سیستم (بیش از ۲۰۰۰ خط) |
| `cli.c` | پوسته تعاملی خط فرمان |
| `mkfs.deadbeef.c` | ابزار فرمت دیسک |
| `deadbeef_fs_module.c` | کد ماژول هسته لینوکس |
| `deadbeef_fuse.c` | پیاده‌سازی FUSE |

### ساخت و تست

| فایل | توضیح |
|------|-------|
| `Makefile` | سیستم ساخت CLI و mkfs |
| `Makefile.kernel` / `Kbuild` | سیستم ساخت ماژول هسته |
| `BUILD_LKM.sh` | اسکریپت خودکار ساخت و mount |
| `test_lkm.sh` | مجموعه تست‌های جامع LKM |

### مستندات

| فایل | توضیح |
|------|-------|
| `README.md` | راهنمای استفاده و نصب |
| `LKM_README.md` | راهنمای ماژول هسته |
| `MKFS_README.md` | راهنمای ابزار فرمت |

---

## چالش‌های فنی و راه‌حل‌ها

### ۱. عدم تطابق Alignment متادیتا
**مشکل:** ابزار `mkfs` از block-alignment استفاده می‌کرد در حالی که منطق اصلی از offsetهای متوالی استفاده می‌کرد.
**راه‌حل:** هر دو بخش به فرمت متوالی (Sequential) از offset صفر یکسان‌سازی شدند.

### ۲. همپوشانی Bitmap
**مشکل:** متادیتا با Bitmap همپوشانی داشت.
**راه‌حل:** تعداد `METADATA_BLOCKS` به ۱۰ افزایش یافت و `BITMAP_BLOCK` به بلاک ۱۰ منتقل شد.

### ۳. حل مسیر در بررسی دسترسی
**مشکل:** تابع `fs_check_permission` به جای حل مسیر کامل، تطبیق نام ساده انجام می‌داد.
**راه‌حل:** منطق تابع به حل مسیر (path resolution) صحیح اصلاح شد تا دسترسی به فایل‌ها در زیرپوشه‌ها ممکن شود.

### ۴. ماندگاری داده
**تأیید:** داده‌ها پس از عملیات `umount` و `remount` مجدد حفظ می‌شوند.

---

## قابلیت‌های امتیازی پیاده‌سازی شده

- ✅ استفاده چندکاربره با قفل‌ها (File Locking)
- ✅ سیستم دسترسی و مالکیت لینوکس (`chmod`، `chown`، `chgrp`)

---

## نحوه اجرا

```bash
apt install linux-headers-$(uname -r) build-essential

# ساخت CLI و mkfs
cd File-System
make

# ساخت دیسک مجازی
./mkfs.deadbeef filesys.db

# Loop device
sudo losetup /dev/loop0 filesys.db


# لود ماژول
make -f Makefile.kernel all
sudo insmod deadbeef_fs.ko

# مانت
sudo mkdir -p /mnt/deadbeef
sudo mount -t deadbeef /dev/loop0 /mnt/deadbeef

# تست عملیات‌ها
ls -la /mnt/deadbeef
sudo mkdir /mnt/deadbeef/testdir
echo "Hello LKM!" | sudo tee /mnt/deadbeef/testdir/test.txt
cat /mnt/deadbeef/testdir/test.txt
sudo chmod 755 /mnt/deadbeef/testdir/test.txt
sudo mv /mnt/deadbeef/testdir/test.txt /mnt/deadbeef/moved.txt
sudo rm /mnt/deadbeef/moved.txt
sudo rmdir /mnt/deadbeef/testdir

# پایان
sudo umount /mnt/deadbeef
sudo rmmod deadbeef_fs
sudo losetup -d /dev/loop0

```

## اجرای ساده:
```bash
./test_lkm
```




---

## نتیجه‌گیری

پروژه سامانه مدیریت پرونده Deadbeef در هر سه بخش با موفقیت پیاده‌سازی و تست شده است. فایل‌سیستم از سطح CLI تا ماژول هسته لینوکس توسعه یافته و قابلیت mount شدن به عنوان یک فایل‌سیستم استاندارد در لینوکس را دارد.
