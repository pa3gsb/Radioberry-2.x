/*

Radioberry stream handling using the PIO mode of the RP1 IO chip.

Supports the receive stream process:

Input:
Reading RX IQ samples as present in the FPGA receive FIFO of the radioberry radio card.

Output:
The IQ samples are delivered in a KFIFO buffer and available for reading.

Process:
	- Loading PIO program
	- Setting up DMA process
	- Retrieve the IQ samples and fill the KFIFO.
	
	- Unloading the PIO program.
*/

#include <linux/bitfield.h>
#include <linux/errno.h>
#include <linux/types.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/printk.h>

#include "rb2-rp1-pio.h"
#include "rb2-rx-stream.h"
#include "rb2-rpi5.h"

#define RX_PIO_CLKDIV       2
#define RX_PIO_PUSH_BITS    28 /* Four metadata bits and 24 IQ data bits. */
#define RX_PIO_SIDESET_BITS 2  /* One clock bit and one optional side-set enable bit. */

#define rx_iq_sample_wrap_target 0
#define rx_iq_sample_wrap 17


static const uint16_t rx_iq_sample_program_instructions[18];
static const struct pio_program rx_iq_sample_program;
static void dma_restart_work(struct work_struct *w);
static void rx_iq_data_dma_callback(void *param);

static int radioberry_init_ctx(struct radioberry_client_ctx *ctx)
{
    struct radioberry_stream *stream = &ctx->rx;

    INIT_KFIFO(stream->dma_fifo);
    spin_lock_init(&stream->fifo_lock);
    init_waitqueue_head(&stream->queue);
    INIT_WORK(&stream->dma_restart, dma_restart_work);
    atomic_set(&stream->dma_running, 0);
    stream->stopping = false;
    stream->sm = -1;
    stream->prog_offset = -1;
    stream->dma_size = SAMPLE_SIZE;
    stream->nrx = 1;
    stream->meta_synced = false;
    stream->meta_expected = 0;

    stream->xfer_buf = kmalloc(stream->dma_size, GFP_KERNEL);
    return stream->xfer_buf ? 0 : -ENOMEM;
}

