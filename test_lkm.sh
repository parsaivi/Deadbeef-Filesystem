#!/bin/bash
# ============================================================
#  تست جامع ماژول هسته فایل‌سیستم deadbeef
#  اجرا: sudo bash test_lkm.sh
# ============================================================

set -e
DISK="filesys.db"
MOUNT="/mnt/deadbeef"
MODULE="deadbeef_fs.ko"
PASS=0
FAIL=0
TOTAL=0

green()  { echo -e "\e[32m✅ PASS: $1\e[0m"; PASS=$((PASS+1)); TOTAL=$((TOTAL+1)); }
red()    { echo -e "\e[31m❌ FAIL: $1\e[0m"; FAIL=$((FAIL+1)); TOTAL=$((TOTAL+1)); }
header() { echo -e "\n\e[1;34m══════ $1 ══════\e[0m"; }

echo "╔═══════════════════════════════════════════════════╗"
echo "║   Deadbeef Filesystem - Kernel Module Test Suite  ║"
echo "╚═══════════════════════════════════════════════════╝"
echo ""
echo "Date:   $(date)"
echo "Kernel: $(uname -r)"
echo "Arch:   $(uname -m)"
echo ""

# ── Cleanup from previous runs ──
umount "$MOUNT" 2>/dev/null || true
rmmod deadbeef_fs 2>/dev/null || true
losetup -d /dev/loop0 2>/dev/null || true

# ── Phase 1: Build & Format ──
header "Phase 1: mkfs.deadbeef"

if [ ! -f mkfs.deadbeef ]; then
    echo "Compiling mkfs.deadbeef..."
    make mkfs.deadbeef
fi

./mkfs.deadbeef "$DISK" 128 > /dev/null 2>&1
if [ -f "$DISK" ]; then
    green "Disk formatted ($(du -h $DISK | cut -f1))"
else
    red "Disk format failed"
    exit 1
fi

# ── Phase 2: Module Load ──
header "Phase 2: insmod"

if [ ! -f "$MODULE" ]; then
    echo "Compiling kernel module..."
    make -f Makefile.kernel all
fi

insmod "$MODULE" 2>/dev/null
if lsmod | grep -q deadbeef_fs; then
    green "Module loaded: $(lsmod | grep deadbeef_fs | awk '{print $1, $2}')"
else
    red "Module load failed"
    dmesg | tail -5
    exit 1
fi

# Check dmesg
if dmesg | tail -10 | grep -q "mounted successfully"; then
    echo "   dmesg: $(dmesg | tail -10 | grep deadbeef_fs | tail -1)"
fi

# ── Phase 3: Mount ──
header "Phase 3: mount"

losetup /dev/loop0 "$DISK"
green "Loop device: /dev/loop0 -> $DISK"

mkdir -p "$MOUNT"
mount -t deadbeef /dev/loop0 "$MOUNT"
if mount | grep -q deadbeef; then
    green "Mounted at $MOUNT"
    echo "   $(mount | grep deadbeef)"
else
    red "Mount failed"
    dmesg | tail -5
    exit 1
fi

# ── Phase 4: Filesystem Operations ──
header "Phase 4: File Operations"

# 4.1 ls root
ls "$MOUNT" > /dev/null 2>&1 && green "ls (root directory)" || red "ls"

# 4.2 mkdir
mkdir "$MOUNT/dir1" 2>/dev/null && green "mkdir dir1" || red "mkdir dir1"
mkdir "$MOUNT/dir1/subdir" 2>/dev/null && green "mkdir dir1/subdir (nested)" || red "mkdir nested"

# 4.3 create + write
echo "Hello from deadbeef LKM!" > "$MOUNT/file1.txt" 2>/dev/null
if [ -f "$MOUNT/file1.txt" ]; then
    green "create + write file1.txt"
else
    red "create file1.txt"
fi

# 4.4 read
CONTENT=$(cat "$MOUNT/file1.txt" 2>/dev/null)
if [ "$CONTENT" = "Hello from deadbeef LKM!" ]; then
    green "read file1.txt = \"$CONTENT\""
else
    red "read file1.txt (got: '$CONTENT')"
fi

# 4.5 write inside subdir
echo "Nested file content" > "$MOUNT/dir1/subdir/nested.txt" 2>/dev/null
NESTED=$(cat "$MOUNT/dir1/subdir/nested.txt" 2>/dev/null)
if [ "$NESTED" = "Nested file content" ]; then
    green "write+read nested file in dir1/subdir/"
else
    red "nested file (got: '$NESTED')"
fi

# 4.6 large write
dd if=/dev/urandom bs=1024 count=100 2>/dev/null | base64 > "$MOUNT/large.txt" 2>/dev/null
SIZE=$(stat -c%s "$MOUNT/large.txt" 2>/dev/null || echo 0)
if [ "$SIZE" -gt 100000 ]; then
    green "large file write ($SIZE bytes)"
