/*
 * hdtail — stream the VIOFO A229 Plus recording that is being written right now
 * as a raw H.264 Annex-B elementary stream on stdout (run under busybox tcpsvd).
 *
 *   hdtail F        front clip, every frame        (~20 Mbit/s at 1440P Normal)
 *   hdtail R key    rear clip, keyframes only      (~1 fps, <1 Mbit/s)
 *   -a IP           only serve this client (checked on the tcpsvd socket, fd 0)
 *   -d MS           pacing delay (default 3000): frames leave at a steady 30 fps, MS behind
 *                   the first arrival. The cam writes its clip in ~1 MB blocks, so frames
 *                   arrive in bursts with gaps up to ~2 s; live players freeze on that.
 *                   -d 0 = no pacing (send as fast as the file grows).
 *
 * Clip layout (see docs/ftp-fullres.md): ftyp, skip, moov placeholder (has avcC),
 * skip, mdat (64-bit size). In mdat every video sample is ONE length-prefixed NAL
 * (IDR "65 88", P "21 9a/9b"), samples padded to 4 bytes, a 512-byte audio chunk
 * after some frames, and an occasional 8/16 KB non-video block. SPS/PPS live only
 * in avcC, so they are injected in front of every IDR.
 *
 * Joins at the newest keyframe, follows the file as it grows, and switches to the
 * next clip when a newer one exists and the current one stopped growing.
 * Read-only on the SD card. Exits when the client goes away (write error/SIGPIPE).
 *
 * Build (cross-compile for the camera's ARMv7 / musl userland, e.g. with zig):
 *   zig cc -target arm-linux-musleabihf -mcpu=cortex_a9 -O2 -static -o hdtail hdtail.c
 * Then copy to the SD card and run it from the boot wrapper (see tools/cardv-wrapper.sh).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

static const char *DIRS[] = {"/mnt/sd/DCIM/Movie", "/mnt/sd/DCIM/Movie/Parking", NULL};
static char cam = 'F';
static int keyonly = 0;
static int verbose = 0;
static int pace_ms = 3000;          /* -d */
static double t0 = -1;              /* wall time (ms) of frame slot 0 */
static long fidx = 0;               /* video samples seen since the session started */
#define FRAME_MS (1000.0 / 30.0)

static uint8_t sps[256], pps[256];
static int sps_len, pps_len;
static uint8_t *nalbuf;
static size_t nalcap;

#define LOG(...) do { if (verbose) { fprintf(stderr, "hdtail: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

static void msleep(int ms) {
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}

static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* Newest clip for our camera, by name (names start with the timestamp). */
static int newest(char *out, size_t n) {
    char best[256] = "", bestpath[512] = "";
    for (int i = 0; DIRS[i]; i++) {
        DIR *d = opendir(DIRS[i]);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d))) {
            size_t l = strlen(e->d_name);
            if (l < 10 || strcmp(e->d_name + l - 4, ".MP4") || e->d_name[l - 5] != cam) continue;
            if (strcmp(e->d_name, best) > 0) {
                snprintf(best, sizeof best, "%s", e->d_name);
                snprintf(bestpath, sizeof bestpath, "%s/%s", DIRS[i], e->d_name);
            }
        }
        closedir(d);
    }
    if (!best[0]) return -1;
    snprintf(out, n, "%s", bestpath);
    return 0;
}

static off_t fsize(int fd) {
    struct stat st;
    return fstat(fd, &st) ? -1 : st.st_size;
}

