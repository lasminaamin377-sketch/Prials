#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <ctype.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sound/asound.h>

#define DIR "/data/adb/alsamgr"
#define MAXR 64
#define MAXDEV 32
#define CH 2

typedef struct { int card, dev, sub; } Port;
typedef struct {
    char name[48];
    int is_cap, fd, active;
    Port pt;
    unsigned xr;
    char err[96];
    int16_t *buf;
    int32_t *acc;
} DevNode;
typedef struct { char src[48], dst[48]; int src_idx, dst_idx; } Route;

static DevNode DEVS[MAXDEV];
static int NDEV = 0;
static Route R[MAXR];
static int NR = 0;
static unsigned g_rate = 48000, g_period = 256, g_nper = 2;
static volatile sig_atomic_t g_hup = 0, g_term = 0, g_stop_engine = 0;
static pthread_t g_engine_th;

static void msleep(int ms) {
    struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

static int card_by_name(const char *n) {
    FILE *f = fopen("/proc/asound/cards", "r");
    char l[256]; int idx = -1;
    if (!f) return -1;
    while (fgets(l, sizeof l, f)) {
        int i; char id[64];
        if (sscanf(l, " %d [%63[^] ]", &i, id) == 2 && !strcmp(id, n)) { idx = i; break; }
    }
    fclose(f); return idx;
}

static int parse_port(const char *s, int is_src, Port *p) {
    int n, used = 0; p->sub = -1;
    if (sscanf(s, "out%d%n", &n, &used) == 1 && !s[used] && n >= 1 && n <= 8) {
        p->card = card_by_name("Loopback"); p->dev = is_src ? 1 : 0; p->sub = n - 1;
        return p->card < 0 ? -1 : 0;
    }
    if (sscanf(s, "in%d%n", &n, &used) == 1 && !s[used] && n >= 1 && n <= 8) {
        p->card = card_by_name("Loopback"); p->dev = is_src ? 0 : 1; p->sub = n - 1;
        return p->card < 0 ? -1 : 0;
    }
    if (!strncmp(s, "hw:", 3)) {
        char cs[32]; int d = 0, sub = -1;
        int k = sscanf(s, "hw:%31[^,],%d,%d", cs, &d, &sub);
        if (k < 2) return -1;
        p->card = isdigit((unsigned char)cs[0]) ? atoi(cs) : card_by_name(cs);
        p->dev = d; p->sub = (k == 3) ? sub : -1;
        return p->card < 0 ? -1 : 0;
    }
    return -1;
}

static void pm_mask(struct snd_pcm_hw_params *p, int n, unsigned bit) {
    struct snd_mask *m = &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m->bits, 0, sizeof m->bits);
    m->bits[bit >> 5] |= 1u << (bit & 31);
}

static void pm_int(struct snd_pcm_hw_params *p, int n, unsigned v) {
    struct snd_interval *i = &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = i->max = v; i->integer = 1; i->openmin = i->openmax = 0;
}
static int open_pcm(const Port *pt, int cap, char *err, size_t el) {
    char path[64]; int ctl = -1;
    if (pt->sub >= 0) {
        snprintf(path, sizeof path, "/dev/snd/controlC%d", pt->card);
        ctl = open(path, O_RDWR | O_CLOEXEC);
        if (ctl < 0) { snprintf(err, el, "%s: %s", path, strerror(errno)); return -1; }
        int s = pt->sub;
        ioctl(ctl, SNDRV_CTL_IOCTL_PCM_PREFER_SUBDEVICE, &s);
    }
    snprintf(path, sizeof path, "/dev/snd/pcmC%dD%d%c", pt->card, pt->dev, cap ? 'c' : 'p');
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (ctl >= 0) close(ctl);
    if (fd < 0) { snprintf(err, el, "%s: %s", path, strerror(errno)); return -1; }

    struct snd_pcm_hw_params hp;
    memset(&hp, 0, sizeof hp);
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++)
        memset(hp.masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK].bits, 0xff, sizeof hp.masks[0].bits);
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) {
        struct snd_interval *i = &hp.intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
        i->min = 0; i->max = ~0u;
    }
    hp.rmask = ~0u; hp.cmask = 0; hp.info = ~0u;
    pm_mask(&hp, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    pm_mask(&hp, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    pm_mask(&hp, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_SAMPLE_BITS, 16);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_FRAME_BITS, 16 * CH);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_CHANNELS, CH);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_RATE, g_rate);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, g_period);
    pm_int(&hp, SNDRV_PCM_HW_PARAM_PERIODS, g_nper);

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) {
        snprintf(err, el, "hw_params %s: %s", path, strerror(errno)); close(fd); return -1;
    }
    struct snd_pcm_sw_params sp;
    memset(&sp, 0, sizeof sp);
    sp.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sp.period_step = 1;
    sp.avail_min = g_period;
    sp.start_threshold = cap ? 1 : g_period;
    sp.stop_threshold = g_period * g_nper;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp) < 0) {
        snprintf(err, el, "sw_params %s: %s", path, strerror(errno)); close(fd); return -1;
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) {
        snprintf(err, el, "prepare %s: %s", path, strerror(errno)); close(fd); return -1;
    }
    return fd;
}

