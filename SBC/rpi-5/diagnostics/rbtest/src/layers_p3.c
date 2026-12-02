/* radioberry-diag: laag 5 (fase 3), de AD9866-klokketen en de SPI naar de AD9866.
 *
 *   TCXO 38,4 MHz -> AD9866 OSCIN -> AD9866-PLL (x2 na reset, x4 na init)
 *     -> CLKOUT1 /2 -> FPGA-pin 53 (en 69) -> test-PLL in de FPGA
 *
 * Alle frequenties worden in de FPGA geteld met een gate van 1 s op de Pi-klok
 * (GPCLK2, laag 3). De afwijking in ppm is dus t.o.v. het kristal van de Pi.
 *
 * Volgorde:
 *   5   RESET-puls via FPGA-pin 114, CLKOUT1 moet naar de standaard (38,4 MHz)
 *   5a  OSCIN naar RXCLK (reg 0x05 bit 2): de TCXO rechtstreeks meten op pin 71
 *   5b  schrijven via SPI: reg 0x04 = 0x36, CLKOUT1 moet naar 76,8 MHz
 *   5c  4-wire SPI aan en teruglezen via SDO (pin 67)
 *   5d  test-PLL in de FPGA op CLKOUT1: lock en uitgangen (x2 en x16/123) */
#include "layers.h"
#include "regs.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define F_TCXO      38400000.0
#define F_CLKOUT1   76800000.0
#define GATE_CYCLES 10000000u

struct meas {
	double f53, f69, f71, fp0, fp1;   /* Hz */
	int    locked;
	int    ok;
};

/* ---------------------------------------------------------------- hulp */

static int ad_xfer(int rw, unsigned addr, unsigned val, unsigned *out)
{
	uint32_t v = ((rw ? 1u : 0u) << 15) | ((addr & 0x1F) << 8) | (val & 0xFF);
	int e = reg_write(0, REG_AD_CMD, v);
	if (e)
		return e;
	for (int i = 0; i < 100; i++) {
		hal_sleep_us(20);
		if ((e = reg_read(0, REG_AD_RES, &v)))
			return e;
		if (!(v & AD_RES_BUSY)) {
			if (out)
				*out = v & 0xFF;
			return 0;
		}
	}
	if (out)
		*out = 0x1FF;   /* onmogelijke waarde: telt als fout */
	return -1;      /* geen antwoord: de Pi-klok (laag 3) loopt niet */
}

static int ad_write(unsigned addr, unsigned val)        { return ad_xfer(0, addr, val, NULL); }
static int ad_read(unsigned addr, unsigned *val)        { return ad_xfer(1, addr, 0, val); }

/* Voor laag 6 */
int ad9866_write(unsigned addr, unsigned val)           { return ad_write(addr, val); }
int ad9866_read(unsigned addr, unsigned *val)           { return ad_read(addr, val); }

static void measure(struct ctx *c, struct meas *m)
{
	uint32_t v, cnt[5];
	memset(m, 0, sizeof *m);

	reg_write(0, REG_GATE, GATE_CYCLES);
	reg_write(0, REG_MEASURE, 1);
	hal_sleep_us(1000000);
	for (int i = 0; i < 200; i++) {
		reg_read(0, REG_MEASURE, &v);
		if (v & MEASURE_DONE)
			break;
		hal_sleep_us(10000);
	}
	if (!(v & MEASURE_DONE))
		return;
	m->locked = !!(v & MEASURE_LOCK);
	for (int k = 0; k < 5; k++)
		reg_read(0, REG_CNT53 + k, &cnt[k]);

	/* Pi-klok = nominale GPCLK-frequentie (clk_sys / deler). */
	double scale = c->f_pi_nominal / GATE_CYCLES;
	m->f53 = cnt[0] * scale;
	m->f69 = cnt[1] * scale;
	m->f71 = cnt[2] * scale;
	m->fp0 = cnt[3] * scale;
	m->fp1 = cnt[4] * scale;
	m->ok = 1;
}

/* Voor --monitor: een meting van 1 s; geeft 0 als de meting klaar kwam. */
int ad9866_measure(struct ctx *c, double *f53, double *f71)
{
	struct meas m;
	measure(c, &m);
	*f53 = m.f53;
	*f71 = m.f71;
	return m.ok ? 0 : -1;
}

static int near(double f, double nominal, double rel)
{
	return fabs(f - nominal) <= nominal * rel;
}

