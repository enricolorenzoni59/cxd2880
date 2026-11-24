/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the type is needed to parse the upstream tuner header. */
typedef struct { int counter; } atomic_t;
static inline void atomic_set(atomic_t *v, int i) { v->counter = i; }
static inline int atomic_read(const atomic_t *v) { return v->counter; }
