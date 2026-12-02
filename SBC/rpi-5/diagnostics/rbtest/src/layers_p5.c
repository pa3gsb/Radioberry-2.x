/* radioberry-diag: laag 7 (fase 5a), het RX-pad.
 *
 * De digitale bus is in laag 6 al bewezen, dus wat hier misgaat zit in het
 * analoge deel: ingang, filter, PGA of ADC. De FPGA neemt 16384 ruwe samples
 * op (76,8 Msps, 12 bit, twee-complement) bij vier PGA-standen; de Pi rekent:
 *   - DC, ruis (RMS), min/max, clipping;
 *   - per ADC-bit of hij beweegt;
 *   - of de ruis meegroeit met de PGA-gain (-12, +12, +36, +48 dB);
 *   - een FFT met de sterkste stoorlijnen boven de ruisvloer.
 * Test zonder antenne (of met 50 ohm op de ingang).
 *
 * Referentie (goed board, 10CL025, open ingang, 2026-12-01):
 *   ruis -12 dB 1,20 LSB, +12 dB 1,34, +36 dB 5,4, +48 dB 22,8 (x19)
 *   DC -12 / +12 / +36 / +48 dB: -11,5 / -2,0 / -23,8 / -67,8 LSB
 *   stoorlijnen bij +48 dB: 1,931 MHz (20 dB), 89 kHz (16 dB), 7,725 MHz (15 dB)
 * De grenzen hieronder zijn daarop gebaseerd. */
#define REF_RMS_48     22.8       /* LSB rms bij +48 dB */
#include "layers.h"
#include "regs.h"

#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define NSAMP    16384
#define FS       76.8e6

int ad9866_write(unsigned addr, unsigned val);     /* uit layers_p3.c */
int ad9866_read(unsigned addr, unsigned *val);

struct rxstat {
	double mean, rms;
	int    min, max;
	unsigned clip;
	unsigned ones[12];
};

int rx_capture(int16_t *s)
{
	uint32_t v = 0;
	reg_write(0, REG_CAP_CTRL, 1);
	for (int i = 0; i < 100; i++) {
		hal_sleep_us(1000);
		reg_read(0, REG_CAP_CTRL, &v);
		if (v & 1)
			break;
	}
	if (!(v & 1))
		return -1;
	reg_write(0, REG_CAP_ADDR, 0);
	for (unsigned i = 0; i < NSAMP / 2; i++) {
		if (reg_read(0, REG_CAP_DATA, &v))
			return -1;
		int a = (int)(v & 0xFFF), b = (int)((v >> 16) & 0xFFF);
		s[2 * i]     = (int16_t)(a >= 2048 ? a - 4096 : a);
		s[2 * i + 1] = (int16_t)(b >= 2048 ? b - 4096 : b);
	}
	return 0;
}

static void stats(const int16_t *s, struct rxstat *st)
{
	double sum = 0, sq = 0;
	memset(st, 0, sizeof *st);
	st->min = 4096;
	st->max = -4096;
	for (int i = 0; i < NSAMP; i++) {
		sum += s[i];
		if (s[i] < st->min) st->min = s[i];
		if (s[i] > st->max) st->max = s[i];
		if (s[i] >= 2047 || s[i] <= -2048) st->clip++;
		unsigned u = (unsigned)s[i] & 0xFFF;
		for (int b = 0; b < 12; b++)
			st->ones[b] += (u >> b) & 1;
	}
	st->mean = sum / NSAMP;
	for (int i = 0; i < NSAMP; i++)
		sq += (s[i] - st->mean) * (s[i] - st->mean);
	st->rms = sqrt(sq / NSAMP);
}

/* Radix-2 FFT, in place */
void rx_fft(double complex *x, int n)
{
	for (int i = 1, j = 0; i < n; i++) {
		int bit = n >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			double complex t = x[i]; x[i] = x[j]; x[j] = t;
		}
	}
	for (int len = 2; len <= n; len <<= 1) {
		double complex w = cexp(-2.0 * M_PI * I / len);
		for (int i = 0; i < n; i += len) {
			double complex wk = 1.0;
			for (int k = 0; k < len / 2; k++) {
				double complex u = x[i + k], v = x[i + k + len / 2] * wk;
				x[i + k] = u + v;
				x[i + k + len / 2] = u - v;
				wk *= w;
			}
		}
	}
}

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

