/* radioberry-diag: FPGA laden via passive serial (Cyclone 10 LP), met diagnose.
 *
 * Volgorde zoals de radioberry-driver (rb2-load-fpga.c), maar elke stap wordt
 * gecontroleerd en getimed, zodat een fout naar een lijn of voeding wijst.
 * Bits gaan LSB eerst; de FPGA samplet DATA0 op de stijgende flank van DCLK. */
#include "fpga_load.h"
#include "hal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static gpio_req_t r_nconfig = { .fd = -1 };
static gpio_req_t r_clkdata = { .fd = -1 };   /* bit 0 = DATA0, bit 1 = DCLK */
static gpio_req_t r_status  = { .fd = -1 };   /* bit 0 = NSTATUS, bit 1 = CONF_DONE */

enum { L_DATA = 1u << 0, L_DCLK = 1u << 1 };

int ps_open(void)
{
	const unsigned nconfig[] = { BCM_NCONFIG };
	const unsigned clkdata[] = { BCM_DATA0, BCM_DCLK };
	const unsigned status[]  = { BCM_NSTATUS, BCM_CONF_DONE };
	int e;

	/* Status eerst, als ingang: de 10k pull-ups R301/R302 zitten op het board. */
	if ((e = gpio_req_open(&r_status, status, 2, GPIO_IN_NOBIAS, 0)))
		return e;
	/* NCONFIG hoog houden: de RP1 heeft na reset vaak een pull-down op deze pin,
	 * en een zwevende of lage NCONFIG zet de FPGA in reset. */
	if ((e = gpio_req_open(&r_nconfig, nconfig, 1, GPIO_OUT, 1)))
		goto fail;
	if ((e = gpio_req_open(&r_clkdata, clkdata, 2, GPIO_IN_NOBIAS, 0)))
		goto fail;
	return 0;
fail:
	ps_close();
	return e;
}

void ps_close(void)
{
	if (r_clkdata.fd >= 0) {
		gpio_req_mode(&r_clkdata, GPIO_IN_NOBIAS, 0);
		gpio_req_close(&r_clkdata);
	}
	if (r_nconfig.fd >= 0) {
		/* Bij het loslaten een pull-up laten staan, zodat de geladen gateware
		 * blijft draaien. Of de kernel de bias na het sluiten behoudt, hangt
		 * van de driver af; zie README. */
		gpio_req_mode(&r_nconfig, GPIO_IN_PULLUP, 0);
		gpio_req_close(&r_nconfig);
	}
	gpio_req_close(&r_status);
}

void ps_release_lines(void)
{
	if (r_clkdata.fd >= 0) {
		gpio_req_mode(&r_clkdata, GPIO_IN_NOBIAS, 0);
		gpio_req_close(&r_clkdata);
	}
}

int ps_status(int *nstatus, int *conf_done)
{
	uint64_t v;
	int e = gpio_req_get(&r_status, &v);
	if (e)
		return e;
	*nstatus = (int)(v & 1);
	*conf_done = (int)((v >> 1) & 1);
	return 0;
}

int ps_debug_lines(int *data_up, int *data_dn, int *dclk_up, int *dclk_dn)
{
	uint64_t up, dn;
	int e;
	if ((e = gpio_req_mode(&r_clkdata, GPIO_IN_PULLUP, 0)))
		return e;
	hal_sleep_us(500);
	if ((e = gpio_req_get(&r_clkdata, &up)))
		return e;
	if ((e = gpio_req_mode(&r_clkdata, GPIO_IN_PULLDOWN, 0)))
		return e;
	hal_sleep_us(500);
	if ((e = gpio_req_get(&r_clkdata, &dn)))
		return e;
	*data_up = (int)(up & L_DATA ? 1 : 0);
	*dclk_up = (int)(up & L_DCLK ? 1 : 0);
	*data_dn = (int)(dn & L_DATA ? 1 : 0);
	*dclk_dn = (int)(dn & L_DCLK ? 1 : 0);
	return gpio_req_mode(&r_clkdata, GPIO_IN_NOBIAS, 0);
}

