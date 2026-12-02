/* rbtest: systeeminformatie en de Radioberry-driver stoppen/herstellen. */
#ifndef RBTEST_SYSINFO_H
#define RBTEST_SYSINFO_H

#include "report.h"

struct drvstate {
	int service_was_active;
	int module_was_loaded;
	int stopped;
};

void sysinfo_collect(struct report *rep);
int  driver_loaded(void);
void driver_stop(struct drvstate *d, struct report *rep);
void driver_restore(struct drvstate *d, struct report *rep, int keep_off);

#endif
