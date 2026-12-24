/* SPDX-License-Identifier: AGPL-3.0-only */
/* Calibration logic. Included by ffui.c (one translation unit); not compiled alone. */

/* ------------------------------------------------------ Z and calibration -- */

/* Nozzle height (the first calibration): Klipper's Z_ENDSTOP_CALIBRATE at the bed centre, a manual probe
   like a mesh point (TESTZ, ACCEPT); Save is SAVE_CONFIG. It moves the height of the Z endstop, so the
   saved mesh and Z offset are dropped with it.
   Z offset: the nozzle goes to the bed centre at Z 0 (bed mesh and the saved offset on) and moves with
   SET_GCODE_OFFSET Z_ADJUST until paper drags; Save stores it with SAVE_VARIABLE.
   Bed mesh, all 9 points: Klipper's BED_MESH_CALIBRATE METHOD=manual, TESTZ at each point and ACCEPT;
   Save is SAVE_CONFIG (a restart). Each point starts 0.1 mm above where the saved mesh puts the paper.
   One point: the paper test as for the Z offset, at that point. Klipper has no command that changes
   one point of a mesh, so Save runs BED_MESH_CALIBRATE METHOD=manual and enters all 9 heights itself
   (TESTZ to the value, ACCEPT): the 8 others as they were, this one changed; the new profile is
   compared with them, then SAVE_CONFIG.
   Each step waits for the one before it in Klipper; the screens show where it is. */
enum { CAL_INTRO, CAL_PREP, CAL_HEAT, CAL_GO, CAL_ADJ, CAL_WRITE, CAL_AUTO, CAL_DONE, CAL_END };
enum { Z_OFFSET, Z_TESTZ, Z_TOP }; /* SET_GCODE_OFFSET, a mesh point's probe, the nozzle height's probe */
static int cal_kind, cal_phase, cal_bed, cal_heated;
static int cal_commit;        /* Save / Next was tapped while height moves were still on their way */
static int cal_cancel_wanted; /* Cancel while the probe was starting */
static double zl;             /* the height being set, while its requests are on their way */
static int zl_inflight;
static long long zl_tap_ms;
static int ms_single = -1;    /* the one mesh point being checked; -1 when all 9 are measured */
static int ms_writing;        /* one point: Save was pressed */
static int ms_k, ms_done[9], ms_pre[9], ms_idx, ms_acc_inflight, ms_noprobe, ms_have_old, ms_verify;
static double ms_vals[9], ms_old[9], ms_target[9], ms_z, ms_old_range;
static const double zs_delta[4] = { 0.1, 0.01, -0.01, -0.1 };
static const double zt_delta[6] = { 1, 0.1, 0.01, -1, -0.1, -0.01 }; /* nozzle height: top row up, bottom row down */

static int cal_running(void) { return cal_phase != CAL_INTRO; }

/* the paper test with SET_GCODE_OFFSET: the Z offset, and one mesh point */
static int paper_mode(void) { return cal_kind == SCR_ZCAL || ms_single >= 0; }

/* the mesh point under the nozzle: index row * 3 + column, rows from Y min */
static int mesh_idx_here(void)
{
	int col = clampi((int)((st.pos[0] - MESH_MIN) / MESH_STEP + 0.5), 0, 2);
	int row = clampi((int)((st.pos[1] - MESH_MIN) / MESH_STEP + 0.5), 0, 2);
	return row * 3 + col;
}

/* the bed temperature of a calibration: a bed already heated for a material stays at that; otherwise the PLA preset's */
static int bed_for_cal(void) { return st.bed_t > 0.5 ? (int)(st.bed_t + 0.5) : preset[0][1]; }

/* the calibrations that are a Klipper manual probe from start to end */
static int probe_kind(void) { return cal_kind == SCR_MESH || cal_kind == SCR_ZTOP; }

