/*
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or
distribute this software, either in source code form or as a compiled
binary, for any purpose, commercial or non-commercial, and by any
means.

In jurisdictions that recognize copyright laws, the author or authors
of this software dedicate any and all copyright interest in the
software to the public domain. We make this dedication for the benefit
of the public at large and to the detriment of our heirs and
successors. We intend this dedication to be an overt act of
relinquishment in perpetuity of all present and future rights to this
software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>

*/
	
#include <linux/platform_device.h>  
#include <linux/spi/spi.h>
#include <linux/kfifo.h>
#include <linux/of.h>
#include <linux/of_device.h>
								
#include "rb2-rp1-pio.h"
#include "rb2-rpi5.h"
#include "rb2-load-fpga.h"
#include "rb2-trx-control.h"
#include "rb2-rx-stream.h"
#include "rb2-tx-stream.h"

#include "radioberry_ioctl.h"

#define VERSION "5.55"
#define VERSION_INT 555

static DEFINE_MUTEX(radioberry_mutex); 

#define DEVICE_NAME "radioberry"   
#define DRIVER_NAME "radioberry"
#define CLASS_NAME  "radioberry"        

static int majorNumber;                  	
static struct class*  radioberryCharClass  = NULL; 
static struct device* radioberryCharDevice = NULL; 

static struct radioberry_client_ctx *gctx;
static bool gctx_ready;

struct rb2_board_pins {
    struct rb2_fpga_pins fpga;
    struct rb2_rx_pins rx;
    struct rb2_tx_pins tx;
};

static struct rb2_board_pins board_pins __initdata;

static int __init rb2_rp1_pio_init(const struct rb2_board_pins *pins)
{
    int ret;

    if (gctx_ready) return 0;

    gctx = kzalloc(sizeof(*gctx), GFP_KERNEL);
    if (!gctx) return -ENOMEM;

    ret = configure_rx_iq_sm(gctx, &pins->rx);
    if (ret) goto err_free;

    ret = configure_tx_iq_sm(gctx, &pins->tx);
    if (ret) goto err_rx;

    gctx_ready = true;
	
    pr_info("radioberry: RX SM %d and TX SM %d initialised.\n", gctx->rx.sm, gctx->tx.sm);
    return 0;

err_rx:
    radioberry_cleanup_rx_ctx(gctx);
err_free:
    kfree(gctx);
    gctx = NULL;
    return ret;
}

static void rb2_rp1_pio_deinit(void)
{
    if (!gctx) return;

    gctx_ready = false;
	
    radioberry_cleanup_rx_ctx(gctx);
    radioberry_cleanup_tx_ctx(gctx);

    kfree(gctx);
    gctx = NULL;
    gctx_ready = false;
}


static int spi_ctrl_probe(struct spi_device *spi)
{
	printk(KERN_INFO "inside %s function \n", __FUNCTION__);

	spi_ctrl_dev = spi;
	  
    int ret = spi_setup(spi);
    if (ret) {
        pr_err("Failed to set up SPI communication\n");
        return ret;
    }
    return 0;
}

// Declare the SPI driver structure
static struct spi_driver radioberry_spi_ctrl_driver = {
    .driver = {
        .name = "radioberry_ctrl_spi",  
        .owner = THIS_MODULE,
    },
    .probe = spi_ctrl_probe,
};

static void radioberry_align_fifo_on_meta0(struct radioberry_stream *rx)
{
    uint8_t tmp[4];
    unsigned long flags;

    for (;;) {
        spin_lock_irqsave(&rx->fifo_lock, flags);
        if (kfifo_len(&rx->dma_fifo) < 4) {
            spin_unlock_irqrestore(&rx->fifo_lock, flags);
            return;
        }

        kfifo_out_peek(&rx->dma_fifo, tmp, 4);
        spin_unlock_irqrestore(&rx->fifo_lock, flags);

        if ((tmp[0] & 0x0f) == 0) return;

        spin_lock_irqsave(&rx->fifo_lock, flags);
        kfifo_out(&rx->dma_fifo, tmp, 4);
        spin_unlock_irqrestore(&rx->fifo_lock, flags);
		pr_info("radioberry_read: not aligned word removed\n");
    }
}

