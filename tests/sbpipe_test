#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUFSZ 65536                     // capacity tối đa mà test hỗ trợ

static const char *DEV[2] = { "/dev/sbpipe0", "/dev/sbpipe1" };
static int cap;                         // capacity đọc từ tham số module
static void *volatile BAD = (void *)1;  // con trỏ user không hợp lệ
static int total, failed;

static void report(const char *id, const char *req, int ok, const char *desc)
{
    printf("[%s] %-4s %-8s %s\n", ok ? "PASS" : "FAIL", id, req, desc);
    fflush(stdout);
    total++;
    if (!ok)
        failed++;
}

// Xóa hết dữ liệu còn trong thiết bị n
static void drain(int n)
{
    char b[4096];
    int fd = open(DEV[n], O_RDWR | O_NONBLOCK);

    while (fd >= 0 && read(fd, b, sizeof b) > 0);
    close(fd);
}

// Ghi cho đến khi đầy khi fd là non blocking, trả về số byte đã ghi
static long fill(int fd)
{
    char b[512];
    long total_written = 0;
    ssize_t r;

    memset(b, 'f', sizeof b);
    while ((r = write(fd, b, sizeof b)) > 0)
        total_written += r;
    return total_written;
}

// kiểm tra tiến trình con p còn đang chạy hay không
static int running(pid_t p)
{
    siginfo_t si = { 0 };

    waitid(P_PID, p, &si, WEXITED | WNOHANG | WNOWAIT);
    return si.si_pid == 0;
}

// Chờ tiến trình con tối đa ms mili giây, trả về mã thoát hoặc -1 nếu quá hạn
static int reap(pid_t p, int ms)
{
    int st, i;

    for (i = 0; i < ms / 10; i++) {
        if (waitpid(p, &st, WNOHANG) == p)
            return WIFEXITED(st) ? WEXITSTATUS(st) : -2;
        usleep(10000);
    }
    kill(p, SIGKILL);
    waitpid(p, &st, 0);
    return -1;
}

// T01 (R1): đọc byte cũ nhất trước, đọc xong thì byte bị xóa khỏi buffer
static int t_fifo(void)
{
    char b[16];
    int fd, ok;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = fd >= 0 && write(fd, "abcdef", 6) == 6;
    ok = ok && read(fd, b, 4) == 4 && !memcmp(b, "abcd", 4);
    ok = ok && read(fd, b, 10) == 2 && !memcmp(b, "ef", 2);
    ok = ok && read(fd, b, 1) == -1 && errno == EAGAIN;
    close(fd);
    return ok;
}

// T02 (R2): buffer rỗng nhưng còn writer thì read phải ngủ đến khi có dữ liệu
static int t_read_sleep(void)
{
    int w, alive, st;
    pid_t p;

    drain(0);
    w = open(DEV[0], O_WRONLY);
    p = fork();
    if (p == 0) {
        char c = 0;
        int r = open(DEV[0], O_RDONLY);

        _exit(read(r, &c, 1) == 1 && c == 'x' ? 0 : 1);
    }
    usleep(300000);
    alive = running(p);                 // sau 300 ms tiến trình con vẫn đang ngủ
    if (write(w, "x", 1) != 1)
        return 0;
    st = reap(p, 2000);
    close(w);
    return alive && st == 0;
}

// T03 (R3): rỗng và hết writer thì read trả 0; dữ liệu còn lại vẫn đọc được
static int t_eof(void)
{
    char b[16];
    int r, w, ok;

    drain(0);
    r = open(DEV[0], O_RDONLY);
    ok = read(r, b, 10) == 0;           // chưa từng có writer
    w = open(DEV[0], O_WRONLY);
    ok = ok && write(w, "ab", 2) == 2;
    close(w);
    ok = ok && read(r, b, 10) == 2;     // còn dữ liệu nên vẫn đọc được
    ok = ok && read(r, b, 10) == 0;     // hết dữ liệu và hết writer
    close(r);
    return ok;
}

