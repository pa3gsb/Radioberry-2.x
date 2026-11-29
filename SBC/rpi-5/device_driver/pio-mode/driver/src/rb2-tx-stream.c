/*
Radioberry 2 TX stream handling using RP1 PIO

Transmits TX IQ samples from a KFIFO buffer over the FPGA FIFO.
*/

#include <linux/bitfield.h>
#include <linux/errno.h>
#include <linux/types.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/printk.h>
#include <linux/kthread.h>
#include <linux/sched.h>

#include "rb2-rp1-pio.h"
#include "rb2-tx-stream.h"
#include "rb2-rpi5.h"


/* TX runs at 48 kHz with four bytes per sample: 192 bytes are 1 ms. */
#define TX_SAMPLE_SIZE		1024	/* DMA block, 5.3 ms */
#define TX_PREFILL_SIZE		5760	/* first block waits for 30 ms of samples */
#define TX_IDLE_MS		50	/* no write for this long starts a new transmission */

#define TX_PIO_CLKDIV       8
#define TX_PIO_SIDESET_BITS 2 /* One clock bit and one optional side-set enable bit. */
#define TX_PIO_OUT_BITS     1 /* Serial IQ data. */

#define tx_iq_sample_wrap_target 0
#define tx_iq_sample_wrap 8

static const uint16_t tx_iq_sample_program_instructions[9];
static const struct pio_program tx_iq_sample_program;

static void tx_iq_data_dma_callback(void *param);
static int tx_worker_fn(void *arg);


static int radioberry_init_tx_ctx(struct radioberry_client_ctx *ctx)
{
    struct radioberry_stream *stream = &ctx->tx;

    INIT_KFIFO(stream->dma_fifo);
    spin_lock_init(&stream->fifo_lock);
    init_waitqueue_head(&stream->queue);
    init_waitqueue_head(&stream->work_wait);
    atomic_set(&stream->kick, 0);
    stream->worker = NULL;
    atomic_set(&stream->dma_running, 0);
    stream->stopping = false;
    stream->sm = -1;
    stream->prog_offset = -1;
    stream->dma_size = TX_SAMPLE_SIZE;
    stream->primed = false;
    stream->idle_since = 0;
    stream->last_write = 0;

    stream->xfer_buf = kmalloc(stream->dma_size, GFP_KERNEL);
    return stream->xfer_buf ? 0 : -ENOMEM;
}

