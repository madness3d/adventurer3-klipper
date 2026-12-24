/* SPDX-License-Identifier: AGPL-3.0-only */
/* host preview: render ffui screens in given states to raw RGB565 files (upright); run by preview.py */
#define main ffui_main
#include "ffui.c"
#undef main

static char outdir[200];
static void dump(const char *name)
{
	char p[300];
	snprintf(p, sizeof p, "%s/%s_%s_%s.raw", outdir, name, theme ? "light" : "dark", lang ? "fi" : "en");
	FILE *f = fopen(p, "wb");
	fwrite(bb, 2, W * H, f);
	fclose(f);
}

static void addf(const char *name, double mod, double est, double g, double mm, const char *mat, int te, int tb, double lh, double h)
{
	gfile_t *f = &files[nfiles++];
	memset(f, 0, sizeof *f);
	snprintf(f->name, sizeof f->name, "%s", name);
	f->modified = mod; f->est = est; f->fil_g = g; f->fil_mm = mm; f->layer_h = lh; f->height = h;
	snprintf(f->mat, sizeof f->mat, "%s", mat); f->t_ext = te; f->t_bed = tb;
	if (est > 0) snprintf(f->slicer, sizeof f->slicer, "OrcaSlicer 2.3.1");
}

static const double MESH[9] = { -0.12, 0.03, -0.05, -0.08, 0.0, -0.02, -0.10, 0.04, -0.06 }; /* made up */

static void base(void)
{
	noz_rating = 265; preset[0][0] = 220; preset[1][0] = 250;
	memset(&st, 0, sizeof st);
	st.link = 1; ever_linked = 1;
	strcpy(st.klippy, "ready"); strcpy(st.job, "standby");
	st.ext = 24; st.bed = 23; st.led = 0;
	strcpy(st.homed, "xyz"); st.pos[0] = 79; st.pos[1] = 79; st.pos[2] = 10;
	st.has_vars = 1; st.zsaved = 0; st.zoff = 0; st.z_set = 1; st.z_top = 150.50;
	st.has_mesh = 1; memcpy(st.mesh, MESH, sizeof MESH);
	st.fan = 0; st.spd = 1; st.fan_min = 0.5; st.mcu_t = 43.2; jt_sel = -1; fs_want[0] = fs_want[1] = -1;
	want[0] = want[1] = -1; f_state = F_IDLE; f_mat = 0; edit_p = -1; toast[0] = 0; armed_id = B_NONE;
	pressed_id = B_NONE; step_idx = 1;
	nfiles = 0; files_state = 1; p_page = 0; p_det_open = 0; p_dismiss = 0;
	addf("cube_20mm_PLA_0.2mm_15m.gcode", 9, 912, 6.1, 2034, "PLA", 220, 50, 0.2, 20);
	addf("first_layer_test_PLA_0.2mm_6m.gcode", 8, 372, 2.4, 802, "PLA", 220, 50, 0.2, 0.4);
	addf("box_lid_PETG_0.2mm_2h11m.gcode", 7, 7860, 31.8, 10420, "PETG", 250, 70, 0.2, 18.4);
	addf("drawer_PLA_0.2mm_7h9m.gcode", 6, 25740, 40.2, 13480, "PLA", 200, 50, 0.2, 43);
	addf("hook.gcode", 5, -1, -1, -1, "", 0, 0, -1, -1);
	addf("Benchy_PLA_0.2mm_1h24m.gcode", 4, 5040, 12.6, 4210, "PLA", 220, 50, 0.2, 48);
	cal_phase = CAL_INTRO; cal_kind = SCR_ZCAL; cal_commit = 0; zl_inflight = 0;
	ms_k = 0; ms_acc_inflight = 0; memset(ms_done, 0, sizeof ms_done);
	ms_single = -1; ms_writing = 0; ms_have_old = 1; memcpy(ms_old, MESH, sizeof MESH);
}

