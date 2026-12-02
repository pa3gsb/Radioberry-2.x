/* radioberry-diag: laag 8 (fase 5b), de Radioberry-I/O en een TX-toon.
 *
 * 8   I/O: PTT intern/extern en envelope PA/bias zijn uitgangen van de FPGA
 *     (actief hoog, zoals control.v); ze worden gestuurd en via dezelfde pin
 *     teruggelezen. Tip/ring en CW L/R zijn ingangen met pull-up (open = 1).
 *     - standaard: alle uitgangen laag, controleren of ze laag zijn en of de
 *       ingangen in rust 1 zijn;
 *     - met --tx-actief: ook PTT intern en envelope even hoog;
 *     - met --ptt-extern: ook PTT extern even hoog (keyt een eindtrap!);
 *     - met --interactief: wachten tot de gebruiker CW L/R, tip en ring bedient.
 * 8a  TX-toon (alleen met --tx-actief, dummyload aansluiten): NCO-sinus via het
 *     TX-pad met minimale TX-gain. Het RX-pad kijkt mee: de toon lekt over naar
 *     de RX-ingang. Gemeten met PTT intern uit en aan.
 *
 * Referentie (goed board, 10CL025, dummyload, 2026-12-01): toon 7,1 MHz bij
 * RX +48 dB 20 dB boven het niveau zonder toon, met PTT intern uit en aan gelijk.
 * Grens: PASS vanaf 10 dB. */
#include "layers.h"
#include "regs.h"

#include <complex.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define NSAMP    16384
#define FS       76.8e6

int ad9866_write(unsigned addr, unsigned val);
int rx_capture(int16_t *s);
void rx_fft(double complex *x, int n);

static const char *in_name[4]  = { "phone tip (FPGA pin 120)", "phone ring (121)", "CW L (141)", "CW R (142)" };
static const char *out_name[4] = { "PTT internal (143)", "PTT external (144)", "env PA (136)", "env bias (137)" };

static unsigned io_in(void)
{
	uint32_t v = 0;
	reg_read(0, REG_IO_IN, &v);
	return v & 0xFF;
}

/* ---------------------------------------------------------------- laag 8 */