int configure_rx_iq_sm(struct radioberry_client_ctx *ctx, const struct rb2_rx_pins *pins)
{
    int ret = radioberry_init_ctx(ctx);

    if (ret)
        return ret;

	initialize_gpio_for_output(pins->clock);
	clr_pin(pins->clock);
	initialize_gpio_for_input(pins->ready);
	for (int i = 0; i < RB2_RX_DATA_PINS; i++)
		initialize_gpio_for_input(pins->data[i]);
		
	ctx->rx.client = rp1_pio_open();
    if (IS_ERR(ctx->rx.client)) {
        ret = PTR_ERR(ctx->rx.client);
        ctx->rx.client = NULL;
        pr_err("radioberry: Failed to open RX PIO client: %d\n", ret);
        goto error_cleanup;
    }

    struct rp1_pio_sm_claim_args args = {0};
    args.mask = 0;
    ctx->rx.sm = rp1_pio_sm_claim(ctx->rx.client, &args);
    if (ctx->rx.sm < 0) {
		pr_err("radioberry: Failed to claim PIO state machine\n");
		ret = ctx->rx.sm;
        goto error_cleanup;
    }
    pr_info("Claimed SM %d on PIO0 for RX\n", ctx->rx.sm);
	
	struct rp1_pio_sm_set_enabled_args notenable_args = {
		.mask = BIT(ctx->rx.sm),
		.enable = false,
	};
	ret = rp1_pio_sm_set_enabled(ctx->rx.client, &notenable_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to disable SM %d\n", ctx->rx.sm);
	}
	pr_info("radioberry: SM %d disabled for RX\n", ctx->rx.sm);
	
	ret = rp1_pio_sm_config_xfer(ctx->rx.client, ctx->rx.sm, PIO_DIR_FROM_SM, SAMPLE_SIZE, 2);
	if (ret < 0) {
		pr_err("radioberry: Failed to configure DMA %d\n", ret);
		goto error_cleanup;
	}
	pr_info("radioberry: Radioberry DMA rp1-pio configured for RX\n");
	
	struct rp1_pio_add_program_args prog_args;
    prog_args.num_instrs = rx_iq_sample_program.length;
    prog_args.origin = RP1_PIO_ORIGIN_ANY;
	ctx->rx.prog_length = rx_iq_sample_program.length;
	memcpy(prog_args.instrs, rx_iq_sample_program_instructions, ctx->rx.prog_length * sizeof(uint16_t));
	
	pr_info("radioberry: #RX-instructions: %d\n", ctx->rx.prog_length);
	
    ctx->rx.prog_offset = rp1_pio_add_program(ctx->rx.client, &prog_args);
    if (ctx->rx.prog_offset < 0) {
        ret = ctx->rx.prog_offset;
        pr_err("radioberry: Failed to add PIO program\n");
        goto error_cleanup;
    }
    pr_info("radioberry: RX Program added at offset %d\n", ctx->rx.prog_offset);

	//initialize IO pins as PIO pins
	struct rp1_gpio_set_function_args init_pio_pin; 
	
	for (int i = 0; i < RB2_RX_DATA_PINS; i++) {
		memset(&init_pio_pin, 0, sizeof(init_pio_pin));
		init_pio_pin.gpio = pins->data[i];
		init_pio_pin.fn = RP1_GPIO_FUNC_PIO;
		ret = rp1_pio_gpio_set_function(ctx->rx.client, &init_pio_pin); 
		if (ret < 0) {
			pr_err("radioberry: Failed to init GPIO %d for PIO\n", pins->data[i]);
			goto error_cleanup;
		}
	}
	init_pio_pin.gpio = pins->ready;
	init_pio_pin.fn = RP1_GPIO_FUNC_PIO;
	ret = rp1_pio_gpio_set_function(ctx->rx.client, &init_pio_pin);
	if (ret < 0) {
		pr_err("radioberry: Failed to init RX ready GPIO for PIO\n");
		goto error_cleanup;
	}
	init_pio_pin.gpio = pins->clock;
	init_pio_pin.fn = RP1_GPIO_FUNC_PIO;
	ret = rp1_pio_gpio_set_function(ctx->rx.client, &init_pio_pin);
	if (ret < 0) {
		pr_err("radioberry: Failed to init RX clock GPIO for PIO\n");
		goto error_cleanup;
	}
	
    // Configureer GPIO richtingen
    for (int i = 0; i < RB2_RX_DATA_PINS; i++) {
        struct rp1_pio_sm_set_pindirs_args dir_args = {
            .sm = ctx->rx.sm, .dirs = 0, .mask = BIT(pins->data[i]),
        };
        ret = rp1_pio_sm_set_pindirs(ctx->rx.client, &dir_args);
        if (ret < 0) {
            pr_err("radioberry: Failed to set data GPIO %d as input\n", pins->data[i]);
            goto error_cleanup;
        }
    }

    struct rp1_pio_sm_set_pindirs_args sample_ready_args = {
			.sm = ctx->rx.sm, .dirs = 0, .mask = BIT(pins->ready),
    };
    ret = rp1_pio_sm_set_pindirs(ctx->rx.client, &sample_ready_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to set SAMPLE_READY as input\n");
        goto error_cleanup;
    }

    struct rp1_pio_sm_set_pindirs_args clock_args = {
        .sm = ctx->rx.sm, .dirs = BIT(pins->clock), .mask = BIT(pins->clock),
    };
    ret = rp1_pio_sm_set_pindirs(ctx->rx.client, &clock_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to set RX_CLOCK as output\n");
        goto error_cleanup;
    }
    pr_info("radioberry: GPIO directions configured for RX SM %d\n", ctx->rx.sm);
	
	struct rp1_pio_sm_set_pins_args  set_pin_args = {
			.sm = ctx->rx.sm, .values = 0, .mask = BIT(pins->clock),
	};
	ret = rp1_pio_sm_set_pins(ctx->rx.client, &set_pin_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to clear RX_CLOCK output\n");
		goto error_cleanup;
	}
	pr_info("radioberry: Pins set to output (rx clock) en input pins\n");
	
	const u32 offset = ctx->rx.prog_offset;
	const u32 wrap_bottom = offset + rx_iq_sample_wrap_target;
	const u32 wrap_top = offset + rx_iq_sample_wrap;
	struct rp1_pio_sm_init_args config_args = {
		.sm = ctx->rx.sm,
		.initial_pc = offset,
		.config = {
			.clkdiv = (u32)RX_PIO_CLKDIV << PROC_PIO_SM0_CLKDIV_INT_LSB,
			.execctrl = PROC_PIO_SM0_EXECCTRL_SIDE_EN_BITS |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_JMP_PIN_BITS, pins->ready) |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_WRAP_TOP_BITS, wrap_top) |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_WRAP_BOTTOM_BITS, wrap_bottom),
			.shiftctrl = PROC_PIO_SM0_SHIFTCTRL_AUTOPUSH_BITS |
				FIELD_PREP(PROC_PIO_SM0_SHIFTCTRL_PUSH_THRESH_BITS, RX_PIO_PUSH_BITS),
			.pinctrl = FIELD_PREP(PROC_PIO_SM0_PINCTRL_SIDESET_COUNT_BITS, RX_PIO_SIDESET_BITS) |
				FIELD_PREP(PROC_PIO_SM0_PINCTRL_IN_BASE_BITS, pins->data[0]) |
				FIELD_PREP(PROC_PIO_SM0_PINCTRL_SIDESET_BASE_BITS, pins->clock),
		},
	};

	ret = rp1_pio_sm_init(ctx->rx.client, &config_args);
	if (ret) {
		pr_err("radioberry: Failed to configure SM\n");
		goto error_cleanup;
	}
	pr_info("radioberry: SM %d configured for RX \n", ctx->rx.sm);


	struct rp1_pio_sm_clear_fifos_args clear_fifos_args = {.sm = ctx->rx.sm};
	ret = rp1_pio_sm_clear_fifos(ctx->rx.client, &clear_fifos_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to clear RX fifo SM %d\n", ctx->rx.sm);
		goto error_cleanup;
	}
	
	struct rp1_pio_sm_set_enabled_args enable_args = {
			.mask = BIT(ctx->rx.sm), .enable = true,
	};
	ret = rp1_pio_sm_set_enabled(ctx->rx.client, &enable_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to enable RX SM %d\n", ctx->rx.sm);
		goto error_cleanup;
	}
	pr_info("radioberry: RX SM %d enabled\n", ctx->rx.sm);
		
	// Start RX DMA transfer
    schedule_work(&ctx->rx.dma_restart); 

	return 0;

