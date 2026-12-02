/* radioberry-diag: testlagen 3 en 4 (fase 2).
 *
 * Laag 3: GPCLK2 (10 MHz) naar FPGA-pin 54, meten via de klokmonitors in de
 *         FPGA, heartbeats op BCM23 en BCM16 terug naar de Pi.
 * Laag 4: pennentest op 12 Pi-lijnen (14 met --i2c) als kale GPIO, in beide richtingen. */
#include "fpga_load.h"
#include "layers.h"
#include "regs.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI_CLK_HZ 10000000u

/* ================================================================ laag 3 */

static unsigned gray2bin(unsigned g)
{
	unsigned b = g & 0xFF;
	for (unsigned s = 1; s < 8; s <<= 1)
		b ^= b >> s;
	return b & 0xFF;
}

/* Meet de vier klokmonitors: sommeer de stappen van de gray-tellers over
 * ongeveer ms milliseconden (stappen van 10 ms, zodat ze niet overlopen). */
static int measure_clocks(unsigned ms, double f[4])
{
	uint32_t v;
	unsigned last[4];
	long acc[4] = { 0, 0, 0, 0 };
	int e;

	if ((e = reg_read(0, REG_CLKSTAT, &v)))
		return e;
	uint64_t t0 = hal_now_ns();
	for (int k = 0; k < 4; k++)
		last[k] = gray2bin((v >> (24 - 8 * k)) & 0xFF);

	for (unsigned i = 0; i < ms / 10; i++) {
		hal_sleep_us(10000);
		if ((e = reg_read(0, REG_CLKSTAT, &v)))
			return e;
		for (int k = 0; k < 4; k++) {
			unsigned b = gray2bin((v >> (24 - 8 * k)) & 0xFF);
			acc[k] += (long)((b - last[k]) & 0xFF);
			last[k] = b;
		}
	}
	double dt = (double)(hal_now_ns() - t0) / 1e9;
	for (int k = 0; k < 4; k++)
		f[k] = (double)acc[k] * (double)(1u << CLKSTAT_SHIFT) / dt;
	return 0;
}

/* Telt flanken op BCM23 en BCM16 gedurende ms milliseconden. */
static int count_heartbeats(unsigned ms, double *hz23, double *hz16)
{
	const unsigned bcm[] = { BCM_SPARE0, BCM_SPARE1 };
	gpio_req_t r = { .fd = -1 };
	uint64_t v, prev;
	unsigned edges[2] = { 0, 0 };
	int e;

	if ((e = gpio_req_open(&r, bcm, 2, GPIO_IN_NOBIAS, 0)))
		return e;
	gpio_req_get(&r, &prev);
	uint64_t t0 = hal_now_ns(), end = t0 + (uint64_t)ms * 1000000u;
	while (hal_now_ns() < end) {
		hal_sleep_us(200);
		if (gpio_req_get(&r, &v))
			continue;
		uint64_t d = v ^ prev;
		edges[0] += (unsigned)(d & 1);
		edges[1] += (unsigned)((d >> 1) & 1);
		prev = v;
	}
	double dt = (double)(hal_now_ns() - t0) / 1e9;
	gpio_req_close(&r);
	*hz23 = edges[0] / 2.0 / dt;
	*hz16 = edges[1] / 2.0 / dt;
	return 0;
}

static enum status need_v02(struct ctx *c, struct result *r)
{
	if (!c->spi_ok) {
		report_set(r, ST_SKIP, "SPI not available (layer 2)", NULL);
		return ST_FAIL;
	}
	if (c->gw_minor < 2) {
		char m[96];
		snprintf(m, sizeof m, "gateware v0.%d does not have this layer yet", c->gw_minor);
		report_set(r, ST_FAIL, m, "Build the test gateware v0.2 or newer and put the .rbf in images/.");
		return ST_FAIL;
	}
	return ST_PASS;
}