/* Zoekt de sterkste lijnen (in dB boven de mediaan van het spectrum). */
static double spurs(const int16_t *s, double mean, struct result *r, double *f_max)
{
	double worst = 0;
	double complex *x = malloc(sizeof *x * NSAMP);
	double *p = malloc(sizeof *p * (NSAMP / 2)), *sorted = malloc(sizeof *sorted * (NSAMP / 2));
	if (!x || !p || !sorted)
		goto out;
	for (int i = 0; i < NSAMP; i++) {
		double w = 0.5 - 0.5 * cos(2 * M_PI * i / (NSAMP - 1));   /* Hann */
		x[i] = (s[i] - mean) * w;
	}
	rx_fft(x, NSAMP);
	for (int k = 0; k < NSAMP / 2; k++) {
		p[k] = 10 * log10(creal(x[k]) * creal(x[k]) + cimag(x[k]) * cimag(x[k]) + 1e-12);
		sorted[k] = p[k];
	}
	qsort(sorted, NSAMP / 2, sizeof *sorted, cmp_double);
	double floor_db = sorted[NSAMP / 4];
	report_value(r, "fft_resolution", "%.2f kHz", FS / NSAMP / 1e3);

	/* De vijf hoogste lokale maxima, DC (bins 0..4) overgeslagen. */
	int used[NSAMP / 2];
	memset(used, 0, sizeof used);
	for (int n = 0; n < 5; n++) {
		int best = -1;
		for (int k = 5; k < NSAMP / 2 - 1; k++)
			if (!used[k] && p[k] >= p[k - 1] && p[k] >= p[k + 1] && (best < 0 || p[k] > p[best]))
				best = k;
		if (best < 0 || p[best] - floor_db < 15)
			break;
		for (int k = best - 4; k <= best + 4; k++)
			if (k >= 0 && k < NSAMP / 2)
				used[k] = 1;
		char key[16];
		snprintf(key, sizeof key, "line%d", n + 1);
		report_value(r, key, "%.4f MHz, %.1f dB above the floor", best * FS / NSAMP / 1e6, p[best] - floor_db);
		if (p[best] - floor_db > worst) {
			worst = p[best] - floor_db;
			*f_max = best * FS / NSAMP;
		}
	}
out:
	free(x);
	free(p);
	free(sorted);
	return worst;
}

static void save_raw(const struct ctx *c, int code, const int16_t *s)
{
	if (!c->opt->raw_dir)
		return;
	char path[512];
	mkdir(c->opt->raw_dir, 0755);             /* bestaat de map al, dan is dat goed */
	snprintf(path, sizeof path, "%s/rx_gaincode%02d.csv", c->opt->raw_dir, code);
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	for (int i = 0; i < NSAMP; i++)
		fprintf(f, "%d\n", s[i]);
	fclose(f);
}