/* Wacht tot NSTATUS == want; geeft de wachttijd in us of -1 bij timeout. */
static double wait_nstatus(int want, unsigned timeout_us)
{
	uint64_t t0 = hal_now_ns();
	for (;;) {
		int ns, cd;
		if (ps_status(&ns, &cd) == 0 && ns == want)
			return (double)(hal_now_ns() - t0) / 1000.0;
		if (hal_now_ns() - t0 > (uint64_t)timeout_us * 1000u)
			return -1.0;
		hal_sleep_us(5);
	}
}

static int clock_byte(uint8_t b)
{
	int e;
	for (int i = 0; i < 8; i++) {
		uint64_t d = (b >> i) & 1 ? L_DATA : 0;
		if ((e = gpio_req_set(&r_clkdata, d, L_DATA | L_DCLK)))          /* DCLK laag + data */
			return e;
		if ((e = gpio_req_set(&r_clkdata, d | L_DCLK, L_DATA | L_DCLK))) /* DCLK hoog: sample */
			return e;
	}
	return 0;
}

static int read_file(const char *path, uint8_t **buf, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -errno;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n <= 0) {
		fclose(f);
		return -EINVAL;
	}
	*buf = malloc((size_t)n);
	if (!*buf) {
		fclose(f);
		return -ENOMEM;
	}
	if (fread(*buf, 1, (size_t)n, f) != (size_t)n) {
		free(*buf);
		fclose(f);
		return -EIO;
	}
	fclose(f);
	*len = (size_t)n;
	return 0;
}

#define FAIL(stg, ...) do { res->stage = (stg); snprintf(res->msg, sizeof res->msg, __VA_ARGS__); goto out; } while (0)
#define HINT(...)      snprintf(res->hint, sizeof res->hint, __VA_ARGS__)

