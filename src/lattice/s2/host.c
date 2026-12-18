// s2cube's host: byte-range reads over curl, made a round at a time, and a
// job's memory. burnoff's (burnoff.h, burnoff.c), without duckdb
#define _GNU_SOURCE
#include <curl/curl.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

// bytes, in the job's memory (mem), the file's size when the answer gave
// it, and the seconds a 429 asked us to wait
typedef struct {
  unsigned char *p;
  size_t n, cap;
  long long size;
  int wait;
} buf;

// a read of [lo, hi) of url (hi -1: to the end, -2: the file's size alone)
// that a stage lacks. the host makes it and check()s each answer; the
// stage, run again, finds it with got(). [wl, wh) is the range wanted, of
// which reads in hand held the rest: the read is made whole by fill().
// sc: scanned for SOT markers
typedef struct {
  char *url;
  long long lo, hi, wl, wh;
  buf b;
  const char *e;
  int ok, tries, wait, sc;
} rd;

typedef struct {
  rd *rq;
  int nr, rcap;
  long long gap;
  struct connection *connection;
} job;

#include "mem.c"

void append(buf *b, const void *p, size_t n) {
  if (b->n + n > b->cap)
    b->p = remem(b->p, b->cap = 2 * (b->n + n));
  memcpy(b->p + b->n, p, n);
  b->n += n;
}

static size_t wr(char *d, size_t s, size_t n, void *u) {
  append(u, d, s * n);
  return s * n;
}

void drop(buf *b) { unmem(b->p), *b = (buf){0}; }

static size_t hd(char *d, size_t s, size_t n, void *u) {
  buf *b = u;
  char *slash = memchr(d, '/', s * n);
  if (!strncasecmp(d, "content-range:", 14) && slash)
    b->size = atoll(slash + 1);
  if (!strncasecmp(d, "x-ratelimit-reset:", 18)) b->wait = atoi(d + 18);
  if (!strncasecmp(d, "retry-after:", 12)) b->wait = atoi(d + 12);
  return s * n;
}

// the http url of an s3:// or other url
static void href(const char *url, char *u) {
  const char *s3 = getenv("AWS_S3_ENDPOINT");
  if (strncmp(url, "s3://", 5)) snprintf(u, 4096, "%s", url);
  else snprintf(u, 4096, "https://%s/%s",
                s3 ? s3 : "eodata.dataspace.copernicus.eu", url + 5);
}

// a range past the end is PAST, which eodata answers with a 404 rather than
// a 416; a stage that lacks a read gives LACK, one that is done early FIN
const char PAST[] = "range past the end of the file", LACK[] = "",
                  FIN[] = "";

// one answer to r, its body in r->b, e a failure to connect: done, an
// error, or r->wait seconds before it is made again. transient failures
// (network errors, 429, 5xx) retry: a 429 after the wait it names, as
// eodata allows 5000 requests a minute for each key, and the rest with a
// backoff, as cdse sheds load with 503s
static void check(rd *r, int e, long code) {
  buf *b = &r->b;
  // a body short of its range retries as a 5xx does
  if (!e && code == 206 && b->size > 0 &&
      r->lo + (long long)b->n < (r->hi < 0 ? b->size : MIN(r->hi, b->size)))
    code = 500;
  if (!e && (code == 416 || (code == 404 && r->lo))) r->e = PAST;
  else if (!e && code < 400) {
    if (code == 200 && r->hi > -2) r->lo = 0, r->hi = -1;   // range ignored
    if (b->size < 0 && r->hi == -1) b->size = r->lo + b->n;
    r->ok = 1;
  } else if (!e && code != 429 && code < 500) r->e = "http error";
  else if (++r->tries == 8) r->e = "fetch failed after retries";
  else r->wait = code == 429 && b->wait > 0 ? MIN(b->wait, 60)
                                            : 1 << MIN(r->tries - 1, 5);
}

// the read in hand that holds [lo, hi) of url
rd *got(job *j, const char *url, long long lo, long long hi) {
  for (rd *r = j->rq; r < j->rq + j->nr; r++)
    if (r->ok && r->lo <= lo &&
        (hi < 0 ? r->hi == hi : hi <= r->lo + (long long)r->b.n) &&
        !strcmp(r->url, url))
      return r;
  return NULL;
}

