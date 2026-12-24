/* SPDX-License-Identifier: AGPL-3.0-only */
/* Calibration screens. Included by ffui.c (one translation unit); not compiled alone. */

/* ----------------------------------------------------------- Calibrate -- */

/* 3x3 heights as seen from the front of the printer: the back row (Y max) on top. Coloured by the
   height against the centre point: lower blue, higher orange. f: values in mm, NULL for none.
   bid: the first of 9 buttons on the cells, -1 for none. */
static void mesh_map(int x, int y, int cw, int ch, int gap, const double *m, const font_t *f, int bid)
{
	double c = m[4], span = mesh_range(m);
	if (span < 0.05) span = 0.05;
	for (int row = 0; row < 3; row++)
		for (int col = 0; col < 3; col++) {
			int i = row * 3 + col;
			double v = m[i] - c;
			int pct = clampi((int)((v < 0 ? -v : v) / span * 75 + 0.5), 0, 75);
			int cx = x + col * (cw + gap), cy = y + (2 - row) * (ch + gap);
			rgb_t k = mixc(T->chip, v < 0 ? K_COOL : K_HEAT, pct);
			if (bid >= 0) {
				int en = idle_ready() && !cal_running();
				add(cx, cy, cw, ch, bid + i, en);
				if (down(bid + i)) k = tint(k);
				rr_box(cx, cy, cw, ch, 6, c16(k), c16(en ? mixc(k, T->ink, 25) : k), 1);
			} else {
				rr(cx, cy, cw, ch, 6, c16(k));
			}
			if (f) {
				char s[16];
				snprintf(s, sizeof s, v > -0.005 && v < 0.005 ? "0" : "%+.2f", v);
				text_mm(f, cx + cw / 2, cy + ch / 2, s, INK);
			}
		}
}

/* the points of the mesh being measured: done, the current one, still to do */
static void probe_grid(int x, int y, int cs, int gap)
{
	int cur = -1;
	if (st.mp_active && !ms_acc_inflight) {
		int col = clampi((int)((st.pos[0] - MESH_MIN) / MESH_STEP + 0.5), 0, 2);
		int row = clampi((int)((st.pos[1] - MESH_MIN) / MESH_STEP + 0.5), 0, 2);
		cur = row * 3 + col;
	}
	for (int row = 0; row < 3; row++)
		for (int col = 0; col < 3; col++) {
			int i = row * 3 + col, cx = x + col * (cs + gap), cy = y + (2 - row) * (cs + gap);
			if (i == cur) {
				rr(cx, cy, cs, cs, 7, c16(K_CAL));
				circle(cx + cs / 2, cy + cs / 2, 4, WHITE);
			} else if (ms_done[i]) {
				char s[16];
				rr(cx, cy, cs, cs, 7, c16(mixc(T->chip, K_GREEN, 30)));
				snprintf(s, sizeof s, "%.2f", ms_vals[i]);
				text_mm(&f_m10, cx + cs / 2, cy + cs / 2, s, INK);
			} else {
				rr_box(cx, cy, cs, cs, 7, c16(T->chip), c16(T->border), 1);
			}
		}
}

static void cal_header(const char *title, int ic)
{
	/* while it runs, only its own buttons leave it */
	if (cal_running())
		sub_header(title, ic, K_CAL);
	else
		sub_header_back(title, K_CAL);
}

/* a set of nozzle up / down buttons; one step per button, in rows of cols */
typedef struct {
	int n, cols, x, w, h, pitch_x, pitch_y;
	int side;              /* the number beside the icon; else below it, with the two notes under the row */
	const double *delta;
	const char *const *label;
	const int *icon;
} steps_t;

static const char *const zs_label[4] = { "0.1", "0.01", "0.01", "0.1" };
static const int zs_icon[4] = { IC_CHEVRONS_UP_16, IC_CHEVRON_UP_16, IC_CHEVRON_DOWN_16, IC_CHEVRONS_DOWN_16 };
static const steps_t paper_steps = { 4, 4, 8, 53, 56, 57, 0, 0, zs_delta, zs_label, zs_icon };
static const char *const zt_label[6] = { "+1", "+0.1", "+0.01", "-1", "-0.1", "-0.01" };
static const int zt_icon[6] = { IC_CHEVRONS_UP_16,   IC_CHEVRONS_UP_16,   IC_CHEVRON_UP_16,
				IC_CHEVRONS_DOWN_16, IC_CHEVRONS_DOWN_16, IC_CHEVRON_DOWN_16 };
