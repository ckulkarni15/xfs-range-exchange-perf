# XFS Exchange Range Benchmark Suite

A comprehensive performance testing tool for Linux kernel's XFS atomic exchange functionality (`XFS_IOC_EXCHANGE_RANGE`). This benchmark combines null_blk device setup with comprehensive performance testing in a single, automated tool.

## Quick Start

```bash
# Make script executable
chmod +x xfs-ioc-range-exchange.sh

# Run comprehensive benchmark (requires root)
sudo ./xfs-ioc-range-exchange.sh

# Cleanup when done
sudo ./xfs-ioc-range-exchange.sh --cleanup
```

## Features

- **Automated Setup**: Creates null_blk device and XFS filesystem automatically
- **Comprehensive Testing**: 180 configurations (10 block sizes × 6 AG configs × 3 operations)
- **Memory-backed**: Uses null_blk for consistent, fast testing
- **Multiple Operations**: Tests read, write, and exchange operations
- **Detailed Analysis**: Performance tables, IOPS metrics, efficiency analysis, and recommendations
- **Flexible Cleanup**: Manual or automatic cleanup options
- **Optional Logging**: Detailed logging with CSV export capability

## System Requirements

### Hardware Requirements
- **Memory**: 22GB+ RAM (for 20GB memory-backed device)
- **Architecture**: x86_64 (tested on Linux 6.16.0-rc4nvme+)
- **CPU**: Multi-core recommended for parallel testing

### Software Requirements
- **Linux Kernel**: 6.9+ (for XFS_IOC_EXCHANGE_RANGE support)
- **Root Access**: Required for block device and filesystem operations
- **Packages**: `xfsprogs`, `build-essential` (gcc, make)
- **Kernel Module**: `null_blk` must be available

### Package Installation

**Ubuntu/Debian:**
```bash
sudo apt update
sudo apt install xfsprogs build-essential
```

**RHEL/CentOS/Fedora:**
```bash
sudo dnf install xfsprogs gcc make
```

## Usage Examples

### Basic Usage

```bash
# Standard run with defaults (20GB device, /mnt/xfs_test)
sudo ./xfs-ioc-range-exchange.sh

# Show help and options
./xfs-ioc-range-exchange.sh --help

# Enable detailed logging
sudo ./xfs-ioc-range-exchange.sh --log

# Run with automatic cleanup on exit
sudo ./xfs-ioc-range-exchange.sh --auto-cleanup

# Combine logging and auto-cleanup
sudo ./xfs-ioc-range-exchange.sh --log --auto-cleanup
```

### Custom Device Sizes

```bash
# Minimum required size (20GB) - required for proper AG testing
sudo env DEVICE_SIZE_MB=20480 ./xfs-ioc-range-exchange.sh

# Large scale testing (30GB)
sudo env DEVICE_SIZE_MB=30720 ./xfs-ioc-range-exchange.sh

# Extra large testing (40GB)
sudo env DEVICE_SIZE_MB=40960 ./xfs-ioc-range-exchange.sh
```

### Custom Mount Points

```bash
# Use custom mount location
sudo env MOUNT_POINT=/tmp/xfs_bench ./xfs-ioc-range-exchange.sh

# Combine custom size and mount point
sudo env DEVICE_SIZE_MB=25600 MOUNT_POINT=/mnt/test ./xfs-ioc-range-exchange.sh
```

### Production Scenarios

```bash
# Performance Validation with logging
sudo env DEVICE_SIZE_MB=25600 ./xfs-ioc-range-exchange.sh --log

# Automated Testing (with auto-cleanup)
sudo env DEVICE_SIZE_MB=20480 ./xfs-ioc-range-exchange.sh --auto-cleanup

# Development Testing with detailed logs
sudo env DEVICE_SIZE_MB=20480 ./xfs-ioc-range-exchange.sh --log
```

## Configuration Options

### Environment Variables

| Variable | Default | Description |
|----------|---------|-------------|
| `DEVICE_SIZE_MB` | 20480 | Device size in megabytes (minimum: 20480) |
| `MOUNT_POINT` | /mnt/xfs_test | Filesystem mount location |

### Command Line Options

| Option | Description |
|--------|-------------|
| `-h, --help` | Show help message and usage information |
| `-c, --cleanup` | Perform cleanup and exit (removes null_blk device and unmounts) |
| `--auto-cleanup` | Enable automatic cleanup on exit |
| `--log` | Enable detailed logging to files in benchmark_results/ |

### Device Size Guidelines

| Size | Use Case | AG Configs Supported | Notes |
|------|----------|---------------------|-------|
| 20GB | Standard benchmarking | 2-64 AGs | Minimum required size |
| 30GB | Extended testing | 2-64 AGs | Better for larger AG counts |
| 40GB+ | Extensive testing | All configs | Maximum coverage |