static const char *point_name(int i)
{
	static const char *const en[9] = { "Front left", "Front middle", "Front right", "Left middle", "Centre",
					   "Right middle", "Back left", "Back middle", "Back right" };
	static const char *const fi[9] = { "Etu vasen", "Etu keski", "Etu oikea", "Vasen keski", "Keskikohta",
					   "Oikea keski", "Taka vasen", "Taka keski", "Taka oikea" };
	return L(en[i], fi[i]);
}

static double z_shown(int mode) { return zl_inflight ? zl : mode == Z_OFFSET ? st.zoff : st.mp_z; }

/* the lowest nozzle height: the value saved is z_top minus it, and Klipper does not start with
   an endstop above position_max */
static double ztop_lowest(void)
{
	double lo = st.z_top - st.z_max;
	return st.z_top > 0 && st.z_max > 0 && lo > ZTOP_MIN ? lo : ZTOP_MIN;
}

static int z_can(int mode, double d)
{
	/* a manual probe is refused (and the whole mesh with it) if it ends at or above its start */
	double v = z_shown(mode) + d;
	double lo = mode == Z_TOP ? ztop_lowest() : ZOFF_MIN;
	double hi = mode == Z_TOP ? ZTOP_MAX : mode == Z_TESTZ ? MESH_START_Z - 0.01 : ZOFF_MAX;
	return v >= lo - 1e-6 && v <= hi + 1e-6;
}

/* the nozzle height can be saved: the probe is running, the nozzle is below its start and not
   below the lowest height (moves from elsewhere are not held to it) */
static int ztop_savable(void)
{
	return st.mp_active && z_shown(Z_TOP) < ZTOP_START - 0.001 && z_shown(Z_TOP) >= ztop_lowest() - 1e-6;
}

static void z_nudge(int mode, double d)
{
	char s[96];
	if (!z_can(mode, d)) return;
	double v = z_shown(mode) + d;
	if (mode != Z_OFFSET)
		snprintf(s, sizeof s, "TESTZ Z=%+.3f", d);
	else
		snprintf(s, sizeof s, "SET_GCODE_OFFSET Z_ADJUST=%+.3f MOVE=1 MOVE_SPEED=5", d);
	/* the moves add up in any order, so taps need not wait for each other */
	if (gcode(mode == Z_OFFSET ? T_ZADJ : T_TESTZ, "", s)) return;
	zl = v;
	zl_inflight++;
	zl_tap_ms = now_ms();
}

static double zfix(double v) { return v > -0.0005 && v < 0.0005 ? 0 : v; } /* no "-0.000" */

static int z_unsaved(void)
{
	double d = z_shown(Z_OFFSET) - st.zsaved;
	return st.has_vars && (d > 0.0005 || d < -0.0005);
}

static double mesh_range(const double *m)
{
	double lo = m[0], hi = m[0];
	for (int i = 1; i < 9; i++) {
		if (m[i] < lo) lo = m[i];
		if (m[i] > hi) hi = m[i];
	}
	return hi - lo;
}