int configure_tx_iq_sm(struct radioberry_client_ctx *ctx, const struct rb2_tx_pins *pins)
{
    const unsigned int tx_pio_pins[] = { pins->ready, pins->data, pins->clock };
    int ret = radioberry_init_tx_ctx(ctx);

    if (ret)
        return ret;

    initialize_gpio_for_input(pins->ready);
    initialize_gpio_for_output(pins->clock);
	clr_pin(pins->clock);
    initialize_gpio_for_output(pins->data);
	clr_pin(pins->data);

    ctx->tx.client = rp1_pio_open();
    if (IS_ERR(ctx->tx.client)) {
        ret = PTR_ERR(ctx->tx.client);
        ctx->tx.client = NULL;
        pr_err("radioberry: Failed to open TX PIO client: %d\n", ret);
        goto error_cleanup;
    }

    struct rp1_pio_sm_claim_args args = {0};
    ctx->tx.sm = rp1_pio_sm_claim(ctx->tx.client, &args);
    if (ctx->tx.sm < 0) {
        pr_err("radioberry: Failed to claim TX PIO state machine\n");
        ret = ctx->tx.sm;
        goto error_cleanup;
    }
	pr_info("radioberry: Claimed SM %d on PIO0 for TX\n", ctx->tx.sm);
	
	struct rp1_pio_sm_set_enabled_args notenable_args = {
		.mask = BIT(ctx->tx.sm),
		.enable = false,
	};
	ret = rp1_pio_sm_set_enabled(ctx->tx.client, &notenable_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to disable TX SM %d\n", ctx->tx.sm);
	}
	pr_info("radioberry: SM %d disabled for TX\n", ctx->tx.sm);
	
	
    ret = rp1_pio_sm_config_xfer(ctx->tx.client, ctx->tx.sm, PIO_DIR_TO_SM, TX_SAMPLE_SIZE, 2);
    if (ret < 0) {
        pr_err("radioberry: Failed to configure TX DMA %d\n", ret);
        goto error_cleanup;
    }
	pr_info("radioberry: Radioberry DMA rp1-pio configured for TX\n");

    struct rp1_pio_add_program_args prog_args;
    prog_args.num_instrs = tx_iq_sample_program.length;
    prog_args.origin = RP1_PIO_ORIGIN_ANY;
    ctx->tx.prog_length = tx_iq_sample_program.length;
    memcpy(prog_args.instrs, tx_iq_sample_program_instructions, ctx->tx.prog_length * sizeof(uint16_t));
	
	pr_info("radioberry: #TX-instructions: %d\n", ctx->tx.prog_length);

    ctx->tx.prog_offset = rp1_pio_add_program(ctx->tx.client, &prog_args);
    if (ctx->tx.prog_offset < 0) {
        ret = ctx->tx.prog_offset;
        pr_err("radioberry: Failed to add TX PIO program\n");
        goto error_cleanup;
    }
	
	pr_info("radioberry: TX Program added at offset %d\n", ctx->tx.prog_offset);

    struct rp1_gpio_set_function_args init_pio_pin;
    for (int i = 0; i < ARRAY_SIZE(tx_pio_pins); i++) {
        memset(&init_pio_pin, 0, sizeof(init_pio_pin));
        init_pio_pin.gpio = tx_pio_pins[i];
        init_pio_pin.fn = RP1_GPIO_FUNC_PIO;
        ret = rp1_pio_gpio_set_function(ctx->tx.client, &init_pio_pin);
        if (ret < 0) {
            pr_err("radioberry: Failed to init TX GPIO %d for PIO\n", tx_pio_pins[i]);
            goto error_cleanup;
        }
    }

    struct rp1_pio_sm_set_pindirs_args sample_ready_args = {
			.sm = ctx->tx.sm, .dirs = 0, .mask = BIT(pins->ready),
    };
    ret = rp1_pio_sm_set_pindirs(ctx->tx.client, &sample_ready_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to set TX SAMPLE_READY as input\n");
        goto error_cleanup;
    }

	struct rp1_gpio_set_pulls_args pulls = {
		.gpio = pins->ready,
		.up = false,
		.down = true,
	};
	ret = rp1_pio_gpio_set_pulls(ctx->tx.client, &pulls);
	if (ret < 0) {
		pr_warn("radioberry: Failed to enable pull-down on TX ready GPIO\n");
	}

	struct rp1_pio_sm_set_pindirs_args sample_data_args = {
			.sm = ctx->tx.sm, .dirs = BIT(pins->data), .mask = BIT(pins->data),
    };
    ret = rp1_pio_sm_set_pindirs(ctx->tx.client, &sample_data_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to set TX SAMPLE_DATA as output\n");
        goto error_cleanup;
    }

    struct rp1_pio_sm_set_pindirs_args clock_args = {
        .sm = ctx->tx.sm, .dirs = BIT(pins->clock), .mask = BIT(pins->clock),
    };
    ret = rp1_pio_sm_set_pindirs(ctx->tx.client, &clock_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to set TX CLOCK as output\n");
        goto error_cleanup;
    }
	
	struct rp1_pio_sm_set_pins_args  set_pin_args = {
			.sm = ctx->tx.sm, .values = 0, .mask = BIT(pins->clock),
	};
	ret = rp1_pio_sm_set_pins(ctx->tx.client, &set_pin_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to clear TX_CLOCK output\n");
		goto error_cleanup;
	}
	
	pr_info("radioberry: GPIO directions configured for TX SM %d\n", ctx->tx.sm);

	const u32 offset = ctx->tx.prog_offset;
	const u32 wrap_bottom = offset + tx_iq_sample_wrap_target;
	const u32 wrap_top = offset + tx_iq_sample_wrap;
	struct rp1_pio_sm_init_args config_args = {
		.sm = ctx->tx.sm,
		.initial_pc = offset,
		.config = {
			.clkdiv = (u32)TX_PIO_CLKDIV << PROC_PIO_SM0_CLKDIV_INT_LSB,
			.execctrl = PROC_PIO_SM0_EXECCTRL_SIDE_EN_BITS |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_JMP_PIN_BITS, pins->ready) |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_WRAP_TOP_BITS, wrap_top) |
				FIELD_PREP(PROC_PIO_SM0_EXECCTRL_WRAP_BOTTOM_BITS, wrap_bottom),
			/* Shift left, 32-bit pull threshold, explicit PULL. */
			.shiftctrl = 0,
			.pinctrl = FIELD_PREP(PROC_PIO_SM0_PINCTRL_SIDESET_COUNT_BITS, TX_PIO_SIDESET_BITS) |
				FIELD_PREP(PROC_PIO_SM0_PINCTRL_SIDESET_BASE_BITS, pins->clock) |
				FIELD_PREP(PROC_PIO_SM0_PINCTRL_OUT_COUNT_BITS, TX_PIO_OUT_BITS) |
				FIELD_PREP(PROC_PIO_SM0_PINCTRL_OUT_BASE_BITS, pins->data),
		},
	};

    ret = rp1_pio_sm_init(ctx->tx.client, &config_args);
    if (ret) {
        pr_err("radioberry: Failed to configure TX SM\n");
        goto error_cleanup;
    }
	pr_info("radioberry: SM %d configured for TX \n", ctx->tx.sm);

	struct rp1_pio_sm_clear_fifos_args clear_fifos_args = {.sm = ctx->tx.sm};
	ret = rp1_pio_sm_clear_fifos(ctx->tx.client, &clear_fifos_args);
	if (ret < 0) {
		pr_err("radioberry: Failed to clear TX fifo SM %d\n", ctx->tx.sm);
		goto error_cleanup;
	}

    struct rp1_pio_sm_set_enabled_args enable_args = {
        .mask = BIT(ctx->tx.sm), .enable = true,
    };
    ret = rp1_pio_sm_set_enabled(ctx->tx.client, &enable_args);
    if (ret < 0) {
        pr_err("radioberry: Failed to enable TX SM %d\n", ctx->tx.sm);
        goto error_cleanup;
    }
	pr_info("radioberry: TX SM %d enabled\n", ctx->tx.sm);

    ctx->tx.worker = kthread_run(tx_worker_fn, &ctx->tx, "rb2-tx");
    if (IS_ERR(ctx->tx.worker)) {
        ret = PTR_ERR(ctx->tx.worker);
        ctx->tx.worker = NULL;
        pr_err("radioberry: Failed to start TX worker: %d\n", ret);
        goto error_cleanup;
    }
    sched_set_fifo(ctx->tx.worker);

    return 0;

