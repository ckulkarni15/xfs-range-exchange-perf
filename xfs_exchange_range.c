/*
 * Enhanced XFS I/O Test with Modern Atomic Exchange Features
 *
 * This program tests XFS atomic file content exchange capabilities introduced
 * in Linux 6.9+ kernels, focusing on XFS_IOC_EXCHANGE_RANGE functionality.
 *
 * Features:
 * - Traditional read/write operations with O_DIRECT
 * - Atomic range exchange for safe file updates
 * - Modern XFS capability detection
 * - Multi-threaded testing with proper synchronization
 */

#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <errno.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <linux/types.h>
#include <stdbool.h>

/* XFS Modern Exchange Range definitions - Linux 6.9+ */
#define XFS_IOC_EXCHANGE_RANGE	_IOW('X', 129, struct xfs_exchange_range)

/* Enhanced structure with modern flags */
struct xfs_exchange_range {
	__s32	file1_fd;
	__u32	pad;
	__u64	file1_offset;
	__u64	file2_offset;
	__u64	length;
	__u64	flags;
};

/* Modern XFS Exchange Flags - based on Linux 6.9+ kernel */
#define XFS_EXCHANGE_RANGE_TO_EOF		(1ULL << 0)
#define XFS_EXCHANGE_RANGE_DSYNC		(1ULL << 1)
#define XFS_EXCHANGE_RANGE_DRY_RUN		(1ULL << 2)
#define XFS_EXCHANGE_RANGE_FILE1_WRITTEN	(1ULL << 3)
#define XFS_EXCHANGE_RANGE_NONATOMIC		(1ULL << 4)
#define XFS_EXCHANGE_RANGE_SKIP_HOLES		(1ULL << 5)

#define NUM_THREADS		4
#define MIN_BLOCK_SIZE		(4 * 1024)
#define MAX_BLOCK_SIZE		(1024 * 1024)
#define NUM_OPERATIONS		100
#define TEST_FILE		"xfs_exchange_range.dat"
#define TMP_FILE		"xfs_io_tmp.dat"
#define FILE_SIZE		(1024LL * 1024 * 1024)
#define ALIGNMENT		4096
#define EXCHANGE_INTERVAL	20

/* Operation types */
typedef enum {
	IO_READ = 0,
	IO_WRITE = 1,
	IO_WRITE_EXCHANGE = 2,
} io_operation_t;

typedef enum {
	ACCESS_RANDOM = 0,
	ACCESS_SEQUENTIAL = 1,
} access_pattern_t;

/* Thread data structure */
struct thread_data {
	pthread_mutex_t *exchange_mutex;
	long *total_bytes_processed;
	pthread_mutex_t *stats_mutex;
	long *total_exchanges;
	long *total_operations;
	access_pattern_t access_pattern;
	io_operation_t operation;
	off_t region_start;
	off_t region_size;
	size_t block_size;
	int thread_id;
	int tmp_fd;
	int fd;
};

struct thread_stats {
	long local_bytes;
	long local_ops;
	long local_exchanges;
	unsigned int seed;
	struct timespec start_time;
	struct timespec last_op_time;
	double total_latency;
};

/* XFS feature detection structure */
struct xfs_capabilities {
	bool exchange_range_supported;
	bool atomic_writes_supported;
	bool reflink_supported;
	__u32 filesystem_block_size;
	char filesystem_type[32];
};

/**
 * random_range - generate random number within specified range
 * @min: minimum value (inclusive)
 * @max: maximum value (inclusive)
 *
 * Return: random integer between min and max
 */
static int random_range(int min, int max)
{
	return min + (rand() % (max - min + 1));
}

/**
 * get_random_block_size - generate random block size for I/O operations
 *
 * Return: random block size aligned to MIN_BLOCK_SIZE boundary
 */
static size_t get_random_block_size(void)
{
	int blocks;

	blocks = random_range(1, MAX_BLOCK_SIZE / MIN_BLOCK_SIZE);
	return blocks * MIN_BLOCK_SIZE;
}

/**
 * parse_block_size - parse block size string with unit suffixes
 * @size_str: string containing size with optional K/M/G suffix
 *
 * Return: parsed size in bytes, 0 on error
 */
static size_t parse_block_size(const char *size_str)
{
	size_t block_size = 0;
	char unit = 0;
	int parsed;

	parsed = sscanf(size_str, "%zu%c", &block_size, &unit);

	if (parsed >= 1) {
		if (parsed == 2) {
			switch (unit) {
			case 'k':
			case 'K':
				block_size *= 1024;
				break;
			case 'm':
			case 'M':
				block_size *= 1024 * 1024;
				break;
			case 'g':
			case 'G':
				block_size *= 1024 * 1024 * 1024;
				break;
			default:
				fprintf(stderr, "Invalid unit '%c'. "
					"Use K, M, or G\n", unit);
				return 0;
			}
		}

		/* Align to 4KB boundary for O_DIRECT */
		if (block_size % ALIGNMENT != 0) {
			block_size = ((block_size + ALIGNMENT - 1) /
				      ALIGNMENT) * ALIGNMENT;
			printf("Block size aligned to %zu bytes for "
			       "O_DIRECT\n", block_size);
		}

		/* Validate range */
		if (block_size < MIN_BLOCK_SIZE) {
			fprintf(stderr, "Block size %zu too small, "
				"minimum is %d bytes\n", block_size,
				MIN_BLOCK_SIZE);
			return 0;
		}
		if (block_size > MAX_BLOCK_SIZE) {
			fprintf(stderr, "Block size %zu too large, "
				"maximum is %d bytes\n", block_size,
				MAX_BLOCK_SIZE);
			return 0;
		}

		return block_size;
	}

	fprintf(stderr, "Invalid block size format: %s\n", size_str);
	fprintf(stderr, "Use format like: 4K, 64K, 1M, etc.\n");
	return 0;
}