## Test Configuration

### Block Sizes Tested
- **Small**: 512B, 1K, 2K, 4K
- **Medium**: 8K, 16K, 32K, 64K
- **Large**: 128K, 256K

### Allocation Group Configurations
- **Small**: 2, 4 AGs
- **Medium**: 8, 16 AGs
- **Large**: 32, 64 AGs

### Operations Tested
- **Read**: Read operations with O_DIRECT
- **Write**: Traditional write operations with O_DIRECT
- **Exchange**: XFS atomic exchange range operations

## Sample Output

### Performance Summary
```
READ PERFORMANCE (MB/s):
Block Size      2 AGs      4 AGs      8 AGs     16 AGs     32 AGs     64 AGs
------------------------------------------------------------------------
512            250.1      268.5      285.2      295.3      301.2      308.4
4K            2950.2     3125.7     3245.8     3380.5     3445.2     3520.8
64K           8450.3     8720.5     8895.7     9015.2     9120.4     9235.6
256K         10150.4    10350.7    10520.8    10650.9    10750.2    10850.3

WRITE PERFORMANCE (MB/s):
Block Size      2 AGs      4 AGs      8 AGs     16 AGs     32 AGs     64 AGs
------------------------------------------------------------------------
512            245.3      267.8      289.4      301.2      298.7      312.4
4K            2847.1     3021.4     3156.7     3298.2     3387.5     3456.8
64K           8234.5     8567.2     8789.3     8901.7     8967.4     9123.6
256K          9823.4    10234.7    10456.8    10567.9    10678.2    10789.3

EXCHANGE PERFORMANCE (MB/s):
Block Size      2 AGs      4 AGs      8 AGs     16 AGs     32 AGs     64 AGs
------------------------------------------------------------------------
512            198.7      219.3      241.8      267.4      278.9      289.1
4K            2156.8     2398.4     2567.3     2734.2     2823.7     2945.6
64K           6789.2     7123.4     7345.6     7456.7     7567.8     7678.9
256K          8234.5     8567.2     8789.3     8901.7     8967.4     9078.5
```

### Performance Analysis
```
PEAK PERFORMANCE RESULTS:
- Maximum Write Throughput:    10789.3 MB/s (64 AGs, 256K blocks)
- Maximum Exchange Throughput: 9078.5 MB/s (64 AGs, 256K blocks)
- Maximum Write IOPS:          621568 (16 AGs, 512 blocks)
- Maximum Exchange IOPS:       578432 (32 AGs, 512 blocks)

OPTIMAL CONFIGURATIONS:
- For Maximum Throughput: 256K blocks with 64 allocation groups
- For High IOPS: 1K-4K blocks with 8+ allocation groups
- For Balanced Performance: 64K-128K blocks with any AG configuration
- For Exchange Efficiency: Larger blocks (128K-256K) provide best efficiency
```

## Troubleshooting

### Common Issues

**1. "This script must be run as root"**
```bash
# Solution: Use sudo
sudo ./xfs-ioc-range-exchange.sh
```

**2. "XFS_IOC_EXCHANGE_RANGE: Not supported"**
```bash
# Check kernel version (requires 6.9+)
uname -r

# Verify XFS exchange feature
xfs_info /mnt/xfs_test | grep exchange
# Should show: exchange=1
```

**3. "null_blk kernel module not available"**
```bash
# Check module availability
modinfo null_blk

# Install kernel headers if missing
# Ubuntu: apt install linux-headers-$(uname -r)
# RHEL/Fedora: dnf install kernel-devel
```

**4. "Available memory: XGB (recommended: 22GB+)"**
```bash
# Check available memory
free -h

# Note: Minimum device size is 20GB (20480MB)
# This is enforced by the script for proper AG testing
```

**5. Build failures**
```bash
# Install build dependencies
# Ubuntu: apt install build-essential
# RHEL/Fedora: dnf install gcc make

# Check for required files
ls -la xfs_exchange_range.c Makefile
```

### Debug Mode

```bash
# Enable verbose output
export DEBUG=1
sudo ./xfs-ioc-range-exchange.sh

# Check system logs
dmesg | tail -50
journalctl -f
```

### Manual Cleanup

```bash
# Use the cleanup option
sudo ./xfs-ioc-range-exchange.sh --cleanup

# Or manually if needed
sudo umount /mnt/xfs_test 2>/dev/null || true
sudo rmmod null_blk 2>/dev/null || true
sudo rm -f /tmp/nullblk_xfs_info
```

## Integration Examples

