/* radioberry-diag: HAL voor de Raspberry Pi 5 (RP1).
 *
 * GPIO via de character-device-uAPI v2 (/dev/gpiochipN), SPI via spidev of,
 * als spidev niet beschikbaar is, bit-banged over dezelfde GPIO-uAPI. */
#define _GNU_SOURCE
#include "hal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int  chip_fd = -1;
static char chip_path[288];
static char chip_label[GPIO_MAX_NAME_SIZE];

/* ------------------------------------------------------------------ tijd */

uint64_t hal_now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void hal_sleep_us(unsigned us)
{
	struct timespec ts = { us / 1000000u, (long)(us % 1000000u) * 1000L };
	while (nanosleep(&ts, &ts) && errno == EINTR)
		;
}

/* ------------------------------------------------------------------ chip */

static int open_chip(const char *path)
{
	struct gpiochip_info info;
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) < 0) {
		int e = -errno;
		close(fd);
		return e;
	}
	snprintf(chip_path, sizeof chip_path, "%s", path);
	snprintf(chip_label, sizeof chip_label, "%s", info.label);
	return fd;
}

int hal_init(const char *path)
{
	if (path) {
		chip_fd = open_chip(path);
		return chip_fd < 0 ? chip_fd : 0;
	}

	/* Zoek de chip met label "pinctrl-rp1" (de 40-pins header op de Pi 5). */
	DIR *d = opendir("/dev");
	if (!d)
		return -errno;
	struct dirent *e;
	int found = -ENODEV;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "gpiochip", 8))
			continue;
		char p[288];
		snprintf(p, sizeof p, "/dev/%s", e->d_name);
		int fd = open_chip(p);
		if (fd < 0)
			continue;
		if (strstr(chip_label, "rp1")) {
			chip_fd = fd;
			found = 0;
			break;
		}
		close(fd);
	}
	closedir(d);
	return found;
}

void hal_exit(void)
{
	if (chip_fd >= 0)
		close(chip_fd);
	chip_fd = -1;
}

const char *hal_chip_path(void)  { return chip_path; }
const char *hal_chip_label(void) { return chip_label; }

/* ------------------------------------------------------------------ gpio */

static uint64_t mode_flags(enum gpio_mode m)
{
	switch (m) {
	case GPIO_IN_PULLUP:   return GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
	case GPIO_IN_PULLDOWN: return GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
	case GPIO_OUT:         return GPIO_V2_LINE_FLAG_OUTPUT;
	case GPIO_IN_NOBIAS:
	default:               return GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_DISABLED;
	}
}

static void fill_config(struct gpio_v2_line_config *c, unsigned n,
                        enum gpio_mode mode, uint64_t values)
{
	memset(c, 0, sizeof *c);
	c->flags = mode_flags(mode);
	if (mode == GPIO_OUT) {
		c->num_attrs = 1;
		c->attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
		c->attrs[0].attr.values = values;
		c->attrs[0].mask = (n >= 64) ? ~0ull : ((1ull << n) - 1);
	}
}

int gpio_req_open(gpio_req_t *r, const unsigned *bcm, unsigned n,
                  enum gpio_mode mode, uint64_t values)
{
	struct gpio_v2_line_request req;

	if (chip_fd < 0)
		return -ENODEV;
	if (n == 0 || n > GPIO_MAX_LINES)
		return -EINVAL;

	memset(&req, 0, sizeof req);
	for (unsigned i = 0; i < n; i++) {
		req.offsets[i] = bcm[i];
		r->bcm[i] = bcm[i];
	}
	req.num_lines = n;
	snprintf(req.consumer, sizeof req.consumer, "rbtest");
	fill_config(&req.config, n, mode, values);

	if (ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
		r->fd = -1;
		return -errno;
	}
	r->fd = req.fd;
	r->n = n;
	return 0;
}

int gpio_req_mode(gpio_req_t *r, enum gpio_mode mode, uint64_t values)
{
	struct gpio_v2_line_config c;
	fill_config(&c, r->n, mode, values);
	return ioctl(r->fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &c) < 0 ? -errno : 0;
}