error_cleanup:
    radioberry_cleanup_tx_ctx(ctx);
    return ret;
}

ssize_t rb2_tx_stream_write(struct radioberry_stream *tx, const uint8_t *data, size_t len)
{
    ssize_t written;
    unsigned long flags;
    bool should_schedule = false;
    ktime_t now = ktime_get();

    spin_lock_irqsave(&tx->fifo_lock, flags);
    /* The firmware writes only while transmitting. A pause starts a new
     * transmission: drop the stale tail and build the prefill again.
     */
    if (tx->last_write && ktime_ms_delta(now, tx->last_write) > TX_IDLE_MS) {
        kfifo_reset(&tx->dma_fifo);
        tx->primed = false;
        tx->idle_since = 0;
    }
    tx->last_write = now;

    written = kfifo_in(&tx->dma_fifo, data, len);
    tx->stat_bytes += written;
    if (kfifo_len(&tx->dma_fifo) > tx->stat_fifo_max)
        tx->stat_fifo_max = kfifo_len(&tx->dma_fifo);
    if (!atomic_read(&tx->dma_running) &&
        kfifo_len(&tx->dma_fifo) >= (tx->primed ? tx->dma_size : TX_PREFILL_SIZE))
        should_schedule = true;
    spin_unlock_irqrestore(&tx->fifo_lock, flags);

    if (should_schedule && !READ_ONCE(tx->stopping))
        rb2_stream_kick(tx);

    return written;
}

