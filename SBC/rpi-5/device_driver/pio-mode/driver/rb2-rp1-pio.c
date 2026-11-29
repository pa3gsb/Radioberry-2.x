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
	
#include <linux/device/bus.h>
#include <linux/kfifo.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/rwsem.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/uaccess.h>

#include "rb2-rp1-pio.h"
#include "rb2-rpi5.h"
#include "rb2-load-fpga.h"
#include "rb2-trx-control.h"
#include "rb2-rx-stream.h"
#include "rb2-tx-stream.h"

#include "radioberry_ioctl.h"

#define VERSION "5.55"
#define VERSION_INT 555

#define DEVICE_NAME "radioberry"
#define RB2_SPI_COMPATIBLE "radioberry_ctrl_spi"
#define RB2_COMMAND_BYTES 6

struct rb2_board_pins {
    struct rb2_fpga_pins fpga;
    struct rb2_rx_pins rx;
    struct rb2_tx_pins tx;
};

struct rb2_device {
    struct radioberry_client_ctx streams;
    struct spi_device *spi;
    u8 *command_tx;
    u8 *command_rx;
    struct miscdevice miscdev;
    struct kref ref;
    struct rw_semaphore io_lock;
    struct mutex command_lock;
    atomic_t opened;
    bool disconnected;
};

/* The GPIO MMIO helpers address one RP1 and one connected HAT. */
static atomic_t rb2_board_claimed = ATOMIC_INIT(0);

static void rb2_free(struct kref *ref)
{
    struct rb2_device *rb = container_of(ref, struct rb2_device, ref);

    kvfree(rb);
}

static int rb2_rp1_pio_init(struct radioberry_client_ctx *ctx,
                            const struct rb2_board_pins *pins)
{
    int ret;

    ret = configure_rx_iq_sm(ctx, &pins->rx);
    if (ret)
        return ret;

    ret = configure_tx_iq_sm(ctx, &pins->tx);
    if (ret)
        radioberry_cleanup_rx_ctx(ctx);
    return ret;
}

static int spi_ctrl_probe(struct spi_device *spi)
{
    int ret = spi_setup(spi);

    if (ret)
        return dev_err_probe(&spi->dev, ret, "cannot set up SPI control\n");
    return 0;
}

static const struct of_device_id rb2_spi_of_match[] = {
    { .compatible = RB2_SPI_COMPATIBLE },
    { }
};
MODULE_DEVICE_TABLE(of, rb2_spi_of_match);

static const struct spi_device_id rb2_spi_ids[] = {
    { RB2_SPI_COMPATIBLE, 0 },
    { }
};
MODULE_DEVICE_TABLE(spi, rb2_spi_ids);

static struct spi_driver radioberry_spi_ctrl_driver = {
    .driver = {
        .name = RB2_SPI_COMPATIBLE,
        .of_match_table = rb2_spi_of_match,
    },
    .id_table = rb2_spi_ids,
    .probe = spi_ctrl_probe,
};

static bool rb2_lock_io(struct rb2_device *rb)
{
    down_read(&rb->io_lock);
    if (READ_ONCE(rb->disconnected)) {
        up_read(&rb->io_lock);
        return false;
    }
    return true;
}

/* Called with fifo_lock held. Each FIFO word begins with its metadata byte. */
static void radioberry_align_fifo_on_meta0(struct radioberry_stream *rx)
{
    u8 word[4];

    while (kfifo_out_peek(&rx->dma_fifo, word, sizeof(word)) == sizeof(word)) {
        if ((word[0] & 0x0f) == 0)
            break;
        kfifo_skip_count(&rx->dma_fifo, sizeof(word));
    }
}

