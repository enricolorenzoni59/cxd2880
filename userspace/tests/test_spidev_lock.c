// SPDX-License-Identifier: GPL-2.0
/*
 * Exclusive-access tests for the spidev handle.
 *
 * flock() is advisory but is enough to stop two library callers (or two CLI
 * processes) from driving the same tuner at once. The test uses a temporary
 * file because a real spidev node is not required to exercise the lock.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880.h"
#include "cxd2880_spidev.h"

static int failures;

static int count_fds(void)
{
	int fd, n = 0;

	for (fd = 0; fd < 1024; fd++)
		if (fcntl(fd, F_GETFD) != -1)
			n++;
	return n;
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

int main(void)
{
	char path[] = "/tmp/cxd2880-lock-XXXXXX";
	int a, b, ret;

	a = mkstemp(path);
	if (a < 0) {
		perror("mkstemp");
		return 2;
	}
	ret = cxd2880_spidev_trylock(a);
	CHECK(ret == 0);

	b = open(path, O_RDWR);
	if (b < 0) {
		perror("open");
		unlink(path);
		return 2;
	}
	ret = cxd2880_spidev_trylock(b);
	CHECK(ret == -EBUSY);

	CHECK(cxd2880_spidev_unlock(a) == 0);
	ret = cxd2880_spidev_trylock(b);
	CHECK(ret == 0);

	CHECK(cxd2880_spidev_unlock(b) == 0);

	/*
	 * A failed open must close its fd and free its handle. A regular file
	 * is not a spidev node, so the ioctl setup fails after open().
	 */
	{
		int before = count_fds();
		int i;

		for (i = 0; i < 200; i++) {
			struct cxd2880_dev *dev = NULL;
			uint8_t id;

			CHECK(cxd2880_open(&dev, path, 0) < 0);
			CHECK(dev == NULL);
			CHECK(cxd2880_probe(path, &id) < 0);
		}
		CHECK(count_fds() == before);
	}

	close(a);
	close(b);
	unlink(path);

	if (failures) {
		fprintf(stderr, "spidev lock: %d failure(s)\n", failures);
		return 1;
	}
	printf("ok: spidev lock\n");
	return 0;
}