static void tx_dma_kick_now(struct radioberry_stream *tx)
{
    size_t actual;
    unsigned long flags;

    if (READ_ONCE(tx->stopping))
        return;

    spin_lock_irqsave(&tx->fifo_lock, flags);
    if (kfifo_len(&tx->dma_fifo) < (tx->primed ? tx->dma_size : TX_PREFILL_SIZE) ||
        atomic_xchg(&tx->dma_running, 1)) {
        spin_unlock_irqrestore(&tx->fifo_lock, flags);
        return;
    }
    tx->primed = true;
    if (tx->idle_since) {
        s64 gap_us = ktime_us_delta(ktime_get(), tx->idle_since);

        if (gap_us > tx->stat_gap_max_us)
            tx->stat_gap_max_us = min_t(s64, gap_us, U32_MAX);
        tx->idle_since = 0;
    }
    uint8_t *iq_buf = tx->irq_scratch;
    actual = kfifo_out(&tx->dma_fifo, iq_buf, tx->dma_size);
    spin_unlock_irqrestore(&tx->fifo_lock, flags);

    u32 *tx_words = tx->xfer_buf;

    wake_up_interruptible(&tx->queue);
    for (size_t i = 0; i < (actual / sizeof(uint32_t)); i++) {
        tx_words[i] = (((u32)iq_buf[i*4+0] << 24) |
                       (iq_buf[i*4+1] << 16) |
                       (iq_buf[i*4+2] <<  8) |
                        iq_buf[i*4+3]);
    }
	
    int ret = rp1_pio_sm_xfer_data(tx->client, tx->sm, PIO_DIR_TO_SM,
                                   actual, tx_words, 0,
                                   tx_iq_data_dma_callback, tx);
    if (ret < 0) {
        pr_err("radioberry: TX xfer start failed: %d\n", ret);
        atomic_set(&tx->dma_running, 0);
    }
}

/* SCHED_FIFO: submits TX blocks ahead of normal tasks, on any CPU. */
static int tx_worker_fn(void *arg)
{
    struct radioberry_stream *tx = arg;

    while (!kthread_should_stop()) {
        rb2_stream_wait_kick(tx);
        tx_dma_kick_now(tx);
    }
    return 0;
}

static void tx_iq_data_dma_callback(void *param)
{
    struct radioberry_stream *tx = param;
    unsigned long flags;

    /* Start timing the DMA idle period until the next block is submitted. */
    spin_lock_irqsave(&tx->fifo_lock, flags);
    if (tx->primed)
        tx->idle_since = ktime_get();
    spin_unlock_irqrestore(&tx->fifo_lock, flags);

    atomic_set(&tx->dma_running, 0);
    /* xfer_data allocates with GFP_KERNEL: submit only from the worker. */
    if (!READ_ONCE(tx->stopping))
        rb2_stream_kick(tx);
}

void radioberry_cleanup_tx_ctx(struct radioberry_client_ctx *ctx)
{
    struct radioberry_stream *stream = &ctx->tx;

    WRITE_ONCE(stream->stopping, true);
    /* No new submits from here; a late callback's kick only wakes the queue. */
    if (stream->worker) {
        kthread_stop(stream->worker);
        stream->worker = NULL;
    }
    if (stream->client) {
        /* Close disables SMs, synchronizes DMA and releases programs/channels.
         * The caller buffer and callback context must remain alive until then.
         */
        rp1_pio_close(stream->client);
        stream->client = NULL;
    }
    atomic_set(&stream->dma_running, 0);
    kfree(stream->xfer_buf);
    stream->xfer_buf = NULL;
    stream->sm = -1;
    stream->prog_offset = -1;
}

static const uint16_t tx_iq_sample_program_instructions[9] = {
            //     .wrap_target
    0x1ac2, //  0: jmp    pin, 2          side 1 [2]
    0x1200, //  1: jmp    0               side 0 [2]
    0xb242, //  2: nop                    side 0 [2]
    0xe03f, //  3: set    x, 31
    0x80a0, //  4: pull   block
    0x6001, //  5: out    pins, 1
    0xba42, //  6: nop                    side 1 [2]
    0x1245, //  7: jmp    x--, 5          side 0 [2]
    0x0000, //  8: jmp    0
            //     .wrap
};

static const struct pio_program tx_iq_sample_program = {
    .instructions = tx_iq_sample_program_instructions,
    .length = 9,
    .origin = -1,
};


//end of source
