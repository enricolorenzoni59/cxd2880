// SPDX-License-Identifier: GPL-2.0
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <json-c/json.h>

#include "tui_model.h"

#define ROWS 100
#define COLS 240
#define NS_PER_SECOND 1000000000LL

enum source { SCAN_OUT, TUNER_ERR, VIDEO_OUT, DECODER_ERR, SOURCES };
enum view { LIST, SCAN, LIVE };

struct pipe_reader {
	int fd;
	size_t length;
	char line[8192];
};

struct app {
	const char *bus, *speed, *band, *channels, *cache_path;
	char cli[PATH_MAX], message[200], decoder_error[200], saved_cache[PATH_MAX];
	struct tui_cache cache;
	struct tui_mux mux;
	struct tui_frames frames;
	struct pipe_reader pipes[SOURCES];
	struct json_object *diagnostics;
	pid_t tuner, decoder;
	size_t selected, found;
	int running, tuned, changed, cache_invalid, next_band, synchronized;
	enum view view;
	int fps;
	double ui_rate, video_rate, bitrate;
	int64_t sample_ms, sample_bytes;
};

struct screen {
	char current[ROWS][COLS], shown[ROWS][COLS];
	int rows, cols, valid, lock, shown_lock;
};

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
	interrupted = sig;
}

static int64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * NS_PER_SECOND + ts.tv_nsec;
}

static struct json_object *field(struct json_object *row, const char *name)
{
	struct json_object *value = NULL;

	json_object_object_get_ex(row, name, &value);
	return value;
}

static const char *word(struct json_object *row, const char *key)
{
	const char *text = json_object_get_string(field(row, key));

	return text ? text : "-";
}

static int make_pipe(int ends[2])
{
	if (pipe(ends))
		return -1;
	if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) || fcntl(ends[1], F_SETFD, FD_CLOEXEC)) {
		close(ends[0]);
		close(ends[1]);
		return -1;
	}
	return 0;
}

