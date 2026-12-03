// SPDX-License-Identifier: GPL-2.0
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <json-c/json.h>

#include "tui_model.h"

static struct json_object *field(struct json_object *row, const char *key)
{
	struct json_object *value = NULL;

	json_object_object_get_ex(row, key, &value);
	return value;
}

static int number(struct json_object *row, const char *key, int64_t *value)
{
	struct json_object *node = field(row, key);

	if (!json_object_is_type(node, json_type_int))
		return 0;
	*value = json_object_get_int64(node);
	return 1;
}

static int parse_mux(struct json_object *row, struct tui_mux *mux)
{
	int64_t freq, bw, plp = -1, snr = -1;
	const char *system = json_object_get_string(field(row, "system"));
	const char *name = json_object_get_string(field(row, "network"));

	number(row, "plp", &plp);
	number(row, "snr_mdb", &snr);
	if (!number(row, "frequency_hz", &freq) || freq <= 0 || freq > UINT32_MAX ||
	    !number(row, "bandwidth_hz", &bw) || bw <= 0 || bw > 10000000 ||
	    !system || (strcmp(system, "DVB-T") && strcmp(system, "DVB-T2")) ||
	    plp < -1 || plp > 255 || snr < -1 || snr > 100000)
		return -1;
	if (!name || !*name)
		name = json_object_get_string(field(row, "provider"));
	*mux = (struct tui_mux){ .frequency = freq, .bandwidth = bw,
		.t2 = !strcmp(system, "DVB-T2"), .plp = plp, .snr = snr };
	snprintf(mux->name, sizeof(mux->name), "%s", name ? name : "");
	return 0;
}

int tui_mux_parse(const char *line, struct tui_mux *mux)
{
	struct json_object *row = json_tokener_parse(line);
	int ret = row ? parse_mux(row, mux) : -1;

	json_object_put(row);
	return ret;
}

static int mux_cmp(const void *a, const void *b)
{
	const struct tui_mux *x = a, *y = b;

	if (x->frequency != y->frequency)
		return x->frequency < y->frequency ? -1 : 1;
	if (x->t2 != y->t2)
		return x->t2 - y->t2;
	if (x->bandwidth != y->bandwidth)
		return x->bandwidth < y->bandwidth ? -1 : 1;
	return x->plp - y->plp;
}

int tui_cache_put(struct tui_cache *cache, const struct tui_mux *mux)
{
	struct tui_mux *rows;

	for (size_t i = 0; i < cache->count; i++) {
		if (!mux_cmp(&cache->rows[i], mux)) {
			cache->rows[i] = *mux;
			return 0;
		}
	}
	rows = realloc(cache->rows, (cache->count + 1) * sizeof(*rows));
	if (!rows)
		return -1;
	cache->rows = rows;
	rows[cache->count++] = *mux;
	qsort(rows, cache->count, sizeof(*rows), mux_cmp);
	return 0;
}

int tui_cache_load(struct tui_cache *cache, const char *path)
{
	struct json_object *doc, *list;
	int64_t version;
	struct tui_cache loaded = { 0 };
	int ret = -1;

	if (access(path, F_OK) && errno == ENOENT)
		return 0;
	doc = json_object_from_file(path);
	if (!doc)
		return -1;
	list = field(doc, "muxes");
	if (!number(doc, "version", &version) || version != 1 ||
	    !json_object_is_type(list, json_type_array))
		goto out;
	for (size_t i = 0; i < json_object_array_length(list); i++) {
		struct tui_mux mux;

		if (parse_mux(json_object_array_get_idx(list, i), &mux) ||
		    tui_cache_put(&loaded, &mux))
			goto out;
	}
	free(cache->rows);
	*cache = loaded;
	loaded.rows = NULL;
	ret = 0;
out:
	free(loaded.rows);
	json_object_put(doc);
	return ret;
}

static int make_parents(char *path)
{
	for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
		*slash = 0;
		if (mkdir(path, 0700) && errno != EEXIST) {
			*slash = '/';
			return -1;
		}
		*slash = '/';
	}
	return 0;
}

int tui_cache_save(const struct tui_cache *cache, const char *path)
{
	struct json_object *doc = json_object_new_object();
	struct json_object *list = json_object_new_array();
	char *temp;
	int fd, ret = -1;

	if (asprintf(&temp, "%s.tmp.XXXXXX", path) < 0) {
		json_object_put(doc);
		json_object_put(list);
		return -1;
	}
	json_object_object_add(doc, "version", json_object_new_int(1));
	json_object_object_add(doc, "muxes", list);
	for (size_t i = 0; i < cache->count; i++) {
		const struct tui_mux *m = &cache->rows[i];
		struct json_object *row = json_object_new_object();

		json_object_object_add(row, "frequency_hz", json_object_new_int64(m->frequency));
		json_object_object_add(row, "bandwidth_hz", json_object_new_int64(m->bandwidth));
		json_object_object_add(row, "system", json_object_new_string(m->t2 ? "DVB-T2" : "DVB-T"));
		json_object_object_add(row, "plp", json_object_new_int(m->plp));
		json_object_object_add(row, "snr_mdb", json_object_new_int(m->snr));
		json_object_object_add(row, "network", json_object_new_string(m->name));
		json_object_array_add(list, row);
	}
	if (make_parents(temp))
		goto out;
	fd = mkstemp(temp);
	if (fd < 0)
		goto out;
	ret = json_object_to_fd(fd, doc, JSON_C_TO_STRING_PRETTY);
	if (close(fd))
		ret = -1;
	if (!ret)
		ret = rename(temp, path);
	if (ret)
		unlink(temp);
out:
	free(temp);
	json_object_put(doc);
	return ret;
}

void tui_frames_feed(struct tui_frames *frames, const unsigned char *data, size_t size)
{
	while (size) {
		size_t room = TUI_FRAME_BYTES - frames->used;
		size_t chunk = size < room ? size : room;

		memcpy(frames->pending + frames->used, data, chunk);
		frames->used += chunk;
		data += chunk;
		size -= chunk;
		if (frames->used == TUI_FRAME_BYTES) {
			memcpy(frames->latest, frames->pending, TUI_FRAME_BYTES);
			frames->used = 0;
			frames->count++;
		}
	}
}

void tui_bar(char *bar, size_t width, long value, long low, long high, int valid)
{
	size_t filled = 0;

	if (valid && value >= high)
		filled = width;
	else if (valid && value > low)
		filled = (size_t)((value - low) * width / (high - low));
	memset(bar, '#', filled);
	memset(bar + filled, valid ? '.' : '-', width - filled);
	bar[width] = 0;
}
