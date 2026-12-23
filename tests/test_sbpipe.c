// Bộ test sbpipe. Mỗi test chạy trong tiến trình con; quá thời gian => FAIL.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define D0 "/dev/sbpipe0"
#define D1 "/dev/sbpipe1"
#define CHECK(c) do { if (!(c)) { printf("  sai dòng %d: %s (errno=%d)\n", \
    __LINE__, #c, errno); exit(1); } } while (0)

static int cap = 4096;
static int stress_sec = 60;

static int xopen(const char *p, int flags)
{
    int fd = open(p, flags);
    CHECK(fd >= 0);
    return fd;
}

static void drain(const char *p)
{
    char b[4096];
    int fd = xopen(p, O_RDONLY | O_NONBLOCK);
    while (read(fd, b, sizeof b) > 0)
        ;
    close(fd);
}

static void fill(int fd, int n)   /* fd phải là O_NONBLOCK */
{
    char b[4096];
    memset(b, 'x', sizeof b);
    while (n > 0) {
        ssize_t r = write(fd, b, n > 4096 ? 4096 : n);
        CHECK(r > 0);
        n -= r;
    }
}

static int count_bytes(int fd)    /* đọc cạn, trả về số byte; fd O_NONBLOCK */
{
    char b[4096];
    int total = 0;
    ssize_t r;
    while ((r = read(fd, b, sizeof b)) > 0)
        total += r;
    return total;
}

static void t01_structure(void)
{
    struct stat s0, s1;
    CHECK(stat(D0, &s0) == 0 && S_ISCHR(s0.st_mode));
    CHECK(stat(D1, &s1) == 0 && S_ISCHR(s1.st_mode));
    CHECK(s0.st_rdev != s1.st_rdev);
    int fd = xopen(D0, O_RDWR);
    CHECK(lseek(fd, 0, SEEK_SET) == -1 && errno == ESPIPE);
}

static void t02_fifo(void)
{
    char b[16];
    int fd = xopen(D0, O_RDWR);
    CHECK(write(fd, "abcdef", 6) == 6);
    CHECK(read(fd, b, 4) == 4 && !memcmp(b, "abcd", 4));
    CHECK(read(fd, b, 16) == 2 && !memcmp(b, "ef", 2));
}

static void t03_independent(void)
{
    char b[8];
    int a = xopen(D0, O_RDWR), c = xopen(D1, O_RDWR | O_NONBLOCK);
    CHECK(write(a, "zz", 2) == 2);
    CHECK(read(c, b, 8) == -1 && errno == EAGAIN);
    CHECK(read(a, b, 8) == 2);
}

static void t04_read_blocks(void)
{
    char b[8];
    int w = xopen(D0, O_WRONLY), r = xopen(D0, O_RDONLY), st;
    pid_t p = fork();
    if (p == 0) {
        close(w);
        _exit(read(r, b, 8) == 2 ? 0 : 1);
    }
    usleep(300000);
    CHECK(waitpid(p, &st, WNOHANG) == 0);        /* đang ngủ */
    CHECK(write(w, "ok", 2) == 2);
    CHECK(waitpid(p, &st, 0) == p && st == 0);
}

static void t05_eof(void)
{
    char b[8];
    int r = xopen(D0, O_RDONLY), st;
    CHECK(read(r, b, 8) == 0);                   /* không có writer */
    int w = xopen(D0, O_WRONLY);
    pid_t p = fork();
    if (p == 0) {
        close(w);
        _exit(read(r, b, 8) == 0 ? 0 : 1);
    }
    usleep(300000);
    CHECK(waitpid(p, &st, WNOHANG) == 0);
    close(w);                                    /* writer cuối đóng */
    CHECK(waitpid(p, &st, 0) == p && st == 0);
}

static void t06_partial_write(void)
{
    char b[100] = {0};
    int fd = xopen(D0, O_RDWR | O_NONBLOCK);
    fill(fd, cap - 10);
    CHECK(write(fd, b, 100) == 10);
    CHECK(count_bytes(fd) == cap);
}

static void t07_write_blocks(void)
{
    char b[100] = {0};
    int nb = xopen(D0, O_RDWR | O_NONBLOCK), w = xopen(D0, O_WRONLY), st;
    fill(nb, cap);
    pid_t p = fork();
    if (p == 0)
        _exit(write(w, b, 100) == 100 ? 0 : 1);
    usleep(300000);
    CHECK(waitpid(p, &st, WNOHANG) == 0);
    CHECK(read(nb, b, 100) == 100);
    CHECK(waitpid(p, &st, 0) == p && st == 0);
}