ssize_t radioberry_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
    struct radioberry_client_ctx *ctx = file->private_data;
	struct radioberry_stream *rx = &ctx->rx;
    
	unsigned int copied;
	uint8_t read_buf[1024]; 
	
	int nr_samples = (504 / (6 * rx->nrx + 2)) * rx->nrx;
	count = nr_samples * 8;
	long timeout_jiffies = msecs_to_jiffies(1000); 

	if (wait_event_interruptible_timeout(ctx->rx.queue,
										 kfifo_len(&ctx->rx.dma_fifo) >= count,
										 timeout_jiffies) == 0) {
		pr_warn("radioberry_read: timeout waiting for data\n");
		return -EAGAIN; 
	}
	
	radioberry_align_fifo_on_meta0(rx);
	
	unsigned long flags;
	spin_lock_irqsave(&ctx->rx.fifo_lock, flags);
		copied = kfifo_out(&ctx->rx.dma_fifo, read_buf, count);
	spin_unlock_irqrestore(&ctx->rx.fifo_lock, flags);
	
	const size_t in_sample_size  = 4;  
    const size_t out_sample_size = 3;  
    size_t num_samples = copied / in_sample_size;

    if (copied % in_sample_size != 0) {
        pr_warn("radioberry_read: copied=%u not multiple of %zu, dropping tail\n",
                copied, in_sample_size);
        num_samples = copied / in_sample_size;  
    }

    for (size_t i = 0; i < num_samples; i++) {
        size_t in_off  = i * in_sample_size;
        size_t out_off = i * out_sample_size;

        read_buf[out_off + 0] = read_buf[in_off + 1];
        read_buf[out_off + 1] = read_buf[in_off + 2];
        read_buf[out_off + 2] = read_buf[in_off + 3];
    }
    copied = num_samples * out_sample_size;

    if (copied == 0) {
        pr_err("radioberry_read: no data copied from fifo despite readiness (requested=%zu, available=%u)\n",
               count, kfifo_len(&ctx->rx.dma_fifo));
        return -EIO;
    }	

	if (copy_to_user((char *)buf, &read_buf, copied)) return -EFAULT;

    return copied;
}

ssize_t radioberry_write(struct file *file, const char __user *buf, size_t len, loff_t *ppos)
{
    struct radioberry_client_ctx *ctx = file->private_data;
    struct radioberry_stream *tx = &ctx->tx;
    uint8_t *tx_stream;
    long ready;
    ssize_t written;

    if (!len)
        return 0;
    if (len > FIFO_SIZE)
        return -EMSGSIZE;
    tx_stream = memdup_user(buf, len);
    if (IS_ERR(tx_stream))
        return PTR_ERR(tx_stream);

    ready = wait_event_interruptible_timeout(tx->queue,
                    kfifo_avail(&tx->dma_fifo) >= len, msecs_to_jiffies(1000));
    if (ready <= 0) {
        kfree(tx_stream);
        return ready < 0 ? ready : -EAGAIN;
    }

    written = rb2_tx_stream_write(tx, tx_stream, len);
    kfree(tx_stream);
    return written;
}

static int radioberry_open(struct inode *inode, struct file *filep)
{
    printk(KERN_INFO "inside %s function \n", __FUNCTION__);

    if (!mutex_trylock(&radioberry_mutex)) {
        printk(KERN_ALERT "Radioberry Char: Device in use by another process");
        return -EBUSY;
    }
    if (!gctx_ready) {
        mutex_unlock(&radioberry_mutex);
        return -ENODEV;
    }

    unsigned long flags;
    spin_lock_irqsave(&gctx->rx.fifo_lock, flags);
    kfifo_reset(&gctx->rx.dma_fifo);
    spin_unlock_irqrestore(&gctx->rx.fifo_lock, flags);
	spin_lock_irqsave(&gctx->tx.fifo_lock, flags);
    kfifo_reset(&gctx->tx.dma_fifo);
    spin_unlock_irqrestore(&gctx->tx.fifo_lock, flags);

    filep->private_data = gctx;

    pr_info("radioberry: streaming enabled (RX SM %d, TX SM %d)\n", gctx->rx.sm, gctx->tx.sm);
    return 0;
}

static int radioberry_release(struct inode *inode, struct file *filep)
{
    printk(KERN_INFO "inside %s function \n", __FUNCTION__);

    struct radioberry_client_ctx *ctx = filep->private_data;

    if (ctx) {
        filep->private_data = NULL;
    }

    mutex_unlock(&radioberry_mutex);
    return 0;
}