static const steps_t top_steps = { 6, 3, 8, 72, 44, 76, 48, 1, zt_delta, zt_label, zt_icon };

static void cal_steps(int y, int mode, const steps_t *t)
{
	int run = cal_phase == CAL_ADJ && !cal_commit && !ms_acc_inflight && (mode == Z_OFFSET || st.mp_active);
	for (int i = 0; i < t->n; i++) {
		int x = t->x + i % t->cols * t->pitch_x, by = y + i / t->cols * t->pitch_y;
		int en = run && z_can(mode, t->delta[i]);
		add(x, by, t->w, t->h, B_ZS0 + i, en);
		card(x, by, t->w, t->h, 12, down(B_ZS0 + i));
		if (t->side) {
			icon_text(t->icon[i], &f_b13, x + t->w / 2, by + t->h / 2 + 5, by + t->h / 2, t->label[i],
				  en ? c16(K_CAL) : DIM, en ? INK : DIM);
		} else {
			icon(t->icon[i], x + t->w / 2, by + 21, en ? c16(K_CAL) : DIM);
			text_c(&f_b13, x + t->w / 2, by + 45, t->label[i], en ? INK : DIM);
		}
	}
	if (!t->side) {
		text_c(&f_m10, 63, y + 72, L("Up · looser", "Ylös · löysempi"), MUTED);
		text_c(&f_m10, 177, y + 72, L("Down · tighter", "Alas · tiukempi"), MUTED);
	}
}

static void start_btn(int en)
{
	solid_btn(8, 214, 224, 44, B_CAL_START, en, K_CAL, IC_PLAY_16, L("Start", "Aloita"));
}

static void check_row(int y, int state, const char *s, const char *right)
{
	/* state: 0 to do, 1 now, 2 done */
	if (state == 2) {
		icon(IC_CIRCLE_CHECK_18, 28, y - 5, c16(K_GREEN));
	} else if (state == 1) {
		circle(28, y - 5, 8, c16(K_CAL));
		circle(28, y - 5, 5, c16(T->card));
		circle(28, y - 5, 3, c16(K_CAL));
	} else {
		rr_box(20, y - 13, 16, 16, 8, c16(T->card), c16(T->border), 2);
	}
	text(&f_s12, 44, y, s, state ? INK : MUTED);
	if (right) text_r(&f_s12, 222, y, right, c16(state == 1 ? K_CAL : T->muted));
}

/* homing, heating, first move */
static void cal_prep_view(void)
{
	char b[32];
	int heat_done = cal_bed <= 0 || st.bed >= cal_bed - 1;
	int s0 = cal_phase == CAL_PREP ? 1 : 2;
	int s1 = cal_phase >= CAL_GO || heat_done ? 2 : 1; /* heats while homing */
	int s2 = cal_phase == CAL_GO ? 1 : cal_phase > CAL_GO ? 2 : 0;
	card(8, 40, 224, 146, 14, 0);
	text(&f_b14, 18, 62, L("Getting ready", "Valmistellaan"), INK);
	check_row(96, s0,
		  cal_kind == SCR_ZCAL || cal_kind == SCR_ZTOP ? L("Home, go to the centre", "Kotiutus ja keskelle")
		  : ms_single >= 0     ? L("Home, go to the point", "Kotiutus ja pisteeseen")
				       : L("Home", "Kotiutus"),
		  NULL);
	if (cal_bed > 0)
		snprintf(b, sizeof b, "%.0f° / %d°", st.bed, cal_bed);
	else
		snprintf(b, sizeof b, "%s", L("off", "pois"));
	check_row(130, s1, L("Heat the bed", "Alusta lämpenee"), b);
	check_row(164, s2,
		  cal_kind == SCR_ZTOP   ? L("Start 5 mm up", "Aloitus 5 mm:n korkeudelta")
		  : cal_kind == SCR_ZCAL ? L("Nozzle down to Z 0", "Suutin alas Z 0:aan")
		  : ms_single >= 0     ? L("Nozzle down to the point", "Suutin alas pisteeseen")
				       : L("To the first point", "Ensimmäiseen pisteeseen"),
		  NULL);
	text_wrap(&f_m11, 18, 210, 204, 16, 2, L("Keep hands off the bed while it moves.", "Pidä kädet poissa alustalta, kun se liikkuu."),
		  MUTED);
	stop_btn(8, 262, 224, 48, B_CAL_CANCEL, cal_phase != CAL_END && !cal_cancel_wanted, L("Cancel", "Peru"));
}