static ssize_t radioberry_read(struct file *file, char __user *buf,
                               size_t count, loff_t *ppos)
{
    struct rb2_device *rb = file->private_data;
    struct radioberry_stream *rx = &rb->streams.rx;
    u8 read_buf[1024];
    unsigned int nrx, samples, copied;
    unsigned long flags;
    long ready;
    ssize_t ret;

    if (!count)
        return 0;
    if (!rb2_lock_io(rb))
        return -ENODEV;

    nrx = READ_ONCE(rx->nrx);
    samples = (504 / (6 * nrx + 2)) * nrx;
    /* The existing SDR firmware passes the frame length in IQ samples.
     * That caller provides space for six bytes per sample despite count.
     * Byte-count callers can request the full frame size instead.
     */
    if (count != samples && count < samples * 6) {
        ret = -EMSGSIZE;
        goto unlock;
    }

    ready = wait_event_interruptible_timeout(rx->queue,
                READ_ONCE(rb->disconnected) || kfifo_len(&rx->dma_fifo) >= samples * 8,
                msecs_to_jiffies(1000));
    if (READ_ONCE(rb->disconnected)) {
        ret = -ENODEV;
        goto unlock;
    }
    if (ready <= 0) {
        ret = ready < 0 ? ready : -EAGAIN;
        goto unlock;
    }

    spin_lock_irqsave(&rx->fifo_lock, flags);
    radioberry_align_fifo_on_meta0(rx);
    copied = kfifo_out(&rx->dma_fifo, read_buf, samples * 8);
    spin_unlock_irqrestore(&rx->fifo_lock, flags);
    up_read(&rb->io_lock);

    /* Strip the metadata byte from each four-byte FIFO word. */
    for (unsigned int i = 0; i < copied / 4; i++) {
        read_buf[i * 3] = read_buf[i * 4 + 1];
        read_buf[i * 3 + 1] = read_buf[i * 4 + 2];
        read_buf[i * 3 + 2] = read_buf[i * 4 + 3];
    }
    copied = (copied / 4) * 3;
    if (!copied)
        return -EIO;
    if (copy_to_user(buf, read_buf, copied))
        return -EFAULT;
    return copied;

unlock:
    up_read(&rb->io_lock);
    return ret;
}

static ssize_t radioberry_write(struct file *file, const char __user *buf,
                                size_t len, loff_t *ppos)
{
    struct rb2_device *rb = file->private_data;
    struct radioberry_stream *tx = &rb->streams.tx;
    u8 *tx_stream;
    long ready;
    ssize_t ret = -ENODEV;

    if (!len)
        return 0;
    if (READ_ONCE(rb->disconnected))
        return -ENODEV;
    if (len > FIFO_SIZE)
        return -EMSGSIZE;
    tx_stream = memdup_user(buf, len);
    if (IS_ERR(tx_stream))
        return PTR_ERR(tx_stream);

    if (rb2_lock_io(rb)) {
        ready = wait_event_interruptible_timeout(tx->queue,
                    READ_ONCE(rb->disconnected) || kfifo_avail(&tx->dma_fifo) >= len,
                    msecs_to_jiffies(1000));
        if (!READ_ONCE(rb->disconnected)) {
            if (ready > 0)
                ret = rb2_tx_stream_write(tx, tx_stream, len);
            else
                ret = ready < 0 ? ready : -EAGAIN;
        }
        up_read(&rb->io_lock);
    }
    kfree(tx_stream);
    return ret;
}

static int radioberry_open(struct inode *inode, struct file *file)
{
    struct rb2_device *rb = container_of(file->private_data, struct rb2_device, miscdev);
    unsigned long flags;

    if (READ_ONCE(rb->disconnected))
        return -ENODEV;
    if (atomic_cmpxchg(&rb->opened, 0, 1))
        return -EBUSY;

    /* misc_deregister() is serialized with this callback, so the probe
     * reference is still held here.
     */
    kref_get(&rb->ref);
    spin_lock_irqsave(&rb->streams.rx.fifo_lock, flags);
    kfifo_reset(&rb->streams.rx.dma_fifo);
    spin_unlock_irqrestore(&rb->streams.rx.fifo_lock, flags);
    spin_lock_irqsave(&rb->streams.tx.fifo_lock, flags);
    kfifo_reset(&rb->streams.tx.dma_fifo);
    rb->streams.tx.primed = false;
    rb->streams.tx.idle_since = 0;
    rb->streams.tx.last_write = 0;
    spin_unlock_irqrestore(&rb->streams.tx.fifo_lock, flags);

    file->private_data = rb;
    return 0;
}

static int radioberry_release(struct inode *inode, struct file *file)
{
    struct rb2_device *rb = file->private_data;

    atomic_set(&rb->opened, 0);
    kref_put(&rb->ref, rb2_free);
    return 0;
}

