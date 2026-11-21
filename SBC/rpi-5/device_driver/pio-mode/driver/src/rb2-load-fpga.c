/**
*
*	Loading the gateware into the FPGA.
*
*/


#include <linux/delay.h>
#include <linux/slab.h>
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
			return -1;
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
		printk(KERN_INFO "Error: programming failed; nstatus is low\n");
		return 0;
	} else if (read_pin(pins->conf_done) == 0) {
			printk(KERN_INFO "Error: programming failed; conf done is low\n");
			return 0;
	}
		
	/* Initialize device */
	set_pin(pins->dclk);
	clr_pin(pins->dclk);
	set_pin(pins->dclk);
	clr_pin(pins->dclk);

	printk(KERN_INFO "Info: gateware upload and activation succeeded\n");
	
	return 0;
}

static void firmware_load(const struct rb2_fpga_pins *pins, const u8 *firmware, int size) {
	printk(KERN_INFO "inside %s function \n", __FUNCTION__);
	
	u8 *buf = kmalloc(size + 1, GFP_KERNEL);
	memcpy(buf, firmware, size);
	buf[size] = '\0';

	printk(KERN_INFO "Radioberry gateware file size: %d\n", size);

	initialize_gateware(pins);
	prepare_gateware_loading(pins);
	int b = 0;
	for (b = 0; b < size; b++) {
	   upload_gateware_byte(pins, buf[b]);
	}
	activate_gateware(pins);
	
	kfree(buf);
}

void loading_radioberry_gateware(struct device *dev, const struct rb2_fpga_pins *pins) {
	printk(KERN_INFO "inside %s function \n", __FUNCTION__);
	
	const struct firmware *fw_entry;
	if (request_firmware(&fw_entry, "radioberry.rbf", dev) != 0 ) {
		   printk(KERN_ERR "gateware radioberry.rbf: Firmware not available\n");
		   return;
	}

	firmware_load(pins, fw_entry->data, fw_entry->size);

	release_firmware(fw_entry);
}

// end of source
