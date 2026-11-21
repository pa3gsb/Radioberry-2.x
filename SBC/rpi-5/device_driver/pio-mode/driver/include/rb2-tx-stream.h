#ifndef __RB2_TX_STREAM_H__
#define __RB2_TX_STREAM_H__


typedef unsigned int uint;
#include <linux/pio_rp1.h> 


struct radioberry_client_ctx;
struct radioberry_stream;

struct rb2_tx_pins {
	unsigned int clock;
	unsigned int ready;
	unsigned int data;
};

int configure_tx_iq_sm(struct radioberry_client_ctx *ctx, const struct rb2_tx_pins *pins);
ssize_t rb2_tx_stream_write(struct radioberry_stream *tx, const uint8_t *data, size_t len);
void radioberry_cleanup_tx_ctx(struct radioberry_client_ctx *ctx);


#endif