/* greys out a card that cannot be opened yet (its border stays) */
static void dim_card(int x, int y, int w, int h)
{
	for (int j = y + 2; j < y + h - 2; j++)
		for (int i = x + 2; i < x + w - 2; i++) bb[j * W + i] = blend(bb[j * W + i], c16(T->card), 150);
}

/* a card of the Calibrate menu: icon and two lines; iy is the icon's centre. The text starts at CARD_TX,
   far enough left for "Suutinkorkeus" and the height beside it */
#define CARD_TX 52
static void cal_card(int y, int h, int iy, int id, int en, int ic, const char *title, const char *sub)
{
	add(8, y, 224, h, id, en);
	card(8, y, 224, h, 14, down(id));
	circle(CARD_TX - 22, iy, 15, c16(K_CAL));
	icon(ic, CARD_TX - 22, iy, WHITE);
	text(&f_b14, CARD_TX, iy - 3, title, INK);
	text(&f_m10, CARD_TX, iy + 14, sub, MUTED);
}

static void draw_cal(void)
{
	char v[96];
	int r = idle_ready(), top = st.z_set; /* the other two need the nozzle height */
	sub_header(L("Calibrate", "Kalibroi"), IC_CROSSHAIR_13, K_CAL);

	cal_card(40, 52, 66, B_CAL_TOP, 1, IC_MOVE_VERTICAL_13, L("Nozzle height", "Suutinkorkeus"),
		 L("First, and after a new plate", "Ensin ja uuden alustan jälkeen"));
	if (!st.z_set) {
		text_r(&f_m10, 224, 63, L("measure first", "mittaa ensin"), c16(K_LIGHT));
	} else {
		if (st.z_top > 0)
			snprintf(v, sizeof v, "%.2f", st.z_top);
		else
			snprintf(v, sizeof v, "–");
		text_r(&f_m10, 224, 63, "mm", MUTED);
		text_r(&f_s12, 224 - text_w(&f_m10, "mm") - 3, 63, v, INK);
	}
	icon(IC_CHEVRON_RIGHT_16, 220, 76, MUTED);

	cal_card(98, 92, 126, B_CAL_MESH, top, IC_GRID_3X3_18, L("Bed mesh", "Korkeuskartta"),
		 L("9 points with paper", "9 pistettä paperilla"));
	if (st.has_mesh) {
		text(&f_m10, CARD_TX, 162, L("Range", "Vaihteluväli"), MUTED);
		snprintf(v, sizeof v, "%.2f mm", mesh_range(st.mesh));
		text(&f_b14, CARD_TX, 180, v, INK);
		mesh_map(158, 111, 20, 20, 3, st.mesh, NULL, -1);
	} else {
		text(&f_m10, CARD_TX, 180, L("Not measured yet", "Ei vielä mitattu"), MUTED);
		icon(IC_CHEVRON_RIGHT_16, 220, 144, MUTED);
	}

	cal_card(196, 48, 220, B_CAL_Z, top, IC_MOVE_VERTICAL_18, L("Z offset", "Z-korjaus"),
		 L("Paper test at the centre", "Paperitesti keskellä"));
	if (st.has_vars)
		snprintf(v, sizeof v, "%+.3f", zfix(st.zsaved));
	else
		snprintf(v, sizeof v, "–");
	text_r(&f_b13, 204, 218, v, INK);
	text_r(&f_m10, 204, 234, "mm", MUTED);
	icon(IC_CHEVRON_RIGHT_16, 220, 220, MUTED);

	if (!top) {
		dim_card(8, 98, 224, 92);
		dim_card(8, 196, 224, 48);
	}

	if (r)
		snprintf(v, sizeof v, L("All with paper · bed %d° · nozzle cold", "Paperilla · alusta %d° · suutin kylmä"), bed_for_cal());
	else
		snprintf(v, sizeof v, "%s", ready() ? L("Not while printing", "Ei tulostuksen aikana") : L("Klipper is not ready", "Klipper ei ole valmis"));
	text_c(fit(v, 220, &f_m11, &f_m10), 120, 257, v, r ? MUTED : c16(K_LIGHT));
	tabbar(-1);
}

