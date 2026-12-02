/* rbtest: systeeminformatie voor het rapport, en de Radioberry-driver
 * tijdelijk stoppen en daarna herstellen.
 *
 * rbtest laadt zijn eigen gateware en gebruikt dezelfde SPI- en GPIO-lijnen
 * als de driver. Draait de radioberry-service of is de kernelmodule geladen,
 * dan stopt rbtest die eerst (systemctl stop radioberry, modprobe -r radioberry)
 * en zet ze aan het eind terug. Bij het terugzetten laadt de driver zelf de
 * normale gateware (/lib/firmware/radioberry.rbf) weer in de FPGA. */
#include "sysinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <dirent.h>
#include <limits.h>
#include <unistd.h>

static void read_text(const char *path, char *buf, size_t n)
{
	buf[0] = 0;
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	size_t k = fread(buf, 1, n - 1, f);
	fclose(f);
	buf[k] = 0;
	/* device-tree-strings eindigen op \0; regels op \n */
	for (size_t i = 0; i < k; i++)
		if (buf[i] == '\n' || buf[i] == '\0') { buf[i] = 0; break; }
}

static void os_name(char *buf, size_t n)
{
	char line[256];
	buf[0] = 0;
	FILE *f = fopen("/etc/os-release", "r");
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "PRETTY_NAME=", 12))
			continue;
		char *v = line + 12, *e;
		if (*v == '"') v++;
		if ((e = strpbrk(v, "\"\n"))) *e = 0;
		snprintf(buf, n, "%.*s", (int)n - 1, v);
		break;
	}
	fclose(f);
}

void sysinfo_collect(struct report *rep)
{
	struct utsname u;
	read_text("/proc/device-tree/model", rep->pi_model, sizeof rep->pi_model);
	read_text("/proc/device-tree/serial-number", rep->pi_serial, sizeof rep->pi_serial);
	if (uname(&u) == 0)
		snprintf(rep->kernel, sizeof rep->kernel, "%.*s", (int)sizeof rep->kernel - 1, u.release);
	os_name(rep->os, sizeof rep->os);
}

static int run(const char *cmd)
{
	char full[256];
	snprintf(full, sizeof full, "%s >/dev/null 2>&1", cmd);
	int r = system(full);
	return (r == -1) ? -1 : WEXITSTATUS(r);
}

/* --- SPI0 vrijmaken ---------------------------------------------------------
 * Met de radioberry-overlay hoort SPI0 bij de radioberry-driver: er is geen
 * spidev, en ook zonder de module houdt de SPI0-controller de pinnen BCM7-11
 * vast (pinctrl). Dan kan rbtest niet bit-bangen. Daarom koppelt rbtest de
 * SPI0-controller los (unbind; de pinnen komen vrij) en aan het eind weer vast
 * (bind; het SPI-apparaat van de overlay komt dan terug voor de driver). */

static int write_sysfs(const char *path, const char *val)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	int ok = fputs(val, f) >= 0;
	return (fclose(f) == 0 && ok) ? 0 : -1;
}

/* Zoek het platform-device van SPI0 via de device-tree-alias. */
static int spi0_find(char *dev, size_t ndev, char *drv, size_t ndrv)
{
	char alias[256], want[PATH_MAX], tmp[PATH_MAX], got[PATH_MAX];
	read_text("/proc/device-tree/aliases/spi0", alias, sizeof alias);
	if (!alias[0])
		return -1;
	snprintf(tmp, sizeof tmp, "/sys/firmware/devicetree/base%s", alias);
	if (!realpath(tmp, want))
		return -1;

	DIR *d = opendir("/sys/bus/platform/devices");
	if (!d)
		return -1;
	struct dirent *e;
	int found = -1;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(tmp, sizeof tmp, "/sys/bus/platform/devices/%s/of_node", e->d_name);
		if (!realpath(tmp, got) || strcmp(got, want))
			continue;
		snprintf(dev, ndev, "%.*s", (int)ndev - 1, e->d_name);
		drv[0] = 0;
		snprintf(tmp, sizeof tmp, "/sys/bus/platform/devices/%s/driver", e->d_name);
		if (realpath(tmp, got)) {
			const char *b = strrchr(got, '/');
			snprintf(drv, ndrv, "%.*s", (int)ndrv - 1, b ? b + 1 : got);
		}
		found = 0;
		break;
	}
	closedir(d);
	return found;
}