error_cleanup:
    radioberry_cleanup_rx_ctx(ctx);
    return ret;	
}

static void dma_restart_work(struct work_struct *w)
{
    struct radioberry_stream *rx = container_of(w, struct radioberry_stream, dma_restart);

	if (READ_ONCE(rx->stopping) || atomic_xchg(&rx->dma_running, 1)) {
        return;
    }

    int ret = rp1_pio_sm_xfer_data(
        rx->client,
        rx->sm,
        PIO_DIR_FROM_SM,
        rx->dma_size,
        rx->xfer_buf,
        0,
        rx_iq_data_dma_callback,
        rx
    );
    if (ret < 0){
		atomic_set(&rx->dma_running, 0);
        pr_err("radioberry: DMA-restart failed: %d\n", ret);
	}
}

static void rx_iq_data_dma_callback(void *param)
{
	struct radioberry_stream *rx = param;

	if (READ_ONCE(rx->stopping))
        return;
	uint8_t *iq_buf = rx->irq_scratch;
	size_t iq_count = 0;

    const u32 *iq_words = rx->xfer_buf;
	
	for (size_t i = 0; i < (rx->dma_size / sizeof(uint32_t)); i++) {
		
		uint8_t meta = (iq_words[i] >> 24) & 0x0F;

        if (!rx->meta_synced) {
            if (meta != 0) continue;       
            rx->meta_synced   = true;
            rx->meta_expected = 0;	
        }
		if (meta != rx->meta_expected) {
                rx->meta_synced   = false;
                continue;
        }
		iq_buf[iq_count++] = (iq_words[i] >> 24) & 0x0F;  
		iq_buf[iq_count++] = (iq_words[i] >> 16) & 0xFF;   
		iq_buf[iq_count++] = (iq_words[i] >>  8) & 0xFF;   
		iq_buf[iq_count++] = (iq_words[i] >>  0) & 0xFF; 

        if (++rx->meta_expected >= 2 * READ_ONCE(rx->nrx)) rx->meta_expected = 0;
    }

	unsigned long flags;
	spin_lock_irqsave(&rx->fifo_lock, flags);
	{
	if (kfifo_avail(&rx->dma_fifo) < iq_count) kfifo_reset(&rx->dma_fifo);
	kfifo_in(&rx->dma_fifo, iq_buf, iq_count);
	}
	spin_unlock_irqrestore(&rx->fifo_lock, flags);

    wake_up_interruptible(&rx->queue);
	atomic_set(&rx->dma_running, 0);
	if (!READ_ONCE(rx->stopping))
        schedule_work(&rx->dma_restart);
}

