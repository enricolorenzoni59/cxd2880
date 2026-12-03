// SPDX-License-Identifier: GPL-2.0
#ifndef CXD2880_TUI_MODEL_H
#define CXD2880_TUI_MODEL_H

#include <stddef.h>

#define TUI_FRAME_W 96
#define TUI_FRAME_H 36
#define TUI_FRAME_BYTES (TUI_FRAME_W * TUI_FRAME_H)

struct tui_frames {
	unsigned char pending[TUI_FRAME_BYTES], latest[TUI_FRAME_BYTES];
	size_t used;
	unsigned long count;
};

struct tui_mux {
	unsigned int frequency, bandwidth;
	int t2, plp, snr;
	char name[96];
};

struct tui_cache {
	struct tui_mux *rows;
	size_t count;
};

int tui_mux_parse(const char *line, struct tui_mux *mux);
int tui_cache_put(struct tui_cache *cache, const struct tui_mux *mux);
int tui_cache_load(struct tui_cache *cache, const char *path);
int tui_cache_save(const struct tui_cache *cache, const char *path);
void tui_frames_feed(struct tui_frames *frames, const unsigned char *data, size_t size);
void tui_bar(char *bar, size_t width, long value, long low, long high, int valid);

#endif
