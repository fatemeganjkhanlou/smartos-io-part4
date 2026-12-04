#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include "smartos_io.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Fateme");
MODULE_DESCRIPTION("Smart OS - I/O management module");
MODULE_VERSION("0.6");

#define DEVICE_NAME "smartos_io"
#define CLASS_NAME  "smartos"
#define BUF_SIZE    1024

static dev_t dev_num;
static struct cdev io_cdev;
static struct class *io_class;

/* ring buffer state */
static char *ring;
static size_t head;   /* next write position */
static size_t tail;   /* next read position  */
static size_t used;   /* bytes currently stored */
static DEFINE_MUTEX(io_lock);
static DEFINE_MUTEX(ctl_lock);   /* serializes timer ioctl */

static DECLARE_WAIT_QUEUE_HEAD(read_q);
static DECLARE_WAIT_QUEUE_HEAD(write_q);

/* statistics */
static u64 total_in;
static u64 total_out;
static u64 tick_count;
static u64 dropped;

/* simulated interrupt source */
static struct delayed_work tick_work;
static unsigned int tick_ms;     /* 0 = stopped */

/* caller must hold io_lock and make sure n <= free space */
static void ring_put_kernel(const char *src, size_t n)
{
    size_t first = min(n, (size_t)BUF_SIZE - head);

    memcpy(ring + head, src, first);
    if (n > first)
        memcpy(ring, src + first, n - first);

    head = (head + n) % BUF_SIZE;
    used += n;
    total_in += n;
}

static void tick_handler(struct work_struct *work)
{
    char msg[32];
    int len;
    unsigned int ms;

    mutex_lock(&io_lock);
    tick_count++;
    len = scnprintf(msg, sizeof(msg), "tick %llu\n", tick_count);
    if (BUF_SIZE - used >= (size_t)len)
        ring_put_kernel(msg, len);
    else
        dropped++;
    ms = tick_ms;
    mutex_unlock(&io_lock);

    wake_up_interruptible(&read_q);

    if (ms)
        schedule_delayed_work(&tick_work, msecs_to_jiffies(ms));
}

static int proc_show(struct seq_file *m, void *v)
{
    mutex_lock(&io_lock);
    seq_printf(m, "Smart OS I/O driver\n");
    seq_printf(m, "buffer size  : %d bytes\n", BUF_SIZE);
    seq_printf(m, "buffer used  : %zu bytes\n", used);
    seq_printf(m, "buffer free  : %zu bytes\n", (size_t)BUF_SIZE - used);
    seq_printf(m, "read pos     : %zu\n", tail);
    seq_printf(m, "write pos    : %zu\n", head);
    seq_printf(m, "bytes in     : %llu\n", total_in);
    seq_printf(m, "bytes out    : %llu\n", total_out);
    seq_printf(m, "tick period  : %u ms (0 = stopped)\n", tick_ms);
    seq_printf(m, "tick count   : %llu\n", tick_count);
    seq_printf(m, "ticks dropped: %llu\n", dropped);
    mutex_unlock(&io_lock);
    return 0;
}

static int io_open(struct inode *inode, struct file *filp)
{
    pr_info("smartos_io: device opened\n");
    return 0;
}

static int io_release(struct inode *inode, struct file *filp)
{
    pr_info("smartos_io: device closed\n");
    return 0;
}

static ssize_t io_read(struct file *filp, char __user *buf,
                       size_t count, loff_t *ppos)
{
    size_t n, first;

    if (count == 0)
        return 0;

    if (mutex_lock_interruptible(&io_lock))
        return -ERESTARTSYS;

    while (used == 0) {
        mutex_unlock(&io_lock);
        if (filp->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(read_q, READ_ONCE(used) > 0))
            return -ERESTARTSYS;
        if (mutex_lock_interruptible(&io_lock))
            return -ERESTARTSYS;
    }

    n = min(count, used);
    first = min(n, (size_t)BUF_SIZE - tail);
    if (copy_to_user(buf, ring + tail, first)) {
        mutex_unlock(&io_lock);
        return -EFAULT;
    }
    if (n > first && copy_to_user(buf + first, ring, n - first)) {
        mutex_unlock(&io_lock);
        return -EFAULT;
    }

    tail = (tail + n) % BUF_SIZE;
    used -= n;
    total_out += n;
    mutex_unlock(&io_lock);

    wake_up_interruptible(&write_q);
    return n;
}

static ssize_t io_write(struct file *filp, const char __user *buf,
                        size_t count, loff_t *ppos)
{
    size_t n, first, space;

    if (count == 0)
        return 0;

    if (mutex_lock_interruptible(&io_lock))
        return -ERESTARTSYS;

    while (used == BUF_SIZE) {
        mutex_unlock(&io_lock);
        if (filp->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(write_q, READ_ONCE(used) < BUF_SIZE))
            return -ERESTARTSYS;
        if (mutex_lock_interruptible(&io_lock))
            return -ERESTARTSYS;
    }

    space = BUF_SIZE - used;
    n = min(count, space);
    first = min(n, (size_t)BUF_SIZE - head);
    if(copy_from_user(ring + head, buf, first)) {
        mutex_unlock(&io_lock);
        return -EFAULT;
    }
    if (n > first && copy_from_user(ring, buf + first, n - first)) {
        mutex_unlock(&io_lock);
        return -EFAULT;
    }

    head = (head + n) % BUF_SIZE;
    used += n;
    total_in += n;
    mutex_unlock(&io_lock);

    wake_up_interruptible(&read_q);
    return n;
}