static int get_or_add_dev(const char *name, int is_cap) {
    for (int i = 0; i < NDEV; i++)
        if (DEVS[i].is_cap == is_cap && !strcmp(DEVS[i].name, name)) return i;
    if (NDEV >= MAXDEV) return -1;
    DevNode *d = &DEVS[NDEV];
    memset(d, 0, sizeof *d);
    strcpy(d->name, name);
    d->is_cap = is_cap; d->fd = -1;
    if (parse_port(name, is_cap, &d->pt) < 0) {
        snprintf(d->err, sizeof d->err, "port/kartu tidak ditemukan");
    } else {
        d->buf = calloc(g_period * CH, sizeof(int16_t));
        if (!is_cap) d->acc = calloc(g_period * CH, sizeof(int32_t));
    }
    return NDEV++;
}

static void silence(int fd) {
    int16_t *z = calloc(g_period * CH, sizeof(int16_t));
    if (!z) return;
    struct snd_xferi x = { .buf = z, .frames = g_period };
    for (unsigned i = 0; i < g_nper; i++) ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x);
    free(z);
}

static void recover_dev(DevNode *d) {
    ioctl(d->fd, SNDRV_PCM_IOCTL_PREPARE);
    if (d->is_cap) ioctl(d->fd, SNDRV_PCM_IOCTL_START);
    else silence(d->fd);
}
static void *matrix_thread(void *arg) {
    (void)arg;
    struct sched_param sp = { .sched_priority = 80 };
    sched_setscheduler(0, SCHED_FIFO, &sp);
    size_t samples = g_period * CH;

    for (int i = 0; i < NDEV; i++) {
        if (DEVS[i].err[0] == 0) {
            DEVS[i].fd = open_pcm(&DEVS[i].pt, DEVS[i].is_cap, DEVS[i].err, sizeof DEVS[i].err);
            if (DEVS[i].fd >= 0) {
                DEVS[i].active = 1;
                if (DEVS[i].is_cap) ioctl(DEVS[i].fd, SNDRV_PCM_IOCTL_START);
                else silence(DEVS[i].fd);
            }
        }
    }

    int master_idx = -1;
    for (int i = 0; i < NDEV; i++)
        if (DEVS[i].active && !DEVS[i].is_cap && !strncmp(DEVS[i].name, "hw:", 3)) { master_idx = i; break; }
    if (master_idx < 0)
        for (int i = 0; i < NDEV; i++) if (DEVS[i].active) { master_idx = i; break; }

    while (!g_stop_engine) {
        if (master_idx < 0) { msleep(200); continue; }
        struct pollfd pfd = { DEVS[master_idx].fd, DEVS[master_idx].is_cap ? POLLIN : POLLOUT, 0 };
        if (poll(&pfd, 1, 100) <= 0) continue;

        for (int i = 0; i < NDEV; i++) {
            DevNode *d = &DEVS[i];
            if (!d->active || !d->is_cap) continue;
            memset(d->buf, 0, samples * sizeof(int16_t));
            struct snd_xferi x = { .buf = d->buf, .frames = g_period };
            if (ioctl(d->fd, SNDRV_PCM_IOCTL_READI_FRAMES, &x) < 0 && errno != EAGAIN) { d->xr++; recover_dev(d); }
        }

        for (int i = 0; i < NDEV; i++)
            if (DEVS[i].active && !DEVS[i].is_cap) memset(DEVS[i].acc, 0, samples * sizeof(int32_t));

        for (int r = 0; r < NR; r++) {
            int si = R[r].src_idx, di = R[r].dst_idx;
            if (si < 0 || di < 0 || !DEVS[si].active || !DEVS[di].active) continue;
            for (size_t s = 0; s < samples; s++) DEVS[di].acc[s] += DEVS[si].buf[s];
        }

        for (int i = 0; i < NDEV; i++) {
            DevNode *d = &DEVS[i];
            if (!d->active || d->is_cap) continue;
            for (size_t s = 0; s < samples; s++) {
                int32_t v = d->acc[s];
                d->buf[s] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
            }
            struct snd_xferi x = { .buf = d->buf, .frames = g_period };
            if (ioctl(d->fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0 && errno != EAGAIN) { d->xr++; recover_dev(d); }
        }
    }

    for (int i = 0; i < NDEV; i++) {
        if (DEVS[i].fd >= 0) close(DEVS[i].fd);
        free(DEVS[i].buf); free(DEVS[i].acc);
    }
    NDEV = 0; return NULL;
}

static void load_config(void) {
    FILE *ef = fopen(DIR "/engine.conf", "r");
    if (ef) {
        char k[32]; unsigned v;
        while (fscanf(ef, " %31[^=]=%u", k, &v) == 2) {
            if (!strcmp(k, "RATE") && (v == 44100 || v == 48000 || v == 96000)) g_rate = v;
            else if (!strcmp(k, "PERIOD") && v >= 32 && v <= 2048) g_period = v;
            else if (!strcmp(k, "NPER") && v >= 2 && v <= 8) g_nper = v;
        }
        fclose(ef);
    }
    NR = 0; NDEV = 0;
    FILE *f = fopen(DIR "/routes.conf", "r");
    char l[256];
    if (!f) return;
    while (NR < MAXR && fgets(l, sizeof l, f)) {
        char a[48], b[48];
        if (l[0] == '#') continue;
        if (sscanf(l, " %47s %47s", a, b) == 2) {
            Route *r = &R[NR++];
            strcpy(r->src, a); strcpy(r->dst, b);
            r->src_idx = get_or_add_dev(a, 1); r->dst_idx = get_or_add_dev(b, 0);
        }
    }
    fclose(f);
}

static void run_pre(void) {
    if (access(DIR "/pre.sh", R_OK) == 0) { int rc = system("sh " DIR "/pre.sh >>" DIR "/alsad.log 2>&1"); (void)rc; }
}

static void write_status(void) {
    FILE *f = fopen(DIR "/status.tmp", "w");
    if (!f) return;
    for (int i = 0; i < NR; i++) {
        int si = R[i].src_idx, di = R[i].dst_idx;
        const char *st = "ERR", *err = ""; unsigned xr = 0;
        if (si >= 0 && di >= 0 && DEVS[si].active && DEVS[di].active) { st = "RUN"; xr = DEVS[si].xr + DEVS[di].xr; }
        else if (si >= 0 && DEVS[si].err[0]) err = DEVS[si].err;
        else if (di >= 0 && DEVS[di].err[0]) err = DEVS[di].err;
        fprintf(f, "%s|%s|%s|%u|%s\n", R[i].src, R[i].dst, st, xr, err);
    }
    fclose(f); rename(DIR "/status.tmp", DIR "/status");
}

static void on_hup(int s) { (void)s; g_hup = 1; }
static void on_term(int s) { (void)s; g_term = 1; }

int main(void) {
    mkdir(DIR, 0755);
    FILE *p = fopen(DIR "/alsad.pid", "w");
    if (p) { fprintf(p, "%d\n", getpid()); fclose(p); }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = {0};
    sa.sa_handler = on_hup; sigaction(SIGHUP, &sa, NULL);
    sa.sa_handler = on_term; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    run_pre(); load_config(); g_stop_engine = 0; pthread_create(&g_engine_th, NULL, matrix_thread, NULL);
    for (int t = 0; !g_term; t++) {
        msleep(500);
        if (t % 2 == 0) write_status();
        if (g_hup) {
            g_hup = 0; g_stop_engine = 1; pthread_join(g_engine_th, NULL);
            run_pre(); load_config(); g_stop_engine = 0; pthread_create(&g_engine_th, NULL, matrix_thread, NULL);
        }
    }
    g_stop_engine = 1; pthread_join(g_engine_th, NULL);
    unlink(DIR "/alsad.pid"); return 0;
}
