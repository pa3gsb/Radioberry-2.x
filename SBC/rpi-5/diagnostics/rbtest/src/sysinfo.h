/* rbtest: systeeminformatie en de Radioberry-driver stoppen/herstellen. */
#ifndef RBTEST_SYSINFO_H
#define RBTEST_SYSINFO_H

#include "report.h"

struct drvstate {
	int service_was_active;
	int module_was_loaded;
	int stopped;
	int spi_unbound;        /* SPI0-controller losgekoppeld om BCM7-11 vrij te maken */
	char spi_dev[64];       /* platform-device van SPI0, bv. 1f00050000.spi */
	char spi_drv[64];       /* zijn driver, bv. dw_spi_mmio */
};

void sysinfo_collect(struct report *rep);
int  driver_loaded(void);
void driver_stop(struct drvstate *d, struct report *rep);
void driver_restore(struct drvstate *d, struct report *rep, int keep_off);

#endif
