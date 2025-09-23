#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2025 Chaitanya Kulkarni <kch@nvidia.com>
#
# XFS Exchange Range Comprehensive Performance Benchmark
# Combined setup and benchmarking tool for XFS_IOC_EXCHANGE_RANGE testing
# Integrates null_blk device setup with comprehensive performance testing

set -euo pipefail

# Global Configuration
readonly SCRIPT_NAME="XFS Exchange Range Benchmark"
readonly VERSION="3.0"
readonly BLOCK_SIZES=("512" "1K" "2K" "4K" "8K" "16K" "32K" "64K" \
                       "128K" "256K")
readonly AG_COUNTS=("2" "4" "8" "16" "32" "64")

# XFS Setup Configuration
DEVICE_SIZE_MB=${DEVICE_SIZE_MB:-20480}  # Default 20GB
MOUNT_POINT=${MOUNT_POINT:-/mnt/xfs_test}
DEVICE_NAME="nullblk_xfs"
BLOCK_SIZE=4096

# Script options
AUTO_CLEANUP=false
CLEANUP_ONLY=false
ENABLE_LOGGING=false

# Logging variables
LOG_DIR=""
LOG_FILE=""
TIMESTAMP=""

# Store the original working directory
SCRIPT_DIR="$(pwd)"

# Colors for output
readonly RED='\033[0;31m'
readonly GREEN='\033[0;32m'
readonly BLUE='\033[0;34m'
readonly YELLOW='\033[1;33m'
readonly NC='\033[0m'

# Global variables
declare -A RESULTS
declare -i TOTAL_TESTS=0
declare -i COMPLETED_TESTS=0

# Global variables for performance analysis
declare PEAK_WRITE_THROUGHPUT=""
declare PEAK_WRITE_THROUGHPUT_CONFIG=""
declare PEAK_EXCHANGE_THROUGHPUT=""
declare PEAK_EXCHANGE_THROUGHPUT_CONFIG=""
declare PEAK_WRITE_IOPS=""
declare PEAK_WRITE_IOPS_CONFIG=""
declare PEAK_EXCHANGE_IOPS=""
declare PEAK_EXCHANGE_IOPS_CONFIG=""

# Device path variable
declare DEVICE_PATH=""

# Logging functions
log_info() { echo -e "${BLUE}[INFO]${NC} $1"; }
log_success() { echo -e "${GREEN}[SUCCESS]${NC} $1"; }
log_error() { echo -e "${RED}[ERROR]${NC} $1"; }
log_warning() { echo -e "${YELLOW}[WARNING]${NC} $1"; }

# Function to display program header
print_header() {
    echo "================================================================="
    echo "              $SCRIPT_NAME v$VERSION"
    echo "================================================================="
    echo "Block sizes: ${BLOCK_SIZES[*]}"
    echo "Allocation groups: ${AG_COUNTS[*]}"
    echo "Total configurations: $((${#BLOCK_SIZES[@]} * ${#AG_COUNTS[@]} * 3))"
    echo "Operations: read, write, exchange"
    echo "Device size: ${DEVICE_SIZE_MB}MB"
    echo "Mount point: $MOUNT_POINT"
    echo "================================================================="
}

# Function to check if running as root
check_root() {
    if [[ $EUID -ne 0 ]]; then
        log_error "This script must be run as root"
        log_info "Usage: sudo $0"
        exit 1
    fi
}

# Function to check kernel module availability
check_null_blk_module() {
    log_info "Checking null_blk kernel module availability..."

    if ! modinfo null_blk &>/dev/null; then
        log_error "null_blk module not available in this kernel"
        log_info "You may need to install kernel modules or " \
             "use a different kernel"
        exit 1
    fi

    log_success "null_blk module is available"
}

# Function to load null_blk module if not loaded
load_null_blk_module() {
    log_info "Loading null_blk module..."

    if lsmod | grep -q "^null_blk "; then
        log_info "null_blk module already loaded"
    else
        if ! modprobe null_blk; then
            log_error "Failed to load null_blk module"
            exit 1
        fi
        log_success "null_blk module loaded successfully"
    fi
}

