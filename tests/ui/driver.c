/* SPDX-License-Identifier: AGPL-3.0-only */
/* Test driver: ffui.c without its screen and touch, steered by lines on stdin.
   usage: driver PORT    (a Moonraker on 127.0.0.1)
   Its settings file and the stock software's nozzle setting are in the working directory.
   commands: screen NAME, tap NAME, poll, run, info; each answers with one line starting with "@ " */
#define CONF "ffui.conf"
#define STOCK_NOZZLE "select-extruder"
#define main ffui_main
#include "ffui.c"
#undef main
#include <sys/wait.h>

#define N(x) { #x, x }
static const struct { const char *name; int v; } names[] = {
	N(SCR_HOME), N(SCR_HEAT), N(SCR_MOVE), N(SCR_MORE), N(SCR_PRINT), N(SCR_CAL), N(SCR_ZCAL), N(SCR_MESH), N(SCR_ZTOP),
	N(B_CAL_TOP), N(B_CAL_Z), N(B_CAL_MESH), N(B_CAL_START), N(B_CAL_CANCEL), N(B_CAL_SAVE), N(B_MS_NEXT), N(B_BACK),
	N(B_ZS0), N(B_ZS1), N(B_ZS2), N(B_ZS3), N(B_ZS4), N(B_ZS5), N(B_ZM), N(B_ZP), N(B_STEP2), N(B_TAB0),
	N(B_THEME_DARK), N(B_THEME_LIGHT), N(B_RATE_240), N(B_RATE_265), N(B_EXT_M), N(B_EXT_P), N(B_PRESET0), N(B_PRESET1),
	N(B_ED_NM), N(B_ED_NP), N(B_ED_SAVE), N(B_JT0), N(B_ADJ_DN), N(B_ADJ_UP),
};
#define NNAMES ((int)(sizeof names / sizeof names[0]))

static int value_of(const char *n)
{
	for (int i = 0; i < NNAMES; i++)
		if (!strcmp(names[i].name, n)) return names[i].v;
	fprintf(stderr, "unknown name %s\n", n);
	exit(2);
}

/* send what is queued and handle every answer (answers may queue more) */
static void run_all(void)
{
	while (npend) {
		dispatch_pending();
		while (wait(NULL) > 0) ;
		read_results();
	}
}

static void info(void)
{
	printf("@ screen=%d phase=%d commit=%d z_set=%d ", screen, cal_phase, cal_commit, st.z_set);
	/* target: the nozzle's; want: one set here and not yet sent, -1 for none; edit: the preset editor's nozzle value */
	printf("rating=%d max=%d pla=%d petg=%d target=%d want=%d over=%d edit=%d ", noz_rating, noz_max(), preset[0][0],
	       preset[1][0], target_of(0), want[0], over_rating(target_of(0)), edit_p >= 0 ? ed[0] : -1);
	printf("toast=%s|enabled=", toast);
	for (int i = 0; i < NNAMES; i++) {
		if (strncmp(names[i].name, "B_", 2)) continue;
		for (int b = 0; b < nbtn; b++)
			if (btn[b].id == names[i].v && btn[b].enabled) {
				printf("%s,", names[i].name);
				break;
			}
	}
	printf("\n");
}

int main(int argc, char **argv)
{
	char line[64], cmd[16], arg[32];
	load_conf();
	mr_host = "127.0.0.1";
	mr_port = atoi(argv[argc - 1]);
	if (pipe(res_pipe)) return 1;
	fcntl(res_pipe[0], F_SETFL, O_NONBLOCK);
	setvbuf(stdout, NULL, _IOLBF, 0);
	strcpy(st.klippy, "nolink");
	st.z_set = 1;
	while (fgets(line, sizeof line, stdin)) {
		arg[0] = 0;
		if (sscanf(line, "%15s %31s", cmd, arg) < 1) continue;
		if (!strcmp(cmd, "info")) {
			render();
			info();
			continue;
		}
		const char *answer = "ok";
		if (!strcmp(cmd, "screen")) {
			go(value_of(arg));
		} else if (!strcmp(cmd, "tap")) {
			int id = value_of(arg), found = 0;
			render();
			for (int b = 0; b < nbtn; b++)
				if (btn[b].id == id && btn[b].enabled) found = 1;
			if (found)
				action(id);
			else
				answer = "disabled";
		} else if (!strcmp(cmd, "poll")) {
			fetch_status();
			cal_poll();
		} else if (!strcmp(cmd, "run")) {
			run_all();
		}
		render();
		printf("@ %s\n", answer);
	}
	return 0;
}
