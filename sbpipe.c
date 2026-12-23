
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/sched/signal.h>
#include <linux/string.h>

#define DEVICE_NAME "sbpipe"
#define CLASS_NAME  "sbpipe"
#define NUM_DEVICES 2
#define MAX_ATOMIC_WRITE 64

/* Ring buffer capacity */
static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Ring buffer capacity");

/* Device structure */
struct sbpipe_device {
    struct cdev cdev;
    dev_t devno;

    char *buffer;

    size_t head;
    size_t tail;
    size_t count;

    struct mutex lock;

    wait_queue_head_t readq;
    wait_queue_head_t writeq;

    unsigned int readers;
    unsigned int writers;
};

/* Global variables */
static dev_t base_devno;
static struct class *sbpipe_class;

static struct sbpipe_device devices[NUM_DEVICES];


/* Open device */
static int sbpipe_open(struct inode *inode,
                       struct file *filp)
{
    struct sbpipe_device *dev;
    int ret;

    dev = container_of(inode->i_cdev,
                       struct sbpipe_device, cdev);

    ret = stream_open(inode, filp);
    if (ret)
        return ret;

    filp->private_data = dev;

    mutex_lock(&dev->lock);

    if (filp->f_mode & FMODE_READ)
        dev->readers++;

    if (filp->f_mode & FMODE_WRITE)
        dev->writers++;

    mutex_unlock(&dev->lock);

    wake_up_interruptible(&dev->readq);
    wake_up_interruptible(&dev->writeq);

    pr_info("sbpipe: open minor=%d\n", iminor(inode));

    return 0;
}

/* Release device */
static int sbpipe_release(struct inode *inode,
                          struct file *filp)
{
    struct sbpipe_device *dev = filp->private_data;

    mutex_lock(&dev->lock);

    if (filp->f_mode & FMODE_READ)
        dev->readers--;

    if (filp->f_mode & FMODE_WRITE)
        dev->writers--;

    mutex_unlock(&dev->lock);

    wake_up_interruptible(&dev->readq);
    wake_up_interruptible(&dev->writeq);

    pr_info("sbpipe: release minor=%d\n", iminor(inode));

    return 0;
}






/* Read from ring buffer */
static ssize_t sbpipe_read(struct file *filp, char __user *buf, size_t count, loff_t *ppos)
{
    struct sbpipe_device *dev = filp->private_data;
    char *tmp;
    size_t n, first, not_copied;
    int ret;

    if (count == 0)
        return 0;

    for (;;) {
        ret = mutex_lock_interruptible(&dev->lock);
        if (ret)
            return -ERESTARTSYS;

        if (dev->count == 0) {
            if (dev->writers == 0) {
                mutex_unlock(&dev->lock);
                return 0;
            }

            #ifndef BUG_SLEEP_LOCKED
            mutex_unlock(&dev->lock);
#endif
            if (filp->f_flags & O_NONBLOCK) {
#ifdef BUG_SLEEP_LOCKED
                mutex_unlock(&dev->lock);
#endif
                return -EAGAIN;
            }

            ret = wait_event_interruptible(dev->readq,
                    READ_ONCE(dev->count) > 0 || READ_ONCE(dev->writers) == 0);
#ifdef BUG_SLEEP_LOCKED
            mutex_unlock(&dev->lock);   /* lỗi cố ý: ngủ khi giữ lock */
#endif

            if (ret)
                return -ERESTARTSYS;

            continue;
        }

        n = min(count, dev->count);
        n = min(n, (size_t)PAGE_SIZE);

        tmp = kmalloc(n, GFP_KERNEL);
        if (!tmp) {
            mutex_unlock(&dev->lock);
            return -ENOMEM;
        }

         first = min(n, (size_t)capacity - dev->tail);

        memcpy(tmp, dev->buffer + dev->tail, first);

        if (n > first)
            memcpy(tmp + first, dev->buffer, n-first);

	not_copied = copy_to_user(buf, tmp, n);
        kfree(tmp);

        if (not_copied) {
            mutex_unlock(&dev->lock);
            return -EFAULT;
        }

        dev->tail = (dev->tail + n) % capacity;
        dev->count -= n;
        mutex_unlock(&dev->lock);

        wake_up_interruptible(&dev->writeq);
        return n;
    }
}