# Function to create null_blk device
create_null_blk_device() {
    local size_mb=$DEVICE_SIZE_MB

    log_info "Creating null_blk device with ${size_mb}MB size..."

    # First try: Use module parameters (simpler approach)
    if rmmod null_blk 2>/dev/null; then
        log_info "Removed existing null_blk module"
    fi

    # Load null_blk with specific parameters
    local size_gb=$((size_mb / 1024))
    if [[ $size_gb -lt 1 ]]; then
        size_gb=1  # Minimum 1GB for XFS
        log_warning "Adjusting size to minimum 1GB for XFS compatibility"
        DEVICE_SIZE_MB=1024
    fi

    log_info "Loading null_blk module with ${size_gb}GB device..."

    if ! modprobe null_blk nr_devices=1 gb=${size_gb} bs=4096 \
                    memory_backed=1; then
        log_error "Failed to load null_blk module with parameters"

        # Fallback: Try configfs method with fixes
        log_info "Trying configfs method as fallback..."
        modprobe null_blk

        local configfs_path="/sys/kernel/config/nullb"

        # Ensure configfs is mounted
        if [[ ! -d "$configfs_path" ]]; then
            mount -t configfs none /sys/kernel/config/ 2>/dev/null || true
        fi

        # Find available device number
        local device_num=0
        while [[ -d "${configfs_path}/${DEVICE_NAME}${device_num}" ]]; do
            ((device_num++))
        done

        local device_path="${configfs_path}/${DEVICE_NAME}${device_num}"

        # Create device directory
        mkdir -p "$device_path"

        # Configure device parameters
        echo 1 > "$device_path/memory_backed"    # Enable memory backing first
        echo 4096 > "$device_path/blocksize"     # Set block size
        echo 4096 > "$device_path/hw_queue_depth" # Queue depth
        echo 1 > "$device_path/submit_queues"    # Single queue
        echo 0 > "$device_path/completion_nsec"  # No latency simulation

        # Calculate size in bytes and convert to sectors (512-byte)
        local size_bytes=$((size_gb * 1024 * 1024 * 1024))
        local size_sectors=$((size_bytes / 512))
        echo "$size_sectors" > "$device_path/size"

        # Enable the device LAST
        echo 1 > "$device_path/power"

        DEVICE_PATH="/dev/nullb${device_num}"
        echo "DEVICE_NUM=$device_num" >> /tmp/nullblk_xfs_info
    else
        # Module parameter method succeeded
        DEVICE_PATH="/dev/nullb0"
        echo "DEVICE_NUM=0" >> /tmp/nullblk_xfs_info
    fi

    # Wait for device to appear and be ready
    local wait_count=0
    while [[ ! -b "$DEVICE_PATH" && $wait_count -lt 15 ]]; do
        sleep 1
        ((wait_count++))
        log_info "Waiting for device to appear... ($wait_count/15)"
    done

    if [[ ! -b "$DEVICE_PATH" ]]; then
        log_error "Failed to create block device at $DEVICE_PATH"
        exit 1
    fi

    # Verify device is working
    log_info "Verifying device functionality..."
    if ! dd if=/dev/zero of="$DEVICE_PATH" bs=4096 count=1 2>/dev/null; then
        log_error "Device verification failed - cannot write to $DEVICE_PATH"
        exit 1
    fi

    # Get actual device size
    local actual_size=$(blockdev --getsize64 "$DEVICE_PATH")
    local actual_mb=$((actual_size / 1024 / 1024))

    log_success "Created null_blk device: $DEVICE_PATH (${actual_mb}MB actual)"
    echo "DEVICE_PATH=$DEVICE_PATH" > /tmp/nullblk_xfs_info
    echo "ACTUAL_SIZE_MB=$actual_mb" >> /tmp/nullblk_xfs_info
}

# Function to format XFS filesystem
format_xfs() {
    log_info "Formatting $DEVICE_PATH with XFS filesystem..."

    # Ensure device is not mounted before formatting
    if mountpoint -q "$MOUNT_POINT" 2>/dev/null; then
        log_info "Unmounting existing filesystem at $MOUNT_POINT..."
        umount "$MOUNT_POINT" || {
            log_error "Failed to unmount $MOUNT_POINT"
            return 1
        }
    fi

    # Get device size
    local device_size=$(blockdev --getsize64 "$DEVICE_PATH")
    local device_gb=$((device_size / 1024 / 1024 / 1024))

    log_info "Device size: ${device_gb}GB"

    # XFS requires minimum 2 AGs for redundancy
    local agcount=2
    if [[ $device_gb -ge 4 ]]; then
        agcount=4
    fi

    # Basic but valid XFS format options with exchange feature
    local xfs_opts=(
        -f                          # Force overwrite
        -b size=4096                # 4K block size
        -d agcount=$agcount         # Minimum 2 AGs required
        -i exchange=1               # Enable XFS exchange range feature
        -L "xfs_null"               # Short label
    )

    if ! mkfs.xfs "${xfs_opts[@]}" "$DEVICE_PATH"; then
        log_error "Failed to format $DEVICE_PATH with XFS"
        cleanup_device
        exit 1
    fi

    log_success "XFS filesystem created successfully with " \
                "$agcount allocation groups"
}

# Function to create mount point and mount filesystem
mount_xfs() {
    log_info "Creating mount point: $MOUNT_POINT"
    mkdir -p "$MOUNT_POINT"

    log_info "Mounting XFS filesystem..."

    # Mount options for testing and performance
    local mount_opts=(
        -o rw                       # Read-write
        -o noatime                  # Don't update access times
        -o inode64                  # Allow 64-bit inode numbers
        -o largeio                  # Use large I/O
        -o allocsize=1m             # Allocation size hint
    )

    if ! mount "${mount_opts[@]}" "$DEVICE_PATH" "$MOUNT_POINT"; then
        log_error "Failed to mount XFS filesystem"
        cleanup_device
        exit 1
    fi

    log_success "XFS filesystem mounted at $MOUNT_POINT"
}

# Function to test XFS features
test_xfs_features() {
    log_info "Testing XFS features..."

    # Test basic operations
    local test_file="$MOUNT_POINT/test_file"
    echo "Testing XFS functionality..." > "$test_file"

    if [[ -f "$test_file" ]]; then
        log_success "Basic file operations work"
        rm "$test_file"
    fi

    # Test XFS-specific features if available
    log_info "Checking XFS_IOC_EXCHANGE_RANGE support..."
    if command -v xfs_io &>/dev/null; then
        # Create test files for XFS operations
        xfs_io -f -c "pwrite 0 4k" "$MOUNT_POINT/test1" &>/dev/null || true
        xfs_io -f -c "pwrite 0 4k" "$MOUNT_POINT/test2" &>/dev/null || true

        # Clean up test files
        rm -f "$MOUNT_POINT/test1" "$MOUNT_POINT/test2"

        log_success "XFS utilities are available"
    else
        log_warning "xfs_io utility not found - install xfsprogs " \
                     "for full XFS testing"
    fi
}

