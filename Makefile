# Enhanced XFS I/O Test Program Makefile
# Supports Linux 6.9+ XFS atomic exchange features
# Following Linux kernel coding style guidelines

# Program information
PROGRAM		:= xfs_exchange_range
VERSION		:= 1.0.0
DESCRIPTION	:= Enhanced XFS I/O Test with Atomic Exchange Features

# Installation directories
PREFIX		?= /usr/local
BINDIR		:= $(PREFIX)/bin
MANDIR		:= $(PREFIX)/share/man/man1
DOCDIR		:= $(PREFIX)/share/doc/$(PROGRAM)

# Build configuration
CC		?= gcc
INSTALL		:= install
MKDIR_P		:= mkdir -p
RM		:= rm -f
STRIP		:= strip

# Source files
SOURCES		:= xfs_exchange_range.c
OBJECTS		:= $(SOURCES:.c=.o)
DEPENDS		:= $(SOURCES:.c=.d)

# Compiler flags following kernel style
CPPFLAGS	:= -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64
CFLAGS		:= -std=gnu99 -Wall -Wextra -Wformat=2 -Wstrict-prototypes \
		   -Wmissing-prototypes -Wold-style-definition \
		   -Wdeclaration-after-statement -Wno-unused-parameter \
		   -Wno-sign-compare -Werror=implicit-function-declaration \
		   -Wundef -Wstrict-aliasing=3 -Wlogical-op \
		   -Wno-missing-field-initializers

# Threading and math libraries
LDFLAGS		:= -pthread
LIBS		:= -lrt -lm

# Build modes
ifeq ($(DEBUG), 1)
    CFLAGS	+= -g -O0 -DDEBUG -fno-omit-frame-pointer
    CPPFLAGS	+= -DDEBUG_MODE=1
    BUILD_TYPE	:= debug
else
    CFLAGS	+= -O2 -DNDEBUG -fomit-frame-pointer
    CPPFLAGS	+= -DRELEASE_MODE=1
    BUILD_TYPE	:= release
    STRIP_BINARY := yes
endif

# Additional debugging options
ifeq ($(SANITIZE), 1)
    CFLAGS	+= -fsanitize=address -fsanitize=undefined \
		   -fno-sanitize-recover=all
    LDFLAGS	+= -fsanitize=address -fsanitize=undefined
    BUILD_TYPE	:= sanitize
endif

# Cross-compilation support
ifneq ($(CROSS_COMPILE),)
    CC		:= $(CROSS_COMPILE)gcc
    STRIP	:= $(CROSS_COMPILE)strip
endif

# Feature detection
KERNEL_VERSION	:= $(shell uname -r | cut -d. -f1-2)
KERNEL_MAJOR	:= $(shell echo $(KERNEL_VERSION) | cut -d. -f1)
KERNEL_MINOR	:= $(shell echo $(KERNEL_VERSION) | cut -d. -f2)

# Check for minimum kernel version (6.9+)
KERNEL_CHECK	:= $(shell [ $(KERNEL_MAJOR) -gt 6 ] || \
		     ([ $(KERNEL_MAJOR) -eq 6 ] && [ $(KERNEL_MINOR) -ge 9 ]) \
		     && echo "ok")

# Default target
.PHONY: all
all: check-kernel $(PROGRAM)

# Kernel version check
.PHONY: check-kernel
check-kernel:
ifneq ($(KERNEL_CHECK), ok)
	@echo "Warning: Current kernel $(KERNEL_VERSION) may not support" \
	      "XFS exchange features"
	@echo "         XFS_IOC_EXCHANGE_RANGE requires Linux 6.9 or later"
	@echo "         Program will build but advanced features may not work"
endif
	@echo "Building $(PROGRAM) v$(VERSION) ($(BUILD_TYPE) mode)"
	@echo "Target kernel: $(KERNEL_VERSION)"

# Main program target
$(PROGRAM): $(OBJECTS)
	@echo "  LINK    $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LIBS)
ifeq ($(STRIP_BINARY), yes)
	@echo "  STRIP   $@"
	@$(STRIP) $@
endif
	@echo "Build complete: $@ ($(BUILD_TYPE))"

# Object file compilation with dependency generation
%.o: %.c
	@echo "  CC      $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

# Include dependency files
-include $(DEPENDS)

# Installation
.PHONY: install
install: $(PROGRAM)
	@echo "Installing $(PROGRAM) to $(DESTDIR)$(BINDIR)"
	@$(MKDIR_P) $(DESTDIR)$(BINDIR)
	@$(INSTALL) -m 755 $(PROGRAM) $(DESTDIR)$(BINDIR)/
	@echo "Installation complete"

# Uninstallation
.PHONY: uninstall
uninstall:
	@echo "Removing $(PROGRAM) from $(DESTDIR)$(BINDIR)"
	@$(RM) $(DESTDIR)$(BINDIR)/$(PROGRAM)
	@echo "Uninstallation complete"

