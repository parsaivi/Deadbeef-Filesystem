این اسکریپت در اصل یک «تست‌سوییت انتها‌به‌انتها (end-to-end)» برای فایل‌سیستم شماست که سه جزء را پشت‌سرهم چک می‌کند:

1) ابزار user-space ساخت دیسک (`mkfs.deadbeef`)  
2) ماژول کرنل فایل‌سیستم (`deadbeef_fs.ko`) و ثبت شدنش داخل VFS لینوکس  
3) درست کار کردن عملیات رایج فایل‌سیستم بعد از mount (ایجاد/خواندن/نوشتن/حذف/rename/stat/statfs/persistence)

در ادامه، خط به خط و فاز به فاز توضیح می‌دهم دقیقاً چه می‌کند و هر بخش چه چیزی از فایل‌سیستم را راستی‌آزمایی می‌کند.

---

## 0) سرآیند و تنظیمات اولیه

```bash
set -e
DISK="filesys.db"
MOUNT="/mnt/deadbeef"
MODULE="deadbeef_fs.ko"
PASS=0
FAIL=0
TOTAL=0
```

- `set -e`: اگر هر دستور (که خطایش هندل نشده) fail شود، اسکریپت کلّاً متوقف می‌شود. این باعث می‌شود تست‌ها “ساکت” خراب نشوند. (البته جاهایی با `|| true` عمداً خطا را نادیده می‌گیرد.)
- `DISK`: فایل ایمیج دیسک/پارتیشن مجازی شماست (اینجا `filesys.db`).
- `MOUNT`: مسیر mount شدن فایل‌سیستم داخل سیستم عامل.
- `MODULE`: فایل ماژول کرنل (LKM) که فایل‌سیستم را به کرنل معرفی می‌کند.
- شمارنده‌های PASS/FAIL/TOTAL برای گزارش نهایی.

توابع کمکی:
```bash
green()  { ... }   # چاپ PASS و افزایش شمارنده‌ها
red()    { ... }   # چاپ FAIL و افزایش شمارنده‌ها
header() { ... }   # چاپ تیتر هر فاز
```

سپس اطلاعات محیط را چاپ می‌کند (تاریخ، نسخه کرنل، معماری CPU). این برای تحویل‌گیرنده مهم است چون ماژول کرنل به نسخه/ABI کرنل حساس است.

---

## 1) Cleanup از اجرای قبلی

```bash
umount "$MOUNT" 2>/dev/null || true
rmmod deadbeef_fs 2>/dev/null || true
losetup -d /dev/loop0 2>/dev/null || true
```

هدف: اگر قبلاً mount مانده، ماژول load مانده، یا loop device متصل مانده، از قبل پاک‌سازی کند تا تست از یک وضعیت تمیز شروع شود.

- `umount`: اگر قبلاً روی `/mnt/deadbeef` mount بوده جدا می‌کند.
- `rmmod deadbeef_fs`: اگر ماژول در کرنل بوده unload می‌کند.
- `losetup -d /dev/loop0`: اگر `/dev/loop0` به فایل دیسک متصل بوده detach می‌کند.
- `|| true`: حتی اگر چیزی وجود نداشت و خطا داد، ادامه بده.

نکته: این اسکریپت **به صورت ثابت** از `/dev/loop0` استفاده می‌کند؛ اگر سیستم شما loop0 را جای دیگری استفاده کند ممکن است تداخل ایجاد شود. (این یک نکته برای ارائه/بهبود هم هست.)

---

## 2) Phase 1: ساخت و فرمت دیسک با mkfs.deadbeef

```bash
if [ ! -f mkfs.deadbeef ]; then
    make mkfs.deadbeef
fi
./mkfs.deadbeef "$DISK" 128 > /dev/null 2>&1
```

این فاز دو کار می‌کند:

### 2.1) ساخت ابزار mkfs (اگر وجود ندارد)
- اگر `mkfs.deadbeef` کامپایل نشده باشد با `make mkfs.deadbeef` می‌سازد.
- این ابزار user-space معمولاً سوپربلاک، ساختارهای متادیتا، بیت‌مپ‌ها، ریشه دایرکتوری و… را داخل فایل دیسک می‌نویسد.

