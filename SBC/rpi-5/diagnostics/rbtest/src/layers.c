/* radioberry-diag: testlagen 0-2 (fase 1). */
#include "layers.h"
#include "fpga_load.h"
#include "regs.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* ================================================================ laag 0 */

enum status layer0_prepare(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "0", "preparation");
	int e;

	if (access("/sys/module/radioberry", F_OK) == 0) {
		report_set(r, ST_FAIL, "radioberry driver is still loaded",
		           "rbtest could not stop the driver. Do it by hand: sudo systemctl stop radioberry && sudo "
		           "modprobe -r radioberry. If that does not work, boot the Pi without the line "
		           "dtoverlay=radioberry in config.txt.");
		return r->st;
	}

	if ((e = hal_init(c->opt->gpiochip))) {
		report_set(r, ST_FAIL, "no RP1 gpiochip found",
		           "Is this a Raspberry Pi 5? Otherwise give the chip with --gpiochip /dev/gpiochipN. "
		           "Permissions: run as root or add the user to the gpio group.");
		report_value(r, "errno", "%s", strerror(-e));
		return r->st;
	}
	c->hal_ok = 1;
	snprintf(c->rep->gpiochip, sizeof c->rep->gpiochip, "%s (%s)", hal_chip_path(), hal_chip_label());
	report_value(r, "gpiochip", "%s", c->rep->gpiochip);
	if (c->rep->driver[0])
		report_value(r, "radioberry_driver", "%s", c->rep->driver);

	if ((e = ps_open())) {
		report_set(r, ST_FAIL, "configuration lines not available",
		           e == -EBUSY
		           ? "BCM13/22/24/26/27 are busy: the radioberry overlay or another program uses them."
		           : "Cannot request the GPIO lines; check the permissions.");
		report_value(r, "errno", "%s", strerror(-e));
		return r->st;
	}
	c->ps_ok = 1;

	int ns, cd;
	ps_status(&ns, &cd);
	report_value(r, "nstatus_idle", "%d", ns);
	report_value(r, "conf_done_idle", "%d", cd);

	/* DATA0 en DCLK met de interne pull-up en pull-down van de Pi bekijken.
	 * Een lijn die bij pull-up laag blijft, is vrijwel zeker kortgesloten naar GND. */
	int du, dd, cu, cdn;
	enum status st = ST_PASS;
	char msg[160] = "lines free";
	char hint[320] = "";

	if (ps_debug_lines(&du, &dd, &cu, &cdn) == 0) {
		report_value(r, "data0_pullup_pulldown", "%d/%d", du, dd);
		report_value(r, "dclk_pullup_pulldown", "%d/%d", cu, cdn);
		if (!du || !cu) {
			st = ST_WARN;
			snprintf(msg, sizeof msg, "%s stays low with pull-up", !du ? "DATA0" : "DCLK");
			snprintf(hint, sizeof hint,
			         "Possible short to GND: DATA0 = header 33 -> FPGA pin 13 (also CW-R), DCLK = header 18 "
			         "-> FPGA pin 12. Layer 1 shows whether loading still works.");
		}
	}
	if (!ns && st == ST_PASS) {
		st = ST_WARN;
		snprintf(msg, sizeof msg, "NSTATUS is low at rest");
		snprintf(hint, sizeof hint,
		         "The FPGA reports an error or is in reset; layer 1 puts it back into configuration.");
	}
	if (cd && st == ST_PASS)
		snprintf(msg, sizeof msg, "lines free; FPGA was already configured");

	report_set(r, st, msg, hint);
	return r->st;
}

/* ================================================================ laag 1 */

static void image_path(char *buf, size_t n, const struct options *o, const char *variant)
{
	snprintf(buf, n, "%s/rbdiag_%s.rbf", o->images_dir, variant);
}

static int recoverable(enum ps_stage s)
{
	/* Alleen bij deze fouten heeft het zin het andere image te proberen. */
	return s == PS_ERR_NSTATUS_DURING || s == PS_ERR_CONFDONE_LOW;
}

enum status layer1_load(struct ctx *c)
{
	struct result *r  = report_begin(c->rep, "1", "loading the FPGA");
	struct result *rb = report_begin(c->rep, "1b", "device");
	struct ps_result pr[2];
	const char *variants[2] = { "cl016", "cl025" };
	int order[2] = { 0, 1 }, tries = 2;
	char path[512];

	if (!c->ps_ok) {
		report_set(r, ST_SKIP, "layer 0 did not pass", NULL);
		return ST_FAIL;
	}
	if (!strcmp(c->opt->device, "cl016")) {
		tries = 1;
	} else if (!strcmp(c->opt->device, "cl025")) {
		order[0] = 1;
		tries = 1;
	}

