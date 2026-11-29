#ifndef __RB2_RX_STREAM_H__
#define __RB2_RX_STREAM_H__

typedef unsigned int uint;
#include <linux/pio_rp1.h> 


struct radioberry_client_ctx;
struct radioberry_stream;

#define RB2_RX_DATA_PINS 4

struct rb2_rx_pins {
	unsigned int clock;
	unsigned int ready;
	unsigned int data[RB2_RX_DATA_PINS];
};

int configure_rx_iq_sm(struct radioberry_client_ctx *ctx, const struct rb2_rx_pins *pins);
void radioberry_cleanup_rx_ctx(struct radioberry_client_ctx *ctx);
void rb2_rx_stream_set_format(struct radioberry_stream *rx, unsigned int speed, unsigned int nrx);


#endif