static void printing_state(void)
{
	strcpy(st.job, "printing"); strcpy(st.fname, "Benchy_PLA_0.2mm_1h24m.gcode");
	st.progress = 0.42; st.pdur = 1980; st.fused = 1720; st.layer = 98; st.layers = 240;
	st.ext = 219.6; st.ext_t = 220; st.bed = 50.1; st.bed_t = 50; st.pos[2] = 19.8; st.busy = 1; st.fan = 1;
}

static void shot(const char *name, int scr)
{
	screen = scr;
	render();
	dump(name);
}

static void not_measured(void)
{
	st.z_set = 0; st.z_top = 148; st.has_mesh = 0;
}

static void ztop_running(int phase)
{
	cal_kind = SCR_ZTOP; cal_phase = phase; cal_bed = 50; cal_heated = 1; st.bed = 50; st.bed_t = 50;
}

/* the screens added for the nozzle height and its rating, and the plain tab screens */
static void more_shots(void)
{
	base(); not_measured(); shot("e3_cal_menu_unmeasured", SCR_CAL);
	base(); st.has_mesh = 0; shot("e4_cal_menu_no_mesh", SCR_CAL);
	base(); not_measured(); shot("i1_ztop_intro_unmeasured", SCR_ZTOP);
	base(); shot("i2_ztop_intro_measured", SCR_ZTOP);
	base(); ztop_running(CAL_HEAT); st.bed = 41; shot("i3_ztop_prep", SCR_ZTOP);
	base(); ztop_running(CAL_ADJ); st.mp_active = 1; st.mp_z = -3.3; pressed_id = B_ZS3; shot("i4_ztop_adjust", SCR_ZTOP);
	base(); ztop_running(CAL_ADJ); st.mp_active = 1; st.mp_z = 5; shot("i5_ztop_adjust_start", SCR_ZTOP);
	base(); choose_rating(240); shot("h4_more_240", SCR_MORE);
	base(); st.ext = 186; st.ext_t = 220; st.bed = 50; st.bed_t = 50; shot("j1_heat", SCR_HEAT);
	base(); shot("j2_filament", SCR_FIL);
	base(); shot("j3_move", SCR_MOVE);
	base(); st.pos[2] = st.z_top; say(0, "%s", L("Already at the top", "Jo ylhäällä")); shot("j4_move_top", SCR_MOVE);
	base(); choose_rating(240); st.ext = 205; st.ext_t = 245; st.bed = 70; st.bed_t = 70; shot("j5_heat_over", SCR_HEAT);
}