enum status layer8_io(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "8", "I/O lines");
	char msg[160] = "", hint[320] = "";
	enum status st = ST_PASS;

	if (!c->spi_ok) {
		report_set(r, ST_SKIP, "SPI not available (layer 2)", NULL);
		return ST_FAIL;
	}
	if (c->gw_minor < 6) {
		snprintf(msg, sizeof msg, "gateware v0.%d does not have this layer yet", c->gw_minor);
		report_set(r, ST_FAIL, msg, "Build the test gateware v0.6 or newer and put the .rbf in images/.");
		return ST_FAIL;
	}

	/* Rust: alle uitgangen laag. */
	reg_write(0, REG_IO_OUT, 0);
	hal_sleep_us(1000);
	unsigned v = io_in();
	report_value(r, "io_in_rest", "0x%02X", v);
	for (int k = 0; k < 4; k++) {
		if ((v >> (4 + k)) & 1) {
			st = ST_FAIL;
			snprintf(msg, sizeof msg, "%s reads high while driven low", out_name[k]);
			snprintf(hint, sizeof hint, "Short to 3V3 or a strong external pull-up on this line.");
		}
	}
	unsigned low_in = 0;
	for (int k = 0; k < 4; k++)
		if (!((v >> k) & 1))
			low_in |= 1u << k;
	if (low_in && st == ST_PASS) {
		st = ST_WARN;
		size_t l = 0;
		for (int k = 0; k < 4; k++)
			if ((low_in >> k) & 1)
				l += (size_t)snprintf(msg + l, sizeof msg - l, "%s%s", l ? ", " : "", in_name[k]);
		snprintf(msg + l, sizeof msg - l, " low at rest");
		snprintf(hint, sizeof hint,
		         "Input is low without being operated: key/PTT pressed, a connected device, or a short to "
		         "GND.");
	}

	/* Uitgangen schakelen (alleen als dat gevraagd is). */
	unsigned try_mask = 0;
	if (c->opt->tx_active)  try_mask |= 0x1 | 0x4 | 0x8;   /* PTT intern, env PA, env bias */
	if (c->opt->ptt_extern) try_mask |= 0x2;
	for (int k = 0; k < 4; k++) {
		if (!((try_mask >> k) & 1))
			continue;
		reg_write(0, REG_IO_OUT, 1u << k);
		hal_sleep_us(20000);
		unsigned rb = io_in();
		reg_write(0, REG_IO_OUT, 0);
		char key[24];
		snprintf(key, sizeof key, "out%d_high", k);
		report_value(r, key, "%s: read back %s", out_name[k], (rb >> (4 + k)) & 1 ? "high" : "low");
		if (!((rb >> (4 + k)) & 1)) {
			st = ST_FAIL;
			snprintf(msg, sizeof msg, "%s stays low when driven high", out_name[k]);
			snprintf(hint, sizeof hint, "Short to GND or too heavy a load on this line.");
		}
	}
	if (!try_mask)
		report_value(r, "outputs", "not switched (use --tx-active and/or --ptt-external)");

	/* Ingangen interactief. */
	if (c->opt->interactive) {
		for (int k = 0; k < 4; k++) {
			printf("     >>> operate %s now (10 s) ... ", in_name[k]);
			fflush(stdout);
			unsigned base = io_in() & (1u << k);
			int seen = 0;
			for (int t = 0; t < 1000 && !seen; t++) {
				hal_sleep_us(10000);
				if ((io_in() & (1u << k)) != base)
					seen = 1;
			}
			printf("%s\n", seen ? "seen" : "nothing");
			char key[24];
			snprintf(key, sizeof key, "in%d_operated", k);
			report_value(r, key, "%s: %s", in_name[k], seen ? "change seen" : "no change");
			if (!seen && st != ST_FAIL) {
				st = ST_FAIL;
				snprintf(msg, sizeof msg, "%s does not respond", in_name[k]);
				snprintf(hint, sizeof hint,
				         "No change seen: check the connection, the pull-up and the line to the FPGA.");
			}
		}
	}

	if (st == ST_PASS)
		snprintf(msg, sizeof msg, "outputs low, inputs high at rest%s%s",
		         try_mask ? "; switched outputs ok" : "",
		         c->opt->interactive ? "; all inputs operated" : "");
	report_set(r, st, msg, hint);
	if (st == ST_FAIL)
		return st;

	/* ---------------------------------------------------------- 8a: TX-toon */
	struct result *rt = report_begin(c->rep, "8a", "TX tone");
	if (!c->opt->tx_active) {
		report_set(rt, ST_SKIP, "only with --tx-active (connect a dummy load first)", NULL);
		return st;
	}
	if (!c->ad_ok) {
		report_set(rt, ST_SKIP, "AD9866 not ready (layer 5)", NULL);
		return st;
	}

	static int16_t s[NSAMP];
	static double complex x[NSAMP];
	double f = c->opt->tone_hz;
	uint32_t inc = (uint32_t)llround(f / FS * 4294967296.0);
	int kbin = (int)llround(f / FS * NSAMP);
	double level[3];

	ad9866_write(0x0D, 0x03);                  /* geen loopback */
	ad9866_write(0x01, 0x00);                  /* TxDAC/IAMP aan */
	ad9866_write(0x0A, 0x40);                  /* TX-gain minimaal */
	ad9866_write(0x0B, 0x00);
	/* RX +48 dB: bij +12 dB overheerst de ADC-ruis en viel de toon er bijna in weg
	 * (gemeten: +9 dB). Bij +48 dB overheerst de ingangsruis (23 LSB, geen clipping). */
	ad9866_write(0x09, 0x40 | 60);             /* RX +48 dB */
	reg_write(0, REG_TX_NCO, inc);
	reg_write(0, REG_TX_AMP, 1024);            /* -6 dBFS */

	for (int state = 0; state < 3; state++) {
		/* 0: geen toon, 1: toon, 2: toon + PTT intern */
		reg_write(0, REG_LB_CTRL, state ? LB_MODE_NCO : LB_MODE_OFF);
		reg_write(0, REG_AD_PINS, AD_PIN_RESETN | AD_PIN_MODE | (state ? AD_PIN_TXQUIETN : 0));
		reg_write(0, REG_IO_OUT, state == 2 ? 0x1 : 0x0);
		hal_sleep_us(20000);
		if (rx_capture(s)) {
			report_set(rt, ST_FAIL, "RX capture failed", NULL);
			goto out;
		}
		double mean = 0;
		for (int i = 0; i < NSAMP; i++)
			mean += s[i];
		mean /= NSAMP;
		for (int i = 0; i < NSAMP; i++)
			x[i] = (s[i] - mean) * (0.5 - 0.5 * cos(2 * M_PI * i / (NSAMP - 1)));
		rx_fft(x, NSAMP);
		double best = -1e9, sum = 0;
		int nfl = 0;
		for (int k = kbin - 3; k <= kbin + 3; k++) {
			double p = 10 * log10(creal(x[k]) * creal(x[k]) + cimag(x[k]) * cimag(x[k]) + 1e-12);
			if (p > best) best = p;
		}
		for (int k = kbin + 50; k < kbin + 550 && k < NSAMP / 2; k++, nfl++)
			sum += 10 * log10(creal(x[k]) * creal(x[k]) + cimag(x[k]) * cimag(x[k]) + 1e-12);
		level[state] = best - sum / nfl;
	}
	report_value(rt, "tone", "%.4f MHz, amplitude -6 dBFS, TX gain minimum", f / 1e6);
	report_value(rt, "rx_without_tone",   "%.1f dB above the floor", level[0]);
	report_value(rt, "rx_tone_ptt_off",  "%.1f dB above the floor", level[1]);
	report_value(rt, "rx_tone_ptt_on",  "%.1f dB above the floor", level[2]);

	double gain = fmax(level[1], level[2]) - level[0];
	if (gain > 10) {
		snprintf(msg, sizeof msg, "tone at %.3f MHz visible on RX: +%.0f dB (PTT off) / +%.0f dB (PTT on)",
		         f / 1e6, level[1] - level[0], level[2] - level[0]);
		report_set(rt, ST_PASS, msg, NULL);
	} else {
		snprintf(msg, sizeof msg, "tone hardly visible on RX (+%.0f dB)", gain);
		report_set(rt, ST_WARN, msg,
		           "The crosstalk from TX to RX depends on the board. Check with an SDR or scope on the "
		           "dummy load whether a tone comes out; if not, look at TxDAC/IAMP and the TX filter.");
	}

out:
	reg_write(0, REG_LB_CTRL, LB_MODE_OFF);
	reg_write(0, REG_IO_OUT, 0);
	reg_write(0, REG_AD_PINS, AD_PIN_RESETN | AD_PIN_MODE);
	reg_write(0, REG_TX_AMP, 0);
	ad9866_write(0x09, 0x40);
	return st;
}
