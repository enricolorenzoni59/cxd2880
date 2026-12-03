/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CXD2880_COMPAT_LINUX_ATOMIC_H
#define CXD2880_COMPAT_LINUX_ATOMIC_H

typedef struct { int counter; } atomic_t;

static inline void atomic_set(atomic_t *v, int i)
{
	__atomic_store_n(&v->counter, i, __ATOMIC_SEQ_CST);
}

static inline int atomic_read(const atomic_t *v)
{
	return __atomic_load_n(&v->counter, __ATOMIC_SEQ_CST);
}

#endif
