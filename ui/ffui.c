/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * ffui - touch UI for the Flashforge Adventurer 3 Lite in Klipper mode.
 *
 * Runs on the printer's own Linux (MediaTek MT7688, OpenWrt 15.05.1, uClibc,
 * no FPU) after the Flashforge UI has been left out of the boot:
 *   - screen: /dev/fb0, fbtft ILI9341, 240x320 RGB565, mounted rotated 180
 *     degrees (the kernel's Flashforge logo is upside down in the buffer);
 *   - touch:  /dev/input/event0, ADS7843 resistive panel; raw 12-bit samples
 *     are mapped with the stock tslib calibration /opt/tslib/etc/pointercal
 *     (x = (c2 + c0*X + c1*Y) / c6, y = (c5 + c3*X + c4*Y) / c6, buffer pixels);
 *   - Klipper: Moonraker on the Klipper host over the wired link, default
 *     10.10.100.2:7125.
 * G-code requests block until Klipper has run them (homing takes seconds), so
 * each one runs in a forked child that reports back through a pipe.
 *
 * Look: cards with a tab bar (Home, Heat, Filament, Move, More) on every screen
 * but Home; text in Inter (SIL OFL 1.1), icons from Lucide (ISC), both
 * pre-rendered into fonts.h by font_gen.py.
 *
 * Print: G-code files from Moonraker, start, progress, pause, cancel, Z offset
 * during the print. Calibrate: nozzle height (first; the height of the Z endstop
 * over the bed), 3x3 bed mesh and Z offset, all with a sheet of paper. The Z
 * offset lives in Klipper's [save_variables] as z_offset; START_PRINT applies
 * it. A manual mesh is absolute (Klipper ignores zero_reference_position for
 * METHOD=manual), so saving a new mesh resets z_offset to 0: the mesh then holds
 * the height. One mesh point can be checked on its own: a paper test at that
 * point with the mesh and z_offset applied; Klipper has no command to change one
 * point, so Save runs BED_MESH_CALIBRATE METHOD=manual and enters all 9 heights
 * with TESTZ + ACCEPT (8 unchanged), checks the new profile, then SAVE_CONFIG.
 *
 * Settings: /opt/klipper/ffui.conf, key=value lines:
 *   lang=en|fi            UI language (default en; set here, not in the menus)
 *   theme=dark|light      colours (default dark; changed on the More screen)
 *   pla_nozzle= pla_bed= petg_nozzle= petg_bed=
 *                         presets (220/50, 250/70); tap a selected preset to edit
 *   moonraker_host=IP     moonraker_port=N
 *   web=TEXT              shown on the More screen, e.g. "http://klipper.local"
 *
 * Usage: ffui [-d] [-p|-f|-m|-s] [-H moonraker_ip] [-P port] [-T rows]
 *   -d debug: touch log, and taps from the FIFO /tmp/ffui.in ("tap X Y")
 *   -p/-f/-m/-s start on the Heat/Filament/Move/More screen
 *   -T N  SPI test: toggle N rows at 10 Hz for 45 s, then exit
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

typedef struct { uint8_t w, h; int8_t xo, yo; uint8_t adv, ok; uint32_t off; } glyph_t;
typedef struct { const glyph_t *g; const uint8_t *bm; int asc, desc; } font_t;
typedef struct { uint8_t w, h; uint32_t off; } icon_t;
#include "fonts.h"

#define VERSION "0.7"
#define CONF "/opt/klipper/ffui.conf"
#define TAP_FIFO "/tmp/ffui.in"
#define W 240
#define H 320
#define TAB_Y 266 /* the tab bar on every screen but Home */

/* ------------------------------------------------------------- colours -- */

typedef struct { uint8_t r, g, b; } rgb_t;
typedef struct { rgb_t bg, card, border, ink, muted, dim, chip, tab; } theme_t;
static const theme_t th_dark = {
	{ 10, 15, 24 }, { 22, 32, 48 }, { 36, 50, 72 }, { 236, 241, 248 },
	{ 130, 145, 168 }, { 78, 90, 110 }, { 32, 46, 68 }, { 15, 22, 34 },
};
static const theme_t th_light = {
	{ 238, 242, 247 }, { 255, 255, 255 }, { 221, 227, 235 }, { 17, 24, 39 },
	{ 100, 116, 139 }, { 160, 172, 188 }, { 241, 245, 249 }, { 255, 255, 255 },
};
/* one colour per function, the same in both themes */
static const rgb_t K_PRINT = { 124, 58, 237 }, K_HEAT = { 234, 88, 12 }, K_FIL = { 22, 163, 74 },
		   K_MOVE = { 37, 99, 235 }, K_CAL = { 13, 148, 136 }, K_LIGHT = { 217, 119, 6 },
		   K_MORE = { 100, 116, 139 }, K_GREEN = { 22, 163, 74 }, K_RED = { 220, 38, 38 },
		   K_COOL = { 90, 140, 220 }, K_WHITE = { 255, 255, 255 };
static int theme; /* 0 dark (default), 1 light */
static const theme_t *T = &th_dark;

static rgb_t mixc(rgb_t a, rgb_t b, int pct)
{
	rgb_t o = { (uint8_t)(a.r + ((b.r - a.r) * pct + (b.r >= a.r ? 50 : -50)) / 100),
		    (uint8_t)(a.g + ((b.g - a.g) * pct + (b.g >= a.g ? 50 : -50)) / 100),
		    (uint8_t)(a.b + ((b.b - a.b) * pct + (b.b >= a.b ? 50 : -50)) / 100) };
	return o;
}
static uint16_t c16(rgb_t c) { return (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3)); }
#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))

/* UI language: 0 English (default), 1 Finnish */
static int lang;
#define L(en, fi) (lang ? (fi) : (en))

static uint16_t bb[W * H];  /* what we draw, upright */
static uint16_t out[W * H]; /* what goes to the panel, rotated 180 */
static int fbfd = -1, tsfd = -1, tapfd = -1, debug;
static int res_pipe[2];
static const char *mr_host = "10.10.100.2";
static int mr_port = 7125;
static char conf_host[64], web_label[64];

/* presets, shared by Heat and Filament: nozzle, bed */
static int preset[2][2] = { { 220, 50 }, { 250, 70 } };
static const char *const preset_name[2] = { "PLA", "PETG" };
#define NOZ_MIN 170 /* Klipper min_extrude_temp */
#define NOZ_MAX 275 /* Klipper max_temp is 280: a reading above it shuts Klipper down, so 5 degrees stay for overshoot */
#define NOZ_REC 265 /* the 0.4 / 0.6 nozzle's rated maximum (Flashforge): a target above it is shown in red */
#define BED_MIN 40
#define BED_MAX 100 /* the stock UI's limit; Klipper max_temp is 110 so the PID's overshoot at 100 has room */

/* calibration: bed centre (X/Y endstops 159 and 4, the stock UI's G92 X80 Y-75),
   the 3x3 mesh corners and the height each mesh point starts from
   ([bed_mesh] horizontal_move_z; a manual probe cannot end above its start) */
#define BED_CX 79
#define BED_CY 79
#define MESH_MIN 9
#define MESH_STEP 70
#define MESH_START_Z 1.0 /* must equal horizontal_move_z in printer.cfg */
#define ZOFF_MIN -0.5
#define ZOFF_MAX 1.0
/* nozzle height: the probe starts ZTOP_START mm up (a manual probe cannot end at or above it) */
#define ZTOP_START 5
#define ZTOP_MIN -5.99
#define ZTOP_MAX 4.99

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ------------------------------------------------------------ settings -- */

static void load_conf(void)
{
	FILE *f = fopen(CONF, "r");
	char line[128];
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *v = strchr(line, '=');
		if (!v) continue;
		*v++ = 0;
		if (!strcmp(line, "lang")) lang = !strcmp(v, "fi");
		if (!strcmp(line, "theme")) theme = !strcmp(v, "light"), T = theme ? &th_light : &th_dark;
		if (!strcmp(line, "moonraker_host")) snprintf(conf_host, sizeof conf_host, "%s", v), mr_host = conf_host;
		if (!strcmp(line, "moonraker_port")) mr_port = atoi(v);
		if (!strcmp(line, "web")) snprintf(web_label, sizeof web_label, "%s", v);
		for (int p = 0; p < 2; p++) {
			char k[24];
			snprintf(k, sizeof k, "%s_nozzle", p ? "petg" : "pla");
			if (!strcmp(line, k)) preset[p][0] = clampi(atoi(v), NOZ_MIN, NOZ_MAX);
			snprintf(k, sizeof k, "%s_bed", p ? "petg" : "pla");
			if (!strcmp(line, k)) preset[p][1] = atoi(v) < BED_MIN ? 0 : clampi(atoi(v), BED_MIN, BED_MAX);
		}
	}
	fclose(f);
}

static int save_conf(void)
{
	FILE *f = fopen(CONF ".tmp", "w");
	if (!f) return -1;
	fprintf(f, "lang=%s\n", lang ? "fi" : "en");
	fprintf(f, "theme=%s\n", theme ? "light" : "dark");
	fprintf(f, "pla_nozzle=%d\npla_bed=%d\npetg_nozzle=%d\npetg_bed=%d\n", preset[0][0], preset[0][1], preset[1][0],
		preset[1][1]);
	if (conf_host[0]) fprintf(f, "moonraker_host=%s\n", conf_host);
	if (mr_port != 7125) fprintf(f, "moonraker_port=%d\n", mr_port);
	if (web_label[0]) fprintf(f, "web=%s\n", web_label);
	if (fclose(f)) return -1;
	return rename(CONF ".tmp", CONF);
}

/* ------------------------------------------------------------- drawing -- */

static void fill(int x, int y, int w, int h, uint16_t c)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	for (int j = 0; j < h; j++) {
		uint16_t *p = bb + (y + j) * W + x;
		for (int i = 0; i < w; i++) p[i] = c;
	}
}

static inline uint16_t blend(uint16_t d, uint16_t s, int a)
{
	int dr = d >> 11, dg = (d >> 5) & 63, db = d & 31;
	int sr = s >> 11, sg = (s >> 5) & 63, sb = s & 31;
	int r = (sr * a + dr * (255 - a) + 127) / 255;
	int g = (sg * a + dg * (255 - a) + 127) / 255;
	int b = (sb * a + db * (255 - a) + 127) / 255;
	return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline void plot(int x, int y, uint16_t c, int a)
{
	if (a <= 0 || x < 0 || y < 0 || x >= W || y >= H) return;
	uint16_t *p = &bb[y * W + x];
	*p = a >= 255 ? c : blend(*p, c, a);
}

/* Anti-aliased corners: coverage of a quarter circle of radius r, 4x4
   samples per pixel, computed once per radius. cov[j*r+i] is the pixel at
   i, j from the corner square's outer corner. */
static const uint8_t *corner_cov(int r)
{
	static uint8_t *cache[41];
	if (r < 1 || r > 40) return NULL;
	if (cache[r]) return cache[r];
	uint8_t *m = malloc(r * r);
	if (!m) return NULL;
	int R = r * 8, R2 = R * R;
	for (int j = 0; j < r; j++)
		for (int i = 0; i < r; i++) {
			int n = 0;
			for (int sj = 0; sj < 4; sj++)
				for (int si = 0; si < 4; si++) {
					int dx = R - (i * 8 + si * 2 + 1), dy = R - (j * 8 + sj * 2 + 1);
					n += dx * dx + dy * dy <= R2;
				}
			m[j * r + i] = (uint8_t)(n * 255 / 16);
		}
	return cache[r] = m;
}

/* filled rounded rectangle with smooth corners */
static void rr(int x, int y, int w, int h, int r, uint16_t c)
{
	if (w <= 0 || h <= 0) return;
	if (r * 2 > h) r = h / 2;
	if (r * 2 > w) r = w / 2;
	const uint8_t *cv = corner_cov(r);
	if (!cv) {
		fill(x, y, w, h, c);
		return;
	}
	fill(x, y + r, w, h - 2 * r, c);
	fill(x + r, y, w - 2 * r, r, c);
	fill(x + r, y + h - r, w - 2 * r, r, c);
	for (int j = 0; j < r; j++)
		for (int i = 0; i < r; i++) {
			int a = cv[j * r + i];
			if (!a) continue;
			plot(x + i, y + j, c, a);
			plot(x + w - 1 - i, y + j, c, a);
			plot(x + i, y + h - 1 - j, c, a);
			plot(x + w - 1 - i, y + h - 1 - j, c, a);
		}
}

/* rounded rectangle with a border of bw pixels */
static void rr_box(int x, int y, int w, int h, int r, uint16_t fillc, uint16_t border, int bw)
{
	rr(x, y, w, h, r, border);
	rr(x + bw, y + bw, w - 2 * bw, h - 2 * bw, r > bw ? r - bw : 0, fillc);
}

/* circle centred on the pixel corner cx, cy */
static void circle(int cx, int cy, int r, uint16_t c) { rr(cx - r, cy - r, 2 * r, 2 * r, r, c); }

static void icon(int id, int cx, int cy, uint16_t c)
{
	const icon_t *ic = &icons[id];
	const uint8_t *m = icon_bm + ic->off;
	int x0 = cx - ic->w / 2, y0 = cy - ic->h / 2;
	for (int j = 0; j < ic->h; j++)
		for (int i = 0; i < ic->w; i++) plot(x0 + i, y0 + j, c, m[j * ic->w + i]);
}

static int icon_w(int id) { return icons[id].w; }

/* next Latin-1 code point from UTF-8; a few symbols are parked in C1 slots */
static int next_cp(const char **sp)
{
	const unsigned char *s = (const unsigned char *)*sp;
	int cp = '?';
	if (s[0] < 0x80) {
		cp = s[0];
		*sp += 1;
	} else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
		cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
		*sp += 2;
	} else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
		int u = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
		cp = u == 0x2013 ? 0x96 : u == 0x2026 ? 0x85 : u == 0x2192 ? 0x80 : '?';
		*sp += 3;
	} else {
		*sp += 1;
	}
	return cp > 255 ? '?' : cp;
}

static const glyph_t *glyph(const font_t *f, int cp)
{
	const glyph_t *g = &f->g[cp];
	return g->ok ? g : &f->g['?'];
}

static int text_w(const font_t *f, const char *s)
{
	int w = 0;
	while (*s && *s != '\n') w += glyph(f, next_cp(&s))->adv;
	return w;
}

/* draws one line at baseline y, returns its width */
static int text(const font_t *f, int x, int y, const char *s, uint16_t c)
{
	int x0 = x;
	while (*s && *s != '\n') {
		const glyph_t *g = glyph(f, next_cp(&s));
		const uint8_t *m = f->bm + g->off;
		for (int j = 0; j < g->h; j++)
			for (int i = 0; i < g->w; i++) plot(x + g->xo + i, y + g->yo + j, c, m[j * g->w + i]);
		x += g->adv;
	}
	return x - x0;
}

static int text_r(const font_t *f, int right, int y, const char *s, uint16_t c)
{
	return text(f, right - text_w(f, s), y, s, c);
}

/* centred on cx, baseline y */
static void text_c(const font_t *f, int cx, int y, const char *s, uint16_t c)
{
	text(f, cx - (text_w(f, s) + 1) / 2, y, s, c);
}

/* centred on cx, cy (the middle of the font's ascent and descent, as PIL's "mm") */
static void text_mm(const font_t *f, int cx, int cy, const char *s, uint16_t c)
{
	text_c(f, cx, cy + (f->asc - f->desc) / 2, s, c);
}

/* the first font in the list (largest first) that fits maxw */
static const font_t *fit(const char *s, int maxw, const font_t *a, const font_t *b)
{
	return text_w(a, s) <= maxw || !b ? a : b;
}

