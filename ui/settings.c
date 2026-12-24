/* SPDX-License-Identifier: AGPL-3.0-only */
/* Settings: their values, limits and file. Included by ffui.c (one translation unit); not compiled alone. */

/* ------------------------------------------------------------ settings -- */

/* the tests define their own paths before ffui.c */
#ifndef CONF
#define CONF "/opt/klipper/ffui.conf"
#endif
#ifndef STOCK_NOZZLE /* the stock software's nozzle setting, e.g. "0.4-265"; only read */
#define STOCK_NOZZLE "/opt/finder_rush/select-extruder"
#endif

/* UI language: 0 English (default), 1 Finnish */
static int lang;
#define L(en, fi) (lang ? (fi) : (en))

static int theme; /* 0 dark (default), 1 light */

/* presets, shared by Heat and Filament: nozzle, bed */
static int preset[2][2] = { { 220, 50 }, { 250, 70 } };
static const char *const preset_name[2] = { "PLA", "PETG" };
#define NOZ_MIN 170 /* Klipper min_extrude_temp */
#define BED_MIN 40
#define BED_MAX 100 /* the stock UI's limit; Klipper max_temp is 110 so the PID's overshoot at 100 has room */

/* The nozzle's rated maximum: Flashforge has nozzles for 240 and for 265 C. A target above it is shown
   in red. Nothing known: 240, the safe one. */
#define RATING_SAFE 240
static int noz_rating = RATING_SAFE;
static int rating_chosen; /* from the conf file or the More screen, so it is saved; not when it was only read or assumed */

static int over_rating(int t) { return t > noz_rating; }

/* The highest target. With the 265 nozzle 275: Klipper max_temp is 280 there, and a reading above it
   shuts Klipper down, so 5 degrees stay for overshoot. */
static int noz_max(void) { return noz_rating + 10; }

/* "240" or "265" as a number, 0 for anything else */
static int parse_rating(const char *s) { return !strcmp(s, "240") ? 240 : !strcmp(s, "265") ? 265 : 0; }

/* the rating in the stock software's setting, 0 when it says none */
static int stock_rating(void)
{
	char s[32];
	FILE *f = fopen(STOCK_NOZZLE, "r");
	if (!f) return 0;
	if (!fgets(s, sizeof s, f)) s[0] = 0;
	fclose(f);
	s[strcspn(s, "\r\n")] = 0;
	const char *dash = strrchr(s, '-');
	return dash ? parse_rating(dash + 1) : 0;
}

/* The nozzle limits of the presets: one from the conf file (own) stays as the user set it, up to the
   highest target; a built-in one is at most the rating. */
static void limit_presets(const int own[2])
{
	for (int p = 0; p < 2; p++) preset[p][0] = clampi(preset[p][0], NOZ_MIN, own[p] ? noz_max() : noz_rating);
}

/* own[p] is set for a preset whose nozzle temperature is in the file */
static void read_conf(int own[2])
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
		if (!strcmp(line, "nozzle_rating") && parse_rating(v)) noz_rating = parse_rating(v), rating_chosen = 1;
		if (!strcmp(line, "moonraker_host")) snprintf(conf_host, sizeof conf_host, "%s", v), mr_host = conf_host;
		if (!strcmp(line, "moonraker_port")) mr_port = atoi(v);
		if (!strcmp(line, "web")) snprintf(web_label, sizeof web_label, "%s", v);
		for (int p = 0; p < 2; p++) {
			char k[24];
			snprintf(k, sizeof k, "%s_nozzle", p ? "petg" : "pla");
			if (!strcmp(line, k)) preset[p][0] = atoi(v), own[p] = 1;
			snprintf(k, sizeof k, "%s_bed", p ? "petg" : "pla");
			if (!strcmp(line, k)) preset[p][1] = atoi(v) < BED_MIN ? 0 : clampi(atoi(v), BED_MIN, BED_MAX);
		}
	}
	fclose(f);
}

static void load_conf(void)
{
	int own[2] = { 0, 0 };
	read_conf(own);
	if (!rating_chosen) {
		int r = stock_rating();
		noz_rating = r ? r : RATING_SAFE;
	}
	limit_presets(own); /* only now: the lines can be in any order */
}

static int save_conf(void)
{
	FILE *f = fopen(CONF ".tmp", "w");
	if (!f) return -1;
	fprintf(f, "lang=%s\n", lang ? "fi" : "en");
	fprintf(f, "theme=%s\n", theme ? "light" : "dark");
	if (rating_chosen) fprintf(f, "nozzle_rating=%d\n", noz_rating);
	fprintf(f, "pla_nozzle=%d\npla_bed=%d\npetg_nozzle=%d\npetg_bed=%d\n", preset[0][0], preset[0][1], preset[1][0],
		preset[1][1]);
	if (conf_host[0]) fprintf(f, "moonraker_host=%s\n", conf_host);
	if (mr_port != 7125) fprintf(f, "moonraker_port=%d\n", mr_port);
	if (web_label[0]) fprintf(f, "web=%s\n", web_label);
	if (fclose(f)) return -1;
	return rename(CONF ".tmp", CONF);
}

/* The user's choice (not saved yet). Presets above it come down to it, none goes up.
   Returns which came down: 1 PLA, 2 PETG, 3 both. */
static int choose_rating(int r)
{
	int lowered = 0;
	noz_rating = r;
	rating_chosen = 1;
	for (int p = 0; p < 2; p++)
		if (over_rating(preset[p][0])) {
			preset[p][0] = r;
			lowered |= 1 << p;
		}
	return lowered;
}