// T04 (R4): chỉ còn ít chỗ thì ghi được bao nhiêu hay bấy nhiêu và trả về số đó
static int t_partial_write(void)
{
    static char big[BUFSZ];
    int fd, ok;

    memset(big, 'p', sizeof big);
    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = write(fd, big, cap - 10) == cap - 10;
    ok = ok && write(fd, big, 100) == 10;       // chỉ còn 10 byte trống
    ok = ok && write(fd, big, 1) == -1 && errno == EAGAIN;
    close(fd);
    return ok;
}

// T05 (R5): buffer đầy thì write phải ngủ đến khi reader giải phóng chỗ
static int t_write_sleep(void)
{
    char b[32];
    int fd, ok, alive, st;
    pid_t p;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = fill(fd) == cap;
    p = fork();
    if (p == 0) {
        int w = open(DEV[0], O_WRONLY);

        _exit(write(w, "0123456789", 10) == 10 ? 0 : 1);
    }
    usleep(300000);
    alive = running(p);                 // sau 300 ms tiến trình con vẫn đang ngủ
    ok = ok && read(fd, b, 20) == 20;   // giải phóng 20 byte
    st = reap(p, 2000);
    close(fd);
    return ok && alive && st == 0;
}

// T06 (R6): hai luồng ghi các khối 64 byte đồng nhất, khối ghi không được bị trộn
#define NREC 20000

struct warg {
    int fd;
    int id;
    int err;
};

static void *wthr(void *a)
{
    struct warg *w = a;
    char rec[64];
    int i;

    memset(rec, 'A' + w->id, sizeof rec);
    for (i = 0; i < NREC && !w->err; i++)
        w->err = write(w->fd, rec, sizeof rec) != sizeof rec;
    close(w->fd);
    return NULL;
}

static int t_atomic(void)
{
    static char buf[2UL * NREC * 64 + 8192];
    size_t want = 2UL * NREC * 64, len = 0, i, j;
    struct warg a[2] = { { 0, 0, 0 }, { 0, 1, 0 } };
    pthread_t th[2];
    long cnt[2] = { 0, 0 };
    int r, ok;
    ssize_t n;

    drain(0);
    a[0].fd = open(DEV[0], O_WRONLY);
    a[1].fd = open(DEV[0], O_WRONLY);
    r = open(DEV[0], O_RDONLY);
    pthread_create(&th[0], NULL, wthr, &a[0]);
    pthread_create(&th[1], NULL, wthr, &a[1]);
    while (len < want + 4096 && (n = read(r, buf + len, 1000)) > 0)
        len += n;                       // đọc đến khi EOF (hai writer đã đóng)
    pthread_join(th[0], NULL);
    pthread_join(th[1], NULL);
    close(r);

    ok = !a[0].err && !a[1].err && len == want;
    for (i = 0; ok && i + 64 <= len; i += 64) {
        for (j = 1; j < 64; j++)
            if (buf[i + j] != buf[i])
                ok = 0;                 // khối bị trộn hai writer
        if (buf[i] == 'A' || buf[i] == 'B')
            cnt[buf[i] - 'A']++;
        else
            ok = 0;
    }
    return ok && cnt[0] == NREC && cnt[1] == NREC;
}

// T07 (R7): O_NONBLOCK thì chỗ nào lẽ ra phải ngủ sẽ trả -EAGAIN (cả read và write)
static int t_nonblock(void)
{
    char b[4], big[100] = { 0 };
    int fd, ok;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = read(fd, b, 4) == -1 && errno == EAGAIN;
    ok = ok && fill(fd) == cap;
    ok = ok && write(fd, "x", 1) == -1 && errno == EAGAIN;
    ok = ok && write(fd, big, sizeof big) == -1 && errno == EAGAIN;
    close(fd);
    return ok;
}

// T08 (R8): đang ngủ mà nhận signal thì trả -ERESTARTSYS (chương trình thấy EINTR)
static void on_alrm(int s)
{
    (void)s;
}

