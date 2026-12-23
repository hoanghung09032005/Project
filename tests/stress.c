#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NW     4                        // số luồng ghi
#define NR     4                        // số luồng đọc
#define MAGIC  0x5342504eU
#define MAXREC (16u * 1024 * 1024)      // số bản ghi tối đa của mỗi luồng ghi

typedef unsigned long long u64;

// Bản ghi 64 byte tự kiểm chứng: mã người ghi + số thứ tự + mẫu suy ra từ chúng + checksum
struct rec {
    uint32_t magic;                 // số nhận dạng
    uint32_t wid;                   // mã luồng ghi từ 0->3
    uint64_t seq;                   // số tt bản ghi luồng đó
    uint8_t pat[40];
    uint64_t chk;                   // checksum 56 byte đầu
};
_Static_assert(sizeof(struct rec) == 64, "bản ghi phải dài 64 byte");

struct warg {
    int fd;
    uint32_t id;
    u64 written;
    u64 err;
};

struct rarg {
    int fd;
    u64 nread, bad, shortr, order;
};

static volatile int stop;
static uint8_t seen[NW][MAXREC];        // seen[w][seq] = số lần đọc được bản ghi đó

// Checksum FNV-1a
static uint64_t fnv(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint64_t h = 1469598103934665603ULL;

    while (n--) {
        h ^= *b++;
        h *= 1099511628211ULL;
    }
    return h;
}

static void mk(struct rec *r, uint32_t wid, uint64_t seq)
{
    int i;

    r->magic = MAGIC;
    r->wid = wid;
    r->seq = seq;
    for (i = 0; i < 40; i++)
        r->pat[i] = seq * 131 + wid * 17 + i * 7;
    r->chk = fnv(r, 56);
}

// Bản ghi hợp lệ nếu dựng lại từ (wid, seq) cho kết quả giống hệt
static int valid(const struct rec *r)
{
    struct rec t;

    if (r->magic != MAGIC || r->wid >= NW || r->seq >= MAXREC)
        return 0;
    mk(&t, r->wid, r->seq);
    return !memcmp(&t, r, sizeof t);    // bản ghi bị trộn hoặc hỏng byte sẽ không khớp
}

static void *writer(void *a)
{
    struct warg *w = a;
    struct rec r;

    while (!stop && w->written < MAXREC) {
        mk(&r, w->id, w->written);
        if (write(w->fd, &r, sizeof r) != sizeof r) {
            w->err++;
            break;
        }
        w->written++;
    }
    close(w->fd);                       // đóng đầu ghi để reader thấy EOF khi buffer rỗng
    return NULL;
}

static void *reader(void *a)
{
    struct rarg *x = a;
    struct rec r;
    u64 last[NW];
    ssize_t n;
    int i;

    for (i = 0; i < NW; i++)
        last[i] = UINT64_MAX;
    while ((n = read(x->fd, &r, sizeof r)) > 0) {   // n == 0 là EOF
        if (n != sizeof r) {            // mỗi lần write là 64 byte nên không được đọc thiếu
            x->shortr++;
        } else if (!valid(&r)) {
            x->bad++;
        } else {
            if (last[r.wid] != UINT64_MAX && r.seq <= last[r.wid])
                x->order++;             // cùng một reader thì seq của một writer phải tăng dần
            last[r.wid] = r.seq;
            __atomic_add_fetch(&seen[r.wid][r.seq], 1, __ATOMIC_RELAXED);
            x->nread++;
        }
    }
    close(x->fd);
    return NULL;
}

// Hết giờ mà chương trình vẫn chưa xong thì coi như bị kẹt (deadlock)
static void on_alarm(int s)
{
    static const char m[] = "RESULT: FAIL (watchdog: qua thoi gian, co the bi ket/deadlock)\n";

    (void)s;
    if (write(1, m, sizeof m - 1) < 0)
        _exit(3);
    _exit(3);
}

static int open_or_die(const char *dev, int flags)
{
    int fd = open(dev, flags);

    if (fd < 0) {
        perror(dev);
        exit(2);
    }
    return fd;
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 60;
    const char *dev = argc > 2 ? argv[2] : "/dev/sbpipe0";
    struct warg wa[NW];
    struct rarg ra[NR];
    pthread_t wt[NW], rt[NR];
    u64 tw = 0, tr = 0, lost = 0, dups = 0, ghost = 0, bad = 0, shortr = 0, order = 0, werr = 0, s;
    struct sigaction sa = { .sa_handler = on_alarm };
    struct timespec t0, t1;
    int i;

    sigaction(SIGALRM, &sa, NULL);
    alarm(secs + 60);

    // Mở hết đầu ghi trước rồi mới mở đầu đọc, để reader không thấy EOF sớm
    for (i = 0; i < NW; i++)
        wa[i] = (struct warg){ .fd = open_or_die(dev, O_WRONLY), .id = i };
    for (i = 0; i < NR; i++)
        ra[i] = (struct rarg){ .fd = open_or_die(dev, O_RDONLY) };

    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (i = 0; i < NR; i++)
        pthread_create(&rt[i], NULL, reader, &ra[i]);
    for (i = 0; i < NW; i++)
        pthread_create(&wt[i], NULL, writer, &wa[i]);
    sleep(secs);
    stop = 1;
    for (i = 0; i < NW; i++)
        pthread_join(wt[i], NULL);
    for (i = 0; i < NR; i++)
        pthread_join(rt[i], NULL);      // chờ reader đọc hết rồi gặp EOF
    clock_gettime(CLOCK_MONOTONIC, &t1);

    // Mỗi bản ghi đã ghi phải được đọc đúng một lần, bản ghi chưa ghi không được xuất hiện
    for (i = 0; i < NW; i++) {
        tw += wa[i].written;
        werr += wa[i].err;
        for (s = 0; s < MAXREC; s++) {
            if (s >= wa[i].written)
                ghost += seen[i][s] != 0;
            else if (seen[i][s] == 0)
                lost++;
            else if (seen[i][s] > 1)
                dups++;
        }
    }
    for (i = 0; i < NR; i++) {
        tr += ra[i].nread;
        bad += ra[i].bad;
        shortr += ra[i].shortr;
        order += ra[i].order;
    }

    printf("thiet bi: %s, %d luong ghi, %d luong doc, %d giay (thuc te %.1f s)\n",
           dev, NW, NR, secs, (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9);
    for (i = 0; i < NW; i++)
        printf("  writer %d: ghi %llu ban ghi\n", i, wa[i].written);
    printf("tong ghi %llu, tong doc %llu (moi ban ghi 64 byte)\n", tw, tr);
    printf("mat=%llu doc_hai_lan=%llu ban_ghi_ma_=%llu hong/tron_lan=%llu doc_thieu=%llu sai_thu_tu=%llu loi_ghi=%llu\n",
           lost, dups, ghost, bad, shortr, order, werr);
    if (!lost && !dups && !ghost && !bad && !shortr && !order && !werr && tw == tr) {
        printf("RESULT: PASS\n");
        return 0;
    }
    printf("RESULT: FAIL\n");
    return 1;
}