static __poll_t io_poll(struct file *filp, poll_table *wait)
{
    __poll_t mask = 0;

    poll_wait(filp, &read_q, wait);
    poll_wait(filp, &write_q, wait);

    mutex_lock(&io_lock);
    if (used > 0)
        mask |= EPOLLIN | EPOLLRDNORM;
    if (used < BUF_SIZE)
        mask |= EPOLLOUT | EPOLLWRNORM;
    mutex_unlock(&io_lock);

    return mask;
}

static long io_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct smartos_stats st;
    int ms;

    if (_IOC_TYPE(cmd) != SMARTOS_IOC_MAGIC)
        return -ENOTTY;

    switch (cmd) {
    case SMARTOS_IOC_CLEAR:
        mutex_lock(&io_lock);
        head = 0;
        tail = 0;
        used = 0;
        mutex_unlock(&io_lock);
        wake_up_interruptible(&write_q);
        return 0;

    case SMARTOS_IOC_GET_STATS:
        mutex_lock(&io_lock);
        st.total_in   = total_in;
        st.total_out  = total_out;
        st.used       = used;
        st.size       = BUF_SIZE;
        st.tick_count = tick_count;
        st.dropped    = dropped;
        st.tick_ms    = tick_ms;
        mutex_unlock(&io_lock);
        if (copy_to_user((void __user *)arg, &st, sizeof(st)))
            return -EFAULT;
        return 0;

    case SMARTOS_IOC_TIMER:
        if (get_user(ms, (int __user *)arg))
            return -EFAULT;
        if (ms != 0 && (ms < 10 || ms > 60000))
            return -EINVAL;

        mutex_lock(&ctl_lock);
        mutex_lock(&io_lock);
        tick_ms = 0;
        mutex_unlock(&io_lock);
        cancel_delayed_work_sync(&tick_work);
        if (ms) {
            mutex_lock(&io_lock);
            tick_ms = ms;
            mutex_unlock(&io_lock);
            schedule_delayed_work(&tick_work, msecs_to_jiffies(ms));
        }
        mutex_unlock(&ctl_lock);
        return 0;

    default:
        return -ENOTTY;
    }
}

static const struct file_operations io_fops = {
    .owner          = THIS_MODULE,
    .open           = io_open,
    .release        = io_release,
    .read           = io_read,
    .write          = io_write,
    .poll           = io_poll,
    .unlocked_ioctl = io_ioctl,
};

static int __init smartos_io_init(void)
{
    int ret;

    INIT_DELAYED_WORK(&tick_work, tick_handler);

    ring = kzalloc(BUF_SIZE, GFP_KERNEL);
    if (!ring)
        return -ENOMEM;

    ret = alloc_chrdev_region(&dev_num, 0, 1, DEVICE_NAME);
    if (ret < 0)
        goto err_ring;

    cdev_init(&io_cdev, &io_fops);
    io_cdev.owner = THIS_MODULE;
    ret = cdev_add(&io_cdev, dev_num, 1);
    if (ret < 0)
        goto err_region;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    io_class = class_create(CLASS_NAME);
#else
    io_class = class_create(THIS_MODULE, CLASS_NAME);
#endif
    if (IS_ERR(io_class)) {
        ret = PTR_ERR(io_class);
        goto err_cdev;
    }

    if (IS_ERR(device_create(io_class, NULL, dev_num, NULL, DEVICE_NAME))) {
        ret = -ENOMEM;
        goto err_class;
    }

    if (!proc_create_single("smartos_io", 0444, NULL, proc_show))
        pr_warn("smartos_io: cannot create /proc/smartos_io\n");

    pr_info("smartos_io: loaded, major=%d minor=%d, buffer=%d bytes\n",
            MAJOR(dev_num), MINOR(dev_num), BUF_SIZE);
    return 0;

err_class:
    class_destroy(io_class);
err_cdev:
    cdev_del(&io_cdev);
err_region:
    unregister_chrdev_region(dev_num, 1);
err_ring:
    kfree(ring);
    return ret;
}

static void __exit smartos_io_exit(void)
{
    mutex_lock(&io_lock);
    tick_ms = 0;
    mutex_unlock(&io_lock);
    cancel_delayed_work_sync(&tick_work);

    remove_proc_entry("smartos_io", NULL);
    device_destroy(io_class, dev_num);
    class_destroy(io_class);
    cdev_del(&io_cdev);
    unregister_chrdev_region(dev_num, 1);
    kfree(ring);
    pr_info("smartos_io: unloaded (in=%llu out=%llu ticks=%llu dropped=%llu)\n",
            total_in, total_out, tick_count, dropped);
}

module_init(smartos_io_init);
module_exit(smartos_io_exit);
