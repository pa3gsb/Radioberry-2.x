/* radioberry-diag: resultaten per laag, als tekst en als JSON. */
#ifndef RBTEST_REPORT_H
#define RBTEST_REPORT_H

#include <stdio.h>

enum status { ST_PASS, ST_WARN, ST_FAIL, ST_SKIP };

#define MAX_RESULTS  32
#define MAX_VALUES   16

struct kv {
	char key[32];
	char val[96];
};

struct result {
	char        id[8];         /* "0", "1", "1b", "2" ... */
	char        name[48];
	enum status st;
	char        msg[160];      /* wat er gemeten is */
	char        hint[320];     /* waarschijnlijke oorzaak en eerste meetpunt */
	unsigned    nvals;
	struct kv   vals[MAX_VALUES];
};

struct report {
	char          device[16];      /* "10CL016", "10CL025" of "" */
	char          spi_backend[24];
	char          gpiochip[352];
	char          pi_model[64];
	char          pi_serial[24];
	char          kernel[64];
	char          os[64];
	char          driver[64];      /* wat rbtest met de Radioberry-driver deed */
	unsigned      n;
	struct result r[MAX_RESULTS];
};

extern int verbose;

struct result *report_begin(struct report *rep, const char *id, const char *name);
void report_value(struct result *r, const char *key, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
void report_set(struct result *r, enum status st, const char *msg, const char *hint);
void report_print_line(const struct result *r);
void report_print_forum(const struct report *rep);
int  report_write_json(const struct report *rep, const char *path);
const char *status_name(enum status st);

void vlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
