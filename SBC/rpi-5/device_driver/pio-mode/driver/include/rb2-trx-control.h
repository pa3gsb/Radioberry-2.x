#ifndef __RB2_TRX_CONTROL_H__
#define __RB2_TRX_CONTROL_H__

#define GPIO_FUNC_SPI 0  

#define RPI_SPI_CE0   8
#define RPI_SPI_CE1   7
#define RPI_SPI_SCLK 11
#define RPI_SPI_MISO  9
#define RPI_SPI_MOSI 10


#include <linux/spi/spi.h>

int rb2_trx_initialize(void);

int rb2_trx_control(struct spi_device *spi, const u8 *tx_buf, u8 *rx_buf,
		    unsigned int count);


#endif

