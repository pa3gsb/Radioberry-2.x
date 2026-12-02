/* radioberry-diag: FPGA laden via passive serial, met diagnose per stap. */
#ifndef RBTEST_FPGA_LOAD_H
#define RBTEST_FPGA_LOAD_H

#include <stddef.h>

enum ps_stage {
	PS_OK = 0,
	PS_ERR_FILE,            /* .rbf niet te lezen */
	PS_ERR_GPIO,            /* lijnen niet aan te vragen */
	PS_ERR_NSTATUS_NO_LOW,  /* NSTATUS volgt NCONFIG laag niet */
	PS_ERR_CONFDONE_HIGH,   /* CONF_DONE hoog terwijl FPGA in reset staat */
	PS_ERR_NSTATUS_NO_HIGH, /* NSTATUS blijft laag na NCONFIG hoog */
	PS_ERR_NSTATUS_DURING,  /* NSTATUS valt tijdens laden: CRC of verkeerd device */
	PS_ERR_CONFDONE_LOW,    /* bitstream verstuurd, CONF_DONE blijft laag */
	PS_ERR_AFTER,           /* na het laden niet stabiel */
};

struct ps_result {
	enum ps_stage stage;
	char   msg[160];
	char   hint[320];
	double t_nstatus_low_us;   /* NCONFIG laag -> NSTATUS laag */
	double t_nstatus_high_us;  /* NCONFIG hoog -> NSTATUS hoog */
	double load_s;
	size_t bytes;
	size_t fail_offset;
};

/* Vraagt NCONFIG, DCLK, DATA0, NSTATUS en CONF_DONE aan. NCONFIG blijft hoog
 * zolang rbtest draait. Geeft 0 of -errno. */
int  ps_open(void);
void ps_close(void);

/* Geeft DATA0 en DCLK vrij (na het laden), zodat de pennentest ze kan gebruiken. */
void ps_release_lines(void);

/* Leest NSTATUS en CONF_DONE (0/1). */
int  ps_status(int *nstatus, int *conf_done);

/* Bekijkt DATA0 en DCLK als ingang met de interne pull-up en pull-down van de
 * Pi. Geeft per lijn het gelezen niveau terug. */
int  ps_debug_lines(int *data_up, int *data_dn, int *dclk_up, int *dclk_dn);

/* Laadt een .rbf; vult res. Geeft 0 bij succes. */
int  ps_load_file(const char *path, struct ps_result *res);

#endif
