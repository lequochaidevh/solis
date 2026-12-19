#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/spi/spi.h>
#include <linux/mutex.h>

#define NUM_CS   2
#define REG_SIZE 256

static struct platform_device *stub_pdev;
static struct spi_controller * stub_ctlr;
static struct spi_device *     stub_spidev[NUM_CS];

/* Separate 256-byte RAM register maps for CS0 and CS1 */
static u8 sim_regs[NUM_CS][REG_SIZE];
static DEFINE_MUTEX(reg_lock);

/* 1. Handle SPI transactions for both CS0 and CS1 */
static int spi_stub_transfer_one_message(struct spi_controller *ctlr, struct spi_message *mesg) {
    struct spi_transfer *xfer;
    u8                   cs               = mesg->spi->chip_select;
    u8                   current_reg_addr = 0;
    bool                 is_read_op       = false;
    bool                 first_byte       = true;

    if (cs >= NUM_CS) {
        mesg->status = -EINVAL;
        spi_finalize_current_message(ctlr);
        return -EINVAL;
    }

    mutex_lock(&reg_lock);

    list_for_each_entry(xfer, &mesg->transfers, transfer_list) {
        const u8 *   tx = xfer->tx_buf;
        u8 *         rx = xfer->rx_buf;
        unsigned int i;

        for (i = 0; i < xfer->len; i++) {
            u8 tx_val = tx ? tx[i] : 0x00;
            u8 rx_val = 0x00;

            if (first_byte) {
                is_read_op       = (tx_val & 0x80) != 0;
                current_reg_addr = tx_val & 0x7F;
                first_byte       = false;
            } else {
                if (is_read_op) {
                    rx_val = sim_regs[cs][current_reg_addr];
                } else {
                    sim_regs[cs][current_reg_addr] = tx_val;
                }
                current_reg_addr = (current_reg_addr + 1) % REG_SIZE;
            }

            if (rx) rx[i] = rx_val;
        }
    }

    mutex_unlock(&reg_lock);

    mesg->status = 0;
    spi_finalize_current_message(ctlr);
    return 0;
}

/* Helper to format register dump for a specific CS */
static ssize_t dump_cs_regs(u8 cs, char *buf) {
    int len = 0;
    int row, col;

    mutex_lock(&reg_lock);
    len += scnprintf(buf + len, PAGE_SIZE - len, "[CS%u] 0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\n", cs);
    for (row = 0; row < 16; row++) {
        len += scnprintf(buf + len, PAGE_SIZE - len, "%02x:  ", row * 16);
        for (col = 0; col < 16; col++) {
            len += scnprintf(buf + len, PAGE_SIZE - len, "%02x ", sim_regs[cs][row * 16 + col]);
        }
        len += scnprintf(buf + len, PAGE_SIZE - len, "\n");
    }
    mutex_unlock(&reg_lock);

    return len;
}

/* Helper to write/clean registers for a specific CS */
static ssize_t store_cs_regs(u8 cs, const char *buf, size_t count) {
    char         kbuf[64];
    char *       p, *token;
    unsigned int addr, val;

    if (count >= sizeof(kbuf)) return -EINVAL;

    memcpy(kbuf, buf, count);
    kbuf[count] = '\0';

    /* Strip trailing newline/spaces */
    p = strim(kbuf);

    mutex_lock(&reg_lock);

    if (strcmp(p, "clean") == 0) {
        memset(sim_regs[cs], 0x00, REG_SIZE);
        mutex_unlock(&reg_lock);
        return count;
    }

    /* Parse first token: address (supports hex 0x05 or decimal 5) */
    token = strsep(&p, " \t");
    if (!token || kstrtouint(token, 0, &addr) != 0 || addr >= REG_SIZE) {
        mutex_unlock(&reg_lock);
        return -EINVAL;
    }

    /* Parse remaining tokens as sequential byte values (e.g., "0x05 0x01" or "0x10 0x11 0x33...") */
    while ((token = strsep(&p, " \t")) != NULL) {
        if (*token == '\0') continue;
        if (kstrtouint(token, 0, &val) != 0) {
            mutex_unlock(&reg_lock);
            return -EINVAL;
        }
        sim_regs[cs][addr] = (u8)(val & 0xFF);
        addr               = (addr + 1) % REG_SIZE;
    }

    mutex_unlock(&reg_lock);
    return count;
}