// r made whole: [wl, wh) from its answer and the reads in hand before it
static void fill(job *j, rd *r) {
  unsigned char *p = mem(r->wh - r->wl);
  long long size = r->b.size;
  for (rd *q = j->rq; q <= r; q++) {
    long long a = MAX(q->lo, r->wl), b = MIN(q->lo + (long long)q->b.n, r->wh);
    if (q->ok && b > a && !strcmp(q->url, r->url))
      memcpy(p + a - r->wl, q->b.p + a - q->lo, b - a),
      size = MAX(size, q->b.size);
  }
  unmem(r->b.p), r->b = (buf){p, r->wh - r->wl, r->wh - r->wl, size, 0};
  r->lo = r->wl, r->hi = r->wh;
}

rd *add(job *j, const char *url, long long lo, long long hi) {
  if (j->nr == j->rcap)
    j->rq = remem(j->rq, (j->rcap = 2 * j->rcap + 16) * sizeof *j->rq);
  rd *r = &j->rq[j->nr++];
  *r = (rd){.url = strcpy(mem(strlen(url) + 1), url), .lo = lo, .hi = hi,
            .wl = lo, .wh = hi, .b.size = -1};
  return r;
}

// a read to make: LACK, or what became of the same read made already. its
// ends that reads in hand hold are not read again, and one they hold
// whole is not made
const char *want(job *j, const char *url, long long lo,
                        long long hi) {
  for (rd *r = j->rq; r < j->rq + j->nr; r++)
    if (r->wl == lo && r->wh == hi && !strcmp(r->url, url))
      return r->e ? r->e : r->ok ? "tile-part not found" : LACK;
  rd *r = add(j, url, lo, hi);
  for (int c = hi > 0; c && r->lo < r->hi;) {
    c = 0;
    for (rd *q = j->rq; q < r; q++) {
      long long e = q->lo + (long long)q->b.n;
      if (!q->ok || strcmp(q->url, url)) continue;
      if (q->lo <= r->lo && r->lo < e) r->lo = e, c = 1;
      if (q->lo < r->hi && r->hi <= e) r->hi = q->lo, c = 1;
    }
  }
  if (hi > 0 && r->lo >= r->hi) r->ok = 1, fill(j, r);
  return LACK;
}

static int cmp(const void *a, const void *b) {
  return (*(long long *)a > *(long long *)b) -
         (*(long long *)a < *(long long *)b);
}

// ranges q[0..n) (lo, hi pairs) as runs: in order, joined where the gap is
// at most g, then the closest joined until at most m are left (m 0: any)
int merge(long long *q, int n, long long g, int m) {
  int c = 0;
  qsort(q, n, 16, cmp);
  for (int i = 0; i < n; i++)
    if (c && q[2 * i] - q[2 * c - 1] <= g)
      q[2 * c - 1] = MAX(q[2 * c - 1], q[2 * i + 1]);
    else q[2 * c] = q[2 * i], q[2 * c + 1] = q[2 * i + 1], c++;
  for (; m && c > m; c--) {
    int b = 0;
    for (int i = 1; i < c - 1; i++)
      if (q[2 * i + 2] - q[2 * i + 1] < q[2 * b + 2] - q[2 * b + 1]) b = i;
    q[2 * b + 1] = q[2 * b + 3];
    memmove(q + 2 * b + 2, q + 2 * b + 4, (c - b - 2) * 16);
  }
  return c;
}

// a worker's connections: a handle that holds the key and options, which
// each read's is copied from, and a multi handle over which a stage's
// reads go at once and which keeps their connections
typedef struct connection { CURL *c; CURLM *m; char *cred, sig[64]; } ctx;

static long long nreq, nbyte;

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static void pace(CURLM *m) {
  static pthread_mutex_t k = PTHREAD_MUTEX_INITIALIZER;
  static double next;
  const char *s = getenv("RATE");
  pthread_mutex_lock(&k);
  double t = next = MAX(next, now()) + 60 / (s ? atof(s) : 900);
  pthread_mutex_unlock(&k);
  for (int n; now() < t; curl_multi_poll(m, NULL, 0, 5, NULL))
    curl_multi_perform(m, &n);
}