void radioberry_cleanup_rx_ctx(struct radioberry_client_ctx *ctx)
{
    struct radioberry_stream *stream = &ctx->rx;

    WRITE_ONCE(stream->stopping, true);
    cancel_work_sync(&stream->dma_restart);
    if (stream->client) {
        /* Close disables SMs, synchronizes DMA and releases programs/channels.
         * The caller buffer and callback context must remain alive until then.
         */
        rp1_pio_close(stream->client);
        stream->client = NULL;
    }
    /* A callback already in progress at the stop flag may have queued work. */
    cancel_work_sync(&stream->dma_restart);
    atomic_set(&stream->dma_running, 0);
    kfree(stream->xfer_buf);
    stream->xfer_buf = NULL;
    stream->sm = -1;
    stream->prog_offset = -1;
}

static const uint16_t rx_iq_sample_program_instructions[18] = {
            //     .wrap_target
    0x000f, //  0: jmp    15
    0xbb42, //  1: nop                    side 1 [3]
    0x5004, //  2: in     pins, 4         side 0
    0xbb42, //  3: nop                    side 1 [3]
    0x5004, //  4: in     pins, 4         side 0
    0xbb42, //  5: nop                    side 1 [3]
    0x5004, //  6: in     pins, 4         side 0
    0xbb42, //  7: nop                    side 1 [3]
    0x5004, //  8: in     pins, 4         side 0
    0xbb42, //  9: nop                    side 1 [3]
    0x5004, // 10: in     pins, 4         side 0
    0xbb42, // 11: nop                    side 1 [3]
    0x5004, // 12: in     pins, 4         side 0
    0xbb42, // 13: nop                    side 1 [3]
    0x5004, // 14: in     pins, 4         side 0
    0xba42, // 15: nop                    side 1 [2]
    0xb242, // 16: nop                    side 0 [2]
    0x00c1, // 17: jmp    pin, 1
            //     .wrap
};

static const struct pio_program rx_iq_sample_program = {
    .instructions = rx_iq_sample_program_instructions,
    .length = 18,
    .origin = -1,
};

//end of source