static double ppm(double f, double nominal)
{
	return (f - nominal) / nominal * 1e6;
}

static void put_mhz(struct result *r, const char *key, double f)
{
	report_value(r, key, "%.6f MHz", f / 1e6);
}

/* ---------------------------------------------------------------- laag 5 */

enum status layer5_ad9866(struct ctx *c)
{
	struct result *r0 = report_begin(c->rep, "5",  "AD9866 reset");
	struct meas m;
	char msg[160], hint[320];

	if (!c->spi_ok) {
		report_set(r0, ST_SKIP, "SPI not available (layer 2)", NULL);
		return ST_FAIL;
	}
	if (c->gw_minor < 3) {
		snprintf(msg, sizeof msg, "gateware v0.%d does not have this layer yet", c->gw_minor);
		report_set(r0, ST_FAIL, msg, "Build the test gateware v0.3 or newer and put the .rbf in images/.");
		return ST_FAIL;
	}
	if (c->f_pi < 1e6) {
		report_set(r0, ST_SKIP, "Pi clock not running (layer 3)", NULL);
		return ST_FAIL;
	}
	reg_write(0, REG_CTRL, 0);

	/* --- 5: RESET-puls ---------------------------------------------------- */
	double before = c->f_53;
	reg_write(0, REG_AD_PINS, AD_PIN_MODE);                 /* RESET laag */
	hal_sleep_us(2000);
	reg_write(0, REG_AD_PINS, AD_PIN_MODE | AD_PIN_RESETN); /* loslaten */
	hal_sleep_us(20000);
	measure(c, &m);
	if (!m.ok) {
		report_set(r0, ST_FAIL, "measurement not finished", "The Pi clock or the counter in the FPGA does not work.");
		return r0->st;
	}
	if (ad_write(0x05, 0x00)) {
		report_set(r0, ST_FAIL, "the SPI master to the AD9866 does not respond",
		           "The master runs on the Pi clock; check layer 3.");
		return r0->st;
	}
	report_value(r0, "clkout1_before_reset", "%.2f MHz", before / 1e6);
	put_mhz(r0, "f_pin53_after_reset", m.f53);
	put_mhz(r0, "f_pin69_after_reset", m.f69);
	put_mhz(r0, "f_pin71_rxclk_after_reset", m.f71);

