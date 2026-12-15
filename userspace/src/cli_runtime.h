/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cli_runtime.h - helpers that keep the CLI TS reader off blocking I/O.
 *
 * The stats writer owns a thread that writes the periodic status lines. The
 * TS reader only stores the latest snapshot under a mutex, so a stderr pipe
 * or file that blocks cannot stop the SPIDEV reads; intermediate snapshots
 * are dropped and the latest is written when the sink accepts it.
 */
#ifndef CXD2880_CLI_RUNTIME_H
#define CXD2880_CLI_RUNTIME_H

#include <pthread.h>
#include <stddef.h>

#define CXD2880_CLI_STATS_LINE 8192

struct cxd2880_cli_stats_writer {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	pthread_t thread;
	int fd;
	int started;
	int pending;
	int stop;
	int finished;
	char line[CXD2880_CLI_STATS_LINE];
};

/* Start the writer thread for @fd (usually STDERR_FILENO). 0 or -errno. */
int cxd2880_cli_stats_writer_init(struct cxd2880_cli_stats_writer *w, int fd);

/* Replace the pending line; never waits for @fd. */
void cxd2880_cli_stats_writer_post(struct cxd2880_cli_stats_writer *w,
				   const char *line);

/*
 * Flush the last line and join the thread. If the output sink stays blocked
 * in write(2), the writer is cancelled after a short grace period so a
 * stopped TS reader can still exit.
 */
void cxd2880_cli_stats_writer_stop(struct cxd2880_cli_stats_writer *w);

/*
 * Best-effort enlargement of a pipe such as stdout. Returns 0 when the pipe
 * is at least @bytes, -errno on failure, or -ENOTSUP where F_SETPIPE_SZ does
 * not exist.
 */
int cxd2880_cli_enlarge_pipe(int fd, int bytes);

#endif /* CXD2880_CLI_RUNTIME_H */