/* before the start: the value now, what will happen, and Start. warn replaces the bed line; note is above it */
static void cal_intro(const char *key, const char *val, uint16_t vc, const char *body, const char *note, const char *warn,
		      int can_start)
{
	char v[64];
	card(8, 40, 224, 166, 14, 0);
	row(62, key, val, vc);
	fill(18, 74, 204, 1, c16(T->border));
	text_wrap(&f_m11, 18, 92 + (note ? 0 : 2), 204, note ? 14 : 15, 6, body, MUTED);
	if (note) text(&f_m10, 18, 183, note, MUTED);
	if (warn) {
		text(&f_m10, 18, 196, warn, c16(K_LIGHT));
	} else {
		snprintf(v, sizeof v, L("Bed %d° · nozzle cold", "Alusta %d° · suutin kylmä"), bed_for_cal());
		text(&f_m10, 18, 196, v, MUTED);
	}
	start_btn(can_start);
	tabbar(-1);
}

/* the height being set, large, and what the paper should do */
static void paper_card(int h, const char *label, const char *right, const char *value)
{
	card(8, 40, 224, h, 14, 0);
	text(&f_m11, 18, 60, label, MUTED);
	if (right) text_r(&f_m11, 222, 60, right, MUTED);
	int x = 18 + text(&f_b28, 18, 98, value, INK) + 6;
	text(&f_b14, x, 98, "mm", MUTED);
	text_wrap(&f_m11, 18, h + 16, 204, 15, 2, /* from the card's foot: h differs */
		  L("Move paper under the nozzle: it should drag slightly.", "Liikuta paperia suuttimen alla: sen pitää juuri ja juuri tarttua."),
		  MUTED);
}

/* Cancel and Save under the step buttons */
static void cancel_save(int can_cancel, int can_save)
{
	stop_btn(8, 262, 108, 48, B_CAL_CANCEL, can_cancel, L("Cancel", "Peru"));
	solid_btn(124, 262, 108, 48, B_CAL_SAVE, can_save, K_CAL, IC_CHECK_11, cal_commit ? "…" : L("Save", "Tallenna"));
}

static void draw_ztop(void)
{
	char v[32];
	int run = cal_running() && cal_kind == SCR_ZTOP;
	cal_header(L("Nozzle height", "Suutinkorkeus"), IC_MOVE_VERTICAL_13);
	if (!run) {
		if (st.z_set)
			snprintf(v, sizeof v, st.z_top > 0 ? "%.2f mm" : "–", st.z_top);
		else
			snprintf(v, sizeof v, "%s", L("not yet", "ei vielä"));
		cal_intro(L("Measured", "Mitattu"), v, st.z_set ? INK : c16(K_LIGHT),
			  L("The nozzle stops well above the bed centre. Bring it down until a sheet of paper drags slightly, then "
			    "save. Do this again if you change the build plate.",
			    "Suutin pysähtyy selvästi alustan keskikohdan yläpuolelle. Laske sitä, kunnes paperi juuri ja juuri "
			    "tarttuu, ja tallenna. Tee tämä uudelleen, jos vaihdat tulostusalustan."),
			  st.has_mesh ? L("Saving also clears the bed mesh.", "Tallennus tyhjentää myös korkeuskartan.") : NULL, NULL,
			  idle_ready() && !cal_running());
		return;
	}
	if (cal_phase <= CAL_GO) {
		cal_prep_view();
		return;
	}
	snprintf(v, sizeof v, "%+.2f", zfix(z_shown(Z_TOP)));
	paper_card(102, L("Nozzle Z", "Suuttimen Z"), NULL, v);
	cal_steps(150, Z_TOP, &top_steps);
	int en = cal_phase == CAL_ADJ && !cal_commit;
	cancel_save(en, en && ztop_savable());
}