/**
 * allocate_aligned_buffer - allocate memory aligned for O_DIRECT
 * @size: size of buffer to allocate
 *
 * Return: pointer to aligned buffer, NULL on failure
 */
static void *allocate_aligned_buffer(size_t size)
{
	void *buffer = NULL;

	if (posix_memalign(&buffer, ALIGNMENT, size) != 0)
		return NULL;
	return buffer;
}

/**
 * print_system_info - display system information relevant to testing
 */
static void print_system_info(void)
{
	printf("\n=== SYSTEM INFO ===\n");
	printf("Page size: %ld bytes\n", sysconf(_SC_PAGESIZE));
	printf("O_DIRECT alignment: %d bytes\n", ALIGNMENT);
	printf("O_DIRECT: REQUIRED for this program\n");
	printf("==================\n\n");
}

/**
 * create_test_file - create test file with specified size
 * @filename: path to test file
 * @size: size of file to create
 *
 * Return: 0 on success, -1 on failure
 */
static int create_test_file(const char *filename, off_t size)
{
	const size_t buffer_size = 1024 * 1024;
	off_t written = 0;
	ssize_t to_write, ret;
	char *buffer;
	size_t i;
	int chunk = 0, fd;

	fd = open(filename, O_CREAT | O_WRONLY | O_TRUNC | O_DIRECT, 0644);
	if (fd < 0) {
		fprintf(stderr, "FATAL: Failed to create test file with "
			"O_DIRECT: %s\n", strerror(errno));
		fprintf(stderr, "O_DIRECT is required. Ensure file system "
			"supports direct I/O.\n");
		return -1;
	}

	printf("Creating 1GB test file %s...\n", filename);

	buffer = allocate_aligned_buffer(buffer_size);
	if (!buffer) {
		close(fd);
		return -1;
	}

	/* Fill buffer with a pattern that varies by position */
	for (i = 0; i < buffer_size; i++)
		buffer[i] = (i / 1024) % 256;

	while (written < size) {
		to_write = (size - written > (off_t)buffer_size) ?
			   (ssize_t)buffer_size : (ssize_t)(size - written);

		/* Modify pattern for each chunk to make data unique */
		for (i = 0; i < (size_t)to_write; i += 1024)
			buffer[i] = chunk % 256;

		ret = write(fd, buffer, to_write);
		if (ret < 0) {
			perror("Failed to write test file");
			free(buffer);
			close(fd);
			return -1;
		}
		written += ret;
		chunk++;

		if (chunk % 100 == 0) {
			printf("Progress: %.1f%% (%ld MB)\n",
			       (double)written * 100 / size,
			       written / (1024 * 1024));
		}
	}

	free(buffer);
	close(fd);
	printf("1GB test file created successfully\n");
	return 0;
}


/**
 * detect_xfs_capabilities - detect available XFS features on filesystem
 * @filepath: path to test for XFS capabilities
 * @caps: structure to store detected capabilities
 *
 * Return: 0 on success, -1 on failure
 */
static int detect_xfs_capabilities(const char *filepath,
				   struct xfs_capabilities *caps)
{
	struct xfs_exchange_range exchange_req;
	struct stat sb;
	char test_data[4096];
	int test_fd, fd, ret;

	memset(caps, 0, sizeof(struct xfs_capabilities));
	memset(test_data, 0, sizeof(test_data));

	/* Get basic filesystem info */
	if (stat(filepath, &sb) < 0)
		return -1;

	caps->filesystem_block_size = sb.st_blksize;

	/* Test XFS_IOC_EXCHANGE_RANGE support */
	fd = open("./xfs_test_exchange_main", O_CREAT | O_RDWR | O_TRUNC, 0644);
	if (fd < 0)
		return -1;

	/* Test XFS_IOC_EXCHANGE_RANGE support */
	write(fd, test_data, 4096);
	test_fd = open("./xfs_test_exchange_tmp", O_CREAT | O_RDWR | O_TRUNC,
		       0644);
	if (test_fd >= 0) {
		write(test_fd, test_data, 4096);

		memset(&exchange_req, 0, sizeof(exchange_req));
		exchange_req.file1_fd = test_fd;
		exchange_req.file1_offset = 0;
		exchange_req.file2_offset = 0;
		exchange_req.length = 4096;
		exchange_req.flags = XFS_EXCHANGE_RANGE_DRY_RUN;

		ret = ioctl(fd, XFS_IOC_EXCHANGE_RANGE, &exchange_req);
		if (ret == 0) {
			caps->exchange_range_supported = true;
			printf("XFS_IOC_EXCHANGE_RANGE: Supported\n");
		} else {
			printf("XFS_IOC_EXCHANGE_RANGE: Not supported (%s)\n",
			       strerror(errno));
		}

		close(test_fd);
		unlink("./xfs_test_exchange_tmp");
	}

	close(fd);
	unlink("./xfs_test_exchange_main");
	snprintf(caps->filesystem_type, sizeof(caps->filesystem_type), "XFS");

	return 0;
}
