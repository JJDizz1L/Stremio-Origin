#include "core/hproxy.h"
#include "core/net.h"
#include "core/sbdts.h"
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <dlfcn.h>
#include <time.h>
#include <sys/resource.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* the streams behind local addresses: a few at a time is plenty (the one playing, the next episode's) */
#define NENT 8
typedef struct {
  unsigned id;
  char url[4096], req[512], resp[256];
} Ent;
static Ent ents[NENT];
static int entAt;
static unsigned nextId = 1;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int lsock = -1, port;

static int send_all(int fd, const void *p, size_t n) {
  const char *c = p;
  while (n) {
    ssize_t k = send(fd, c, n, MSG_NOSIGNAL);
    if (k <= 0)
      return 0;
    c += k;
    n -= (size_t)k;
  }
  return 1;
}
/* one answer's head, kept until its end so it is sent once, for the last hop (redirects are followed here) */
typedef struct {
  int fd, head, sent, status, failed;
  char hdr[2048];
  size_t hl;
  const Ent *e;
} Conn;
static const char *const PASS[] = {
  "content-type:", "content-length:", "content-range:", "accept-ranges:", "last-modified:", "etag:", NULL
};
static int overridden(const Ent *e, const char *line) { /* the addon's response headers win over the server's */
  const char *c = strchr(line, ':');
  if (!c)
    return 0;
  size_t n = (size_t)(c - line);
  for (const char *p = e->resp; *p;) {
    const char *nl = strchr(p, '\n');
    const char *pc = strchr(p, ':');
    if (pc && (!nl || pc < nl) && (size_t)(pc - p) == n && !strncasecmp(p, line, n))
      return 1;
    if (!nl)
      break;
    p = nl + 1;
  }
  return 0;
}
static void on_hdr(const char *line, void *ud) {
  Conn *c = ud;
  if (c->sent)
    return;
  int code;
  if (sscanf(line, "HTTP/%*s %d", &code) == 1) {
    c->status = code;
    c->hl = 0;
    return;
  } /* a new hop */
  if (line[0] == '\r' || line[0] == '\n') {
    if (c->status < 200 || (c->status >= 300 && c->status < 400))
      return; /* the end of a redirect's head */
    char head[3072];
    int k = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\n%.*s", c->status, c->status < 300 ? "OK" : "Error",
                     (int)c->hl, c->hdr);
    for (const char *p = c->e->resp; *p && k < (int)sizeof head - 4;) {
      const char *nl = strchr(p, '\n');
      size_t l = nl ? (size_t)(nl - p) : strlen(p);
      k += snprintf(head + k, sizeof head - k, "%.*s\r\n", (int)l, p);
      if (!nl)
        break;
      p = nl + 1;
    }
    k += snprintf(head + k, sizeof head - k, "Connection: close\r\n\r\n");
    c->sent = 1;
    if (!send_all(c->fd, head, (size_t)(k < (int)sizeof head ? k : (int)sizeof head - 1)))
      c->failed = 1;
    return;
  }
  for (int i = 0; PASS[i]; i++)
    if (!strncasecmp(line, PASS[i], strlen(PASS[i])) && !overridden(c->e, line)) {
      size_t l = strlen(line);
      if (c->hl + l < sizeof c->hdr) {
        memcpy(c->hdr + c->hl, line, l);
        c->hl += l;
      }
    }
}
static int on_body(const unsigned char *p, size_t n, void *ud) {
  Conn *c = ud;
  if (c->failed)
    return 0;
  if (!p)
    return 1;
  if (!c->sent)
    return 1;
  if (!send_all(c->fd, p, n)) {
    c->failed = 1;
    return 0;
  }
  return 1;
}
#if SB_HAS_DTS
/* ---- a file's sound converted for the TV: a local HLS stream ----
   One conversion at a time (the film playing). Its reading goes through one kept-alive range connection with a ring of
   the last 4 MiB read (the demuxer steps back a little now and then); the library itself is loaded on the first
   conversion only. The playlist is the file's keyframes grouped into segments; each segment is made when the TV asks
   for it, on that request's own thread, and written through as it is made. A request arriving while another runs
   stops it (the TV moved on), then takes its place. */