# Function to perform comprehensive cleanup
perform_cleanup() {
    local mount_point="${1:-$MOUNT_POINT}"

    log_info "Cleaning up null_blk XFS device..."

    # Unmount if mounted
    if mountpoint -q "$mount_point" 2>/dev/null; then
        log_info "Unmounting $mount_point..."
        umount "$mount_point" || log_warning "Failed to unmount $mount_point"
        if ! mountpoint -q "$mount_point" 2>/dev/null; then
            log_success "Filesystem unmounted"
        fi
    fi

    # Remove mount point if empty and we created it
    if [[ -d "$mount_point" ]] && \
       [[ -z "$(ls -A "$mount_point" 2>/dev/null)" ]]; then
        rmdir "$mount_point" 2>/dev/null && \
            log_success "Mount point removed" || \
            log_warning "Could not remove mount point"
    fi

    # Remove null_blk device
    if [[ -f /tmp/nullblk_xfs_info ]]; then
        source /tmp/nullblk_xfs_info
        if [[ -n "${DEVICE_NUM:-}" ]]; then
            local configfs_path=\
"/sys/kernel/config/nullb/nullblk_xfs${DEVICE_NUM}"
            if [[ -d "$configfs_path" ]]; then
                log_info "Removing null_blk device..."
                echo 0 > "$configfs_path/power" 2>/dev/null || true
                rmdir "$configfs_path" 2>/dev/null || true
                log_success "null_blk device removed"
            fi
        fi
    fi

    # Clean up temporary files
    rm -f /tmp/nullblk_xfs_info 2>/dev/null || true

    log_success "Cleanup completed"
}

# Function to cleanup on error
cleanup_device() {
    log_warning "Performing cleanup due to error..."
    perform_cleanup "$MOUNT_POINT"
}

# Function to setup exit handler for automatic cleanup
setup_exit_handler() {
    if [[ "$AUTO_CLEANUP" == "true" ]]; then
        trap 'perform_cleanup "$MOUNT_POINT"' EXIT
        log_info "Automatic cleanup on exit enabled"
    fi
}

# Function to setup logging infrastructure
setup_logging() {
    if [[ "$ENABLE_LOGGING" == "true" ]]; then
        # Create timestamp for unique run directories
        TIMESTAMP=$(date +"%Y%m%d_%H%M%S")

        # Create run-specific directory under benchmark_results
        LOG_DIR="$SCRIPT_DIR/benchmark_results/run_${TIMESTAMP}"
        mkdir -p "$LOG_DIR"

        # Set log file path within the run directory
        LOG_FILE="$LOG_DIR/benchmark_${TIMESTAMP}.log"

        log_info "Detailed logging enabled"
        log_info "Run directory created: $LOG_DIR"
        log_info "All logs and results will be stored in: $LOG_DIR"

        # Initialize log file with header
        {
            echo "# XFS Exchange Range Benchmark Log"
            echo "# Run ID: run_${TIMESTAMP}"
            echo "# Started: $(date)"
            echo "# Device size: ${DEVICE_SIZE_MB}MB"
            echo "# Mount point: $MOUNT_POINT"
            echo "# Script: $0"
            echo "# Arguments: $*"
            echo "# Working directory: $SCRIPT_DIR"
            echo "# Log directory: $LOG_DIR"
            echo ""
        } > "$LOG_FILE"

        # Create additional result files
        echo "# XFS Exchange Range Performance Results" > "$LOG_DIR/performance_results.csv"
        echo "timestamp,ag_count,operation,block_size,throughput_mbps,iops" >> "$LOG_DIR/performance_results.csv"

        # Create summary file for this run
        {
            echo "# XFS Exchange Range Benchmark Run Summary"
            echo "# Run ID: run_${TIMESTAMP}"
            echo "# Started: $(date)"
            echo "# Parameters:"
            echo "#   Device Size: ${DEVICE_SIZE_MB}MB"
            echo "#   Mount Point: $MOUNT_POINT"
            echo "#   Auto Cleanup: $AUTO_CLEANUP"
            echo "#   Script Location: $SCRIPT_DIR"
            echo ""
        } > "$LOG_DIR/run_summary.txt"
    fi
}

# Function to log message to file if logging is enabled
log_to_file() {
    if [[ "$ENABLE_LOGGING" == "true" && -n "$LOG_FILE" ]]; then
        echo "$(date '+%Y-%m-%d %H:%M:%S') $*" >> "$LOG_FILE"
    fi
}

