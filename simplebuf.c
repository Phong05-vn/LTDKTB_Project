
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/kernel.h>

#define DEVICE_NAME "simplebuf"
#define CLASS_NAME  "simplebuf"
#define BUFFER_SIZE 128
#define NUM_DEVICES 2

struct simplebuf_device {
    struct cdev cdev;
    dev_t devno;
    char buffer[BUFFER_SIZE];
    size_t data_size;
};

static dev_t base_devno;
static struct class *simplebuf_class;
static struct simplebuf_device devices[NUM_DEVICES];

/* Open */
static int simplebuf_open(struct inode *inode,
                          struct file *filp)
{
    struct simplebuf_device *dev;

    dev = container_of(inode->i_cdev,
                       struct simplebuf_device, cdev);

    filp->private_data = dev;

    pr_info("simplebuf: open minor=%d\n", iminor(inode));

    return 0;
}

/* Release */
static int simplebuf_release(struct inode *inode,
                             struct file *filp)
{
    pr_info("simplebuf: release minor=%d\n",
            iminor(inode));

    return 0;
}

/* Read */
static ssize_t simplebuf_read(struct file *filp,
                              char __user *buf,
                              size_t count,
                              loff_t *ppos)
{
    struct simplebuf_device *dev = filp->private_data;
    size_t n, remaining;

    if (*ppos < 0)
        return -EINVAL;

    if (*ppos >= dev->data_size)
        return 0;

    n = min(count, dev->data_size - (size_t)*ppos);

    remaining = copy_to_user(
        buf, dev->buffer + *ppos, n);

    if (remaining == n)
        return -EFAULT;

    n -= remaining;
    *ppos += n;

    return n;
}

/* Write */
static ssize_t simplebuf_write(struct file *filp,
                               const char __user *buf,
                               size_t count,
                               loff_t *ppos)
{
    struct simplebuf_device *dev = filp->private_data;
    size_t n, remaining;

    if (*ppos < 0)
        return -EINVAL;

    if (*ppos >= BUFFER_SIZE)
        return -ENOSPC;

    n = min(count, (size_t)BUFFER_SIZE - (size_t)*ppos);

    remaining = copy_from_user(
        dev->buffer + *ppos, buf, n);

    if (remaining == n)
        return -EFAULT;

    n -= remaining;
    *ppos += n;

    if (*ppos > dev->data_size)
        dev->data_size = *ppos;

    return n;
}

/* Lseek */
static loff_t simplebuf_llseek(struct file *filp,
                               loff_t off,
                               int whence)
{
    struct simplebuf_device *dev = filp->private_data;

    return fixed_size_llseek(
        filp, off, whence, dev->data_size);
}

/* File operations */
static const struct file_operations simplebuf_fops = {
    .owner   = THIS_MODULE,
    .open    = simplebuf_open,
    .release = simplebuf_release,
    .read    = simplebuf_read,
    .write   = simplebuf_write,
    .llseek  = simplebuf_llseek,
};

/* Module initialization */
static int __init simplebuf_init(void)
{
    struct device *dev;
    int ret, i;

    ret = alloc_chrdev_region(
        &base_devno, 0, NUM_DEVICES, DEVICE_NAME);

    if (ret < 0)
        return ret;

    simplebuf_class = class_create(CLASS_NAME);

    if (IS_ERR(simplebuf_class)) {
        ret = PTR_ERR(simplebuf_class);
        goto err_region;
    }

    for (i = 0; i < NUM_DEVICES; i++) {
        devices[i].devno = MKDEV(
            MAJOR(base_devno), MINOR(base_devno) + i);

        cdev_init(&devices[i].cdev, &simplebuf_fops);
        devices[i].cdev.owner = THIS_MODULE;

        ret = cdev_add(&devices[i].cdev,
                       devices[i].devno, 1);

        if (ret)
            goto err_devices;

        dev = device_create(
            simplebuf_class,
            NULL,
            devices[i].devno,
            NULL,
            "simplebuf%d", i);

        if (IS_ERR(dev)) {
            ret = PTR_ERR(dev);
            cdev_del(&devices[i].cdev);
            goto err_devices;
        }
    }

    pr_info("simplebuf: loaded major=%d\n",
            MAJOR(base_devno));

    return 0;

err_devices:
    while (--i >= 0) {
        device_destroy(simplebuf_class, devices[i].devno);
        cdev_del(&devices[i].cdev);
    }

    class_destroy(simplebuf_class);

err_region:
    unregister_chrdev_region(base_devno, NUM_DEVICES);
    return ret;
}

/* Module exit */
static void __exit simplebuf_exit(void)
{
    int i;

    for (i = 0; i < NUM_DEVICES; i++) {
        device_destroy(simplebuf_class, devices[i].devno);
        cdev_del(&devices[i].cdev);
    }

    class_destroy(simplebuf_class);

    unregister_chrdev_region(base_devno, NUM_DEVICES);

    pr_info("simplebuf: unloaded\n");
}

module_init(simplebuf_init);
module_exit(simplebuf_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Student");
MODULE_DESCRIPTION("Two character devices with independent buffers");