static long radioberry_ioctl(struct file *fp, unsigned int cmd, unsigned long arg){
	
	//printk(KERN_INFO "inside %s function \n", __FUNCTION__);
	struct radioberry_client_ctx *ctx = fp->private_data;
    struct radioberry_stream *rx = &ctx->rx;	

	unsigned char data[6];
	int lnrx = rx->nrx;
	
	int rc;
	struct rb_info_arg_t *rb_info= kmalloc(sizeof(struct rb_info_arg_t), GFP_KERNEL );

	struct rb_info_arg_t rb_info_ret;

	switch(cmd){
		case RADIOBERRY_IOC_COMMAND:
			
			rc = copy_from_user(rb_info, (void *)arg, sizeof(struct rb_info_arg_t));
			
			data[0] = ( rb_info->rb_command           & 0xFF); //MSB  
			data[1] = ( rb_info->command              & 0xFF);
			data[2] = ((rb_info->command_data >> 24)  & 0xFF);
			data[3] = ((rb_info->command_data >> 16)  & 0xFF);
			data[4] = ((rb_info->command_data >>  8)  & 0xFF);
			data[5] = ( rb_info->command_data         & 0xFF);
			
			//printk(KERN_INFO "Command kernel %2X - %2X - %2X - %2X - %2X - %2X \n", data[0], data[1], data[2], data[3], data[4], data[5]);
			if ((data[1] & 0xFE)  == 0x00) lnrx = ((data[5] & 0x38) >> 3) + 1;
	
			rb2_trx_control(data, data, 6); //spi channel 0 // tell the gateware the command.

			rx->nrx = lnrx;
			
			//printk(KERN_INFO "SDR info       %2X - %2X - %2X - %2X - %2X - %2X \n", data[0], data[1], data[2], data[3], data[4], data[5]);
			
			// give feedback to firmware.
			rb_info_ret.rb_command = data[0]; // return the radioberry status information.
			rb_info_ret.major = data[4];
			rb_info_ret.minor = data[5];
			
			rb_info_ret.fpga = data[3] & 0x03; 
			rb_info_ret.nr   = ((data[3] & 0x3C) >> 2);
			rb_info_ret.nt 	 = ((data[3] & 0xC0) >> 6);
			rb_info_ret.version = VERSION_INT; 
			
			if (copy_to_user((struct rb_info_arg_t *)arg, &rb_info_ret, sizeof(struct rb_info_arg_t))) return -EACCES;
	
			break;
		default:
			kfree(rb_info);
			return -ENOTTY;
	}
	kfree(rb_info);
	return 0;
}

static struct file_operations radioberry_fops = {
	.owner 			= THIS_MODULE,
    .open 			= radioberry_open,
    .release 		= radioberry_release,
    .write 			= radioberry_write,
    .read 			= radioberry_read,
	.unlocked_ioctl = radioberry_ioctl
};

static int __init radioberry_probe(struct platform_device *pdev)
{
    struct device *dev = &pdev->dev;
    struct device_node *np = dev->of_node;
    struct device_node *pio, *rp1, *gpio;
    struct rb2_board_pins pins;
    const struct {
        const char *property;
        unsigned int *pins;
        unsigned int count;
    } groups[] = {
        { "conf-done-gpios", &pins.fpga.conf_done, 1 },
        { "nstatus-gpios", &pins.fpga.nstatus, 1 },
        { "nconfig-gpios", &pins.fpga.nconfig, 1 },
        { "data0-gpios", &pins.fpga.data, 1 },
        { "dclk-gpios", &pins.fpga.dclk, 1 },
        { "rx-clock-gpios", &pins.rx.clock, 1 },
        { "rx-ready-gpios", &pins.rx.ready, 1 },
        { "rx-data-gpios", pins.rx.data, ARRAY_SIZE(pins.rx.data) },
        { "tx-clock-gpios", &pins.tx.clock, 1 },
        { "tx-ready-gpios", &pins.tx.ready, 1 },
        { "tx-data-gpios", &pins.tx.data, 1 },
    };
    /* These GPIOs are already used by SPI0. */
    u32 used = BIT(RPI_SPI_CE0) | BIT(RPI_SPI_CE1) | BIT(RPI_SPI_SCLK) |
               BIT(RPI_SPI_MISO) | BIT(RPI_SPI_MOSI);
    int ret = -EINVAL;

    pio = of_parse_phandle(np, "pio", 0);
    if (!pio)
        return dev_err_probe(dev, -EINVAL, "missing 'pio' phandle\n");

    rp1 = of_get_parent(pio);
    of_node_put(pio);
    if (!rp1)
        return dev_err_probe(dev, -EINVAL, "missing RP1 PIO parent\n");
    gpio = of_get_compatible_child(rp1, "raspberrypi,rp1-gpio");
    of_node_put(rp1);
    if (!gpio)
        return dev_err_probe(dev, -EINVAL, "missing RP1 GPIO controller\n");

    for (size_t i = 0; i < ARRAY_SIZE(groups); i++) {
        const char *property = groups[i].property;

        if (of_count_phandle_with_args(np, property, "#gpio-cells") != groups[i].count) {
            dev_err(dev, "%s must specify %u GPIO(s)\n", property, groups[i].count);
            goto out;
        }

        for (unsigned int j = 0; j < groups[i].count; j++) {
            struct of_phandle_args args;
            bool valid;

            if (of_parse_phandle_with_args(np, property, "#gpio-cells", j, &args)) {
                dev_err(dev, "cannot read %s[%u]\n", property, j);
                goto out;
            }

            /* The MMIO and PIO pin APIs use bank 0 offsets and raw levels. */
            valid = args.np == gpio && args.args_count == 2 &&
                    args.args[0] < RP1_PIO_GPIO_COUNT && args.args[1] == 0;
            of_node_put(args.np);
            if (!valid) {
                dev_err(dev, "%s[%u] must be an RP1 bank 0 GPIO with flags 0\n",
                        property, j);
                goto out;
            }
            if (used & BIT(args.args[0])) {
                dev_err(dev, "%s[%u] reuses GPIO %u\n", property, j, args.args[0]);
                goto out;
            }

            groups[i].pins[j] = args.args[0];
            used |= BIT(args.args[0]);
        }
    }

    for (size_t i = 1; i < ARRAY_SIZE(pins.rx.data); i++) {
        if (pins.rx.data[i] != pins.rx.data[0] + i) {
            dev_err(dev, "rx-data-gpios must list D0 through D3 on consecutive GPIOs\n");
            goto out;
        }
    }

    board_pins = pins;
    ret = 0;
out:
    of_node_put(gpio);
    return ret;
}