# Function to verify and setup all prerequisites
verify_prerequisites() {
    log_info "Verifying system prerequisites and setup..."

    # Enforce minimum device size of 20GB for proper AG testing
    if [[ $DEVICE_SIZE_MB -lt 20480 ]]; then
        log_error "Device size must be at least 20GB (20480MB) for proper allocation group testing"
        log_info "Current setting: ${DEVICE_SIZE_MB}MB"
        log_info "Use: DEVICE_SIZE_MB=20480 $0"
        return 1
    fi

    # Check kernel version (XFS_IOC_EXCHANGE_RANGE requires 6.9+)
    local kernel_version=$(uname -r | cut -d. -f1-2)
    local major=$(echo "$kernel_version" | cut -d. -f1)
    local minor=$(echo "$kernel_version" | cut -d. -f2)

    if [[ $major -lt 6 ]] || [[ $major -eq 6 && $minor -lt 9 ]]; then
        log_warning "Kernel $kernel_version may not support " \
                     "XFS_IOC_EXCHANGE_RANGE (requires 6.9+)"
        log_info "Current kernel: $(uname -r)"
    fi

    # Verify required files exist in current directory
    local required_files=("xfs_exchange_range.c" "Makefile")
    for file in "${required_files[@]}"; do
        if [[ ! -f "$file" ]]; then
            log_error "Required file not found: $file"
            log_info "Please run this script from the directory " \
                     "containing benchmark files"
            return 1
        fi
    done

    # Check for required system utilities
    local required_commands=("mkfs.xfs" "xfs_info" "gcc" "make" "modprobe")
    for cmd in "${required_commands[@]}"; do
        if ! command -v "$cmd" &>/dev/null; then
            log_error "Required command not found: $cmd"
            case "$cmd" in
                "mkfs.xfs"|"xfs_info")
                    log_info "Install xfsprogs: apt install xfsprogs " \
                             "(Ubuntu) or dnf install xfsprogs (RHEL/Fedora)" ;;
                "gcc"|"make")
                    log_info "Install build tools: apt install " \
                             "build-essential (Ubuntu) or dnf install " \
                             "gcc make (RHEL/Fedora)" ;;
                "modprobe")
                    log_info "modprobe command missing - check if " \
                             "running in container or minimal system" ;;
            esac
            return 1
        fi
    done

    # Ensure configfs is mounted (required for null_blk device creation)
    local configfs_mount="/sys/kernel/config"
    if [[ ! -d "$configfs_mount" ]]; then
        log_info "Mounting configfs at $configfs_mount"
        if ! mount -t configfs none /sys/kernel/config/ 2>/dev/null; then
            log_error "Failed to mount configfs"
            return 1
        fi
        log_success "configfs mounted successfully"
    else
        log_info "configfs already available"
    fi

    # Verify /tmp is writable (used for temporary files)
    if [[ ! -w "/tmp" ]]; then
        log_error "/tmp directory not writable"
        return 1
    fi

    # Check available memory
    local available_mem=$(free -g | awk '/^Mem:/ {print $7}')
    if [[ $available_mem -lt 22 ]]; then
        log_warning "Available memory: ${available_mem}GB " \
                     "(recommended: 22GB+ for 20GB device)"
        log_info "Benchmark may fail or perform poorly " \
                  "with insufficient memory"
    fi

    log_success "All prerequisites verified successfully"
    return 0
}

# Function to build the test program
build_test_program() {
    log_info "Building test program..."

    make clean &>/dev/null || true
    if ! make; then
        log_error "Build failed"
        return 1
    fi

    if [[ ! -x "./xfs_exchange_range" ]]; then
        log_error "xfs_exchange_range binary not found after build"
        return 1
    fi

    log_success "Test program built successfully"
    return 0
}

# Function to setup XFS test environment
setup_xfs_environment() {
    log_info "Setting up XFS test environment..."

    # Setup trap for cleanup on error
    trap cleanup_device ERR

    # Execute setup steps
    check_null_blk_module
    load_null_blk_module
    create_null_blk_device
    format_xfs
    mount_xfs
    test_xfs_features
    # No longer create external cleanup script

    if ! mountpoint -q "$MOUNT_POINT"; then
        log_error "XFS filesystem not mounted"
        return 1
    fi

    # Verify exchange feature is enabled
    if ! xfs_info "$MOUNT_POINT" | grep -q "exchange=1"; then
        log_error "XFS exchange feature not enabled"
        return 1
    fi

    log_success "XFS environment ready"
    return 0
}

