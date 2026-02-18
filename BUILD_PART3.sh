#!/bin/bash

# BUILD_PART3.sh - بخش سوم: ساخت و اجرای FUSE Handler
# این اسکریپت باید درون QEMU VM اجرا شود

set -e

echo "🔧 بخش سوم: ساخت FUSE Handler"
echo "=============================="
echo ""

# ۱. بررسی libfuse
echo "📦 بررسی وابستگی‌ها..."
if ! pkg-config --exists fuse; then
    echo "❌ libfuse-dev نصب نیست"
    echo "💡 نصب کنید با:"
    echo "   sudo apt-get update"
    echo "   sudo apt-get install -y libfuse-dev build-essential"
    exit 1
fi
echo "✅ libfuse-dev نصب است"

# ۲. تمیز‌سازی
echo ""
echo "🧹 تمیز‌سازی..."
make clean

# ۳. کامپایل mkfs.deadbeef
echo ""
echo "🔨 کامپایل mkfs.deadbeef..."
make mkfs.deadbeef

# ۴. کامپایل FUSE handler
echo ""
echo "🔨 کامپایل deadbeef_fuse..."
make deadbeef_fuse

# ۵. فرمت کردن دیسک
echo ""
echo "💾 فرمت کردن دیسک..."
./mkfs.deadbeef filesys.db 128

# ۶. ایجاد mount point
echo ""
echo "📁 ایجاد mount point..."
mkdir -p /tmp/deadbeef_mount

# ۷ اجرای FUSE
echo ""
echo "🚀 اجرای FUSE Handler..."
echo "=============================="
echo "✅ FUSE ready at: /tmp/deadbeef_mount"
echo ""
echo "📝 برای تست در ترمینال دیگر:"
echo "   ls /tmp/deadbeef_mount"
echo "   mkdir /tmp/deadbeef_mount/test"
echo "   echo 'Hello' > /tmp/deadbeef_mount/test.txt"
echo "   cat /tmp/deadbeef_mount/test.txt"
echo ""
echo "برای unmount:"
echo "   fusermount -u /tmp/deadbeef_mount"
echo "=============================="
echo ""

./deadbeef_fuse /tmp/deadbeef_mount