#define RING (4 << 20)
#define RING_BIG (16 << 20)
#define RING_HUGE (48 << 20)
#define NPAR 2
#define WANT_MIN (2 << 20)
#define WANT_MAX (8 << 20)
static int start(void);
static double mono_s(void);
/* Reading on, a remux (50+ Mb/s) outruns one connection: NPAR ranges go out at once, each on its own kept-alive
   connection, into a 16 MiB ring (48 MiB from 2 GB). The addon's link is followed once; its final address (the debrid
   server's) is read directly after that, and asked of the addon again only when it stops answering: following the
   link on every read sent the addon several requests a second, and some of them failed (the "HTTP 302" reads).
   Requests grow from 2 MiB to 8 MiB while reading on, within half the ring. TVs under 1.5 GB keep one connection and
   the 4 MiB ring (Firestick rule) */
typedef struct {
  char url[4096];
  char cdn[4096]; /* the link's final address, once followed ("" until then, and after it stopped answering) */
  NetRange *net, *more[NPAR - 1];
  long long size;
  unsigned char *ring;
  long long start;
  int len, ringSz, par;
  volatile int *stop;
  int contig;
  long grow; /* the next request's size while reading on */
  double lastResolve; /* when the addon was last asked again */
  int resolves;
  /* for the log: rounds, bytes and seconds since the last line, connections opened before it */
  int sRounds;
  double sBytes, sTime;
  long sConns;
} Reader;
static int ring_put(Reader *r, long long at, const unsigned char *b, int n) { /* appends at = start + len */
  int R = r->ringSz;
  for (int i = 0; i < n;) {
    int o = (int)((at + i) % R), k = n - i < R - o ? n - i : R - o;
    memcpy(r->ring + o, b + i, k);
    i += k;
  }
  r->len += n;
  if (r->len > R) {
    r->start += r->len - R;
    r->len = R;
  }
  return n;
}
typedef struct {
  NetRange *net;
  const char *url;
  long long at;
  long want;
  unsigned char *b;
  long g;
  int e, timeoutMs;
} Part;
static void *part_get(void *a) {
  Part *p = a;
  long long total = -1;
  int st = 0;
  p->e = net_range_get(p->net, p->url, p->at, p->want, &p->b, &p->g, &total, &st, p->timeoutMs);
  if (p->e != NR_OK && p->g <= 0)
    p->g = 0;
  return NULL;
}
static void host_of(const char *u, char *o, size_t n) { /* for the log: a debrid address carries its token */
  const char *p = strstr(u, "://");
  p = p ? p + 3 : u;
  size_t k = strcspn(p, "/?#");
  snprintf(o, n, "%.*s", (int)(k < 120 ? k : 120), p);
}
static int rd_timeout(long want) { /* 15 s, and 2 s more for every MiB past the first */
  return 15000 + (int)((want >> 20) > 1 ? ((want >> 20) - 1) * 2000 : 0);
}
static void rd_follow(Reader *r) { /* every handle reads the final address once there is one, the link before that */
  int direct = r->cdn[0] != 0;
  net_range_follow(r->net, !direct);
  for (int k = 0; k < r->par - 1; k++)
    if (r->more[k])
      net_range_follow(r->more[k], !direct);
}
static void rd_resolved(Reader *r) { /* after a good read through the link: its final address, if it moved */
  if (r->cdn[0])
    return;
  const char *e = net_range_url(r->net);
  if (!e[0] || !strcmp(e, r->url) || strstr(e, "://127.0.0.1"))
    return;
  snprintf(r->cdn, sizeof r->cdn, "%s", e);
  char h[128];
  host_of(e, h, sizeof h);
  fprintf(stderr, "[dts] reading from %s directly (the link followed %s)\n", h, r->resolves ? "again" : "once");
}
static void rd_drop(Reader *r, const char *why) { /* the final address stopped answering: ask the addon again */
  char h[128];
  host_of(r->cdn, h, sizeof h);
  fprintf(stderr, "[dts] %s stopped answering (%s): following the link again\n", h, why);
  r->cdn[0] = 0;
  r->resolves++;
  double now = mono_s();
  if (now - r->lastResolve < 5)
    SDL_Delay(1000); /* not more than about one ask a few seconds, whatever fails */
  r->lastResolve = mono_s();
}
static void rd_stats(Reader *r, double bytes, double secs) { /* every 40 rounds: speed and connections opened */
  r->sRounds++;
  r->sBytes += bytes;
  r->sTime += secs;
  if (r->sRounds < 40)
    return;
  long conns = net_range_conns(r->net);
  for (int k = 0; k < r->par - 1; k++)
    if (r->more[k])
      conns += net_range_conns(r->more[k]);
  char h[128] = "the link";
  if (r->cdn[0])
    host_of(r->cdn, h, sizeof h);
  fprintf(stderr,
          "[dts] reading: %d rounds, %.0f MB in %.1f s (%.0f Mb/s), requests of %ld MiB x %d, %ld connections opened, "
          "from %s, link followed %d times\n",
          r->sRounds, r->sBytes / 1048576.0, r->sTime, r->sTime > 0 ? r->sBytes * 8 / 1e6 / r->sTime : 0.0,
          r->grow >> 20, r->par, conns - r->sConns, h, r->resolves + 1);
  r->sConns = conns;
  r->sRounds = 0;
  r->sBytes = r->sTime = 0;
}
static int rd_read(void *ud, long long pos, unsigned char *buf, int n) {
  Reader *r = ud;
  if (r->size > 0 && pos >= r->size)
    return 0;
  if (!(pos >= r->start && pos < r->start + r->len)) {
    long long end = r->start + r->len, at = pos;
    if (r->len && pos >= end && pos - end < (1 << 20))
      at = end;
    else {
      r->start = pos;
      r->len = 0;
    } /* a short hop forward reads through */
    int reading = r->contig > 2;
    int want = reading ? (int)r->grow : (512 << 10); /* reading on: larger requests; a seek's first look: a small one */
    int np = reading ? r->par - 1 : 0, started = 0, rv = 1, tmo = rd_timeout(want);
    pthread_t th[NPAR];
    Part pt[NPAR]; /* reading on: the next parts alongside */
    char pu[4096]; /* the parts' address for this round (the main read may drop r->cdn meanwhile) */
    if (r->size > 0)
      while (np > 0 && at + (long long)want * np >= r->size)
        np--; /* (none past the end) */
    rd_follow(r);
    snprintf(pu, sizeof pu, "%s", r->cdn[0] ? r->cdn : r->url);
    double t0 = mono_s();
    for (int k = 0; k < np; k++) {
      pt[k] = (Part){ r->more[k], pu, at + (long long)want * (k + 1), want, NULL, 0, 0, tmo };
      if (pthread_create(&th[k], NULL, part_get, &pt[k]))
        break;
      started++;
    }
    long gmain = 0;
    for (int tries = 0;; tries++) {
      if (r->stop && *r->stop) {
        rv = -1;
        break;
      }
      int direct = r->cdn[0] != 0;
      net_range_follow(r->net, !direct);
      unsigned char *b = NULL;
      long g = 0;
      long long total = -1;
      int st = 0;
      int e = net_range_get(r->net, direct ? r->cdn : r->url, at, want, &b, &g, &total, &st, tmo);
      if (direct && g > 0 && total > 0 && r->size > 0 && total != r->size) {
        free(b); /* the address now serves another file: not this one's bytes */
        rd_drop(r, "another file size");
        continue;
      }
      if (total > 0 && g > 0)
        r->size = total; /* only a read that returned range data tells the size: an expired link's redirect
                            answers with a re-auth page whose length is not the file's, and trusting it shrank
                            r->size so every later segment read past it as a false end of file (empty segments
                            to the playlist's end -> the player stops) */
      if (g > 0) {
        if (!direct)
          rd_resolved(r);
        ring_put(r, at, b, (int)g);
        gmain = g;
        free(b);
        break;
      }
      free(b);
      if (e == NR_OK || (r->size > 0 && at >= r->size)) {
        rv = 0;
        break;
      }
      if (direct && e != NR_BUSY && tries < 4) {
        rd_drop(r, net_range_why(r->net)); /* moved, refused or gone: the addon's link again, now, not a wait */
        continue;
      }
      if ((e != NR_NET && e != NR_TIMEOUT && e != NR_BUSY) || tries >= 3) {
        fprintf(stderr, "[dts] read at %lld failed (%d, HTTP %d): %s\n", at, e, st, net_range_why(r->net));
        rv = -1;
        break;
      }
      fprintf(stderr, "[dts] read at %lld, try %d: %s\n", at, tries + 1, net_range_why(r->net));
      SDL_Delay(500u << tries);
    }
    for (int k = 0; k < started; k++)
      pthread_join(th[k], NULL); /* (always: the parts live on this stack) */
    double got = (double)gmain;
    for (int k = 0, gap = rv != 1; k < started; k++) { /* kept in order, up to the first part that came back short */
      if (pt[k].e != NR_OK && pt[k].g <= 0)
        fprintf(stderr, "[dts] part read at %lld failed (%d): %s\n", pt[k].at, pt[k].e, net_range_why(pt[k].net));
      if (!gap && pt[k].g > 0 && pt[k].at == r->start + r->len) {
        ring_put(r, pt[k].at, pt[k].b, (int)pt[k].g);
        got += (double)pt[k].g;
        if (pt[k].g < want)
          gap = 1;
      } else
        gap = 1;
      free(pt[k].b);
    }
    if (rv != 1)
      return rv;
    r->contig = at == end ? r->contig + 1 : 0;
    if (reading)
      rd_stats(r, got, mono_s() - t0);
    if (!r->contig)
      r->grow = WANT_MIN; /* a seek: small again, then growing */
    else if (reading) {
      long cap = r->ringSz / (2L * r->par), w = WANT_MIN; /* a round stays within half the ring: the demuxer steps
                                                             back into what was read */
      while (w * 2 <= cap && w * 2 <= WANT_MAX)
        w *= 2;
      r->grow = r->grow * 2 <= w ? r->grow * 2 : w;
    }
    if (!(pos >= r->start && pos < r->start + r->len))
      return -1;
  }
  int k = (int)(r->start + r->len - pos);
  if (k > n)
    k = n;
  for (int i = 0; i < k;) {
    int o = (int)((pos + i) % r->ringSz), m = k - i < r->ringSz - o ? k - i : r->ringSz - o;
    memcpy(buf + i, r->ring + o, m);
    i += m;
  }
  return k;
}
static const sbd_api *D;
static int dTried;
static int dts_load(void) { /* the converter library, beside the app */
  if (D)
    return 1;
  if (dTried)
    return 0;
  dTried = 1;
  char *base = SDL_GetBasePath(), p[1200];
  snprintf(p, sizeof p, "%slibsbdts" SB_DL_SUFFIX, base ? base : "");
  SDL_free(base);
  void *h = dlopen(p, RTLD_NOW | RTLD_LOCAL);
  if (!h) {
    fprintf(stderr, "[dts] no converter library: %s\n", dlerror());
    return 0;
  }
  const sbd_api *(*get)(void) = (const sbd_api *(*)(void))dlsym(h, "sbd_get");
  if (!get || !get() || get()->api() != SBD_API_VERSION) {
    fprintf(stderr, "[dts] the converter library does not match\n");
    return 0;
  }
  D = get();
  fprintf(stderr, "[dts] converter %s\n", D->version());
  return 1;
}
int hls_conv_available(void) {
  if (D)
    return 1;
  char *base = SDL_GetBasePath(), p[1200];
  snprintf(p, sizeof p, "%slibsbdts" SB_DL_SUFFIX, base ? base : "");
  SDL_free(base);
  return access(p, R_OK) == 0;
}
static double mono_s(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}
static int rss_mb(void) {
#ifdef __APPLE__
  struct rusage u;
  getrusage(RUSAGE_SELF, &u);
  return (int)(u.ru_maxrss >> 20); /* (the peak, on the Mac) */
#else
  FILE *f = fopen("/proc/self/statm", "r");
  long a = 0, b = 0;
  if (f) {
    if (fscanf(f, "%ld %ld", &a, &b) != 2)
      b = 0;
    fclose(f);
  }
  return (int)(b * (sysconf(_SC_PAGESIZE) / 1024) / 1024);
#endif
}
typedef struct Conv {
  unsigned id;
  int ord, flags, state, refs, running;
  volatile int stop, dead;
  char err[160];
  Reader rd;
  SbdSrc *src;
  sbd_info info;
  pthread_mutex_t runMu;
  double t0;
} Conv;
static Conv *conv;
static unsigned convN; /* the current one, under mu */
static void
conv_unref(Conv *c) { /* the last holder frees it (the run in progress, the opening thread, the current slot) */
  pthread_mutex_lock(&mu);
  int last = --c->refs == 0;
  pthread_mutex_unlock(&mu);
  if (!last)
    return;
  if (c->src)
    D->close(c->src);
  net_range_free(c->rd.net);
  for (int k = 0; k < NPAR - 1; k++)
    if (c->rd.more[k])
      net_range_free(c->rd.more[k]);
  free(c->rd.ring);
  pthread_mutex_destroy(&c->runMu);
  free(c);
}
static Conv *conv_get(unsigned id) {
  pthread_mutex_lock(&mu);
  Conv *c = conv && conv->id == id ? conv : NULL;
  if (c)
    c->refs++;
  pthread_mutex_unlock(&mu);
  return c;
}
static void *conv_open(void *a) {
  plat_thread_background(5);
  Conv *c = a;
  char err[160] = "";
  SbdSrc *s = NULL;
  int mb = plat_mem_total_mb(), big = mb >= 1500;
  c->rd.ringSz = mb >= 2000 ? RING_HUGE : big ? RING_BIG : RING;
  c->rd.grow = WANT_MIN;
  c->rd.par = 1;
  net_range_info();
  c->rd.net = net_range_new();
  c->rd.ring = malloc(c->rd.ringSz);
  c->rd.stop = &c->dead;
  if (big) {
    c->rd.par = NPAR;
    for (int k = 0; k < NPAR - 1; k++)
      if (!(c->rd.more[k] = net_range_new()))
        c->rd.par = 1;
  }
  if (!c->rd.net || !c->rd.ring)
    snprintf(err, sizeof err, "out of memory");
  else if (!dts_load())
    snprintf(err, sizeof err, "no converter library");
  else {
    unsigned char b1;
    if (rd_read(&c->rd, 0, &b1, 1) < 1)
      snprintf(err, sizeof err, "the file can't be read"); /* (its first bytes, and its size with them) */
    else
      s = D->open(rd_read, &c->rd, c->rd.size, c->ord, c->flags, 2.0, &c->dead, err, sizeof err);
  }
  pthread_mutex_lock(&mu);
  if (s) {
    c->src = s;
    c->info = *D->info(s);
    c->state = 1;
  } else {
    c->state = -1;
    snprintf(c->err, sizeof c->err, "%s", err[0] ? err : "failed");
  }
  pthread_mutex_unlock(&mu);
  if (s)
    fprintf(stderr, "[dts] path: converted, %s (%s %dx%d, %d %s), %d segments of %.0f s, opened in %.1f s, %d MB\n",
            c->info.path, c->info.vcodec, c->info.width, c->info.height, c->info.inCh, c->info.acodec, c->info.nseg,
            c->info.dur, mono_s() - c->t0, rss_mb());
  else
    fprintf(stderr, "[dts] the converter can't take this file: %s\n", c->err);
  conv_unref(c);
  return NULL;
}
void hls_conv_start(const char *url, int audioOrd, int flags) {
  hls_conv_stop();
  Conv *c = calloc(1, sizeof *c);
  if (!c)
    return;
  snprintf(c->rd.url, sizeof c->rd.url, "%s", url);
  c->rd.size = -1;
  c->running = -100;
  c->ord = audioOrd;
  c->flags = (flags & HC_NOINDEX ? SBD_NOINDEX : 0) | (flags & HC_DV81 ? SBD_DV81 : 0) |
             (flags & HC_COPYAUDIO ? SBD_COPYAUDIO : 0);
  c->refs = 2;
  c->t0 = mono_s();
  pthread_mutex_init(&c->runMu, NULL);
  if (!start()) {
    c->state = -1;
    snprintf(c->err, sizeof c->err, "no local server");
  }
  pthread_mutex_lock(&mu);
  c->id = ++convN;
  conv = c;
  pthread_mutex_unlock(&mu);
  if (c->state < 0) {
    conv_unref(c);
    return;
  }
  pthread_t t;
  if (pthread_create(&t, NULL, conv_open, c)) {
    c->state = -1;
    snprintf(c->err, sizeof c->err, "thread");
    conv_unref(c);
    return;
  }
  pthread_detach(t);
}
int hls_conv_poll(char *url, size_t cap, char *why, size_t whyCap, HlsConvInfo *info) {
  pthread_mutex_lock(&mu);
  Conv *c = conv;
  int st = c ? c->state : -1;
  if (c && st > 0) {
    if (c->info.indexed)
      snprintf(url, cap, "http://127.0.0.1:%d/h/%u/index.m3u8", port, c->id);
    else
      snprintf(url, cap, "http://127.0.0.1:%d/h/%u/all.ts", port, c->id);
    if (info) {
      memset(info, 0, sizeof *info);
      info->indexed = c->info.indexed;
      info->dur = c->info.dur;
      info->outCh = c->info.outCh;
      info->dvIn = c->info.dvIn;
      info->dvOut = c->info.dvOut;
      snprintf(info->vcodec, sizeof info->vcodec, "%s", c->info.vcodec);
      snprintf(info->path, sizeof info->path, "%s", c->info.path);
    }
  }
  if (st < 0 && why)
    snprintf(why, whyCap, "%s", c ? c->err : "none");
  pthread_mutex_unlock(&mu);
  return st;
}
void hls_conv_stop(void) {
  pthread_mutex_lock(&mu);
  Conv *c = conv;
  conv = NULL;
  if (c) {
    c->dead = 1;
    c->stop = 1;
  }
  pthread_mutex_unlock(&mu);
  if (c) {
    fprintf(stderr, "[dts] conversion ended (%d MB)\n", rss_mb());
    conv_unref(c);
  }
}
static int chunk_out(int fd, const unsigned char *p, int n) {
  char h[16];
  int hl = snprintf(h, sizeof h, "%x\r\n", n);
  return !n || (send_all(fd, h, (size_t)hl) && send_all(fd, p, (size_t)n) && send_all(fd, "\r\n", 2));
}
/* Dolby Vision profile 8 sent as HDR10 (the maintainer's choice for converted streams: the HDR10 base layer, no Dolby
   Vision switch on the TV's side). The converter labels the stream in each PMT (a "DOVI" registration and the 0xB0
   configuration in the HEVC entry); those two tags become private ones the TV ignores, lengths kept, the CRC again. The
   packets go out whole (a 188-byte tail is held) */