static void draw_zcal(void)
{
	char v[64], saved[32];
	int run = cal_running() && cal_kind == SCR_ZCAL;
	cal_header(L("Z offset", "Z-korjaus"), IC_MOVE_VERTICAL_13);
	if (!run) {
		if (st.has_vars)
			snprintf(v, sizeof v, "%+.3f mm", zfix(st.zsaved));
		else
			snprintf(v, sizeof v, "–");
		cal_intro(L("Saved offset", "Tallennettu korjaus"), v, INK,
			  L("The nozzle goes to the bed centre at Z 0. Move a sheet of paper under it and adjust until the paper "
			    "drags slightly, then save. Prints start with the saved offset.",
			    "Suutin menee alustan keskelle korkeuteen Z 0. Liikuta paperia sen alla ja säädä, kunnes paperi juuri ja "
			    "juuri tarttuu, ja tallenna. Tulosteet alkavat tallennetulla korjauksella."),
			  NULL, st.has_vars ? NULL : L("Needs [save_variables] in printer.cfg", "Vaatii [save_variables] printer.cfg:hen"),
			  idle_ready() && st.has_vars && !cal_running());
		return;
	}
	if (cal_phase <= CAL_GO) {
		cal_prep_view();
		return;
	}
	snprintf(saved, sizeof saved, L("saved %+.3f", "tallennettu %+.3f"), zfix(st.zsaved));
	snprintf(v, sizeof v, "%+.3f", zfix(z_shown(Z_OFFSET)));
	paper_card(106, L("Z offset", "Z-korjaus"), saved, v);
	cal_steps(154, Z_OFFSET, &paper_steps);
	int en = cal_phase == CAL_ADJ && !cal_commit;
	cancel_save(en, en && st.has_vars);
}

/* the one point being checked, in a small 3x3 */
static void point_marker(int x, int y, int cs, int gap, int sel)
{
	for (int i = 0; i < 9; i++) {
		int cx = x + i % 3 * (cs + gap), cy = y + (2 - i / 3) * (cs + gap);
		if (i == sel)
			rr(cx, cy, cs, cs, 4, c16(K_CAL));
		else
			rr_box(cx, cy, cs, cs, 4, c16(T->chip), c16(T->border), 1);
	}
}

/* one point: the paper test there, then Klipper re-entering the 9 heights */
static void draw_mesh_single(void)
{
	char v[64];
	int i = ms_single;
	if (cal_phase == CAL_ADJ || (cal_phase == CAL_END && !ms_writing)) {
		double nv = ms_old[i] + z_shown(Z_OFFSET) - st.zsaved;
		card(8, 40, 224, 106, 14, 0);
		text(&f_b14, 18, 62, point_name(i), INK);
		point_marker(172, 50, 14, 4, i);
		text(&f_m11, 18, 82, L("Change here", "Muutos tässä"), MUTED);
		snprintf(v, sizeof v, "%+.3f", zfix(nv - ms_old[i]));
		int x = 18 + text(&f_b28, 18, 114, v, INK) + 6;
		text(&f_b14, x, 114, "mm", MUTED);
		snprintf(v, sizeof v, L("mesh value %+.3f → %+.3f", "kartan arvo %+.3f → %+.3f"), zfix(ms_old[i]), zfix(nv));
		text(&f_m10, 18, 134, v, MUTED);
		cal_steps(154, Z_OFFSET, &paper_steps);
		text_c(&f_m10, 120, 250, L("Paper under the nozzle should drag slightly.", "Paperin pitää juuri ja juuri tarttua suuttimeen."),
		       MUTED);
		int en = cal_phase == CAL_ADJ && !cal_commit;
		cancel_save(en, en);
		return;
	}
	/* saving: Klipper builds the mesh itself, so every point is entered again */
	int s0 = cal_phase <= CAL_AUTO ? 1 : 2;
	int s1 = cal_phase == CAL_DONE ? 1 : cal_phase == CAL_END ? 2 : 0;
	int s2 = cal_phase == CAL_END ? 1 : 0;
	card(8, 40, 224, 146, 14, 0);
	snprintf(v, sizeof v, L("Saving: %s", "Tallennetaan: %s"), point_name(i));
	text(fit(v, 204, &f_b14, &f_b13), 18, 62, v, INK);
	snprintf(v, sizeof v, "%d / 9", ms_k);
	check_row(96, s0, L("Enter the 9 points", "Syötä 9 pistettä"), v);
	check_row(130, s1, L("Check the new mesh", "Tarkista uusi kartta"), NULL);
	check_row(164, s2, L("Save, restart Klipper", "Tallenna, Klipper uudelleen"), NULL);
	text_wrap(&f_m11, 18, 210, 204, 16, 3,
		  L("Klipper builds the mesh itself, so the nozzle visits every point. The other 8 keep their values.",
		    "Klipper rakentaa kartan itse, joten suutin käy jokaisessa pisteessä. Muut 8 pysyvät ennallaan."),
		  MUTED);
	/* Cancel leaves the saved mesh as it was */
	stop_btn(8, 262, 224, 48, B_CAL_CANCEL, (cal_phase == CAL_WRITE || cal_phase == CAL_AUTO) && !cal_cancel_wanted,
		 L("Cancel", "Peru"));
}

