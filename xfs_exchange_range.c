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

/**
 * calculate_random_access_params - calculate parameters for random access
 * @data: thread data containing region information
 * @stats: thread statistics for random seed
 * @local_offset: output pointer for calculated local offset
 * @block_size: output pointer for calculated block size
 */
static void calculate_random_access_params(struct thread_data *data,
					   struct thread_stats *stats,
					   off_t *local_offset,
					   size_t *block_size)
{
	off_t max_local_offset;

	*block_size = get_random_block_size();
	max_local_offset = data->region_size - (off_t)*block_size;
	*local_offset = 0;

	if (max_local_offset > 0) {
		*local_offset = (off_t)(((double)rand_r(&stats->seed) /
					 RAND_MAX) * max_local_offset);
		/* Align offset to page boundary for O_DIRECT */
		*local_offset = (*local_offset / ALIGNMENT) * ALIGNMENT;
	}
}


/**
 * calculate_sequential_access_params - calculate sequential access parameters
 * @data: thread data containing block size and region info
 * @operation_num: current operation number for sequence calculation
 * @local_offset: output pointer for calculated local offset
 * @block_size: output pointer for calculated block size
 */
static void calculate_sequential_access_params(struct thread_data *data,
					       int operation_num,
					       off_t *local_offset,
					       size_t *block_size)
{
	size_t req_size = data->block_size;
	off_t offset = (off_t)(operation_num * req_size);
	size_t adj_size;

	/*
	 * Wrap offset back into region if it exceeds region_size
	 * (simulate sequential wraparound)
	 */
	offset %= data->region_size;

	/* Align offset down to nearest multiple of ALIGNMENT */
	offset = (offset / ALIGNMENT) * ALIGNMENT;

	/* Assign defaults: full block size and aligned offset */
	*local_offset = offset;
	*block_size = req_size;

	/* Early return if block fits within region boundary */
	if (offset + (off_t)req_size <= data->region_size)
		return;

	/*
	 * Block would cross region boundary, shrink it to fit
	 */
	adj_size = data->region_size - offset;

	/* Align down to nearest boundary */
	adj_size = (adj_size / ALIGNMENT) * ALIGNMENT;

	if (adj_size > 0) {
		/* Use adjusted aligned size */
		*block_size = adj_size;
		return;
	}

	/*
	 * Edge case: alignment reduced size to 0
	 * Restart at beginning of region
	 */
	*local_offset = 0;
	*block_size = data->block_size;

	/* If block size still larger than region, shrink */
	if ((off_t)*block_size > data->region_size) {
		*block_size = (data->region_size / ALIGNMENT) *
			      ALIGNMENT;
	}
}

/**
 * prepare_write_buffer - fill buffer with unique data pattern
 * @buffer: buffer to fill with pattern
 * @block_size: size of data to pattern
 * @thread_id: thread identifier for pattern uniqueness
 * @operation_num: operation number for pattern variation
 * @absolute_offset: file offset for pattern uniqueness
 */
static void prepare_write_buffer(char *buffer, size_t block_size,
				 int thread_id, int operation_num,
				 off_t absolute_offset)
{
	uint32_t pattern;
	size_t j;

	pattern = (thread_id << 24) | (operation_num << 8) |
		  (absolute_offset & 0xFF);

	for (j = 0; j < block_size; j += 4)
		*(uint32_t *)(buffer + j) = pattern + j;
}

/**
 * handle_exchange_operation - process XFS range exchange if needed
 * @data: thread data with file descriptors and synchronization
 * @stats: thread statistics for tracking exchanges
 * @operation_num: current operation number for interval checking
 * @absolute_offset: file offset for exchange operation
 * @block_size: size of data to exchange
 * @bytes_processed: bytes from previous write operation
 */
static void handle_exchange_operation(struct thread_data *data,
				      struct thread_stats *stats,
				      int operation_num,
				      off_t absolute_offset,
				      size_t block_size,
				      ssize_t bytes_processed)
{
	struct xfs_exchange_range exchange_req;

	if (data->operation != IO_WRITE_EXCHANGE || bytes_processed <= 0 ||
	    (operation_num % EXCHANGE_INTERVAL != 0))
		return;

	pthread_mutex_lock(data->exchange_mutex);

	memset(&exchange_req, 0, sizeof(exchange_req));
	exchange_req.file1_fd = data->tmp_fd;
	exchange_req.file1_offset = absolute_offset;
	exchange_req.file2_offset = absolute_offset;
	exchange_req.length = block_size;

	exchange_req.flags = XFS_EXCHANGE_RANGE_DSYNC |
		XFS_EXCHANGE_RANGE_FILE1_WRITTEN;

	if (ioctl(data->fd, XFS_IOC_EXCHANGE_RANGE, &exchange_req) < 0) {
		fprintf(stderr, "Thread %d: XFS_IOC_EXCHANGE_RANGE failed at "
				"offset %ld: %s\n", data->thread_id, absolute_offset,
				strerror(errno));
		goto out;
	}

	stats->local_exchanges++;
	printf("Thread %d: Exchanged %zu bytes at offset %ld\n",
			data->thread_id, block_size, absolute_offset);
out:
	pthread_mutex_unlock(data->exchange_mutex);
}

/**
 * execute_standard_io_operations - perform standard I/O operations
 * @data: thread data containing operation parameters
 * @buffer: aligned buffer for I/O operations
 * @stats: thread statistics for tracking
 * @op_name: operation name for progress reporting
 * @access_name: access pattern name for progress reporting
 * @operation_num: current operation number
 */
