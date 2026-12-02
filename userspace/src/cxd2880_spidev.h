/* SPDX-License-Identifier: GPL-2.0 */
/* spidev backend: the only Linux-specific part of libcxd2880. */

#ifndef CXD2880_SPIDEV_H
#define CXD2880_SPIDEV_H

#include "cxd2880_spi.h"

struct cxd2880_spidev {
	int fd;
	unsigned int max_xfer;	/* largest single read the driver accepts */
	struct cxd2880_spi spi;
};

int cxd2880_spidev_open(struct cxd2880_spidev *sp, const char *path,
			u32 speed_hz);
void cxd2880_spidev_close(struct cxd2880_spidev *sp);

#endif
