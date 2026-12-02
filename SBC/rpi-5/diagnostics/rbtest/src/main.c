/* rbtest: diagnose van een Radioberry-board op de Raspberry Pi 5.
 *
 * Loopt de testlagen in volgorde af en stopt bij de eerste FAIL (tenzij
 * --continue). Zie README.md en het plan voor de lagen. */
#include "fpga_load.h"
#include "hal.h"
#include "layers.h"
#include "regs.h"
#include "report.h"
#include "sysinfo.h"

#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *f)
{
	fprintf(f,
	"rbtest %s - diagnostics for a Radioberry board (Raspberry Pi 5)\n"
	"\n"
	"Usage: sudo rbtest [options]\n"
	"\n"
	"  -a, --all              all layers (default)\n"
	"  -l, --layer N          test up to and including layer N (0-8)\n"
	"  -c, --continue         do not stop at a FAIL\n"
	"  -j, --json FILE        write the report as JSON\n"
	"  -F, --forum            print a short summary to share at the end\n"
	"      --keep-driver-off  do not restart the Radioberry driver after the test\n"
	"  -i, --images DIR       directory with rbdiag_cl016.rbf and rbdiag_cl025.rbf\n"
	"  -d, --device TYPE      auto (default), cl016 or cl025\n"
	"  -s, --spi TYPE         auto (default), spidev or gpio\n"
	"  -f, --spi-hz HZ        SPI clock (default 1000000)\n"
	"  -g, --gpiochip PATH    gpiochip (default: search for pinctrl-rp1)\n"
	"      --i2c              also test BCM2/3 (only if SDA/SCL are wired to IO-13/14)\n"
	"  -r, --raw DIR          raw RX samples (per gain) as CSV in DIR\n"
	"      --ptt-external     layer 8 may switch PTT external (keys a connected amplifier!)\n"
	"      --interactive      layer 8 asks you to operate CW L/R, tip and ring\n"
	"      --tone MHZ         frequency of the TX test tone (default 7.1)\n"
	"  -m, --monitor          after layer 3, measure the AD9866 clock every second (Ctrl-C stops)\n"
	"      --tx-active        TX path on in layers 6 and 8: test tone, PTT internal and envelope\n"
	"                         (dummy load!)\n"
	"  -v, --verbose          more output\n"
	"  -V, --version          show the version\n"
	"  -h, --help             this help\n"
	"\n"
	"The Radioberry is open hardware and open software. Boards from other sellers\n"
	"are not supported by the designer. rbtest helps you find out yourself what is\n"
	"wrong; repairs are at your own cost and risk.\n",
	RBTEST_VERSION);
}

static const char *default_images_dir(void)
{
	static char dir[PATH_MAX];
	char exe[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0) {
		exe[n] = 0;
		snprintf(dir, sizeof dir, "%s/images", dirname(exe));
		if (access(dir, R_OK) == 0)
			return dir;
	}
	return "/usr/local/share/rbtest/images";
}