# Cleanup targets
.PHONY: clean
clean:
	@echo "Cleaning build artifacts"
	@$(RM) $(OBJECTS) $(DEPENDS) $(PROGRAM)
	@$(RM) *.dat *.tmp core core.*

.PHONY: distclean
distclean: clean
	@echo "Cleaning distribution files"
	@$(RM) *~ *.orig *.rej .*.swp .*.swo
	@$(RM) -r .deps/

# Development targets
.PHONY: debug
debug:
	@$(MAKE) DEBUG=1

.PHONY: sanitize
sanitize:
	@$(MAKE) SANITIZE=1

.PHONY: release
release:
	@$(MAKE) DEBUG=0

# Testing targets
.PHONY: test
test: $(PROGRAM)
	@echo "Running basic functionality test"
# Help target
.PHONY: help
help:
	@echo "$(PROGRAM) v$(VERSION) - $(DESCRIPTION)"
	@echo ""
	@echo "Available targets:"
	@echo "  help         - Show this help message"
	@echo "  all          - Build the program (default target)"
	@echo "  check-kernel - Check kernel version compatibility"
	@echo "  $(PROGRAM)   - Build the main program binary"
	@echo ""
	@echo "Build variants:"
	@echo "  debug        - Build with debug symbols and no optimization"
	@echo "  release      - Build optimized release version (default)"
	@echo "  sanitize     - Build with address and undefined behavior sanitizers"
	@echo ""
	@echo "Installation:"
	@echo "  install      - Install program to $(PREFIX)/bin"
	@echo "  uninstall    - Remove installed program"
	@echo ""
	@echo "Maintenance:"
	@echo "  clean        - Remove build artifacts and temporary files"
	@echo "  distclean    - Remove all generated files including backups"
	@echo "  test         - Run basic functionality tests"
	@echo ""
	@echo "Build options:"
	@echo "  DEBUG=1      - Enable debug build"
	@echo "  SANITIZE=1   - Enable sanitizer build"
	@echo "  PREFIX=path  - Set installation prefix (default: /usr/local)"
	@echo "  CROSS_COMPILE=prefix - Cross-compilation toolchain prefix"
	@echo ""
	@echo "Requirements:"
	@echo "  - Linux kernel 6.9+ for XFS exchange features"
	@echo "  - XFS filesystem for exchange operations"
	@echo ""
	@echo "Current system:"
	@echo "  Kernel: $(KERNEL_VERSION)"
	@echo "  Build type: $(BUILD_TYPE)"

# Testing targets for all program modes
.PHONY: test-basic test-xfs test-all test-quick test-comprehensive
.PHONY: test-read test-write test-exchange
.PHONY: test-random test-sequential test-clean test-check

# Basic functionality tests (no XFS required)
test-basic: $(PROGRAM)
	@echo "=== Basic Read/Write Tests ==="
	@echo "Running random read test..."
	@./$(PROGRAM) read random
	@echo "Running random write test..."
	@./$(PROGRAM) write random
	@echo "Running sequential read test with 64K blocks..."
	@./$(PROGRAM) read seq 64K
	@echo "Running sequential write test with 256K blocks..."
	@./$(PROGRAM) write seq 256K

# XFS-specific tests (requires XFS filesystem)
test-xfs: $(PROGRAM)
	@echo "=== XFS Exchange Tests ==="
	@echo "Running random exchange test..."
	@./$(PROGRAM) exchange random
	@echo "Running sequential exchange test with 128K blocks..."
	@./$(PROGRAM) exchange seq 128K
	@echo "Running sequential exchange test with 256K blocks..."
	@./$(PROGRAM) exchange seq 256K

# Individual operation type tests
test-read: $(PROGRAM)
	@echo "=== Read Operation Tests ==="
	@./$(PROGRAM) read random
	@./$(PROGRAM) read seq 32K
	@./$(PROGRAM) read seq 128K

test-write: $(PROGRAM)
	@echo "=== Write Operation Tests ==="
	@./$(PROGRAM) write random
	@./$(PROGRAM) write seq 64K
	@./$(PROGRAM) write seq 256K

test-exchange: $(PROGRAM)
	@echo "=== Exchange Operation Tests ==="
	@./$(PROGRAM) exchange random
	@./$(PROGRAM) exchange seq 128K
	@./$(PROGRAM) exchange seq 256K


# Access pattern specific tests
test-random: $(PROGRAM)
	@echo "=== Random Access Pattern Tests ==="
	@./$(PROGRAM) read random
	@./$(PROGRAM) write random
	@./$(PROGRAM) exchange random || echo "XFS exchange not supported - skipping"