	if (m.f53 < 1e6) {
		if (m.f71 < 1e6) {
			/* Geen enkele klok uit de AD9866. De SPI van de AD9866 loopt op SCLK uit de
			 * FPGA en heeft (waarschijnlijk) geen OSCIN nodig: antwoordt hij wel, dan
			 * heeft de chip voeding en ligt het aan de klok. */
			unsigned d = 0x1FF, p1 = 0x1FF, p2 = 0x1FF;
			ad_write(0x00, 0x80);              /* 4-wire: leesdata op SDO */
			ad_read(0x08, &d);                 /* standaard 0x80 */
			ad_write(0x08, 0x55); ad_read(0x08, &p1);
			ad_write(0x08, 0xAA); ad_read(0x08, &p2);
			ad_write(0x08, 0x80);
			report_value(r0, "spi_probe", "reg08 0x%02X (0x80), 0x55 -> 0x%02X, 0xAA -> 0x%02X", d, p1, p2);
			if (d == 0x80 && p1 == 0x55 && p2 == 0xAA) {
				/* SPI werkt (dus voeding en RESET ok). Nu OSCIN rechtstreeks naar RXCLK,
				 * zonder PLL en ADC-klok ertussen. */
				struct meas mo;
				ad_write(0x05, 0x04);
				hal_sleep_us(5000);
				measure(c, &mo);
				ad_write(0x05, 0x00);
				put_mhz(r0, "f_pin71_oscin", mo.f71);
				/* Geen klok uit de AD9866, ook niet OSCIN rechtstreeks naar RXCLK.
				 * De SPI loopt op DVDD; de oscillatoringang en de klokuitgangen op
				 * CLKVDD (pin 58). Op een defect board stond de TCXO-klok wel op
				 * OSCIN, dus het kan ook de klokvoeding zijn. */
				if (mo.f71 < 1e6) {
					/* Laatste softwaretest: alle blokken expliciet aan, voor beide
					 * standen van PWR_DWN (reg 0x01 geldt bij PWR_DWN laag, 0x02 bij hoog).
					 * Komt de klok dan wel, dan hangt PWR_DWN (pin 62) niet aan GND. */
					struct meas mp;
					ad_write(0x01, 0x00);
					ad_write(0x02, 0x00);
					hal_sleep_us(20000);
					measure(c, &mp);
					put_mhz(r0, "f_pin53_all_on", mp.f53);
					put_mhz(r0, "f_pin71_all_on", mp.f71);
					if (mp.f53 > 1e6 || mp.f71 > 1e6)
						report_set(r0, ST_FAIL, "clock only comes when reg 0x02 switches everything on: PWR_DWN is high",
						           "PWR_DWN (AD9866 pin 62) should be on GND. Measure pin 62 and pin 54 (CONFIG): both 0 V. "
						           "Probably an open solder joint.");
					else
						report_set(r0, ST_FAIL, "the AD9866 makes no internal clock; the SPI does work",
						           "OSCIN, CLKVDD and PWR_DWN ruled out? Then: the exposed pad (EPAD) of the AD9866 not "
						           "properly on GND, CLKVSS (pin 55), or the AD9866 itself. Measure first: CLKVDD pin 58 "
						           "(3V3B via FB404), 38.4 MHz on pin 57 (OSCIN via C438).");
				}
				else {
					char m2[160];
					snprintf(m2, sizeof m2, "OSCIN %.3f MHz comes in, but the AD9866 makes no clock from it",
					         mo.f71 / 1e6);
					report_set(r0, ST_FAIL, m2,
					           "The TCXO works. The clock part of the AD9866 (PLL/CLKOUT) does not: check the supply of "
					           "the clock part (AVDD/CLKVDD) and the decoupling, otherwise the AD9866 itself.");
				}
			}
			else if (d == 0xFF && p1 == 0xFF && p2 == 0xFF)
				report_set(r0, ST_FAIL, "no clock and no SPI answer from the AD9866",
				           "The AD9866 seems to have no supply or is in reset: measure the 3V3 of the AD9866 "
				           "(IC202) and RESET (FPGA pin 114 -> AD9866, must be high). Then check the TCXO.");
			else
				report_set(r0, ST_FAIL, "no clock from the AD9866, SPI answer incorrect",
				           "The AD9866 answers incompletely: check the 3V3 of the AD9866 (IC202), RESET (pin 114) "
				           "and the SPI lines SEN/SCLK/SDIO/SDO (FPGA pins 65-68).");
		}
		else
			report_set(r0, ST_FAIL, "no CLKOUT1 after the reset, but RXCLK is there",
			           "The AD9866 runs, but CLKOUT1 does not reach FPGA pin 53: check that connection.");
		return r0->st;
	}
	if (near(m.f53, F_CLKOUT1, 0.01) && near(before, F_CLKOUT1, 0.01)) {
		report_set(r0, ST_FAIL, "CLKOUT1 stays 76.8 MHz: the RESET pulse does not arrive",
		           "Check RESET between FPGA pin 114 and the AD9866.");
		return r0->st;
	}
	if (!near(m.f53, F_TCXO, 0.01)) {
		snprintf(msg, sizeof msg, "CLKOUT1 after reset %.3f MHz, expected 38.4 MHz", m.f53 / 1e6);
		report_set(r0, ST_FAIL, msg,
		           "Wrong default setting: check MODE (FPGA pin 111) and CONFIG (on GND), or a wrong TCXO.");
		return r0->st;
	}
	enum status st = ST_PASS;
	hint[0] = 0;
	if (near(before, F_CLKOUT1, 0.01))
		snprintf(msg, sizeof msg, "RESET works: CLKOUT1 %.2f -> %.3f MHz", before / 1e6, m.f53 / 1e6);
	else
		snprintf(msg, sizeof msg, "CLKOUT1 %.3f MHz after reset (RESET operation not provable)", m.f53 / 1e6);
	if (fabs(m.f69 - m.f53) > 1000.0) {
		st = ST_WARN;
		snprintf(hint, sizeof hint,
		         "Pin 69 counts %.3f MHz, pin 53 %.3f MHz; it is the same signal. Check the connection to "
		         "FPGA pin 69 (the normal gateware does not use it).",
		         m.f69 / 1e6, m.f53 / 1e6);
	}
	report_set(r0, st, msg, hint);

	/* --- 5a: TCXO via RXCLK ----------------------------------------------- */
	struct result *ra = report_begin(c->rep, "5a", "TCXO via RXCLK");
	double f71_default = m.f71;
	ad_write(0x05, 0x04);                  /* OSCIN naar RXCLK */
	hal_sleep_us(5000);
	measure(c, &m);
	ad_write(0x05, 0x00);                  /* terug naar nibble-rate */
	put_mhz(ra, "f_pin71_oscin", m.f71);
	put_mhz(ra, "f_pin71_default", f71_default);