int gpio_req_set(gpio_req_t *r, uint64_t values, uint64_t mask)
{
	struct gpio_v2_line_values v = { .bits = values, .mask = mask };
	return ioctl(r->fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v) < 0 ? -errno : 0;
}

int gpio_req_get(gpio_req_t *r, uint64_t *values)
{
	struct gpio_v2_line_values v = {
		.bits = 0,
		.mask = (r->n >= 64) ? ~0ull : ((1ull << r->n) - 1),
	};
	if (ioctl(r->fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0)
		return -errno;
	*values = v.bits;
	return 0;
}

void gpio_req_close(gpio_req_t *r)
{
	if (r->fd >= 0)
		close(r->fd);
	r->fd = -1;
}

int gpio_get1(gpio_req_t *r)
{
	uint64_t v = 0;
	int e = gpio_req_get(r, &v);
	return e < 0 ? e : (int)(v & 1);
}

int gpio_set1(gpio_req_t *r, int value)
{
	return gpio_req_set(r, value ? 1 : 0, 1);
}

/* ------------------------------------------------------------------ spi */

static enum spi_backend spi_active = SPI_AUTO;
static int        spidev_fd[2] = { -1, -1 };
static unsigned   spi_hz = 1000000;
static gpio_req_t bb_out = { .fd = -1 };   /* SCLK, MOSI, CE0, CE1 */
static gpio_req_t bb_in  = { .fd = -1 };   /* MISO */

enum { BB_SCLK = 1u << 0, BB_MOSI = 1u << 1, BB_CE0 = 1u << 2, BB_CE1 = 1u << 3 };

static int spidev_open(unsigned hz)
{
	for (int ce = 0; ce < 2; ce++) {
		char p[32];
		uint8_t mode = SPI_MODE_3, bits = 8;
		uint32_t speed = hz;

		snprintf(p, sizeof p, "/dev/spidev0.%d", ce);
		int fd = open(p, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			return -errno;
		if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
		    ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
		    ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
			int e = -errno;
			close(fd);
			return e;
		}
		spidev_fd[ce] = fd;
	}
	return 0;
}

static int bitbang_open(void)
{
	const unsigned out[] = { BCM_SPI_SCLK, BCM_SPI_MOSI, BCM_SPI_CE0, BCM_SPI_CE1 };
	const unsigned in[]  = { BCM_SPI_MISO };
	int e = gpio_req_open(&bb_out, out, 4, GPIO_OUT, BB_SCLK | BB_CE0 | BB_CE1);
	if (e)
		return e;
	e = gpio_req_open(&bb_in, in, 1, GPIO_IN_NOBIAS, 0);
	if (e)
		gpio_req_close(&bb_out);
	return e;
}

int spi_init(enum spi_backend want, unsigned hz)
{
	int e;

	spi_hz = hz;
	if (want == SPI_SPIDEV || want == SPI_AUTO) {
		e = spidev_open(hz);
		if (!e) {
			spi_active = SPI_SPIDEV;
			return 0;
		}
		spi_exit();
		if (want == SPI_SPIDEV)
			return e;
	}
	e = bitbang_open();
	if (!e)
		spi_active = SPI_GPIO;
	return e;
}

void spi_exit(void)
{
	for (int ce = 0; ce < 2; ce++) {
		if (spidev_fd[ce] >= 0)
			close(spidev_fd[ce]);
		spidev_fd[ce] = -1;
	}
	if (bb_out.fd >= 0) {
		/* Lijnen terug naar ingang, zodat niets blijft aansturen. */
		gpio_req_mode(&bb_out, GPIO_IN_NOBIAS, 0);
		gpio_req_close(&bb_out);
	}
	gpio_req_close(&bb_in);
	spi_active = SPI_AUTO;
}

const char *spi_backend_name(void)
{
	switch (spi_active) {
	case SPI_SPIDEV: return "spidev";
	case SPI_GPIO:   return "gpio (bit-bang)";
	default:         return "none";
	}
}

static int bitbang_xfer(int ce, const uint8_t *tx, uint8_t *rx, size_t len)
{
	const uint64_t all = BB_SCLK | BB_MOSI | BB_CE0 | BB_CE1;
	const uint64_t cs  = ce ? BB_CE0 : BB_CE1;   /* de NIET gekozen CE blijft hoog */
	int e = 0;

	/* Mode 3: SCLK rust hoog. CE laag, dan per bit: SCLK laag + MOSI, SCLK hoog, MISO lezen. */
	if ((e = gpio_req_set(&bb_out, BB_SCLK | cs, all)))
		return e;
	for (size_t i = 0; i < len; i++) {
		uint8_t in = 0;
		for (int b = 7; b >= 0; b--) {
			uint64_t mosi = (tx[i] >> b) & 1 ? BB_MOSI : 0;
			if ((e = gpio_req_set(&bb_out, cs | mosi, all)))
				goto out;
			if ((e = gpio_req_set(&bb_out, BB_SCLK | cs | mosi, all)))
				goto out;
			int v = gpio_get1(&bb_in);
			if (v < 0) {
				e = v;
				goto out;
			}
			in = (uint8_t)((in << 1) | (v & 1));
		}
		rx[i] = in;
	}
out:
	gpio_req_set(&bb_out, BB_SCLK | BB_CE0 | BB_CE1, all);
	return e;
}

int spi_xfer(int ce, const uint8_t *tx, uint8_t *rx, size_t len)
{
	if (ce < 0 || ce > 1)
		return -EINVAL;
	if (spi_active == SPI_SPIDEV) {
		struct spi_ioc_transfer t;
		memset(&t, 0, sizeof t);
		t.tx_buf = (uintptr_t)tx;
		t.rx_buf = (uintptr_t)rx;
		t.len = (uint32_t)len;
		t.speed_hz = spi_hz;
		t.bits_per_word = 8;
		return ioctl(spidev_fd[ce], SPI_IOC_MESSAGE(1), &t) < 0 ? -errno : 0;
	}
	if (spi_active == SPI_GPIO)
		return bitbang_xfer(ce, tx, rx, len);
	return -ENODEV;
}

/* ------------------------------------------------------------------ rp1 */
/*
 * RP1-registers via /dev/mem, met dezelfde adressen als de radioberry-driver
 * (rb2-rpi5.h: PERI_BASE 0x1F00000000, io_bank0 +0xD0000, RIO +0xE0000,
 * pads +0xF0000). Klokregisters uit drivers/clk/clk-rp1.c (Raspberry Pi
 * Linux): clocks_main op +0x18000, GPCLK2 op 0x194, GPCLK_OE_CTRL op 0x000.
 */
#include <sys/mman.h>

#define RP1_PERI_BASE      0x1F00000000ull
#define RP1_CLOCKS_OFF     0x18000u
#define RP1_IO_OFF         0xD0000u      /* io_bank0, RIO en pads in één blok */
#define RP1_IO_LEN         0x30000u

#define CLK_OE_CTRL        0x000u
#define CLK_GP2_CTRL       0x194u
#define CLK_GP2_DIV_INT    0x198u
#define CLK_GP2_DIV_FRAC   0x19cu
#define CLK_CTRL_ENABLE    (1u << 11)
#define CLK_CTRL_AUXSRC_SH 5
#define CLK_CTRL_AUXSRC_M  (0x1fu << 5)
#define GP2_AUX_CLK_SYS    15u           /* aux-bron 15 = clk_sys */
#define GP2_OE_BIT         (1u << 2)

#define GPIO_CTRL(n)       ((n) * 8u + 4u)                 /* t.o.v. io_bank0 */
#define RIO_IN             (0x10000u + 0x8u)              /* t.o.v. io_bank0 */
#define PAD(n)             (0x20000u + 4u + (n) * 4u)     /* t.o.v. io_bank0 */
#define FSEL_GPCLK         0u            /* BCM6 alt0 = gpclk2 */
#define FSEL_GPIO          5u
#define PAD_IE             (1u << 6)
#define PAD_OD             (1u << 7)
#define PAD_DRIVE_8MA      (2u << 4)

static volatile uint32_t *rp1_clk;
static volatile uint32_t *rp1_io;
static int rp1_on;

static int rp1_map(void)
{
	if (rp1_clk && rp1_io)
		return 0;
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	void *c = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
	               (off_t)(RP1_PERI_BASE + RP1_CLOCKS_OFF));
	void *g = mmap(NULL, RP1_IO_LEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
	               (off_t)(RP1_PERI_BASE + RP1_IO_OFF));
	int e = errno;
	close(fd);
	if (c == MAP_FAILED || g == MAP_FAILED) {
		if (c != MAP_FAILED) munmap(c, 0x4000);
		if (g != MAP_FAILED) munmap(g, RP1_IO_LEN);
		return -e;
	}
	rp1_clk = c;
	rp1_io = g;
	return 0;
}