/* Write to ring buffer */
static ssize_t sbpipe_write(struct file *filp, const char __user *buf, size_t count, loff_t *ppos)
{
    struct sbpipe_device *dev = filp->private_data;
    char *tmp;
    size_t n, free_space, first;
    bool atomic_write;
    int ret;

    if (count == 0)
        return 0;
    atomic_write = (count <= MAX_ATOMIC_WRITE);
    if (atomic_write && count > capacity)
        return -EMSGSIZE;
    n = min(count, (size_t)capacity);
    tmp = kvmalloc(n, GFP_KERNEL);
    if (!tmp)
        return -ENOMEM;
    if (copy_from_user(tmp, buf, n)) {
        kvfree(tmp);
        return -EFAULT;
    }
    for (;;) {
        ret = mutex_lock_interruptible(&dev->lock);
        if (ret) {
            kvfree(tmp);
            return -ERESTARTSYS;
        }
        free_space = capacity - dev->count;

        if ((atomic_write && free_space >= n) ||
            (!atomic_write && free_space > 0)) {
            if (!atomic_write)
                n = min(n, free_space);
            first = min(n, (size_t)capacity - dev->head);
            memcpy(dev->buffer + dev->head, tmp, first);

            if (n > first)
                memcpy(dev->buffer, tmp + first, n - first);

            dev->head = (dev->head + n) % capacity;
            dev->count += n;
            mutex_unlock(&dev->lock);
            kvfree(tmp);
            wake_up_interruptible(&dev->readq);
            return n;
        }

        mutex_unlock(&dev->lock);
        if (filp->f_flags & O_NONBLOCK) {
            kvfree(tmp);
            return -EAGAIN;
        }
        if (atomic_write) {
            ret = wait_event_interruptible(
                dev->writeq,
                capacity - READ_ONCE(dev->count) >= n
            );
        } else {
            ret = wait_event_interruptible(
                dev->writeq,
                READ_ONCE(dev->count) < capacity
            );
        }
        if (ret) {
            kvfree(tmp);
            return -ERESTARTSYS;
        }
    }
}

static __poll_t sbpipe_poll(struct file *filp,
                            poll_table *wait) {
   struct sbpipe_device *dev = filp->private_data;
    __poll_t mask = 0;

    poll_wait(filp, &dev->readq, wait);
    poll_wait(filp, &dev->writeq, wait);

    mutex_lock(&dev->lock);

    if (dev->count > 0)
        mask |= EPOLLIN | EPOLLRDNORM;

    if (dev->count < capacity)
        mask |= EPOLLOUT | EPOLLWRNORM;

    mutex_unlock(&dev->lock);

    return mask;
}

static const struct file_operations sbpipe_fops = {
    .owner   = THIS_MODULE,
    .open    = sbpipe_open,
    .release = sbpipe_release,
    .read    = sbpipe_read,
    .write   = sbpipe_write,
    .llseek  = noop_llseek,
    .poll = sbpipe_poll,
};

static int __init sbpipe_init(void)
{
    struct device *d;
    int ret, i;

    if (capacity == 0)
        return -EINVAL;

    ret = alloc_chrdev_region(&base_devno, 0, NUM_DEVICES, "sbpipe");
    if (ret < 0)
        return ret;

    sbpipe_class = class_create("sbpipe");
    if (IS_ERR(sbpipe_class)) {
        ret = PTR_ERR(sbpipe_class);
        goto err_unregister;
    }

    for (i = 0; i < NUM_DEVICES; i++) {
        mutex_init(&devices[i].lock);
        init_waitqueue_head(&devices[i].readq);
        init_waitqueue_head(&devices[i].writeq);
        devices[i].head = devices[i].tail = devices[i].count = 0;
        devices[i].readers = devices[i].writers = 0;

        devices[i].buffer = kmalloc(capacity, GFP_KERNEL);
        if (!devices[i].buffer) {
            ret = -ENOMEM;
            goto err_devices;
        }

        cdev_init(&devices[i].cdev, &sbpipe_fops);
        devices[i].cdev.owner = THIS_MODULE;
        ret = cdev_add(&devices[i].cdev, base_devno + i, 1);
        if (ret)
            goto err_buffer;

        d = device_create(sbpipe_class, NULL, base_devno + i, NULL,
                          "sbpipe%d", i);
        if (IS_ERR(d)) {
            ret = PTR_ERR(d);
            goto err_cdev;
        }
    }  

    pr_info("sbpipe: module loaded\n");
    return 0;

err_cdev:
    cdev_del(&devices[i].cdev);
err_buffer:
    kfree(devices[i].buffer);
err_devices:
    while (--i >= 0) {
        device_destroy(sbpipe_class, base_devno + i);
        cdev_del(&devices[i].cdev);
        kfree(devices[i].buffer);
    }
    class_destroy(sbpipe_class);
err_unregister:
    unregister_chrdev_region(base_devno, NUM_DEVICES);
    return ret;
}

static void __exit sbpipe_exit(void)
{
    int i;

    for (i = 0; i < NUM_DEVICES; i++) {
        device_destroy(sbpipe_class, base_devno + i);
        cdev_del(&devices[i].cdev);

        kfree(devices[i].buffer);
        devices[i].buffer = NULL;
    }

    class_destroy(sbpipe_class);

    unregister_chrdev_region(base_devno, NUM_DEVICES);

    pr_info("sbpipe: module unloaded\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Phong");
MODULE_DESCRIPTION("Simple Pipe Character Device Driver");