static int pread_full(int fd, void *buf, size_t len, off_t off) {
    size_t got = 0;
    while (got < len) {
        ssize_t r = pread(fd, (uint8_t *)buf + got, len - got, off + got);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

static int write_all(const struct iovec *iov, int n) {
    struct iovec v[8];
    memcpy(v, iov, n * sizeof *v);
    int i = 0;
    while (i < n) {
        ssize_t w = writev(1, v + i, n - i);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        while (i < n && (size_t)w >= v[i].iov_len) w -= v[i++].iov_len;
        if (i < n) {
            v[i].iov_base = (uint8_t *)v[i].iov_base + w;
            v[i].iov_len -= w;
        }
    }
    return 0;
}

/*
 * Wait until the file holds at least `need` bytes.
 * Returns 0 when available, 1 when we should switch to a newer clip.
 */
static const char *curpath;
static int wait_avail(int fd, off_t need) {
    off_t last = -1;
    long long since = now_ms(), lastcheck = 0;
    for (;;) {
        off_t s = fsize(fd);
        if (s >= need) return 0;
        long long t = now_ms();
        if (s != last) { last = s; since = t; }
        if (t - lastcheck >= 200) {
            lastcheck = t;
            /* A newer clip exists and this one is finished: either it was last written >= 2 s ago
             * (the usual case when pacing keeps us ~3 s behind) or it hasn't grown for 700 ms. */
            struct stat st;
            int stale = !fstat(fd, &st) && time(NULL) - st.st_mtime >= 2;
            char nb[512];
            if ((stale || t - since >= 700) && newest(nb, sizeof nb) == 0 && strcmp(nb, curpath)) return 1;
        }
        msleep(25);
    }
}

/* Strict video-NAL check on 8 bytes at an aligned position. Returns NAL type or 0. */
static int vnal(const uint8_t *h, uint32_t *len) {
    uint32_t L = be32(h);
    if (L < 16 || L > 8u * 1024 * 1024) return 0;
    /* ignore nal_ref_idc bits (0x60): P-frames are 0x21 on this camera */
    if ((h[4] & 0x9f) == 0x05 && h[5] == 0x88) { *len = L; return 5; }
    if ((h[4] & 0x9f) == 0x01 && (h[5] & 0xFE) == 0x9a) { *len = L; return 1; }
    return 0;
}

static off_t align4(off_t x) { return (x + 3) & ~(off_t)3; }

/* Parse the head: avcC -> SPS/PPS, return mdat data offset or -1. */
static off_t parse_head(int fd) {
    static uint8_t head[131072];
    if (wait_avail(fd, 65536 + 16)) return -1;
    off_t s = fsize(fd);
    size_t n = s < (off_t)sizeof head ? (size_t)s : sizeof head;
    if (pread_full(fd, head, n, 0)) return -1;
    off_t mdat = -1;
    uint8_t *a = memmem(head, n, "avcC", 4);
    if (!a || a + 12 > head + n) return -1;
    a += 4; /* configurationVersion */
    const uint8_t *end = head + n; /* every read below stays inside [head, end) */
    int nsps = a[5] & 31;
    uint8_t *p = a + 6;
    sps_len = pps_len = 0;
    for (int i = 0; i < nsps; i++) {
        if (p + 2 > end) return -1;
        int l = p[0] << 8 | p[1];
        if (p + 2 + l > end) return -1;
        if (i == 0 && l <= (int)sizeof sps) { memcpy(sps, p + 2, l); sps_len = l; }
        p += 2 + l;
    }
    if (p >= end) return -1;
    int npps = *p++;
    for (int i = 0; i < npps; i++) {
        if (p + 2 > end) return -1;
        int l = p[0] << 8 | p[1];
        if (p + 2 + l > end) return -1;
        if (i == 0 && l <= (int)sizeof pps) { memcpy(pps, p + 2, l); pps_len = l; }
        p += 2 + l;
    }
    if (!sps_len || !pps_len) return -1;
    /* top-level boxes */
    off_t o = 0;
    while (o + 16 <= (off_t)n) {
        uint64_t sz = be32(head + o);
        int hdr = 8;
        if (sz == 1) { sz = (uint64_t)be32(head + o + 8) << 32 | be32(head + o + 12); hdr = 16; }
        if (!memcmp(head + o + 4, "mdat", 4)) { mdat = o + hdr; break; }
        if (sz < 8) break;
        o += sz;
    }
    LOG("head: sps %d pps %d mdat @%lld", sps_len, pps_len, (long long)mdat);
    return mdat;
}

/* Find the newest keyframe in the last few MB; fall back to mdat start. */
static off_t join_point(int fd, off_t mdat) {
    off_t s = fsize(fd);
    off_t from = s - 6 * 1024 * 1024;
    if (from < mdat) from = mdat;
    from &= ~(off_t)3;
    size_t n = s - from;
    if (n < 16) return mdat;
    uint8_t *b = malloc(n);
    if (!b || pread_full(fd, b, n, from)) { free(b); return mdat; }
    off_t best = mdat;
    for (off_t i = (off_t)((n - 8) & ~(size_t)3); i >= 0; i -= 4) {
        uint32_t L;
        if (vnal(b + i, &L) != 5) continue;
        /* chain check: the item after it must be a frame or audio-then-frame */
        off_t nx = align4(i + 4 + L);
        if (nx + 8 <= (off_t)n) {
            uint32_t L2;
            if (!vnal(b + nx, &L2) && !(nx + 520 <= (off_t)n && vnal(b + nx + 512, &L2))) continue;
        }
        best = from + i;
        break;
    }
    free(b);
    LOG("join @%lld (size %lld)", (long long)best, (long long)s);
    return best;
}

/* Scan forward from pos for the next video NAL. Returns 0 and sets *pos, or 1 to switch. */
static int resync(int fd, off_t *pos) {
    static uint8_t b[65536 + 8];
    off_t p = align4(*pos);
    for (int guard = 0; guard < 64; guard++) { /* up to 4 MB */
        if (wait_avail(fd, p + sizeof b)) return 1;
        if (pread_full(fd, b, sizeof b, p)) return 1;
        for (size_t i = 0; i + 8 <= sizeof b; i += 4) {
            uint32_t L;
            if (vnal(b + i, &L)) { *pos = p + i; return 0; }
        }
        p += 65536;
    }
    *pos = p;
    return 0;
}

/* Hold frame k until its slot t0 + k/30. A stall longer than the buffer re-anchors once
 * (one pause) instead of rushing a burst through and draining the buffer for good. */
static void pace(long k) {
    if (pace_ms <= 0) return;
    double now = (double)now_ms();
    if (t0 < 0) t0 = now + pace_ms - k * FRAME_MS;
    double slot = t0 + k * FRAME_MS;
    if (now > slot + 1000) { /* small lateness just catches up; only a long stall re-anchors */
        LOG("late by %.0f ms at frame %ld: re-anchor", now - slot, k);
        t0 = now + pace_ms - k * FRAME_MS;
        slot = t0 + k * FRAME_MS;
    }
    if (slot > now) msleep((int)(slot - now));
}

static int stream_file(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    curpath = path;
    off_t mdat = parse_head(fd);
    if (mdat < 0) { close(fd); return -1; }
    static int first = 1;
    off_t pos = first ? join_point(fd, mdat) : mdat;
    first = 0;
    static const uint8_t sc[4] = {0, 0, 0, 1};
    int synced = 0; /* only emit P-frames after an IDR */
    for (;;) {
        uint8_t h[8];
        uint32_t L;
        if (wait_avail(fd, pos + 8)) break;
        if (pread_full(fd, h, 8, pos)) break;
        int t = vnal(h, &L);
        if (!t) {
            /* audio chunk? */
            if (wait_avail(fd, pos + 520)) break;
            if (pread_full(fd, h, 8, pos + 512)) break;
            if (vnal(h, &L)) { pos += 512; continue; }
            LOG("resync from @%lld", (long long)pos);
            if (resync(fd, &pos)) break;
            continue;
        }
        off_t end = pos + 4 + L;
        if (t == 5 || (!keyonly && synced)) {
            if ((size_t)L > nalcap) {
                nalcap = L + 65536;
                nalbuf = realloc(nalbuf, nalcap);
                if (!nalbuf) exit(1);
            }
            if (wait_avail(fd, end)) break;
            if (pread_full(fd, nalbuf, L, pos + 4)) break;
            struct iovec v[6];
            int k = 0;
            if (t == 5) {
                v[k++] = (struct iovec){(void *)sc, 4};
                v[k++] = (struct iovec){sps, sps_len};
                v[k++] = (struct iovec){(void *)sc, 4};
                v[k++] = (struct iovec){pps, pps_len};
                synced = 1;
            }
            v[k++] = (struct iovec){(void *)sc, 4};
            v[k++] = (struct iovec){nalbuf, L};
            pace(fidx);
            if (write_all(v, k)) exit(0); /* client gone */
        }
        fidx++; /* every video sample, sent or not, so key-only mode is paced too */
        pos = align4(end);
    }
    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) cam = argv[1][0];
    const char *allow = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "key")) keyonly = 1;
        if (!strcmp(argv[i], "-v")) verbose = 1;
        if (!strcmp(argv[i], "-a") && i + 1 < argc) allow = argv[++i];
        if (!strcmp(argv[i], "-d") && i + 1 < argc) pace_ms = atoi(argv[++i]);
    }
    if (allow) { /* refuse every peer except the allowed consumer host */
        struct sockaddr_in sa;
        socklen_t sl = sizeof sa;
        char ip[INET_ADDRSTRLEN] = "";
        if (getpeername(0, (struct sockaddr *)&sa, &sl) || sa.sin_family != AF_INET ||
            !inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof ip) || strcmp(ip, allow)) {
            LOG("refused peer %s", ip[0] ? ip : "?");
            return 1;
        }
    }
    char path[512], prev[512] = "";
    for (;;) {
        if (newest(path, sizeof path)) { msleep(1000); continue; }
        if (!strcmp(path, prev)) { msleep(500); continue; }
        LOG("open %s", path);
        if (stream_file(path) == 0) snprintf(prev, sizeof prev, "%s", path);
        else msleep(500); /* head not written yet: retry */
    }
}
