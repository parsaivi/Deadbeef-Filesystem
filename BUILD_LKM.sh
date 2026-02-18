#!/bin/bash
#
# BUILD_LKM.sh - Build script for Deadbeef Filesystem Kernel Module
#
# Usage:
#   ./BUILD_LKM.sh              # Build everything
#   ./BUILD_LKM.sh --test       # Build and test
#   ./BUILD_LKM.sh --load       # Build and load module
#   ./BUILD_LKM.sh --mount      # Build, load, and mount
#   ./BUILD_LKM.sh --help       # Show help
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
KERNEL_VERSION=$(uname -r)
DISK_FILE="$SCRIPT_DIR/filesys.db"
MOUNT_POINT="/mnt/deadbeef"
COLOR_GREEN='\033[0;32m'
COLOR_RED='\033[0;31m'
COLOR_YELLOW='\033[1;33m'
COLOR_BLUE='\033[0;34m'
NC='\033[0m'

# Functions
print_header() {
    echo -e "${COLOR_BLUE}========================================${NC}"
    echo -e "${COLOR_BLUE}$1${NC}"
    echo -e "${COLOR_BLUE}========================================${NC}"
}

print_success() {
    echo -e "${COLOR_GREEN}✅ $1${NC}"
}

print_error() {
    echo -e "${COLOR_RED}❌ $1${NC}"
}

print_info() {
    echo -e "${COLOR_YELLOW}ℹ️  $1${NC}"
}

check_requirements() {
    print_header "Checking Requirements"

    # Check for kernel headers
    if [ ! -d "/lib/modules/$KERNEL_VERSION/build" ]; then
        print_error "Kernel headers not found for $KERNEL_VERSION"
        echo "Install with: sudo apt-get install linux-headers-$KERNEL_VERSION"
        exit 1
    fi
    print_success "Kernel headers found"

    # Check for gcc
    if ! command -v gcc &> /dev/null; then
        print_error "gcc not found"
        echo "Install with: sudo apt-get install build-essential"
        exit 1
    fi
    print_success "gcc found"

    # Check for make
    if ! command -v make &> /dev/null; then
        print_error "make not found"
        echo "Install with: sudo apt-get install build-essential"
        exit 1
    fi
    print_success "make found"
}

build_cli() {
    print_header "Building CLI"

    cd "$SCRIPT_DIR"
    make all

    if [ -f "myfs" ]; then
        print_success "CLI built successfully (myfs)"
    else
        print_error "CLI build failed"
        exit 1
    fi
}

build_mkfs() {
    print_header "Building mkfs.deadbeef"

    cd "$SCRIPT_DIR"
    make mkfs.deadbeef

    if [ -f "mkfs.deadbeef" ]; then
        print_success "mkfs.deadbeef built successfully"
    else
        print_error "mkfs.deadbeef build failed"
        exit 1
    fi
}

format_disk() {
    print_header "Formatting Disk"

    cd "$SCRIPT_DIR"

    if [ -f "$DISK_FILE" ]; then
        print_info "Removing existing filesys.db"
        rm -f "$DISK_FILE"
    fi

    print_info "Creating 128MB virtual disk..."
    ./mkfs.deadbeef filesys.db 128

    if [ -f "$DISK_FILE" ]; then
        SIZE=$(du -h "$DISK_FILE" | cut -f1)
        print_success "Disk formatted: $SIZE"
    else
        print_error "Disk format failed"
        exit 1
    fi
}

build_lkm() {
    print_header "Building Kernel Module"

    cd "$SCRIPT_DIR"

    # Clean
    print_info "Cleaning old build files..."
    make -f Makefile.kernel clean 2>/dev/null || true

    # Build
    print_info "Compiling kernel module for $KERNEL_VERSION..."
    make -f Makefile.kernel all

    if [ -f "deadbeef_fs.ko" ]; then
        SIZE=$(ls -lh deadbeef_fs.ko | awk '{print $5}')
        print_success "Kernel module built successfully ($SIZE)"
    else
        print_error "Kernel module build failed"
        exit 1
    fi
}

load_module() {
    print_header "Loading Kernel Module"

    if [ ! -f "$SCRIPT_DIR/deadbeef_fs.ko" ]; then
        print_error "deadbeef_fs.ko not found"
        exit 1
    fi

    print_info "Loading module (requires sudo)..."
    cd "$SCRIPT_DIR"
    sudo make -f Makefile.kernel load

    sleep 1

    if lsmod | grep -q deadbeef_fs; then
        print_success "Module loaded successfully"
        lsmod | grep deadbeef_fs
    else
        print_error "Module failed to load"
        echo "Check with: dmesg | tail -20"
        exit 1
    fi
}

mount_filesystem() {
    print_header "Mounting Filesystem"

    if [ ! -f "$DISK_FILE" ]; then
        print_error "Disk file not found: $DISK_FILE"
        exit 1
    fi

    if ! lsmod | grep -q deadbeef_fs; then
        print_error "Kernel module not loaded"
        echo "Run: ./BUILD_LKM.sh --load"
        exit 1
    fi

    print_info "Creating mount point: $MOUNT_POINT"
    sudo mkdir -p "$MOUNT_POINT"

    print_info "Mounting filesystem (requires sudo)..."
    sudo mount -t deadbeef "$DISK_FILE" "$MOUNT_POINT"

    sleep 1

    if mount | grep -q "type deadbeef"; then
        print_success "Filesystem mounted successfully"
        mount | grep deadbeef
        echo ""
        echo "Mount point: $MOUNT_POINT"
        df -h "$MOUNT_POINT"
    else
        print_error "Mount failed"
        echo "Check with: dmesg | tail -20"
        exit 1
    fi
}

