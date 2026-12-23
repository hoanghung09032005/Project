#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>

#define NDEVS      2          // số thiết bị: /dev/sbpipe0, /dev/sbpipe1
#define ATOMIC_MAX 64         // ghi <= 64 byte thì phải lưu trọn vẹn
#define MAX_CAP    (1U << 20) // giới hạn trên của

static unsigned int capacity = 4096;          // kích thước ring buffer
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "ring buffer bytes (64->1048576)");

struct sbpipe_dev {
    struct cdev cdev;
    char *buf;                // vùng nhớ ring buffer
    size_t head;              // vị trí byte cũ nhất sẽ được đọc trước
    size_t count;             // số byte đang lưu trong buffer
    unsigned int writers;     // số file đang mở để ghi
    struct mutex lock;
    wait_queue_head_t rq;
    wait_queue_head_t wq;

static struct sbpipe_dev devs[NDEVS];
static dev_t first_dev;
static struct class *sb_class;

// Bản bug bỏ lock trong read/write để thử bộ test.
#ifdef SBPIPE_BUGGY_NOLOCK
#define sb_lock(d)   do { } while (0)
#define sb_unlock(d) do { } while (0)
#else
#define sb_lock(d)   mutex_lock(&(d)->lock)
#define sb_unlock(d) mutex_unlock(&(d)->lock)
#endif

static int sbpipe_open(struct inode *inode, struct file *f)
{
    struct sbpipe_dev *d = container_of(inode->i_cdev, struct sbpipe_dev, cdev);

    d = f->private_data;
    if (f->f_mode & FMODE_WRITE) {         // file mở để ghi: tăng số writer
        mutex_lock(&d->lock);
        d->writers++;
        mutex_unlock(&d->lock);
    }
    return stream_open(inode, f);          // thiết bị dạng luồng: lseek trả ESPIPE
}

static int sbpipe_release(struct inode *inode, struct file *f)
{
    struct sbpipe_dev *d = f->private_data;

    if (f->f_mode & FMODE_WRITE) {         // writer đóng giảm số writer
        mutex_lock(&d->lock);
        d->writers--;
        mutex_unlock(&d->lock);
        wake_up_interruptible(&d->rq);     // đánh thức reader để nó thấy EOF
    }
    return 0;
}

// Chép n byte từ ring buffer ra user. Có thể gồm 2 đoạn nếu dữ liệu quay vòng.
static int ring_to_user(struct sbpipe_dev *d, char __user *ubuf, size_t n)
{
    size_t first = min(n, capacity - d->head);     // đoạn từ head đến cuối buffer

    if (copy_to_user(ubuf, d->buf + d->head, first))
        return -EFAULT;
    if (n > first && copy_to_user(ubuf + first, d->buf, n - first))   // đoạn quay về đầu buffer
        return -EFAULT;
    return 0;
}

// Chép n byte từ user vào ring buffer (bắt đầu ở tail = head + count).
static int ring_from_user(struct sbpipe_dev *d, const char __user *ubuf, size_t n)
{
    size_t tail = (d->head + d->count) % capacity;
    size_t first = min(n, capacity - tail);

    if (copy_from_user(d->buf + tail, ubuf, first))
        return -EFAULT;
    if (n > first && copy_from_user(d->buf, ubuf + first, n - first))
        return -EFAULT;
    return 0;
}

static ssize_t sbpipe_read(struct file *f, char __user *ubuf, size_t len, loff_t *ppos)
{
    struct sbpipe_dev *d = f->private_data;
    size_t n;

    if (len == 0)
        return 0;

    sb_lock(d);
    while (d->count == 0) {                // buffer rỗng
        if (d->writers == 0) {             // không còn ai ghi -> EOF
            sb_unlock(d);
            return 0;
        }
        sb_unlock(d);                      // nhả lock trước khi ngủ
        if (f->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(d->rq, d->count > 0 || d->writers == 0))
            return -ERESTARTSYS;           // bị signal đánh thức
        sb_lock(d);                        // lấy lại lock rồi kiểm tra lại điều kiện
    }

    n = min(len, d->count);                // chỉ đọc tối đa số byte đang có
    if (ring_to_user(d, ubuf, n)) {
        sb_unlock(d);
        return -EFAULT;
    }
    d->head = (d->head + n) % capacity;
    d->count -= n;
    sb_unlock(d);

    wake_up_interruptible(&d->wq);
    return n;
}

static ssize_t sbpipe_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
    struct sbpipe_dev *d = f->private_data;
    size_t need, n;