	for (int t = 0; t < tries; t++) {
		int v = order[t];
		image_path(path, sizeof path, c->opt, variants[v]);
		printf("     ... loading %s\n", path);
		fflush(stdout);
		int ok = ps_load_file(path, &pr[t]) == 0;

		if (pr[t].t_nstatus_low_us >= 0)
			report_value(r, "t_nconfig_to_nstatus_low_us", "%.0f", pr[t].t_nstatus_low_us);
		if (pr[t].t_nstatus_high_us >= 0)
			report_value(r, "t_nconfig_to_nstatus_high_us", "%.0f", pr[t].t_nstatus_high_us);

		if (ok) {
			c->is_cl025 = v;
			snprintf(c->rep->device, sizeof c->rep->device, "10%s", v ? "CL025" : "CL016");
			report_value(r, "image", "%s", path);
			report_value(r, "load_s", "%.1f", pr[t].load_s);
			report_set(r, ST_PASS, pr[t].msg, NULL);
			char m[96];
			snprintf(m, sizeof m, "%s%s", c->rep->device,
			         t > 0 ? " (CL016 image refused, CL025 image loaded)" : "");
			report_set(rb, ST_PASS, m, NULL);
			return ST_PASS;
		}

		report_value(r, t ? "error_2" : "error_1", "%s: %s", variants[v], pr[t].msg);
		if (!recoverable(pr[t].stage) || t + 1 == tries) {
			report_set(r, ST_FAIL, pr[t].msg, pr[t].hint);
			if (tries == 2 && t == 1)
				report_set(r, ST_FAIL, "neither image loads",
				           "Both images are refused: probably bit errors on DATA0 (header 33 -> pin 13) or DCLK "
				           "(header 18 -> pin 12), or damaged .rbf files.");
			report_set(rb, ST_SKIP, "unknown", NULL);
			return ST_FAIL;
		}
	}
	return ST_FAIL;   /* niet bereikbaar */
}

/* ================================================================ laag 2 */

static int reg_xfer(int ce, int read, unsigned addr, uint32_t wval, uint32_t *rval)
{
	uint8_t tx[SPI_FRAME_LEN], rx[SPI_FRAME_LEN] = { 0 };
	tx[0] = (uint8_t)((read ? SPI_CMD_READ : 0) | (addr & 0x7F));
	tx[1] = (uint8_t)(wval >> 24);
	tx[2] = (uint8_t)(wval >> 16);
	tx[3] = (uint8_t)(wval >> 8);
	tx[4] = (uint8_t)wval;
	int e = spi_xfer(ce, tx, rx, sizeof tx);
	if (rval)
		*rval = ((uint32_t)rx[1] << 24) | ((uint32_t)rx[2] << 16) |
		        ((uint32_t)rx[3] << 8) | rx[4];
	return e;
}

int reg_read(int ce, unsigned addr, uint32_t *v)  { return reg_xfer(ce, 1, addr, 0, v); }
int reg_write(int ce, unsigned addr, uint32_t v)  { return reg_xfer(ce, 0, addr, v, NULL); }

static const char *spi_lines_hint =
	"SPI lines: SCLK header 23 -> FPGA pin 58, MOSI 19 -> 60, MISO 21 -> 59, CE0 24 -> 51, "
	"CE1 26 -> 50.";

enum status layer2_spi(struct ctx *c)
{
	struct result *r = report_begin(c->rep, "2", "SPI registers");
	char msg[160], hint[320];
	uint32_t v;
	int e;

	if (c->is_cl025 < 0) {
		report_set(r, ST_SKIP, "FPGA not loaded", NULL);
		return ST_FAIL;
	}
	if ((e = spi_init(c->opt->spi, c->opt->spi_hz))) {
		report_set(r, ST_FAIL, "SPI not available",
		           "For spidev: dtparam=spi=on in config.txt and the radioberry overlay off. For bit-bang "
		           "(--spi gpio): SPI0 must be off so that BCM7-11 are free.");
		report_value(r, "errno", "%s", strerror(-e));
		return r->st;
	}
	c->spi_ok = 1;
	snprintf(c->rep->spi_backend, sizeof c->rep->spi_backend, "%s", spi_backend_name());
	report_value(r, "backend", "%s", spi_backend_name());
	report_value(r, "spi_hz", "%u", c->opt->spi_hz);