test_filesystem() {
    print_header "Testing Filesystem"

    if ! mount | grep -q "type deadbeef"; then
        print_error "Filesystem not mounted"
        exit 1
    fi

    cd "$MOUNT_POINT"

    # Test 1: Create file
    print_info "Test 1: Creating file..."
    echo "Test content from kernel module" | sudo tee test.txt > /dev/null
    if sudo test -f test.txt; then
        print_success "File creation"
    else
        print_error "File creation failed"
        exit 1
    fi

    # Test 2: Read file
    print_info "Test 2: Reading file..."
    CONTENT=$(sudo cat test.txt)
    if [ "$CONTENT" = "Test content from kernel module" ]; then
        print_success "File read"
    else
        print_error "File read failed"
        exit 1
    fi

    # Test 3: Create directory
    print_info "Test 3: Creating directory..."
    sudo mkdir -p testdir
    if sudo test -d testdir; then
        print_success "Directory creation"
    else
        print_error "Directory creation failed"
        exit 1
    fi

    # Test 4: List
    print_info "Test 4: Listing files..."
    sudo ls -la "$MOUNT_POINT"
    print_success "Directory listing"

    # Cleanup
    print_info "Cleaning up test files..."
    sudo rm -f test.txt
    sudo rmdir testdir

    print_success "All tests passed!"
}

show_help() {
    cat << EOF
Deadbeef Filesystem Kernel Module - Build Script

Usage: $0 [OPTION]

Options:
    (no args)       Build CLI, mkfs, and LKM
    --test          Build everything and run tests
    --load          Build everything and load module into kernel
    --mount         Build, load, and mount filesystem
    --help          Show this help message

Examples:
    # Build everything
    ./BUILD_LKM.sh

    # Build and test (requires kernel module loaded)
    ./BUILD_LKM.sh --test

    # Build, load module, and mount
    ./BUILD_LKM.sh --mount

    # Manual workflow
    ./BUILD_LKM.sh
    sudo insmod deadbeef_fs.ko
    sudo mount -t deadbeef filesys.db /mnt/deadbeef
    ls /mnt/deadbeef
    sudo umount /mnt/deadbeef
    sudo rmmod deadbeef_fs

Environment:
    KERNEL_VERSION: $KERNEL_VERSION
    DISK_FILE: $DISK_FILE
    MOUNT_POINT: $MOUNT_POINT

EOF
}

# Main
main() {
    case "${1:-}" in
        --test)
            check_requirements
            build_cli
            build_mkfs
            format_disk
            build_lkm
            load_module
            mount_filesystem
            test_filesystem
            echo ""
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo -e "${COLOR_GREEN}✅ Build and test completed successfully!${NC}"
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo ""
            echo "To unmount and unload:"
            echo "  sudo umount $MOUNT_POINT"
            echo "  sudo rmmod deadbeef_fs"
            ;;
        --load)
            check_requirements
            build_cli
            build_mkfs
            format_disk
            build_lkm
            load_module
            echo ""
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo -e "${COLOR_GREEN}✅ Module built and loaded successfully!${NC}"
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo ""
            echo "To mount filesystem:"
            echo "  sudo mount -t deadbeef filesys.db /mnt/deadbeef"
            echo ""
            echo "To unload module:"
            echo "  sudo rmmod deadbeef_fs"
            ;;
        --mount)
            check_requirements
            build_cli
            build_mkfs
            format_disk
            build_lkm
            load_module
            mount_filesystem
            echo ""
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo -e "${COLOR_GREEN}✅ Filesystem mounted successfully!${NC}"
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo ""
            echo "Filesystem mounted at: $MOUNT_POINT"
            echo "Usage:"
            echo "  ls $MOUNT_POINT"
            echo "  echo 'test' > $MOUNT_POINT/file.txt"
            echo "  cat $MOUNT_POINT/file.txt"
            echo ""
            echo "To unmount and cleanup:"
            echo "  sudo umount $MOUNT_POINT"
            echo "  sudo rmmod deadbeef_fs"
            ;;
        --help)
            show_help
            ;;
        "")
            check_requirements
            build_cli
            build_mkfs
            format_disk
            build_lkm
            echo ""
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo -e "${COLOR_GREEN}✅ Build completed successfully!${NC}"
            echo -e "${COLOR_GREEN}========================================${NC}"
            echo ""
            echo "Next steps:"
            echo "  sudo insmod deadbeef_fs.ko"
            echo "  sudo mount -t deadbeef filesys.db /mnt/deadbeef"
            echo ""
            echo "Or use: ./BUILD_LKM.sh --mount"
            ;;
        *)
            print_error "Unknown option: $1"
            show_help
            exit 1
            ;;
    esac
}

main "$@"