/* word-wrapped text from baseline y; returns the number of lines drawn */
static int text_wrap(const font_t *f, int x, int y, int maxw, int lh, int maxlines, const char *s, uint16_t c)
{
	char tmp[160];
	int lines = 0;
	while (*s && lines < maxlines) {
		while (*s == ' ') s++;
		int best = 0, j = 0;
		for (;;) {
			while (s[j] && s[j] != ' ' && s[j] != '\n') j++;
			int len = j < (int)sizeof tmp - 1 ? j : (int)sizeof tmp - 1;
			memcpy(tmp, s, len);
			tmp[len] = 0;
			if (best && text_w(f, tmp) > maxw) break;
			best = len;
			if (!s[j] || s[j] == '\n') break;
			j++;
		}
		if (lines == maxlines - 1 && s[best] && s[best] != '\n') {
			/* last line and more text: cut it with an ellipsis */
			int len = best;
			for (;;) {
				snprintf(tmp, sizeof tmp, "%.*s…", len, s);
				if (len <= 1 || text_w(f, tmp) <= maxw) break;
				len--;
			}
		} else {
			memcpy(tmp, s, best);
			tmp[best] = 0;
		}
		text(f, x, y + lines * lh, tmp, c);
		lines++;
		s += best;
		if (*s == ' ' || *s == '\n') s++;
	}
	return lines;
}

/* Only the changed rows go to the panel. Through mmap, fbtft's deferred I/O
   sends just the touched pages' rows over SPI; a write() would send the
   whole 150 KB frame every time. Long SPI transfers delay the printer's
   serial bridge to the motion MCU (measured: full frames made Klipper
   retransmit; one came during homing -> "Timer too close"). */
static uint16_t *fbmem;
static long long last_flush_ms;
static int mcu_busy; /* Klipper is moving something: keep SPI transfers short */

static void flush(void)
{
	static uint16_t last[W * H];
	static int have_last;
	int y0 = -1, y1 = -1;
	for (int i = 0; i < W * H; i++) out[W * H - 1 - i] = bb[i];
	for (int y = 0; y < H; y++) {
		if (have_last && !memcmp(out + y * W, last + y * W, W * 2)) continue;
		if (y0 < 0) y0 = y;
		y1 = y;
	}
	if (y0 < 0) return;
	int n = (y1 - y0 + 1) * W;
	if (fbmem && mcu_busy && y1 - y0 >= 64) {
		/* Klipper is moving: send big changes in 64-row pieces, each its own short SPI transfer */
		for (int y = y0; y <= y1; y += 64) {
			int rows = y1 - y + 1 < 64 ? y1 - y + 1 : 64;
			memcpy(fbmem + y * W, out + y * W, rows * W * 2);
			if (y + rows <= y1) usleep(80000);
		}
	} else if (fbmem) {
		memcpy(fbmem + y0 * W, out + y0 * W, n * 2);
	} else if (pwrite(fbfd, out, sizeof out, 0) != (ssize_t)sizeof out) {
		perror("fb write");
	}
	if (debug) printf("flush rows %d-%d%s\n", y0, y1, mcu_busy ? " (busy)" : "");
	memcpy(last + y0 * W, out + y0 * W, n * 2);
	have_last = 1;
	last_flush_ms = now_ms();
}
/* ------------------------------------------------------------ moonraker -- */

static int tcp_connect(int timeout_ms)
{
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons(mr_port);
	inet_pton(AF_INET, mr_host, &a.sin_addr);
	int s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) return -1;
	fcntl(s, F_SETFL, O_NONBLOCK);
	if (connect(s, (struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) {
		close(s);
		return -1;
	}
	struct pollfd p = { s, POLLOUT, 0 };
	int err = 0;
	socklen_t el = sizeof err;
	if (poll(&p, 1, timeout_ms) != 1 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) || err) {
		close(s);
		return -1;
	}
	fcntl(s, F_SETFL, 0);
	return s;
}

/* HTTP/1.0 request; returns status code (-1 on failure), body into buf */
static int http(const char *method, const char *path, char *buf, int bufsz, int timeout_ms)
{
	int s = tcp_connect(timeout_ms < 1500 ? timeout_ms : 1500);
	if (s < 0) return -1;
	struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	char req[1024];
	int n = snprintf(req, sizeof req, "%s %s HTTP/1.0\r\nHost: %s\r\nContent-Length: 0\r\n\r\n", method, path,
			 mr_host);
	if (write(s, req, n) != n) {
		close(s);
		return -1;
	}
	int got = 0, r;
	while (got < bufsz - 1 && (r = read(s, buf + got, bufsz - 1 - got)) > 0) got += r;
	close(s);
	buf[got] = 0;
	int code = -1;
	if (sscanf(buf, "HTTP/%*s %d", &code) != 1) return -1;
	char *body = strstr(buf, "\r\n\r\n");
	if (body) memmove(buf, body + 4, strlen(body + 4) + 1);
	return code;
}

static void urlenc(const char *in, char *o, int n)
{
	static const char hex[] = "0123456789ABCDEF";
	int k = 0;
	for (; *in && k < n - 4; in++) {
		unsigned char c = (unsigned char)*in;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.~", c)) {
			o[k++] = c;
		} else {
			o[k++] = '%';
			o[k++] = hex[c >> 4];
			o[k++] = hex[c & 15];
		}
	}
	o[k] = 0;
}

/* minimal JSON lookups: first occurrence of "key": after s */
static const char *jval(const char *s, const char *key)
{
	char k[64];
	snprintf(k, sizeof k, "\"%s\"", key);
	const char *p = s ? strstr(s, k) : NULL;
	if (!p) return NULL;
	p += strlen(k);
	while (*p == ' ' || *p == ':') p++;
	return p;
}

static double jnum(const char *s, const char *key, double def)
{
	const char *p = jval(s, key);
	return p && (*p == '-' || (*p >= '0' && *p <= '9')) ? strtod(p, NULL) : def;
}

static void jstr(const char *s, const char *key, char *o, int n)
{
	const char *p = jval(s, key);
	int k = 0;
	if (p && *p == '"') {
		for (p++; *p && *p != '"' && k < n - 4; p++) {
			if (*p == '\\' && p[1]) {
				p++;
				if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
					/* ä and the like (file names): back to UTF-8 */
					char hx[5] = { p[1], p[2], p[3], p[4], 0 };
					unsigned u = (unsigned)strtoul(hx, NULL, 16);
					p += 4;
					if (!u) continue;
					if (u < 0x80) {
						o[k++] = (char)u;
					} else if (u < 0x800) {
						o[k++] = (char)(0xC0 | (u >> 6));
						o[k++] = (char)(0x80 | (u & 63));
					} else {
						o[k++] = (char)(0xE0 | (u >> 12));
						o[k++] = (char)(0x80 | ((u >> 6) & 63));
						o[k++] = (char)(0x80 | (u & 63));
					}
				} else {
					o[k++] = *p == 'n' ? ' ' : *p;
				}
			} else {
				o[k++] = *p;
			}
		}
	}
	o[k] = 0;
}

/* the numbers of a JSON array at p (nested arrays flattened, nulls skipped), up to max; returns how many */
static int jarray(const char *p, double *out, int max)
{
	int depth = 0, n = 0;
	if (!p || *p != '[') return 0;
	for (; *p; p++) {
		if (*p == '[') {
			depth++;
		} else if (*p == ']') {
			if (--depth == 0) break;
		} else if ((*p == '-' || (*p >= '0' && *p <= '9')) && n < max) {
			char *end;
			out[n++] = strtod(p, &end);
			p = end - 1;
		}
	}
	return n;
}

/* append to a string buffer */
static void cat(char *o, int n, const char *fmt, ...)
{
	int k = (int)strlen(o);
	if (k >= n - 1) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(o + k, n - k, fmt, ap);
	va_end(ap);
}

/* ---------------------------------------------------------------- state -- */

static struct {
	int link;               /* Moonraker answered */
	char klippy[16];        /* ready / startup / error / shutdown / disconnected */
	char message[160];
	char job[16];           /* print_stats.state */
	double ext, ext_t, bed, bed_t, led, progress;
	double pos[4];
	char homed[8];
	char endstop[3][12]; /* x, y, z: TRIGGERED / open (Info screen only) */
	int busy;               /* idle_timeout "Printing": Klipper is running commands (moves, homing) */
	char fname[128];        /* print_stats.filename */
	char pmsg[120];         /* print_stats.message (why a print stopped) */
	double pdur, fused;     /* print_duration (s), filament_used (mm) */
	int layer, layers;      /* print_stats.info; 0 when the slicer does not send SET_PRINT_STATS_INFO */
	double zoff;            /* gcode_move.homing_origin Z: the Z offset in use */
	int has_vars;           /* [save_variables] is in printer.cfg */
	double zsaved;          /* its z_offset (0 until saved) */
	int mp_active;          /* a manual probe (a bed mesh point) waits for TESTZ / ACCEPT */
	double mp_z;            /* its nozzle height */
	int has_mesh;           /* bed_mesh profile "default" exists */
	double mesh[9];         /* its points: rows from Y min (front), columns from X min (left) */
	double fan;             /* part/heatbreak fan speed 0..1 as running */
	double spd;             /* gcode_move.speed_factor (M220), 1 = 100 % */
	double fan_min;         /* printer.cfg _HEATBREAK min_speed while the nozzle is hot; -1 without it */
	double mcu_t;           /* mainboard (MCU) temperature; -1 without [temperature_sensor mcu_temp] */
	int z_set;              /* _CALIBRATION z_set: the nozzle height has been measured; 1 without the macro */
	double z_top;           /* _CALIBRATION z_top: height of the Z endstop (mm); 0 without the macro */
	double z_max;           /* _CALIBRATION z_max: position_max of Z (mm); 0 when missing */
} st;

static int screen_is_info;
static int ever_linked; /* until Moonraker has answered once, "no link" means "still starting" */

static void fetch_status(void)
{
	static char buf[16384];
	int code = http("GET",
			"/printer/objects/query?webhooks"
			"&print_stats=state,filename,print_duration,filament_used,message,info"
			"&extruder=temperature,target&heater_bed=temperature,target&toolhead=homed_axes,position"
			"&output_pin%20led=value&display_status=progress&idle_timeout=state&gcode_move=homing_origin,speed_factor"
			"&manual_probe=is_active,z_position&save_variables=variables&bed_mesh=profiles&fan=speed"
			"&gcode_macro%20_HEATBREAK=min_speed&temperature_sensor%20mcu_temp=temperature"
			"&gcode_macro%20_CALIBRATION=z_set,z_top,z_max",
			buf, 12288, 1500);
	if (code == 200) {
		st.link = ever_linked = 1;
		const char *w = jval(buf, "webhooks");
		jstr(w, "state", st.klippy, sizeof st.klippy);
		jstr(w, "state_message", st.message, sizeof st.message);
		const char *ps = jval(buf, "print_stats");
		jstr(ps, "state", st.job, sizeof st.job);
		jstr(ps, "filename", st.fname, sizeof st.fname);
		jstr(ps, "message", st.pmsg, sizeof st.pmsg);
		st.pdur = jnum(ps, "print_duration", 0);
		st.fused = jnum(ps, "filament_used", 0);
		st.layer = (int)jnum(ps, "current_layer", 0);
		st.layers = (int)jnum(ps, "total_layer", 0);
		double ho[4] = { 0, 0, 0, 0 };
		jarray(jval(jval(buf, "gcode_move"), "homing_origin"), ho, 4);
		st.zoff = ho[2];
		st.spd = jnum(jval(buf, "gcode_move"), "speed_factor", 1);
		st.fan = jnum(jval(buf, "fan"), "speed", 0);
		const char *hb = jval(buf, "gcode_macro _HEATBREAK");
		st.fan_min = hb ? jnum(hb, "min_speed", -1) : -1;
		st.mcu_t = jnum(jval(buf, "temperature_sensor mcu_temp"), "temperature", -1);
		const char *zc = jval(buf, "gcode_macro _CALIBRATION");
		st.z_set = zc ? (int)jnum(zc, "z_set", 0) : 1;
		st.z_top = zc ? jnum(zc, "z_top", 0) : 0;
		st.z_max = zc ? jnum(zc, "z_max", 0) : 0;
		const char *mp = jval(buf, "manual_probe"), *ia = jval(mp, "is_active");
		st.mp_active = ia && !strncmp(ia, "true", 4);
		st.mp_z = jnum(mp, "z_position", 0);
		/* objects Klipper does not have are left out of the answer */
		const char *sv = jval(buf, "save_variables");
		st.has_vars = sv != NULL;
		st.zsaved = sv ? jnum(sv, "z_offset", 0) : 0;
		const char *pr = jval(jval(buf, "bed_mesh"), "profiles");
		const char *df = pr && *pr == '{' ? jval(pr, "default") : NULL;
		st.has_mesh = df && jarray(jval(df, "points"), st.mesh, 9) == 9;
		const char *e = jval(buf, "extruder");
		st.ext = jnum(e, "temperature", -1);
		st.ext_t = jnum(e, "target", 0);
		const char *b = jval(buf, "heater_bed");
		st.bed = jnum(b, "temperature", -1);
		st.bed_t = jnum(b, "target", 0);
		st.led = jnum(jval(buf, "output_pin led"), "value", -1);
		st.progress = jnum(jval(buf, "display_status"), "progress", 0);
		char it[16];
		jstr(jval(buf, "idle_timeout"), "state", it, sizeof it);
		st.busy = !strcmp(it, "Printing");
		mcu_busy = st.busy || !strcmp(st.job, "printing");
		if (screen_is_info && !strcmp(st.klippy, "ready") &&
		    http("GET", "/printer/query_endstops/status", buf + 12288, 4096, 1500) == 200) {
			jstr(buf + 12288, "stepper_x", st.endstop[0], sizeof st.endstop[0]);
			jstr(buf + 12288, "stepper_y", st.endstop[1], sizeof st.endstop[1]);
			jstr(buf + 12288, "stepper_z", st.endstop[2], sizeof st.endstop[2]);
		}
		const char *t = jval(buf, "toolhead");
		jstr(t, "homed_axes", st.homed, sizeof st.homed);
		const char *p = jval(t, "position");
		if (p && *p == '[') {
			p++;
			for (int i = 0; i < 4; i++) {
				char *end;
				st.pos[i] = strtod(p, &end);
				p = end;
				while (*p == ',' || *p == ' ') p++;
			}
		}
		return;
	}
	/* Klippy not ready: /printer/objects is not served, ask Moonraker itself */
	code = http("GET", "/server/info", buf, sizeof buf, 1500);
	st.link = code == 200;
	ever_linked |= st.link;
	st.message[0] = 0;
	st.homed[0] = 0;
	st.busy = mcu_busy = 0;
	st.mp_active = 0;
	if (st.link)
		jstr(buf, "klippy_state", st.klippy, sizeof st.klippy);
	else
		strcpy(st.klippy, "nolink");
}

static int ready(void) { return st.link && !strcmp(st.klippy, "ready"); }
static int printing(void) { return ready() && (!strcmp(st.job, "printing") || !strcmp(st.job, "paused")); }
static int idle_ready(void) { return ready() && !printing(); }

enum { SCR_HOME, SCR_HEAT, SCR_FIL, SCR_MOVE, SCR_MORE, SCR_PRINT, SCR_CAL, SCR_ZCAL, SCR_MESH, SCR_ZTOP };

/* ---------------------------------------------------------------- files -- */

/* G-code files in Moonraker's gcodes folder, with what the slicer wrote in them */
typedef struct {
	char name[128];       /* as listed, e.g. "cube_PLA_15m.gcode" */
	double modified;      /* unix time */
	double est;           /* slicer's print time estimate (s), -1 unknown */
	double fil_mm, fil_g; /* filament, -1 unknown */
	double layer_h, height;
	int t_ext, t_bed;     /* first layer temperatures */
	char mat[16], slicer[40];
} gfile_t;

#define MAX_FILES 100
static gfile_t files[MAX_FILES], cur_meta;
static int nfiles, files_state; /* files_state: 0 not listed yet, 1 listed, -1 the last listing failed */
static long long files_next;

static int is_gcode(const char *n)
{
	const char *e = strrchr(n, '.');
	return e && (!strcasecmp(e, ".gcode") || !strcasecmp(e, ".g") || !strcasecmp(e, ".gco"));
}

/* the name to show: without .gcode */
static void disp_name(char *o, int n, const char *name)
{
	snprintf(o, n, "%s", name);
	char *e = strrchr(o, '.');
	if (e && e != o && is_gcode(o)) *e = 0;
}

