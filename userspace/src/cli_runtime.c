// SPDX-License-Identifier: GPL-2.0
/* CLI runtime helpers; see cli_runtime.h. */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cli_runtime.h"

static void *writer_main(void *arg)
{
	struct cxd2880_cli_stats_writer *w = arg;

	pthread_mutex_lock(&w->lock);
	for (;;) {
		char line[CXD2880_CLI_STATS_LINE];
		size_t len, done = 0;

		while (!w->pending && !w->stop)
			pthread_cond_wait(&w->cond, &w->lock);
		if (!w->pending && w->stop)
			break;
		memcpy(line, w->line, sizeof(line));
		w->pending = 0;
		pthread_mutex_unlock(&w->lock);

		len = strlen(line);
		while (done < len) {
			ssize_t n = write(w->fd, line + done, len - done);

			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (n == 0)
				break;
			done += (size_t)n;
		}
		pthread_mutex_lock(&w->lock);
	}
	w->finished = 1;
	pthread_cond_signal(&w->cond);
	pthread_mutex_unlock(&w->lock);
	return NULL;
}

static void deadline_after_ms(struct timespec *ts, long ms)
{
	clock_gettime(CLOCK_REALTIME, ts);
	ts->tv_sec += ms / 1000;
	ts->tv_nsec += (ms % 1000) * 1000000L;
	if (ts->tv_nsec >= 1000000000L) {
		ts->tv_sec++;
		ts->tv_nsec -= 1000000000L;
	}
}

int cxd2880_cli_stats_writer_init(struct cxd2880_cli_stats_writer *w, int fd)
{
	int ret;

	if (!w || fd < 0)
		return -EINVAL;
	memset(w, 0, sizeof(*w));
	w->fd = fd;
	ret = pthread_mutex_init(&w->lock, NULL);
	if (ret) {
		memset(w, 0, sizeof(*w));
		return -ret;
	}
	ret = pthread_cond_init(&w->cond, NULL);
	if (ret) {
		pthread_mutex_destroy(&w->lock);
		memset(w, 0, sizeof(*w));
		return -ret;
	}
	ret = pthread_create(&w->thread, NULL, writer_main, w);
	if (ret) {
		pthread_cond_destroy(&w->cond);
		pthread_mutex_destroy(&w->lock);
		memset(w, 0, sizeof(*w));
		return -ret;
	}
	w->started = 1;
	return 0;
}

void cxd2880_cli_stats_writer_post(struct cxd2880_cli_stats_writer *w,
				   const char *line)
{
	if (!w || !w->started || !line)
		return;
	pthread_mutex_lock(&w->lock);
	snprintf(w->line, sizeof(w->line), "%s", line);
	w->pending = 1;
	pthread_cond_signal(&w->cond);
	pthread_mutex_unlock(&w->lock);
}

void cxd2880_cli_stats_writer_stop(struct cxd2880_cli_stats_writer *w)
{
	int cancel;

	if (!w || !w->started)
		return;
	pthread_mutex_lock(&w->lock);
	w->stop = 1;
	pthread_cond_signal(&w->cond);
	if (!w->finished) {
		struct timespec ts;

		deadline_after_ms(&ts, 100);
		while (!w->finished) {
			if (pthread_cond_timedwait(&w->cond, &w->lock, &ts) ==
			    ETIMEDOUT)
				break;
		}
	}
	cancel = !w->finished;
	pthread_mutex_unlock(&w->lock);
	/* The writer only holds the lock inside the loop; blocked write(2)
	 * is a cancellation point with no mutex held. */
	if (cancel)
		pthread_cancel(w->thread);
	pthread_join(w->thread, NULL);
	pthread_cond_destroy(&w->cond);
	pthread_mutex_destroy(&w->lock);
	w->started = 0;
}

int cxd2880_cli_enlarge_pipe(int fd, int bytes)
{
	if (fd < 0 || bytes <= 0)
		return -EINVAL;
#if defined(__linux__) && defined(F_SETPIPE_SZ) && defined(F_GETPIPE_SZ)
	{
		int current = fcntl(fd, F_GETPIPE_SZ);

		if (current < 0)
			return -errno;
		if (current >= bytes)
			return 0;
		if (fcntl(fd, F_SETPIPE_SZ, bytes) < 0)
			return -errno;
		return 0;
	}
#else
	(void)fd;
	(void)bytes;
	return -ENOTSUP;
#endif
}