static void t08_atomic(void)
{
    char b[64] = {0};
    int fd = xopen(D0, O_RDWR | O_NONBLOCK);
    fill(fd, cap - 10);
    CHECK(write(fd, b, 64) == -1 && errno == EAGAIN);
    CHECK(count_bytes(fd) == cap - 10);          /* không ghi một phần */
}

static void t09_nonblock(void)
{
    char b[100] = {0};
    int fd = xopen(D0, O_RDWR | O_NONBLOCK);
    CHECK(read(fd, b, 1) == -1 && errno == EAGAIN);
    fill(fd, cap);
    CHECK(write(fd, b, 1) == -1 && errno == EAGAIN);
    CHECK(write(fd, b, 100) == -1 && errno == EAGAIN);
}

static void on_alarm(int s) { (void)s; }

static void t10_signal(void)
{
    char b[100] = {0};
    struct sigaction sa = { .sa_handler = on_alarm };  /* không SA_RESTART */
    sigaction(SIGALRM, &sa, NULL);
    int fd = xopen(D0, O_RDWR), nb = xopen(D0, O_RDWR | O_NONBLOCK);
    alarm(1);
    CHECK(read(fd, b, 1) == -1 && errno == EINTR);
    fill(nb, cap);
    alarm(1);
    CHECK(write(fd, b, 100) == -1 && errno == EINTR);
    CHECK(count_bytes(nb) == cap);
}

static void t11_efault(void)
{
    char b[16];
    long pg = sysconf(_SC_PAGESIZE);
    char *m = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(m != MAP_FAILED);
    CHECK(mprotect(m + pg, pg, PROT_NONE) == 0);
    char *edge = m + pg - 4;                     /* 4 byte hợp lệ */
    void *volatile bad = (void *)1;              /* tránh cảnh báo gcc */
    int fd = xopen(D0, O_RDWR | O_NONBLOCK);
    CHECK(write(fd, "abcdefgh", 8) == 8);
    CHECK(write(fd, bad, 8) == -1 && errno == EFAULT);
    CHECK(write(fd, edge, 8) == -1 && errno == EFAULT);
    CHECK(read(fd, bad, 8) == -1 && errno == EFAULT);
    CHECK(read(fd, edge, 8) == -1 && errno == EFAULT);
    CHECK(read(fd, b, 16) == 8 && !memcmp(b, "abcdefgh", 8));
}

static int revents(int fd)
{
    struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
    CHECK(poll(&p, 1, 0) >= 0);
    return p.revents & (POLLIN | POLLOUT);
}

static void t12_poll(void)
{
    int fd = xopen(D0, O_RDWR | O_NONBLOCK), st;
    CHECK(revents(fd) == POLLOUT);
    fill(fd, 10);
    CHECK(revents(fd) == (POLLIN | POLLOUT));
    fill(fd, cap - 10);
    CHECK(revents(fd) == POLLIN);
    CHECK(count_bytes(fd) == cap);
    pid_t p = fork();                            /* poll được đánh thức */
    if (p == 0) {
        struct pollfd q = { .fd = fd, .events = POLLIN };
        _exit(poll(&q, 1, 3000) == 1 ? 0 : 1);
    }
    usleep(300000);
    CHECK(waitpid(p, &st, WNOHANG) == 0);
    fill(fd, 1);
    CHECK(waitpid(p, &st, 0) == p && st == 0);
}

/* Stress: 4 writer, 4 reader, bản ghi 64 byte. */
#define NT 4
struct rec { uint32_t writer, seq; unsigned char data[56]; };
_Static_assert(sizeof(struct rec) == 64, "rec phai 64 byte");

static uint32_t sent[NT];
static unsigned char *seen[NT];
static size_t seen_len[NT];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int wfd[NT], rfd[NT];

static unsigned char pattern(uint32_t w, uint32_t s, int i)
{
    return (unsigned char)(w * 31 + s * 7 + i);
}