/* one file object (Moonraker's directory listing or metadata answer); o must end where the object ends */
static void file_from_json(gfile_t *f, const char *o)
{
	char ver[24];
	memset(f, 0, sizeof *f);
	jstr(o, "filename", f->name, sizeof f->name);
	f->modified = jnum(o, "modified", 0);
	f->est = jnum(o, "estimated_time", -1);
	f->fil_mm = jnum(o, "filament_total", -1);
	f->fil_g = jnum(o, "filament_weight_total", -1);
	f->layer_h = jnum(o, "layer_height", -1);
	f->height = jnum(o, "object_height", -1);
	f->t_ext = (int)jnum(o, "first_layer_extr_temp", 0);
	f->t_bed = (int)jnum(o, "first_layer_bed_temp", 0);
	jstr(o, "filament_type", f->mat, sizeof f->mat);
	f->mat[strcspn(f->mat, ";")] = 0; /* "PLA;PLA" for more than one extruder in the slicer */
	jstr(o, "slicer", f->slicer, sizeof f->slicer);
	jstr(o, "slicer_version", ver, sizeof ver);
	if (f->slicer[0] && ver[0]) cat(f->slicer, sizeof f->slicer, " %s", ver);
}

static int cmp_newest(const void *a, const void *b)
{
	double d = ((const gfile_t *)b)->modified - ((const gfile_t *)a)->modified;
	return d > 0 ? 1 : d < 0 ? -1 : 0;
}

static void fetch_files(void)
{
	static char buf[131072];
	int code = http("GET", "/server/files/directory?path=gcodes&extended=true", buf, sizeof buf, 3000);
	if (code != 200) {
		files_state = -1;
		return;
	}
	files_state = 1;
	nfiles = 0;
	/* the "files" array; each {...} in it is one file, cut out with a NUL while it is read */
	char *p = buf;
	while ((p = (char *)jval(p, "files")) && *p != '[') ;
	if (!p) return;
	int depth = 0, instr = 0;
	char *start = NULL;
	for (char *q = p + 1; *q; q++) {
		if (instr) {
			if (*q == '\\' && q[1])
				q++;
			else if (*q == '"')
				instr = 0;
			continue;
		}
		if (*q == '"') {
			instr = 1;
		} else if (*q == '{' || *q == '[') {
			if (depth++ == 0 && *q == '{') start = q;
		} else if (*q == '}' || *q == ']') {
			if (depth == 0) break; /* the end of "files" */
			if (--depth == 0 && start) {
				char keep = q[1];
				gfile_t f;
				q[1] = 0;
				file_from_json(&f, start);
				q[1] = keep;
				start = NULL;
				if (f.name[0] && is_gcode(f.name) && nfiles < MAX_FILES) files[nfiles++] = f;
			}
		}
	}
	qsort(files, nfiles, sizeof files[0], cmp_newest);
}

/* what the slicer wrote in the file being printed: from the list, else asked once */
static const gfile_t *job_meta(void)
{
	for (int i = 0; i < nfiles; i++)
		if (!strcmp(files[i].name, st.fname)) return &files[i];
	return st.fname[0] && !strcmp(cur_meta.name, st.fname) ? &cur_meta : NULL;
}

static void fetch_job_meta(void)
{
	static char buf[16384], asked[128];
	char enc[400], path[480];
	if (!st.fname[0] || job_meta() || !strcmp(asked, st.fname)) return;
	snprintf(asked, sizeof asked, "%s", st.fname);
	urlenc(st.fname, enc, sizeof enc);
	snprintf(path, sizeof path, "/server/files/metadata?filename=%s", enc);
	if (http("GET", path, buf, sizeof buf, 1500) == 200) {
		file_from_json(&cur_meta, buf);
		snprintf(cur_meta.name, sizeof cur_meta.name, "%s", st.fname);
	}
}

/* ---------------------------------------------------------------- toast -- */

static char toast[160];
static int toast_bad;
static long long toast_until;

static void say(int bad, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(toast, sizeof toast, fmt, ap);
	va_end(ap);
	toast_bad = bad;
	toast_until = now_ms() + (bad ? 6000 : 2500);
}

/* ------------------------------------------------------------- commands -- */

/* result tags: what the main loop does when a request comes back */
enum { T_GEN, T_QUIET, T_TEMP, T_FHEAT, T_FIL, T_ZADJ, T_TESTZ, T_CALPREP, T_CALGO, T_ACCEPT, T_CALEND, T_MSAVE, T_PSTART,
       T_ZSAVE, T_MSWRITE };

/* Requests are queued and sent by the main loop after the screen update for
   the tap has been flushed (+150 ms), so a homing never starts while the
   panel's SPI transfer is slowing the MCU bridge. */
typedef struct { int tag; char label[64]; char path[1000]; } pending_t;
static pending_t pend[6];
static int npend;
static void run_request(int tag, const char *label, const char *path);

/* returns 0 when queued, -1 when the queue is full */
static int post_async(int tag, const char *label, const char *path)
{
	if (npend >= (int)(sizeof pend / sizeof pend[0])) {
		say(1, "%s", L("Busy, try again", "Varattu, yritä uudelleen"));
		return -1;
	}
	if (tag == T_GEN) say(0, "%s…", label);
	pend[npend].tag = tag;
	snprintf(pend[npend].label, sizeof pend[npend].label, "%s", label);
	snprintf(pend[npend].path, sizeof pend[npend].path, "%s", path);
	npend++;
	return 0;
}

static void dispatch_pending(void)
{
	if (!npend) return;
	long long d = now_ms() - last_flush_ms;
	if (d >= 0 && d < 150) usleep((useconds_t)(150 - d) * 1000);
	for (int i = 0; i < npend; i++) run_request(pend[i].tag, pend[i].label, pend[i].path);
	npend = 0;
}

/* run a G-code script (or a POST endpoint) in a child; "OK|ERR tag text" comes back on res_pipe */
static void run_request(int tag, const char *label, const char *path)
{
	pid_t pid = fork();
	if (pid != 0) {
		if (pid < 0) say(1, "fork: %s", strerror(errno));
		return;
	}
	static char buf[4096];
	char line[220];
	int code = http("POST", path, buf, sizeof buf, 300000);
	if (code == 200) {
		snprintf(line, sizeof line, "OK %d %s\n", tag, label);
	} else {
		char m[160];
		jstr(jval(buf, "error"), "message", m, sizeof m);
		snprintf(line, sizeof line, "ERR %d %s\n", tag,
			 m[0] ? m : code < 0 ? L("no link to Klipper", "ei yhteyttä Klipperiin") : L("error", "virhe"));
	}
	if (write(res_pipe[1], line, strlen(line)) < 0) _exit(1);
	_exit(0);
}

static int gcode(int tag, const char *label, const char *script)
{
	char enc[900], path[1000], logl[300];
	int k = 0;
	for (const char *p = script; *p && k < (int)sizeof logl - 4; p++) {
		if (*p == '\n') {
			memcpy(logl + k, " | ", 3);
			k += 3;
		} else {
			logl[k++] = *p;
		}
	}
	logl[k] = 0;
	printf("gcode: %s\n", logl);
	urlenc(script, enc, sizeof enc);
	snprintf(path, sizeof path, "/printer/gcode/script?script=%s", enc);
	return post_async(tag, label, path);
}

/* ------------------------------------------------------------ heaters -- */

/* Targets the user is setting with -/+; sent 0.7 s after the last tap, so
   quick taps become one command and cannot arrive out of order. */
static int want[2] = { -1, -1 }; /* extruder, bed; -1 = nothing pending */
static long long want_at, want_clear_at;
static const int tmin[2] = { NOZ_MIN, BED_MIN }, tmax[2] = { NOZ_MAX, BED_MAX }; /* max_temp 280 / 110 in printer.cfg */
static int ui_fan; /* the UI turned the part fan on for a hot nozzle (it also cools the heatbreak) */

static int target_of(int h) { return want[h] >= 0 ? want[h] : (int)((h ? st.bed_t : st.ext_t) + 0.5); }

static void temp_bump(int h, int d)
{
	int cur = target_of(h), v;
	if (cur <= 0)
		v = d > 0 ? tmin[h] : 0;
	else if (cur + d < tmin[h])
		v = 0;
	else
		v = cur + d > tmax[h] ? tmax[h] : cur + d;
	want[h] = v;
	want_at = now_ms() + 700;
	want_clear_at = 0;
}

static void temp_send(void)
{
	char s[240];
	int n = 0;
	if (want[0] > 0 && !printing()) { /* during a print the slicer owns the fan */
		n += snprintf(s + n, sizeof s - n, "M106 S255\n");
		ui_fan = 1;
	}
	if (want[0] >= 0) n += snprintf(s + n, sizeof s - n, "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=%d\n", want[0]);
	if (want[1] >= 0) n += snprintf(s + n, sizeof s - n, "SET_HEATER_TEMPERATURE HEATER=heater_bed TARGET=%d\n", want[1]);
	want_at = 0;
	want_clear_at = now_ms() + 5000;
	if (!n) return;
	s[n - 1] = 0;
	gcode(T_TEMP, "", s);
}

static void temp_set(int ext, int bed)
{
	want[0] = ext;
	want[1] = bed;
	temp_send();
}

/* drop the pending values once Klipper reports them (or after 5 s) */
static void temp_settle(void)
{
	if (!want_clear_at) return;
	int done = 1;
	for (int h = 0; h < 2; h++) {
		double t = h ? st.bed_t : st.ext_t;
		if (want[h] >= 0 && (t < want[h] - 0.5 || t > want[h] + 0.5)) done = 0;
	}
	if (done || now_ms() >= want_clear_at) {
		want[0] = want[1] = -1;
		want_clear_at = 0;
	}
}

/* ------------------------------------------------ print screen tiles -- */

/* Nozzle, bed, fan and speed on the print screen: a tap on a tile shows -/+ for it in place of
   the Z offset row. Fan and speed go out like the temperatures, 0.7 s after the last tap. */
enum { JT_NOZ, JT_BED, JT_FAN, JT_SPD };
static int jt_sel = -1;             /* the tile whose -/+ row is shown */
static long long jt_until;          /* that row closes by itself 15 s after the last tap */
static int fs_want[2] = { -1, -1 }; /* fan %, speed %; -1 = nothing pending */
static long long fs_at, fs_clear_at;

/* printer.cfg _HEATBREAK keeps the fan at min_speed while the nozzle heats or is above 50 C */
static int fan_floor(void)
{
	return st.fan_min > 0 && (st.ext_t > 0.5 || st.ext > 50) ? (int)(st.fan_min * 100 + 0.5) : 0;
}
static int fan_of(void) { return fs_want[0] >= 0 ? fs_want[0] : (int)(st.fan * 100 + 0.5); }
static int spd_of(void) { return fs_want[1] >= 0 ? fs_want[1] : (int)(st.spd * 100 + 0.5); }

/* can the selected value go down (dir < 0) or up? During a print the nozzle stays at or
   above the extrusion minimum: a slip of the finger must not switch it off. */
static int jt_can(int dir)
{
	int v;
	switch (jt_sel) {
	case JT_NOZ: v = target_of(0); return dir < 0 ? v - 5 >= (printing() ? NOZ_MIN : 0) && v > 0 : v < NOZ_MAX;
	case JT_BED: v = target_of(1); return dir < 0 ? v > 0 : v < BED_MAX;
	case JT_FAN: v = fan_of(); return dir < 0 ? v > fan_floor() : v < 100;
	case JT_SPD: v = spd_of(); return dir < 0 ? v > 20 : v < 200;
	}
	return 0;
}

static void jt_bump(int dir)
{
	jt_until = now_ms() + 15000;
	if (!jt_can(dir)) return;
	if (jt_sel == JT_NOZ || jt_sel == JT_BED) {
		temp_bump(jt_sel == JT_BED, 5 * dir);
		return;
	}
	int k = jt_sel == JT_SPD, cur = k ? spd_of() : fan_of();
	int lo = k ? 20 : fan_floor(), hi = k ? 200 : 100;
	int v = dir > 0 ? (cur / 10 + 1) * 10 : cur > 0 ? (cur - 1) / 10 * 10 : 0; /* to the next 10 % */
	fs_want[k] = v < lo ? lo : v > hi ? hi : v;
	fs_at = now_ms() + 700;
	fs_clear_at = 0;
}

static void fs_send(void)
{
	char s[64];
	int n = 0;
	if (fs_want[0] >= 0) n += snprintf(s + n, sizeof s - n, "M106 S%d\n", (fs_want[0] * 255 + 50) / 100);
	if (fs_want[1] >= 0) n += snprintf(s + n, sizeof s - n, "M220 S%d\n", fs_want[1]);
	fs_at = 0;
	fs_clear_at = now_ms() + 5000;
	if (!n) return;
	s[n - 1] = 0;
	gcode(T_GEN, "", s);
}

/* drop the pending fan / speed once Klipper reports them (or after 5 s) */
static void fs_settle(void)
{
	if (!fs_clear_at) return;
	int f = (int)(st.fan * 100 + 0.5), sp = (int)(st.spd * 100 + 0.5);
	if ((fs_want[0] < 0 || abs(f - fs_want[0]) <= 1) && (fs_want[1] < 0 || abs(sp - fs_want[1]) <= 1)) fs_clear_at = 1;
	if (now_ms() >= fs_clear_at) {
		fs_want[0] = fs_want[1] = -1;
		fs_clear_at = 0;
	}
}

/* ----------------------------------------------------------- filament -- */

/* Load and unload run in short extruder moves until the user presses Stop,
   so nothing waits on a guessed length and Stop never needs M112 (in Klipper
   that is an emergency shutdown). The Klippventurer config's FILAMENT_LOAD feeds 465 mm
   fast + 25 mm slow on this extruder (rotation_distance 33.5), its UNLOAD
   retracts 530 mm; the stock UI pushes 10 mm before retracting. */
#define LOAD_FAST_MM 440 /* fast feed up to here (Klippventurer config: 465 fast), then slow */
#define FIL_MAX_MM 600   /* safety stop if nobody presses Stop */
enum { F_IDLE, F_HEAT, F_RUN };
#define fil_temp(m) preset[m][0] /* the material presets' nozzle temperatures */
static int f_state, f_dir, f_busy, f_last, f_pushed, f_heated, f_mat;
static int f_done; /* mm moved in the main direction */

static void fil_start(int dir)
{
	char s[160];
	f_dir = dir;
	f_done = 0;
	f_pushed = 0;
	f_state = F_HEAT;
	/* only a nozzle this feed turned on goes off when leaving the screen; a preheat stays */
	if (st.ext_t < 0.5 && want[0] <= 0) f_heated = 1;
	ui_fan = 1;
	snprintf(s, sizeof s, "M106 S255\nSET_HEATER_TEMPERATURE HEATER=extruder TARGET=%d", fil_temp(f_mat));
	gcode(T_FHEAT, "", s);
}

static void fil_stop(const char *why)
{
	if (f_state == F_IDLE) return;
	f_state = F_IDLE;
	if (why) say(0, "%s", why);
}

static void fil_heater_off(void)
{
	if (!f_heated) return;
	f_heated = 0;
	gcode(T_GEN, L("Nozzle heater off", "Suuttimen lämmitys pois"), "SET_HEATER_TEMPERATURE HEATER=extruder TARGET=0");
}

/* the Heater off button: whoever turned it on */
static void fil_heater_off_now(void)
{
	f_heated = 1;
	want[0] = -1;
	fil_heater_off();
}

static void fil_tick(void)
{
	char s[200], why[80];
	if (f_state == F_IDLE) return;
	if (!idle_ready()) {
		fil_stop(L("Stopped: Klipper is not ready", "Pysäytetty: Klipper ei ole valmis"));
		return;
	}
	if (f_state == F_HEAT) {
		if (st.ext_t < fil_temp(f_mat) - 0.5 || st.ext < fil_temp(f_mat) - 3) return;
		f_state = F_RUN;
	}
	if (f_busy) return;
	if (f_done >= FIL_MAX_MM) {
		snprintf(why, sizeof why, L("Stopped at the %d mm limit", "Pysäytetty %d mm:n rajaan"), FIL_MAX_MM);
		fil_stop(why);
		return;
	}
	int len, feed;
	if (f_dir < 0)
		f_pushed ? (len = -30, feed = 2000) : (len = 10, feed = 180); /* stock: G1 E10 F180 first */
	else if (f_done < LOAD_FAST_MM)
		len = 20, feed = 1500; /* Klippventurer config: F1500 */
	else
		len = 5, feed = 180; /* stock slow feed F180 */
	snprintf(s, sizeof s,
		 "SAVE_GCODE_STATE NAME=ffui_fil\nM83\nG1 E%d F%d\nRESTORE_GCODE_STATE NAME=ffui_fil\nM400", len, feed);
	f_last = len;
	f_busy = 1;
	gcode(T_FIL, "", s);
}