int main(int argc, char **argv)
{
	snprintf(outdir, sizeof outdir, "%s", argc > 1 ? argv[1] : ".");
	for (int th = 0; th < 2; th++)
		for (int lg = 0; lg < 2; lg++) {
			theme = th; T = th ? &th_light : &th_dark; lang = lg;
			snprintf(web_label, sizeof web_label, "http://klipper.local");
			/* home */
			base(); shot("a1_home", SCR_HOME);
			base(); printing_state(); shot("a2_home_printing", SCR_HOME);
			/* print */
			base(); shot("b1_print_list", SCR_PRINT);
			base(); p_page = 1; shot("b2_print_list_p2", SCR_PRINT);
			base(); p_det = files[2]; p_det_open = 1; shot("b3_print_detail", SCR_PRINT);
			base(); p_det = files[4]; p_det_open = 1; shot("b4_print_detail_bare", SCR_PRINT);
			base(); nfiles = 0; shot("b5_print_empty", SCR_PRINT);
			base(); printing_state(); shot("c1_printing", SCR_PRINT);
			base(); printing_state(); st.zoff = 0.03; pressed_id = B_PZ_UP; shot("c2_printing_zunsaved", SCR_PRINT);
			base(); printing_state(); strcpy(st.job, "paused"); armed_id = B_CANCEL_PRINT; shot("c3_paused_cancel", SCR_PRINT);
			base(); printing_state(); st.layers = 0; st.progress = 0.03; st.pdur = 40; shot("c4_printing_start", SCR_PRINT);
			base(); printing_state(); jt_sel = JT_NOZ; want[0] = 225; pressed_id = B_ADJ_UP; shot("c5_tile_nozzle", SCR_PRINT);
			base(); printing_state(); st.layer = 1; st.progress = 0.04; st.fan = 0.5; jt_sel = JT_FAN; shot("c6_tile_fan_min", SCR_PRINT);
			base(); printing_state(); st.spd = 0.8; jt_sel = JT_SPD; shot("c7_tile_speed", SCR_PRINT);
			base(); printing_state(); strcpy(st.job, "complete"); st.pdur = 4710; st.fused = 4180; st.zoff = 0.03;
			shot("d1_done_zunsaved", SCR_PRINT);
			base(); printing_state(); strcpy(st.job, "error");
			strcpy(st.pmsg, "Move out of range: 160.000 79.000 0.200 [12.000]"); shot("d2_done_error", SCR_PRINT);
			/* calibrate */
			base(); shot("e1_cal_menu", SCR_CAL);
			base(); printing_state(); shot("e2_cal_menu_printing", SCR_CAL);
			base(); shot("f1_zcal_intro", SCR_ZCAL);
			base(); cal_kind = SCR_ZCAL; cal_phase = CAL_HEAT; cal_bed = 50; cal_heated = 1; st.bed = 41; st.bed_t = 50;
			shot("f2_zcal_prep", SCR_ZCAL);
			base(); cal_kind = SCR_ZCAL; cal_phase = CAL_ADJ; cal_bed = 50; st.bed = 50; st.bed_t = 50; st.zoff = 0.03;
			st.pos[2] = 0.03; pressed_id = B_ZS1; shot("f3_zcal_adjust", SCR_ZCAL);
			base(); shot("g1_mesh_intro", SCR_MESH);
			base(); cal_kind = SCR_MESH; cal_phase = CAL_ADJ; st.bed = 50; st.bed_t = 50; st.mp_active = 1; st.mp_z = 0.27;
			ms_k = 3; ms_done[0] = ms_done[1] = ms_done[2] = 1; ms_vals[0] = 0.25; ms_vals[1] = 0.50; ms_vals[2] = 0.40;
			st.pos[0] = 149; st.pos[1] = 79; shot("g2_mesh_probe", SCR_MESH);
			base(); cal_kind = SCR_MESH; cal_phase = CAL_DONE; ms_k = 9; ms_old_range = 0.16;
			for (int i = 0; i < 9; i++) { ms_done[i] = 1; ms_vals[i] = MESH[i] + 0.01 * (i % 3); }
			shot("g3_mesh_done", SCR_MESH);
			base(); cal_kind = SCR_MESH; ms_single = 0; cal_phase = CAL_ADJ; st.bed = 50; st.bed_t = 50; st.zoff = 0.02;
			pressed_id = B_ZS2; shot("g4_single_adjust", SCR_MESH);
			base(); cal_kind = SCR_MESH; ms_single = 0; cal_phase = CAL_AUTO; ms_writing = 1; ms_k = 4; st.mp_active = 1;
			shot("g5_single_saving", SCR_MESH);
			base(); pressed_id = B_MP6; shot("g6_mesh_intro_tap", SCR_MESH);
			base(); strcpy(st.endstop[0], "open"); strcpy(st.endstop[1], "TRIGGERED"); strcpy(st.endstop[2], "open"); shot("h1_more", SCR_MORE);
			base(); st.mcu_t = 74.6; shot("h2_more_warm", SCR_MORE);
			base(); strcpy(st.klippy, "shutdown"); strcpy(st.message, "MCU 'mcu' shutdown: ADC out of range\nThis generally occurs when a heater temperature exceeds its configured min_temp or max_temp."); shot("h3_more_shutdown", SCR_MORE);
			more_shots();
		}
	return 0;
}