	if (near(m.f71, F_TCXO, 0.01)) {
		report_value(ra, "tcxo_ppm_vs_pi", "%+.1f", ppm(m.f71, F_TCXO));
		snprintf(msg, sizeof msg, "TCXO %.6f MHz (%+.1f ppm vs. Pi)", m.f71 / 1e6, ppm(m.f71, F_TCXO));
		if (fabs(ppm(m.f71, F_TCXO)) > 100)
			report_set(ra, ST_WARN, msg, "Large deviation: check that the TCXO is 38.4 MHz.");
		else
			report_set(ra, ST_PASS, msg, NULL);
	} else if (m.f71 < 1e6) {
		report_set(ra, ST_WARN, "no clock on pin 71, while CLKOUT1 does run",
		           "The TCXO works (CLKOUT1 comes out), but RXCLK does not reach FPGA pin 71. The normal "
		           "gateware does not use RXCLK in full duplex.");
	} else if (fabs(m.f71 - f71_default) < 1000.0) {
		snprintf(msg, sizeof msg, "RXCLK stays %.3f MHz: writing to reg 0x05 does not work", m.f71 / 1e6);
		report_set(ra, ST_FAIL, msg,
		           "Writing via SPI does not arrive: check SEN (FPGA pin 65), SCLK (66) and SDIO (68).");
		return ra->st;
	} else {
		snprintf(msg, sizeof msg, "RXCLK %.3f MHz with OSCIN pass-through, expected 38.4 MHz", m.f71 / 1e6);
		report_set(ra, ST_WARN, msg, "Unexpected frequency; check the TCXO.");
	}

	/* --- 5b: schrijven: PLL x4 -------------------------------------------- */
	struct result *rb = report_begin(c->rep, "5b", "AD9866 SPI write");
	ad_write(0x04, 0x36);                  /* PLL x4, ADC-klok uit PLL (zoals ad9866ctrl.v) */
	ad_write(0x06, 0x14);                  /* CLKOUT2 uit, CLKOUT1 /2 */
	hal_sleep_us(10000);
	measure(c, &m);
	put_mhz(rb, "f_pin53_after_init", m.f53);
	put_mhz(rb, "f_pin71_rxclk_after_init", m.f71);
	c->f_53 = m.f53;
	if (near(m.f53, F_CLKOUT1, 0.01)) {
		report_value(rb, "clkout1_ppm_vs_pi", "%+.1f", ppm(m.f53, F_CLKOUT1));
		snprintf(msg, sizeof msg, "CLKOUT1 38.4 -> %.6f MHz (%+.1f ppm)", m.f53 / 1e6, ppm(m.f53, F_CLKOUT1));
		report_set(rb, ST_PASS, msg, NULL);
	} else if (near(m.f53, F_TCXO, 0.01)) {
		report_set(rb, ST_FAIL, "CLKOUT1 stays 38.4 MHz after writing reg 0x04",
		           "Writing to the AD9866 does not arrive: measure SEN (FPGA pin 65), SCLK (66) and SDIO "
		           "(68) between FPGA and AD9866.");
		return rb->st;
	} else {
		snprintf(msg, sizeof msg, "CLKOUT1 %.3f MHz after init, expected 76.8 MHz", m.f53 / 1e6);
		report_set(rb, ST_FAIL, msg, "The AD9866 PLL does not lock at x4: check the 3V3 of the AD9866 (IC202).");
		return rb->st;
	}