static void fil_chunk_done(int ok, const char *msg)
{
	f_busy = 0;
	if (!ok) {
		f_state = F_IDLE;
		say(1, "%s", msg);
		return;
	}
	if (f_dir < 0 && f_last > 0)
		f_pushed = 1;
	else
		f_done += f_last < 0 ? -f_last : f_last;
}

#include "calibrate.c"

/* ------------------------------------------------------------- printing -- */

static int p_page, p_det_open, p_dismiss, print_list_shown;
static gfile_t p_det; /* the file in the detail view */

static void print_start(const char *name)
{
	char enc[400], path[480];
	urlenc(name, enc, sizeof enc);
	snprintf(path, sizeof path, "/printer/print/start?filename=%s", enc);
	if (!post_async(T_PSTART, "", path)) p_dismiss = 0;
}

static void z_save_print(void)
{
	char s[80], lab[64];
	double v = zfix(z_shown(Z_OFFSET));
	snprintf(s, sizeof s, "SAVE_VARIABLE VARIABLE=z_offset VALUE=%.3f", v);
	snprintf(lab, sizeof lab, L("Z offset saved: %+.3f mm", "Z-korjaus tallennettu: %+.3f mm"), v);
	gcode(T_ZSAVE, lab, s);
}

/* ------------------------------------------------------------- results -- */

static void read_results(void)
{
	static char acc[1024];
	static int an;
	int n = read(res_pipe[0], acc + an, sizeof acc - 1 - an);
	if (n <= 0) return;
	an += n;
	acc[an] = 0;
	char *start = acc, *nl;
	while ((nl = strchr(start, '\n'))) {
		*nl = 0;
		int ok = !strncmp(start, "OK ", 3), bad = !strncmp(start, "ERR ", 4);
		if (ok || bad) {
			char *p = start + (ok ? 3 : 4), *msg;
			int tag = (int)strtol(p, &msg, 10);
			if (*msg == ' ') msg++;
			printf("result: %s\n", start);
			switch (tag) {
			case T_FIL: fil_chunk_done(ok, msg); break;
			case T_FHEAT: if (bad) { f_state = F_IDLE; say(1, "%s", msg); } break;
			case T_TEMP: if (bad) { want[0] = want[1] = -1; want_clear_at = 0; say(1, "%s", msg); } break;
			case T_QUIET: if (bad) say(1, "%s", msg); break;
			case T_ZADJ: case T_TESTZ:
				if (zl_inflight > 0) zl_inflight--;
				if (bad) say(1, "%s", msg);
				/* a Save waiting for this move would take a height that was not reached */
				if (bad && cal_kind == SCR_ZTOP) cal_commit = 0;
				break;
			case T_CALPREP: cal_prep_done(ok, msg); break;
			case T_CALGO: cal_go_done(ok, msg); break;
			case T_ACCEPT: ms_accept_done(ok, msg); break;
			case T_MSWRITE: cal_write_done(ok, msg); break;
			case T_CALEND:
				cal_phase = CAL_INTRO;
				ok ? say(0, "%s", msg) : say(1, "%s", msg);
				break;
			case T_MSAVE:
				/* SAVE_CONFIG restarts Klipper, which can cut the answer off */
				cal_phase = CAL_INTRO;
				if (ok || strstr(msg, "lippy"))
					say(0, "%s", cal_kind == SCR_ZTOP ? L("Nozzle height saved, Klipper restarts",
									      "Suutinkorkeus tallennettu, Klipper käynnistyy")
						     : ms_single >= 0 ? L("Point saved, Klipper restarts", "Piste tallennettu, Klipper käynnistyy")
								    : L("Bed mesh saved, Klipper restarts", "Korkeuskartta tallennettu, Klipper käynnistyy"));
				else
					say(1, "%s", msg);
				break;
			case T_PSTART: ok ? say(0, "%s", L("Print started", "Tulostus alkoi")) : say(1, "%s", msg); break;
			case T_ZSAVE: ok ? say(0, "%s", msg) : say(1, "%s", msg); break;
			default: ok ? say(0, L("%s: done", "%s: valmis"), msg) : say(1, "%s", msg);
			}
		}
		start = nl + 1;
	}
	an = (int)strlen(start);
	memmove(acc, start, an + 1);
}

/* -------------------------------------------------------------- buttons -- */

enum {
	B_NONE = -1,
	B_PRINT, B_HEAT, B_FIL, B_MOVE, B_CALIB, B_LIGHT, B_MORE, B_PILL,
	B_TAB0, B_TAB1, B_TAB2, B_TAB3, B_TAB4,
	B_XM, B_XP, B_YM, B_YP, B_ZM, B_ZP, B_HOME, B_STEP0, B_STEP1, B_STEP2, B_MOTORS_OFF,
	B_RESTART, B_THEME_DARK, B_THEME_LIGHT,
	B_EXT_M, B_EXT_P, B_BED_M, B_BED_P, B_PRESET0, B_PRESET1, B_COOL,
	B_MAT0, B_MAT1, B_LOAD, B_UNLOAD, B_STOP, B_HEAT_OFF,
	B_ED_NM, B_ED_NP, B_ED_BM, B_ED_BP, B_ED_CANCEL, B_ED_SAVE,
	B_BACK,
	B_FILE0, B_FILE1, B_FILE2, B_FILE3, B_PG_PREV, B_PG_NEXT, B_DET_CANCEL, B_DET_START,
	B_PAUSE, B_RESUME, B_CANCEL_PRINT, B_PZ_DN, B_PZ_UP, B_PZ_SAVE, B_DONE_FILES, B_DONE_AGAIN,
	B_CAL_TOP, B_CAL_Z, B_CAL_MESH, B_CAL_START, B_CAL_CANCEL, B_CAL_SAVE, B_ZS0, B_ZS1, B_ZS2, B_ZS3, B_ZS4, B_ZS5, B_MS_NEXT,
	B_MP0, B_MP1, B_MP2, B_MP3, B_MP4, B_MP5, B_MP6, B_MP7, B_MP8,
	B_JT0, B_JT1, B_JT2, B_JT3, B_ADJ_DN, B_ADJ_UP, B_ADJ_DONE,
};

typedef struct { int x, y, w, h, id, enabled; } button_t;

static button_t btn[64];
static int nbtn, screen = SCR_HOME, pressed_id = B_NONE;
static int step_idx = 1;
static const double steps[] = { 0.1, 1, 10 };
static int armed_id = B_NONE;
static long long armed_until;
static int edit_p = -1, ed[2]; /* preset being edited (overlay), its nozzle and bed values */

static void add(int x, int y, int w, int h, int id, int enabled)
{
	if (nbtn >= (int)(sizeof btn / sizeof btn[0])) return;
	button_t b = { x, y, w, h, id, enabled };
	btn[nbtn++] = b;
}

static int down(int id) { return pressed_id == id; }

/* ------------------------------------------------------------- widgets -- */

#define INK c16(T->ink)
#define MUTED c16(T->muted)
#define DIM c16(T->dim)
#define WHITE c16(K_WHITE)

static rgb_t tint(rgb_t c) { return mixc(c, T->ink, 10); }           /* pressed card */
static rgb_t deep(rgb_t c) { return mixc(c, (rgb_t){ 0, 0, 0 }, 22); } /* pressed coloured fill */
static rgb_t faded(rgb_t c) { return mixc(c, T->card, 55); }          /* not available now */

static void card(int x, int y, int w, int h, int r, int pressed)
{
	rr_box(x, y, w, h, r, c16(pressed ? tint(T->card) : T->card), c16(T->border), 1);
}

/* selectable chip: tinted with a 2-pixel border in col when selected */
static void chip(int x, int y, int w, int h, int r, int sel, rgb_t col, int id)
{
	rgb_t f = sel ? mixc(T->card, col, theme ? 14 : 20) : T->card;
	if (down(id)) f = tint(f);
	rr_box(x, y, w, h, r, c16(f), c16(sel ? col : T->border), sel ? 2 : 1);
}

static void stepper(int x, int y, const char *sym, int id, int en)
{
	add(x, y, 40, 36, id, en);
	rr_box(x, y, 40, 36, 10, c16(down(id) ? tint(T->chip) : T->chip), c16(T->border), 1);
	text_mm(&f_b18, x + 20, y + 19, sym, en ? INK : DIM);
}

/* icon and text side by side, centred on cx */
static void icon_text(int ic, const font_t *f, int cx, int base, int icy, const char *s, uint16_t ci, uint16_t ct)
{
	int gw = icon_w(ic) + 7 + text_w(f, s), x = cx - gw / 2;
	icon(ic, x + icon_w(ic) / 2, icy, ci);
	text(f, x + icon_w(ic) + 7, base, s, ct);
}

static int pill_pct; /* the print screen's title already says printing / paused: its pill shows the percentage only */

/* status: what the printer is doing, short */
static const char *state_label(rgb_t *c)
{
	static char b[32];
	if (pill_pct && st.link && !strcmp(st.klippy, "ready") && (!strcmp(st.job, "printing") || !strcmp(st.job, "paused"))) {
		*c = strcmp(st.job, "paused") ? K_PRINT : K_LIGHT;
		snprintf(b, sizeof b, "%d %%", (int)(st.progress * 100 + 0.5));
		return b;
	}
	if (!st.link) {
		*c = ever_linked ? K_RED : K_LIGHT;
		return ever_linked ? L("No link", "Ei yhteyttä") : L("Connecting…", "Yhdistää…");
	}
	if (!strcmp(st.klippy, "ready")) {
		if (!strcmp(st.job, "printing")) {
			*c = K_PRINT;
			snprintf(b, sizeof b, L("Printing %d%%", "Tulostaa %d %%"), (int)(st.progress * 100 + 0.5));
			return b;
		}
		if (!strcmp(st.job, "paused")) { *c = K_LIGHT; return L("Paused", "Tauolla"); }
		if (f_state == F_HEAT) { *c = K_HEAT; return L("Heating", "Lämpenee"); }
		if (f_state == F_RUN) { *c = K_FIL; return f_dir > 0 ? L("Loading", "Lataa") : L("Unloading", "Poistaa"); }
		if (st.busy) { *c = K_MOVE; return L("Busy", "Työssä"); }
		if (st.ext_t > 0.5 || st.bed_t > 0.5) {
			int e = st.ext_t < 0.5 || (st.ext > st.ext_t - 3 && st.ext < st.ext_t + 3);
			int bd = st.bed_t < 0.5 || (st.bed > st.bed_t - 3 && st.bed < st.bed_t + 3);
			*c = K_HEAT;
			return e && bd ? L("Heated", "Lämmin") : L("Heating", "Lämpenee");
		}
		*c = K_GREEN;
		return L("Ready", "Valmis");
	}
	if (!strcmp(st.klippy, "startup")) { *c = K_LIGHT; return L("Starting", "Käynnistyy"); }
	*c = K_RED;
	return !strcmp(st.klippy, "shutdown") ? L("Shutdown", "Pysäytetty") : L("Error", "Virhe");
}

/* the status pill, top right on every screen; a tap opens More */
static int pill(void)
{
	rgb_t col;
	const char *l = state_label(&col);
	int tw = text_w(&f_s12, l), x = 230 - tw - 26;
	rgb_t bg = mixc(T->card, col, theme ? 15 : 18);
	add(x - 4, 3, tw + 34, 34, B_PILL, 1);
	rr(x, 9, tw + 26, 22, 11, c16(down(B_PILL) ? tint(bg) : bg));
	circle(x + 12, 20, 4, c16(col));
	text(&f_s12, x + 20, 24, l, c16(mixc(T->ink, col, 45)));
	return x;
}

static void sub_header(const char *title, int ic, rgb_t col)
{
	int px = pill();
	circle(22, 20, 12, c16(col));
	icon(ic, 22, 20, WHITE);
	text(fit(title, px - 46, &f_b17, &f_b14), 40, 26, title, INK);
}

static void tabbar(int active)
{
	static const int ic[5] = { IC_HOUSE_18, IC_FLAME_18, IC_SPOOL_18, IC_MOVE_18, IC_ELLIPSIS_18 };
	const char *lab[5] = { L("Home", "Koti"), L("Heat", "Lämpö"), L("Filament", "Filamentti"), L("Move", "Liikuta"),
			       L("More", "Lisää") };
	const rgb_t col[5] = { K_MORE, K_HEAT, K_FIL, K_MOVE, K_MORE };
	fill(0, TAB_Y, W, H - TAB_Y, c16(T->tab));
	fill(0, TAB_Y, W, 1, c16(T->border));
	for (int i = 0; i < 5; i++) {
		int cx = 24 + i * 48, on = i == active;
		add(cx - 24, TAB_Y + 1, 48, H - TAB_Y - 1, B_TAB0 + i, 1);
		if (on || down(B_TAB0 + i))
			rr(cx - 20, 272, 40, 26, 13, c16(mixc(T->tab, on ? col[i] : T->muted, on ? 22 : 14)));
		icon(ic[i], cx, 285, c16(on ? col[i] : T->muted));
		text_c(&f_s10, cx, 312, lab[i], on ? INK : MUTED);
	}
}

static void fmt_deg(char *o, int n, double t)
{
	if (!ready() || t < -0.5)
		snprintf(o, n, "–");
	else
		snprintf(o, n, "%.0f°", t);
}

/* "1 h 24 min"; "–" when unknown (negative) */
static void fmt_dur(char *o, int n, double sec)
{
	int m = (int)(sec / 60 + 0.5);
	if (sec < 0)
		snprintf(o, n, "–");
	else if (m < 1)
		snprintf(o, n, "%s", L("<1 min", "alle 1 min"));
	else if (m < 60)
		snprintf(o, n, "%d min", m);
	else
		snprintf(o, n, "%d h %d min", m / 60, m % 60);
}

/* s cut with an ellipsis to fit maxw, into o */
static void ell(const font_t *f, int maxw, const char *s, char *o, int n)
{
	snprintf(o, n, "%s", s);
	if (text_w(f, o) <= maxw) return;
	int len = (int)strlen(s);
	if (len > n - 4) len = n - 4;
	for (; len > 0; len--) {
		if ((s[len] & 0xC0) == 0x80) continue; /* not inside a UTF-8 sequence */
		snprintf(o, n, "%.*s…", len, s);
		if (text_w(f, o) <= maxw) return;
	}
	snprintf(o, n, "…");
}

static void text_ell(const font_t *f, int x, int y, int maxw, const char *s, uint16_t c)
{
	char tmp[160];
	ell(f, maxw, s, tmp, sizeof tmp);
	text(f, x, y, tmp, c);
}

/* for names without spaces: lines broken after ' ', '_' or '-' where that is not too early, else anywhere */
static void text_wrap_any(const font_t *f, int x, int y, int maxw, int lh, int maxlines, const char *s, uint16_t c)
{
	char tmp[160];
	for (int line = 0; *s && line < maxlines; line++) {
		if (line == maxlines - 1 || text_w(f, s) <= maxw) {
			text_ell(f, x, y + line * lh, maxw, s, c);
			return;
		}
		int n = (int)strlen(s), len = 0, brk = 0;
		while (len < n) {
			int nl = len + 1;
			while (nl < n && (s[nl] & 0xC0) == 0x80) nl++;
			if (nl >= (int)sizeof tmp) break;
			memcpy(tmp, s, nl);
			tmp[nl] = 0;
			if (text_w(f, tmp) > maxw) break;
			len = nl;
			if (s[len - 1] == ' ' || s[len - 1] == '_' || s[len - 1] == '-') brk = len;
		}
		if (brk > len / 2) len = brk;
		if (len < 1) len = 1;
		memcpy(tmp, s, len);
		tmp[len] = 0;
		text(f, x, y + line * lh, tmp, c);
		s += len;
	}
}

/* key on the left, value on the right of x0..x1 */
static void row_in(int x0, int x1, int y, const char *k, const char *v, uint16_t vc)
{
	text(&f_m11, x0, y, k, MUTED);
	int room = x1 - x0 - text_w(&f_m11, k) - 10;
	const font_t *f = fit(v, room, &f_s12, &f_m10);
	char tmp[160];
	ell(f, room, v, tmp, sizeof tmp);
	text_r(f, x1, y, tmp, vc);
}