static long radioberry_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct rb2_device *rb = file->private_data;
    struct rb_info_arg_t request, reply = { 0 };
    void __user *user_arg = (void __user *)arg;
    u8 *tx, *rx;
    int ret;

    if (cmd != RADIOBERRY_IOC_COMMAND)
        return -ENOTTY;
    if (READ_ONCE(rb->disconnected))
        return -ENODEV;
    if (copy_from_user(&request, user_arg, sizeof(request)))
        return -EFAULT;
    if (!rb2_lock_io(rb))
        return -ENODEV;

    mutex_lock(&rb->command_lock);
    tx = rb->command_tx;
    rx = rb->command_rx;
    tx[0] = request.rb_command;
    tx[1] = request.command;
    tx[2] = request.command_data >> 24;
    tx[3] = request.command_data >> 16;
    tx[4] = request.command_data >> 8;
    tx[5] = request.command_data;

    ret = rb2_trx_control(rb->spi, tx, rx, RB2_COMMAND_BYTES);
    if (!ret) {
        /* C0 address 0: C1[1:0] is the sample rate, C4[5:3] the receiver count. */
        if ((tx[1] & 0xfe) == 0)
            rb2_rx_stream_set_format(&rb->streams.rx, tx[2] & 0x03,
                                     ((tx[5] & 0x38) >> 3) + 1);
        reply.rb_command = rx[0];
        reply.major = rx[4];
        reply.minor = rx[5];
        reply.fpga = rx[3] & 0x03;
        reply.nr = (rx[3] & 0x3c) >> 2;
        reply.nt = (rx[3] & 0xc0) >> 6;
        reply.version = VERSION_INT;
    }
    mutex_unlock(&rb->command_lock);
    up_read(&rb->io_lock);

    if (ret)
        return ret;
    if (copy_to_user(user_arg, &reply, sizeof(reply)))
        return -EFAULT;
    return 0;
}

static const struct file_operations radioberry_fops = {
    .owner = THIS_MODULE,
    .open = radioberry_open,
    .release = radioberry_release,
    .write = radioberry_write,
    .read = radioberry_read,
    .unlocked_ioctl = radioberry_ioctl,
    .compat_ioctl = compat_ptr_ioctl,
};

