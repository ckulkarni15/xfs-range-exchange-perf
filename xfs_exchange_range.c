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
 * thread_mutex_lock - wrapper for pthread_mutex_lock
 * @mutex: mutex to lock
 *
 * Return: 0 on success, error code on failure
 */
static int thread_mutex_lock(pthread_mutex_t *mutex)
{
	return pthread_mutex_lock(mutex);
}

/**
 * thread_mutex_unlock - wrapper for pthread_mutex_unlock
 * @mutex: mutex to unlock
 *
 * Return: 0 on success, error code on failure
 */
static int thread_mutex_unlock(pthread_mutex_t *mutex)
{
	return pthread_mutex_unlock(mutex);
}

/**
 * thread_mutex_destroy - wrapper for pthread_mutex_destroy
 * @mutex: mutex to destroy
 *
 * Return: 0 on success, error code on failure
 */
static int thread_mutex_destroy(pthread_mutex_t *mutex)
{
	return pthread_mutex_destroy(mutex);
}

/**
 * thread_create - wrapper for pthread_create
 * @thread: pointer to thread identifier
 * @attr: thread attributes (NULL for defaults)
 * @start_routine: function to execute in new thread
 * @arg: argument to pass to start_routine
 *
 * Return: 0 on success, error code on failure
 */
static int thread_create(pthread_t *thread, const pthread_attr_t *attr,
			 void *(*start_routine)(void *), void *arg)
{
	return pthread_create(thread, attr, start_routine, arg);
}

/**
 * thread_join - wrapper for pthread_join
 * @thread: thread identifier to join
 * @retval: pointer to store thread return value (NULL if not needed)
 *
 * Return: 0 on success, error code on failure
 */