static void row(int y, const char *k, const char *v, uint16_t vc) { row_in(18, 222, y, k, v, vc); }

/* header of a sub-page: a back arrow instead of the icon */
static void sub_header_back(const char *title, rgb_t col)
{
	int px = pill();
	add(0, 0, px - 6, 40, B_BACK, 1);
	circle(22, 20, 12, c16(down(B_BACK) ? deep(col) : col));
	icon(IC_CHEVRON_LEFT_16, 21, 20, WHITE);
	text(fit(title, px - 46, &f_b17, &f_b14), 40, 26, title, INK);
}

/* filled button in col; ic -1 for none */
static void solid_btn(int x, int y, int w, int h, int id, int en, rgb_t col, int ic, const char *lab)
{
	add(x, y, w, h, id, en);
	rr(x, y, w, h, 12, c16(!en ? faded(col) : down(id) ? deep(col) : col));
	uint16_t tc = en ? WHITE : c16(mixc(K_WHITE, T->card, 30));
	const font_t *f = fit(lab, w - (ic >= 0 ? icon_w(ic) + 20 : 12), &f_b14, &f_b12);
	if (ic >= 0)
		icon_text(ic, f, x + w / 2, y + h / 2 + 5, y + h / 2, lab, tc, tc);
	else
		text_mm(f, x + w / 2, y + h / 2, lab, tc);
}

/* a card with a red border and red text: stops or throws something away */
static void stop_btn(int x, int y, int w, int h, int id, int en, const char *lab)
{
	add(x, y, w, h, id, en);
	rr_box(x, y, w, h, 12, c16(down(id) ? tint(T->card) : T->card), c16(en ? mixc(T->border, K_RED, 50) : T->border), 1);
	icon_text(IC_X_16, fit(lab, w - 36, &f_b13, &f_b12), x + w / 2, y + h / 2 + 5, y + h / 2, lab,
		  en ? c16(mixc(T->muted, K_RED, 70)) : DIM, en ? c16(mixc(T->ink, K_RED, 60)) : DIM);
}

/* ---------------------------------------------------------------- Home -- */

static void draw_home(void)
{
	char v[16];
	int px = pill();
	text(fit("Adventurer 3", px - 18, &f_b17, &f_b14), 12, 27, "Adventurer 3", INK);

	/* temperatures; a tap opens Heat */
	add(8, 40, 224, 50, B_HEAT, 1);
	card(8, 40, 224, 50, 14, down(B_HEAT));
	fill(120, 48, 1, 34, c16(T->border));
	char tl[2][32];
	const font_t *lf = &f_m11;
	for (int h = 0; h < 2; h++) {
		/* "Nozzle · 220°" while a target is set; both labels in the smaller font if either needs it */
		const char *name = h ? L("Bed", "Alusta") : L("Nozzle", "Suutin");
		if (ready() && target_of(h) > 0)
			snprintf(tl[h], sizeof tl[h], "%s · %d°", name, target_of(h));
		else
			snprintf(tl[h], sizeof tl[h], "%s", name);
		if (text_w(&f_m11, tl[h]) > (h ? 64 : 68)) lf = &f_m10;
	}
	for (int h = 0; h < 2; h++) {
		int x = 8 + h * 112;
		circle(x + 22, 65, 12, c16(h ? K_LIGHT : K_HEAT));
		icon(h ? IC_HEATER_15 : IC_FLAME_15, x + 22, 65, WHITE);
		text(lf, x + 40, 61, tl[h], !h && ready() && target_of(0) > NOZ_REC ? c16(K_RED) : MUTED);
		fmt_deg(v, sizeof v, h ? st.bed : st.ext);
		text(&f_b17, x + 40, 80, v, INK);
	}

	/* tiles */
	static const int ic[6] = { IC_PRINTER_19, IC_FLAME_19, IC_SPOOL_19, IC_MOVE_19, IC_CROSSHAIR_19, IC_LIGHTBULB_19 };
	static const int id[6] = { B_PRINT, B_HEAT, B_FIL, B_MOVE, B_CALIB, B_LIGHT };
	const rgb_t col[6] = { K_PRINT, K_HEAT, K_FIL, K_MOVE, K_CAL, K_LIGHT };
	const char *lab[6] = { L("Print", "Tulosta"), L("Preheat", "Lämmitys"), L("Filament", "Filamentti"),
			       L("Move", "Liikuta"), L("Calibrate", "Kalibroi"), L("Light", "Valo") };
	for (int i = 0; i < 6; i++) {
		int x = 8 + (i % 3) * 76, y = 98 + (i / 3) * 86;
		int en = id[i] == B_LIGHT ? ready() && st.led >= 0 : id[i] == B_CALIB ? idle_ready() : 1;
		/* lit: the light is on, or a print is running (its tile shows the progress) */
		int lit = id[i] == B_LIGHT ? en && st.led > 0 : id[i] == B_PRINT && printing();
		rgb_t cc = col[i];
		char pl[16];
		const char *l = lab[i];
		add(x, y, 72, 80, id[i], en);
		if (lit) {
			rgb_t f = mixc(T->card, col[i], theme ? 16 : 22);
			rr_box(x, y, 72, 80, 14, c16(down(id[i]) ? tint(f) : f), c16(mixc(T->border, col[i], 70)), 1);
		} else {
			card(x, y, 72, 80, 14, down(id[i]));
		}
		if (!en || (id[i] == B_LIGHT && !lit)) cc = faded(cc);
		circle(x + 36, y + 31, 19, c16(cc));
		icon(ic[i], x + 36, y + 31, c16(!en ? mixc(K_WHITE, T->card, 25) : K_WHITE));
		if (id[i] == B_PRINT && printing()) {
			snprintf(pl, sizeof pl, L("%d%%", "%d %%"), (int)(st.progress * 100));
			l = pl;
		}
		const font_t *f = fit(l, 68, &f_s12, &f_s10);
		text_c(f, x + 36, y + 68, l, !en ? MUTED : INK);
	}

	/* More */
	add(8, 272, 224, 42, B_MORE, 1);
	card(8, 272, 224, 42, 14, down(B_MORE));
	circle(30, 293, 12, c16(K_MORE));
	icon(IC_SETTINGS_14, 30, 293, WHITE);
	int x = 50 + text(&f_b13, 50, 298, L("More", "Lisää"), INK) + 8;
	text(&f_m11, x, 298, L("theme, info, restart", "teema, tiedot, Klipper"), MUTED);
	icon(IC_CHEVRON_RIGHT_16, 218, 293, MUTED);
}

/* ---------------------------------------------------------------- Heat -- */

static void heater_card(int h, int y, const char *name, double cur, rgb_t col, int bm, int bp)
{
	char a[24], b[24];
	int tgt = target_of(h), r = idle_ready();
	const char *state;
	rgb_t sc;
	card(8, y, 224, 80, 14, 0);
	text(&f_b13, 18, y + 21, name, INK);
	if (!ready())
		state = "", sc = T->dim;
	else if (tgt <= 0)
		state = L("off", "pois"), sc = T->dim;
	else if (cur >= tgt - 2 && cur <= tgt + 2)
		state = L("at target", "valmis"), sc = K_GREEN;
	else if (cur < tgt)
		state = L("heating", "lämpenee"), sc = col;
	else
		state = L("cooling", "jäähtyy"), sc = T->muted;
	text_r(&f_m11, 222, y + 19, state, c16(sc));
	fmt_deg(a, sizeof a, cur);
	int x = 18 + text(&f_b28, 18, y + 58, a, INK) + 5;
	snprintf(b, sizeof b, tgt > 0 ? "/ %d°" : L("/ off", "/ pois"), tgt);
	int over = !h && ready() && tgt > NOZ_REC;
	text(&f_b14, x, y + 58, b, c16(over ? K_RED : tgt > 0 && ready() ? col : T->muted));
	if (over) { /* above the nozzle's rated maximum: a note between the name and the state */
		int nx = 18 + text_w(&f_b13, name) + 8, sx = 222 - text_w(&f_m11, state) - 8;
		snprintf(a, sizeof a, L("over %d° rec.", "yli suos. %d°"), NOZ_REC);
		if (nx + text_w(&f_m10, a) > sx) snprintf(a, sizeof a, "> %d°", NOZ_REC);
		text(&f_m10, nx, y + 21, a, c16(K_RED));
	}
	stepper(142, y + 26, "–", bm, r);
	stepper(188, y + 26, "+", bp, r);
	if (tgt > 0 && ready()) {
		int fw = cur <= 0 ? 0 : cur >= tgt ? 204 : (int)(204 * cur / tgt);
		rr(18, y + 68, 204, 4, 2, c16(T->chip));
		rr(18, y + 68, fw, 4, 2, c16(cur >= tgt - 2 ? K_GREEN : col));
	}
}

static int preset_active(int p)
{
	return ready() && target_of(0) == preset[p][0] && target_of(1) == preset[p][1];
}

static void draw_heat(void)
{
	char sub[24];
	int r = idle_ready();
	sub_header(L("Preheat", "Lämmitys"), IC_FLAME_13, K_HEAT);
	heater_card(0, 40, L("Nozzle", "Suutin"), st.ext, K_HEAT, B_EXT_M, B_EXT_P);
	heater_card(1, 126, L("Bed", "Alusta"), st.bed, K_LIGHT, B_BED_M, B_BED_P);
	/* presets; a tap on the selected one edits it */
	for (int i = 0; i < 2; i++) {
		int x = 8 + i * 76, sel = preset_active(i);
		add(x, 214, 72, 44, B_PRESET0 + i, r);
		chip(x, 214, 72, 44, 12, sel, K_HEAT, B_PRESET0 + i);
		text_c(&f_b13, x + 36, 233, preset_name[i], r ? INK : DIM);
		if (preset[i][1] > 0)
			snprintf(sub, sizeof sub, "%d / %d", preset[i][0], preset[i][1]);
		else
			snprintf(sub, sizeof sub, "%d / –", preset[i][0]);
		text_c(&f_m10, x + 36, 249, sub, MUTED);
		if (sel) icon(IC_PENCIL_11, x + 62, 224, c16(K_HEAT));
	}
	int hot = ready() && (target_of(0) > 0 || target_of(1) > 0);
	add(160, 214, 72, 44, B_COOL, hot);
	chip(160, 214, 72, 44, 12, 0, K_COOL, B_COOL);
	text_c(&f_b13, 196, 233, L("Off", "Pois"), hot ? INK : DIM);
	text_c(fit(L("cool down", "jäähdytä"), 66, &f_m10, NULL), 196, 249, L("cool down", "jäähdytä"), hot ? MUTED : DIM);
	tabbar(1);
}

/* ------------------------------------------------------------ Filament -- */

static void draw_fil(void)
{
	char l1[64], hint[160], m[24];
	int r = idle_ready(), idle = f_state == F_IDLE, ft = preset[f_mat][0];
	sub_header(L("Filament", "Filamentti"), IC_SPOOL_13, K_FIL);
	for (int i = 0; i < 2; i++) {
		int x = 8 + i * 114, sel = f_mat == i;
		add(x, 40, 110, 32, B_MAT0 + i, idle);
		chip(x, 40, 110, 32, 10, sel, K_FIL, B_MAT0 + i);
		snprintf(m, sizeof m, "%s  %d°", preset_name[i], preset[i][0]);
		text_c(&f_b13, x + 55 - (sel ? 6 : 0), 61, m, idle ? INK : DIM);
		if (sel && idle) icon(IC_PENCIL_11, x + 97, 56, c16(K_FIL));
	}

	card(8, 78, 224, 70, 14, 0);
	rgb_t tc = T->ink;
	if (f_state == F_HEAT) {
		tc = K_HEAT;
		snprintf(l1, sizeof l1, L("Heating %.0f° → %d°", "Lämpenee %.0f° → %d°"), st.ext, ft);
		snprintf(hint, sizeof hint,
			 L("%s starts by itself at %d°. Stop cancels.", "%s alkaa itse, kun %d°. Pysäytä peruu."),
			 f_dir > 0 ? L("Loading", "Lataus") : L("Unloading", "Poisto"), ft - 3);
	} else if (f_state == F_RUN && f_dir > 0) {
		tc = K_FIL;
		snprintf(l1, sizeof l1, L("Loading · %d mm", "Ladataan · %d mm"), f_done);
		snprintf(hint, sizeof hint, "%s",
			 f_done < LOAD_FAST_MM ? L("Fast feed first. Press Stop when the new colour comes out.",
						   "Ensin nopea syöttö. Paina Pysäytä, kun uusi väri tulee ulos.")
					       : L("Slow feed. Press Stop when the new colour comes out.",
						   "Hidas syöttö. Paina Pysäytä, kun uusi väri tulee ulos."));
	} else if (f_state == F_RUN) {
		tc = K_FIL;
		snprintf(l1, sizeof l1, L("Unloading · %d mm", "Poistetaan · %d mm"), f_done);
		snprintf(hint, sizeof hint, "%s",
			 L("Press Stop when the filament is free, then pull it out.",
			   "Paina Pysäytä, kun filamentti on irti, ja vedä se ulos."));
	} else {
		snprintf(l1, sizeof l1, "%s", L("Load or unload", "Lataa tai poista"));
		snprintf(hint, sizeof hint, "%s",
			 L("Push the filament into the inlet, press Load. The nozzle heats first.",
			   "Työnnä filamentti sisään ja paina Lataa. Suutin lämpenee ensin."));
	}
	text(&f_b14, 18, 100, l1, c16(tc));
	text_wrap(&f_m11, 18, 118, 204, 16, 2, hint, MUTED);

	if (idle) {
		for (int i = 0; i < 2; i++) {
			int x = 8 + i * 114, id = i ? B_UNLOAD : B_LOAD, en = r && !f_busy;
			add(x, 154, 110, 66, id, en);
			card(x, 154, 110, 66, 14, down(id));
			circle(x + 26, 187, 15, c16(en ? K_FIL : faded(K_FIL)));
			icon(i ? IC_ARROW_UP_FROM_LINE_16 : IC_ARROW_DOWN_TO_LINE_16, x + 26, 187, WHITE);
			text(&f_b14, x + 48, 185, i ? L("Unload", "Poista") : L("Load", "Lataa"), en ? INK : DIM);
			text(&f_m10, x + 48, 201, i ? L("pull out", "ulos") : L("feed in", "sisään"), MUTED);
		}
	} else {
		add(8, 154, 224, 66, B_STOP, 1);
		rr(8, 154, 224, 66, 14, c16(down(B_STOP) ? deep(K_RED) : K_RED));
		icon_text(IC_SQUARE_18, &f_b18, 120, 193, 187, L("Stop", "Pysäytä"), WHITE, WHITE);
	}
	int hen = ready() && idle && (st.ext_t > 0.5 || want[0] > 0);
	add(8, 226, 224, 32, B_HEAT_OFF, hen);
	rr_box(8, 226, 224, 32, 10, c16(down(B_HEAT_OFF) ? tint(T->card) : T->card),
	       c16(hen ? mixc(T->border, K_RED, 50) : T->border), 1);
	icon_text(IC_FLAME_13, &f_s12, 120, 247, 242, L("Heater off", "Lämmitys pois"),
		  hen ? c16(mixc(T->muted, K_RED, 70)) : DIM, hen ? c16(mixc(T->ink, K_RED, 60)) : DIM);
	tabbar(2);
}

/* ---------------------------------------------------------------- Move -- */

static void pad_btn(int x, int y, int w, int h, const char *lab, int id, int en)
{
	add(x, y, w, h, id, en);
	card(x, y, w, h, 12, down(id));
	text_mm(&f_b14, x + w / 2, y + h / 2 + 1, lab, en ? INK : DIM);
}