/* kind SCR_ZTOP, SCR_ZCAL or SCR_MESH; single: one mesh point (0..8), or -1 */
static void cal_start(int kind, int single)
{
	char s[420];
	int x = BED_CX, y = BED_CY;
	cal_kind = kind;
	ms_single = kind == SCR_MESH ? single : -1;
	cal_bed = bed_for_cal();
	cal_heated = st.bed_t < 0.5 && cal_bed > 0;
	cal_commit = cal_cancel_wanted = zl_inflight = 0;
	ms_k = ms_acc_inflight = ms_noprobe = ms_verify = ms_writing = 0;
	memset(ms_done, 0, sizeof ms_done);
	memset(ms_pre, 0, sizeof ms_pre);
	ms_have_old = st.has_mesh;
	if (ms_have_old) memcpy(ms_old, st.mesh, sizeof ms_old);
	ms_old_range = ms_have_old ? mesh_range(ms_old) : -1;
	if (ms_single >= 0 && !ms_have_old) return;
	if (kind == SCR_ZTOP) {
		snprintf(s, sizeof s,
			 "SET_IDLE_TIMEOUT TIMEOUT=1800\nM140 S%d\nG90\nSET_GCODE_OFFSET Z=0\nBED_MESH_CLEAR\nG28\n"
			 "G1 X%d Y%d F3000\nG1 Z%d F600",
			 cal_bed, x, y, ZTOP_START);
	} else if (paper_mode()) {
		if (ms_single >= 0) {
			x = MESH_MIN + ms_single % 3 * MESH_STEP;
			y = MESH_MIN + ms_single / 3 * MESH_STEP;
		}
		snprintf(s, sizeof s,
			 "SET_IDLE_TIMEOUT TIMEOUT=1800\nM140 S%d\nG90\nSET_GCODE_OFFSET Z=0\nG28\n%sSET_GCODE_OFFSET Z=%.3f\n"
			 "G1 X%d Y%d F3000\nG1 Z5 F600",
			 cal_bed, st.has_mesh ? "BED_MESH_PROFILE LOAD=default\n" : "", st.zsaved, x, y);
	} else {
		snprintf(s, sizeof s, "SET_IDLE_TIMEOUT TIMEOUT=1800\nM140 S%d\nG90\nSET_GCODE_OFFSET Z=0\nG28\nG1 Z5 F600",
			 cal_bed);
	}
	if (!gcode(T_CALPREP, "", s)) cal_phase = CAL_PREP;
}

/* it failed or was stopped elsewhere: end a probe, undo the heating and the timeout, lift, say why */
static void cal_abandon(const char *why)
{
	char s[200];
	cal_phase = CAL_INTRO;
	if (ready()) {
		snprintf(s, sizeof s, "%sSET_GCODE_OFFSET Z=%.3f\n%sSET_IDLE_TIMEOUT TIMEOUT=600%s", st.mp_active ? "ABORT\n" : "",
			 st.zsaved, cal_heated ? "M140 S0\n" : "", strchr(st.homed, 'z') ? "\nG91\nG1 Z10 F600\nG90" : "");
		gcode(T_QUIET, "", s);
	}
	say(1, "%s", why);
}

static void cal_cancel(void)
{
	char s[240];
	int n = 0;
	/* the probe is starting, or an ACCEPT is on its way: ABORT once it has answered */
	if (cal_phase == CAL_GO || cal_phase == CAL_WRITE || (cal_phase == CAL_AUTO && ms_acc_inflight)) {
		cal_cancel_wanted = 1;
		return;
	}
	cal_cancel_wanted = 0;
	if (cal_phase == CAL_DONE) {
		/* the new mesh is only in Klipper's memory (as profile "default"): a restart drops it */
		if (!post_async(T_CALEND, L("Mesh discarded, Klipper restarts", "Kartta hylätty, Klipper käynnistyy"),
				"/printer/restart"))
			cal_phase = CAL_END;
		return;
	}
	if (probe_kind() && st.mp_active) n += snprintf(s + n, sizeof s - n, "ABORT\n");
	n += snprintf(s + n, sizeof s - n, "SET_GCODE_OFFSET Z=%.3f\n%sSET_IDLE_TIMEOUT TIMEOUT=600", st.zsaved,
		      cal_heated ? "M140 S0\n" : "");
	if (strchr(st.homed, 'z')) snprintf(s + n, sizeof s - n, "\nG91\nG1 Z10 F600\nG90");
	if (!gcode(T_CALEND, L("Calibration cancelled", "Kalibrointi peruttu"), s)) cal_phase = CAL_END;
}

