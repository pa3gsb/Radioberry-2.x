/**
*
*	Loading the gateware into the FPGA.
*
*/


#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/firmware.h>

#include "rb2-load-fpga.h"
#include "rb2-rpi5.h"


static void upload_gateware_byte(const struct rb2_fpga_pins *pins, int one_byte) {
	int	bit = 0;
	int i = 0;

	/* write from LSb to MSb */
	for ( i = 0; i < 8; i++ )
	{
		bit = one_byte >> i;
		bit = bit & 0x1;
		
		if (bit) set_pin(pins->data); else clr_pin(pins->data);
		udelay(1);
		set_pin(pins->dclk);
		clr_pin(pins->dclk);
	}
}

static int prepare_gateware_loading(const struct rb2_fpga_pins *pins) {
	printk(KERN_INFO "Info: prepare FPGA for loading image\n");
	
	clr_pin(pins->nconfig);
	clr_pin(pins->data);
	clr_pin(pins->dclk);
 
	msleep(1000);
	
	set_pin(pins->nconfig);

	int count = 0;
	
	while (read_pin(pins->nstatus) == 0) {
		count++;
		msleep(1000);
		if (count >= 2) {
			printk(KERN_INFO "Error: prepareLoading failed\n");
			return -ETIMEDOUT;
		}
	}
	
	return 0;
}

static void initialize_gateware(const struct rb2_fpga_pins *pins) {
	
	initialize_gpio_for_input(pins->conf_done);
	initialize_gpio_for_input(pins->nstatus);
	
	initialize_gpio_for_output(pins->nconfig);
	initialize_gpio_for_output(pins->data);
	initialize_gpio_for_output(pins->dclk);
	
	printk(KERN_INFO "GPIO ready for uploading gateware...\n");
	
}

static int activate_gateware(const struct rb2_fpga_pins *pins) {
		
	/* Check if loading succeeded*/
	if (read_pin(pins->nstatus) == 0) {
		printk(KERN_ERR "Error: programming failed; nstatus is low\n");
		return -EIO;
	} else if (read_pin(pins->conf_done) == 0) {
			printk(KERN_ERR "Error: programming failed; conf done is low\n");
			return -EIO;
	}
		
	/* Initialize device */
	set_pin(pins->dclk);
	clr_pin(pins->dclk);
	set_pin(pins->dclk);
	clr_pin(pins->dclk);

	printk(KERN_INFO "Info: gateware upload and activation succeeded\n");
	
	return 0;
}

int loading_radioberry_gateware(struct device *dev, const struct rb2_fpga_pins *pins)
{
    const struct firmware *fw;
    int ret;

    ret = request_firmware(&fw, "radioberry.rbf", dev);
    if (ret == -ENOENT) {
        initialize_gpio_for_input(pins->conf_done);
        initialize_gpio_for_input(pins->nstatus);
        if (read_pin(pins->conf_done) && read_pin(pins->nstatus)) {
            dev_info(dev, "using preloaded FPGA gateware\n");
            return 0;
        }
    }
    if (ret)
        return dev_err_probe(dev, ret, "cannot load radioberry.rbf\n");

    initialize_gateware(pins);
    ret = prepare_gateware_loading(pins);
    if (!ret) {
        for (size_t i = 0; i < fw->size; i++)
            upload_gateware_byte(pins, fw->data[i]);
        ret = activate_gateware(pins);
    }
    release_firmware(fw);
    return ret;
}