static void draw_move(void)
{
	char p[64], s[16];
	int r = idle_ready();
	int hx = r && strchr(st.homed, 'x'), hy = r && strchr(st.homed, 'y'), hz = r && strchr(st.homed, 'z');
	const int c = 52, g = 4, x0 = 10, y0 = 60;
	sub_header(L("Move", "Liikuta"), IC_MOVE_13, K_MOVE);
	if (!ready())
		snprintf(p, sizeof p, "%s", L("Klipper is not ready", "Klipper ei ole valmis"));
	else if (!st.homed[0])
		snprintf(p, sizeof p, "%s", L("Home first (the blue button)", "Kotiuta ensin (sininen nappi)"));
	else
		snprintf(p, sizeof p, "X %.1f    Y %.1f    Z %.1f", st.pos[0], st.pos[1], st.pos[2]);
	text_c(&f_s12, 120, 52, p, ready() && st.homed[0] ? MUTED : c16(K_LIGHT));

	pad_btn(x0 + c + g, y0, c, c, "Y+", B_YP, hy);
	pad_btn(x0, y0 + c + g, c, c, "X–", B_XM, hx);
	pad_btn(x0 + 2 * (c + g), y0 + c + g, c, c, "X+", B_XP, hx);
	pad_btn(x0 + c + g, y0 + 2 * (c + g), c, c, "Y–", B_YM, hy);
	int bx = x0 + c + g, by = y0 + c + g;
	add(bx, by, c, c, B_HOME, r);
	rr(bx, by, c, c, 12, c16(!r ? faded(K_MOVE) : down(B_HOME) ? deep(K_MOVE) : K_MOVE));
	icon(IC_HOUSE_18, bx + c / 2, by + 21, WHITE);
	text_c(&f_s10, bx + c / 2, by + 44, "XYZ", WHITE);
	pad_btn(186, y0, 46, c, "Z+", B_ZP, hz);
	pad_btn(186, y0 + 2 * (c + g), 46, c, "Z–", B_ZM, hz);
	text_c(&f_s12, 209, y0 + c + g + c / 2 + 5, "Z", MUTED);

	rr_box(10, 228, 140, 30, 10, c16(T->chip), c16(T->border), 1);
	for (int i = 0; i < 3; i++) {
		int x = 12 + i * 136 / 3, w = 12 + (i + 1) * 136 / 3 - x, sel = i == step_idx;
		add(x, 228, w, 30, B_STEP0 + i, 1);
		if (sel || down(B_STEP0 + i)) rr(x, 230, w, 26, 8, c16(sel ? K_MOVE : tint(T->chip)));
		snprintf(s, sizeof s, steps[i] < 1 ? "%.1f%s" : "%.0f%s", steps[i], sel ? " mm" : "");
		text_c(&f_b12, x + w / 2, 248, s, sel ? WHITE : INK);
	}
	add(156, 228, 76, 30, B_MOTORS_OFF, r);
	card(156, 228, 76, 30, 10, down(B_MOTORS_OFF));
	text_c(&f_s12, 194, 248, L("Release", "Vapauta"), r ? INK : DIM);
	tabbar(3);
}

/* ---------------------------------------------------------------- More -- */

static void draw_more(void)
{
	char l[80];
	sub_header(L("More", "Lisää"), IC_SETTINGS_13, K_MORE);

	/* theme: saved in ffui.conf, kept after a restart */
	card(8, 40, 224, 40, 14, 0);
	text(&f_b13, 18, 65, L("Theme", "Teema"), INK);
	rr_box(108, 45, 116, 30, 10, c16(T->chip), c16(T->border), 1);
	for (int i = 0; i < 2; i++) {
		int x = 110 + i * 56, sel = i == theme;
		add(x, 45, 56, 30, B_THEME_DARK + i, 1);
		if (sel || down(B_THEME_DARK + i)) rr(x, 47, 56, 26, 8, c16(sel ? K_MORE : tint(T->chip)));
		text_c(&f_s12, x + 28, 64, i ? L("Light", "Vaalea") : L("Dark", "Tumma"), sel ? WHITE : INK);
	}

	/* Klipper and the link */
	card(8, 86, 224, 134, 14, 0);
	rgb_t sc;
	state_label(&sc);
	if (!strcmp(st.klippy, "ready") && st.link) sc = K_GREEN;
	row(104, "Klipper", st.link ? st.klippy : L("no link", "ei yhteyttä"), c16(sc));
	if (ready()) {
		text(&f_m11, 18, 124, L("Endstops", "Rajakytkimet"), MUTED);
		int x = 222;
		for (int i = 2; i >= 0; i--) {
			int on = !strcmp(st.endstop[i], "TRIGGERED"), known = st.endstop[i][0];
			x -= 10;
			circle(x + 5, 120, 5, c16(!known ? T->chip : on ? K_LIGHT : T->border));
			char a[2] = { "XYZ"[i], 0 };
			x -= 4 + text_w(&f_s12, a);
			text(&f_s12, x, 124, a, INK);
			x -= 12;
		}
		/* mainboard: Klipper stops everything above mcu_temp max_temp (85 in printer.cfg) */
		if (st.mcu_t > 0) {
			snprintf(l, sizeof l, "%.0f °C", st.mcu_t);
			row(142, L("Mainboard", "Emolevy"), l,
			    st.mcu_t >= 80 ? c16(K_RED) : st.mcu_t >= 70 ? c16(K_LIGHT) : INK);
		}
	} else if (st.message[0]) {
		text_wrap(&f_m10, 18, 122, 204, 12, 3, st.message, c16(K_LIGHT));
	}
	fill(18, 157, 204, 1, c16(T->border));
	row(174, L("Host", "Palvelin"), web_label[0] ? web_label : mr_host, INK);
	row(192, L("Printer link", "Tulostin"), "10.10.100.254:5038", INK);
	snprintf(l, sizeof l, "%s", VERSION);
	row(210, "ffui", l, INK);

	/* Klipper restart: two taps */
	int en = st.link, armed = armed_id == B_RESTART;
	add(8, 226, 224, 36, B_RESTART, en);
	if (armed) {
		rr(8, 226, 224, 36, 12, c16(down(B_RESTART) ? deep(K_RED) : K_RED));
		text_c(&f_b13, 120, 249, L("Tap again to restart", "Napauta uudelleen"), WHITE);
	} else {
		rr_box(8, 226, 224, 36, 12, c16(down(B_RESTART) ? tint(T->card) : T->card),
		       c16(en ? mixc(T->border, K_RED, 50) : T->border), 1);
		icon_text(IC_ROTATE_CCW_14, &f_s12, 120, 249, 244, L("Restart Klipper", "Käynnistä Klipper uudelleen"),
			  en ? c16(mixc(T->muted, K_RED, 70)) : DIM, en ? c16(mixc(T->ink, K_RED, 60)) : DIM);
	}
	tabbar(4);
}

/* --------------------------------------------------------------- Print -- */

/* "1 h 24 min · 12.6 g · PLA" */
static void file_sub(char *o, int n, const gfile_t *f)
{
	o[0] = 0;
	if (f->est > 0) fmt_dur(o, n, f->est);
	if (f->fil_g > 0)
		cat(o, n, "%s%.1f g", o[0] ? " · " : "", f->fil_g);
	else if (f->fil_mm > 0)
		cat(o, n, "%s%.2f m", o[0] ? " · " : "", f->fil_mm / 1000);
	if (f->mat[0]) cat(o, n, "%s%s", o[0] ? " · " : "", f->mat);
}

static void draw_print_list(void)
{
	char nm[128], sub[96];
	sub_header(L("Print", "Tulosta"), IC_PRINTER_13, K_PRINT);
	print_list_shown = 1;
	if (!nfiles && files_state <= 0) {
		card(8, 40, 224, 60, 14, 0);
		text_c(&f_s12, 120, 75,
		       files_state < 0 ? L("Cannot read the file list", "Tiedostolistaa ei saatu") : L("Loading…", "Ladataan…"),
		       MUTED);
	} else if (!nfiles) {
		card(8, 40, 224, 150, 14, 0);
		circle(120, 76, 20, c16(faded(K_PRINT)));
		icon(IC_FILE_TEXT_16, 120, 76, WHITE);
		text_c(&f_b14, 120, 122, L("No G-code files yet", "Ei vielä G-code-tiedostoja"), INK);
		text_wrap(&f_m11, 22, 144, 196, 15, 2,
			  L("Send one from OrcaSlicer, or upload it in Fluidd.", "Lähetä tiedosto OrcaSlicerista tai lataa se Fluiddissa."),
			  MUTED);
		if (web_label[0]) text_c(&f_s12, 120, 180, web_label, INK);
	} else {
		int pages = (nfiles + 3) / 4;
		p_page = clampi(p_page, 0, pages - 1);
		for (int i = 0; i < 4; i++) {
			int k = p_page * 4 + i, y = 40 + i * 48;
			if (k >= nfiles) break;
			const gfile_t *f = &files[k];
			add(8, y, 224, 44, B_FILE0 + i, 1);
			card(8, y, 224, 44, 12, down(B_FILE0 + i));
			circle(30, y + 22, 13, c16(K_PRINT));
			icon(IC_FILE_TEXT_16, 30, y + 22, WHITE);
			disp_name(nm, sizeof nm, f->name);
			text_ell(&f_b13, 52, y + 19, 156, nm, INK);
			file_sub(sub, sizeof sub, f);
			text_ell(&f_m10, 52, y + 35, 156, sub[0] ? sub : L("no slicer details", "ei viipalointitietoja"), MUTED);
			icon(IC_CHEVRON_RIGHT_16, 220, y + 22, MUTED);
		}
		if (pages > 1) {
			int pe = p_page > 0, ne = p_page < pages - 1;
			add(8, 232, 64, 30, B_PG_PREV, pe);
			card(8, 232, 64, 30, 10, down(B_PG_PREV));
			icon(IC_CHEVRON_LEFT_16, 40, 247, pe ? INK : DIM);
			add(168, 232, 64, 30, B_PG_NEXT, ne);
			card(168, 232, 64, 30, 10, down(B_PG_NEXT));
			icon(IC_CHEVRON_RIGHT_16, 200, 247, ne ? INK : DIM);
			snprintf(sub, sizeof sub, "%d / %d", p_page + 1, pages);
			text_c(&f_s12, 120, 252, sub, MUTED);
		} else {
			snprintf(sub, sizeof sub, nfiles == 1 ? L("1 file", "1 tiedosto") : L("%d files", "%d tiedostoa"), nfiles);
			text_c(&f_m10, 120, 250, sub, MUTED);
		}
	}
	tabbar(-1);
}

/* the Z offset during and after a print; steppers only while printing */
static void z_row(int y, int steppers)
{
	char v[32];
	int uns = z_unsaved();
	card(8, y, 224, 40, 12, 0);
	/* the label is short where the steppers start at x 112 */
	const char *lab = uns ? steppers ? L("Z · not saved", "Z · tallentamatta") : L("Z offset · not saved", "Z-korjaus · tallentamatta")
			      : L("Z offset", "Z-korjaus");
	text(&f_m10, 18, y + 16, lab, uns ? c16(K_CAL) : MUTED);
	snprintf(v, sizeof v, "%+.3f mm", zfix(z_shown(Z_OFFSET)));
	text(&f_b14, 18, y + 33, v, INK);
	if (steppers) {
		static const int id[2] = { B_PZ_DN, B_PZ_UP };
		for (int i = 0; i < 2; i++) {
			int x = 112 + i * 40, en = ready() && z_can(Z_OFFSET, i ? 0.01 : -0.01);
			add(x, y + 5, 36, 30, id[i], en);
			rr_box(x, y + 5, 36, 30, 9, c16(down(id[i]) ? tint(T->chip) : T->chip), c16(T->border), 1);
			icon(i ? IC_CHEVRON_UP_16 : IC_CHEVRON_DOWN_16, x + 18, y + 20, en ? INK : DIM);
		}
	}
	if (uns) {
		int en = ready() && !zl_inflight;
		add(192, y + 5, 32, 30, B_PZ_SAVE, en);
		rr(192, y + 5, 32, 30, 9, c16(!en ? faded(K_CAL) : down(B_PZ_SAVE) ? deep(K_CAL) : K_CAL));
		icon(IC_CHECK_11, 208, y + 20, WHITE);
	}
}

/* nozzle, bed, fan, speed: a tap shows -/+ for that one in place of the Z offset row */
static void job_tile(int i, int x, int y, int w, int h)
{
	static const int ic[4] = { IC_FLAME_15, IC_HEATER_15, IC_FAN_15, IC_GAUGE_15 };
	const rgb_t col[4] = { K_HEAT, K_LIGHT, K_MOVE, K_PRINT };
	char v[24], sub[24];
	int id = B_JT0 + i;
	/* the nozzle tile turns red with a "!" when its target is above the nozzle's rated maximum */
	int over = i == JT_NOZ && ready() && target_of(0) > NOZ_REC;
	rgb_t c = over ? K_RED : col[i];
	add(x, y, w, h, id, ready());
	chip(x, y, w, h, 10, jt_sel == i || over, c, id);
	icon(ic[i], x + w / 2, y + 14, c16(c));
	if (over) {
		circle(x + w - 10, y + 10, 6, c16(K_RED));
		text_mm(&f_b12, x + w - 10, y + 10, "!", WHITE);
	}
	if (i == JT_NOZ || i == JT_BED) {
		int tg = target_of(i);
		snprintf(v, sizeof v, "%.0f°", i ? st.bed : st.ext);
		if (tg > 0)
			snprintf(sub, sizeof sub, "/ %d°", tg);
		else
			snprintf(sub, sizeof sub, "%s", L("off", "pois"));
	} else {
		snprintf(v, sizeof v, "%d %%", i == JT_FAN ? fan_of() : spd_of());
		snprintf(sub, sizeof sub, "%s", i == JT_FAN ? L("Fan", "Tuuletin") : L("Speed", "Nopeus"));
	}
	text_c(&f_b13, x + w / 2, y + 36, v, INK);
	text_c(&f_m10, x + w / 2, y + h - 7, sub, over ? c16(K_RED) : MUTED);
}

/* -/+ for the selected tile; the check closes it (values are sent as they change) */
static void job_adjust(int y)
{
	char v[32], m[32];
	int over = jt_sel == JT_NOZ && target_of(0) > NOZ_REC;
	card(8, y, 224, 40, 12, 0);
	if (over) snprintf(m, sizeof m, L("Over %d° rec.", "Yli suos. %d°"), NOZ_REC);
	text(&f_m10, 18, y + 16,
	     over ? m : jt_sel == JT_NOZ ? L("Nozzle target", "Suuttimen tavoite") : jt_sel == JT_BED ? L("Bed target", "Pedin tavoite")
	     : jt_sel == JT_FAN ? L("Fan", "Tuuletin") : L("Speed", "Nopeus"),
	     over ? c16(K_RED) : MUTED);
	if (jt_sel == JT_NOZ || jt_sel == JT_BED) {
		int tg = target_of(jt_sel);
		if (tg > 0)
			snprintf(v, sizeof v, "%d °C", tg);
		else
			snprintf(v, sizeof v, "%s", L("off", "pois"));
	} else {
		snprintf(v, sizeof v, "%d %%", jt_sel == JT_FAN ? fan_of() : spd_of());
	}
	int x = 18 + text(&f_b14, 18, y + 33, v, INK);
	if (jt_sel == JT_FAN && fan_floor() > 0) {
		snprintf(m, sizeof m, " · min %d", fan_floor());
		text(&f_m10, x, y + 33, m, MUTED);
	}
	static const int id[2] = { B_ADJ_DN, B_ADJ_UP };
	for (int i = 0; i < 2; i++) {
		int bx = 112 + i * 40, en = ready() && jt_can(i ? 1 : -1);
		add(bx, y + 5, 36, 30, id[i], en);
		rr_box(bx, y + 5, 36, 30, 9, c16(down(id[i]) ? tint(T->chip) : T->chip), c16(T->border), 1);
		icon(i ? IC_PLUS_16 : IC_MINUS_16, bx + 18, y + 20, en ? INK : DIM);
	}
	add(192, y + 5, 32, 30, B_ADJ_DONE, 1);
	rr_box(192, y + 5, 32, 30, 9, c16(down(B_ADJ_DONE) ? tint(T->chip) : T->chip), c16(T->border), 1);
	icon(IC_CHECK_11, 208, y + 20, INK);
}