#define R32(base, off)  ((base)[(off) / 4])

static unsigned long clk_sys_rate(int *known)
{
	FILE *f = fopen("/sys/kernel/debug/clk/clk_sys/clk_rate", "r");
	unsigned long r = 0;
	if (f) {
		if (fscanf(f, "%lu", &r) != 1)
			r = 0;
		fclose(f);
	}
	*known = r > 0;
	return r > 0 ? r : 200000000ul;   /* RP1 clk_sys op de Pi 5 */
}

int hal_clk_enable(unsigned hz, double *actual_hz, char *src, size_t srclen)
{
	int e = rp1_map(), known;
	if (e)
		return e;

	unsigned long sys = clk_sys_rate(&known);
	uint32_t div = (uint32_t)((sys + hz / 2) / hz);
	if (div < 1)
		div = 1;
	if (div > 0xffff)
		div = 0xffff;

	/* Klok uit, deler en bron instellen, aan, uitgang vrijgeven. */
	uint32_t ctrl = R32(rp1_clk, CLK_GP2_CTRL);
	R32(rp1_clk, CLK_GP2_CTRL) = ctrl & ~CLK_CTRL_ENABLE;
	hal_sleep_us(10);
	R32(rp1_clk, CLK_GP2_DIV_INT)  = div;
	R32(rp1_clk, CLK_GP2_DIV_FRAC) = 0;
	ctrl = (ctrl & ~CLK_CTRL_AUXSRC_M) | (GP2_AUX_CLK_SYS << CLK_CTRL_AUXSRC_SH);
	R32(rp1_clk, CLK_GP2_CTRL) = ctrl;
	R32(rp1_clk, CLK_GP2_CTRL) = ctrl | CLK_CTRL_ENABLE;
	R32(rp1_clk, CLK_OE_CTRL) |= GP2_OE_BIT;

	/* BCM6: pad uitgang + ingang (voor de zelftest), functie gpclk2. */
	R32(rp1_io, PAD(6)) = (R32(rp1_io, PAD(6)) & ~(PAD_OD | 0x3cu)) | PAD_IE | PAD_DRIVE_8MA;
	R32(rp1_io, GPIO_CTRL(6)) = FSEL_GPCLK;
	rp1_on = 1;

	*actual_hz = (double)sys / div;
	snprintf(src, srclen, "clk_sys %lu Hz%s / %u", sys, known ? "" : " (assumed)", div);
	return 0;
}

void hal_clk_disable(void)
{
	if (!rp1_on)
		return;
	R32(rp1_clk, CLK_OE_CTRL) &= ~GP2_OE_BIT;
	R32(rp1_clk, CLK_GP2_CTRL) &= ~CLK_CTRL_ENABLE;
	R32(rp1_io, GPIO_CTRL(6)) = FSEL_GPIO;       /* terug naar gewone GPIO */
	R32(rp1_io, PAD(6)) |= PAD_OD;                /* uitgang van de pad uit */
	rp1_on = 0;
}

int hal_clk_sample(unsigned n, unsigned *ones)
{
	if (!rp1_io)
		return -ENODEV;
	unsigned c = 0;
	for (unsigned i = 0; i < n; i++)
		c += (R32(rp1_io, RIO_IN) >> 6) & 1;
	*ones = c;
	return 0;
}