int main(int argc, char **argv)
{
	struct options opt = {
		.images_dir = NULL,
		.gpiochip   = NULL,
		.json_path  = NULL,
		.device     = "auto",
		.spi        = SPI_AUTO,
		.spi_hz     = 1000000,
		.only_layer = 8,
		.keep_going = 0,
		.tone_hz    = 7.1e6,
	};
	static const struct option lo[] = {
		{ "all",      no_argument,       0, 'a' },
		{ "layer",    required_argument, 0, 'l' },
		{ "continue", no_argument,       0, 'c' },
		{ "json",     required_argument, 0, 'j' },
		{ "images",   required_argument, 0, 'i' },
		{ "device",   required_argument, 0, 'd' },
		{ "spi",      required_argument, 0, 's' },
		{ "spi-hz",   required_argument, 0, 'f' },
		{ "gpiochip", required_argument, 0, 'g' },
		{ "i2c",      no_argument,       0, 'I' },
		{ "tx-active",no_argument,       0, 'T' },
		{ "tx-actief",no_argument,       0, 'T' },   /* oude Nederlandse namen blijven werken */
		{ "raw",      required_argument, 0, 'r' },
		{ "ptt-external", no_argument,   0, 'P' },
		{ "ptt-extern", no_argument,     0, 'P' },
		{ "interactive", no_argument,    0, 'K' },
		{ "interactief", no_argument,    0, 'K' },
		{ "tone",     required_argument, 0, 'O' },
		{ "toon",     required_argument, 0, 'O' },
		{ "monitor",  no_argument,       0, 'm' },
		{ "forum",    no_argument,       0, 'F' },
		{ "keep-driver-off", no_argument, 0, 'D' },
		{ "driver-uit", no_argument,     0, 'D' },
		{ "verbose",  no_argument,       0, 'v' },
		{ "version",  no_argument,       0, 'V' },
		{ "help",     no_argument,       0, 'h' },
		{ 0, 0, 0, 0 }
	};
	int ch;

	while ((ch = getopt_long(argc, argv, "al:cj:i:d:s:f:g:ITr:PKO:mFDvVh", lo, NULL)) != -1) {
		switch (ch) {
		case 'a': opt.only_layer = 8; break;
		case 'l': opt.only_layer = atoi(optarg); break;
		case 'c': opt.keep_going = 1; break;
		case 'j': opt.json_path = optarg; break;
		case 'i': opt.images_dir = optarg; break;
		case 'd': opt.device = optarg; break;
		case 's':
			if (!strcmp(optarg, "spidev"))    opt.spi = SPI_SPIDEV;
			else if (!strcmp(optarg, "gpio")) opt.spi = SPI_GPIO;
			else if (!strcmp(optarg, "auto")) opt.spi = SPI_AUTO;
			else { usage(stderr); return 2; }
			break;
		case 'f': opt.spi_hz = (unsigned)strtoul(optarg, NULL, 0); break;
		case 'g': opt.gpiochip = optarg; break;
		case 'I': opt.test_i2c = 1; break;
		case 'T': opt.tx_active = 1; break;
		case 'r': opt.raw_dir = optarg; break;
		case 'P': opt.ptt_extern = 1; break;
		case 'K': opt.interactive = 1; break;
		case 'O': opt.tone_hz = strtod(optarg, NULL) * 1e6; break;
		case 'm': opt.monitor = 1; break;
		case 'F': opt.forum = 1; break;
		case 'D': opt.driver_off = 1; break;
		case 'v': verbose = 1; break;
		case 'V': printf("rbtest %s\n", RBTEST_VERSION); return 0;
		case 'h': usage(stdout); return 0;
		default:  usage(stderr); return 2;
		}
	}
	if (strcmp(opt.device, "auto") && strcmp(opt.device, "cl016") && strcmp(opt.device, "cl025")) {
		usage(stderr);
		return 2;
	}
	if (opt.monitor) {
		opt.only_layer = 3;   /* laden, SPI en Pi-klok; daarna de monitor */
		opt.keep_going = 0;
	}
	if (!opt.images_dir)
		opt.images_dir = default_images_dir();

	static struct report rep;
	struct ctx c = { .opt = &opt, .rep = &rep, .is_cl025 = -1 };
	int failed = 0;

	printf("rbtest %s\n", RBTEST_VERSION);
	if (geteuid() != 0)
		printf("note: rbtest is not running as root; start it with sudo\n");

	sysinfo_collect(&rep);
	struct drvstate drv;
	driver_stop(&drv, &rep);

	/* De lagen in volgorde. Lagen 0-2 bouwen op elkaar; vanaf laag 3 later. */
	struct step {
		int id;
		enum status (*fn)(struct ctx *);
		const char *todo_id, *todo_name;
		int phase;
	} steps[] = {
		{ 0, layer0_prepare, NULL, NULL, 1 },
		{ 1, layer1_load,    NULL, NULL, 1 },
		{ 2, layer2_spi,     NULL, NULL, 1 },
		{ 3, layer3_piclk,   NULL, NULL, 2 },
		{ 4, layer4_pins,    NULL, NULL, 2 },
		{ 5, layer5_ad9866,  NULL, NULL, 3 },
		{ 6, layer6_databus, NULL, NULL, 4 },
		{ 7, layer7_rx,      NULL, NULL, 5 },
		{ 8, layer8_io,      NULL, NULL, 6 },
	};

	for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
		if (steps[i].id > opt.only_layer)
			break;
		unsigned before = rep.n;
		enum status st = steps[i].fn ? steps[i].fn(&c)
		                             : layer_todo(&c, steps[i].todo_id, steps[i].todo_name, steps[i].phase);
		for (unsigned k = before; k < rep.n; k++)
			report_print_line(&rep.r[k]);
		if (st == ST_FAIL) {
			failed = 1;
			if (!opt.keep_going)
				break;
		}
	}

	if (opt.monitor && !failed)
		failed = monitor_run(&c);

	if (c.spi_ok) {
		reg_write(0, REG_CTRL, 0);   /* pennentest uit, heartbeats aan */
		if (c.gw_minor >= 6)
			reg_write(0, REG_IO_OUT, 0);  /* PTT en envelope uit */
	}
	hal_clk_disable();
	spi_exit();
	ps_close();
	hal_exit();
	driver_restore(&drv, &rep, opt.driver_off);

	if (opt.forum)
		report_print_forum(&rep);
	if (opt.json_path) {
		if (report_write_json(&rep, opt.json_path) == 0)
			printf("report: %s\n", opt.json_path);
		else
			perror(opt.json_path);
	}
	return failed ? 1 : 0;
}