### 2.2) فرمت کردن “دیسک”
- `./mkfs.deadbeef filesys.db 128`
  یعنی یک فایل 128 مگابایتی را به عنوان دیسک خام می‌سازد/فرمت می‌کند و ساختار فایل‌سیستم deadbeef را داخلش می‌چیند.
- خروجی را به `/dev/null` می‌فرستد که ترمینال تمیز باشد.

سپس چک می‌کند فایل `filesys.db` ساخته شده یا نه:
```bash
if [ -f "$DISK" ]; then
    green "Disk formatted ($(du -h $DISK | cut -f1))"
else
    red "Disk format failed"; exit 1
fi
```

پس این فاز در واقع صحت “ابزار mkfs و ساختار on-disk” را اولین‌بار تایید می‌کند.

---

## 3) Phase 2: کامپایل و load کردن ماژول کرنل (insmod)

```bash
if [ ! -f "$MODULE" ]; then
    make -f Makefile.kernel all
fi

insmod "$MODULE"
```

### 3.1) ساخت ماژول (اگر وجود ندارد)
- اگر `deadbeef_fs.ko` وجود نداشته باشد با Makefile مخصوص کرنل کامپایلش می‌کند.
- این یعنی شما باید headers کرنل/ابزار build را داشته باشید.

### 3.2) load کردن داخل کرنل
- `insmod deadbeef_fs.ko`: ماژول را داخل کرنل insert می‌کند.
- بعد با `lsmod | grep` چک می‌کند واقعاً load شده:

```bash
if lsmod | grep -q deadbeef_fs; then
    green "Module loaded: ..."
else
    red "Module load failed"
    dmesg | tail -5
    exit 1
fi
```

اگر fail شود، ۵ خط آخر `dmesg` را نشان می‌دهد (جایی که کرنل علت خطا را لاگ می‌کند؛ مثل unresolved symbols، mismatch نسخه کرنل، یا خطای init ماژول).

### 3.3) نگاه کوتاه به dmesg
```bash
if dmesg | tail -10 | grep -q "mounted successfully"; then
    echo "   dmesg: ..."
fi
```
این بخش کمی “غیر دقیق” است چون در فاز load هنوز mount انجام نشده؛ ولی اگر از اجرای قبلی چیزی در tail باشد ممکن است نشان بدهد. در خروجی شما هم “registered” چاپ شده که یعنی ماژول در init خودش فایل‌سیستم را register کرده است (مثلاً با `register_filesystem()`).

---

## 4) Phase 3: ساخت loop device و mount کردن فایل‌سیستم

اینجا تست از حالت “فایل image” به حالت “block device” می‌رود:

```bash
losetup /dev/loop0 "$DISK"
```

- `losetup`: فایل `filesys.db` را به عنوان یک دیسک بلاکی به `/dev/loop0` متصل می‌کند.
- از این به بعد کرنل با `/dev/loop0` مثل یک دیسک واقعی رفتار می‌کند (خواندن/نوشتن بلوکی).

سپس:
```bash
mkdir -p "$MOUNT"
mount -t deadbeef /dev/loop0 "$MOUNT"
```

- مسیر mount را می‌سازد.
- `mount -t deadbeef`: به VFS می‌گوید نوع فایل‌سیستم `deadbeef` است، پس کرنل باید driver مربوطه (ماژول شما) را برای mount فراخوانی کند.
- اگر mount موفق باشد، یعنی این بخش‌ها درست کار کرده‌اند:
  - فایل‌سیستم در کرنل register شده
  - تابع mount/superblock fill شما درست اجرا شده
  - سوپربلاک از دیسک خوانده شده/اعتبارسنجی شده
  - ریشه دایرکتوری ساخته شده و inodeهای اولیه درست‌اند

بعد با `mount | grep deadbeef` صحت mount را تایید می‌کند و optionهایی مثل `rw,relatime` را نشان می‌دهد.

---

## 5) Phase 4: عملیات فایل‌سیستمی (Functional Tests)

این فاز مهم‌ترین بخش ارائه است چون نشان می‌دهد فایل‌سیستم شما با syscallهای استاندارد لینوکس درست تعامل دارد.

