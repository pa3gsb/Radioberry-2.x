
#include <linux/printk.h>

#include "rb2-trx-control.h"
#include "rb2-rpi5.h"

int rb2_trx_initialize() {	

	// Radioberry control using SPI Mode Pins
	setPinMode(RPI_SPI_CE0,  GPIO_FUNC_SPI);
	setPinMode(RPI_SPI_CE1,  GPIO_FUNC_SPI);

	setPinMode(RPI_SPI_SCLK, GPIO_FUNC_SPI);
	setPinMode(RPI_SPI_MISO, GPIO_FUNC_SPI);
	setPinMode(RPI_SPI_MOSI, GPIO_FUNC_SPI);
	

	printk(KERN_INFO "GPIO ready for SPI control...\n");

	return 0;
}


int rb2_trx_control(struct spi_device *spi, const u8 *tx_buf, u8 *rx_buf,
		    unsigned int count)
{
	struct spi_transfer transfer = {
		.tx_buf = tx_buf,
		.rx_buf = rx_buf,
		.len = count,
	};

	return spi_sync_transfer(spi, &transfer, 1);
}
