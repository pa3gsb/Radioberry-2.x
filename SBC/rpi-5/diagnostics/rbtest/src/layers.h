/* radioberry-diag: de testlagen. */
#ifndef RBTEST_LAYERS_H
#define RBTEST_LAYERS_H

#include "hal.h"
#include "report.h"

struct options {
	const char      *images_dir;
	const char      *gpiochip;
	const char      *json_path;
	const char      *device;        /* "auto", "cl016" of "cl025" */
	enum spi_backend spi;
	unsigned         spi_hz;
	int              only_layer;    /* -1 = alle */
	int              keep_going;    /* --continue */
	int              test_i2c;      /* --i2c: BCM2/3 meetesten (alleen als IO-13/14 doorverbonden zijn) */
	int              tx_active;     /* --tx-actief: TxDAC/IAMP aan tijdens de databustest */
	const char      *raw_dir;       /* --raw: ruwe RX-samples als CSV wegschrijven */
	int              ptt_extern;    /* --ptt-extern: PTT extern mag geschakeld worden */
	int              interactive;   /* --interactief: ingangen laten bedienen */
	double           tone_hz;       /* --toon: frequentie TX-toon */
	int              forum;         /* --forum: samenvatting om te plakken */
	int              driver_off;    /* --driver-uit: driver na de test niet terugzetten */
	int              monitor;       /* --monitor: na laag 3 de AD9866-klok continu bewaken */
};

struct ctx {
	const struct options *opt;
	struct report        *rep;
	int                   is_cl025;  /* -1 onbekend */
	int                   hal_ok;
	int                   ps_ok;
	int                   spi_ok;
	int                   gw_minor;  /* minor-versie van de geladen gateware */
	double                f_pi;      /* gemeten Pi-klok in Hz (laag 3), 0 = onbekend */
	double                f_pi_nominal; /* ingestelde GPCLK-frequentie (clk_sys / deler) */
	double                f_53;      /* gemeten CLKOUT1 op pin 53 in Hz */
	int                   ad_ok;     /* laag 5 geslaagd: AD9866 op 76,8 MHz, PLL locked */
};

/* Registertoegang (laag 2 en verder) */
int reg_read(int ce, unsigned addr, uint32_t *v);
int reg_write(int ce, unsigned addr, uint32_t v);

/* Elke laag geeft de status van zijn (laatste) resultaat terug. */
enum status layer0_prepare(struct ctx *c);
enum status layer1_load(struct ctx *c);
enum status layer2_spi(struct ctx *c);
enum status layer3_piclk(struct ctx *c);
enum status layer4_pins(struct ctx *c);
enum status layer5_ad9866(struct ctx *c);
enum status layer6_databus(struct ctx *c);
enum status layer7_rx(struct ctx *c);
enum status layer8_io(struct ctx *c);
int monitor_run(struct ctx *c);
enum status layer_todo(struct ctx *c, const char *id, const char *name, int phase);

#endif
