// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_recover.c - force the tuner through its init sequence.
 *
 * The kernel driver probes the chip ID once and gives up if it reads garbage.
 * A chip left in an unknown state can still answer the documented init
 * sequence, so replay it for both silicon variants and check the ID after
 * each pass.
 */

#include <errno.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_io.h"
#include "cxd2880_spidev.h"
#include "cxd2880_tnrdmd.h"

#define CXD2880_RECOVER_SPEED 50000000U
#define CXD2880_RECOVER_ATTEMPTS 3

static int read_id(struct cxd2880_io *io, uint8_t *id)
{
	int ret;

	ret = io->write_reg(io, CXD2880_IO_TGT_SYS, 0x00, 0x00);
	if (ret)
		return ret;
	return io->read_regs(io, CXD2880_IO_TGT_SYS, 0xfd, id, 1);
}

static int init_variant(struct cxd2880_io *io, uint8_t variant)
{
	static const uint8_t p_init2[6] = { 18, 8, 1, 0, 6, 0 };
	int ret = 0;

#define W(addr, val) do { ret = io->write_reg(io, CXD2880_IO_TGT_SYS, \
					      (addr), (val)); \
			  if (ret) return ret; } while (0)
	W(0x00, 0x00);
	W(0x10, 0x01);
	W(0x11, 0x16);
	W(0x00, 0x10);
	W(0x10, variant == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11 ?
		0x16 : 0x1a);
	W(0x11, 0x01);
	W(0x13, 0x01);
	W(0x00, 0x00);
	W(0x12, 0x01);
	W(0x00, 0x10);
	W(0x69, variant == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11 ?
		0x00 : 0x01);
	W(0x00, 0x00);
	usleep_range(10000, 11000);
	ret = io->write_regs(io, CXD2880_IO_TGT_SYS, 0x13, p_init2,
			     sizeof(p_init2));
#undef W
	return ret;
}

int cxd2880_recover(const char *spi_path, uint32_t speed_hz,
		    enum cxd2880_recover_variant variant, unsigned int attempts,
		    uint8_t *chip_id)
{
	struct cxd2880_spidev sp;
	struct cxd2880_io io;
	uint8_t variants[2];
	unsigned int nvariants = 0, i, a;
	uint8_t id = 0;
	int ret;

	if (!spi_path || !chip_id)
		return -EINVAL;
	if (speed_hz == 0)
		speed_hz = CXD2880_RECOVER_SPEED;
	if (attempts == 0)
		attempts = CXD2880_RECOVER_ATTEMPTS;

	switch (variant) {
	case CXD2880_RECOVER_ES1_0X:
		variants[nvariants++] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
		break;
	case CXD2880_RECOVER_ES1_11:
		variants[nvariants++] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11;
		break;
	default:
		variants[nvariants++] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11;
		variants[nvariants++] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
		break;
	}

	memset(&sp, 0, sizeof(sp));
	sp.fd = -1;
	ret = cxd2880_spidev_open(&sp, spi_path, speed_hz);
	if (ret)
		return ret;
	ret = cxd2880_io_spi_create(&io, &sp.spi, 0);
	if (ret)
		goto out;

	for (a = 0; a < attempts; a++) {
		for (i = 0; i < nvariants; i++) {
			ret = init_variant(&io, variants[i]);
			if (ret)
				continue;
			usleep_range(10000, 11000);
			ret = read_id(&io, &id);
			if (!ret && CXD2880_TNRDMD_CHIP_ID_VALID(id)) {
				*chip_id = id;
				ret = 0;
				goto out;
			}
		}
	}
	ret = -ENODEV;
out:
	cxd2880_spidev_close(&sp);
	return ret;
}
