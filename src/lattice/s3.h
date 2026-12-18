#define _GNU_SOURCE
#include <curl/curl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

typedef struct {
  char url[640];
  long long lo, hi;
  unsigned char *p;
  size_t n, cap;
  long code;
  int wait;
} rd;

static long long nreq, nbyte;

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static size_t s3wr(char *d, size_t s, size_t n, void *u) {
  rd *r = u;
  n *= s;
  if (r->n + n + 1 > r->cap) r->p = realloc(r->p, r->cap = 2 * (r->n + n) + 1);
  memcpy(r->p + r->n, d, n);
  r->p[r->n += n] = 0;
  return n;
}

static size_t s3hd(char *d, size_t s, size_t n, void *u) {
  if (!strncasecmp(d, "x-ratelimit-reset:", 18))
    ((rd *)u)->wait = atoi(d + 18);
  return s * n;
}

static int s3ok(rd *r) { return r->code == 200 || r->code == 206; }

static void s3get(rd *q, int n) {
  static CURLM *m;
  static char cred[512], sig[64];
  static double next, gap;
  if (!m) {
    const char *id = getenv("AWS_ACCESS_KEY_ID"), *rate = getenv("RATE"),
               *key = getenv("AWS_SECRET_ACCESS_KEY"),
               *reg = getenv("AWS_REGION");
    m = curl_multi_init();
    curl_multi_setopt(m, CURLMOPT_MAX_HOST_CONNECTIONS, 8L);
    snprintf(sig, 64, "aws:amz:%s:s3", reg ? reg : "us-east-1");
    if (id && key) snprintf(cred, 512, "%s:%s", id, key);
    gap = 60 / (rate ? atof(rate) : 900);
  }
  for (int t = 0, f = 0, left = 1, wait = 0; left && f < 3 && t < 20; t++) {
    if (t) sleep(wait ? MIN(wait, 60) : ++f);
    for (rd *r = q; r < q + n; r++) {
      const char *e = getenv("AWS_S3_ENDPOINT");
      char u[1024], range[64];
      int s3 = !strncmp(r->url, "s3://", 5);
      if (s3ok(r) || (r->code >= 400 && r->code < 500 && r->code != 429))
        continue;
      CURL *c = curl_easy_init();
      if (s3)
        snprintf(u, 1024, "https://%s/%s",
                 e ? e : "eodata.dataspace.copernicus.eu", r->url + 5);
      else snprintf(u, 1024, "%s", r->url);
      snprintf(range, 64, r->hi > 0 ? "%lld-%lld" : "%lld-", r->lo,
               r->hi - 1);
      curl_easy_setopt(c, CURLOPT_URL, u);
      if (s3 && *cred)
        curl_easy_setopt(c, CURLOPT_AWS_SIGV4, sig),
        curl_easy_setopt(c, CURLOPT_USERPWD, cred);
      if (r->lo || r->hi > 0) curl_easy_setopt(c, CURLOPT_RANGE, range);
      curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, s3wr);
      curl_easy_setopt(c, CURLOPT_WRITEDATA, r);
      curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, s3hd);
      curl_easy_setopt(c, CURLOPT_HEADERDATA, r);
      curl_easy_setopt(c, CURLOPT_PRIVATE, r);
      curl_easy_setopt(c, CURLOPT_CAPATH, "/etc/ssl/certs");
      curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
      curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
      curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
      curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
      r->n = r->wait = 0;
      next = MAX(next, now()) + gap;
      for (int k; now() < next - gap; curl_multi_poll(m, 0, 0, 5, 0))
        curl_multi_perform(m, &k);
      curl_multi_add_handle(m, c);
    }
    for (int k = 1; k;)
      if (!curl_multi_perform(m, &k) && k) curl_multi_poll(m, 0, 0, 1000, 0);
    CURLMsg *g;
    for (left = wait = 0; (g = curl_multi_info_read(m, &(int){0}));) {
      rd *r;
      curl_easy_getinfo(g->easy_handle, CURLINFO_PRIVATE, (char **)&r);
      curl_easy_getinfo(g->easy_handle, CURLINFO_RESPONSE_CODE, &r->code);
      if (g->data.result) r->code = 0;
      if (s3ok(r) && r->hi > 0 && r->code == 206 &&
          (long long)r->n < r->hi - r->lo && r->lo + (long long)r->n < 4096)
        r->code = 0;
      nreq++, nbyte += r->n;
      left += !s3ok(r) && (r->code < 400 || r->code >= 500 || r->code == 429);
      if (r->code == 429) wait = MAX(wait, r->wait);
      curl_multi_remove_handle(m, g->easy_handle);
      curl_easy_cleanup(g->easy_handle);
    }
  }
}

static inline uint32_t u16(uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t u32(uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

#include "utm.h"