### 5.1) `ls` روی ریشه
```bash
ls "$MOUNT"
```
یعنی lookup و readdir روی دایرکتوری ریشه درست کار می‌کند.

### 5.2) ساخت دایرکتوری تودرتو
```bash
mkdir "$MOUNT/dir1"
mkdir "$MOUNT/dir1/subdir"
```
این موارد را تست می‌کند:
- create inode برای directory
- لینک‌های `.` و `..` (اگر پیاده‌سازی دارید)
- آپدیت ساختار دایرکتوری والد (اضافه شدن entry جدید)
- تخصیص بلوک/متادیتا برای دایرکتوری‌ها

### 5.3) ایجاد فایل و نوشتن
```bash
echo "Hello..." > "$MOUNT/file1.txt"
```
تست مسیرهای:
- create (mknod/create)
- write (نوشتن داده داخل data blocks)
- آپدیت سایز فایل، زمان‌ها، متادیتا

### 5.4) خواندن و مقایسه محتوا
```bash
CONTENT=$(cat "$MOUNT/file1.txt")
```
تست read path و page cache/IO مسیر خواندن. سپس دقیقاً با رشته انتظار مقایسه می‌کند.

### 5.5) فایل داخل مسیر nested
```bash
echo "Nested..." > "$MOUNT/dir1/subdir/nested.txt"
cat ...
```
تست می‌کند که traversal مسیر چندسطحی (name lookup چند مرحله‌ای) درست کار می‌کند.

### 5.6) نوشتن فایل نسبتاً بزرگ
```bash
dd if=/dev/urandom bs=1024 count=100 | base64 > "$MOUNT/large.txt"
```

- `dd` حدود 100KB داده رندوم می‌سازد.
- `base64` حجم را بزرگ‌تر می‌کند (برای همین خروجی شما 138333 bytes شده).
- این تست مهم است چون:
  - چندین بلوک داده باید allocate شود
  - ممکن است از یک بلوک فراتر برود و logic بزرگ شدن فایل، indirectها/extentها/لیست بلوک‌ها… درگیر می‌شود (بسته به طراحی شما)
- بعد با `stat -c%s` اندازه فایل را می‌خواند و چک می‌کند از 100000 بایت بیشتر است.

### 5.7) `stat` گرفتن (metadata)
```bash
stat -c%a "$MOUNT/file1.txt"
```
اگر جواب بده یعنی getattr درست کار می‌کند (permission، mode، و احتمالاً inode attributes).

### 5.8) `chmod`
```bash
chmod 755 "$MOUNT/file1.txt"
stat -c%a ...
```
تست می‌کند set attribute روی inode انجام می‌شود و بعد از آن `stat` مقدار جدید را برمی‌گرداند.

### 5.9) rename داخل همان دایرکتوری
```bash
mv file1.txt renamed.txt
```
تست عملیات rename: حذف entry قدیمی + اضافه کردن entry جدید (اتمیک بودن و درست آپدیت شدن دایرکتوری).

### 5.10) جابجایی بین دایرکتوری‌ها
```bash
mv renamed.txt dir1/moved.txt
```
این سخت‌تر از rename ساده است چون هم دایرکتوری مبدا و هم مقصد تغییر می‌کنند.

### 5.11) لیست کردن محتویات dir1
```bash
COUNT=$(ls "$MOUNT/dir1" | wc -l)
```
هم readdir تست می‌شود هم اینکه بعد از عملیات‌های قبل واقعاً entryها در جای درست هستند. اسکریپت محتوا را هم چاپ می‌کند.

### 5.12) حذف فایل‌ها
```bash
rm moved.txt
rm large.txt
```
تست unlink:
- حذف entry از دایرکتوری
- کاهش refcount/links
- آزادسازی بلوک‌های داده/متادیتا (بسته به طراحی)

### 5.13) حذف دایرکتوری‌ها
```bash
rm nested.txt
rmdir subdir
rmdir dir1
```
تست rmdir: فقط وقتی directory خالی شد باید اجازه حذف بدهد.

