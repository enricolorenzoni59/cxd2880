/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CXD2880_CH347_H
#define CXD2880_CH347_H

#include "cxd2880_spidev.h"

#define CXD2880_CH347_PATH "ch347"

unsigned int cxd2880_ch347_timeout_ms(unsigned int speed_hz,
				      unsigned int bytes);
int cxd2880_ch347_open(struct cxd2880_spidev *sp, u32 speed_hz);
void cxd2880_ch347_close(struct cxd2880_spidev *sp);

#endif