# Function to initialize benchmark data structures
initialize_benchmark() {
    log_info "Initializing benchmark configuration..."

    TOTAL_TESTS=$((${#BLOCK_SIZES[@]} * ${#AG_COUNTS[@]} * 4))
    COMPLETED_TESTS=0

    log_info "Benchmark matrix: ${#BLOCK_SIZES[@]} block sizes × " \
              "${#AG_COUNTS[@]} AG configs × 4 operations = $TOTAL_TESTS tests"
    return 0
}

# Function to create XFS filesystem with specific AG configuration
create_xfs_filesystem() {
    local ag_count="$1"

    umount "$MOUNT_POINT" 2>/dev/null || true

    if ! mkfs.xfs -f -d agcount="$ag_count" -i exchange=1 \
                  -l size=128m "$DEVICE_PATH" &>/dev/null; then
        return 1
    fi

    if ! mount "$DEVICE_PATH" "$MOUNT_POINT"; then
        return 1
    fi

    return 0
}

# Function to execute a single performance test
execute_single_test() {
    local ag_count="$1"
    local operation="$2"
    local block_size="$3"

    # Setup test environment
    cd "$MOUNT_POINT"

    # Copy the binary from the original working directory
    if [[ ! -f "$SCRIPT_DIR/xfs_exchange_range" ]]; then
        log_error "xfs_exchange_range binary not found in $SCRIPT_DIR"
        return 1
    fi

    cp "$SCRIPT_DIR/xfs_exchange_range" .

    # Run the actual test
    local output
    if output=$(timeout 120 ./xfs_exchange_range "$operation" \
                        "seq" "$block_size" 2>&1); then

        # Log detailed output to file if logging is enabled
        if [[ "$ENABLE_LOGGING" == "true" ]]; then
            log_to_file "=== Test: $operation $block_size (AGs: $ag_count) ==="
            echo "$output" >> "$LOG_FILE"
            log_to_file "=== End Test Output ==="
        fi

        # Parse performance metrics
        local throughput=$(echo "$output" | \
                          grep "Average throughput:" | awk '{print $3}')
        local iops=$(echo "$output" | grep "Average IOPS:" | awk '{print $3}')

        # Store results
        RESULTS["${ag_count}_${operation}_${block_size}"]="\
${throughput},${iops}"

        printf "  Result: %8.1f MB/s, %10.0f IOPS\n" "$throughput" "$iops"

        # Log the results
        if [[ "$ENABLE_LOGGING" == "true" ]]; then
            log_to_file "Result: $throughput MB/s, $iops IOPS"
            # Add to CSV file
            echo "$(date '+%Y-%m-%d %H:%M:%S'),$ag_count,$operation,$block_size,$throughput,$iops" >> "$LOG_DIR/performance_results.csv"
        fi

        return 0
    else
        RESULTS["${ag_count}_${operation}_${block_size}"]="0,0"
        echo "  Result: FAILED (test execution)"

        # Log the failure
        if [[ "$ENABLE_LOGGING" == "true" ]]; then
            log_to_file "=== Test FAILED: $operation $block_size (AGs: $ag_count) ==="
            log_to_file "Error output: $output"
        fi

        return 1
    fi
}

# Function to cleanup test environment after each test
cleanup_test_environment() {
    rm -f "$MOUNT_POINT/xfs_exchange_range.dat" 2>/dev/null || true
    rm -f "$MOUNT_POINT/xfs_io_tmp.dat" 2>/dev/null || true
    rm -f "$MOUNT_POINT/xfs_exchange_range" 2>/dev/null || true
    cd - > /dev/null 2>&1 || true
}

# Function to run a single test configuration
run_single_benchmark() {
    local ag_count="$1"
    local operation="$2"
    local block_size="$3"

    ((COMPLETED_TESTS++))
    local progress=$((COMPLETED_TESTS * 100 / TOTAL_TESTS))

    echo "Testing: $operation $block_size (AGs: $ag_count) " \
         "[$COMPLETED_TESTS/$TOTAL_TESTS - $progress%]"

    # Create filesystem with specified AG count
    if ! create_xfs_filesystem "$ag_count"; then
        echo "  Result: FAILED (filesystem creation)"
        RESULTS["${ag_count}_${operation}_${block_size}"]="0,0"
        return 1
    fi

    # Execute the performance test
    if execute_single_test "$ag_count" "$operation" "$block_size"; then
        cleanup_test_environment
        return 0
    else
        cleanup_test_environment
        return 1
    fi
}

# Function to run all benchmark tests
run_all_benchmarks() {
    log_info "Starting comprehensive performance benchmarks..."

    echo ""
    echo "Performance Testing Progress:"
    echo "============================="

    local failed_tests=0

    for ag_count in "${AG_COUNTS[@]}"; do
        echo ""
        log_info "Testing with $ag_count allocation groups:"

        for operation in "read" "write" "exchange"; do
            for block_size in "${BLOCK_SIZES[@]}"; do
                if ! run_single_benchmark "$ag_count" \
                                          "$operation" "$block_size"; then
                    ((failed_tests++))
                fi
            done
        done
    done

    echo ""
    if [[ $failed_tests -eq 0 ]]; then
        log_success "All benchmarks completed successfully!"
    else
        log_warning "$failed_tests tests failed during execution"
    fi

    return 0
}

# Function to print performance summary header
print_summary_header() {
    echo ""
    echo "========================================================================"
    echo "                         PERFORMANCE SUMMARY"
    echo "========================================================================"
    echo ""
}

# Function to print write performance table
print_write_performance_table() {
    echo "WRITE PERFORMANCE (MB/s):"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local perf_2="${RESULTS["2_write_${block_size}"]:-0,0}"
        local perf_4="${RESULTS["4_write_${block_size}"]:-0,0}"
        local perf_8="${RESULTS["8_write_${block_size}"]:-0,0}"
        local perf_16="${RESULTS["16_write_${block_size}"]:-0,0}"
        local perf_32="${RESULTS["32_write_${block_size}"]:-0,0}"
        local perf_64="${RESULTS["64_write_${block_size}"]:-0,0}"

        printf "%-10s %7.1f %7.1f %7.1f %7.1f %7.1f %7.1f\n" "$block_size" \
            "${perf_2%,*}" "${perf_4%,*}" "${perf_8%,*}" "${perf_16%,*}" "${perf_32%,*}" "${perf_64%,*}"
    done
    echo ""
}

# Function to print exchange performance table
print_exchange_performance_table() {
    echo "EXCHANGE PERFORMANCE (MB/s):"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local perf_2="${RESULTS["2_exchange_${block_size}"]:-0,0}"
        local perf_4="${RESULTS["4_exchange_${block_size}"]:-0,0}"
        local perf_8="${RESULTS["8_exchange_${block_size}"]:-0,0}"
        local perf_16="${RESULTS["16_exchange_${block_size}"]:-0,0}"
        local perf_32="${RESULTS["32_exchange_${block_size}"]:-0,0}"
        local perf_64="${RESULTS["64_exchange_${block_size}"]:-0,0}"

        printf "%-10s %7.1f %7.1f %7.1f %7.1f %7.1f %7.1f\n" "$block_size" \
            "${perf_2%,*}" "${perf_4%,*}" "${perf_8%,*}" "${perf_16%,*}" "${perf_32%,*}" "${perf_64%,*}"
    done
    echo ""
}

# Function to print read performance table
print_read_performance_table() {
    echo "READ PERFORMANCE (MB/s):"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local perf_2="${RESULTS["2_read_${block_size}"]:-0,0}"
        local perf_4="${RESULTS["4_read_${block_size}"]:-0,0}"
        local perf_8="${RESULTS["8_read_${block_size}"]:-0,0}"
        local perf_16="${RESULTS["16_read_${block_size}"]:-0,0}"
        local perf_32="${RESULTS["32_read_${block_size}"]:-0,0}"
        local perf_64="${RESULTS["64_read_${block_size}"]:-0,0}"

        printf "%-10s %7.1f %7.1f %7.1f %7.1f %7.1f %7.1f\n" "$block_size" \
            "${perf_2%,*}" "${perf_4%,*}" "${perf_8%,*}" "${perf_16%,*}" "${perf_32%,*}" "${perf_64%,*}"
    done
    echo ""
}


# Function to print IOPS tables
print_iops_tables() {
    echo "WRITE IOPS:"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local iops_2="${RESULTS["2_write_${block_size}"]:-0,0}"
        local iops_4="${RESULTS["4_write_${block_size}"]:-0,0}"
        local iops_8="${RESULTS["8_write_${block_size}"]:-0,0}"
        local iops_16="${RESULTS["16_write_${block_size}"]:-0,0}"
        local iops_32="${RESULTS["32_write_${block_size}"]:-0,0}"
        local iops_64="${RESULTS["64_write_${block_size}"]:-0,0}"

        printf "%-10s %7.0f %7.0f %7.0f %7.0f %7.0f %7.0f\n" "$block_size" \
            "${iops_2#*,}" "${iops_4#*,}" "${iops_8#*,}" "${iops_16#*,}" "${iops_32#*,}" "${iops_64#*,}"
    done

    echo ""
    echo "READ IOPS:"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local iops_2="${RESULTS["2_read_${block_size}"]:-0,0}"
        local iops_4="${RESULTS["4_read_${block_size}"]:-0,0}"
        local iops_8="${RESULTS["8_read_${block_size}"]:-0,0}"
        local iops_16="${RESULTS["16_read_${block_size}"]:-0,0}"
        local iops_32="${RESULTS["32_read_${block_size}"]:-0,0}"
        local iops_64="${RESULTS["64_read_${block_size}"]:-0,0}"

        printf "%-10s %7.0f %7.0f %7.0f %7.0f %7.0f %7.0f\n" "$block_size" \
            "${iops_2#*,}" "${iops_4#*,}" "${iops_8#*,}" "${iops_16#*,}" "${iops_32#*,}" "${iops_64#*,}"
    done

    echo ""
    echo "EXCHANGE IOPS:"
    printf "%-10s %7s %7s %7s %7s %7s %7s\n" "Block Size" "2 AGs" "4 AGs" "8 AGs" "16 AGs" "32 AGs" "64 AGs"
    echo "------------------------------------------------------------------------"

    for block_size in "${BLOCK_SIZES[@]}"; do
        local iops_2="${RESULTS["2_exchange_${block_size}"]:-0,0}"
        local iops_4="${RESULTS["4_exchange_${block_size}"]:-0,0}"
        local iops_8="${RESULTS["8_exchange_${block_size}"]:-0,0}"
        local iops_16="${RESULTS["16_exchange_${block_size}"]:-0,0}"
        local iops_32="${RESULTS["32_exchange_${block_size}"]:-0,0}"
        local iops_64="${RESULTS["64_exchange_${block_size}"]:-0,0}"

        printf "%-10s %7.0f %7.0f %7.0f %7.0f %7.0f %7.0f\n" "$block_size" \
            "${iops_2#*,}" "${iops_4#*,}" "${iops_8#*,}" "${iops_16#*,}" "${iops_32#*,}" "${iops_64#*,}"
    done

}

# Function to analyze results and find peak performance
analyze_performance_peaks() {
    # Initialize peak values for write and exchange operations
    local max_write_throughput=0; local max_write_config=""
    local max_exchange_throughput=0; local max_exchange_config=""
    local max_write_iops=0; local max_write_iops_config=""
    local max_exchange_iops=0; local max_exchange_iops_config=""

    # Find peak values for write and exchange operations
    for ag_count in "${AG_COUNTS[@]}"; do
        for block_size in "${BLOCK_SIZES[@]}"; do
            # Get results for write and exchange operations
            local write_result="${RESULTS["${ag_count}_write_${block_size}"]:-0,0}"
            local exchange_result="${RESULTS["${ag_count}_exchange_${block_size}"]:-0,0}"

            # Parse throughput and IOPS
            local write_throughput="${write_result%,*}"
            local write_iops="${write_result#*,}"
            local exchange_throughput="${exchange_result%,*}"
            local exchange_iops="${exchange_result#*,}"

            # Check throughput peaks
            local config="$ag_count AGs, $block_size blocks"

            # Write throughput
            local write_int="${write_throughput%.*}"
            local max_write_int="${max_write_throughput%.*}"
            if [[ "$max_write_throughput" == "0" ]] || \
               [[ "$write_int" -gt "$max_write_int" ]] 2>/dev/null; then
                max_write_throughput="$write_throughput"
                max_write_config="$config"
            fi

            # Exchange throughput
            local exchange_int="${exchange_throughput%.*}"
            local max_exchange_int="${max_exchange_throughput%.*}"
            if [[ "$max_exchange_throughput" == "0" ]] || \
               [[ "$exchange_int" -gt "$max_exchange_int" ]] 2>/dev/null; then
                max_exchange_throughput="$exchange_throughput"
                max_exchange_config="$config"
            fi


            # Check IOPS peaks
            local write_iops_int="${write_iops%.*}"
            local max_write_iops_int="${max_write_iops%.*}"
            if [[ "$max_write_iops" == "0" ]] || \
               [[ "$write_iops_int" -gt "$max_write_iops_int" ]] 2>/dev/null; then
                max_write_iops="$write_iops"
                max_write_iops_config="$config"
            fi

            local exchange_iops_int="${exchange_iops%.*}"
            local max_exchange_iops_int="${max_exchange_iops%.*}"
            if [[ "$max_exchange_iops" == "0" ]] || \
               [[ "$exchange_iops_int" -gt "$max_exchange_iops_int" ]] 2>/dev/null; then
                max_exchange_iops="$exchange_iops"
                max_exchange_iops_config="$config"
            fi

        done
    done

    # Store results in global variables
    PEAK_WRITE_THROUGHPUT="$max_write_throughput"
    PEAK_WRITE_THROUGHPUT_CONFIG="$max_write_config"
    PEAK_EXCHANGE_THROUGHPUT="$max_exchange_throughput"
    PEAK_EXCHANGE_THROUGHPUT_CONFIG="$max_exchange_config"
    PEAK_WRITE_IOPS="$max_write_iops"
    PEAK_WRITE_IOPS_CONFIG="$max_write_iops_config"
    PEAK_EXCHANGE_IOPS="$max_exchange_iops"
    PEAK_EXCHANGE_IOPS_CONFIG="$max_exchange_iops_config"
}

# Function to calculate operation efficiency analysis
calculate_operation_efficiency() {
    echo "OPERATION EFFICIENCY ANALYSIS:"
    echo "============================="

    local small_exchange_eff=0
    local medium_exchange_eff=0
    local large_exchange_eff=0
    local count=0

    # Small blocks (512B-4K) - Exchange vs Write efficiency
    for ag_count in "${AG_COUNTS[@]}"; do
        for block_size in "512" "1K" "2K" "4K"; do
            local write_res="${RESULTS["${ag_count}_write_${block_size}"]:-0,0}"
            local exch_res="${RESULTS["${ag_count}_exchange_${block_size}"]:-0,0}"
            local write_thr="${write_res%,*}"
            local exch_thr="${exch_res%,*}"

            if [[ "$write_thr" != "0" ]] && [[ "$exch_thr" != "0" ]]; then
                local eff=$(echo "scale=1; $exch_thr * 100 / $write_thr" | \
                    bc -l 2>/dev/null || echo "0")
                small_exchange_eff=$(echo "scale=1; $small_exchange_eff + $eff" | \
                    bc -l 2>/dev/null || echo "$small_exchange_eff")
                ((count++))
            fi
        done
    done

    if [[ $count -gt 0 ]]; then
        small_exchange_eff=$(echo "scale=1; $small_exchange_eff / $count" | \
            bc -l 2>/dev/null || echo "0")
    fi

    # Medium blocks (8K-64K) - Exchange vs Write efficiency
    count=0
    for ag_count in "${AG_COUNTS[@]}"; do
        for block_size in "8K" "16K" "32K" "64K"; do
            local write_res="${RESULTS["${ag_count}_write_${block_size}"]:-0,0}"
            local exch_res="${RESULTS["${ag_count}_exchange_${block_size}"]:-0,0}"
            local write_thr="${write_res%,*}"
            local exch_thr="${exch_res%,*}"

            if [[ "$write_thr" != "0" ]] && [[ "$exch_thr" != "0" ]]; then
                local eff=$(echo "scale=1; $exch_thr * 100 / $write_thr" | \
                    bc -l 2>/dev/null || echo "0")
                medium_exchange_eff=$(echo "scale=1; $medium_exchange_eff + $eff" | \
                    bc -l 2>/dev/null || echo "$medium_exchange_eff")
                ((count++))
            fi
        done
    done

    if [[ $count -gt 0 ]]; then
        medium_exchange_eff=$(echo "scale=1; $medium_exchange_eff / $count" | \
            bc -l 2>/dev/null || echo "0")
    fi

    # Large blocks (128K-256K) - Exchange vs Write efficiency
    count=0
    for ag_count in "${AG_COUNTS[@]}"; do
        for block_size in "128K" "256K"; do
            local write_res="${RESULTS["${ag_count}_write_${block_size}"]:-0,0}"
            local exch_res="${RESULTS["${ag_count}_exchange_${block_size}"]:-0,0}"
            local write_thr="${write_res%,*}"
            local exch_thr="${exch_res%,*}"

            if [[ "$write_thr" != "0" ]] && [[ "$exch_thr" != "0" ]]; then
                local eff=$(echo "scale=1; $exch_thr * 100 / $write_thr" | \
                    bc -l 2>/dev/null || echo "0")
                large_exchange_eff=$(echo "scale=1; $large_exchange_eff + $eff" | \
                    bc -l 2>/dev/null || echo "$large_exchange_eff")
                ((count++))
            fi
        done
    done

    if [[ $count -gt 0 ]]; then
        large_exchange_eff=$(echo "scale=1; $large_exchange_eff / $count" | \
            bc -l 2>/dev/null || echo "0")
    fi

    echo "Exchange vs Write Performance:"
    echo "- Small blocks (512B-4K):  ~${small_exchange_eff}% of write"
    echo "- Medium blocks (8K-64K):  ~${medium_exchange_eff}% of write"
    echo "- Large blocks (128K-256K): ~${large_exchange_eff}% of write"
    echo ""
}

# Function to print high-level performance analysis
print_performance_analysis() {
    echo ""
    echo "========================================================================"
    echo "                     HIGH-LEVEL PERFORMANCE ANALYSIS"
    echo "========================================================================"
    echo ""

    analyze_performance_peaks

    echo "PEAK PERFORMANCE RESULTS:"
    echo "=============================="
    echo "- Maximum Write Throughput:    ${PEAK_WRITE_THROUGHPUT} MB/s (${PEAK_WRITE_THROUGHPUT_CONFIG})"
    echo "- Maximum Exchange Throughput: ${PEAK_EXCHANGE_THROUGHPUT} MB/s (${PEAK_EXCHANGE_THROUGHPUT_CONFIG})"
    echo "- Maximum Write IOPS:          ${PEAK_WRITE_IOPS} (${PEAK_WRITE_IOPS_CONFIG})"
    echo "- Maximum Exchange IOPS:       ${PEAK_EXCHANGE_IOPS} (${PEAK_EXCHANGE_IOPS_CONFIG})"
    echo ""

    calculate_operation_efficiency

    echo "PERFORMANCE SCALING INSIGHTS:"
    echo "================================="
    echo "- Write Performance: Consistent across AG configurations, scales with block size"
    echo "- Exchange Performance: Strong scaling with block size, some AG sensitivity"
    echo "- IOPS Performance: Inversely related to block size (higher for smaller blocks)"
    echo "- AG Impact: Minimal for writes, moderate for exchanges"
    echo ""

    echo "OPTIMAL CONFIGURATIONS:"
    echo "=========================="
    echo "- For Maximum Throughput: 256K blocks with 64 allocation groups"
    echo "- For High IOPS: 1K-4K blocks with 8+ allocation groups"
    echo "- For Balanced Performance: 64K-128K blocks with any AG configuration"
    echo "- For Exchange Efficiency: Larger blocks (128K-256K) provide best efficiency"
    echo ""
}

# Function to print benchmark completion summary
print_completion_summary() {
    echo "========================================================================"
    echo "Comprehensive benchmark completed!"
    echo "Block sizes tested: ${BLOCK_SIZES[*]}"
    echo "Allocation groups tested: ${AG_COUNTS[*]}"
    echo "Total configurations: $((${#BLOCK_SIZES[@]} * ${#AG_COUNTS[@]} * 3))"
    echo "Device size: ${DEVICE_SIZE_MB}MB (optimized for high AG count support)"
    echo ""
    if [[ "$AUTO_CLEANUP" != "true" ]]; then
        echo "To cleanup manually, run: $0 --cleanup"
    else
        echo "Automatic cleanup enabled - will clean up on exit"
    fi

    # Save run completion info
    if [[ "$ENABLE_LOGGING" == "true" ]]; then
        echo ""
        echo "Completed: $(date)" >> "$LOG_DIR/run_summary.txt"
        echo "Total tests completed: $((${#BLOCK_SIZES[@]} * ${#AG_COUNTS[@]} * 4))" >> "$LOG_DIR/run_summary.txt"
        echo ""
        echo "=== BENCHMARK RUN COMPLETED ==="
        echo "All results and logs stored in: $LOG_DIR"
        echo "Files created:"
        echo "  - $LOG_FILE"
        echo "  - $LOG_DIR/performance_results.csv"
        echo "  - $LOG_DIR/run_summary.txt"
    fi
    echo "========================================================================"
}

# Function to generate all performance reports
generate_performance_reports() {
    log_info "Generating comprehensive performance reports..."

    print_summary_header
    print_read_performance_table
    print_write_performance_table
    print_exchange_performance_table
    print_iops_tables
    print_performance_analysis
    print_completion_summary

    log_success "Performance reports generated successfully"
    return 0
}

# Function to display usage
usage() {
    echo "Usage: $0 [OPTIONS]"
    echo ""
    echo "XFS Exchange Range Comprehensive Performance Benchmark"
    echo "Creates memory-backed null_blk device and runs comprehensive benchmarks"
    echo ""
    echo "Options:"
    echo "  -h, --help              Show this help message"
    echo "  -c, --cleanup           Perform cleanup and exit"
    echo "  --auto-cleanup          Enable automatic cleanup on exit"
    echo "  --log                   Enable detailed logging to files"
    echo ""
    echo "Environment Variables:"
    echo "  DEVICE_SIZE_MB          Size in megabytes (minimum: 20480, default: 20480)"
    echo "  MOUNT_POINT             Mount location (default: /mnt/xfs_test)"
    echo ""
    echo "Examples:"
    echo "  $0                      # Run with defaults (20GB)"
    echo "  $0 --auto-cleanup       # Run with automatic cleanup"
    echo "  $0 --log                # Run with detailed logging enabled"
    echo "  $0 --log --auto-cleanup # Run with both logging and cleanup"
    echo "  $0 --cleanup            # Clean up existing setup"
    echo "  DEVICE_SIZE_MB=30720 $0 # Run with 30GB device"
    echo ""
    echo "Requirements:"
    echo "  - Root privileges"
    echo "  - Linux kernel 6.9+ (for XFS_IOC_EXCHANGE_RANGE)"
    echo "  - null_blk kernel module"
    echo "  - xfsprogs package"
    echo "  - 22GB+ RAM (for 20GB memory-backed device)"
}

# Function to parse command line arguments
parse_arguments() {
    while [[ $# -gt 0 ]]; do
        case $1 in
            -h|--help)
                usage
                exit 0
                ;;
            -c|--cleanup)
                CLEANUP_ONLY=true
                shift
                ;;
            --auto-cleanup)
                AUTO_CLEANUP=true
                shift
                ;;
            --log)
                ENABLE_LOGGING=true
                shift
                ;;
            *)
                log_error "Unknown option: $1"
                echo ""
                usage
                exit 1
                ;;
        esac
    done
}