static void spi0_release(struct drvstate *d)
{
	if (access("/dev/spidev0.0", F_OK) == 0)
		return;                               /* spidev aanwezig: niets te doen */
	if (spi0_find(d->spi_dev, sizeof d->spi_dev, d->spi_drv, sizeof d->spi_drv) != 0)
		return;
	if (!d->spi_drv[0])
		return;                               /* controller is niet gekoppeld */
	char path[192];
	snprintf(path, sizeof path, "/sys/bus/platform/drivers/%s/unbind", d->spi_drv);
	printf("     ... releasing SPI0 (BCM7-11) for the test\n");
	fflush(stdout);
	if (write_sysfs(path, d->spi_dev) == 0)
		d->spi_unbound = 1;
	else
		printf("     ... releasing SPI0 failed; layer 2 may not get the SPI lines\n");
}

static int spi0_restore(struct drvstate *d)
{
	if (!d->spi_unbound)
		return 0;
	char path[192];
	snprintf(path, sizeof path, "/sys/bus/platform/drivers/%s/bind", d->spi_drv);
	if (write_sysfs(path, d->spi_dev) != 0)
		return -1;
	d->spi_unbound = 0;
	return 0;
}

int driver_loaded(void)
{
	return access("/sys/module/radioberry", F_OK) == 0;
}

void driver_stop(struct drvstate *d, struct report *rep)
{
	memset(d, 0, sizeof *d);
	d->service_was_active = run("systemctl is-active --quiet radioberry") == 0;
	d->module_was_loaded  = driver_loaded();

	if (!d->service_was_active && !d->module_was_loaded) {
		snprintf(rep->driver, sizeof rep->driver, "not active");
		spi0_release(d);
		return;
	}
	printf("     ... stopping the Radioberry driver for the test%s\n",
	       d->service_was_active ? " (service and kernel module)" : " (kernel module)");
	fflush(stdout);
	if (d->service_was_active)
		run("systemctl stop radioberry");
	if (d->module_was_loaded) {
		run("modprobe -r radioberry");
		for (int i = 0; i < 20 && driver_loaded(); i++)
			usleep(100000);
	}
	d->stopped = !driver_loaded();
	if (d->stopped)
		spi0_release(d);
	snprintf(rep->driver, sizeof rep->driver, "%s",
	         d->stopped ? "stopped for the test" : "stopping failed");
}

void driver_restore(struct drvstate *d, struct report *rep, int keep_off)
{
	/* SPI0 altijd weer vastkoppelen, ook met --keep-driver-off: anders vindt
	 * een latere modprobe radioberry zijn SPI-apparaat niet. */
	int spi_ok = spi0_restore(d) == 0;
	if (!spi_ok)
		printf("SPI0 could not be re-attached: reboot the Pi before using the radio.\n");

	if (!d->service_was_active && !d->module_was_loaded)
		return;
	if (keep_off) {
		printf("Radioberry driver stays off (--keep-driver-off). To restart: sudo modprobe radioberry "
		       "&& sudo systemctl start radioberry, or reboot the Pi.\n");
		snprintf(rep->driver, sizeof rep->driver, "stopped for the test, left off");
		return;
	}
	printf("Restarting the Radioberry driver ... ");
	fflush(stdout);

	int ok = spi_ok;
	if (ok && d->module_was_loaded && !driver_loaded()) {
		run("modprobe rp1_pio");
		if (run("modprobe radioberry") != 0)
			ok = 0;
		/* De driver laadt bij het binden de normale gateware en maakt dan /dev/radioberry. */
		struct stat st;
		int i;
		for (i = 0; i < 100 && stat("/dev/radioberry", &st) != 0; i++)
			usleep(100000);
		if (i == 100)
			ok = 0;
		else
			chmod("/dev/radioberry", 0666);
	}
	if (ok && d->service_was_active && run("systemctl start radioberry") != 0)
		ok = 0;

	if (ok) {
		printf("done, normal gateware loaded\n");
		snprintf(rep->driver, sizeof rep->driver, "stopped for the test, restarted afterwards");
	} else {
		printf("FAILED\n   Reboot the Pi, or: sudo modprobe radioberry && sudo systemctl start "
		       "radioberry\n   (on a broken board the driver cannot load the gateware)\n");
		snprintf(rep->driver, sizeof rep->driver, "stopped for the test, restart failed");
	}
}