enum status layer7_rx(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "7", "RX path");
	static int16_t s[NSAMP], keep[NSAMP];
	int keep_g = -1;
	const int codes[4] = { 0, 24, 48, 60 };       /* -12, +12, +36, +48 dB */
	struct rxstat st[4];
	char msg[160], hint[320];

	if (!c->spi_ok) {
		report_set(r, ST_SKIP, "SPI not available (layer 2)", NULL);
		return ST_FAIL;
	}
	if (c->gw_minor < 5) {
		snprintf(msg, sizeof msg, "gateware v0.%d does not have this layer yet", c->gw_minor);
		report_set(r, ST_FAIL, msg, "Build the test gateware v0.5 or newer and put the .rbf in images/.");
		return ST_FAIL;
	}
	if (!c->ad_ok) {
		report_set(r, ST_SKIP, "AD9866 not ready (layer 5)", NULL);
		return ST_FAIL;
	}

	/* RX-instellingen zoals ad9866ctrl.v; geen loopback, TX stil. */
	reg_write(0, REG_LB_CTRL, LB_MODE_OFF);
	reg_write(0, REG_AD_PINS, AD_PIN_RESETN | AD_PIN_MODE);
	ad9866_write(0x0D, 0x03);
	ad9866_write(0x0B, 0x00);                 /* RxPGA alleen via SPI */
	ad9866_write(0x08, 0x40);                 /* RX-filter ~34 MHz */
	ad9866_write(0x07, 0x21);                 /* offsetkalibratie + filter aan */
	hal_sleep_us(20000);

	for (int g = 0; g < 4; g++) {
		ad9866_write(0x09, 0x40 | (unsigned)codes[g]);
		/* Offsetkalibratie opnieuw bij elke gain, met een 0 -> 1 flank op bit 5
		 * voor het geval de AD9866 alleen op een flank start. */
		ad9866_write(0x07, 0x01);
		ad9866_write(0x07, 0x21);
		hal_sleep_us(10000);
		if (rx_capture(s)) {
			report_set(r, ST_FAIL, "RX capture not finished",
			           "No RX words come in; layer 6 should already show this.");
			return r->st;
		}
		stats(s, &st[g]);
		save_raw(c, codes[g], s);
		char key[24];
		snprintf(key, sizeof key, "gain_%+ddB", codes[g] - 12);
		report_value(r, key, "dc %.1f, rms %.2f LSB (%.1f dBFS), min %d, max %d, clip %u",
		             st[g].mean, st[g].rms, 20 * log10(st[g].rms / 2048.0 + 1e-9),
		             st[g].min, st[g].max, st[g].clip);
		/* Hoogste gain zonder (noemenswaardige) clipping bewaren voor de FFT. */
		if (g == 0 || st[g].clip <= NSAMP / 1000) {
			memcpy(keep, s, sizeof keep);
			keep_g = g;
		}
	}
	ad9866_write(0x09, 0x40);                 /* gain terug naar minimum */
	report_value(r, "fft_at", "%+d dB", codes[keep_g] - 12);
	double f_spur = 0, spur_db = spurs(keep, st[keep_g].mean, r, &f_spur);

	/* --- Beoordeling --- */
	if (st[3].max == st[3].min && st[0].max == st[0].min) {
		snprintf(msg, sizeof msg, "ADC always gives the same value (%d)", st[3].min);
		report_set(r, ST_FAIL, msg,
		           "The digital bus works (layer 6), so the ADC or the analogue part is idle: check the "
		           "analogue supply of the AD9866 and the reference decoupling.");
		return r->st;
	}

	/* Bits die bij de hoogste gain zeker moeten bewegen (2^b ruim onder de ruis). */
	int best = 3;
	while (best > 0 && st[best].clip > NSAMP / 1000)
		best--;
	unsigned dead = 0;
	for (int b = 0; b < 12; b++) {
		if ((double)(1u << b) > st[best].rms / 2)
			break;
		double frac = (double)st[best].ones[b] / NSAMP;
		if (frac < 0.05 || frac > 0.95)
			dead |= 1u << b;
	}
	if (dead) {
		report_value(r, "dead_bits", "0x%03X", dead);
		snprintf(msg, sizeof msg, "ADC bits do not move: 0x%03X", dead);
		report_set(r, ST_FAIL, msg,
		           "The data bus is good (layer 6), so this is in the ADC of the AD9866 itself.");
		return r->st;
	}

	double ratio = st[3].rms / (st[0].rms + 1e-9);
	report_value(r, "noise_ratio_48_vs_min12dB", "%.1f x", ratio);
	enum status stt = ST_PASS;
	hint[0] = 0;
	snprintf(msg, sizeof msg, "noise %.2f -> %.1f LSB rms from -12 to +48 dB (x%.0f)",
	         st[0].rms, st[3].rms, ratio);
	if (ratio < 2) {
		report_set(r, ST_FAIL, "the noise does not change with the PGA gain",
		           "The RX path before the ADC does nothing: check the RX input (RX+/RX-), the input filter "
		           "and the PGA supply.");
		return r->st;
	}
	if (ratio < 10) {
		stt = ST_WARN;
		snprintf(hint, sizeof hint,
		         "The noise grows little with the gain (x%.0f, reference x19): possibly a weak or open RX "
		         "input.", ratio);
	}
	if (st[3].clip == 0 && (st[3].rms < REF_RMS_48 / 2 || st[3].rms > REF_RMS_48 * 2)) {
		stt = ST_WARN;
		snprintf(hint, sizeof hint,
		         "Noise at +48 dB is %.1f LSB, reference %.1f LSB (more than 6 dB difference): check the "
		         "RX input and the input filter.", st[3].rms, REF_RMS_48);
	}
	if (spur_db > 30) {
		stt = ST_WARN;
		snprintf(hint, sizeof hint,
		         "Strong spurious line at %.4f MHz, %.0f dB above the noise floor (reference: max. 20 "
		         "dB). Without antenna this points to interference from supplies or clocks.", f_spur / 1e6, spur_db);
	}
	if (st[0].clip > NSAMP / 1000) {
		stt = ST_WARN;
		snprintf(hint, sizeof hint,
		         "Clipping already at -12 dB: there is a strong signal on the input. Test without antenna.");
	}
	/* DC: een goed board (open ingang) gaf ~ -68 LSB bij +48 dB. De normale
	 * gateware haalt DC digitaal weg, dus pas een WARN boven 10 % van het bereik. */
	if (fabs(st[best].mean) > 205) {
		stt = ST_WARN;
		snprintf(hint, sizeof hint,
		         "Large DC offset (%.0f LSB, more than 10 %% of the range): the offset calibration of the "
		         "AD9866 does not work or the RX input is not symmetrical.", st[best].mean);
	}
	report_set(r, stt, msg, hint);
	return r->st;
}
