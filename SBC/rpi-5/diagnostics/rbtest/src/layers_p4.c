/* radioberry-diag: laag 6 (fase 4), de 6-bits databus tussen FPGA en AD9866.
 *
 * De AD9866 zet in digitale loopback (reg 0x0D bit 6) de TX-data rechtstreeks
 * op de RX-poort. De FPGA stuurt 12-bit woorden als twee nibbles over TX[5:0]
 * en leest RX[5:0] terug op clk_2x, met dezelfde timing als de normale gateware.
 * Met TXQUIET laag geeft de AD9866 geen TX-data door (gemeten op een goed board),
 * dus TXQUIET gaat tijdens deze laag hoog. Standaard worden TxDAC en IAMP via
 * reg 0x01 bit 6 uitgezet (PWR_DWN ligt op het board aan GND, dus reg 0x01
 * geldt) en staat de TX-gain op het minimum. Met --tx-actief blijven TxDAC en
 * IAMP aan; dan komen de testpatronen op de RF-uitgang (dummyload!).
 *
 * Een fout in woordbit b wijst naar ADIO-lijn b % 6: TX[b%6] of RX[b%6]
 * (de loopback kan die twee niet uit elkaar houden). */
#include "layers.h"
#include "regs.h"

#include <stdio.h>
#include <string.h>

static const int tx_pin[6] = {  99, 100, 101, 103, 105, 106 };
static const int rx_pin[6] = {  80,  83,  85,  86,  87,  98 };

struct lbres {
	uint32_t words, errs;
	unsigned bits, last;
};

int ad9866_write(unsigned addr, unsigned val);     /* uit layers_p3.c */
int ad9866_read(unsigned addr, unsigned *val);

static void lb_run(unsigned mode, unsigned pat, unsigned ms, struct lbres *r)
{
	uint32_t v;
	reg_write(0, REG_LB_PAT, pat & 0xFFF);
	reg_write(0, REG_LB_CTRL, mode);                 /* zenden, checker uit */
	hal_sleep_us(500);
	reg_write(0, REG_LB_CLR, 1);
	hal_sleep_us(50);
	reg_write(0, REG_LB_CTRL, mode | LB_ENABLE);
	hal_sleep_us(ms * 1000u);
	reg_write(0, REG_LB_CTRL, mode);                 /* checker stil: tellers staan vast */
	hal_sleep_us(50);
	reg_read(0, REG_LB_WORDS, &r->words);
	reg_read(0, REG_LB_ERRS, &r->errs);
	reg_read(0, REG_LB_BITS, &v);
	r->bits = v & 0xFFF;
	r->last = (v >> 16) & 0xFFF;
}

static unsigned swap_nibbles(unsigned w)
{
	return ((w & 0x3F) << 6) | ((w >> 6) & 0x3F);
}

