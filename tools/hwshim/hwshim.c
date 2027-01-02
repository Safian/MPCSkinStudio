/*
 * hwshim.so: LD_PRELOAD shim for /usr/bin/MPC, used by the Screen tab's hardware controls.
 *
 * For every rawmidi input the app opens (the control surface among them) it creates a FIFO
 * /tmp/hwctl/<port name>.fifo. Bytes written there are read by the app as if the hardware had sent
 * them. The real hardware's bytes pass through unchanged, and it is inert in every other process.
 * Logging is off unless HWSHIM_LOG is set: the MPC writes to its controller from the audio thread,
 * where opening a file causes dropouts.
 *
 * Build: tools/hwshim/build.sh
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct _snd_rawmidi snd_rawmidi_t;
typedef struct _snd_rawmidi_status snd_rawmidi_status_t;

#define DIR_PATH "/tmp/hwctl"
#define MAXH 16
#define LOGCAP (512 * 1024)

struct H {
    snd_rawmidi_t *h;
    int fifo;
    char name[64];
};
static struct H tab[MAXH];
static int ntab;
static int active; /* only the MPC app itself */
static void *last_status_ptr;
static struct H *last_status_h;

#define REAL(ret, name, args) static ret(*real_##name) args
REAL(int, open, (snd_rawmidi_t **, snd_rawmidi_t **, const char *, int));
REAL(ssize_t, read, (snd_rawmidi_t *, void *, size_t));
REAL(ssize_t, write, (snd_rawmidi_t *, const void *, size_t));
REAL(int, pdcount, (snd_rawmidi_t *));
REAL(int, pd, (snd_rawmidi_t *, struct pollfd *, unsigned));
REAL(int, pdrev, (snd_rawmidi_t *, struct pollfd *, unsigned, unsigned short *));
REAL(int, close, (snd_rawmidi_t *));
REAL(int, status, (snd_rawmidi_t *, snd_rawmidi_status_t *));
REAL(size_t, getavail, (const snd_rawmidi_status_t *));
REAL(const char *, rname, (snd_rawmidi_t *));

static size_t logged[4]; /* 0 shim, 1 reads, 2 writes */
static const char *logn[3] = {DIR_PATH "/shim.log", DIR_PATH "/reads.log", DIR_PATH "/writes.log"};
static int seen[16];

static long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, 0);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void lg(int which, const char *fmt, ...) {
    static int on = -1;
    if (on < 0) on = getenv("HWSHIM_LOG") != NULL;
    if (!on || logged[which] > LOGCAP) return;
    FILE *f = fopen(logn[which], "a");
    if (!f) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    long long t = now_ms();
    fprintf(f, "%lld.%03lld ", t / 1000, t % 1000);
    fwrite(buf, 1, n, f);
    fputc('\n', f);
    fclose(f);
    logged[which] += n + 16;
}

static void once(int k, const char *what) {
    if (!seen[k]) {
        seen[k] = 1;
        lg(0, "first call: %s", what);
    }
}

static void hexlog(int which, const char *tag, const char *name, const unsigned char *b, ssize_t n) {
    char s[512];
    int o = 0;
    for (ssize_t i = 0; i < n && o < 480; i++) o += snprintf(s + o, 8, "%02x ", b[i]);
    lg(which, "%s %s [%zd] %s", tag, name, n, s);
}

__attribute__((constructor)) static void init(void) {
    char exe[256];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0) return;
    exe[n] = 0;
    if (strcmp(exe, "/usr/bin/MPC") != 0) return; /* inert in shells, helpers, systemd-inhibit */
    active = 1;
    mkdir(DIR_PATH, 0777);
    real_open = dlsym(RTLD_NEXT, "snd_rawmidi_open");
    real_read = dlsym(RTLD_NEXT, "snd_rawmidi_read");
    real_write = dlsym(RTLD_NEXT, "snd_rawmidi_write");
    real_pdcount = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors_count");
    real_pd = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors");
    real_pdrev = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors_revents");
    real_close = dlsym(RTLD_NEXT, "snd_rawmidi_close");
    real_status = dlsym(RTLD_NEXT, "snd_rawmidi_status");
    real_getavail = dlsym(RTLD_NEXT, "snd_rawmidi_status_get_avail");
    real_rname = dlsym(RTLD_NEXT, "snd_rawmidi_name");
    lg(0, "hwshim loaded in pid %d", getpid());
}

static struct H *find(snd_rawmidi_t *h) {
    for (int i = 0; i < ntab; i++)
        if (tab[i].h == h) return &tab[i];
    return 0;
}

