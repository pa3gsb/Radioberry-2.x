#ifndef __RB2_LOAD_FPGA_H__
#define __RB2_LOAD_FPGA_H__

struct device;

struct rb2_fpga_pins {
	unsigned int conf_done;
	unsigned int nstatus;
	unsigned int nconfig;
	unsigned int data;
	unsigned int dclk;
};

void loading_radioberry_gateware(struct device *dev, const struct rb2_fpga_pins *pins);

#endif