enum status layer6_databus(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "6", "AD9866 data bus");
	struct lbres lr;
	char msg[160], hint[320];
	unsigned v;

	if (!c->spi_ok) {
		report_set(r, ST_SKIP, "SPI not available (layer 2)", NULL);
		return ST_FAIL;
	}
	if (c->gw_minor < 4) {
		snprintf(msg, sizeof msg, "gateware v0.%d does not have this layer yet", c->gw_minor);
		report_set(r, ST_FAIL, msg, "Build the test gateware v0.4 or newer and put the .rbf in images/.");
		return ST_FAIL;
	}
	if (!c->ad_ok) {
		report_set(r, ST_SKIP, "AD9866 not ready (layer 5)", NULL);
		return ST_FAIL;
	}

	/* Zelfde interface-instellingen als ad9866ctrl.v, plus digitale loopback. */
	ad9866_write(0x0C, 0x43);
	ad9866_write(0x0D, 0x43);
	ad9866_read(0x0D, &v);
	report_value(r, "reg0D", "0x%02X (expected 0x43)", v);
	ad9866_write(0x0A, 0x40);                          /* TX-gain via SPI, minimaal */
	if (c->opt->tx_active) {
		ad9866_write(0x01, 0x00);
		report_value(r, "tx_pad", "TXQUIET high, TxDAC/IAMP on, TX gain minimum (--tx-active)");
	} else {
		ad9866_write(0x01, 0x40);                      /* TxDAC/IAMP power-down */
		report_value(r, "tx_pad", "TXQUIET high, TxDAC/IAMP off via reg 0x01, TX gain minimum");
	}
	reg_write(0, REG_AD_PINS, AD_PIN_RESETN | AD_PIN_MODE | AD_PIN_TXQUIETN);
	hal_sleep_us(2000);

	/* 1. Komen er woorden binnen? (teller, 10 ms) */
	lb_run(LB_MODE_COUNT, 0, 10, &lr);
	report_value(r, "words_10ms", "%u (expected ~768000)", lr.words);
	if (lr.words < 100000) {
		if (lr.words == 0)
			snprintf(msg, sizeof msg, "no RX words: RXSYNC does not come in");
		else
			snprintf(msg, sizeof msg, "too few RX words (%u in 10 ms)", lr.words);
		snprintf(hint, sizeof hint,
		         "%s Check RXSYNC (AD9866 -> FPGA pin 77) and TXSYNC (FPGA pin 76 -> AD9866).%s",
		         lr.words == 0 ? "The AD9866 gives no word synchronisation." : "RXSYNC is irregular.",
		         c->opt->tx_active ? "" : " If the loopback only works with TxDAC/IAMP on, try --tx-active (connect a dummy load "
		                                  "first).");
		report_set(r, ST_FAIL, msg, hint);
		goto out;
	}

	/* 2. Statisch: walking-1 en walking-0 over de 12 bits */
	unsigned stuck0 = 0, stuck1 = 0, swapped = 0, ntest = 0;
	unsigned static_bits = 0;
	for (int w0 = 0; w0 < 2; w0++) {
		for (int b = 0; b < 12; b++) {
			unsigned pat = w0 ? (0xFFF & ~(1u << b)) : (1u << b);
			lb_run(LB_MODE_FIXED, pat, 2, &lr);
			ntest++;
			if (lr.errs) {
				static_bits |= lr.bits;
				/* welke kant op ging het mis? */
				stuck0 |= lr.bits & pat;            /* 1 verwacht, 0 gelezen */
				stuck1 |= lr.bits & ~pat & 0xFFF;   /* 0 verwacht, 1 gelezen */
				if (lr.last == swap_nibbles(pat) && pat != swap_nibbles(pat))
					swapped++;
				vlog("static 0x%03X: %u wrong, bits 0x%03X, last 0x%03X", pat, lr.errs, lr.bits, lr.last);
			}
		}
	}

	/* 3. Dynamisch: afwisselend en teller */
	unsigned dyn_bits = 0;
	uint32_t dyn_words = 0, dyn_errs = 0;
	const unsigned alt[] = { 0x000, 0x555, 0x0F0, 0x03F };
	for (unsigned i = 0; i < 4; i++) {
		lb_run(LB_MODE_ALT, alt[i], 10, &lr);
		dyn_words += lr.words; dyn_errs += lr.errs; dyn_bits |= lr.bits;
	}
	lb_run(LB_MODE_COUNT, 0, 200, &lr);
	dyn_words += lr.words; dyn_errs += lr.errs; dyn_bits |= lr.bits;
	report_value(r, "dynamic_words", "%u", dyn_words);
	report_value(r, "dynamic_errors", "%u", dyn_errs);

	unsigned all_bits = static_bits | dyn_bits;
	if (!all_bits && !dyn_errs) {
		snprintf(msg, sizeof msg, "%u static patterns and %u dynamic words without errors", ntest, dyn_words);
		report_set(r, ST_PASS, msg, NULL);
		goto out;
	}

	report_value(r, "error_bits_static", "0x%03X", static_bits);
	report_value(r, "error_bits_dynamic", "0x%03X", dyn_bits);

	if (stuck0 == 0xFFF && !stuck1 && lr.last == 0) {
		if (!c->opt->tx_active)
			report_set(r, ST_FAIL, "RX words are always 0: the TX path passes no data",
			           "Possibly the AD9866 only passes the TX data with TxDAC/IAMP on. Connect a dummy load "
			           "and run again with --tx-active (TX gain minimum).");
		else
			report_set(r, ST_FAIL, "RX words are always 0, also with TXQUIET high",
			           "All six lines at once: probably the loopback does not arrive (reg 0x0D) or TXSYNC (FPGA "
			           "pin 76) does not work. Check TXSYNC and TXQUIET (pin 72).");
		goto out;
	}

	if (swapped >= ntest / 2) {
		report_set(r, ST_FAIL, "nibbles swapped: high and low half exchanged",
		           "The word synchronisation is one nibble off: check TXSYNC (FPGA pin 76) and RXSYNC (FPGA "
		           "pin 77).");
		goto out;
	}

	/* Per ADIO-lijn: bit k en bit k+6 delen dezelfde draad. */
	unsigned lines = 0;
	for (int b = 0; b < 12; b++)
		if ((all_bits >> b) & 1)
			lines |= 1u << (b % 6);
	size_t l = 0;
	msg[0] = 0;
	for (int k = 0; k < 6; k++) {
		if (!((lines >> k) & 1))
			continue;
		unsigned m = (1u << k) | (1u << (k + 6));
		const char *kind = (stuck0 & m) && !(stuck1 & m) ? "reads 0" :
		                   (stuck1 & m) && !(stuck0 & m) ? "reads 1" :
		                   (static_bits & m) ? "intermittently wrong" : "only wrong when dynamic";
		char key[16];
		snprintf(key, sizeof key, "line%d", k);
		report_value(r, key, "TX[%d] (FPGA pin %d) or RX[%d] (FPGA pin %d): %s",
		             k, tx_pin[k], k, rx_pin[k], kind);
		if (l < sizeof msg - 40)
			l += (size_t)snprintf(msg + l, sizeof msg - l, "%sline %d %s", l ? "; " : "", k, kind);
	}
	if (!static_bits) {
		char m2[160];
		snprintf(m2, sizeof m2, "static good, dynamic %u errors (%s)", dyn_errs, msg);
		report_set(r, ST_FAIL, m2,
		           "The connections are there, but the timing is tight or the signals are poor: check "
		           "ground and decoupling of the AD9866 and the 76.8 MHz clock. The normal gateware will "
		           "suffer from this too.");
	} else {
		char m2[160];
		snprintf(m2, sizeof m2, "error on %s", msg);
		snprintf(hint, sizeof hint,
		         "Bit k and k+6 share ADIO line k. The loopback cannot separate TX and RX: measure both "
		         "named FPGA pins to the AD9866 for an open, a short or a solder bridge.");
		report_set(r, ST_FAIL, m2, hint);
	}

out:
	/* Terug naar normaal: loopback uit, zender uit, TX stil. */
	reg_write(0, REG_LB_CTRL, LB_MODE_OFF);
	reg_write(0, REG_AD_PINS, AD_PIN_RESETN | AD_PIN_MODE);   /* TXQUIET laag */
	ad9866_write(0x0D, 0x03);
	ad9866_write(0x01, 0x00);
	return r->st;
}