static void cal_save(void)
{
	char s[300], lab[64];
	if (zl_inflight) { /* after the height moves on their way */
		cal_commit = 1;
		return;
	}
	cal_commit = 0;
	if (cal_kind == SCR_ZTOP) {
		/* an ACCEPT that was not lowered would end the probe without a value and still run the rest */
		if (!ztop_savable()) return;
		snprintf(s, sizeof s, "ACCEPT\n%s%sSAVE_CONFIG", st.has_vars ? "SAVE_VARIABLE VARIABLE=z_offset VALUE=0\n" : "",
			 st.has_mesh ? "BED_MESH_PROFILE REMOVE=default\n" : "");
		if (!gcode(T_MSAVE, "", s)) cal_phase = CAL_END;
		return;
	}
	if (cal_kind == SCR_MESH && ms_single < 0) {
		/* the new mesh holds the paper heights themselves, so the Z offset starts again from 0 */
		if (!gcode(T_MSAVE, "", "SAVE_VARIABLE VARIABLE=z_offset VALUE=0\nSAVE_CONFIG")) cal_phase = CAL_END;
		return;
	}
	if (ms_single >= 0) {
		/* the change found at this point; the Z offset stays as it is */
		double nv = ms_old[ms_single] + z_shown(Z_OFFSET) - st.zsaved;
		for (int i = 0; i < 9; i++) {
			ms_target[i] = i == ms_single ? nv : ms_old[i];
			if (ms_target[i] >= MESH_START_Z - 0.01) { /* ACCEPT would refuse it */
				say(1, L("A point is at or above %.1f mm: measure all 9 instead", "Piste on %.1f mm:n tasalla tai yli: mittaa kaikki 9"),
				    MESH_START_Z);
				return;
			}
		}
		memset(ms_done, 0, sizeof ms_done);
		ms_k = ms_noprobe = 0;
		snprintf(s, sizeof s, "SET_GCODE_OFFSET Z=%.3f\nBED_MESH_CALIBRATE METHOD=manual", st.zsaved);
		if (!gcode(T_MSWRITE, "", s)) {
			cal_phase = CAL_WRITE;
			ms_writing = 1;
		}
		return;
	}
	double v = zfix(z_shown(Z_OFFSET));
	snprintf(s, sizeof s,
		 "SAVE_VARIABLE VARIABLE=z_offset VALUE=%.3f\nSET_GCODE_OFFSET Z=%.3f\n%sSET_IDLE_TIMEOUT TIMEOUT=600\n"
		 "G91\nG1 Z10 F600\nG90",
		 v, v, cal_heated ? "M140 S0\n" : "");
	snprintf(lab, sizeof lab, L("Z offset saved: %+.3f mm", "Z-korjaus tallennettu: %+.3f mm"), v);
	if (!gcode(T_CALEND, lab, s)) cal_phase = CAL_END;
}

static void ms_send_accept(void)
{
	cal_commit = 0;
	ms_idx = mesh_idx_here();
	ms_z = z_shown(Z_TESTZ);
	if (!gcode(T_ACCEPT, "", "ACCEPT")) ms_acc_inflight = 1;
}

static void ms_accept_done(int ok, const char *msg)
{
	ms_acc_inflight = 0;
	if (!ok) {
		if (cal_phase == CAL_AUTO)
			cal_abandon(msg);
		else
			say(1, "%s", msg);
		return;
	}
	ms_done[ms_idx] = 1;
	ms_vals[ms_idx] = ms_z;
	if (++ms_k >= 9) { /* Klipper has made the mesh (profile "default", not saved yet) */
		cal_phase = CAL_DONE;
		ms_verify = 0;
		gcode(T_QUIET, "", "G91\nG1 Z10 F600\nG90");
	}
	if (cal_cancel_wanted) cal_cancel(); /* after the last point that drops the new mesh */
}

static void cal_write_done(int ok, const char *msg)
{
	if (cal_phase != CAL_WRITE) return;
	if (!ok) {
		cal_abandon(msg);
		return;
	}
	cal_phase = CAL_AUTO;
	st.mp_active = 1; /* the command answered: the probe runs, even before the next status says so */
	ms_noprobe = 0;
	if (cal_cancel_wanted) cal_cancel();
}

static void cal_prep_done(int ok, const char *msg)
{
	if (cal_phase != CAL_PREP) return;
	if (!ok) {
		cal_abandon(msg);
		return;
	}
	cal_phase = CAL_HEAT;
}

