/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Resume/checkpoint helpers for the blind scanner.
 *
 * A checkpoint is a JSON-lines file: every scan result the scanner emits is
 * appended as one line. On resume only the frequency_hz field is needed, so
 * loading tolerates unknown fields and ignores malformed lines.
 */

#ifndef CXD2880_CHECKPOINT_H
#define CXD2880_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Parse JSON lines from @fp and collect every frequency_hz value into @out.
 * Return the number stored, or a negative errno. Lines without a usable
 * frequency are skipped.
 */
int cxd2880_checkpoint_parse(FILE *fp, uint32_t *out, size_t max);

/*
 * Load frequencies from @path. A missing file is not an error and yields
 * @count == 0, so a scan can always start fresh.
 */
int cxd2880_checkpoint_load(const char *path, uint32_t *out, size_t max,
			    size_t *count);

/* Return non-zero when @hz is present in @freqs. */
int cxd2880_checkpoint_contains(const uint32_t *freqs, size_t count,
				uint32_t hz);

/*
 * Append @line to @path atomically: copy the existing file to a temporary
 * file, add the line, then rename over the original. A newline is added
 * when @line does not end with one.
 */
int cxd2880_checkpoint_append(const char *path, const char *line);

#endif /* CXD2880_CHECKPOINT_H */