typedef struct {
  int fd, strip;
  unsigned char carry[188];
  int cl;
} Wr;
static uint32_t crc32_ts(const unsigned char *p, int n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= (uint32_t)*p++ << 24;
    for (int i = 0; i < 8; i++)
      c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1;
  }
  return c;
}
static void pmt_undv(unsigned char *t) {
  if (t[0] != 0x47 || !(t[1] & 0x40) || (((t[1] & 0x1f) << 8) | t[2]) != 0x1000 || (t[3] & 0x30) != 0x10)
    return;
  unsigned char *sec = t + 5 + t[4];
  if (sec + 12 > t + 188 || sec[0] != 0x02)
    return;
  int sl = ((sec[1] & 0x0f) << 8) | sec[2], end = 3 + sl, hit = 0;
  if (sec + end > t + 188 || sl < 13)
    return;
  int pil = ((sec[10] & 0x0f) << 8) | sec[11], at = 12 + pil;
  while (at + 5 <= end - 4) {
    int eil = ((sec[at + 3] & 0x0f) << 8) | sec[at + 4], de = at + 5 + eil;
    if (de > end - 4)
      return;
    if (sec[at] == 0x24)
      for (int i = at + 5; i + 1 < de && i + 2 + sec[i + 1] <= de; i += 2 + sec[i + 1]) {
        if (sec[i] == 0xB0) {
          sec[i] = 0xF0;
          hit = 1;
        } else if (sec[i] == 0x05 && sec[i + 1] >= 4 && !memcmp(sec + i + 2, "DOVI", 4)) {
          sec[i] = 0xF1;
          hit = 1;
        }
      }
    at = de;
  }
  if (hit) {
    uint32_t c = crc32_ts(sec, end - 4);
    sec[end - 4] = (unsigned char)(c >> 24);
    sec[end - 3] = (unsigned char)(c >> 16);
    sec[end - 2] = (unsigned char)(c >> 8);
    sec[end - 1] = (unsigned char)c;
  }
}
static int fd_write(void *ud, const unsigned char *p, int n) { /* one HTTP chunk per write (the muxer's 32 KB) */
  Wr *w = ud;
  if (!w->strip)
    return chunk_out(w->fd, p, n) ? n : -1;
  unsigned char *b = malloc((size_t)n + 188);
  if (!b)
    return -1;
  memcpy(b, w->carry, (size_t)w->cl);
  memcpy(b + w->cl, p, (size_t)n);
  int all = w->cl + n, whole = all - all % 188;
  for (int o = 0; o < whole; o += 188)
    pmt_undv(b + o);
  int ok = chunk_out(w->fd, b, whole);
  w->cl = all - whole;
  memcpy(w->carry, b + whole, (size_t)w->cl);
  free(b);
  return ok ? n : -1;
}
static void conv_serve(int fd, unsigned id, const char *path, int head) {
  Conv *c = conv_get(id);
  int seg = -1;
  double from = 0;
  const char *nm = strchr(path + 3, '/');
  if (!c || c->state <= 0 || !nm) {
    const char *b = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    send_all(fd, b, strlen(b));
    if (c)
      conv_unref(c);
    return;
  }
  nm++;
  if (!strncmp(nm, "index.m3u8", 10)) { /* the keyframe index as a VOD playlist */
    int n = c->info.nseg;
    size_t cap = 256 + (size_t)n * 40;
    char *pl = malloc(cap);
    size_t k = 0;
    double mx = 1;
    for (int i = 0; i < n; i++) {
      double d = D->seg_dur(c->src, i);
      if (d > mx)
        mx = d;
    }
    k += snprintf(
        pl + k, cap - k,
        "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:%d\n#EXT-X-MEDIA-SEQUENCE:0\n#EXT-X-PLAYLIST-TYPE:VOD\n",
        (int)ceil(mx));
    for (int i = 0; i < n && k < cap; i++)
      k += snprintf(pl + k, cap - k, "#EXTINF:%.3f,\n%d.ts\n", D->seg_dur(c->src, i), i);
    if (k < cap)
      k += snprintf(pl + k, cap - k, "#EXT-X-ENDLIST\n");
    char h[200];
    int hl = snprintf(
        h, sizeof h,
        "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        k);
    send_all(fd, h, (size_t)hl);
    if (!head)
      send_all(fd, pl, k);
    free(pl);
    conv_unref(c);
    return;
  }
  if (sscanf(nm, "%d.ts", &seg) != 1) {
    seg = -1;
    const char *t = strstr(nm, "t=");
    from = t ? atof(t + 2) : 0;
    if (strncmp(nm, "all.ts", 6)) {
      conv_unref(c);
      return;
    }
  }
  if (seg >= c->info.nseg || (seg >= 0 && !c->info.indexed)) {
    const char *b = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    send_all(fd, b, strlen(b));
    conv_unref(c);
    return;
  }
  /* the length is not known before the segment is made: sent in chunks, the last one saying it is complete */
  const char *h =
      "HTTP/1.1 200 OK\r\nContent-Type: video/mp2t\r\nCache-Control: no-cache\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
  if (head) {
    send_all(fd, h, strlen(h));
    conv_unref(c);
    return;
  }
  /* the segment after the one being made waits for it (players fetch the next one ahead) and then continues it; any
     other stops the run in progress (a seek, or the same segment asked again) */
  /* (the head goes out at once: a player opening the next segment while still reading this one waits for it, and this
     one's run would wait for that player) */
  if (!send_all(fd, h, strlen(h))) {
    conv_unref(c);
    return;
  }
  pthread_mutex_lock(&mu);
  int follows = seg >= 0 && c->running >= 0 && seg == c->running + 1;
  if (!follows)
    c->stop = 1;
  pthread_mutex_unlock(&mu);
  pthread_mutex_lock(&c->runMu);
  pthread_mutex_lock(&mu); /* (with hls_conv_stop's: a stop after this is seen by the run, one before it ends here) */
  int ended = c->dead;
  c->stop = ended;
  if (!ended)
    c->running = seg;
  pthread_mutex_unlock(&mu);
  if (ended) { /* the conversion was stopped (the film went back to the original stream): no run */
    pthread_mutex_unlock(&c->runMu);
    conv_unref(c);
    return;
  }
  {
    sbd_stats st;
    char err[160] = "";
    c->rd.stop = &c->stop;
    Wr w = { fd, c->info.dvIn == 8 && c->info.dvOut == 8, { 0 }, 0 }; /* (profile 8 in and out: sent as HDR10) */
    int r = D->run(c->src, seg, from, fd_write, &w, &c->stop, &st, err, sizeof err);
    if (r == 0) {
      chunk_out(fd, w.carry, w.cl);
      send_all(fd, "0\r\n\r\n", 5);
    } /* (a run cut short ends without it: the player sees it incomplete) */
    c->rd.stop = &c->dead;
    if (seg < 0)
      fprintf(stderr, "[dts] stream from %.0f s: %s, %.1f MB, cpu %.1f s over %.0f s\n", from,
              r == 0    ? "to the end"
              : r == -2 ? "stopped"
                        : err,
              st.bytes / 1048576.0, st.cpu, st.wall);
    else
      fprintf(
          stderr,
          "[dts] segment %d%s: %.1f-%.1f s, %s, %.0f KB, cpu %.0f ms, wall %.0f ms (reading %.0f), queue %.1f MB, %d MB\n",
          seg, st.fresh ? " (seek)" : "", D->seg_start(c->src, seg),
          D->seg_start(c->src, seg) + D->seg_dur(c->src, seg),
          r == 0    ? "done"
          : r == -2 ? "stopped"
                    : err,
          st.bytes / 1024.0, st.cpu * 1000, st.wall * 1000, st.readWait * 1000, st.peakQueue / 1048576.0, rss_mb());
    if (st.rpuBad || (seg <= 0 && st.rpuOk))
      fprintf(stderr, "[dv] segment %d: %ld RPUs converted, %ld left out, %ld enhancement-layer units dropped\n", seg,
              st.rpuOk, st.rpuBad, st.elDropped);
  }
  pthread_mutex_lock(&mu);
  c->running = -100;
  pthread_mutex_unlock(&mu);
  pthread_mutex_unlock(&c->runMu);
  conv_unref(c);
}
#endif

static void *serve(void *a) {
  plat_thread_background(5);
  int fd = (int)(intptr_t)a;
  char req[8192];
  size_t got = 0;
  while (got < sizeof req - 1) {
    ssize_t k = recv(fd, req + got, sizeof req - 1 - got, 0);
    if (k <= 0)
      break;
    got += (size_t)k;
    req[got] = 0;
    if (strstr(req, "\r\n\r\n"))
      break;
  }
  req[got] = 0;
  char method[8] = "", path[256] = "";
  unsigned id = 0;
#if SB_HAS_DTS
  if (sscanf(req, "%7s %255s", method, path) == 2 && sscanf(path, "/h/%u/", &id) == 1) {
    conv_serve(fd, id, path, !strcmp(method, "HEAD"));
    close(fd);
    return NULL;
  }
#else
  (void)sscanf(req, "%7s %255s", method, path);
#endif
  if (sscanf(path, "/s/%u", &id) == 1) {
    Ent e;
    int found = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < NENT; i++)
      if (ents[i].id == id) {
        e = ents[i];
        found = 1;
      }
    pthread_mutex_unlock(&mu);
    if (found) {
      char hdrs[1024];
      snprintf(hdrs, sizeof hdrs, "%s", e.req);
      const char *rg = strcasestr(req, "\r\nrange:");
      if (rg) {
        rg += 8;
        while (*rg == ' ')
          rg++;
        size_t l = strcspn(rg, "\r\n");
        size_t hl = strlen(hdrs);
        snprintf(hdrs + hl, sizeof hdrs - hl, "Range: %.*s\n", (int)(l < 200 ? l : 200), rg);
      }
      Conn c;
      memset(&c, 0, sizeof c);
      c.fd = fd;
      c.e = &e;
      c.head = !strcmp(method, "HEAD");
      int st = net_pipe_sync(e.url, hdrs, c.head, on_hdr, on_body, &c, 60);
      if (!c.sent) {
        char b[128];
        int k = snprintf(b, sizeof b, "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        send_all(fd, b, (size_t)k);
        fprintf(stderr, "[hproxy] the source failed (HTTP %d)\n", st);
      }
    } else {
      const char *b = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      send_all(fd, b, strlen(b));
    }
  }
  close(fd);
  return NULL;
}
static void *accept_loop(void *a) {
  (void)a;
  plat_thread_background(5);
  for (;;) {
    int fd = accept(lsock, NULL, NULL);
    if (fd < 0)
      continue;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    pthread_t t;
    if (pthread_create(&t, NULL, serve, (void *)(intptr_t)fd))
      close(fd);
    else
      pthread_detach(t);
  }
  return NULL;
}
static int start(void) {
  if (lsock >= 0)
    return 1;
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0)
    return 0;
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0; /* this device only, any free port */
  socklen_t al = sizeof a;
  if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16) || getsockname(s, (struct sockaddr *)&a, &al)) {
    close(s);
    return 0;
  }
  port = ntohs(a.sin_port);
  lsock = s;
  pthread_t t;
  if (pthread_create(&t, NULL, accept_loop, NULL)) {
    close(s);
    lsock = -1;
    return 0;
  }
  pthread_detach(t);
  fprintf(stderr, "[hproxy] on 127.0.0.1:%d\n", port);
  return 1;
}
int hproxy_url(const char *url, const char *req, const char *resp, char *out, size_t cap) {
  if (!start()) {
    snprintf(out, cap, "%s", url);
    return 0;
  }
  pthread_mutex_lock(&mu);
  Ent *e = NULL;
  for (int i = 0; i < NENT; i++)
    if (ents[i].id && !strcmp(ents[i].url, url) && !strcmp(ents[i].req, req ? req : "") &&
        !strcmp(ents[i].resp, resp ? resp : ""))
      e = &ents[i];
  if (!e) {
    e = &ents[entAt];
    entAt = (entAt + 1) % NENT;
    e->id = nextId++;
    snprintf(e->url, sizeof e->url, "%s", url);
    snprintf(e->req, sizeof e->req, "%s", req ? req : "");
    snprintf(e->resp, sizeof e->resp, "%s", resp ? resp : "");
  }
  /* the file's name stays at the end: players and the subtitle reader guess the container from it */
  const char *q = strchr(url, '?'), *sl = url;
  for (const char *p = url; *p && (!q || p < q); p++)
    if (*p == '/')
      sl = p + 1;
  size_t nl = q ? (size_t)(q - sl) : strlen(sl);
  if (nl > 120)
    nl = 0;
  snprintf(out, cap, "http://127.0.0.1:%d/s/%u/%.*s", port, e->id, (int)nl, sl);
  pthread_mutex_unlock(&mu);
  return 1;
}
