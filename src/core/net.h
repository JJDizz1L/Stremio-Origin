/* HTTP for the app: requests run on worker threads (libcurl), answers are handed back on the
   main thread from net_pump(), so screens never touch a lock. On the TV libcurl is the system
   one, opened at run time (it keeps the binary free of a hard dependency on one soname). */
#ifndef SB_NET_H
#define SB_NET_H
#include <stddef.h>

/* status: HTTP status (200..), 0 = network failure, -1 = cancelled. body is NUL-terminated for
   convenience (len excludes the NUL) and is freed after the callback returns. */
typedef void (*NetCb)(int status, const unsigned char *body, size_t len, void *ud);

int net_init(const char *caBundlePath); /* caBundlePath may be NULL */
unsigned net_get(const char *url, NetCb cb, void *ud);
/* a file's size from one 1-byte range request (body = the byte count as text, status 0 when unknown); the body is never
 * read */
unsigned net_file(const char *path, NetCb cb,
                  void *ud); /* a local file read (and JSON parsed) off the drawing thread: 200 or 404 */
unsigned net_size(const char *url, NetCb cb, void *ud);
/* a link's final address: its redirects followed with a 1-byte request (a debrid link is made on its first request:
   asked ahead, the player then gets an address that answers at once); body = that address, status = its answer */
unsigned net_resolve(const char *url, NetCb cb, void *ud); /* (on the previews' lane) */
/* a GET on the previews' lane: workers of their own, so a card's preview never holds up a title page */
unsigned net_post_bg(const char *url, const char *body, const char *contentType, const char *headers, int timeoutMs,
                     NetCb cb, void *ud); /* (a POST on the previews' lane) */
unsigned net_get_bg(const char *url, int timeoutMs, NetCb cb, void *ud);
unsigned net_get_hdr(const char *url, const char *extraHeader, NetCb cb, void *ud); /* several: one per line */
unsigned net_post_json(const char *url, const char *json, NetCb cb, void *ud);
/* a POST with its own headers: one "Name: value" per line ("\n" between them); a User-Agent among them
   replaces the app's. contentType NULL or "" sends none of ours. net_post_hdr_t: a timeout other than 20 s */
unsigned net_post_hdr_t(const char *url, const char *body, const char *contentType, const char *headers, int timeoutMs,
                        NetCb cb, void *ud);
/* a POST / PUT of raw bytes (safe from any thread); headers: one "Name: value" per line, or NULL */
unsigned net_send(const char *method, const char *url, const char *headers, const void *body, size_t len, int timeoutMs,
                  NetCb cb, void *ud);
/* a GET allowed to take longer (or shorter) than the usual 20 s, e.g. stream addons that resolve debrid links */
unsigned net_get_timeout(const char *url, int timeoutMs, NetCb cb, void *ud);
void net_cancel(unsigned id);
void net_cancel_queued(unsigned id); /* only if it has not started: a running one finishes (its connection stays) */
void net_pump(void); /* delivers finished requests; call once per frame */
/* inside a callback: the JSON body, already parsed on the network worker (else parsed now); the caller owns the tree */
struct cJSON *net_json(const unsigned char *body);
void net_json_free(struct cJSON *j); /* a parsed answer freed off the drawing thread */
int net_pending(void);
/* TMDB through an ISP block (net.c, "ISP blocks"): 0 nothing seen, 1 this network's DNS answer for a TMDB host did not
   connect and a DNS-over-HTTPS answer is used, 2 a TMDB host does not answer at all for now (skipped for 5 minutes) */
int net_host_blocked(void);
/* synchronous fetch for worker threads of other modules (images); returns malloc'd body or NULL */
unsigned char *net_fetch_sync(const char *url, size_t *len, int *status, int timeoutMs);
void net_keep_this_thread(void); /* this worker's net_fetch_sync calls reuse their connections */
/* the same with one extra request header ("Authorization: Bearer ..."), NULL for none */
unsigned char *net_fetch_sync_hdr(const char *url, const char *extraHeader, size_t *len, int *status, int timeoutMs);

/* A GET read as it arrives, for worker threads (it blocks): sink gets each piece, and (p NULL, n 0) now and then
   while nothing comes; returning 0 stops the download. Returns the HTTP status of a finished download, 0 when it
   failed, -1 when the sink stopped it. */
typedef int (*NetSink)(const unsigned char *p, size_t n, void *ud);
int net_stream_sync(const char *url, int timeoutMs, NetSink sink, void *ud);

/* A GET (head: a HEAD) passed on as it arrives, with extra request headers (one "Name: value" per line): hs gets each
   header line of every hop (a status line starts a hop), sink the body as for net_stream_sync; it gives up after
   stallSec seconds without a byte. Worker threads only. The HTTP status, 0 when it failed, -1 when the sink stopped it
 */
typedef void (*NetHdrSink)(const char *line, void *ud);
int net_pipe_sync(const char *url, const char *headers, int head, NetHdrSink hs, NetSink sink, void *ud, int stallSec);

/* Ranged reads on one kept-alive connection (worker threads only: it blocks). net_range_get reads
   [start, start+len) into *out (malloc'd, *got bytes; a short read returns what came) and the file's
   total size (-1 unknown). Returns NR_OK or why it failed. */
enum { NR_OK = 0, NR_NORANGE, NR_HTTP, NR_BUSY, NR_TIMEOUT, NR_NET, NR_MOVED };
typedef struct NetRange NetRange;
NetRange *net_range_new(void);
int net_range_get(NetRange *r, const char *url, long long start, long len, unsigned char **out, long *got,
                  long long *total, int *httpStatus, int timeoutMs);
void net_range_free(NetRange *r);
/* Redirects are followed by default. Off (a link already resolved): a 3xx returns NR_MOVED, its Location in
   net_range_location. net_range_url: the address the last good read came from, redirects followed. net_range_why:
   the last failure in curl's words (hosts only). net_range_conns: connections opened over the handle's reads.
   net_range_info: once, the libcurl and receive buffer in use, to the log. */
void net_range_follow(NetRange *r, int on);
const char *net_range_url(NetRange *r);
const char *net_range_location(NetRange *r);
const char *net_range_why(NetRange *r);
long net_range_conns(NetRange *r);
void net_range_info(void);
#endif