	/* --- 5c: read-back via SDO -------------------------------------------- */
	struct result *rc = report_begin(c->rep, "5c", "AD9866 read-back");
	unsigned rd = 0x1FF, errmask = 0, nerr = 0, ntest = 0, all = 0x00, any = 0xFF;
	ad_write(0x00, 0x80);                  /* 4-wire SPI: leesdata op SDO */
	struct { unsigned addr, val; } known[] = { { 0x04, 0x36 }, { 0x06, 0x14 }, { 0x08, 0x80 } };
	for (unsigned i = 0; i < 3; i++) {
		ad_read(known[i].addr, &rd);
		report_value(rc, known[i].addr == 0x04 ? "reg04" : known[i].addr == 0x06 ? "reg06" : "reg08_default",
		             "0x%02X (expected 0x%02X)", rd, known[i].val);
		ntest++;
		all |= rd; any &= rd;
		if (rd != known[i].val) { nerr++; errmask |= rd ^ known[i].val; }
	}
	/* Walking-patronen op reg 0x08 (RX-filterafstemming; TX staat stil). */
	unsigned pats[20], np = 0;
	for (int b = 0; b < 8; b++) pats[np++] = 1u << b;
	for (int b = 0; b < 8; b++) pats[np++] = 0xFFu & ~(1u << b);
	pats[np++] = 0x55; pats[np++] = 0xAA; pats[np++] = 0x00; pats[np++] = 0xFF;
	for (unsigned i = 0; i < np; i++) {
		ad_write(0x08, pats[i]);
		ad_read(0x08, &rd);
		ntest++;
		all |= rd; any &= rd;
		if (rd != pats[i]) { nerr++; errmask |= rd ^ pats[i]; }
	}
	ad_write(0x08, 0x80);                  /* standaardwaarde terug */
	report_value(rc, "tests", "%u", ntest);
	report_value(rc, "errors", "%u", nerr);
	if (!nerr) {
		snprintf(msg, sizeof msg, "4-wire read-back ok (%u read/write tests)", ntest);
		report_set(rc, ST_PASS, msg, NULL);
	} else if (any == 0xFF) {
		report_set(rc, ST_FAIL, "SDO always reads 0xFF",
		           "No read data comes back: SDO (AD9866 -> FPGA pin 67) open, or the AD9866 does not "
		           "switch to 4-wire (reg 0x00).");
		return rc->st;
	} else if (all == 0x00) {
		report_set(rc, ST_FAIL, "SDO always reads 0x00",
		           "SDO (FPGA pin 67) is stuck low or shorted to GND.");
		return rc->st;
	} else {
		report_value(rc, "error_bits", "0x%02X", errmask);
		snprintf(msg, sizeof msg, "%u of %u wrong, error bits 0x%02X", nerr, ntest, errmask);
		report_set(rc, ST_FAIL, msg,
		           "Bit errors when reading or writing: check SDIO (FPGA pin 68) and SDO (67) for a bad "
		           "connection.");
		return rc->st;
	}

	/* --- 5d: test-PLL in de FPGA ------------------------------------------ */
	struct result *rd5 = report_begin(c->rep, "5d", "FPGA PLL");
	reg_write(0, REG_CTRL, CTRL_PLLRST);
	hal_sleep_us(1000);
	reg_write(0, REG_CTRL, 0);
	hal_sleep_us(20000);
	measure(c, &m);
	report_value(rd5, "locked", "%s", m.locked ? "yes" : "no");
	put_mhz(rd5, "f_pll_c0", m.fp0);
	put_mhz(rd5, "f_pll_c1", m.fp1);
	if (!m.locked) {
		report_set(rd5, ST_FAIL, "test PLL does not lock on CLKOUT1",
		           "CLKOUT1 is too unstable for the FPGA PLL (jitter, bad edges on pin 53) or the 1V2/2V5 "
		           "of the FPGA is not clean.");
		return rd5->st;
	}
	/* c1 = clk_2x = 2 x CLKOUT1. c3 (clk_internal) is 25/192 x CLKOUT1 zo goed
	 * als de PLL-tellers het kunnen maken (in v0.3 werd dat 16/123 = 0,1 % laag;
	 * zie de PLL-samenvatting in rbdiag.fit.rpt). Vergelijk met de gemeten CLKOUT1. */
	double e0 = 2.0 * m.f53, e1 = m.f53 * 25.0 / 192.0;
	report_value(rd5, "ratio_c3", "%.6f (25/192 = %.6f)", m.fp1 / m.f53, 25.0 / 192.0);
	if (!near(m.fp0, e0, 1e-4) || !near(m.fp1, e1, 0.0015)) {
		snprintf(msg, sizeof msg, "PLL outputs %.3f / %.3f MHz, expected %.3f / %.3f",
		         m.fp0 / 1e6, m.fp1 / 1e6, e0 / 1e6, e1 / 1e6);
		report_set(rd5, ST_FAIL, msg, "The PLL locks, but at a wrong frequency.");
		return rd5->st;
	}
	snprintf(msg, sizeof msg, "lock; %.3f MHz and %.3f MHz", m.fp0 / 1e6, m.fp1 / 1e6);
	report_set(rd5, ST_PASS, msg, NULL);
	c->ad_ok = 1;
	return ST_PASS;
}