static const struct of_device_id of_radioberry_match[] = {
		{.compatible = "sdr,radioberry" },
		{/*end of list */},
};

MODULE_DEVICE_TABLE(of, of_radioberry_match);

static struct platform_driver radioberry_driver = {
		.driver = {
				.name = DRIVER_NAME,
				.owner = THIS_MODULE,
				.of_match_table = of_match_ptr(of_radioberry_match),
		},
};

static int __init radioberry_init(void)
{
    int ret;

    pr_info("radioberry: loading version %s (standard RP1-PIO API)\n", VERSION);
    ret = spi_register_driver(&radioberry_spi_ctrl_driver);
    if (ret)
        return ret;

    ret = platform_driver_probe(&radioberry_driver, radioberry_probe);
    if (ret) {
        pr_err("radioberry: no valid GPIO configuration; check the radioberry overlay\n");
        goto err_spi;
    }

    majorNumber = register_chrdev(0, DEVICE_NAME, &radioberry_fops);
    if (majorNumber < 0) {
        ret = majorNumber;
        goto err_platform;
    }

    radioberryCharClass = class_create(CLASS_NAME);
    if (IS_ERR(radioberryCharClass)) {
        ret = PTR_ERR(radioberryCharClass);
        goto err_chrdev;
    }

    radioberryCharDevice = device_create(radioberryCharClass, NULL,
                                        MKDEV(majorNumber, 0), NULL, DEVICE_NAME);
    if (IS_ERR(radioberryCharDevice)) {
        ret = PTR_ERR(radioberryCharDevice);
        goto err_class;
    }

    ret = initialize_rpi();
    if (ret)
        goto err_device;
    loading_radioberry_gateware(radioberryCharDevice, &board_pins.fpga);
    rb2_trx_initialize();

    ret = rb2_rp1_pio_init(&board_pins);
    if (!ret)
        return 0;

    pr_err("radioberry: failed to initialise PIO streams: %d\n", ret);
    deinitialize_rpi();
err_device:
    device_destroy(radioberryCharClass, MKDEV(majorNumber, 0));
err_class:
    class_destroy(radioberryCharClass);
err_chrdev:
    unregister_chrdev(majorNumber, DEVICE_NAME);
err_platform:
    platform_driver_unregister(&radioberry_driver);
err_spi:
    spi_unregister_driver(&radioberry_spi_ctrl_driver);
    return ret;
}

static void __exit radioberry_exit(void)
{
    /* Finish all work and DMA callbacks before releasing their resources. */
    rb2_rp1_pio_deinit();
    device_destroy(radioberryCharClass, MKDEV(majorNumber, 0));
    class_destroy(radioberryCharClass);
    unregister_chrdev(majorNumber, DEVICE_NAME);
    platform_driver_unregister(&radioberry_driver);
    spi_unregister_driver(&radioberry_spi_ctrl_driver);
    deinitialize_rpi();
    mutex_destroy(&radioberry_mutex);
    pr_info("radioberry: Module removed!\n");
}

module_init(radioberry_init);
module_exit(radioberry_exit);

/**
 *
 * Radioberry Driver Info
 *
 */
MODULE_AUTHOR("Johan Maas - pa3gsb@gmail.com");
MODULE_DESCRIPTION("Radioberry SDR device driver. (rpi-5)");
MODULE_LICENSE("GPL");
MODULE_VERSION(VERSION);