static void *writer(void *arg)
{
    int id = (int)(intptr_t)arg;
    time_t end = time(NULL) + stress_sec;
    struct rec r = { .writer = id };
    while (time(NULL) < end) {
        r.seq = sent[id];
        for (int i = 0; i < 56; i++)
            r.data[i] = pattern(id, r.seq, i);
        CHECK(write(wfd[id], &r, sizeof r) == (ssize_t)sizeof r);
        sent[id]++;
    }
    close(wfd[id]);
    return NULL;
}

static void *reader(void *arg)
{
    int id = (int)(intptr_t)arg;
    struct rec r;
    ssize_t n;
    while ((n = read(rfd[id], &r, sizeof r)) != 0) {
        CHECK(n == (ssize_t)sizeof r);           /* mất/trộn byte */
        CHECK(r.writer < NT);
        for (int i = 0; i < 56; i++)
            CHECK(r.data[i] == pattern(r.writer, r.seq, i));
        pthread_mutex_lock(&mu);
        if (r.seq >= seen_len[r.writer]) {
            size_t len = (size_t)r.seq * 2 + 1024;
            seen[r.writer] = realloc(seen[r.writer], len);
            CHECK(seen[r.writer] != NULL);
            memset(seen[r.writer] + seen_len[r.writer], 0,
                   len - seen_len[r.writer]);
            seen_len[r.writer] = len;
        }
        CHECK(seen[r.writer][r.seq] == 0);       /* đọc hai lần */
        seen[r.writer][r.seq] = 1;
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

static void t13_stress(void)
{
    pthread_t w[NT], r[NT];
    CHECK(cap % 64 == 0);
    for (int i = 0; i < NT; i++) {               /* mở hết trước khi chạy */
        wfd[i] = xopen(D0, O_WRONLY);
        rfd[i] = xopen(D0, O_RDONLY);
    }
    for (intptr_t i = 0; i < NT; i++) {
        CHECK(!pthread_create(&r[i], NULL, reader, (void *)i));
        CHECK(!pthread_create(&w[i], NULL, writer, (void *)i));
    }
    for (int i = 0; i < NT; i++)
        pthread_join(w[i], NULL);
    for (int i = 0; i < NT; i++)
        pthread_join(r[i], NULL);
    for (int i = 0; i < NT; i++) {
        for (uint32_t s = 0; s < sent[i]; s++)
            CHECK(s < seen_len[i] && seen[i][s]);
        printf("  writer %d: %u bản ghi, đủ\n", i, sent[i]);
    }
}

/* TC17: dữ liệu vắt qua cuối ring buffer vẫn đúng nội dung và thứ tự. */
static void t17_wrap(void)
{
    unsigned char out[1000], in[1000];
    int fd = xopen(D0, O_RDWR | O_NONBLOCK);
    for (int k = 0; k < 1000; k++) {             /* 1000 byte không chia hết cap */
        for (int i = 0; i < 1000; i++)
            out[i] = (unsigned char)(k * 13 + i);
        CHECK(write(fd, out, sizeof out) == (ssize_t)sizeof out);
        CHECK(read(fd, in, sizeof in) == (ssize_t)sizeof in);
        CHECK(!memcmp(out, in, sizeof in));
    }
}

/* TC18: 4 writer ghi khung 61 byte, reader đọc lệch 19 và 45 byte. */
#define FR 61
#define NFR 5000

static void *frame_writer(void *arg)
{
    int id = (int)(intptr_t)arg;
    char f[FR];
    memset(f, 'A' + id, FR);
    for (int i = 0; i < NFR; i++)
        CHECK(write(wfd[id], f, FR) == FR);
    close(wfd[id]);
    return NULL;
}

static void t18_interleave(void)
{
    pthread_t w[NT];
    int cnt[NT] = {0}, len = 0;
    char frame[FR], chunk[45];
    ssize_t n;
    int r = xopen(D0, O_RDONLY);
    for (int i = 0; i < NT; i++)
        wfd[i] = xopen(D0, O_WRONLY);
    for (intptr_t i = 0; i < NT; i++)
        CHECK(!pthread_create(&w[i], NULL, frame_writer, (void *)i));
    for (int k = 0; (n = read(r, chunk, k % 2 ? 45 : 19)) != 0; k++) {
        CHECK(n > 0);
        for (int i = 0; i < n; i++) {
            frame[len++] = chunk[i];
            if (len < FR)
                continue;
            for (int j = 1; j < FR; j++)
                CHECK(frame[j] == frame[0]);     /* không xen kẽ */
            int id = frame[0] - 'A';
            CHECK(id >= 0 && id < NT);
            cnt[id]++;
            len = 0;
        }
    }
    CHECK(len == 0);
    for (int i = 0; i < NT; i++) {
        pthread_join(w[i], NULL);
        CHECK(cnt[i] == NFR);
    }
}

struct test {
    const char *id, *req, *steps, *expect;
    void (*fn)(void);
    int timeout;
};

int main(void)
{
    FILE *f = fopen("/sys/module/sbpipe/parameters/capacity", "r");
    if (f) {
        if (fscanf(f, "%d", &cap) != 1)
            cap = 4096;
        fclose(f);
    }
    if (getenv("STRESS_SEC"))
        stress_sec = atoi(getenv("STRESS_SEC"));
    setvbuf(stdout, NULL, _IONBF, 0);

    struct test t[] = {
        {"TC01 Cấu trúc", "2 thiết bị, lseek lỗi",
         "stat, lseek", "ESPIPE", t01_structure, 5},
        {"TC02 FIFO", "Đọc byte cũ trước",
         "ghi abcdef; đọc 4, đọc tiếp", "abcd, ef", t02_fifo, 5},
        {"TC03 Độc lập", "Không chung buffer",
         "ghi sbpipe0, đọc sbpipe1", "EAGAIN", t03_independent, 5},
        {"TC04 Read ngủ", "Rỗng, còn writer",
         "đọc rồi mới ghi", "reader ngủ, nhận đủ", t04_read_blocks, 5},
        {"TC05 Hết file", "Rỗng, không writer",
         "đọc; đóng writer cuối", "trả 0", t05_eof, 5},
        {"TC06 Ghi một phần", "Ghi tối đa chỗ trống",
         "trống 10, ghi 100", "trả 10", t06_partial_write, 5},
        {"TC07 Write ngủ", "Buffer đầy",
         "ghi khi đầy, rồi đọc", "writer ngủ, ghi đủ", t07_write_blocks, 5},
        {"TC08 Ghi nguyên tử", "Ghi <= 64 byte",
         "trống 10, ghi 64", "EAGAIN, không ghi", t08_atomic, 5},
        {"TC09 Không chặn", "O_NONBLOCK",
         "đọc khi rỗng, ghi khi đầy", "EAGAIN", t09_nonblock, 5},
        {"TC10 Tín hiệu", "Signal khi đang ngủ",
         "gửi SIGALRM", "EINTR", t10_signal, 8},
        {"TC11 Con trỏ lỗi", "Buffer không đổi",
         "read/write địa chỉ sai", "EFAULT", t11_efault, 5},
        {"TC12 Poll", "Trạng thái đọc/ghi",
         "poll khi rỗng, có dữ liệu, đầy", "cờ đúng", t12_poll, 8},
        {"TC13 Stress", "Đọc đúng một lần",
         "4 writer, 4 reader", "không mất, trùng, trộn", t13_stress, stress_sec + 30},
        {"TC17 Quay vòng", "FIFO khi vắt qua cuối buffer",
         "ghi, đọc 1000 byte, lặp 1000 lần", "đúng nội dung", t17_wrap, 10},
        {"TC18 Không xen kẽ", "Ghi <= 64 byte đồng thời",
         "4 writer khung 61 byte, đọc 19/45", "đủ khung, không trộn", t18_interleave, 30},
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        drain(D0);
        drain(D1);
        printf("\n=== %s ===\n  Yêu cầu : %s\n  Các bước: %s\n  Mong đợi: %s\n",
               t[i].id, t[i].req, t[i].steps, t[i].expect);
        pid_t p = fork();
        if (p == 0) {
            setpgid(0, 0);
            t[i].fn();
            exit(0);
        }
        setpgid(p, p);
        int st = 0, done = 0;
        for (int ms = 0; ms < t[i].timeout * 1000 && !done; ms += 20) {
            done = waitpid(p, &st, WNOHANG) == p;
            if (!done)
                usleep(20000);
        }
        kill(-p, SIGKILL);                       /* dọn cả tiến trình cháu */
        if (!done)
            waitpid(p, &st, 0);
        int ok = done && WIFEXITED(st) && WEXITSTATUS(st) == 0;
        printf("  Kết quả : %s%s\n", ok ? "PASS" : "FAIL",
               done ? "" : " (timeout)");
        failed += !ok;
        usleep(100000);
    }
    return failed != 0;
}