int snd_rawmidi_open(snd_rawmidi_t **in, snd_rawmidi_t **out, const char *name, int mode) {
    if (!real_open) real_open = dlsym(RTLD_NEXT, "snd_rawmidi_open");
    int r = real_open(in, out, name, mode);
    if (!active) return r;
    lg(0, "open name=%s mode=%d in=%d out=%d -> %d", name, mode, in && *in ? 1 : 0, out && *out ? 1 : 0, r);
    if (r >= 0 && in && *in && ntab < MAXH) {
        struct H *e = &tab[ntab];
        e->h = *in;
        snprintf(e->name, sizeof e->name, "%s", name);
        char fn[160], san[64];
        int k = 0;
        for (const char *p = name; *p && k < 60; p++) san[k++] = (*p == ':' || *p == ',') ? '_' : *p;
        san[k] = 0;
        snprintf(fn, sizeof fn, DIR_PATH "/%s.fifo", san);
        mkfifo(fn, 0666);
        chmod(fn, 0666);
        e->fifo = open(fn, O_RDWR | O_NONBLOCK);
        lg(0, "input handle %d (%s) fifo %s fd %d", ntab, name, fn, e->fifo);
        ntab++;
    }
    return r;
}

int snd_rawmidi_close(snd_rawmidi_t *h) {
    if (!real_close) real_close = dlsym(RTLD_NEXT, "snd_rawmidi_close");
    if (active) {
        struct H *e = find(h);
        if (e) {
            lg(0, "close input %s", e->name);
            if (e->fifo >= 0) close(e->fifo);
            e->fifo = -1;
            e->h = 0;
        }
    }
    return real_close(h);
}

int snd_rawmidi_poll_descriptors_count(snd_rawmidi_t *h) {
    if (!real_pdcount) real_pdcount = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors_count");
    int n = real_pdcount(h);
    struct H *e = active ? find(h) : 0;
    if (e && e->fifo >= 0) {
        once(0, "poll_descriptors_count on an input");
        return n + 1;
    }
    return n;
}

int snd_rawmidi_poll_descriptors(snd_rawmidi_t *h, struct pollfd *pfds, unsigned space) {
    if (!real_pd) real_pd = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors");
    struct H *e = active ? find(h) : 0;
    if (!e || e->fifo < 0 || space < 1) return real_pd(h, pfds, space);
    once(1, "poll_descriptors on an input");
    int n = real_pd(h, pfds, space - 1);
    if (n < 0) return n;
    pfds[n].fd = e->fifo;
    pfds[n].events = POLLIN;
    pfds[n].revents = 0;
    return n + 1;
}

int snd_rawmidi_poll_descriptors_revents(snd_rawmidi_t *h, struct pollfd *pfds, unsigned nfds, unsigned short *revents) {
    if (!real_pdrev) real_pdrev = dlsym(RTLD_NEXT, "snd_rawmidi_poll_descriptors_revents");
    struct H *e = active ? find(h) : 0;
    if (!e || e->fifo < 0 || nfds < 1) return real_pdrev(h, pfds, nfds, revents);
    once(2, "poll_descriptors_revents on an input");
    int r = real_pdrev(h, pfds, nfds - 1, revents);
    if (pfds[nfds - 1].revents & POLLIN) *revents |= POLLIN;
    return r;
}

ssize_t snd_rawmidi_read(snd_rawmidi_t *h, void *buf, size_t size) {
    if (!real_read) real_read = dlsym(RTLD_NEXT, "snd_rawmidi_read");
    struct H *e = active ? find(h) : 0;
    if (e && e->fifo >= 0) {
        once(3, "read on an input");
        ssize_t n = read(e->fifo, buf, size);
        if (n > 0) {
            hexlog(1, "I", e->name, buf, n);
            return n;
        }
    }
    ssize_t r = real_read(h, buf, size);
    if (e && r > 0) hexlog(1, "R", e->name, buf, r);
    return r;
}

int snd_rawmidi_status(snd_rawmidi_t *h, snd_rawmidi_status_t *st) {
    if (!real_status) real_status = dlsym(RTLD_NEXT, "snd_rawmidi_status");
    int r = real_status(h, st);
    struct H *e = active ? find(h) : 0;
    if (e) {
        once(4, "status on an input");
        last_status_ptr = st;
        last_status_h = e;
    }
    return r;
}

size_t snd_rawmidi_status_get_avail(const snd_rawmidi_status_t *st) {
    if (!real_getavail) real_getavail = dlsym(RTLD_NEXT, "snd_rawmidi_status_get_avail");
    size_t a = real_getavail(st);
    if (active && (void *)st == last_status_ptr && last_status_h && last_status_h->fifo >= 0) {
        int q = 0;
        if (ioctl(last_status_h->fifo, FIONREAD, &q) == 0 && q > 0) {
            once(5, "status_get_avail with fifo backlog");
            a += q;
        }
    }
    return a;
}

ssize_t snd_rawmidi_write(snd_rawmidi_t *h, const void *buf, size_t size) {
    if (!real_write) real_write = dlsym(RTLD_NEXT, "snd_rawmidi_write");
    if (active) {
        if (!real_rname) real_rname = dlsym(RTLD_NEXT, "snd_rawmidi_name");
        const char *nm = real_rname ? real_rname(h) : "?";
        hexlog(2, "W", nm ? nm : "?", buf, (ssize_t)size);
    }
    return real_write(h, buf, size);
}