int ps_load_file(const char *path, struct ps_result *res)
{
	uint8_t *buf = NULL;
	size_t len = 0;
	int ns = 1, cd = 0, e;

	memset(res, 0, sizeof *res);
	res->t_nstatus_low_us = res->t_nstatus_high_us = -1.0;

	if ((e = read_file(path, &buf, &len))) {
		HINT("Build the test gateware (gateware/Makefile) or give the directory with --images.");
		FAIL(PS_ERR_FILE, "cannot read %s (%s)", path, strerror(-e));
	}
	res->bytes = len;

	/* 1. FPGA in reset: NCONFIG laag, DCLK en DATA0 laag als uitgang. */
	if ((e = gpio_req_mode(&r_clkdata, GPIO_OUT, 0)) || (e = gpio_set1(&r_nconfig, 0))) {
		HINT("Line busy? Check that the radioberry driver is not loaded.");
		FAIL(PS_ERR_GPIO, "cannot drive DCLK/DATA0/NCONFIG (%s)", strerror(-e));
	}

	res->t_nstatus_low_us = wait_nstatus(0, 10000);
	if (res->t_nstatus_low_us < 0) {
		ps_status(&ns, &cd);
		HINT("The FPGA does not respond to NCONFIG. Check the FPGA supplies (1V2 IC204, 2V5 IC201, "
		     "3V3 IC203), NCONFIG (header 13 -> FPGA pin 14) and NSTATUS (header 37 -> FPGA pin 9, "
		     "pull-up R302).");
		FAIL(PS_ERR_NSTATUS_NO_LOW, "NSTATUS stays %d with NCONFIG low (CONF_DONE=%d)", ns, cd);
	}
	hal_sleep_us(100);
	ps_status(&ns, &cd);
	if (cd) {
		HINT("CONF_DONE (header 15 -> FPGA pin 92) is stuck high or open; the pull-up R301 pulls an "
		     "open line high.");
		FAIL(PS_ERR_CONFDONE_HIGH, "CONF_DONE high while the FPGA is in reset");
	}

	/* 2. Reset loslaten: NSTATUS moet weer hoog worden. */
	hal_sleep_us(1000);
	gpio_set1(&r_nconfig, 1);
	res->t_nstatus_high_us = wait_nstatus(1, 100000);
	if (res->t_nstatus_high_us < 0) {
		HINT("The FPGA stays in reset. Measure 1V2 (IC204) and 2V5 (IC201); check NSTATUS for a short "
		     "to GND.");
		FAIL(PS_ERR_NSTATUS_NO_HIGH, "NSTATUS stays low after NCONFIG high");
	}
	hal_sleep_us(10);

	/* 3. Bitstream inklokken; regelmatig NSTATUS controleren. */
	uint64_t t0 = hal_now_ns();
	for (size_t i = 0; i < len; i++) {
		if ((e = clock_byte(buf[i]))) {
			res->fail_offset = i;
			HINT("GPIO error during loading.");
			FAIL(PS_ERR_GPIO, "writing DCLK/DATA0 failed at byte %zu (%s)", i, strerror(-e));
		}
		if ((i & 0xFFF) == 0xFFF) {
			ps_status(&ns, &cd);
			if (!ns) {
				res->fail_offset = i;
				HINT("Configuration error reported by the FPGA: wrong image for this device (CL016/CL025) or "
				     "bit errors on DATA0 (header 33 -> pin 13) or DCLK (header 18 -> pin 12).");
				FAIL(PS_ERR_NSTATUS_DURING, "NSTATUS low during loading, around byte %zu of %zu", i, len);
			}
		}
	}

	/* 4. CONF_DONE moet hoog worden; zo nodig nog wat extra klokken. */
	for (int extra = 0; extra < 1000; extra++) {
		ps_status(&ns, &cd);
		if (cd || !ns)
			break;
		clock_byte(0xFF);
	}
	res->load_s = (double)(hal_now_ns() - t0) / 1e9;
	ps_status(&ns, &cd);
	if (!ns) {
		res->fail_offset = len;
		HINT("Configuration error (CRC or device ID): wrong image for this device (CL016/CL025) or "
		     "bit errors on DATA0/DCLK.");
		FAIL(PS_ERR_NSTATUS_DURING, "NSTATUS low after the complete bitstream");
	}
	if (!cd) {
		HINT("Bitstream accepted but not completed: check DATA0 (header 33 -> pin 13) and DCLK "
		     "(header 18 -> pin 12) for an open, and that the .rbf is for Cyclone 10 LP.");
		FAIL(PS_ERR_CONFDONE_LOW, "CONF_DONE stays low after %zu bytes", len);
	}

	/* 5. Initialisatie: een paar extra klokken (onschadelijk) en even wachten. */
	for (int i = 0; i < 8; i++)
		clock_byte(0xFF);
	gpio_req_mode(&r_clkdata, GPIO_IN_NOBIAS, 0);
	hal_sleep_us(20000);
	ps_status(&ns, &cd);
	if (!ns || !cd) {
		HINT("The FPGA drops out after loading: supply unstable or NCONFIG not stable high.");
		FAIL(PS_ERR_AFTER, "after loading NSTATUS=%d CONF_DONE=%d", ns, cd);
	}

	res->stage = PS_OK;
	snprintf(res->msg, sizeof res->msg, "%zu bytes in %.1f s", len, res->load_s);

out:
	if (res->stage != PS_OK && r_clkdata.fd >= 0)
		gpio_req_mode(&r_clkdata, GPIO_IN_NOBIAS, 0);
	if (res->stage != PS_OK && r_nconfig.fd >= 0)
		gpio_set1(&r_nconfig, 1);
	free(buf);
	return res->stage == PS_OK ? 0 : -1;
}
