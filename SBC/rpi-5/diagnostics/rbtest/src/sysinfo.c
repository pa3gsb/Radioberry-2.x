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
	snprintf(rep->driver, sizeof rep->driver, "%s",
	         d->stopped ? "stopped for the test" : "stopping failed");
}

void driver_restore(struct drvstate *d, struct report *rep, int keep_off)
{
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

	int ok = 1;
	if (d->module_was_loaded && !driver_loaded()) {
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