// Tiến trình con ngủ trong read (read_case = 1) hoặc write (read_case = 0), 1 giây sau nhận SIGALRM
static int eintr_test(int read_case)
{
    pid_t p = fork();

    if (p == 0) {
        struct sigaction sa = { .sa_handler = on_alrm };    // không có SA_RESTART
        char c = 'z';
        // mở O_RDWR để có writer thì read mới ngủ thay vì trả 0
        int fd = open(DEV[0], read_case ? O_RDWR : O_WRONLY);
        ssize_t r;

        sigaction(SIGALRM, &sa, NULL);
        alarm(1);
        r = read_case ? read(fd, &c, 1) : write(fd, &c, 1);
        _exit(r == -1 && errno == EINTR ? 0 : 1);
    }
    return reap(p, 4000) == 0;
}

static int t_signal(void)
{
    int fd, ok;

    drain(0);
    ok = eintr_test(1);                 // read đang ngủ vì buffer rỗng
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = ok && fill(fd) == cap;
    ok = ok && eintr_test(0);           // write đang ngủ vì buffer đầy
    close(fd);
    return ok;
}

// T09 (R9): con trỏ user sai thì trả -EFAULT và nội dung buffer không đổi
static int t_efault(void)
{
    char b[16];
    int fd, ok;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    ok = write(fd, "abc", 3) == 3;
    ok = ok && write(fd, BAD, 10) == -1 && errno == EFAULT;
    ok = ok && read(fd, b, 16) == 3 && !memcmp(b, "abc", 3);   // không thêm byte nào
    ok = ok && write(fd, "xyz", 3) == 3;
    ok = ok && read(fd, BAD, 3) == -1 && errno == EFAULT;
    ok = ok && read(fd, b, 16) == 3 && !memcmp(b, "xyz", 3);   // không mất byte nào
    close(fd);
    return ok;
}

// T10 (R10): poll báo đọc được khi có dữ liệu, ghi được khi còn chỗ
static int t_poll(void)
{
    struct pollfd pf;
    int fd, w, ok, st;
    pid_t p;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    pf.fd = fd;
    pf.events = POLLIN | POLLOUT;
    poll(&pf, 1, 0);
    ok = !(pf.revents & POLLIN) && (pf.revents & POLLOUT);          // rỗng
    if (write(fd, "q", 1) != 1)
        return 0;
    poll(&pf, 1, 0);
    ok = ok && (pf.revents & POLLIN) && (pf.revents & POLLOUT);     // có dữ liệu, còn chỗ
    fill(fd);
    poll(&pf, 1, 0);
    ok = ok && (pf.revents & POLLIN) && !(pf.revents & POLLOUT);    // đầy
    close(fd);

    drain(0);
    w = open(DEV[0], O_WRONLY);         // poll đang chờ phải được đánh thức khi có dữ liệu
    p = fork();
    if (p == 0) {
        struct pollfd q = { .fd = open(DEV[0], O_RDONLY), .events = POLLIN };

        _exit(poll(&q, 1, 3000) == 1 && (q.revents & POLLIN) ? 0 : 1);
    }
    usleep(300000);
    ok = ok && running(p);
    if (write(w, "q", 1) != 1)
        return 0;
    st = reap(p, 2000);
    close(w);
    return ok && st == 0;
}

// T11 (S1): thiết bị là luồng nên lseek trả ESPIPE
static int t_espipe(void)
{
    int fd = open(DEV[0], O_RDWR | O_NONBLOCK), ok;

    ok = lseek(fd, 0, SEEK_SET) == -1 && errno == ESPIPE;
    ok = ok && lseek(fd, 0, SEEK_CUR) == -1 && errno == ESPIPE;
    ok = ok && lseek(fd, 0, SEEK_END) == -1 && errno == ESPIPE;
    close(fd);
    return ok;
}