enum status layer3_piclk(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "3", "Pi clock pin 54");
	char src[96], msg[160], hint[320];
	double fact, f[4], hb23, hb16;
	unsigned ones;
	int e;

	if (need_v02(c, r) != ST_PASS)
		return ST_FAIL;

	if ((e = hal_clk_enable(PI_CLK_HZ, &fact, src, sizeof src))) {
		snprintf(msg, sizeof msg, "cannot set up GPCLK2 (/dev/mem: %s)", strerror(-e));
		report_set(r, ST_FAIL, msg,
		           "Run rbtest with sudo: the RP1 clock registers are accessed via /dev/mem.");
		return r->st;
	}
	c->f_pi_nominal = fact;
	report_value(r, "gpclk2", "%.3f MHz (%s)", fact / 1e6, src);
	hal_sleep_us(20000);

	/* Zelftest: wisselt BCM6 echt? (gelezen via RIO op de Pi zelf) */
	hal_clk_sample(4000, &ones);
	int toggling = ones > 0 && ones < 4000;
	report_value(r, "bcm6_toggles", "%s (%u of 4000 high)", toggling ? "yes" : "no", ones);

	if ((e = measure_clocks(1000, f))) {
		report_set(r, ST_FAIL, "reading the clock monitor failed", NULL);
		return r->st;
	}
	c->f_pi = f[0];
	c->f_53 = f[1];
	report_value(r, "f_pin54_pi",       "%.3f MHz", f[0] / 1e6);
	report_value(r, "f_pin53_clkout1",  "%.3f MHz", f[1] / 1e6);
	report_value(r, "f_pin69_clkout1b", "%.3f MHz", f[2] / 1e6);
	report_value(r, "f_pin71_rxclk",    "%.3f MHz", f[3] / 1e6);

	if (count_heartbeats(1200, &hb23, &hb16) == 0) {
		report_value(r, "heartbeat_bcm23", "%.2f Hz (expected %.2f)", hb23, f[0] / (1 << 20));
		report_value(r, "heartbeat_bcm16", "%.2f Hz (expected %.2f)", hb16, f[1] / (1 << 23));
	} else {
		hb23 = hb16 = -1;
	}

	/* --- Beoordeling --- */
	if (f[0] < 1e3) {
		if (!toggling)
			report_set(r, ST_FAIL, "GPCLK2 does not appear on BCM6",
			           "The RP1 gives no clock on BCM6. Check whether an overlay or program uses BCM6; measure "
			           "with a scope on header 31.");
		else
			report_set(r, ST_FAIL, "Pi clock does not reach FPGA pin 54",
			           "The Pi does give a clock on BCM6. Check the connection header 31 -> FPGA pin 54 for an "
			           "open or a short.");
		return r->st;
	}
	if (fabs(f[0] - fact) / fact > 0.03) {
		snprintf(msg, sizeof msg, "Pi clock %.3f MHz measured, %.3f MHz expected", f[0] / 1e6, fact / 1e6);
		report_set(r, ST_FAIL, msg,
		           "The FPGA counts the clock wrongly: bad edges or interference on header 31 -> FPGA pin "
		           "54 (reflections, poor ground, damaged input).");
		return r->st;
	}

	enum status st = ST_PASS;
	hint[0] = 0;
	snprintf(msg, sizeof msg, "%.3f MHz on pin 54; CLKOUT1 %.2f MHz", f[0] / 1e6, f[1] / 1e6);
	if (f[1] < 1e6) {
		st = ST_WARN;
		snprintf(msg, sizeof msg, "%.3f MHz on pin 54; CLKOUT1 from the AD9866 is missing", f[0] / 1e6);
		snprintf(hint, sizeof hint,
		         "The AD9866 gives no clock on pin 53. Layer 5 finds out where the problem is (supply, "
		         "RESET, TCXO/OSCIN or the clock part of the AD9866).");
	} else if (hb23 >= 0 && (hb23 < 0.8 * f[0] / (1 << 20) || hb23 > 1.2 * f[0] / (1 << 20))) {
		st = ST_WARN;
		snprintf(hint, sizeof hint,
		         "No or wrong heartbeat on BCM23 (header 16 -> FPGA pin 39); layer 4 tests this line.");
	} else if (hb16 >= 0 && hb16 < 0.5) {
		st = ST_WARN;
		snprintf(hint, sizeof hint,
		         "No heartbeat on BCM16 (header 36 -> FPGA pin 46); layer 4 tests this line.");
	}
	report_set(r, st, msg, hint);
	return r->st;
}

/* ================================================================ laag 4 */

struct pinfo {
	unsigned    bcm;
	int         header;
	int         fpga;
	const char *name;
	int         optional;   /* alleen met --i2c */
};