/* Sysfs attributes: regs_cs0 and regs_cs1 */
static ssize_t regs_cs0_show(struct device *dev, struct device_attribute *attr, char *buf) {
    return dump_cs_regs(0, buf);
}
static ssize_t regs_cs0_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
    return store_cs_regs(0, buf, count);
}

static ssize_t regs_cs1_show(struct device *dev, struct device_attribute *attr, char *buf) {
    return dump_cs_regs(1, buf);
}
static ssize_t regs_cs1_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
    return store_cs_regs(1, buf, count);
}

static DEVICE_ATTR_RW(regs_cs0);
static DEVICE_ATTR_RW(regs_cs1);

static int __init spi_stub_init(void) {
    int ret, i;

    memset(sim_regs, 0x00, sizeof(sim_regs));

    stub_pdev = platform_device_register_simple("spi-stub", -1, NULL, 0);
    if (IS_ERR(stub_pdev)) return PTR_ERR(stub_pdev);

    ret = device_create_file(&stub_pdev->dev, &dev_attr_regs_cs0);
    if (ret) goto err_pdev;

    ret = device_create_file(&stub_pdev->dev, &dev_attr_regs_cs1);
    if (ret) goto err_cs0_file;

    stub_ctlr = spi_alloc_master(&stub_pdev->dev, 0);
    if (!stub_ctlr) {
        ret = -ENOMEM;
        goto err_cs1_file;
    }

    stub_ctlr->bus_num              = -1;
    stub_ctlr->num_chipselect       = NUM_CS;
    stub_ctlr->mode_bits            = SPI_CPOL | SPI_CPHA;
    stub_ctlr->transfer_one_message = spi_stub_transfer_one_message;

    ret = spi_register_controller(stub_ctlr);
    if (ret) {
        spi_controller_put(stub_ctlr);
        goto err_cs1_file;
    }

    /* Register child SPI devices for CS0 and CS1 */
    for (i = 0; i < NUM_CS; i++) {
        struct spi_board_info chip = {
            .modalias     = "spi-stub-dev",
            .max_speed_hz = 1000000,
            .bus_num      = stub_ctlr->bus_num,
            .chip_select  = i,
            .mode         = SPI_MODE_0,
        };

        stub_spidev[i] = spi_new_device(stub_ctlr, &chip);
        if (!stub_spidev[i]) {
            ret = -ENODEV;
            goto err_spidev;
        }
    }

    pr_info("spi_stub: Multi-CS ready on spi%d.0 and spi%d.1\n", stub_ctlr->bus_num, stub_ctlr->bus_num);
    return 0;

err_spidev:
    while (--i >= 0) {
        if (stub_spidev[i]) spi_unregister_device(stub_spidev[i]);
    }
    spi_unregister_controller(stub_ctlr);
err_cs1_file:
    device_remove_file(&stub_pdev->dev, &dev_attr_regs_cs1);
err_cs0_file:
    device_remove_file(&stub_pdev->dev, &dev_attr_regs_cs0);
err_pdev:
    platform_device_unregister(stub_pdev);
    return ret;
}

static void __exit spi_stub_exit(void) {
    int i;
    for (i = 0; i < NUM_CS; i++) {
        if (stub_spidev[i]) spi_unregister_device(stub_spidev[i]);
    }
    if (stub_ctlr) spi_unregister_controller(stub_ctlr);
    if (stub_pdev) {
        device_remove_file(&stub_pdev->dev, &dev_attr_regs_cs1);
        device_remove_file(&stub_pdev->dev, &dev_attr_regs_cs0);
        platform_device_unregister(stub_pdev);
    }
    pr_info("spi_stub: unloaded\n");
}

module_init(spi_stub_init);
module_exit(spi_stub_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Multi-CS Simulated SPI Controller with RAM Register Maps");
