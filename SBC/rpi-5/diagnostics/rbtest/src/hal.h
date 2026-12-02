/* radioberry-diag: hardware-laag (HAL).
 *
 * Alle toegang tot de hardware loopt via deze functies, zodat de testlogica
 * later ongewijzigd naar de radioberry-hub-2350 kan. De Pi-5-implementatie
 * (hal_rpi5.c) gebruikt de GPIO-character-device-uAPI v2 van de kernel en
 * spidev; er is geen externe library nodig. */
#ifndef RBTEST_HAL_H
#define RBTEST_HAL_H

#include <stddef.h>
#include <stdint.h>

/* BCM-nummers (header 40-pins) */
enum {
	BCM_I2C_SDA   = 2,
	BCM_I2C_SCL   = 3,
	BCM_TX_CLK    = 4,   /* GPCLK0 -> FPGA 55 */
	BCM_TX_DATA   = 5,
	BCM_RX_CLK    = 6,   /* GPCLK2 -> FPGA 54 */
	BCM_SPI_CE1   = 7,
	BCM_SPI_CE0   = 8,
	BCM_SPI_MISO  = 9,
	BCM_SPI_MOSI  = 10,
	BCM_SPI_SCLK  = 11,
	BCM_TX_READY  = 12,
	BCM_DATA0     = 13,  /* passive serial DATA0, daarna pi_cwr */
	BCM_SPARE1    = 16,
	BCM_CWL       = 17,
	BCM_RX_D0     = 18,
	BCM_RX_D1     = 19,
	BCM_RX_D2     = 20,
	BCM_RX_D3     = 21,
	BCM_CONF_DONE = 22,
	BCM_SPARE0    = 23,
	BCM_DCLK      = 24,
	BCM_RX_SAMPLES = 25,
	BCM_NSTATUS   = 26,
	BCM_NCONFIG   = 27,
};

/* Richting en bias voor een GPIO-aanvraag */
enum gpio_mode {
	GPIO_IN_NOBIAS,
	GPIO_IN_PULLUP,
	GPIO_IN_PULLDOWN,
	GPIO_OUT,
};

#define GPIO_MAX_LINES 16

typedef struct {
	int      fd;
	unsigned n;
	unsigned bcm[GPIO_MAX_LINES];
} gpio_req_t;

/* Initialisatie: zoekt de RP1-gpiochip (label "pinctrl-rp1") of gebruikt
 * chip_path als die niet NULL is. Geeft 0 of -errno. */
int  hal_init(const char *chip_path);
void hal_exit(void);
const char *hal_chip_path(void);
const char *hal_chip_label(void);

/* Vraagt n lijnen tegelijk aan. values: beginwaarden (bit i = lijn i) bij GPIO_OUT.
 * Geeft 0 of -errno (-EBUSY: lijn in gebruik door driver of SPI-functie). */
int  gpio_req_open(gpio_req_t *r, const unsigned *bcm, unsigned n,
                   enum gpio_mode mode, uint64_t values);
int  gpio_req_mode(gpio_req_t *r, enum gpio_mode mode, uint64_t values);
int  gpio_req_set(gpio_req_t *r, uint64_t values, uint64_t mask);
int  gpio_req_get(gpio_req_t *r, uint64_t *values);
void gpio_req_close(gpio_req_t *r);

/* Eén lijn, voor het gemak */
int  gpio_get1(gpio_req_t *r);               /* 0/1 of -errno */
int  gpio_set1(gpio_req_t *r, int value);

/* SPI naar de FPGA (SPI0, mode 3) */
enum spi_backend { SPI_AUTO, SPI_SPIDEV, SPI_GPIO };

int  spi_init(enum spi_backend want, unsigned hz);
void spi_exit(void);
const char *spi_backend_name(void);
/* Volledige transfer op chip-select ce (0 of 1). Geeft 0 of -errno. */
int  spi_xfer(int ce, const uint8_t *tx, uint8_t *rx, size_t len);

/* Klok naar de FPGA: GPCLK2 op BCM6 (RP1, rechtstreeks via /dev/mem).
 * hz: gewenste frequentie. Vult de werkelijke frequentie en de bron in.
 * Geeft 0 of -errno. */
int  hal_clk_enable(unsigned hz, double *actual_hz, char *src, size_t srclen);
void hal_clk_disable(void);
/* Leest het niveau van BCM6 n keer via RIO; geeft het aantal enen. */
int  hal_clk_sample(unsigned n, unsigned *ones);

/* Tijd */
uint64_t hal_now_ns(void);
void     hal_sleep_us(unsigned us);

#endif