	/* a. ID via beide chip-selects */
	for (int ce = 0; ce < 2; ce++) {
		if ((e = reg_read(ce, REG_ID, &v))) {
			snprintf(msg, sizeof msg, "SPI transfer on CE%d failed (%s)", ce, strerror(-e));
			report_set(r, ST_FAIL, msg, NULL);
			return r->st;
		}
		report_value(r, ce ? "id_ce1" : "id_ce0", "0x%08X", v);
		if (v == RB_MAGIC)
			continue;
		if (v == 0)
			snprintf(msg, sizeof msg, "ID via CE%d reads 0x00000000: MISO stays low", ce);
		else if (v == 0xFFFFFFFFu)
			snprintf(msg, sizeof msg, "ID via CE%d reads 0xFFFFFFFF: MISO high or floating", ce);
		else
			snprintf(msg, sizeof msg, "ID via CE%d: 0x%08X, expected 0x%08X (difference 0x%08X)",
			         ce, v, RB_MAGIC, v ^ RB_MAGIC);
		snprintf(hint, sizeof hint, "%s %s%s",
		         (v == 0 || v == 0xFFFFFFFFu)
		         ? "The FPGA does not answer: check MISO, SCLK and the CE in use."
		         : "Bit errors: try --spi-hz 100000; if it stays, check SCLK and MISO.",
		         spi_lines_hint,
		         ce == 1 ? " CE0 does work, so look mainly at CE1." : "");
		report_set(r, ST_FAIL, msg, hint);
		return r->st;
	}

	/* b. Welke chip-select ziet de FPGA? */
	for (int ce = 0; ce < 2; ce++) {
		uint32_t expect = ce ? 0x1 : 0x2;   /* bit 1 = CE1, bit 0 = CE0; actief laag */
		reg_read(ce, REG_CESTAT, &v);
		report_value(r, ce ? "cestat_ce1" : "cestat_ce0", "0x%X", v & 3);
		if ((v & 3) != expect) {
			snprintf(msg, sizeof msg, "CE status via CE%d is %u%u, expected %u%u (CE1 CE0)",
			         ce, (v >> 1) & 1, v & 1, (expect >> 1) & 1, expect & 1);
			snprintf(hint, sizeof hint,
			         "A CE line is stuck low or CE0 and CE1 are shorted. %s", spi_lines_hint);
			report_set(r, ST_FAIL, msg, hint);
			return r->st;
		}
	}

	/* c. Versie en device */
	reg_read(0, REG_VERSION, &v);
	c->gw_minor = (int)(v & 0xFF);
	report_value(r, "version", "%u.%u%s", (v >> 8) & 0xFF, v & 0xFF, v & VERSION_CL025 ? " (CL025)" : " (CL016)");
	if (!!(v & VERSION_CL025) != !!c->is_cl025) {
		report_set(r, ST_FAIL, "VERSION register does not match the loaded image",
		           "The FPGA runs a different gateware than just loaded; load again.");
		return r->st;
	}

	/* d. Scratch: schrijven via de ene CE, lezen via de andere */
	uint32_t pats[72];
	unsigned np = 0;
	for (int b = 0; b < 32; b++)
		pats[np++] = 1u << b;
	for (int b = 0; b < 32; b++)
		pats[np++] = ~(1u << b);
	pats[np++] = 0x55555555u;
	pats[np++] = 0xAAAAAAAAu;
	pats[np++] = 0x00000000u;
	pats[np++] = 0xFFFFFFFFu;
	pats[np++] = 0x12345678u;
	pats[np++] = 0xEDCBA987u;

	uint32_t errmask = 0;
	unsigned nerr = 0;
	for (unsigned i = 0; i < np; i++) {
		int wce = i & 1;
		reg_write(wce, REG_SCRATCH, pats[i]);
		reg_read(!wce, REG_SCRATCH, &v);
		if (v != pats[i]) {
			errmask |= v ^ pats[i];
			nerr++;
			vlog("scratch 0x%08X -> 0x%08X", pats[i], v);
		}
	}
	report_value(r, "scratch_patterns", "%u", np);
	report_value(r, "scratch_errors", "%u", nerr);
	if (nerr) {
		report_value(r, "scratch_error_bits", "0x%08X", errmask);
		snprintf(msg, sizeof msg, "scratch: %u of %u patterns wrong, error bits 0x%08X", nerr, np, errmask);
		snprintf(hint, sizeof hint,
		         "Reading works (ID is correct), writing does not: check MOSI (header 19 -> FPGA pin 60). "
		         "Also try --spi-hz 100000.");
		report_set(r, ST_FAIL, msg, hint);
		return r->st;
	}

	reg_read(0, REG_VERSION, &v);
	snprintf(msg, sizeof msg, "ID=RBT1 v%u.%u, CE0/CE1 ok, %u scratch patterns ok",
	         (v >> 8) & 0xFF, v & 0xFF, np);
	report_set(r, ST_PASS, msg, NULL);
	return r->st;
}

/* ================================================================ later */

enum status layer_todo(struct ctx *c, const char *id, const char *name, int phase)
{
	struct result *r = report_begin(c->rep, id, name);
	char m[64];
	snprintf(m, sizeof m, "not implemented yet (phase %d)", phase);
	report_set(r, ST_SKIP, m, NULL);
	return ST_SKIP;
}