### CI/CD Pipeline

```yaml
# Example GitHub Actions workflow
jobs:
  xfs-benchmark:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v3
      - name: Install dependencies
        run: |
          sudo apt update
          sudo apt install xfsprogs build-essential
      - name: Run XFS benchmark
        run: |
          sudo ./xfs-ioc-range-exchange.sh --auto-cleanup --log
      - name: Archive results
        uses: actions/upload-artifact@v3
        with:
          name: benchmark-results
          path: benchmark_results/
```

### Automated Testing Script

```bash
#!/bin/bash
# automated-test.sh - Run multiple configurations

configs=(
    "DEVICE_SIZE_MB=20480"
    "DEVICE_SIZE_MB=30720"
    "DEVICE_SIZE_MB=40960"
)

for config in "${configs[@]}"; do
    echo "Testing with $config"
    sudo env $config ./xfs-ioc-range-exchange.sh --auto-cleanup --log
    sleep 5
done
```

### Performance Monitoring

```bash
#!/bin/bash
# monitor-performance.sh - Track performance over time

# Run benchmark with logging enabled
sudo ./xfs-ioc-range-exchange.sh --log --auto-cleanup

# Results are automatically saved in benchmark_results/run_TIMESTAMP/
# Including:
#   - benchmark_TIMESTAMP.log (detailed log)
#   - performance_results.csv (CSV data)
#   - run_summary.txt (summary)
```

## File Structure

```
xfs-exchange-range/
├── xfs-ioc-range-exchange.sh     # Main benchmark script
├── xfs_exchange_range.c           # C test program source
├── Makefile                       # Build configuration
├── README.md                      # This documentation
├── xfs-exchange-range-tracepoint.sh  # Tracing script
└── benchmark_results/             # Auto-generated logs and results
    └── run_TIMESTAMP/             # Per-run directory (when --log is used)
        ├── benchmark_TIMESTAMP.log
        ├── performance_results.csv
        └── run_summary.txt
```

## Technical Details

### XFS Exchange Range Operation

The `XFS_IOC_EXCHANGE_RANGE` ioctl provides atomic exchange of file data, useful for:
- **Atomic file updates**: Replace file contents atomically
- **Copy-on-write optimization**: Efficient data movement
- **Database operations**: Atomic table reorganization
- **Backup systems**: Atomic snapshot creation

### Test Methodology

1. **Setup Phase**: Creates memory-backed null_blk device with XFS filesystem
2. **Workload Generation**: Creates test data patterns for exchange operations
3. **Performance Measurement**: Times operations and calculates throughput/IOPS
4. **Data Collection**: Gathers metrics across different configurations
5. **Analysis**: Identifies optimal configurations and performance patterns

### Performance Metrics

- **Throughput (MB/s)**: Data transfer rate
- **IOPS**: Input/output operations per second
- **Latency**: Time per operation (derived)
- **Efficiency**: Exchange performance relative to write performance

## Contributing

### Adding New Test Cases

1. **Modify block sizes**:
   ```bash
   # Edit the BLOCK_SIZES array in xfs-ioc-range-exchange.sh
   readonly BLOCK_SIZES=("512" "1K" "2K" "4K" "8K" "16K" "32K" "64K" "128K" "256K")
   ```

2. **Add new AG configurations**:
   ```bash
   # Edit the AG_COUNTS array in xfs-ioc-range-exchange.sh
   readonly AG_COUNTS=("2" "4" "8" "16" "32" "64")
   ```

3. **Extend operations**: The script tests three operations: read, write, and exchange
   - Modify `run_all_benchmarks()` to add new operation types
   - Update the C program (xfs_exchange_range.c) for new operation modes

### Code Style

- **Shell scripts**: Follow bash best practices with `set -euo pipefail`
- **Line length**: Maximum 80 characters per line
- **C code**: Linux kernel style
- **Comments**: Document complex logic and performance considerations

## License

This benchmark suite is provided as-is for testing and development purposes.
Ensure compliance with your organization's policies when using on production systems.

## References

- [XFS Documentation](https://www.kernel.org/doc/Documentation/filesystems/xfs.txt)
- [Linux Kernel XFS Source](https://git.kernel.org/pub/scm/fs/xfs/xfsprogs-dev.git/)
- [XFS_IOC_EXCHANGE_RANGE Manual](https://man7.org/linux/man-pages/man2/ioctl_xfs_exchange_range.2.html)
- [Performance Tuning Guide](https://access.redhat.com/documentation/en-us/red_hat_enterprise_linux/7/html/performance_tuning_guide/)

---

For questions, issues, or contributions, review the troubleshooting section or check the source code comments for implementation details.