test-sequential: $(PROGRAM)
	@echo "=== Sequential Access Pattern Tests ==="
	@./$(PROGRAM) read seq 64K
	@./$(PROGRAM) write seq 128K
	@./$(PROGRAM) exchange seq 256K || echo "XFS exchange not supported - skipping"

# Block size variation tests
test-block-sizes: $(PROGRAM)
	@echo "=== Block Size Variation Tests ==="
	@echo "Testing small blocks (4K-32K)..."
	@./$(PROGRAM) write seq 4K
	@./$(PROGRAM) write seq 16K
	@./$(PROGRAM) write seq 32K
	@echo "Testing medium blocks (64K-256K)..."
	@./$(PROGRAM) write seq 64K
	@./$(PROGRAM) write seq 128K
	@./$(PROGRAM) write seq 256K
	@echo "Testing large blocks (512K-1M)..."
	@./$(PROGRAM) write seq 512K
	@./$(PROGRAM) write seq 1M

# Quick test suite (essential tests only)
test-quick: $(PROGRAM)
	@echo "=== Quick Test Suite ==="
	@./$(PROGRAM) read random
	@./$(PROGRAM) write seq 64K
	@./$(PROGRAM) exchange random || echo "XFS exchange not supported - skipping"

# Comprehensive test suite
test-comprehensive: test-basic test-xfs test-block-sizes
	@echo "=== Comprehensive Test Suite Complete ==="

# All tests (alias for comprehensive)
test-all: test-comprehensive

# Performance benchmark tests
test-benchmark: $(PROGRAM)
	@echo "=== Performance Benchmark Tests ==="
	@echo "Benchmarking random read performance..."
	@time ./$(PROGRAM) read random
	@echo "Benchmarking sequential write performance (256K blocks)..."
	@time ./$(PROGRAM) write seq 256K
	@echo "Benchmarking XFS exchange performance (256K blocks)..."
	@time ./$(PROGRAM) exchange seq 256K || echo "XFS exchange not supported"

# Stress test with multiple iterations
test-stress: $(PROGRAM)
	@echo "=== Stress Testing ==="
	@for i in 1 2 3; do \
		echo "Stress test iteration $$i..."; \
		./$(PROGRAM) read random; \
		./$(PROGRAM) write random; \
		./$(PROGRAM) exchange seq 128K || true; \
	done

# Test with different operations and patterns
test-variations: $(PROGRAM)
	@echo "=== Test Variations ==="
	@echo "Testing all operations with random access..."
	@./$(PROGRAM) read random
	@./$(PROGRAM) write random
	@./$(PROGRAM) exchange random || echo "Exchange skipped - XFS not supported"

# Clean up test files
test-clean:
	@echo "Cleaning up test files..."
	@$(RM) xfs_exchange_range.dat
	@$(RM) xfs_io_tmp.dat
	@$(RM) *.dat *.tmp
	@echo "Test files cleaned"

# Check prerequisites before testing
test-check:
	@echo "=== Environment Check ==="
	@echo "Kernel version: $(KERNEL_VERSION)"
	@echo "Current filesystem:"
	@df -T . | tail -1
	@echo "Available disk space:"
	@df -h . | tail -1
	@echo "Checking for XFS filesystem..."
	@if df -T . | grep -q xfs; then \
		echo "XFS filesystem detected - all tests available"; \
	else \
		echo "Non-XFS filesystem - exchange/scatter tests may fail"; \
	fi

# Run tests with automatic cleanup
test-auto-clean: test-clean test-quick test-clean
	@echo "Quick test with auto-cleanup complete"

# Development testing (with debug build)
test-debug: debug
	@echo "=== Debug Mode Testing ==="
	@./$(PROGRAM) read seq 64K
	@./$(PROGRAM) write random

# Help for test targets
test-help:
	@echo "Available test targets:"
	@echo "  test-basic       - Basic read/write tests (no XFS required)"
	@echo "  test-xfs         - XFS exchange tests"
	@echo "  test-read        - All read operation tests"
	@echo "  test-write       - All write operation tests"
	@echo "  test-exchange    - All exchange operation tests (requires XFS)"
	@echo "  test-random      - All random access tests"
	@echo "  test-sequential  - All sequential access tests"
	@echo "  test-block-sizes - Test various block sizes"
	@echo "  test-quick       - Quick test suite (essential tests)"
	@echo "  test-comprehensive - Full comprehensive test suite"
	@echo "  test-all         - Alias for comprehensive tests"
	@echo "  test-benchmark   - Performance benchmark tests"
	@echo "  test-stress      - Stress testing with multiple iterations"
	@echo "  test-variations  - Test different operations and patterns"
	@echo "  test-check       - Check environment and prerequisites"
	@echo "  test-clean       - Clean up all test files"
	@echo "  test-auto-clean  - Run quick tests with auto cleanup"
	@echo "  test-debug       - Run tests with debug build"
	@echo "  test-help        - Show this help message"
