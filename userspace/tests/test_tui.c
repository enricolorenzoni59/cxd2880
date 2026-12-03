// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tui_model.h"

static void check_cache(void)
{
	char root[] = "/tmp/cxd2880-tui-test-XXXXXX";
	char file[128];
	struct tui_cache cache = { 0 }, reopened = { 0 };
	struct tui_mux mux = { .frequency = 546000000, .bandwidth = 8000000,
			       .t2 = 1, .plp = 0, .snr = 26000 };

	assert(mkdtemp(root));
	snprintf(file, sizeof(file), "%s/muxes.json", root);
	assert(tui_cache_load(&cache, file) == 0);
	assert(tui_cache_put(&cache, &mux) == 0);
	mux.plp = 1;
	assert(tui_cache_put(&cache, &mux) == 0);
	mux.plp = 0;
	mux.snr = 31000;
	assert(tui_cache_put(&cache, &mux) == 0);
	assert(tui_cache_save(&cache, file) == 0);
	assert(tui_cache_load(&reopened, file) == 0);
	assert(reopened.count == 2 && reopened.rows[0].snr == 31000);
	assert(reopened.rows[1].plp == 1);
	free(cache.rows);
	free(reopened.rows);
	assert(unlink(file) == 0);
	assert(rmdir(root) == 0);
}

int main(void)
{
	struct tui_frames frames = { 0 };
	struct tui_mux mux;
	unsigned char image[TUI_FRAME_BYTES * 2 + 1];
	char bar[5];
	const char *row =
		"{\"frequency_hz\":546000000,\"bandwidth_hz\":8000000,"
		"\"system\":\"DVB-T2\",\"plp\":-1}";

	assert(tui_mux_parse(row, &mux) == 0);
	assert(mux.frequency == 546000000 && mux.bandwidth == 8000000);
	assert(mux.t2 && mux.plp == -1);
	assert(tui_mux_parse("{\"frequency_hz\":-1}", &mux) != 0);

	memset(image, 5, TUI_FRAME_BYTES);
	memset(image + TUI_FRAME_BYTES, 23, TUI_FRAME_BYTES + 1);
	tui_frames_feed(&frames, image, 3);
	assert(frames.count == 0);
	tui_frames_feed(&frames, image + 3, sizeof(image) - 3);
	assert(frames.count == 2 && frames.used == 1);
	assert(frames.latest[0] == 23 && frames.latest[TUI_FRAME_BYTES - 1] == 23);

	tui_bar(bar, 4, -30000, -110000, -30000, 1);
	assert(strcmp(bar, "####") == 0);
	tui_bar(bar, 4, -70000, -110000, -30000, 1);
	assert(strcmp(bar, "##..") == 0);
	tui_bar(bar, 4, 0, -110000, -30000, 0);
	assert(strcmp(bar, "----") == 0);
	check_cache();
	puts("ok: antenna TUI");
	return 0;
}