### 5.14) اطمینان از خالی بودن ریشه
```bash
ls "$MOUNT" | wc -l
```
می‌خواهد مطمئن شود چیزی leak نشده و همه چیز پاک شده.

### 5.15) `df` (statfs)
```bash
df -h "$MOUNT"
```
این تست می‌کند فایل‌سیستم شما callback مربوط به statfs را پیاده کرده یا حداقل اطلاعات ظرفیت/فضای آزاد را به VFS می‌دهد. خروجی نمونه شما:
`128M ... 1%`  
یعنی size کلی 128MB را درست گزارش داده.

---

## 6) Phase 5: Persistence (ماندگاری داده بعد از unmount/remount)

```bash
echo "Persistence test data" > "$MOUNT/persist.txt"
sync
umount "$MOUNT"
mount -t deadbeef /dev/loop0 "$MOUNT"
cat persist.txt
```

اینجا هدف این است که ثابت کند فایل‌سیستم فقط در RAM نیست و واقعاً روی دیسک (image) می‌نویسد:

- فایل `persist.txt` ساخته و نوشته می‌شود.
- `sync`: به سیستم می‌گوید بافرها را flush کند تا داده‌ها واقعاً روی دیسک/loop device نوشته شوند.
- `umount`: باعث می‌شود عملیات finalization انجام شود (نوشتن سوپربلاک/متادیتاهای pending).
- `remount`: دوباره mount می‌کند.
- `cat`: اگر محتوا درست برگشت یعنی on-disk format + writeback + mount مجدد درست کار می‌کند.

این یکی از بهترین تست‌ها برای ارائه است چون تفاوت “فایل‌سیستم واقعی” با “فایل‌سیستم موقتی/صرفاً in-memory” را نشان می‌دهد.

---

## 7) Phase 6: Cleanup نهایی

```bash
umount "$MOUNT"
rmmod deadbeef_fs
losetup -d /dev/loop0
```

- فایل‌سیستم را جدا می‌کند (باید unmount callback درست کار کند؛ در dmesg شما هم `unmounted` دیده می‌شود)
- ماژول را unload می‌کند (باید referenceها آزاد شده باشند و kernel اجازه unload بدهد)
- loop device را detach می‌کند تا فایل `filesys.db` آزاد شود

---

## 8) Summary و گزارش dmesg

آخرش:
- تعداد تست‌های پاس/فیل را چاپ می‌کند.
- سایز فایل ماژول و نسخه کرنل را گزارش می‌دهد (برای مستندسازی).
- سپس:
```bash
dmesg | grep deadbeef_fs | tail -20
```
۲۰ پیام آخر کرنل مربوط به ماژول را نشان می‌دهد.

در خروجی شما این‌ها معنی‌دارند:
- `registered`: فایل‌سیستم داخل کرنل register شده.
- `mounted successfully (rw)` و `unmounted`: مسیر mount/unmount OK.
- `loaded v2 ... blocks used`: یعنی ماژول هنگام mount اطلاعاتی از وضعیت دیسک (تعداد فایل‌ها، تعداد بلوک‌های استفاده‌شده) را خوانده و گزارش کرده؛ این برای ارائه خیلی خوب است چون نشان می‌دهد سوپربلاک/متادیتا parse می‌شود.
- همچنین می‌بینید چند بار `loading v3.0` و `unloaded` آمده که احتمالاً به اجرای قبلی/cleanup مربوط است.

---

## جمع‌بندی ارائه‌ای (یک جمله برای هر فاز)
- **Phase 1**: ساخت image و ایجاد ساختار on-disk فایل‌سیستم با mkfs اختصاصی.  
- **Phase 2**: load ماژول و ثبت فایل‌سیستم داخل VFS کرنل.  
- **Phase 3**: تبدیل image به block device با loop و mount کردن با نوع `deadbeef`.  
- **Phase 4**: تست کامل syscallهای رایج (create/read/write/large write/chmod/stat/rename/move/unlink/rmdir/readdir/statfs).  
- **Phase 5**: تست ماندگاری داده بعد از unmount/remount (اثبات disk-backed بودن).  
- **Phase 6**: cleanup استاندارد (unmount, rmmod, detach loop) + گزارش dmesg برای دیباگ.