static int thread_join(pthread_t thread, void **retval)
{
	return pthread_join(thread, retval);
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

	thread_mutex_lock(data->exchange_mutex);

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
	thread_mutex_unlock(data->exchange_mutex);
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
	thread_mutex_lock(data->stats_mutex);
	*(data->total_bytes_processed) += stats.local_bytes;
	*(data->total_operations) += stats.local_ops;
	*(data->total_exchanges) += stats.local_exchanges;
	thread_mutex_unlock(data->stats_mutex);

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

/**
 * print_usage - display program usage information
 * @program_name: name of the program executable
 */
static void print_usage(const char *program_name)
{
	printf("Usage: %s [operation] [access_pattern] [block_size]\n",
	       program_name);
	printf("\nOperations:\n");
	printf("  read            - Perform read operations (default)\n");
	printf("  write           - Perform write operations\n");
	printf("  exchange        - Write operations with XFS range "
	       "exchange\n");
	printf("\nAccess Patterns:\n");
	printf("  random          - Random access with random block sizes "
	       "(default)\n");
	printf("  seq             - Sequential access with fixed block "
	       "size\n");
	printf("\nBlock Size (for sequential access):\n");
	printf("  Examples: 4K, 64K, 1M, 2M (with K/M/G suffix)\n");
	printf("  Range: %dK to %dK\n", MIN_BLOCK_SIZE / 1024,
	       MAX_BLOCK_SIZE / 1024);
	printf("\nExamples:\n");
	printf("  %s read random           # Random read (default)\n",
	       program_name);
	printf("  %s write seq 64K         # Sequential write, 64KB "
	       "blocks\n", program_name);
	printf("  %s exchange seq 1M       # Sequential exchange, 1MB "
	       "blocks\n", program_name);
	printf("\nNotes:\n");
	printf("- Block sizes are automatically aligned to 4KB for "
	       "O_DIRECT\n");
	printf("- Sequential mode starts from beginning of each thread's "
	       "region\n");
	printf("- Exchange features require Linux 6.9+ kernel\n");
}

/**
 * parse_command_line_args - parse and validate command line arguments
 * @argc: argument count
 * @argv: argument vector
 * @operation: output pointer for parsed operation type
 * @access_pattern: output pointer for parsed access pattern
 * @block_size: output pointer for parsed block size
 *
 * Return: 0 on success, 1 on error, -1 on help request
 */
static int parse_command_line_args(int argc, char *argv[],
				   io_operation_t *operation,
				   access_pattern_t *access_pattern,
				   size_t *block_size)
{
	/* Set defaults */
	*operation = IO_READ;
	*access_pattern = ACCESS_RANDOM;
	*block_size = 64 * 1024;

	/* Parse operation type */
	if (argc > 1) {
		if (strcmp(argv[1], "read") == 0) {
			*operation = IO_READ;
		} else if (strcmp(argv[1], "write") == 0) {
			*operation = IO_WRITE;
		} else if (strcmp(argv[1], "exchange") == 0) {
			*operation = IO_WRITE_EXCHANGE;
		} else if (strcmp(argv[1], "--help") == 0 ||
			   strcmp(argv[1], "-h") == 0) {
			print_usage(argv[0]);
			return -1;
		} else {
			fprintf(stderr, "Error: Invalid operation '%s'\n\n",
				argv[1]);
			print_usage(argv[0]);
			return 1;
		}
	}

	/* Parse access pattern */
	if (argc > 2) {
		if (strcmp(argv[2], "random") == 0) {
			*access_pattern = ACCESS_RANDOM;
		} else if (strcmp(argv[2], "seq") == 0) {
			*access_pattern = ACCESS_SEQUENTIAL;
		} else {
			fprintf(stderr, "Error: Invalid access pattern "
				"'%s'\n\n", argv[2]);
			print_usage(argv[0]);
			return 1;
		}
	}

	/* Parse block size for sequential access */
	if (argc > 3 && *access_pattern == ACCESS_SEQUENTIAL) {
		*block_size = parse_block_size(argv[3]);
		if (*block_size == 0)
			return 1;
	}

	return 0;
}

/**
 * setup_operation_parameters - configure operation names and file flags
 * @operation: I/O operation type
 * @access_pattern: access pattern type
 * @op_name: output pointer for operation name string
 * @access_name: output pointer for access pattern name string
 * @open_flags: output pointer for file open flags
 */
static void setup_operation_parameters(io_operation_t operation,
				       access_pattern_t access_pattern,
				       const char **op_name,
				       const char **access_name,
				       int *open_flags)
{
	switch (operation) {
	case IO_READ:
		*op_name = "READ";
		*open_flags = O_RDONLY | O_DIRECT;
		break;
	case IO_WRITE:
		*op_name = "WRITE";
		*open_flags = O_RDWR | O_DIRECT;
		break;
	case IO_WRITE_EXCHANGE:
		*op_name = "WRITE+EXCHANGE";
		*open_flags = O_RDWR | O_DIRECT;
		break;
	}

	switch (access_pattern) {
	case ACCESS_RANDOM:
		*access_name = "RANDOM";
		break;
	case ACCESS_SEQUENTIAL:
		*access_name = "SEQUENTIAL";
		break;
	}
}

/**
 * print_program_header - display program information and configuration
 * @op_name: operation name string
 * @access_name: access pattern name string
 * @access_pattern: access pattern enum for conditional display
 * @block_size: block size for sequential operations
 */
static void print_program_header(const char *op_name, const char *access_name,
				 access_pattern_t access_pattern,
				 size_t block_size)
{
	printf("Enhanced XFS I/O Test Program with Atomic Exchange "
	       "Features\n");
	printf("Operation: %s %s\n", access_name, op_name);
	printf("Threads: %d, Operations per thread: %d\n",
	       NUM_THREADS, NUM_OPERATIONS);

	if (access_pattern == ACCESS_RANDOM) {
		printf("Block size range: %d KB to %d KB\n",
		       MIN_BLOCK_SIZE / 1024, MAX_BLOCK_SIZE / 1024);
	} else {
		printf("Block size: %zu KB\n", block_size / 1024);
	}
	printf("File size: 1GB, divided into %d regions\n", NUM_THREADS);
}

/**
 * validate_xfs_requirements - check XFS capabilities for advanced operations
 * @operation: I/O operation type
 * @op_name: operation name for error messages
 * @xfs_caps: XFS capabilities structure
 *
 * Return: 0 if requirements are met, 1 on missing requirements
 */
static int validate_xfs_requirements(io_operation_t operation,
				     const char *op_name,
				     struct xfs_capabilities *xfs_caps)
{
	if (operation == IO_WRITE_EXCHANGE) {
		if (!xfs_caps->exchange_range_supported) {
			fprintf(stderr, "Error: %s mode requires "
				"XFS_IOC_EXCHANGE_RANGE support\n", op_name);
			fprintf(stderr, "This feature requires:\n");
			fprintf(stderr, "- XFS filesystem\n");
			fprintf(stderr, "- Linux kernel 6.9 or later\n");
			fprintf(stderr, "- Proper filesystem mount "
				"options\n");
			return 1;
		}
		printf("Exchange interval: every %d operations\n",
		       EXCHANGE_INTERVAL);
		printf("Temporary file: %s\n", TMP_FILE);
	}

	return 0;
}

/**
 * setup_test_file - create or validate the main test file
 *
 * Return: 0 on success, exits program on failure
 */
static int setup_test_file(void)
{
	struct stat file_stat;

	if (access(TEST_FILE, F_OK) != 0) {
		if (create_test_file(TEST_FILE, FILE_SIZE) < 0)
			exit(1);
	} else {
		/* Check if existing file has correct size */
		if (stat(TEST_FILE, &file_stat) == 0 &&
		    file_stat.st_size != FILE_SIZE) {
			printf("Existing file has wrong size, "
			       "recreating...\n");
			if (create_test_file(TEST_FILE, FILE_SIZE) < 0)
				exit(1);
		}
	}
	return 0;
}

/**
 * open_main_file - open the main test file with appropriate flags
 * @open_flags: file open flags based on operation type
 * @op_name: operation name for success message
 *
 * Return: file descriptor on success, exits program on failure
 */
static int open_main_file(int open_flags, const char *op_name)
{
	int fd;

	fd = open(TEST_FILE, open_flags);
	if (fd < 0) {
		fprintf(stderr, "FATAL: Failed to open test file with "
			"O_DIRECT: %s\n", strerror(errno));
		fprintf(stderr, "O_DIRECT is required for this program. "
			"Ensure:\n");
		fprintf(stderr, "1. File system supports O_DIRECT\n");
		fprintf(stderr, "2. File is on a regular file system "
			"(not tmpfs/ramfs)\n");
		fprintf(stderr, "3. Running with appropriate "
			"permissions\n");
		exit(1);
	}
	printf("File opened successfully with O_DIRECT for %s operations\n",
	       op_name);
	return fd;
}

/**
 * create_auxiliary_files - create temporary files as needed
 * @operation: I/O operation type
 * @tmp_fd: output pointer for temporary file descriptor
 *
 * Return: 0 on success, exits program on failure
 */
static int create_auxiliary_files(io_operation_t operation, int *tmp_fd)
{
	*tmp_fd = -1;

	/* Create temporary file for exchange operations */
	if (operation == IO_WRITE_EXCHANGE) {
		*tmp_fd = open(TMP_FILE, O_CREAT | O_RDWR | O_TRUNC | O_DIRECT,
			       0644);
		if (*tmp_fd < 0) {
			fprintf(stderr, "FATAL: Failed to create temporary "
				"file with O_DIRECT: %s\n", strerror(errno));
			exit(1);
		}

		if (ftruncate(*tmp_fd, FILE_SIZE) < 0) {
			fprintf(stderr, "FATAL: Failed to resize temporary "
				"file: %s\n", strerror(errno));
			close(*tmp_fd);
			exit(1);
		}
		printf("Temporary file created: %s\n", TMP_FILE);
	}

	return 0;
}

/**
 * validate_file_and_regions - validate file size and thread region setup
 * @fd: main file descriptor
 * @access_pattern: access pattern for validation
 * @block_size: block size for sequential access validation
 * @region_size: output pointer for calculated region size
 *
 * Return: 0 on success, 1 on validation failure
 */
static int validate_file_and_regions(int fd, access_pattern_t access_pattern,
				     size_t block_size, off_t *region_size)
{
	struct stat file_stat;

	if (fstat(fd, &file_stat) < 0) {
		perror("Failed to get file stats");
		return 1;
	}

	printf("Actual file size: %ld bytes (%.2f GB)\n",
	       file_stat.st_size,
	       (double)file_stat.st_size / (1024 * 1024 * 1024));

	/* Calculate region size for each thread */
	*region_size = file_stat.st_size / NUM_THREADS;
	*region_size = (*region_size / ALIGNMENT) * ALIGNMENT;

	/* Validate block size for sequential access */
	if (access_pattern == ACCESS_SEQUENTIAL &&
	    (off_t)block_size > *region_size) {
		fprintf(stderr, "Error: Block size %zu larger than thread "
			"region %ld\n", block_size, *region_size);
		fprintf(stderr, "Maximum block size for %d threads: %ld "
			"bytes\n", NUM_THREADS, *region_size);
		return 1;
	}

	return 0;
}

/**
 * initialize_thread_data - set up thread data structures
 * @thread_data: array of thread data structures
 * @fd: main file descriptor
 * @tmp_fd: temporary file descriptor (-1 if not used)
 * @operation: I/O operation type
 * @access_pattern: access pattern type
 * @block_size: block size for operations
 * @region_size: size of each thread's file region
 * @file_size: total file size for last thread adjustment
 * @stats_mutex: mutex for statistics synchronization
 * @exchange_mutex: mutex for exchange operation synchronization
 * @global_stats: array of global statistics variables
 */
static void initialize_thread_data(struct thread_data *thread_data, int fd,
				   int tmp_fd, io_operation_t operation,
				   access_pattern_t access_pattern,
				   size_t block_size, off_t region_size,
				   off_t file_size,
				   pthread_mutex_t *stats_mutex,
				   pthread_mutex_t *exchange_mutex,
				   long *global_stats)
{
	int i;

	for (i = 0; i < NUM_THREADS; i++) {
		thread_data[i].thread_id = i;
		thread_data[i].fd = fd;
		thread_data[i].tmp_fd = tmp_fd;
		thread_data[i].region_start = i * region_size;
		thread_data[i].region_size = region_size;
		thread_data[i].operation = operation;
		thread_data[i].access_pattern = access_pattern;
		thread_data[i].block_size = block_size;
		thread_data[i].stats_mutex = stats_mutex;
		thread_data[i].exchange_mutex = exchange_mutex;
		thread_data[i].total_bytes_processed = &global_stats[0];
		thread_data[i].total_operations = &global_stats[1];
		thread_data[i].total_exchanges = &global_stats[2];

		/* Adjust last thread's region to cover any remainder */
		if (i == NUM_THREADS - 1)
			thread_data[i].region_size = file_size -
						     thread_data[i].region_start;
	}
}

/**
 * print_thread_regions - display thread region assignments
 * @thread_data: array of thread data structures
 */
static void print_thread_regions(struct thread_data *thread_data)
{
	int i;

	printf("\nRegion allocation:\n");
	for (i = 0; i < NUM_THREADS; i++) {
		printf("Thread %d: Bytes %ld - %ld (%.2f MB)\n", i,
		       thread_data[i].region_start,
		       thread_data[i].region_start +
		       thread_data[i].region_size - 1,
		       (double)thread_data[i].region_size / (1024 * 1024));
	}
}

/**
 * execute_thread_workload - create and run worker threads
 * @thread_data: array of initialized thread data structures
 * @start_time: output pointer for start timestamp
 * @end_time: output pointer for end timestamp
 *
 * Return: 0 on success, exits program on thread creation failure
 */
static int execute_thread_workload(struct thread_data *thread_data,
				   struct timespec *start_time,
				   struct timespec *end_time)
{
	pthread_t threads[NUM_THREADS];
	int i;

	/* Start high-precision timing */
	clock_gettime(CLOCK_MONOTONIC, start_time);

	/* Create threads */
	printf("\nStarting %d threads...\n", NUM_THREADS);
	for (i = 0; i < NUM_THREADS; i++) {
		if (thread_create(&threads[i], NULL, worker_thread,
				   &thread_data[i]) != 0) {
			fprintf(stderr, "Failed to create thread %d\n", i);
			exit(1);
		}
	}

	/* Wait for all threads to complete */
	for (i = 0; i < NUM_THREADS; i++)
		thread_join(threads[i], NULL);

	/* End timing */
	clock_gettime(CLOCK_MONOTONIC, end_time);

	return 0;
}

/**
 * print_final_statistics - display comprehensive program results
 * @operation: I/O operation type for result formatting
 * @op_name: operation name string
 * @access_name: access pattern name string
 * @access_pattern: access pattern enum for conditional display
 * @block_size: block size for sequential operations
 * @total_ops: total operations completed across all threads
 * @total_bytes: total bytes processed across all threads
 * @total_exchanges: total exchange operations completed
 * @elapsed_time: total execution time in seconds
 */
static void print_final_statistics(io_operation_t operation,
				   const char *op_name,
				   const char *access_name,
				   access_pattern_t access_pattern,
				   size_t block_size, long total_ops,
				   long total_bytes, long total_exchanges,
				   double elapsed_time)
{
	printf("\n=== RESULTS ===\n");
	printf("Operation: %s %s\n", access_name, op_name);

	if (access_pattern == ACCESS_SEQUENTIAL) {
		printf("Block Size: %zu bytes (%.1f KB)\n",
		       block_size, (double)block_size / 1024);
	}

	printf("Total operations: %ld\n", total_ops);
	printf("Total bytes %s: %ld (%.2f MB)\n",
	       (operation == IO_READ) ? "read" : "written", total_bytes,
	       (double)total_bytes / (1024 * 1024));

	if (operation == IO_WRITE_EXCHANGE) {
		printf("Total exchanges: %ld\n", total_exchanges);
		printf("Exchange ratio: %.2f%% of operations\n",
		       total_ops > 0 ?
		       (double)total_exchanges * 100 / total_ops : 0);
	}

	printf("Execution time: %.3f seconds\n", elapsed_time);

	if (elapsed_time > 0) {
		printf("Average throughput: %.2f MB/s\n",
		       ((double)total_bytes / (1024 * 1024)) / elapsed_time);
		printf("Average IOPS: %.2f operations/second\n",
		       (double)total_ops / elapsed_time);
		printf("Average latency: %.3f ms/operation\n",
		       (elapsed_time * 1000.0) / total_ops);

		if ((operation == IO_WRITE_EXCHANGE) &&
		    total_exchanges > 0) {
			printf("Average exchange rate: %.2f "
			       "exchanges/second\n",
			       (double)total_exchanges / elapsed_time);
		}
	}
}

/**
 * cleanup_resources - clean up files and synchronization objects
 * @fd: main file descriptor
 * @tmp_fd: temporary file descriptor (-1 if not used)
 * @stats_mutex: statistics mutex to destroy
 * @exchange_mutex: exchange mutex to destroy
 */
static void cleanup_resources(int fd, int tmp_fd,
			      pthread_mutex_t *stats_mutex,
			      pthread_mutex_t *exchange_mutex)
{
	close(fd);

	if (tmp_fd >= 0) {
		close(tmp_fd);
		printf("Removing temporary file: %s\n", TMP_FILE);
		unlink(TMP_FILE);
	}

	thread_mutex_destroy(stats_mutex);
	thread_mutex_destroy(exchange_mutex);
}

/**
 * main - enhanced XFS I/O test program main entry point
 * @argc: argument count
 * @argv: argument vector
 *
 * Return: 0 on successful completion, 1 on error
 */
int main(int argc, char *argv[])
{
	pthread_mutex_t stats_mutex = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_t exchange_mutex = PTHREAD_MUTEX_INITIALIZER;
	struct thread_data thread_data[NUM_THREADS];
	long global_stats[3] = {0, 0, 0};  /* bytes, ops, exchanges */
	struct timespec start_time, end_time;
	struct xfs_capabilities xfs_caps;
	io_operation_t operation;
	access_pattern_t access_pattern;
	size_t block_size;
	double elapsed_time;
	const char *op_name, *access_name;
	off_t region_size;
	int open_flags;
	int tmp_fd;
	int fd;
	int ret;

	/* Step 1: Command line argument parsing */
	ret = parse_command_line_args(argc, argv, &operation, &access_pattern,
				      &block_size);
	if (ret != 0)
		return (ret == -1) ? 0 : ret;

	/* Step 2: Operation parameter setup */
	setup_operation_parameters(operation, access_pattern, &op_name,
				   &access_name, &open_flags);

	/* Step 3: Program header and configuration display */
	print_program_header(op_name, access_name, access_pattern, block_size);

	/* Step 4: XFS capability detection and validation */
	printf("\n=== XFS CAPABILITY DETECTION ===\n");
	if (detect_xfs_capabilities(".", &xfs_caps) == 0) {
		printf("Filesystem block size: %u bytes\n",
		       xfs_caps.filesystem_block_size);
		printf("Filesystem type: %s\n", xfs_caps.filesystem_type);
	} else {
		printf("Warning: Could not detect XFS capabilities\n");
	}

	if (validate_xfs_requirements(operation, op_name, &xfs_caps) != 0)
		return 1;

	print_system_info();

	/* Step 5: Random number generator initialization */
	srand(time(NULL));

	/* Step 6: Test file setup and validation */
	setup_test_file();

	/* Step 7: Main file opening */
	fd = open_main_file(open_flags, op_name);

	/* Step 8: Auxiliary file creation */
	create_auxiliary_files(operation, &tmp_fd);

	/* Step 9: File size validation and region calculation */
	if (validate_file_and_regions(fd, access_pattern, block_size,
				      &region_size) != 0) {
		cleanup_resources(fd, tmp_fd, &stats_mutex, &exchange_mutex);
		return 1;
	}

	/* Step 10: Thread data structure initialization */
	initialize_thread_data(thread_data, fd, tmp_fd, operation,
			       access_pattern, block_size, region_size,
			       FILE_SIZE, &stats_mutex, &exchange_mutex,
			       global_stats);

	/* Step 11: Display thread region assignments */
	print_thread_regions(thread_data);

	/* Step 12: Thread execution and timing */
	execute_thread_workload(thread_data, &start_time, &end_time);

	/* Step 13: Results calculation and display */
	elapsed_time = (end_time.tv_sec - start_time.tv_sec) +
		       (end_time.tv_nsec - start_time.tv_nsec) / 1000000000.0;

	print_final_statistics(operation, op_name, access_name, access_pattern,
			       block_size, global_stats[1], global_stats[0],
			       global_stats[2], elapsed_time);

	/* Step 14: Resource cleanup */
	cleanup_resources(fd, tmp_fd, &stats_mutex, &exchange_mutex);

	printf("\nProgram completed successfully\n");
	printf("Note: Remove test file '%s' manually if no longer needed\n",
	       TEST_FILE);

	return 0;
}
