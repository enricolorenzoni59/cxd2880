/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_cmd.h
 * Tokenizer and integer parsing shared by the debugfs command files.
 */

#ifndef CXD2880_DBG_CMD_H
#define CXD2880_DBG_CMD_H

#include <linux/kstrtox.h>
#include <linux/string.h>
#include <linux/types.h>

/*
 * Split off the next non-empty token. @args is advanced past it; NULL means
 * the string is exhausted.
 */
static inline char *cxd2880_dbg_arg(char **args)
{
	char *p = *args;
	char *start;

	if (!p)
		return NULL;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	if (!*p) {
		*args = NULL;
		return NULL;
	}

	start = p;
	while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
		p++;
	if (*p) {
		*p = '\0';
		*args = p + 1;
	} else {
		*args = NULL;
	}

	return start;
}

#endif /* CXD2880_DBG_CMD_H */