static void draw_mesh(void)
{
	char v[64];
	int run = cal_running() && cal_kind == SCR_MESH;
	cal_header(L("Bed mesh", "Korkeuskartta"), IC_GRID_3X3_13);
	if (!run) {
		card(8, 40, 224, 172, 14, 0);
		text(&f_b13, 18, 60, L("Saved mesh", "Tallennettu kartta"), INK);
		if (st.has_mesh) {
			snprintf(v, sizeof v, L("range %.2f", "vaihtelu %.2f"), mesh_range(st.mesh));
			text_r(&f_m11, 222, 60, v, MUTED);
			mesh_map(18, 68, 64, 30, 6, st.mesh, &f_m11, B_MP0);
			text(&f_m10, 18, 186, L("mm from the centre · back edge on top", "mm keskikohdasta · takareuna ylhäällä"), DIM);
			text(fit(L("Tap a point to check only that one.", "Napauta pistettä, niin tarkistat vain sen."), 204, &f_m11, &f_m10),
			     18, 203, L("Tap a point to check only that one.", "Napauta pistettä, niin tarkistat vain sen."), MUTED);
		} else {
			text(&f_m11, 18, 100, L("None yet", "Ei vielä"), MUTED);
		}
		solid_btn(8, 218, 224, 42, B_CAL_START, idle_ready() && !cal_running(), K_CAL, IC_PLAY_16,
			  L("Measure all 9", "Mittaa kaikki 9"));
		tabbar(-1);
		return;
	}
	if (cal_phase <= CAL_GO) {
		cal_prep_view();
		return;
	}
	if (ms_single >= 0) {
		draw_mesh_single();
		return;
	}
	if (ms_k < 9) {
		/* measuring */
		card(8, 40, 224, 112, 14, 0);
		probe_grid(18, 48, 30, 4);
		snprintf(v, sizeof v, L("Point %d / 9", "Piste %d / 9"), ms_k + 1);
		text(&f_b14, 130, 66, v, INK);
		text(&f_m10, 130, 92, L("Nozzle Z, mm", "Suuttimen Z, mm"), MUTED);
		snprintf(v, sizeof v, "%.3f", zfix(z_shown(Z_TESTZ)));
		text(&f_b28, 130, 126, v, INK);
		text(&f_m10, 130, 144, L("back edge on top", "takareuna ylhäällä"), DIM);
		cal_steps(160, Z_TESTZ, &paper_steps);
		int busy = cal_phase != CAL_ADJ || ms_acc_inflight;
		int next = !busy && !cal_commit && st.mp_active && z_shown(Z_TESTZ) < MESH_START_Z - 0.001;
		stop_btn(8, 262, 96, 48, B_CAL_CANCEL, !busy && !cal_commit, L("Cancel", "Peru"));
		solid_btn(112, 262, 120, 48, B_MS_NEXT, next, K_CAL, IC_CHECK_11,
			  cal_commit || ms_acc_inflight ? "…" : ms_k == 8 ? L("Finish", "Valmis") : L("Next", "Seuraava"));
		return;
	}
	/* all 9 measured: save or throw away */
	card(8, 40, 224, 196, 14, 0);
	text(&f_b14, 18, 62, L("New mesh", "Uusi kartta"), INK);
	snprintf(v, sizeof v, L("range %.2f mm", "vaihtelu %.2f mm"), mesh_range(ms_vals));
	text_r(&f_m11, 222, 62, v, MUTED);
	mesh_map(18, 74, 64, 22, 6, ms_vals, &f_m10, -1);
	if (ms_old_range >= 0) {
		snprintf(v, sizeof v, L("Before: range %.2f mm", "Ennen: vaihtelu %.2f mm"), ms_old_range);
		text(&f_m10, 18, 168, v, MUTED);
	}
	text_wrap(&f_m11, 18, 190, 204, 15, 3,
		  L("Save restarts Klipper (about 10 s) and sets the Z offset to 0.",
		    "Tallennus käynnistää Klipperin uudelleen (noin 10 s) ja nollaa Z-korjauksen."),
		  MUTED);
	int en = cal_phase == CAL_DONE;
	stop_btn(8, 262, 108, 48, B_CAL_CANCEL, en, L("Discard", "Hylkää"));
	solid_btn(124, 262, 108, 48, B_CAL_SAVE, en, K_CAL, IC_CHECK_11, L("Save", "Tallenna"));
}