static const struct pinfo pins[] = {
	/* SDA/SCL gaan alleen naar FPGA-pin 119/115 (IO-13/14) als die op de
	 * uitbreidingsconnector zijn doorverbonden ("Option I2C by FPGA"). */
	{  2,  3, 119, "SDA (IO-13)", 1 },
	{  3,  5, 115, "SCL (IO-14)", 1 },
	{  4,  7,  55, "tx_clk"       , 0 },
	{  5, 29,  32, "tx_data"      , 0 },
	{ 12, 32,  49, "tx_ready"     , 0 },
	{ 13, 33,  13, "cwr/DATA0"    , 0 },
	{ 16, 36,  46, "heartbeat AD" , 0 },
	{ 17, 11, 113, "cwl"          , 0 },
	{ 18, 12,  33, "rx_data0"     , 0 },
	{ 19, 35,  44, "rx_data1"     , 0 },
	{ 20, 38,  43, "rx_data2"     , 0 },
	{ 21, 40,  42, "rx_data3"     , 0 },
	{ 23, 16,  39, "heartbeat Pi" , 0 },
	{ 25, 22,  31, "rx_samples"   , 0 },
};
#define NPINS (sizeof pins / sizeof pins[0])

struct pinres {
	unsigned errs, tests;
	unsigned seen0, seen1;     /* aantal keer 0/1 gezien bij verwachte 1/0 */
	unsigned exp1, exp0;
	uint32_t partners;         /* BCM-masker van lijnen die meebewegen */
};

static uint32_t req_to_bcm(uint64_t v, const unsigned *idx, unsigned n)
{
	uint32_t b = 0;
	for (unsigned i = 0; i < n; i++)
		if ((v >> i) & 1)
			b |= 1u << pins[idx[i]].bcm;
	return b;
}

static uint64_t bcm_to_req(uint32_t b, const unsigned *idx, unsigned n)
{
	uint64_t v = 0;
	for (unsigned i = 0; i < n; i++)
		if ((b >> pins[idx[i]].bcm) & 1)
			v |= 1ull << i;
	return v;
}

/* Verwerkt één patroon: driven = lijnen die gestuurd worden (BCM-masker),
 * pat = gestuurde waarde, got = gelezen waarde, single = de ene lijn die in
 * dit walking-patroon afwijkt (-1 als n.v.t.). */
static void tally(struct pinres *res, const unsigned *idx, unsigned n, uint32_t driven,
                  uint32_t pat, uint32_t got, int single)
{
	for (unsigned i = 0; i < n; i++) {
		unsigned b = pins[idx[i]].bcm;
		struct pinres *p = &res[idx[i]];
		if (!((driven >> b) & 1))
			continue;
		int exp = (pat >> b) & 1, g = (got >> b) & 1;
		p->tests++;
		if (exp) p->exp1++; else p->exp0++;
		if (exp != g) {
			p->errs++;
			if (exp) p->seen0++; else p->seen1++;
			if (single >= 0 && (unsigned)single != b)
				p->partners |= 1u << single;
		}
	}
}