static pid_t spawn(char *const argv[], int input, int *output, int *errors)
{
	int out[2], err[2];
	pid_t pid;

	if (make_pipe(out))
		return -1;
	if (make_pipe(err)) {
		close(out[0]);
		close(out[1]);
		return -1;
	}
	pid = fork();
	if (pid == 0) {
		if (input < 0)
			input = open("/dev/null", O_RDONLY);
		if (input < 0 || dup2(input, STDIN_FILENO) < 0 ||
		    dup2(out[1], STDOUT_FILENO) < 0 || dup2(err[1], STDERR_FILENO) < 0)
			_exit(126);
		execvp(argv[0], argv);
		dprintf(STDERR_FILENO, "Cannot run %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(out[1]);
	close(err[1]);
	if (pid < 0) {
		close(out[0]);
		close(err[0]);
	} else {
		*output = out[0];
		*errors = err[0];
	}
	return pid;
}

static void watch_pipe(struct app *app, enum source source, int fd)
{
	fcntl(fd, F_SETFL, O_NONBLOCK);
	app->pipes[source] = (struct pipe_reader){ .fd = fd };
}

static int child_done(pid_t *pid, int *code)
{
	int status;
	pid_t result;

	if (*pid <= 0)
		return 1;
	result = waitpid(*pid, &status, WNOHANG);
	if (result == 0 || (result < 0 && errno == EINTR))
		return 0;
	*pid = 0;
	*code = result < 0 || !WIFEXITED(status) ? 1 : WEXITSTATUS(status);
	return 1;
}

static void end_session(struct app *app)
{
	int code;

	if (app->tuner > 0)
		kill(app->tuner, SIGTERM);
	if (app->decoder > 0)
		kill(app->decoder, SIGTERM);
	for (int i = 0; i < SOURCES; i++) {
		if (app->pipes[i].fd >= 0)
			close(app->pipes[i].fd);
		app->pipes[i].fd = -1;
	}
	for (int i = 0; i < 30; i++) {
		int tuner_done = child_done(&app->tuner, &code);
		int decoder_done = child_done(&app->decoder, &code);

		if (tuner_done && decoder_done)
			break;
		nanosleep(&(struct timespec){ .tv_nsec = 10000000 }, NULL);
	}
	if (app->tuner > 0) {
		kill(app->tuner, SIGKILL);
		while (waitpid(app->tuner, NULL, 0) < 0 && errno == EINTR)
			;
	}
	if (app->decoder > 0) {
		kill(app->decoder, SIGKILL);
		while (waitpid(app->decoder, NULL, 0) < 0 && errno == EINTR)
			;
	}
	app->tuner = app->decoder = 0;
	app->tuned = 0;
}

static void start_scan(struct app *app, const char *band)
{
	char *args[24] = { app->cli, "scan", "--band", (char *)band, "--speed",
		(char *)app->speed, "--json", "--identify", "--require-ts-lock",
		"--dwell", "1600", "--plp", "all", "--log-level", "debug" };
	int n = 15, out, err;

	if (app->bus) {
		args[n++] = "--bus";
		args[n++] = (char *)app->bus;
	}
	if (app->channels) {
		args[n++] = "--channels";
		args[n++] = (char *)app->channels;
	}
	app->tuner = spawn(args, -1, &out, &err);
	if (app->tuner < 0) {
		app->view = LIST;
		snprintf(app->message, sizeof(app->message), "Scan failed: %s", strerror(errno));
		return;
	}
	app->view = SCAN;
	snprintf(app->message, sizeof(app->message), "Scanning %s ...", band);
	watch_pipe(app, SCAN_OUT, out);
	watch_pipe(app, TUNER_ERR, err);
}

static void start_tune(struct app *app)
{
	char freq[16], bw[16], plp[8];
	char *tune[20] = { app->cli, "--freq", freq, "--bw", bw, "--system",
		app->mux.t2 ? "t2" : "t", "--plp", plp, "--speed", (char *)app->speed,
		"--lock-timeout", "2000", "--stats-json", "--quiet" };
	char *decode[] = { "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
		"-probesize", "1000000", "-analyzeduration", "700000",
		"-f", "mpegts", "-i", "pipe:0", "-map", "0:v:0", "-an", "-sn", "-dn",
		"-vf", "scale=192:36:force_original_aspect_ratio=decrease:force_divisible_by=2,"
		       "pad=192:36:(ow-iw)/2:(oh-ih)/2,scale=96:36,format=gray",
		"-pix_fmt", "gray", "-c:v", "rawvideo", "-threads", "1",
		"-f", "rawvideo", "pipe:1", NULL };
	int ts = -1, tuner_err, frames, decoder_err;

	end_session(app);
	app->mux = app->cache.rows[app->selected];
	if (app->bus) {
		tune[15] = "--bus";
		tune[16] = (char *)app->bus;
	}
	snprintf(freq, sizeof(freq), "%u", app->mux.frequency);
	snprintf(bw, sizeof(bw), "%u", app->mux.bandwidth);
	snprintf(plp, sizeof(plp), "%d",
		 app->mux.t2 ? (app->mux.plp < 0 ? 65535 : app->mux.plp) : 0);
	app->tuner = spawn(tune, -1, &ts, &tuner_err);
	if (app->tuner < 0)
		goto fail;
	watch_pipe(app, TUNER_ERR, tuner_err);
	app->decoder = spawn(decode, ts, &frames, &decoder_err);
	close(ts);
	if (app->decoder < 0)
		goto fail;
	watch_pipe(app, VIDEO_OUT, frames);
	watch_pipe(app, DECODER_ERR, decoder_err);
	app->frames = (struct tui_frames){ 0 };
	json_object_put(app->diagnostics);
	app->diagnostics = NULL;
	app->decoder_error[0] = 0;
	app->sample_ms = 0;
	app->bitrate = app->video_rate = 0;
	app->tuned = 1;
	app->view = LIVE;
	snprintf(app->message, sizeof(app->message), "Tuning %.3f MHz ...",
		 app->mux.frequency / 1e6);
	return;
fail:
	snprintf(app->message, sizeof(app->message), "Cannot start preview: %s", strerror(errno));
	end_session(app);
	app->view = LIST;
}

static void tuner_line(struct app *app, const char *line)
{
	struct json_object *doc, *ts;
	int64_t ms, bytes;

	if (strncmp(line, "{\"event\":\"diagnostics\"", 22)) {
		if (app->view != SCAN || !strstr(line, "result(s)"))
			snprintf(app->message, sizeof(app->message), "%s", line);
		return;
	}
	doc = json_tokener_parse(line);
	if (!doc)
		return;
	ts = field(doc, "ts");
	ms = json_object_get_int64(field(doc, "time_ms"));
	bytes = json_object_get_int64(field(ts, "bytes"));
	if (app->sample_ms && ms > app->sample_ms)
		app->bitrate = (bytes - app->sample_bytes) * 8.0 /
			((ms - app->sample_ms) * 1000.0);
	app->sample_ms = ms;
	app->sample_bytes = bytes;
	if (!app->diagnostics)
		snprintf(app->message, sizeof(app->message), "%s",
			 "Aim for stable lock and the highest SNR.");
	json_object_put(app->diagnostics);
	app->diagnostics = doc;
}

static void on_line(struct app *app, enum source source, const char *line)
{
	struct tui_mux mux;

	app->changed = 1;
	switch (source) {
	case SCAN_OUT:
		if (!tui_mux_parse(line, &mux) && !tui_cache_put(&app->cache, &mux)) {
			app->found++;
			if (!app->cache_invalid && tui_cache_save(&app->cache, app->cache_path))
				app->cache_invalid = 1;
		}
		break;
	case TUNER_ERR:
		tuner_line(app, line);
		break;
	case DECODER_ERR:
		snprintf(app->decoder_error, sizeof(app->decoder_error), "%s", line);
		break;
	default:
		break;
	}
}

static void drain_pipe(struct app *app, enum source source)
{
	struct pipe_reader *p = &app->pipes[source];
	unsigned char buf[16384];
	ssize_t count = read(p->fd, buf, sizeof(buf));

	if (count == 0) {
		close(p->fd);
		p->fd = -1;
	}
	if (count <= 0)
		return;
	if (source == VIDEO_OUT) {
		unsigned long before = app->frames.count;

		tui_frames_feed(&app->frames, buf, count);
		app->changed |= app->frames.count != before;
		return;
	}
	for (ssize_t i = 0; i < count; i++) {
		if (buf[i] == '\n') {
			p->line[p->length] = 0;
			if (p->length)
				on_line(app, source, p->line);
			p->length = 0;
		} else if (p->length < sizeof(p->line) - 1) {
			p->line[p->length++] = buf[i];
		}
	}
}

static void check_session(struct app *app)
{
	int code;

	if (app->view == SCAN && app->pipes[SCAN_OUT].fd < 0 &&
	    app->pipes[TUNER_ERR].fd < 0 && child_done(&app->tuner, &code)) {
		if (!code && app->next_band) {
			app->next_band = 0;
			start_scan(app, "vhf3");
		} else {
			app->view = LIST;
			if (!code)
				snprintf(app->message, sizeof(app->message),
					 "%zu found, %zu in list%s", app->found, app->cache.count,
					 app->cache_invalid ? " (cache not written)" : "");
		}
		app->changed = 1;
	} else if (app->tuned && app->pipes[VIDEO_OUT].fd < 0 &&
		   app->pipes[DECODER_ERR].fd < 0 && child_done(&app->decoder, &code)) {
		end_session(app);
		app->view = LIST;
		if (app->decoder_error[0])
			snprintf(app->message, sizeof(app->message), "%.199s", app->decoder_error);
		app->changed = 1;
	}
}

static void place(struct screen *s, int y, int x, int limit, const char *fmt, ...)
{
	char text[COLS];
	va_list ap;
	int room;

	if (y < 0 || y >= s->rows || x < 0 || x >= s->cols)
		return;
	room = s->cols - x;
	if (limit > 0 && limit < room)
		room = limit;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	for (int i = 0; i < room && text[i]; i++) {
		unsigned char c = text[i];

		s->current[y][x + i] = c >= 32 && c <= 126 ? (char)c : ' ';
	}
}

static void number_text(char *out, size_t size, struct json_object *value,
			double scale, const char *unit, int precision)
{
	if (!value)
		snprintf(out, size, "-");
	else
		snprintf(out, size, "%.*f%s", precision, json_object_get_double(value) / scale, unit);
}

static void meter(struct screen *s, int y, int width, const char *label,
		  struct json_object *value, long low, long high,
		  double scale, const char *unit, int precision)
{
	char bar[32], text[36];

	number_text(text, sizeof(text), value, scale, unit, precision);
	tui_bar(bar, width, json_object_get_int64(value), low, high, !!value);
	place(s, y, 2, width, "%s %s", label, text);
	place(s, y + 1, 2, width, "%s", bar);
}

static void value_line(struct screen *s, int y, int x, const char *label,
		       struct json_object *data, const char *key, const char *unit)
{
	char value[36];

	number_text(value, sizeof(value), field(data, key), 1, unit, 0);
	place(s, y, x, 0, "%s %s", label, value);
}

static void draw_video(struct screen *s, const struct app *app, int side)
{
	static const char shades[] = " .:-=+*#%@";
	int area_w = s->cols - 2 * side - 2, area_h = s->rows - 9;
	int width = area_h * TUI_FRAME_W / TUI_FRAME_H;
	int height, x0, y0;

	if (!app->frames.count) {
		place(s, 6, side + 2, area_w, "Waiting for video...");
		return;
	}
	if (width > area_w)
		width = area_w;
	if (width > TUI_FRAME_W)
		width = TUI_FRAME_W;
	height = width * TUI_FRAME_H / TUI_FRAME_W;
	x0 = side + (area_w - width) / 2;
	y0 = 4 + (area_h - height) / 2;
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			unsigned int value = app->frames.latest[
				(y * TUI_FRAME_H / height) * TUI_FRAME_W +
				x * TUI_FRAME_W / width];

			s->current[y0 + y][x0 + x] = shades[value * (sizeof(shades) - 1) / 256];
		}
}

static void draw_live(struct screen *s, const struct app *app)
{
	struct json_object *rf = field(app->diagnostics, "rf");
	struct json_object *ts = field(app->diagnostics, "ts");
	struct json_object *errors = field(rf, "errors");
	struct json_object *phy = field(rf, app->mux.t2 ? "dvbt2" : "dvbt");
	int side = s->cols >= 95 ? 22 : 17;
	int right = s->cols - side;

	s->lock = json_object_get_int(field(rf, "ts_lock")) ? 1 : -1;
	place(s, 2, 2, 0, "%.3f MHz  DVB-T%s  %.1f MHz BW   %s   Sync %s",
	      app->mux.frequency / 1e6, app->mux.t2 ? "2" : "",
	      app->mux.bandwidth / 1e6, s->lock > 0 ? "LOCKED" : "SEARCHING",
	      word(rf, "sync"));
	place(s, 4, 2, 0, "SIGNAL");
	meter(s, 6, side - 3, "RF", field(rf, "rf_level_mdbm"), -110000, -30000, 1000, " dBm", 1);
	meter(s, 8, side - 3, "SNR", field(rf, "snr_mdb"), 0, 42000, 1000, " dB", 1);
	meter(s, 10, side - 3, "SSI", field(rf, "signal_pct"), 0, 100, 1, "%", 0);
	value_line(s, 13, 2, "CFO", rf, "carrier_offset_hz", " Hz");
	value_line(s, 14, 2, "SFO", rf, "sampling_offset_ppm", " ppm");

	place(s, 4, right, 0, "ERRORS / TS");
	value_line(s, 6, right, "Pre-BER", errors, "pre_ber_ppb", " ppb");
	value_line(s, 7, right, "Post-BER", errors, "post_ber_ppb", " ppb");
	value_line(s, 8, right, "PER", errors, "per_ppb", " ppb");
	value_line(s, 9, right, "Pkt err", rf, "packet_errors", "");
	value_line(s, 10, right, "Overflow", ts, "overflow", "");
	value_line(s, 11, right, "Underflow", ts, "underflow", "");
	value_line(s, 12, right, "FIFO max", ts, "max_backlog", "");
	value_line(s, 13, right, "Read err", ts, "read_errors", "");
	value_line(s, 14, right, "Info err", ts, "info_errors", "");
	place(s, 15, right, 0, "TS %.1f Mb/s", app->bitrate);
	place(s, s->rows - 4, 2, 0, "%s  |  FFT %s  |  Guard %s  |  FEC %s  |  PLP %s",
	      word(phy, app->mux.t2 ? "qam" : "constellation"), word(phy, "mode"),
	      word(phy, "guard"), word(phy, app->mux.t2 ? "code_rate" : "code_rate_hp"),
	      word(phy, "active_plp_id"));
	draw_video(s, app, side);
}

static void draw_list(struct screen *s, const struct app *app)
{
	size_t visible = s->rows - 7;
	size_t start = app->selected >= visible ? app->selected - visible + 1 : 0;

	if (app->view == SCAN)
		place(s, 2, 2, 0, "%zu found in this scan. Esc cancels.", app->found);
	else
		place(s, 2, 2, 0, "   Frequency       System   PLP   Last SNR    Service / network");
	for (size_t i = start; i < app->cache.count && i < start + visible; i++) {
		const struct tui_mux *m = &app->cache.rows[i];
		char plp[6] = "-", snr[16] = "-";

		if (m->plp >= 0)
			snprintf(plp, sizeof(plp), "%d", m->plp);
		else if (m->t2)
			strcpy(plp, "auto");
		if (m->snr >= 0)
			snprintf(snr, sizeof(snr), "%.1f dB", m->snr / 1000.0);
		place(s, 4 + i - start, 2, 0, "%c %8.3f MHz    DVB-T%-2s  %-4s  %-9s   %s",
		      app->view == LIST && i == app->selected ? '>' : ' ',
		      m->frequency / 1e6, m->t2 ? "2" : "", plp, snr, m->name);
	}
	if (app->view == LIST && !app->cache.count)
		place(s, 4, 2, 0, "No saved muxes. Press s to scan.");
}

static void draw(struct screen *s, const struct app *app)
{
	struct winsize size = { .ws_row = 24, .ws_col = 80 };
	const char *controls;

	ioctl(STDOUT_FILENO, TIOCGWINSZ, &size);
	if (size.ws_row > ROWS)
		size.ws_row = ROWS;
	if (size.ws_col > COLS)
		size.ws_col = COLS;
	if (s->rows != size.ws_row || s->cols != size.ws_col)
		s->valid = 0;
	s->rows = size.ws_row;
	s->cols = size.ws_col;
	if (!s->rows || s->cols < 2)
		return;
	memset(s->current, ' ', sizeof(s->current));
	s->lock = 0;
	place(s, 0, 1, 0, "CXD2880 / ANTENNA");
	place(s, 0, s->cols > 52 ? s->cols - 32 : 22, 0, "UI %3.0f Hz   Video %4.1f fps",
	      app->ui_rate, app->video_rate);
	if (s->rows < 20 || s->cols < 65)
		place(s, 2, 2, 0, "Resize to at least 65 x 20.");
	else if (app->view == LIVE)
		draw_live(s, app);
	else
		draw_list(s, app);
	place(s, s->rows - 3, 1, 0, "%s", app->message);
	controls = app->view == LIVE ? "s Scan   m Mux list   q Quit" :
		   app->view == SCAN ? "Esc Stop scan   q Quit" :
		   "s Scan   Up/Down Select   Enter Tune   Esc Back   q Quit";
	place(s, s->rows - 1, 1, 0, "%s", controls);

	if (app->synchronized)
		fputs("\033[?2026h", stdout);
	if (!s->valid)
		fputs("\033[2J", stdout);
	for (int y = 0; y < s->rows; y++) {
		if (s->valid && !memcmp(s->current[y], s->shown[y], s->cols - 1) &&
		    (y != 2 || s->lock == s->shown_lock))
			continue;
		printf("\033[%d;1H", y + 1);
		if (y == 0)
			fputs("\033[1;36m", stdout);
		else if (y == 2 && s->lock)
			fputs(s->lock > 0 ? "\033[1;32m" : "\033[1;33m", stdout);
		fwrite(s->current[y], 1, s->cols - 1, stdout);
		fputs("\033[0m", stdout);
		memcpy(s->shown[y], s->current[y], s->cols - 1);
	}
	if (app->synchronized)
		fputs("\033[?2026l", stdout);
	fflush(stdout);
	s->shown_lock = s->lock;
	s->valid = 1;
}

static void key(struct app *app, int ch)
{
	app->changed = 1;
	if (ch == 'q' || ch == 'Q')
		app->running = 0;
	else if (ch == 's') {
		end_session(app);
		app->found = 0;
		app->next_band = !strcmp(app->band, "all");
		start_scan(app, app->next_band ? "uhf" : app->band);
	} else if (ch == 'm' && app->view == LIVE) {
		app->view = LIST;
	} else if (ch == 27 && app->view == SCAN) {
		end_session(app);
		app->view = LIST;
		snprintf(app->message, sizeof(app->message), "Scan cancelled; %zu found%s.",
			 app->found, app->cache_invalid ? " (cache not written)" : "");
	} else if ((ch == 27 || ch == 'm') && app->view == LIST && app->tuned) {
		app->view = LIVE;
	} else if (app->view == LIST) {
		if (ch == 'k' && app->selected)
			app->selected--;
		if (ch == 'j' && app->selected + 1 < app->cache.count)
			app->selected++;
		if ((ch == '\r' || ch == '\n') && app->selected < app->cache.count)
			start_tune(app);
	}
}

static void run(struct app *app)
{
	struct screen screen = { 0 };
	int64_t window = now_ns(), deadline = window, escape_at = 0;
	int64_t interval = NS_PER_SECOND / app->fps;
	unsigned long last_frames = 0;
	int ticks = 0, escape = 0;

	while (app->running && !interrupted) {
		struct pollfd fds[SOURCES + 1] = { { STDIN_FILENO, POLLIN, 0 } };
		int64_t now = now_ns();

		if (now >= deadline) {
			ticks++;
			if (now - window >= NS_PER_SECOND) {
				unsigned long count = app->tuned ? app->frames.count : 0;

				app->ui_rate = ticks * (double)NS_PER_SECOND / (now - window);
				app->video_rate = count >= last_frames ?
					(count - last_frames) * (double)NS_PER_SECOND / (now - window) : 0;
				last_frames = count;
				window = now;
				ticks = 0;
				app->changed = 1;
			}
			if (app->changed) {
				draw(&screen, app);
				app->changed = 0;
			}
			deadline += interval;
			if (deadline <= now)
				deadline = now + interval;
		}
		if (escape && now >= escape_at) {
			key(app, 27);
			escape = 0;
		}
		for (int i = 0; i < SOURCES; i++)
			fds[i + 1] = (struct pollfd){ app->pipes[i].fd, POLLIN, 0 };
		if (poll(fds, SOURCES + 1, (deadline - now + 999999) / 1000000) < 0)
			continue;
		for (int i = 0; i < SOURCES; i++)
			if (fds[i + 1].revents)
				drain_pipe(app, i);
		check_session(app);
		if (fds[0].revents & POLLIN) {
			unsigned char input[64];
			ssize_t count = read(STDIN_FILENO, input, sizeof(input));

			if (count == 0 && (fds[0].revents & POLLHUP))
				break;
			for (ssize_t i = 0; i < count; i++) {
				int c = input[i];

				if (escape == 1 && (c == '[' || c == 'O')) {
					escape = 2;
				} else if (escape == 2) {
					if (c == 'A' || c == 'B')
						key(app, c == 'A' ? 'k' : 'j');
					escape = 0;
				} else if (c == 27) {
					escape = 1;
					escape_at = now_ns() + 30000000;
				} else {
					escape = 0;
					key(app, c);
				}
			}
		} else if (fds[0].revents & (POLLHUP | POLLERR)) {
			break;
		}
	}
}

static void usage(FILE *file)
{
	fputs("usage: cxd2880-tui [--bus ch347] [--speed HZ] [--band uhf|vhf3|all]\n"
	      "                   [--channels LIST] [--cache FILE] [--fps 1..120]\n"
	      "Keys: s scan, arrows select, Enter tune, m mux list, Esc back, q quit.\n",
	      file);
}

int main(int argc, char **argv)
{
	static const struct option options[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "speed", required_argument, NULL, 's' },
		{ "band", required_argument, NULL, 'a' },
		{ "channels", required_argument, NULL, 'c' },
		{ "cache", required_argument, NULL, 'o' },
		{ "fps", required_argument, NULL, 'f' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	struct app app = { .speed = "50000000", .band = "uhf", .fps = 120,
			   .view = LIST, .running = 1, .changed = 1 };
	struct termios old, raw;
	struct sigaction action = { .sa_handler = on_signal };
	const char *home = getenv("HOME"), *state = getenv("XDG_STATE_HOME");
	const char *term = getenv("TERM"), *program = getenv("TERM_PROGRAM");
	char *slash, *end, resolved[PATH_MAX];
	int opt;

	for (int i = 0; i < SOURCES; i++)
		app.pipes[i].fd = -1;
	while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1) {
		switch (opt) {
		case 'b': app.bus = optarg; break;
		case 's': app.speed = optarg; break;
		case 'a': app.band = optarg; break;
		case 'c': app.channels = optarg; break;
		case 'o': app.cache_path = optarg; break;
		case 'f': {
			long fps = strtol(optarg, &end, 10);

			if (*end || fps < 1 || fps > 120)
				goto invalid;
			app.fps = fps;
			break;
		}
		case 'h': usage(stdout); return 0;
		default: goto invalid;
		}
	}
	if (optind != argc || (strcmp(app.band, "uhf") && strcmp(app.band, "vhf3") &&
	    strcmp(app.band, "all")) || (app.channels && !strcmp(app.band, "all")))
		goto invalid;
	if (strtoul(app.speed, &end, 10) == 0 || *end || app.speed[0] < '0' ||
	    app.speed[0] > '9')
		goto invalid;
	if (!app.cache_path) {
		if (state && *state)
			snprintf(app.saved_cache, sizeof(app.saved_cache), "%s/cxd2880/muxes.json", state);
		else
			snprintf(app.saved_cache, sizeof(app.saved_cache), "%s/.local/state/cxd2880/muxes.json",
				 home ? home : ".");
		app.cache_path = app.saved_cache;
	}
	slash = realpath(argv[0], resolved) ? strrchr(resolved, '/') : NULL;
	if (slash) {
		*slash = 0;
		if (snprintf(app.cli, sizeof(app.cli), "%s/cxd2880", resolved) >= (int)sizeof(app.cli)
		    || access(app.cli, X_OK))
			strcpy(app.cli, "cxd2880");
	} else {
		strcpy(app.cli, "cxd2880");
	}
	if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO) ||
	    tcgetattr(STDIN_FILENO, &old)) {
		fputs("cxd2880-tui: an interactive terminal is required\n", stderr);
		return 1;
	}
	app.cache_invalid = tui_cache_load(&app.cache, app.cache_path) != 0;
	if (app.cache_invalid)
		snprintf(app.message, sizeof(app.message), "Cannot read cache; use --cache to select a new file.");
	else
		snprintf(app.message, sizeof(app.message), "%zu saved mux(es)", app.cache.count);
	app.synchronized = (term && !strcmp(term, "xterm-ghostty")) ||
			   (program && !strcmp(program, "ghostty"));
	raw = old;
	raw.c_lflag &= ~(ECHO | ICANON);
	raw.c_cc[VMIN] = raw.c_cc[VTIME] = 0;
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	sigaction(SIGHUP, &action, NULL);
	if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw)) {
		free(app.cache.rows);
		return 1;
	}
	fputs("\033[?1049h\033[?25l", stdout);
	run(&app);
	end_session(&app);
	fputs("\033[?2026l\033[0m\033[?25h\033[?1049l", stdout);
	fflush(stdout);
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
	json_object_put(app.diagnostics);
	free(app.cache.rows);
	return 0;

invalid:
	usage(stderr);
	return 2;
}