static int rb2_read_board_pins(struct device *dev, struct rb2_board_pins *pins)
{
    struct device_node *np = dev->of_node;
    struct device_node *pio, *rp1, *gpio;
    const struct {
        const char *property;
        unsigned int *pins;
        unsigned int count;
    } groups[] = {
        { "conf-done-gpios", &pins->fpga.conf_done, 1 },
        { "nstatus-gpios", &pins->fpga.nstatus, 1 },
        { "nconfig-gpios", &pins->fpga.nconfig, 1 },
        { "data0-gpios", &pins->fpga.data, 1 },
        { "dclk-gpios", &pins->fpga.dclk, 1 },
        { "rx-clock-gpios", &pins->rx.clock, 1 },
        { "rx-ready-gpios", &pins->rx.ready, 1 },
        { "rx-data-gpios", pins->rx.data, ARRAY_SIZE(pins->rx.data) },
        { "tx-clock-gpios", &pins->tx.clock, 1 },
        { "tx-ready-gpios", &pins->tx.ready, 1 },
        { "tx-data-gpios", &pins->tx.data, 1 },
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

    for (size_t i = 1; i < ARRAY_SIZE(pins->rx.data); i++) {
        if (pins->rx.data[i] != pins->rx.data[0] + i) {
            dev_err(dev, "rx-data-gpios must list D0 through D3 on consecutive GPIOs\n");
            goto out;
        }
    }

    ret = 0;
out:
    of_node_put(gpio);
    return ret;
}

/* The phandles identify the suppliers. Managed links keep them bound while
 * this device uses them and allow probing again after a supplier rebinds.
 */
static struct device *rb2_get_supplier(struct device *dev, const char *property,
                                       const char *compatible, const struct bus_type *bus)
{
    struct device_node *np;
    struct device *supplier;
    struct device_link *link;
    int ret = -EPROBE_DEFER;

    np = of_parse_phandle(dev->of_node, property, 0);
    if (!np)
        return ERR_PTR(dev_err_probe(dev, -EINVAL, "missing '%s' phandle\n", property));
    if (!of_device_is_compatible(np, compatible) || !of_device_is_available(np)) {
        of_node_put(np);
        return ERR_PTR(dev_err_probe(dev, -EINVAL, "invalid '%s' target\n", property));
    }
    supplier = bus_find_device_by_of_node(bus, np);
    of_node_put(np);
    if (!supplier)
        return ERR_PTR(dev_err_probe(dev, -EPROBE_DEFER, "'%s' device is not registered\n",
                                     property));

    link = device_link_add(dev, supplier, DL_FLAG_AUTOPROBE_CONSUMER);
    if (!link)
        ret = -EINVAL;
    else if (READ_ONCE(link->status) == DL_STATE_CONSUMER_PROBE &&
             READ_ONCE(supplier->links.status) == DL_DEV_DRIVER_BOUND)
        return supplier;

    put_device(supplier);
    return ERR_PTR(dev_err_probe(dev, ret, "'%s' supplier is not ready\n", property));
}

static void rb2_stop_streams(struct rb2_device *rb)
{
    radioberry_cleanup_rx_ctx(&rb->streams);
    radioberry_cleanup_tx_ctx(&rb->streams);
}

static int radioberry_probe(struct platform_device *pdev)
{
    struct device *dev = &pdev->dev;
    struct rb2_board_pins pins;
    struct device *spi_dev, *pio_dev;
    struct rb2_device *rb;
    int ret;

    ret = rb2_read_board_pins(dev, &pins);
    if (ret)
        return ret;

    spi_dev = rb2_get_supplier(dev, "spi-control", RB2_SPI_COMPATIBLE, &spi_bus_type);
    if (IS_ERR(spi_dev))
        return PTR_ERR(spi_dev);
    if (READ_ONCE(spi_dev->driver) != &radioberry_spi_ctrl_driver.driver) {
        ret = dev_err_probe(dev, -EBUSY, "SPI control is bound to a different driver\n");
        goto err_spi;
    }

    pio_dev = rb2_get_supplier(dev, "pio", "raspberrypi,rp1-pio", &platform_bus_type);
    if (IS_ERR(pio_dev)) {
        ret = PTR_ERR(pio_dev);
        goto err_spi;
    }
    /* The device link protects the PIO provider after this lookup. */
    put_device(pio_dev);

    if (atomic_cmpxchg(&rb2_board_claimed, 0, 1)) {
        ret = -EBUSY;
        goto err_spi;
    }

    rb = kvzalloc(sizeof(*rb), GFP_KERNEL);
    if (!rb) {
        ret = -ENOMEM;
        goto err_claim;
    }
    kref_init(&rb->ref);
    init_rwsem(&rb->io_lock);
    mutex_init(&rb->command_lock);
    atomic_set(&rb->opened, 0);
    rb->spi = to_spi_device(spi_dev);
    /* Separate DMA-safe buffers for each direction of the SPI transfer. */
    rb->command_tx = devm_kmalloc(dev, RB2_COMMAND_BYTES, GFP_KERNEL);
    rb->command_rx = devm_kmalloc(dev, RB2_COMMAND_BYTES, GFP_KERNEL);
    if (!rb->command_tx || !rb->command_rx) {
        ret = -ENOMEM;
        goto err_free;
    }

    ret = initialize_rpi();
    if (ret)
        goto err_free;
    ret = loading_radioberry_gateware(dev, &pins.fpga);
    if (ret)
        goto err_gpio;
    ret = rb2_trx_initialize();
    if (ret)
        goto err_gpio;

    ret = rb2_rp1_pio_init(&rb->streams, &pins);
    if (ret)
        goto err_gpio;

    rb->miscdev.minor = MISC_DYNAMIC_MINOR;
    rb->miscdev.name = DEVICE_NAME;
    rb->miscdev.fops = &radioberry_fops;
    rb->miscdev.parent = dev;
    ret = misc_register(&rb->miscdev);
    if (ret)
        goto err_streams;

    platform_set_drvdata(pdev, rb);
    dev_info(dev, "Radioberry %s ready, SPI %s, RX SM %d, TX SM %d\n",
             VERSION, dev_name(spi_dev), rb->streams.rx.sm, rb->streams.tx.sm);
    return 0;

err_streams:
    rb2_stop_streams(rb);
err_gpio:
    deinitialize_rpi();
err_free:
    kref_put(&rb->ref, rb2_free);
err_claim:
    atomic_set(&rb2_board_claimed, 0);
err_spi:
    put_device(spi_dev);
    return dev_err_probe(dev, ret, "cannot start Radioberry\n");
}

static void radioberry_remove(struct platform_device *pdev)
{
    struct rb2_device *rb = platform_get_drvdata(pdev);

    WRITE_ONCE(rb->disconnected, true);
    misc_deregister(&rb->miscdev);
    wake_up_interruptible(&rb->streams.rx.queue);
    wake_up_interruptible(&rb->streams.tx.queue);

    /* Wake blocking I/O before waiting for it to leave the hardware. */
    down_write(&rb->io_lock);
    rb2_stop_streams(rb);
    deinitialize_rpi();
    spi_dev_put(rb->spi);
    up_write(&rb->io_lock);

    atomic_set(&rb2_board_claimed, 0);
    kref_put(&rb->ref, rb2_free);
}

static const struct of_device_id of_radioberry_match[] = {
    { .compatible = "sdr,radioberry" },
    { }
};
MODULE_DEVICE_TABLE(of, of_radioberry_match);

/* RX overflow statistics: read with cat, reset with any write. */
static ssize_t rx_stats_show(struct device *dev, struct device_attribute *attr, char *buf)
{
    struct rb2_device *rb = dev_get_drvdata(dev);
    struct radioberry_stream *rx = &rb->streams.rx;
    u64 bytes, dropped, resets;
    unsigned long flags;

    spin_lock_irqsave(&rx->fifo_lock, flags);
    bytes = rx->stat_bytes;
    dropped = rx->stat_dropped;
    resets = rx->stat_resets;
    spin_unlock_irqrestore(&rx->fifo_lock, flags);

    return sysfs_emit(buf, "rx_bytes: %llu\nrx_bytes_dropped: %llu\nrx_fifo_resets: %llu\n",
                      bytes, dropped, resets);
}

static ssize_t rx_stats_store(struct device *dev, struct device_attribute *attr,
                              const char *buf, size_t count)
{
    struct rb2_device *rb = dev_get_drvdata(dev);
    struct radioberry_stream *rx = &rb->streams.rx;
    unsigned long flags;

    spin_lock_irqsave(&rx->fifo_lock, flags);
    rx->stat_bytes = 0;
    rx->stat_dropped = 0;
    rx->stat_resets = 0;
    spin_unlock_irqrestore(&rx->fifo_lock, flags);
    return count;
}
static DEVICE_ATTR_RW(rx_stats);

/* TX statistics: read with cat, reset with any write. TX runs at 48 kHz with
 * four bytes per sample, so 192 bytes in the FIFO are 1 ms of delay.
 */
static ssize_t tx_stats_show(struct device *dev, struct device_attribute *attr, char *buf)
{
    struct rb2_device *rb = dev_get_drvdata(dev);
    struct radioberry_stream *tx = &rb->streams.tx;
    u64 bytes;
    u32 fifo_max, gap_us;
    unsigned long flags;

    spin_lock_irqsave(&tx->fifo_lock, flags);
    bytes = tx->stat_bytes;
    fifo_max = tx->stat_fifo_max;
    gap_us = tx->stat_gap_max_us;
    spin_unlock_irqrestore(&tx->fifo_lock, flags);

    return sysfs_emit(buf, "tx_bytes: %llu\ntx_fifo_max: %u (%u ms)\ntx_gap_max: %u.%u ms\n",
                      bytes, fifo_max, fifo_max / 192, gap_us / 1000, (gap_us % 1000) / 100);
}

static ssize_t tx_stats_store(struct device *dev, struct device_attribute *attr,
                              const char *buf, size_t count)
{
    struct rb2_device *rb = dev_get_drvdata(dev);
    struct radioberry_stream *tx = &rb->streams.tx;
    unsigned long flags;

    spin_lock_irqsave(&tx->fifo_lock, flags);
    tx->stat_bytes = 0;
    tx->stat_fifo_max = 0;
    tx->stat_gap_max_us = 0;
    spin_unlock_irqrestore(&tx->fifo_lock, flags);
    return count;
}
static DEVICE_ATTR_RW(tx_stats);

/* Created after probe succeeds and removed before radioberry_remove(). */
static struct attribute *rb2_attrs[] = {
    &dev_attr_rx_stats.attr,
    &dev_attr_tx_stats.attr,
    NULL,
};
ATTRIBUTE_GROUPS(rb2);

static struct platform_driver radioberry_driver = {
    .driver = {
        .name = DEVICE_NAME,
        .of_match_table = of_radioberry_match,
        .dev_groups = rb2_groups,
    },
    .probe = radioberry_probe,
    .remove = radioberry_remove,
};

static int __init radioberry_init(void)
{
    int ret = spi_register_driver(&radioberry_spi_ctrl_driver);

    if (ret)
        return ret;
    ret = platform_driver_register(&radioberry_driver);
    if (ret)
        spi_unregister_driver(&radioberry_spi_ctrl_driver);
    return ret;
}

static void __exit radioberry_exit(void)
{
    platform_driver_unregister(&radioberry_driver);
    spi_unregister_driver(&radioberry_spi_ctrl_driver);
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