static void cal_go_done(int ok, const char *msg)
{
	if (cal_phase != CAL_GO) return;
	if (!ok) {
		cal_abandon(msg);
		return;
	}
	cal_phase = CAL_ADJ;
	if (probe_kind() && ms_single < 0) st.mp_active = 1; /* as above, so that a Cancel sends ABORT */
	ms_noprobe = 0;
	if (cal_cancel_wanted) cal_cancel();
}

/* after each status poll */
static void cal_poll(void)
{
	if (zl_inflight && now_ms() - zl_tap_ms > 15000) zl_inflight = 0; /* a lost request */
	if (!cal_running() || cal_phase == CAL_END) return;
	if (!ready()) {
		cal_phase = CAL_INTRO;
		say(1, "%s", L("Calibration stopped: Klipper is not ready", "Kalibrointi keskeytyi: Klipper ei ole valmis"));
		return;
	}
	if (cal_phase == CAL_HEAT && (cal_bed <= 0 || st.bed >= cal_bed - 1)) {
		if (!gcode(T_CALGO, "", paper_mode()           ? "G1 Z0 F300"
					: cal_kind == SCR_ZTOP ? "Z_ENDSTOP_CALIBRATE"
							       : "BED_MESH_CALIBRATE METHOD=manual"))
			cal_phase = CAL_GO;
	}
	if (cal_phase == CAL_ADJ && cal_commit && !zl_inflight && !ms_acc_inflight) {
		if (paper_mode() || cal_kind == SCR_ZTOP)
			cal_save();
		else
			ms_send_accept();
	}
	int probing = probe_kind() && ((cal_phase == CAL_ADJ && ms_single < 0) || cal_phase == CAL_AUTO);
	if (probing && !cal_commit && !cal_cancel_wanted && !zl_inflight && !ms_acc_inflight) {
		if (!st.mp_active) {
			/* the probe ended without us: ABORT in Fluidd, or an ACCEPT Klipper refused */
			if (++ms_noprobe >= 3)
				cal_abandon(cal_kind == SCR_ZTOP
						    ? L("The measurement was stopped outside this screen", "Mittaus keskeytettiin muualta")
						    : L("The bed mesh was stopped outside this screen", "Korkeuskartta keskeytettiin muualta"));
			return;
		}
		ms_noprobe = 0;
		if (cal_kind == SCR_ZTOP) return; /* nothing to enter for the user */
		int i = mesh_idx_here();
		if (ms_done[i]) return; /* this answer is from before the last ACCEPT */
		if (cal_phase == CAL_AUTO) {
			char s[64];
			snprintf(s, sizeof s, "TESTZ Z=%+.6f\nACCEPT", ms_target[i] - st.mp_z);
			ms_idx = i;
			ms_z = ms_target[i];
			if (!gcode(T_ACCEPT, "", s)) ms_acc_inflight = 1;
		} else if (ms_have_old && !ms_pre[i]) {
			/* start 0.1 mm above where the saved mesh and Z offset put the paper, not at horizontal_move_z */
			double d = ms_old[i] + st.zsaved + 0.1 - st.mp_z;
			ms_pre[i] = 1;
			if (d < -0.005) z_nudge(Z_TESTZ, d);
		}
	}
	if (cal_phase == CAL_DONE && ms_single >= 0) {
		/* save only if Klipper's new profile holds exactly the heights entered */
		int same = st.has_mesh;
		for (int i = 0; i < 9 && same; i++) {
			double d = st.mesh[i] - ms_vals[i];
			same = d < 0.0015 && d > -0.0015;
		}
		if (same) {
			if (!gcode(T_MSAVE, "", "SAVE_CONFIG")) cal_phase = CAL_END;
		} else if (++ms_verify >= 3) {
			cal_phase = CAL_INTRO;
			post_async(T_QUIET, "", "/printer/restart"); /* drops the unsaved profile */
			say(1, "%s", L("The new mesh did not match: nothing saved, Klipper restarts",
				       "Uusi kartta ei täsmännyt: mitään ei tallennettu, Klipper käynnistyy"));
		}
	}
}