static void execute_standard_io_operations(struct thread_data *data,
					   char *buffer,
					   struct thread_stats *stats,
					   const char *op_name,
					   const char *access_name,
					   int operation_num)
{
	off_t local_offset, absolute_offset;
	size_t block_size;
	ssize_t bytes_processed, ret;

	/* Calculate access parameters based on pattern */
	if (data->access_pattern == ACCESS_RANDOM) {
		calculate_random_access_params(data, stats, &local_offset,
					       &block_size);
	} else {
		calculate_sequential_access_params(data, operation_num,
						   &local_offset, &block_size);
	}

	/* Calculate absolute file offset from thread region */
	absolute_offset = data->region_start + local_offset;

	/* Prepare write buffer with unique pattern */
	if (data->operation == IO_WRITE || data->operation == IO_WRITE_EXCHANGE) {
		prepare_write_buffer(buffer, block_size, data->thread_id,
				     operation_num, absolute_offset);
	}

	/* Execute the I/O operation */
	switch (data->operation) {
	case IO_READ:
		ret = pread(data->fd, buffer, block_size, absolute_offset);
		break;
	case IO_WRITE:
		ret = pwrite(data->fd, buffer, block_size, absolute_offset);
		break;
	case IO_WRITE_EXCHANGE:
		ret = pwrite(data->tmp_fd, buffer, block_size, absolute_offset);
		break;
	default:
		ret = -1;
		break;
	}

	bytes_processed = ret;

	/* Handle XFS atomic exchange operations */
	handle_exchange_operation(data, stats, operation_num, absolute_offset,
				  block_size, bytes_processed);

	/* Validate I/O result and update statistics */
	if (bytes_processed < 0) {
		fprintf(stderr, "Thread %d: %s error at offset %ld: %s\n",
			data->thread_id, op_name, absolute_offset,
			strerror(errno));
		return;
	}

	if (bytes_processed != (ssize_t)block_size) {
		fprintf(stderr, "Thread %d: Partial %s at offset %ld: "
			"%zd/%zu bytes\n", data->thread_id, op_name,
			absolute_offset, bytes_processed, block_size);
	}

	stats->local_bytes += bytes_processed;
	stats->local_ops++;

	if (operation_num % 20 == 0) {
		printf("Thread %d: Op %d - %s %s %zd bytes at offset %ld "
		       "(local: %ld)\n", data->thread_id, operation_num,
		       access_name, op_name, bytes_processed,
		       absolute_offset, local_offset);
	}
}

/**
 * worker_thread - main worker thread function for I/O operations
 * @arg: pointer to thread_data structure with thread configuration
 *
 * Return: NULL on completion
 */
static void *worker_thread(void *arg)
{
	struct thread_data *data = (struct thread_data *)arg;
	struct thread_stats stats;
	const char *op_name = NULL, *access_name = NULL;
	struct timespec op_start;
	char *buffer;
	int i;

	/* Initialize thread-local statistics and timing */
	memset(&stats, 0, sizeof(stats));
	stats.seed = time(NULL) + data->thread_id;
	clock_gettime(CLOCK_MONOTONIC, &stats.start_time);

	/* Get human-readable operation and access pattern names */
	switch (data->operation) {
	case IO_READ:
		op_name = "READ";
		break;
	case IO_WRITE:
		op_name = "WRITE";
		break;
	case IO_WRITE_EXCHANGE:
		op_name = "WRITE+EXCHANGE";
		break;
	default:
		op_name = "NULL";
		break;
	}

	switch (data->access_pattern) {
	case ACCESS_RANDOM:
		access_name = "RANDOM";
		break;
	case ACCESS_SEQUENTIAL:
		access_name = "SEQUENTIAL";
		break;
	default:
		op_name = "NULL";
		break;
	}

	/* Allocate O_DIRECT aligned buffer for I/O operations */
	if (posix_memalign((void **)&buffer, ALIGNMENT, MAX_BLOCK_SIZE) != 0) {
		fprintf(stderr, "Thread %d: Failed to allocate aligned "
			"buffer\n", data->thread_id);
		return NULL;
	}

	/* Display thread startup information */
	printf("Thread %d started (%s %s) - Region: %ld to %ld (%.2f MB)\n",
	       data->thread_id, access_name, op_name, data->region_start,
	       data->region_start + data->region_size - 1,
	       (double)data->region_size / (1024 * 1024));

	/* Execute main I/O operation loop */
	for (i = 0; i < NUM_OPERATIONS; i++) {
		struct timespec op_end;

		/* Start timing for latency measurement */
		clock_gettime(CLOCK_MONOTONIC, &op_start);

		execute_standard_io_operations(data, buffer, &stats, op_name,
					       access_name, i);

		/* Update latency statistics */

		clock_gettime(CLOCK_MONOTONIC, &op_end);
		stats.total_latency += (op_end.tv_sec - op_start.tv_sec) +
			(op_end.tv_nsec - op_start.tv_nsec) /
			1000000000.0;
	}

	/* Merge thread statistics into global counters */
	pthread_mutex_lock(data->stats_mutex);
	data->total_bytes_processed += stats.local_bytes;
	data->total_operations += stats.local_ops;
	data->total_exchanges += stats.local_exchanges;
	pthread_mutex_unlock(data->stats_mutex);

	/* Display final thread completion summary */
	printf("Thread %d completed: %ld operations, %ld bytes %s, "
	       "%ld exchanges (%.2f MB)\n",
	       data->thread_id, stats.local_ops, stats.local_bytes,
	       (data->operation == IO_READ) ? "read" : "written",
	       stats.local_exchanges,
	       (double)stats.local_bytes / (1024 * 1024));

	free(buffer);
	return NULL;
}