// the reads of q[0..n) neither ok nor failed, made at once, after the
// longest wait one was asked for
static void fetch(ctx *x, rd *q, int n) {
  int wait = 0, left;
  char u[4096], range[48];
  CURLMsg *g;
  for (rd *r = q; r < q + n; r++)
    if (r->url && !r->ok && !r->e) wait = MAX(wait, r->wait);
  if (wait) sleep(wait);
  for (rd *r = q; r < q + n; r++) {
    if (!r->url || r->ok || r->e) continue;
    CURL *c = curl_easy_duphandle(x->c);
    href(r->url, u);
    snprintf(range, sizeof range, r->hi < 0 ? "%lld-" : "%lld-%lld", r->lo,
             r->hi - 1);
    curl_easy_setopt(c, CURLOPT_URL, u);
    if (x->cred && !strncmp(r->url, "s3://", 5))   // eodata's reads alone
      curl_easy_setopt(c, CURLOPT_AWS_SIGV4, x->sig),
      curl_easy_setopt(c, CURLOPT_USERPWD, x->cred);
    curl_easy_setopt(c, CURLOPT_RANGE, r->hi > -2 && (r->lo || r->hi >= 0)
                                       ? range : NULL);
    curl_easy_setopt(c, CURLOPT_NOBODY, (long)(r->hi == -2));
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &r->b);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &r->b);
    curl_easy_setopt(c, CURLOPT_PRIVATE, r);
    if (!r->b.p && r->hi > r->lo) r->b.p = mem(r->b.cap = r->hi - r->lo);
    r->b.n = 0, r->b.size = -1, r->b.wait = 0;
    if (!strncmp(r->url, "s3://", 5)) pace(x->m);
    curl_multi_add_handle(x->m, c);
  }
  for (int k = 1; k;)
    if (!curl_multi_perform(x->m, &k) && k)
      curl_multi_poll(x->m, NULL, 0, 1000, NULL);
  while ((g = curl_multi_info_read(x->m, &left))) {
    rd *r;
    long code = 0;
    curl_off_t len = -1;
    CURLcode e = g->data.result;
    curl_easy_getinfo(g->easy_handle, CURLINFO_PRIVATE, (char **)&r);
    curl_easy_getinfo(g->easy_handle, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(g->easy_handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T,
                      &len);
    if (r->hi == -2) r->b.size = len;
    __atomic_add_fetch(&nreq, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&nbyte, r->b.n, __ATOMIC_RELAXED);
    if (e == CURLE_FILE_COULDNT_READ_FILE || e == CURLE_URL_MALFORMAT ||
        e == CURLE_UNSUPPORTED_PROTOCOL || e == CURLE_LOGIN_DENIED)
      r->e = curl_easy_strerror(e);
    else check(r, e != CURLE_OK, code);
    curl_multi_remove_handle(x->m, g->easy_handle);
    curl_easy_cleanup(g->easy_handle);
  }
}

// a worker's connections, with eodata's key when one is in the environment
static void open_(ctx *x) {
  const char *id = getenv("AWS_ACCESS_KEY_ID"),
             *secret = getenv("AWS_SECRET_ACCESS_KEY"),
             *region = getenv("AWS_REGION");
  *x = (ctx){curl_easy_init(), curl_multi_init(), NULL, ""};
  curl_easy_setopt(x->c, CURLOPT_WRITEFUNCTION, wr);
  curl_easy_setopt(x->c, CURLOPT_HEADERFUNCTION, hd);
  curl_multi_setopt(x->m, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
  snprintf(x->sig, sizeof x->sig, "aws:amz:%s:s3",
           region ? region : "us-east-1");
  if (id && secret && asprintf(&x->cred, "%s:%s", id, secret) < 0)
    x->cred = NULL;
  // openssl 3 parses a whole CA bundle per connection, ~30 ms of a core;
  // debian's hashed directory is read lazily, one certificate per chain
  if (!access("/etc/ssl/certs/ca-certificates.crt", R_OK))
    curl_easy_setopt(x->c, CURLOPT_CAINFO, NULL),
    curl_easy_setopt(x->c, CURLOPT_CAPATH, "/etc/ssl/certs");
  curl_easy_setopt(x->c, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(x->c, CURLOPT_LOW_SPEED_LIMIT, 1024L);   // a stalled
  curl_easy_setopt(x->c, CURLOPT_LOW_SPEED_TIME, 30L);      // read retries
}

// Complete one round, then assemble ranges from the bytes already in hand.
void read_round(job *j) {
  fetch(j->connection, j->rq, j->nr);
  for (rd *r = j->rq; r < j->rq + j->nr; r++)
    if (r->ok && r->hi >= 0 && (r->lo != r->wl || r->hi != r->wh)) fill(j, r);
}

