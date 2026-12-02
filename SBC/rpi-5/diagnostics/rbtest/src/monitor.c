/* rbtest --monitor: de AD9866-klok continu bewaken.
 *
 * Bedoeld om wiebelende en thermische verbindingen te vinden: de AD9866 wordt
 * een keer ingesteld zoals in laag 5 (PLL x4, CLKOUT1 76,8 MHz) en daarna
 * meet rbtest elke seconde:
 *   - CLKOUT1 op FPGA-pin 53 en RXCLK op pin 71 (gate 1 s op de Pi-klok);
 *   - de SPI naar de AD9866: schrijven en teruglezen van reg 0x08 via SDO;
 *   - of reg 0x04 nog 0x36 is. Zo niet, dan is de AD9866 herstart (voeding
 *     of RESET even weg) en zet rbtest hem opnieuw goed.
 * Elke verandering van toestand wordt gemeld. Stoppen met Ctrl-C; daarna
 * volgt een samenvatting. Koel of verwarm de chip terwijl dit loopt. */
#include "layers.h"
#include "regs.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int ad9866_write(unsigned addr, unsigned val);     /* uit layers_p3.c */
int ad9866_read(unsigned addr, unsigned *val);
int ad9866_measure(struct ctx *c, double *f53, double *f71);

#define F_TCXO    38400000.0
#define F_CLKOUT1 76800000.0

enum mstate { M_OK, M_RESET, M_NOCLK, M_FREQ, M_NOSPI, M_NOMEAS };

static const char *state_name[] = {
	[M_OK]     = "OK",
	[M_RESET]  = "AD9866 RESTARTED",
	[M_NOCLK]  = "NO CLOCK",
	[M_FREQ]   = "WRONG CLOCK",
	[M_NOSPI]  = "NO SPI",
	[M_NOMEAS] = "MEASUREMENT FAILED",
};

static volatile sig_atomic_t stop;

static void on_sigint(int sig)
{
	(void)sig;
	stop = 1;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void ad_init(void)
{
	ad9866_write(0x04, 0x36);   /* PLL x4, ADC-klok uit PLL */
	ad9866_write(0x06, 0x14);   /* CLKOUT2 uit, CLKOUT1 /2 */
	ad9866_write(0x00, 0x80);   /* 4-wire: leesdata op SDO */
}

/* Schrijft en leest reg 0x08 terug; 1 = SPI ok. */
static int spi_probe(unsigned pat)
{
	unsigned rd = 0x1FF;
	ad9866_write(0x00, 0x80);
	ad9866_write(0x08, pat);
	ad9866_read(0x08, &rd);
	ad9866_write(0x08, 0x80);
	return rd == pat;
}

static int near(double f, double nominal, double rel)
{
	return fabs(f - nominal) <= nominal * rel;
}

int monitor_run(struct ctx *c)
{
	if (!c->spi_ok || c->f_pi < 1e6) {
		printf("monitor: SPI or Pi clock does not work (layer 2/3), monitor cannot start\n");
		return 1;
	}
	if (c->gw_minor < 3) {
		printf("monitor: gateware v0.%d is too old, v0.3 or newer needed\n", c->gw_minor);
		return 1;
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_sigint;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	/* Een keer resetten en instellen, net als laag 5. TXQUIET laag: TX stil. */
	reg_write(0, REG_CTRL, 0);
	reg_write(0, REG_AD_PINS, AD_PIN_MODE);
	hal_sleep_us(2000);
	reg_write(0, REG_AD_PINS, AD_PIN_MODE | AD_PIN_RESETN);
	hal_sleep_us(20000);
	ad_init();
	hal_sleep_us(10000);

	printf("\nmonitor: AD9866 set to CLKOUT1 76.8 MHz. One measurement per second; stop with Ctrl-C.\n");
	printf("Cool or warm the AD9866 and watch when the state changes.\n\n");
	printf("   time   pin 53 CLKOUT1    pin 71 RXCLK     SPI   state\n");

	double t0 = now_s(), t_state = t0;
	enum mstate prev = M_NOMEAS;
	int first = 1;
	unsigned n = 0, n_ok = 0, drops = 0, restarts = 0, spi_fail = 0;
	double fmin = 1e12, fmax = 0;
	unsigned pat = 0x55;

	while (!stop) {
		double f53 = 0, f71 = 0;
		int meas_ok = ad9866_measure(c, &f53, &f71) == 0;
		if (stop)
			break;
		int spi = spi_probe(pat);
		pat ^= 0xFF;   /* 0x55 en 0xAA om en om */
		unsigned r04 = 0x1FF;
		ad9866_read(0x04, &r04);

		enum mstate st;
		if (!meas_ok)
			st = M_NOMEAS;
		else if (spi && r04 != 0x36)
			st = M_RESET;
		else if (near(f53, F_CLKOUT1, 0.001))
			st = spi ? M_OK : M_NOSPI;
		else if (f53 < 1e6)
			st = spi ? M_NOCLK : M_NOSPI;
		else if (near(f53, F_TCXO, 0.01))
			st = M_RESET;
		else
			st = M_FREQ;

		n++;
		if (!spi)
			spi_fail++;
		if (st == M_OK) {
			n_ok++;
			if (f53 < fmin) fmin = f53;
			if (f53 > fmax) fmax = f53;
		}

		double t = now_s() - t0;
		printf("%6.0f s  %10.6f MHz  %10.6f MHz  %-4s  %s",
		       t, f53 / 1e6, f71 / 1e6, spi ? "ok" : "FAIL", state_name[st]);
		if (!first && st != prev) {
			printf("   <-- after %.0f s %s", now_s() - t_state, state_name[prev]);
			t_state = now_s();
			if (prev == M_OK)
				drops++;
		}
		printf("\n");
		fflush(stdout);
		if (first) {
			first = 0;
			t_state = now_s();
		}
		prev = st;

		if (st == M_RESET) {
			/* De AD9866 staat weer op de reset-waarden: opnieuw instellen. */
			restarts++;
			printf("         reg 0x04 = 0x%02X (should be 0x36): AD9866 set up again\n", r04);
			ad_init();
			hal_sleep_us(10000);
		}
	}

	double tot = now_s() - t0;
	printf("\nmonitor stopped after %.0f s, %u measurements\n", tot, n);
	printf("  OK:                %u of %u measurements\n", n_ok, n);
	printf("  clock lost:        %u times\n", drops);
	printf("  AD9866 restarted:  %u times\n", restarts);
	printf("  SPI errors:        %u times\n", spi_fail);
	if (n_ok)
		printf("  CLKOUT1:           %.6f .. %.6f MHz (%+.1f .. %+.1f ppm vs. Pi)\n",
		       fmin / 1e6, fmax / 1e6,
		       (fmin - F_CLKOUT1) / F_CLKOUT1 * 1e6, (fmax - F_CLKOUT1) / F_CLKOUT1 * 1e6);
	if (n && n_ok == n)
		printf("  verdict: clock stable the whole time\n");
	else if (drops || restarts)
		printf("  verdict: the clock drops out; if that happened while cooling or warming, it is a "
		       "heat-sensitive joint (EPAD or a pin)\n");

	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	return (n && n_ok == n) ? 0 : 1;
}