static void draw_job(void)
{
	char nm[128], a[48], b[32];
	const gfile_t *m = job_meta();
	int paused = !strcmp(st.job, "paused"), r = ready();
	rgb_t col = paused ? K_LIGHT : K_PRINT;
	pill_pct = 1;
	sub_header(paused ? L("Paused", "Tauolla") : L("Printing", "Tulostetaan"), IC_PRINTER_13, K_PRINT);
	pill_pct = 0;

	/* the file and the time left on one line, the bar, the layer and the time so far */
	card(8, 40, 224, 56, 14, 0);
	/* remaining: from the position in the file once that means something, before it the slicer's estimate */
	double rem = -1;
	if (st.progress >= 0.05 && st.pdur > 60)
		rem = st.pdur / st.progress - st.pdur;
	else if (m && m->est > 0)
		rem = m->est > st.pdur ? m->est - st.pdur : 0;
	fmt_dur(b, sizeof b, rem);
	int rw = text_w(&f_b13, b), iw = icon_w(IC_HOURGLASS_11);
	text_r(&f_b13, 222, 60, b, INK);
	icon(IC_HOURGLASS_11, 222 - rw - 4 - iw / 2, 55, MUTED);
	disp_name(nm, sizeof nm, st.fname);
	text_ell(&f_b13, 18, 60, 204 - rw - iw - 14, nm, INK);
	rr(18, 69, 204, 6, 3, c16(T->chip));
	int fw = (int)(204 * st.progress);
	if (fw > 0) rr(18, 69, fw < 6 ? 6 : fw, 6, 3, c16(col));
	/* the layer, or the height when the slicer does not report layers */
	if (st.layers > 0)
		snprintf(a, sizeof a, L("Layer %d / %d", "Kerros %d / %d"), st.layer, st.layers);
	else if (m && m->height > 0)
		snprintf(a, sizeof a, "Z %.1f / %.1f mm", st.pos[2], m->height);
	else
		snprintf(a, sizeof a, "Z %.1f mm", st.pos[2]);
	text(&f_m10, 18, 89, a, MUTED);
	fmt_dur(b, sizeof b, st.pdur);
	snprintf(a, sizeof a, L("%s elapsed", "kulunut %s"), b);
	text_r(&f_m10, 222, 89, a, MUTED);

	for (int i = 0; i < 4; i++) job_tile(i, 8 + i * 57, 102, 53, 54);

	if (jt_sel >= 0)
		job_adjust(162);
	else
		z_row(162, 1);

	if (paused) {
		add(8, 212, 108, 42, B_RESUME, r);
		rr(8, 212, 108, 42, 12, c16(!r ? faded(K_GREEN) : down(B_RESUME) ? deep(K_GREEN) : K_GREEN));
		icon_text(IC_PLAY_16, &f_b13, 62, 238, 233, L("Resume", "Jatka"), WHITE, WHITE);
	} else {
		add(8, 212, 108, 42, B_PAUSE, r);
		rr(8, 212, 108, 42, 12, c16(!r ? faded(K_LIGHT) : down(B_PAUSE) ? deep(K_LIGHT) : K_LIGHT));
		icon_text(IC_PAUSE_16, &f_b13, 62, 238, 233, L("Pause", "Tauko"), WHITE, WHITE);
	}
	if (armed_id == B_CANCEL_PRINT) {
		add(124, 212, 108, 42, B_CANCEL_PRINT, r);
		rr(124, 212, 108, 42, 12, c16(down(B_CANCEL_PRINT) ? deep(K_RED) : K_RED));
		text_mm(fit(L("Tap to cancel", "Napauta: peru"), 100, &f_b13, &f_b12), 178, 233, L("Tap to cancel", "Napauta: peru"),
			WHITE);
	} else {
		stop_btn(124, 212, 108, 42, B_CANCEL_PRINT, r, L("Cancel", "Peru"));
	}
	tabbar(-1);
}

static void draw_done(void)
{
	char nm[128], a[160], b[32];
	int ok = !strcmp(st.job, "complete"), err = !strcmp(st.job, "error");
	rgb_t col = ok ? K_GREEN : err ? K_RED : K_MORE;
	sub_header(L("Print", "Tulosta"), IC_PRINTER_13, K_PRINT);
	card(8, 40, 224, 128, 14, 0);
	circle(120, 76, 22, c16(col));
	icon(ok ? IC_CIRCLE_CHECK_18 : IC_X_16, 120, 76, WHITE);
	text_c(&f_b17, 120, 122,
	       ok ? L("Print finished", "Tulostus valmis") : err ? L("Print failed", "Tulostus epäonnistui")
							     : L("Print cancelled", "Tulostus peruttu"),
	       INK);
	disp_name(nm, sizeof nm, st.fname);
	ell(&f_m11, 204, nm, a, sizeof a);
	text_c(&f_m11, 120, 141, a, MUTED);
	if (err && st.pmsg[0]) {
		text_wrap(&f_m10, 18, 156, 204, 12, 1, st.pmsg, c16(mixc(T->ink, K_RED, 60)));
	} else {
		fmt_dur(b, sizeof b, st.pdur);
		snprintf(a, sizeof a, st.fused > 0 ? "%s · %.2f m" : "%s", b, st.fused / 1000);
		text_c(&f_s12, 120, 159, a, INK);
	}
	if (z_unsaved()) z_row(174, 0);
	add(8, 220, 108, 40, B_DONE_FILES, 1);
	card(8, 220, 108, 40, 12, down(B_DONE_FILES));
	icon_text(IC_FILE_TEXT_16, &f_b13, 62, 245, 240, L("Files", "Tiedostot"), INK, INK);
	solid_btn(124, 220, 108, 40, B_DONE_AGAIN, idle_ready() && st.fname[0], K_PRINT, IC_ROTATE_CCW_16,
		  L("Print again", "Uudelleen"));
	tabbar(-1);
}

/* the file the detail view was opened on, over the list */
static void draw_detail(void)
{
	char nm[128], v[64];
	const gfile_t *f = &p_det;
	uint16_t scrim = theme ? RGB(15, 23, 42) : RGB(0, 0, 0);
	int k = theme ? 90 : 150;
	for (int i = 0; i < W * H; i++) bb[i] = blend(bb[i], scrim, k);
	nbtn = 0;
	rr_box(12, 36, 216, 236, 16, c16(T->card), c16(T->border), 1);
	circle(38, 64, 14, c16(K_PRINT));
	icon(IC_FILE_TEXT_16, 38, 64, WHITE);
	disp_name(nm, sizeof nm, f->name);
	text_wrap_any(&f_b14, 60, 60, 156, 17, 2, nm, INK);
	int y = 110;
	if (f->est > 0) {
		fmt_dur(v, sizeof v, f->est);
		row_in(26, 214, y, L("Print time", "Tulostusaika"), v, INK);
		y += 19;
	}
	v[0] = 0;
	if (f->fil_mm > 0) cat(v, sizeof v, "%.2f m", f->fil_mm / 1000);
	if (f->fil_g > 0) cat(v, sizeof v, "%s%.1f g", v[0] ? " · " : "", f->fil_g);
	if (v[0]) {
		row_in(26, 214, y, L("Filament", "Filamentti"), v, INK);
		y += 19;
	}
	v[0] = 0;
	if (f->mat[0]) cat(v, sizeof v, "%s", f->mat);
	if (f->t_ext > 0) cat(v, sizeof v, "%s%d° / %d°", v[0] ? " · " : "", f->t_ext, f->t_bed);
	if (v[0]) {
		row_in(26, 214, y, L("Material", "Materiaali"), v, INK);
		y += 19;
	}
	if (f->layer_h > 0) {
		snprintf(v, sizeof v, "%.2f mm", f->layer_h);
		row_in(26, 214, y, L("Layer height", "Kerroskorkeus"), v, INK);
		y += 19;
	}
	if (f->height > 0) {
		snprintf(v, sizeof v, "%.1f mm", f->height);
		row_in(26, 214, y, L("Print height", "Tulosteen korkeus"), v, INK);
		y += 19;
	}
	if (f->slicer[0]) {
		row_in(26, 214, y, L("Slicer", "Viipaloija"), f->slicer, INK);
		y += 19;
	}
	if (y == 110) text(&f_m11, 26, 116, L("No slicer details in this file", "Tiedostossa ei ole viipalointitietoja"), MUTED);
	int en = idle_ready();
	if (!en)
		text_c(&f_m10, 120, 214, ready() ? L("A print is running", "Tulostus on käynnissä") : L("Klipper is not ready", "Klipper ei ole valmis"),
		       c16(K_LIGHT));
	add(24, 222, 92, 40, B_DET_CANCEL, 1);
	rr_box(24, 222, 92, 40, 12, c16(down(B_DET_CANCEL) ? tint(T->chip) : T->chip), c16(T->border), 1);
	text_c(&f_s12, 70, 247, L("Cancel", "Peru"), INK);
	solid_btn(124, 222, 92, 40, B_DET_START, en, K_PRINT, IC_PLAY_16, L("Print", "Tulosta"));
}

static int job_done(void)
{
	return ready() && st.fname[0] && !p_dismiss &&
	       (!strcmp(st.job, "complete") || !strcmp(st.job, "cancelled") || !strcmp(st.job, "error"));
}

static void draw_print(void)
{
	print_list_shown = 0;
	if (printing())
		draw_job();
	else if (job_done())
		draw_done();
	else
		draw_print_list();
}

#include "calibrate_view.c"

/* -------------------------------------------------------- preset editor -- */

static void draw_editor(void)
{
	char a[40];
	rgb_t col = screen == SCR_FIL ? K_FIL : K_HEAT;
	/* dim the screen under the editor; only the editor takes taps */
	uint16_t scrim = theme ? RGB(15, 23, 42) : RGB(0, 0, 0);
	int k = theme ? 90 : 150;
	for (int i = 0; i < W * H; i++) bb[i] = blend(bb[i], scrim, k);
	nbtn = 0;
	rr_box(12, 48, 216, 214, 16, c16(T->card), c16(T->border), 1);
	snprintf(a, sizeof a, L("%s preset", "%s-esiasetus"), preset_name[edit_p]);
	text(&f_b17, 26, 76, a, INK);
	text(fit(L("Saved for Preheat and Filament", "Tallentuu lämmitykseen ja filamenttiin"), 196, &f_m11, &f_m10), 26, 94,
	     L("Saved for Preheat and Filament", "Tallentuu lämmitykseen ja filamenttiin"), MUTED);
	for (int h = 0; h < 2; h++) {
		int y = 106 + h * 58;
		int over = !h && ed[0] > NOZ_REC;
		int x = 26 + text(&f_m11, 26, y + 18, h ? L("Bed", "Alusta") : L("Nozzle", "Suutin"), MUTED);
		if (over) { /* above the nozzle's rated maximum; the steppers start at x 130 */
			snprintf(a, sizeof a, L("> %d° rec.", "> %d° suos."), NOZ_REC);
			if (x + 6 + text_w(&f_m10, a) > 124) snprintf(a, sizeof a, "> %d°", NOZ_REC);
			text(&f_m10, x + 6, y + 18, a, c16(K_RED));
		}
		if (ed[h] > 0)
			snprintf(a, sizeof a, "%d°", ed[h]);
		else
			snprintf(a, sizeof a, "%s", L("off", "pois"));
		text(&f_b18, 26, y + 42, a, over ? c16(K_RED) : INK);
		stepper(130, y + 8, "–", h ? B_ED_BM : B_ED_NM, 1);
		stepper(176, y + 8, "+", h ? B_ED_BP : B_ED_NP, 1);
	}
	add(24, 220, 92, 34, B_ED_CANCEL, 1);
	rr_box(24, 220, 92, 34, 10, c16(down(B_ED_CANCEL) ? tint(T->chip) : T->chip), c16(T->border), 1);
	text_c(&f_s12, 70, 242, L("Cancel", "Peru"), INK);
	add(124, 220, 92, 34, B_ED_SAVE, 1);
	rr(124, 220, 92, 34, 10, c16(down(B_ED_SAVE) ? deep(col) : col));
	text_c(&f_b13, 170, 242, L("Save", "Tallenna"), WHITE);
}

static void render(void)
{
	nbtn = 0;
	fill(0, 0, W, H, c16(T->bg));
	switch (screen) {
	case SCR_HOME: draw_home(); break;
	case SCR_HEAT: draw_heat(); break;
	case SCR_FIL: draw_fil(); break;
	case SCR_MOVE: draw_move(); break;
	case SCR_MORE: draw_more(); break;
	case SCR_PRINT: draw_print(); break;
	case SCR_CAL: draw_cal(); break;
	case SCR_ZTOP: draw_ztop(); break;
	case SCR_ZCAL: draw_zcal(); break;
	case SCR_MESH: draw_mesh(); break;
	}
	if (edit_p >= 0) draw_editor();
	if (screen == SCR_PRINT && p_det_open && print_list_shown) draw_detail();
	if (toast[0] && now_ms() < toast_until) {
		/* over the header */
		rgb_t k = toast_bad ? K_RED : K_MOVE;
		rgb_t bg = mixc(T->card, k, theme ? 12 : 30), bd = mixc(T->border, k, 55);
		int two = text_w(&f_s12, toast) > 208;
		rr_box(6, 4, 228, two ? 46 : 32, 10, c16(bg), c16(bd), 1);
		if (two)
			text_wrap(&f_s12, 16, 23, 208, 16, 2, toast, INK);
		else
			text_c(&f_s12, 120, 25, toast, INK);
	}
}

/* ------------------------------------------------------------- actions -- */

static int hit(int x, int y)
{
	for (int i = nbtn - 1; i >= 0; i--) {
		const button_t *b = &btn[i];
		if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) return i;
	}
	return -1;
}

/* the finger is still on button id (with some slack), as it is now drawn */
static int still_on(int id, int x, int y, int slack)
{
	for (int i = 0; i < nbtn; i++) {
		const button_t *b = &btn[i];
		if (b->id == id && b->enabled && x >= b->x - slack && x < b->x + b->w + slack && y >= b->y - slack &&
		    y < b->y + b->h + slack)
			return 1;
	}
	return 0;
}

static void move(char axis, int sign)
{
	char s[96], label[32];
	double d = steps[step_idx] * sign;
	int cut = 0;
	/* position_max is above the Z endstop: a move up ends at the endstop's height at most */
	if (axis == 'Z' && sign > 0 && st.z_top > 0) {
		double left = st.z_top - st.pos[2];
		if (left < 0.05) {
			say(0, "%s", L("Already at the top", "Jo ylhäällä"));
			return;
		}
		if (d > left) d = (int)(left * 1000) / 1000.0, cut = 1; /* rounded down, never past it */
	}
	snprintf(s, sizeof s, "G91\nG1 %c%.*f F%d\nG90", axis, cut ? 3 : 1, d, axis == 'Z' ? 600 : 3000);
	snprintf(label, sizeof label, "%c %+.1f mm", axis, d);
	/* counted at once, so that a second tap before the next status does not overshoot */
	if (!gcode(T_GEN, label, s) && axis == 'Z') st.pos[2] += d;
}

static void set_theme(int t)
{
	theme = t;
	T = t ? &th_light : &th_dark;
	if (save_conf()) say(1, "%s: %s", CONF, strerror(errno));
}

static void go(int scr)
{
	if (cal_running() && scr != cal_kind) return; /* a calibration is left only with its own buttons */
	if (scr == SCR_PRINT && screen != SCR_PRINT) {
		files_next = 0; /* list now */
		p_page = 0;
	}
	p_det_open = 0;
	if (screen == SCR_FIL && scr != SCR_FIL) {
		/* leaving Filament: a feed stops, and a nozzle it heated goes off (as the stock UI) */
		char s[80];
		if (f_state != F_IDLE) {
			snprintf(s, sizeof s, L("Filament stopped at %d mm", "Filamentti pysäytetty, %d mm"), f_done);
			fil_stop(s);
		}
		fil_heater_off();
	}
	if (scr == SCR_MORE && screen != SCR_MORE) st.endstop[0][0] = st.endstop[1][0] = st.endstop[2][0] = 0;
	screen = scr;
	edit_p = -1;
}

static void edit_open(int p)
{
	edit_p = p;
	ed[0] = preset[p][0];
	ed[1] = preset[p][1];
}

static void edit_bump(int h, int d)
{
	if (h == 0)
		ed[0] = clampi(ed[0] + d, NOZ_MIN, NOZ_MAX);
	else if (ed[1] <= 0)
		ed[1] = d > 0 ? BED_MIN : 0;
	else
		ed[1] = ed[1] + d < BED_MIN ? 0 : clampi(ed[1] + d, BED_MIN, BED_MAX);
}