// T12 (S2): hai thiết bị không dùng chung trạng thái
static int t_independent(void)
{
    char b[8];
    int f0, f1, ok;

    drain(0);
    drain(1);
    f0 = open(DEV[0], O_RDWR | O_NONBLOCK);
    f1 = open(DEV[1], O_RDWR | O_NONBLOCK);
    ok = write(f0, "A", 1) == 1;
    ok = ok && read(f1, b, 8) == -1 && errno == EAGAIN;     // dev1 vẫn rỗng
    ok = ok && fill(f1) == cap;                             // làm đầy dev1
    ok = ok && write(f0, "B", 1) == 1;                      // dev0 vẫn ghi được
    ok = ok && read(f0, b, 8) == 2 && !memcmp(b, "AB", 2);
    close(f0);
    close(f1);
    return ok;
}

// T13 (S3): số byte lưu được đúng bằng tham số capacity
static int t_capacity(void)
{
    int fd;
    long n;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    n = fill(fd);
    close(fd);
    return n == cap;
}

// T14 (R1, R4): dữ liệu quay vòng qua cuối ring buffer vẫn đúng
static int t_wrap(void)
{
    static unsigned char w[BUFSZ], r[BUFSZ];
    int chunk = cap * 3 / 4, round, i, fd, ok = 1;

    drain(0);
    fd = open(DEV[0], O_RDWR | O_NONBLOCK);
    for (round = 0; ok && round < 5; round++) {
        for (i = 0; i < chunk; i++)
            w[i] = (i + round * 7) % 251;
        ok = write(fd, w, chunk) == chunk;
        ok = ok && read(fd, r, chunk) == chunk && !memcmp(w, r, chunk);
    }
    close(fd);
    return ok;
}

int main(void)
{
    FILE *f = fopen("/sys/module/sbpipe/parameters/capacity", "r");

    if (!f || fscanf(f, "%d", &cap) != 1 || cap > BUFSZ) {
        fprintf(stderr, "Không đọc được capacity (hoặc capacity > %d): đã nạp module sbpipe chưa?\n", BUFSZ);
        return 2;
    }
    fclose(f);
    if (access(DEV[0], R_OK | W_OK) || access(DEV[1], R_OK | W_OK)) {
        fprintf(stderr, "Không mở được /dev/sbpipe*: hãy chạy bằng sudo hoặc chmod 666\n");
        return 2;
    }

    printf("capacity = %d\n", cap);
    report("T01", "R1", t_fifo(),          "read tra byte cu nhat truoc, xoa khoi buffer");
    report("T02", "R2", t_read_sleep(),    "buffer rong con writer: read ngu den khi co du lieu");
    report("T03", "R3", t_eof(),           "buffer rong het writer: read tra 0");
    report("T04", "R4", t_partial_write(), "con it cho: write luu toi da, tra ve so byte da luu");
    report("T05", "R5", t_write_sleep(),   "buffer day: write ngu den khi reader giai phong cho");
    report("T06", "R6", t_atomic(),        "write <= 64 byte khong xen ke giua hai luong ghi");
    report("T07", "R7", t_nonblock(),      "O_NONBLOCK: read/write tra -EAGAIN");
    report("T08", "R8", t_signal(),        "dang ngu nhan signal: -EINTR (-ERESTARTSYS)");
    report("T09", "R9", t_efault(),        "con tro user sai: -EFAULT, buffer khong doi");
    report("T10", "R10", t_poll(),         "poll: doc duoc khi co du lieu, ghi duoc khi con cho");
    report("T11", "S1", t_espipe(),        "lseek tra ESPIPE");
    report("T12", "S2", t_independent(),   "hai thiet bi khong dung chung trang thai");
    report("T13", "S3", t_capacity(),      "luu dung capacity byte, khong hon");
    report("T14", "R1+R4", t_wrap(),       "ring buffer quay vong, noi dung dung");
    drain(0);                           // để lại thiết bị sạch cho lần chạy sau
    drain(1);
    printf("TONG: %d test, %d that bai\n", total, failed);
    return failed ? 1 : 0;
}