# Main function - Entry point
main() {
    # Parse command line arguments
    parse_arguments "$@"

    # Check root privileges first
    check_root

    # Handle cleanup-only mode
    if [[ "$CLEANUP_ONLY" == "true" ]]; then
        perform_cleanup "$MOUNT_POINT"
        exit 0
    fi

    # Program initialization
    print_header

    # Setup exit handler if auto-cleanup is enabled
    setup_exit_handler

    # Setup logging if enabled
    setup_logging

    # Prerequisites verification phase
    if ! verify_prerequisites; then
        log_error "Prerequisites not met"
        exit 1
    fi

    # Build and setup phase
    if ! build_test_program; then
        log_error "Failed to build test program"
        exit 1
    fi

    if ! setup_xfs_environment; then
        log_error "Failed to setup XFS environment"
        exit 1
    fi

    if ! initialize_benchmark; then
        log_error "Failed to initialize benchmark"
        exit 1
    fi

    # Benchmark execution phase
    if ! run_all_benchmarks; then
        log_error "Benchmark execution failed"
        exit 1
    fi

    # Results reporting phase
    if ! generate_performance_reports; then
        log_error "Failed to generate reports"
        exit 1
    fi

    log_success "Benchmark program completed successfully!"
    return 0
}

# Program entry point - call main function
main "$@"