else
    red "large file write (size=$SIZE)"
fi

# 4.7 stat
PERMS=$(stat -c%a "$MOUNT/file1.txt" 2>/dev/null)
if [ -n "$PERMS" ]; then
    green "stat file1.txt (perms=$PERMS)"
else
    red "stat"
fi

# 4.8 chmod
chmod 755 "$MOUNT/file1.txt" 2>/dev/null
NEW_PERMS=$(stat -c%a "$MOUNT/file1.txt" 2>/dev/null)
if [ "$NEW_PERMS" = "755" ]; then
    green "chmod 755 file1.txt"
else
    red "chmod (got $NEW_PERMS)"
fi

# 4.9 rename/mv
mv "$MOUNT/file1.txt" "$MOUNT/renamed.txt" 2>/dev/null
if [ -f "$MOUNT/renamed.txt" ] && [ ! -f "$MOUNT/file1.txt" ]; then
    green "mv file1.txt -> renamed.txt"
else
    red "mv/rename"
fi

# 4.10 mv across dirs
mv "$MOUNT/renamed.txt" "$MOUNT/dir1/moved.txt" 2>/dev/null
if [ -f "$MOUNT/dir1/moved.txt" ]; then
    green "mv across directories"
else
    red "mv across directories"
fi

# 4.11 ls directory with content
COUNT=$(ls "$MOUNT/dir1" 2>/dev/null | wc -l)
if [ "$COUNT" -ge 1 ]; then
    green "ls dir1 ($COUNT items)"
    echo "   Contents: $(ls $MOUNT/dir1 2>/dev/null | tr '\n' ' ')"
else
    red "ls dir1"
fi

# 4.12 rm
rm "$MOUNT/dir1/moved.txt" 2>/dev/null && green "rm dir1/moved.txt" || red "rm"
rm "$MOUNT/large.txt" 2>/dev/null && green "rm large.txt" || red "rm large"

# 4.13 rmdir
rm "$MOUNT/dir1/subdir/nested.txt" 2>/dev/null
rmdir "$MOUNT/dir1/subdir" 2>/dev/null && green "rmdir dir1/subdir" || red "rmdir subdir"
rmdir "$MOUNT/dir1" 2>/dev/null && green "rmdir dir1" || red "rmdir dir1"

# 4.14 verify empty
COUNT=$(ls "$MOUNT" 2>/dev/null | wc -l)
if [ "$COUNT" -eq 0 ]; then
    green "root directory empty after cleanup"
else
    red "root not empty ($COUNT items remain)"
fi

# 4.15 df/statfs
DF_OUT=$(df -h "$MOUNT" 2>/dev/null | tail -1)
if [ -n "$DF_OUT" ]; then
    green "df (statfs)"
    echo "   $DF_OUT"
else
    red "df/statfs"
fi

# ── Phase 5: Persistence ──
header "Phase 5: Persistence Test"

echo "Persistence test data" > "$MOUNT/persist.txt"
sync

umount "$MOUNT"
green "umount (1st)"

mount -t deadbeef /dev/loop0 "$MOUNT"
green "remount"

PERSIST=$(cat "$MOUNT/persist.txt" 2>/dev/null)
if [ "$PERSIST" = "Persistence test data" ]; then
    green "Data persisted after remount: \"$PERSIST\""
else
    red "Persistence failed (got: '$PERSIST')"
fi

rm "$MOUNT/persist.txt" 2>/dev/null

# ── Phase 6: Cleanup ──
header "Phase 6: Cleanup"

umount "$MOUNT" 2>/dev/null && green "umount" || red "umount"
rmmod deadbeef_fs 2>/dev/null && green "rmmod" || red "rmmod"
losetup -d /dev/loop0 2>/dev/null && green "losetup -d" || red "losetup -d"

# ── Summary ──
echo ""
echo "╔═══════════════════════════════════════════════════╗"
echo "║                  TEST RESULTS                     ║"
echo "╠═══════════════════════════════════════════════════╣"
printf "║  Passed: %-3d                                     ║\n" $PASS
printf "║  Failed: %-3d                                     ║\n" $FAIL
printf "║  Total:  %-3d                                     ║\n" $TOTAL
echo "╠═══════════════════════════════════════════════════╣"
if [ $FAIL -eq 0 ]; then
    echo "║  Status: ✅ ALL TESTS PASSED                      ║"
else
    echo "║  Status: ❌ SOME TESTS FAILED                     ║"
fi
echo "╚═══════════════════════════════════════════════════╝"
echo ""
echo "Kernel module info:"
echo "  File: $MODULE ($(du -h $MODULE 2>/dev/null | cut -f1))"
echo "  Kernel: $(uname -r)"
echo "  Date: $(date)"

# dmesg log
echo ""
echo "══════ dmesg (deadbeef_fs entries) ══════"
dmesg | grep deadbeef_fs | tail -20
