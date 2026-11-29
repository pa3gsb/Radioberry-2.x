#ifndef __RB2_RP1_PIO_H__
#define __RB2_RP1_PIO_H__


#include <linux/types.h>
#include <linux/ktime.h>
#include <linux/atomic.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/kfifo.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#define RP1_GPIO_FUNC_PIO	7

#define SAMPLE_SIZE 24576		/* largest DMA block, also the rp1-pio bounce buffer size */
#define FIFO_SIZE 	32768
#define RX_DMA_SLOTS	2		/* RX transfers in flight, equal to the bounce buffer count */

	struct radioberry_stream;

	/* One RX transfer: rp1-pio copies the received block into buf before the callback. */
	struct rb2_dma_slot {
		struct radioberry_stream *stream;
		u32 *buf;
		size_t len;
	};

	struct radioberry_stream {
		
		//PIO
		struct rp1_pio_client *client;
		int sm;
		int prog_offset;
		int prog_length;
		
		//DMA
		size_t dma_size;
		/* Caller buffer; rp1-pio owns the coherent DMA bounce buffers. */
		u32 *xfer_buf;
		bool stopping;
		/* SCHED_FIFO thread that submits the DMA transfers: rp1-pio may sleep
		 * there, so the DMA callback (softirq) and write() only wake it.
		 */
		struct task_struct *worker;
		wait_queue_head_t work_wait;
		atomic_t kick;			/* 1: the worker has something to do */
		atomic_t dma_running; 							// TX: 0 = idle, 1 = busy
		atomic_t inflight;		/* RX: submitted transfers without callback */
		unsigned int next_slot;	/* RX: slot for the next submit, worker only */
		struct rb2_dma_slot slots[RX_DMA_SLOTS];

		//FIFO
		DECLARE_KFIFO(dma_fifo, uint8_t, FIFO_SIZE);
		wait_queue_head_t queue;
		spinlock_t fifo_lock;
		
		//META
		int nrx;
		unsigned int speed;		/* RX: 0 = 48k, 1 = 96k, 2 = 192k, 3 = 384k */
		u8 meta_expected;
		bool meta_synced;

		//STATS (protected by fifo_lock)
		u64 stat_bytes;			/* RX/TX: bytes put into dma_fifo */
		u64 stat_dropped;		/* RX: bytes discarded by an overflow reset */
		u64 stat_resets;		/* RX: number of overflow resets */
		u32 stat_fifo_max;		/* TX: highest dma_fifo fill in bytes */
		u32 stat_gap_max_us;	/* TX: longest DMA idle time within a transmission */

		//TX START (protected by fifo_lock)
		bool primed;			/* TX: prefill reached, send single blocks */
		ktime_t idle_since;		/* TX: last DMA completion, 0 when not measuring */
		ktime_t last_write;		/* TX: time of the last write() */

		//one buffer.
		uint8_t irq_scratch[SAMPLE_SIZE];
	};

	struct radioberry_client_ctx {
		struct radioberry_stream rx;
		struct radioberry_stream tx;
	};

	/* Safe from any context, also from the DMA callback. */
	static inline void rb2_stream_kick(struct radioberry_stream *s)
	{
		atomic_set(&s->kick, 1);
		wake_up(&s->work_wait);
	}

	/* The worker wakes on a kick, and every 100 ms to retry after an error. */
	#define RB2_WORKER_IDLE_MS	100

	static inline void rb2_stream_wait_kick(struct radioberry_stream *s)
	{
		wait_event_interruptible_timeout(s->work_wait,
			atomic_read(&s->kick) || kthread_should_stop(),
			msecs_to_jiffies(RB2_WORKER_IDLE_MS));
		/* Cleared before the work: a kick from now on runs it again. */
		atomic_set(&s->kick, 0);
	}

	
#endif