    if (len == 0)
        return 0;

    // Ghi <= 64 byte chờ đủ chỗ cho cả len byte để lưu trọn vẹn. Ghi lớn thì cần ít nhất 1 byte chỗ trống.
    need = len <= ATOMIC_MAX ? len : 1;

    sb_lock(d);
    while (capacity - d->count < need) {
        sb_unlock(d);
        if (f->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(d->wq, capacity - d->count >= need))
            return -ERESTARTSYS;
        sb_lock(d);
    }

    n = min(len, capacity - d->count);
    if (ring_from_user(d, ubuf, n)) {
        sb_unlock(d);
        return -EFAULT;
    }
    d->count += n;
    sb_unlock(d);

    wake_up_interruptible(&d->rq);
    return n;
}

static __poll_t sbpipe_poll(struct file *f, poll_table *wait)
{
    struct sbpipe_dev *d = f->private_data;
    __poll_t mask = 0;

    poll_wait(f, &d->rq, wait);            // đăng ký vào cả hai hàng đợi
    poll_wait(f, &d->wq, wait);
    mutex_lock(&d->lock);
    if (d->count > 0)
        mask |= EPOLLIN | EPOLLRDNORM;     // đọc được
    if (d->count < capacity)
        mask |= EPOLLOUT | EPOLLWRNORM;    // ghi được
    mutex_unlock(&d->lock);
    return mask;
}

static const struct file_operations sbpipe_fops = {
    .owner   = THIS_MODULE,
    .open    = sbpipe_open,
    .release = sbpipe_release,
    .read    = sbpipe_read,
    .write   = sbpipe_write,
    .poll    = sbpipe_poll,
};

static int __init sbpipe_init(void)
{
    int ret, i;

    if (capacity < ATOMIC_MAX || capacity > MAX_CAP) {
        pr_err("sbpipe: capacity must be %d..%u\n", ATOMIC_MAX, MAX_CAP);
        return -EINVAL;
    }
    ret = alloc_chrdev_region(&first_dev, 0, NDEVS, "sbpipe");
    if (ret)
        return ret;
    sb_class = class_create("sbpipe");
    if (IS_ERR(sb_class)) {
        ret = PTR_ERR(sb_class);
        goto err_region;
    }
    for (i = 0; i < NDEVS; i++) {
        struct sbpipe_dev *d = &devs[i];
        struct device *dev;

        d->buf = kvzalloc(capacity, GFP_KERNEL);
        if (!d->buf) {
            ret = -ENOMEM;
            goto err_devices;
        }
        mutex_init(&d->lock);
        init_waitqueue_head(&d->rq);
        init_waitqueue_head(&d->wq);
        cdev_init(&d->cdev, &sbpipe_fops);
        d->cdev.owner = THIS_MODULE;
        ret = cdev_add(&d->cdev, MKDEV(MAJOR(first_dev), i), 1);
        if (ret) {
            kvfree(d->buf);
            goto err_devices;
        }
        dev = device_create(sb_class, NULL, MKDEV(MAJOR(first_dev), i),
                            NULL, "sbpipe%d", i);
        if (IS_ERR(dev)) {
            ret = PTR_ERR(dev);
            cdev_del(&d->cdev);
            kvfree(d->buf);
            goto err_devices;
        }
    }
    pr_info("sbpipe: loaded, major %u, capacity %u\n", MAJOR(first_dev), capacity);
    return 0;

err_devices:
    while (--i >= 0) {
        device_destroy(sb_class, MKDEV(MAJOR(first_dev), i));
        cdev_del(&devs[i].cdev);
        kvfree(devs[i].buf);
    }
    class_destroy(sb_class);
err_region:
    unregister_chrdev_region(first_dev, NDEVS);
    return ret;
}

static void __exit sbpipe_exit(void)
{
    int i;

    for (i = NDEVS - 1; i >= 0; i--) {
        device_destroy(sb_class, MKDEV(MAJOR(first_dev), i));
        cdev_del(&devs[i].cdev);
        kvfree(devs[i].buf);
    }
    class_destroy(sb_class);
    unregister_chrdev_region(first_dev, NDEVS);
    pr_info("sbpipe: unloaded\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);
MODULE_LICENSE("GPL");