static void edit_save(void)
{
	preset[edit_p][0] = ed[0];
	preset[edit_p][1] = ed[1];
	if (save_conf())
		say(1, "%s: %s", CONF, strerror(errno));
	else
		say(0, L("%s saved: %d° / %d°", "%s tallennettu: %d° / %d°"), preset_name[edit_p], ed[0], ed[1]);
	printf("preset %s = %d/%d\n", preset_name[edit_p], ed[0], ed[1]);
	edit_p = -1;
}

static void action(int id)
{
	char s[80];
	if ((id == B_RESTART || id == B_CANCEL_PRINT) && armed_id != id) {
		armed_id = id;
		armed_until = now_ms() + 3000;
		return;
	}
	armed_id = B_NONE;
	printf("action %d on screen %d\n", id, screen);
	switch (id) {
	case B_TAB0: go(SCR_HOME); break;
	case B_TAB1: case B_HEAT: go(SCR_HEAT); break;
	case B_TAB2: case B_FIL: go(SCR_FIL); break;
	case B_TAB3: case B_MOVE: go(SCR_MOVE); break;
	case B_TAB4: case B_MORE: go(SCR_MORE); break;
	case B_PILL: go(printing() ? SCR_PRINT : SCR_MORE); break;
	case B_PRINT: go(SCR_PRINT); break;
	case B_CALIB: go(SCR_CAL); break;
	case B_BACK: go(screen == SCR_ZTOP || screen == SCR_ZCAL || screen == SCR_MESH ? SCR_CAL : SCR_HOME); break;
	case B_FILE0: case B_FILE1: case B_FILE2: case B_FILE3: {
		int k = p_page * 4 + id - B_FILE0;
		if (k < nfiles) {
			p_det = files[k];
			p_det_open = 1;
		}
		break;
	}
	case B_PG_PREV: p_page--; break;
	case B_PG_NEXT: p_page++; break;
	case B_DET_CANCEL: p_det_open = 0; break;
	case B_DET_START:
		p_det_open = 0;
		print_start(p_det.name);
		break;
	case B_PAUSE: post_async(T_GEN, L("Pause", "Tauko"), "/printer/print/pause"); break;
	case B_RESUME: post_async(T_GEN, L("Resume", "Jatka"), "/printer/print/resume"); break;
	case B_CANCEL_PRINT: post_async(T_GEN, L("Cancel print", "Tulostuksen peruminen"), "/printer/print/cancel"); break;
	case B_PZ_DN: z_nudge(Z_OFFSET, -0.01); break;
	case B_PZ_UP: z_nudge(Z_OFFSET, 0.01); break;
	case B_PZ_SAVE: z_save_print(); break;
	case B_JT0: case B_JT1: case B_JT2: case B_JT3:
		jt_sel = jt_sel == id - B_JT0 ? -1 : id - B_JT0;
		jt_until = now_ms() + 15000;
		break;
	case B_ADJ_DN: jt_bump(-1); break;
	case B_ADJ_UP: jt_bump(1); break;
	case B_ADJ_DONE: jt_sel = -1; break;
	case B_DONE_FILES: p_dismiss = 1; break;
	case B_DONE_AGAIN: print_start(st.fname); break;
	case B_CAL_TOP: go(SCR_ZTOP); break;
	case B_CAL_Z: go(SCR_ZCAL); break;
	case B_CAL_MESH: go(SCR_MESH); break;
	case B_CAL_START: cal_start(screen, -1); break;
	case B_MP0: case B_MP1: case B_MP2: case B_MP3: case B_MP4: case B_MP5: case B_MP6: case B_MP7: case B_MP8:
		cal_start(SCR_MESH, id - B_MP0);
		break;
	case B_CAL_CANCEL: cal_cancel(); break;
	case B_CAL_SAVE: cal_save(); break;
	case B_ZS0: case B_ZS1: case B_ZS2: case B_ZS3: case B_ZS4: case B_ZS5:
		if (screen == SCR_ZTOP)
			z_nudge(Z_TOP, zt_delta[id - B_ZS0]);
		else
			z_nudge(screen == SCR_MESH ? Z_TESTZ : Z_OFFSET, zs_delta[id - B_ZS0]);
		break;
	case B_MS_NEXT:
		if (zl_inflight || ms_acc_inflight)
			cal_commit = 1; /* ACCEPT once the height moves before it have been run */
		else
			ms_send_accept();
		break;
	case B_LIGHT:
		gcode(T_GEN, st.led > 0 ? L("Light off", "Valo pois") : L("Light on", "Valo päälle"),
		      st.led > 0 ? "SET_PIN PIN=led VALUE=0" : "SET_PIN PIN=led VALUE=1");
		break;
	case B_HOME: gcode(T_GEN, L("Homing", "Kotiutus"), "G28"); break;
	case B_XM: move('X', -1); break;
	case B_XP: move('X', 1); break;
	case B_YM: move('Y', -1); break;
	case B_YP: move('Y', 1); break;
	case B_ZM: move('Z', -1); break;
	case B_ZP: move('Z', 1); break;
	case B_STEP0: case B_STEP1: case B_STEP2: step_idx = id - B_STEP0; break;
	case B_MOTORS_OFF: gcode(T_GEN, L("Motors off", "Moottorit vapaaksi"), "M84"); break;
	case B_RESTART: post_async(T_GEN, L("Klipper restart", "Klipperin uudelleenkäynnistys"), "/printer/firmware_restart"); break;
	case B_EXT_M: temp_bump(0, -5); break;
	case B_EXT_P: temp_bump(0, 5); break;
	case B_BED_M: temp_bump(1, -5); break;
	case B_BED_P: temp_bump(1, 5); break;
	case B_PRESET0: case B_PRESET1: {
		int p = id - B_PRESET0;
		if (preset_active(p))
			edit_open(p);
		else
			temp_set(preset[p][0], preset[p][1]);
		break;
	}
	case B_COOL: temp_set(0, 0); break;
	case B_MAT0: case B_MAT1:
		if (f_mat == id - B_MAT0)
			edit_open(f_mat);
		else
			f_mat = id - B_MAT0;
		break;
	case B_LOAD: fil_start(1); break;
	case B_UNLOAD: fil_start(-1); break;
	case B_STOP:
		snprintf(s, sizeof s, L("Stopped at %d mm", "Pysäytetty, %d mm"), f_done);
		fil_stop(s);
		break;
	case B_HEAT_OFF: fil_heater_off_now(); break;
	case B_THEME_DARK: set_theme(0); break;
	case B_THEME_LIGHT: set_theme(1); break;
	case B_ED_NM: edit_bump(0, -5); break;
	case B_ED_NP: edit_bump(0, 5); break;
	case B_ED_BM: edit_bump(1, -5); break;
	case B_ED_BP: edit_bump(1, 5); break;
	case B_ED_CANCEL: edit_p = -1; break;
	case B_ED_SAVE: edit_save(); break;
	default: break;
	}
}

/* ---------------------------------------------------------------- touch -- */

static int cal[7] = { 5250, 74, -2952680, -11, 6330, -1975564, 65536 };

static void load_cal(void)
{
	FILE *f = fopen("/opt/tslib/etc/pointercal", "r");
	int c[7];
	if (f && fscanf(f, "%d %d %d %d %d %d %d", &c[0], &c[1], &c[2], &c[3], &c[4], &c[5], &c[6]) == 7 && c[6])
		memcpy(cal, c, sizeof cal);
	if (f) fclose(f);
}

static struct {
	int down, rx, ry, rp, n, x, y;
	int hist_x[4], hist_y[4];
} ts;

/* returns 1 when the screen needs a redraw */
static int handle_touch(void)
{
	struct input_event ev[32];
	int redraw = 0;
	ssize_t n = read(tsfd, ev, sizeof ev);
	for (int i = 0; i < (int)(n / (ssize_t)sizeof ev[0]); i++) {
		struct input_event *e = &ev[i];
		if (e->type == EV_ABS) {
			if (e->code == ABS_X) ts.rx = e->value;
			if (e->code == ABS_Y) ts.ry = e->value;
			if (e->code == ABS_PRESSURE) ts.rp = e->value;
		} else if (e->type == EV_KEY && e->code == BTN_TOUCH) {
			if (e->value) {
				ts.down = 1;
				ts.n = 0;
			} else if (ts.down) {
				ts.down = 0;
				if (debug) printf("up   %3d,%3d\n", ts.x, ts.y);
				if (pressed_id != B_NONE) {
					int id = pressed_id;
					pressed_id = B_NONE;
					if (still_on(id, ts.x, ts.y, 14)) action(id);
				}
				redraw = 1;
			}
		} else if (e->type == EV_SYN && e->code == SYN_REPORT && ts.down && ts.rp > 0) {
			long long fx = (cal[2] + (long long)cal[0] * ts.rx + (long long)cal[1] * ts.ry) / cal[6];
			long long fy = (cal[5] + (long long)cal[3] * ts.rx + (long long)cal[4] * ts.ry) / cal[6];
			int lx = W - 1 - (int)fx, ly = H - 1 - (int)fy; /* panel is rotated 180 */
			ts.hist_x[ts.n & 3] = lx;
			ts.hist_y[ts.n & 3] = ly;
			ts.n++;
			int k = ts.n < 4 ? ts.n : 4, sx = 0, sy = 0;
			for (int j = 0; j < k; j++) { sx += ts.hist_x[j]; sy += ts.hist_y[j]; }
			ts.x = sx / k;
			ts.y = sy / k;
			if (debug) printf("raw %4d,%4d p%3d -> %3d,%3d\n", ts.rx, ts.ry, ts.rp, ts.x, ts.y);
			if (ts.n == 2) {
				int b = hit(ts.x, ts.y);
				pressed_id = b >= 0 && btn[b].enabled ? btn[b].id : B_NONE;
				if (pressed_id != B_NONE) redraw = 1;
			}
		}
	}
	return redraw;
}

/* debug: "tap X Y" lines from the FIFO act like a tap */
static int handle_tap_fifo(void)
{
	char buf[256];
	int n = read(tapfd, buf, sizeof buf - 1), x, y;
	if (n <= 0) return 0;
	buf[n] = 0;
	for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) {
		if (sscanf(l, "tap %d %d", &x, &y) != 2) continue;
		int b = hit(x, y);
		printf("fifo tap %d,%d -> button %d%s\n", x, y, b >= 0 ? btn[b].id : -1,
		       b >= 0 && !btn[b].enabled ? " (disabled)" : "");
		if (b >= 0 && btn[b].enabled) {
			action(btn[b].id);
			render(); /* the next tap in the same read sees the new screen */
		}
	}
	return 1;
}

/* --------------------------------------------------------------- main -- */

static volatile sig_atomic_t quit;
static int stress_rows;
static void on_sig(int s) { (void)s; quit = 1; }

int main(int argc, char **argv)
{
	int o;
	load_conf();
	while ((o = getopt(argc, argv, "dimpfsH:P:T:")) != -1) {
		if (o == 'T') stress_rows = atoi(optarg) > H ? H : atoi(optarg);
		if (o == 'd') debug = 1;
		if (o == 'i' || o == 's') screen = SCR_MORE; /* start screen, for screenshots */
		if (o == 'm') screen = SCR_MOVE;
		if (o == 'p') screen = SCR_HEAT;
		if (o == 'f') screen = SCR_FIL;
		if (o == 'H') mr_host = optarg;
		if (o == 'P') mr_port = atoi(optarg);
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	fbfd = open("/dev/fb0", O_RDWR);
	tsfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
	if (fbfd < 0 || tsfd < 0) {
		perror("open /dev/fb0 or /dev/input/event0");
		return 1;
	}
	fbmem = mmap(NULL, W * H * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
	if (fbmem == MAP_FAILED) {
		perror("mmap /dev/fb0 (falling back to full-frame writes)");
		fbmem = NULL;
	}
	if (stress_rows) { /* -T N: toggle N rows at 10 Hz for 45 s, to measure the effect on the MCU link */
		for (int i = 0; i < 450; i++) {
			fill(0, 0, W, stress_rows, i & 1 ? RGB(200, 40, 40) : RGB(40, 40, 200));
			flush();
			usleep(100000);
		}
		return 0;
	}
	if (debug) {
		unlink(TAP_FIFO);
		if (!mkfifo(TAP_FIFO, 0600)) tapfd = open(TAP_FIFO, O_RDWR | O_NONBLOCK);
	}
	load_cal();
	if (pipe(res_pipe)) return 1;
	fcntl(res_pipe[0], F_SETFL, O_NONBLOCK);
	signal(SIGCHLD, SIG_IGN); /* children are reaped automatically */
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);
	signal(SIGPIPE, SIG_IGN);
	printf("ffui %s, lang %s, theme %s, PLA %d/%d, PETG %d/%d, moonraker %s:%d, cal %d %d %d %d %d %d %d\n", VERSION,
	       lang ? "fi" : "en", theme ? "light" : "dark", preset[0][0], preset[0][1], preset[1][0], preset[1][1],
	       mr_host, mr_port, cal[0], cal[1], cal[2], cal[3], cal[4], cal[5], cal[6]);

	strcpy(st.klippy, "nolink");
	st.z_set = 1; /* nothing is asked for before Klipper has said what is measured */
	st.ext = st.bed = st.led = -1;
	render();
	flush();
	long long next_poll = 0;
	while (!quit) {
		long long t = now_ms();
		int timeout = next_poll > t ? (int)(next_poll - t) : 0;
		if (toast[0] && toast_until > t && toast_until - t < timeout) timeout = (int)(toast_until - t);
		if (want_at && want_at - t < timeout) timeout = want_at > t ? (int)(want_at - t) : 0;
		if (fs_at && fs_at - t < timeout) timeout = fs_at > t ? (int)(fs_at - t) : 0;
		if (armed_id != B_NONE && armed_until > t && armed_until - t < timeout) timeout = (int)(armed_until - t);
		struct pollfd p[3] = { { tsfd, POLLIN, 0 }, { res_pipe[0], POLLIN, 0 }, { tapfd, POLLIN, 0 } };
		int redraw = 0;
		if (poll(p, tapfd >= 0 ? 3 : 2, timeout) > 0) {
			if (p[0].revents & POLLIN) redraw |= handle_touch();
			if (p[1].revents & POLLIN) {
				read_results();
				redraw = 1;
				next_poll = 0; /* refresh state right after a command finished */
			}
			if (tapfd >= 0 && (p[2].revents & POLLIN)) redraw |= handle_tap_fifo();
		}
		t = now_ms();
		if (want_at && t >= want_at) {
			temp_send();
			redraw = 1;
		}
		if (fs_at && t >= fs_at) {
			fs_send();
			redraw = 1;
		}
		screen_is_info = screen == SCR_MORE;
		if (t >= next_poll && !ts.down) {
			fetch_status();
			temp_settle();
			fs_settle();
			if (jt_sel >= 0 && (now_ms() > jt_until || screen != SCR_PRINT || !printing())) jt_sel = -1;
			/* part fan back off once the nozzle the UI heated is off and cool (never during a print) */
			if (ui_fan && f_state == F_IDLE && idle_ready() && st.ext_t < 0.5 && want[0] <= 0 && st.ext >= 0 &&
			    st.ext < 50) {
				ui_fan = 0;
				gcode(T_QUIET, "", "M107");
			}
			if (printing()) {
				ui_fan = 0; /* the slicer owns the fan now */
				p_dismiss = 0;
			}
			cal_poll();
			if (screen == SCR_PRINT && st.link) fetch_job_meta();
			next_poll = now_ms() + 1000;
			redraw = 1;
		}
		/* the file list, while it is on screen */
		if (screen == SCR_PRINT && print_list_shown && st.link && t >= files_next && !ts.down) {
			fetch_files();
			files_next = now_ms() + 10000;
			redraw = 1;
		}
		fil_tick();
		if (toast[0] && t >= toast_until) {
			toast[0] = 0;
			redraw = 1;
		}
		if (armed_id != B_NONE && t >= armed_until) {
			armed_id = B_NONE;
			redraw = 1;
		}
		if (redraw) {
			render();
			flush();
		}
		dispatch_pending();
	}
	nbtn = 0;
	fill(0, 0, W, H, c16(T->bg));
	text_mm(&f_b14, 120, 160, L("ffui stopped", "ffui pysäytetty"), MUTED);
	flush();
	return 0;
}