enum status layer4_pins(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "4", "Pi pins");
	struct pinres res[NPINS];
	unsigned idx[NPINS], n = 0;
	unsigned bcmlist[NPINS];
	char busy[96] = "";
	gpio_req_t req = { .fd = -1 };
	uint64_t v;
	uint32_t got;
	int e;

	if (need_v02(c, r) != ST_PASS)
		return ST_FAIL;
	memset(res, 0, sizeof res);
	ps_release_lines();

	/* Welke lijnen zijn vrij? (I2C of een overlay kan er een paar bezet houden.) */
	for (unsigned i = 0; i < NPINS; i++) {
		gpio_req_t t = { .fd = -1 };
		if (pins[i].optional && !c->opt->test_i2c)
			continue;
		if (gpio_req_open(&t, &pins[i].bcm, 1, GPIO_IN_NOBIAS, 0) == 0) {
			gpio_req_close(&t);
			idx[n] = i;
			bcmlist[n++] = pins[i].bcm;
		} else {
			size_t l = strlen(busy);
			snprintf(busy + l, sizeof busy - l, "%sBCM%u", l ? ", " : "", pins[i].bcm);
		}
	}
	if (busy[0])
		report_value(r, "busy_skipped", "%s", busy);
	if (n == 0) {
		report_set(r, ST_FAIL, "no line free", "An overlay or program keeps the lines busy.");
		return r->st;
	}
	if ((e = gpio_req_open(&req, bcmlist, n, GPIO_IN_NOBIAS, 0))) {
		report_set(r, ST_FAIL, "requesting the lines failed", NULL);
		return r->st;
	}

	uint32_t usable = 0;
	for (unsigned i = 0; i < n; i++)
		usable |= 1u << pins[idx[i]].bcm;
	uint32_t a_lines = usable & PIN_OUTMASK;   /* FPGA -> Pi */
	uint32_t b_lines = usable & PIN_MASK;      /* Pi -> FPGA */

	/* --- A: FPGA stuurt, Pi leest --- */
	reg_write(0, REG_PIN_IO, 0);
	reg_write(0, REG_PIN_DIR, a_lines);
	reg_write(0, REG_CTRL, CTRL_PINTEST);
	for (int walk0 = 0; walk0 < 2; walk0++) {
		for (unsigned b = 0; b < 32; b++) {
			if (!((a_lines >> b) & 1))
				continue;
			uint32_t pat = walk0 ? (a_lines & ~(1u << b)) : (1u << b);
			reg_write(0, REG_PIN_IO, pat);
			hal_sleep_us(200);
			gpio_req_get(&req, &v);
			got = req_to_bcm(v, idx, n);
			tally(res, idx, n, a_lines, pat, got, (int)b);
			if ((got & a_lines) != pat)   /* alleen afwijkingen tonen */
				vlog("A %s BCM%-2u: send 0x%08X read 0x%08X", walk0 ? "w0" : "w1", b, pat, got & a_lines);
		}
	}

	/* --- B: Pi stuurt, FPGA leest --- */
	reg_write(0, REG_PIN_DIR, 0);            /* eerst de FPGA los */
	hal_sleep_us(200);
	gpio_req_mode(&req, GPIO_OUT, 0);
	for (int walk0 = 0; walk0 < 2; walk0++) {
		for (unsigned b = 0; b < 32; b++) {
			if (!((b_lines >> b) & 1))
				continue;
			uint32_t pat = walk0 ? (b_lines & ~(1u << b)) : (1u << b);
			gpio_req_set(&req, bcm_to_req(pat, idx, n), (n >= 64) ? ~0ull : ((1ull << n) - 1));
			hal_sleep_us(200);
			reg_read(0, REG_PIN_IO, &got);
			tally(res, idx, n, b_lines, pat, got, (int)b);
			if ((got & b_lines) != pat)   /* alleen afwijkingen tonen */
				vlog("B %s BCM%-2u: send 0x%08X read 0x%08X", walk0 ? "w0" : "w1", b, pat, got & b_lines);
		}
	}
	gpio_req_mode(&req, GPIO_IN_NOBIAS, 0);
	gpio_req_close(&req);
	reg_write(0, REG_CTRL, 0);                /* heartbeats weer aan */

	/* --- Beoordeling per lijn --- */
	unsigned nbad = 0;
	char msg[160] = "";
	for (unsigned k = 0; k < n; k++) {
		unsigned i = idx[k];
		struct pinres *p = &res[i];
		if (!p->errs)
			continue;
		nbad++;
		char what[96];
		if (p->seen0 == p->exp1 && p->seen1 == 0 && p->exp1)
			snprintf(what, sizeof what, "always reads 0 (stuck low or open)");
		else if (p->seen1 == p->exp0 && p->seen0 == 0 && p->exp0)
			snprintf(what, sizeof what, "always reads 1 (stuck high or open)");
		else if (p->partners) {
			size_t l = (size_t)snprintf(what, sizeof what, "follows");
			for (unsigned b = 0; b < 32 && l < sizeof what; b++)
				if ((p->partners >> b) & 1)
					l += (size_t)snprintf(what + l, sizeof what - l, " BCM%u", b);
			if (l < sizeof what)
				snprintf(what + l, sizeof what - l, " (short?)");
		} else
			snprintf(what, sizeof what, "unreliable, %u of %u wrong (open?)", p->errs, p->tests);

		char key[16];
		snprintf(key, sizeof key, "BCM%u", pins[i].bcm);
		report_value(r, key, "header %d -> FPGA pin %d (%s): %s",
		             pins[i].header, pins[i].fpga, pins[i].name, what);
		size_t l = strlen(msg);
		if (l < sizeof msg - 40)
			snprintf(msg + l, sizeof msg - l, "%sBCM%u %s", l ? "; " : "", pins[i].bcm, what);
	}

	if (nbad) {
		char m2[160];
		snprintf(m2, sizeof m2, "%u of %u lines wrong: %s", nbad, n, msg);
		report_set(r, ST_FAIL, m2,
		           "Measure the named lines between header pin and FPGA pin: open, solder bridge to a "
		           "neighbouring pin or to GND/3V3. Details per line in the report (-j).");
	} else if (busy[0]) {
		snprintf(msg, sizeof msg, "%u lines ok, %s busy and skipped", n, busy);
		report_set(r, ST_WARN, msg,
		           "Switch off I2C or the overlay that uses these lines to test them too.");
	} else {
		snprintf(msg, sizeof msg, "all %u lines ok in both directions", n);
		report_set(r, ST_PASS, msg, NULL);
	}
	return r->st;
}
