#define _POSIX_C_SOURCE 200809
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "net.h"
#include "str.h"

#define MAX_RESP  (1UL << 18) /* max response size, 256 KiB */

/* --- TLS (same pattern as cwttr) -------------------------------------- */

/* Resolve host:port with a timeout; returns 0 on success, -1 on failure. */
static int resolve_host(const char *host, const char *port, struct addrinfo **res, int timeout_s);

/*
 * Connect with a timeout, so an unresponsive server cannot hang the
 * program. Returns 0 on success, -1 on failure or timeout.
 */
static int connect_with_timeout(int fd, const struct sockaddr *addr, socklen_t addrlen, int timeout_s)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
        return -1;
    int rc = connect(fd, addr, addrlen);
    if (rc == 0) {
        fcntl(fd, F_SETFL, flags);
        return 0;
    }
    if (rc == -1 && errno == EINPROGRESS) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        int pr = poll(&pfd, 1, timeout_s * 1000);
        fcntl(fd, F_SETFL, flags);
        if (pr == 1) {
            int so_error = 0;
            socklen_t len = sizeof so_error;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0)
                return -1;
            return so_error == 0 ? 0 : -1;
        }
        return -1;
    }
    return -1;
}

/*
 * Lazily created and kept for the lifetime of the process (single-threaded
 * main path), so it is not recreated on every fetch.
 */
static SSL_CTX *ssl_ctx = NULL;

static int tls_connect(const char *host, const char *port,
                       SSL **ssl, int *fd_out, int timeout_s)
{
    if (!ssl_ctx) {
        ssl_ctx = SSL_CTX_new(TLS_client_method());
        if (!ssl_ctx)
            return -1;
        SSL_CTX_set_default_verify_paths(ssl_ctx);
        SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER, NULL);
    }

    SSL *s = SSL_new(ssl_ctx);
    if (!s)
        return -1;

    struct addrinfo *res = NULL;
    if (resolve_host(host, port, &res, timeout_s) != 0) {
        SSL_free(s);
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;
        if (connect_with_timeout(fd, ai->ai_addr, ai->ai_addrlen, timeout_s) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        SSL_free(s);
        return -1;
    }

    struct timeval tv = {timeout_s, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    SSL_set_fd(s, fd);
    SSL_set_tlsext_host_name(s, host);
    /* Verify the certificate against the hostname; without this any cert
     * trusted by the system CA store would pass the handshake. */
    X509_VERIFY_PARAM *param = SSL_get0_param(s);
    if (!param || X509_VERIFY_PARAM_set1_host(param, host, 0) != 1) {
        close(fd);
        SSL_free(s);
        return -1;
    }
    X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (SSL_connect(s) != 1) {
        close(fd);
        SSL_free(s);
        return -1;
    }

    *ssl = s;
    *fd_out = fd;
    return 0;
}

/* Decode a "Transfer-Encoding: chunked" body in place; returns the new
 * length, or -1 on malformed framing. */
size_t dechunk(char *buf, size_t len)
{
    size_t src = 0, dst = 0;
    for (;;) {
        /* Chunk size: up to 8 hex digits followed by CRLF. */
        unsigned long size = 0;
        size_t n = 0;
        while (n < 8 && src + n < len) {
            int h = hexval(buf[src + n]);
            if (h < 0)
                break;
            size = size * 16 + (unsigned long)h;
            n++;
        }
        if (n == 0 || src + n + 1 >= len || buf[src + n] != '\r' ||
            buf[src + n + 1] != '\n')
            return -1;
        src += n + 2;
        if (size > len - src)
            return -1;
        /* memmove: the source and destination overlap (dst < src). */
        memmove(buf + dst, buf + src, size);
        dst += size;
        src += size;
        if (src + 1 >= len || buf[src] != '\r' || buf[src + 1] != '\n')
            return -1;
        src += 2;
        if (size == 0)
            break;
    }
    buf[dst] = 0;
    return dst;
}

/* Return 1 if the header section of resp (resp..sep) declares
 * "Transfer-Encoding: chunked". */
int headers_chunked(const char *resp, const char *sep)
{
    const char *p = resp;
    while (p < sep) {
        /* +2 so the CRLF terminating the last header line (at sep) is found */
        const char *eol = memchr(p, '\r', (size_t)(sep - p) + 2);
        if (!eol)
            break;
        size_t len = (size_t)(eol - p);
        if (len > 18 && strncasecmp(p, "transfer-encoding:", 18) == 0) {
            const char *v = p + 18;
            while (v < eol && (*v == ' ' || *v == '\t'))
                v++;
            if ((size_t)(eol - v) == 7 && strncasecmp(v, "chunked", 7) == 0)
                return 1;
        }
        p = eol + 2;
    }
    return 0;
}

/* Close the TLS connection; the response buffer, if any, is owned by the
 * caller. */
static void close_conn(SSL *ssl, int fd)
{
    SSL_shutdown(ssl);
    SSL_free(ssl);
    close(fd);
}

/* Free the response buffer and close the TLS connection. */
static void free_response(SSL *ssl, int fd, char *resp)
{
    free(resp);
    close_conn(ssl, fd);
}

/*
 * Perform a GET over TLS, returning the response body (NUL-terminated,
 * malloc'd) in *body. Returns 0 on HTTP 200, -1 on connection failure,
 * -2 on non-200 status. If status is not NULL, it is set to the HTTP
 * status code on a non-200 response (0 if it could not be parsed).
 */
int fetch_json(const char *host, const char *port, const char *path,
               char **body, int *status, int timeout_s)
{
    /* Reset the status so a failed attempt never leaks a stale code into
     * the caller's retry logic. */
    if (status)
        *status = 0;

    SSL *ssl;
    int fd;
    if (tls_connect(host, port, &ssl, &fd, timeout_s) != 0)
        return -1;

    char req[1024];
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "User-Agent: owmbar/1.0\r\n"
                     "Accept: application/json\r\n"
                     "Connection: close\r\n\r\n",
                     path, host);

    /* Start with a small buffer and grow it as needed, up to MAX_RESP. */
    size_t cap = 4096;
    char *resp = malloc(cap);
    if (!resp) {
        free_response(ssl, fd, resp);
        return -1;
    }
    int ok = n > 0 && (size_t)n < sizeof req && SSL_write(ssl, req, n) == n;
    if (ok) {
        size_t len = 0;
        ssize_t r;
        while (len < MAX_RESP) {
            if (len == cap) {
                size_t ncap = cap * 2;
                if (ncap > MAX_RESP)
                    ncap = MAX_RESP;
                char *nb = realloc(resp, ncap);
                if (!nb) {
                    free_response(ssl, fd, resp);
                    return -1;
                }
                resp = nb;
                cap = ncap;
            }
            r = SSL_read(ssl, resp + len, (int)(cap - len));
            if (r <= 0)
                break;
            len += (size_t)r;
        }
        if (len == MAX_RESP || r < 0) {
            /* The response was truncated: either the buffer filled up or the
             * connection dropped mid-response. Treat it as a failure instead
             * of parsing a partial body, which could otherwise be returned
             * as success. */
            free_response(ssl, fd, resp);
            return -1;
        }
        resp[len] = 0;
    }
    close_conn(ssl, fd);

    /* Parse the status line generically so HTTP/1.0 and HTTP/1.1 responses
     * are both recognized. */
    int code = 0;
    if (ok && sscanf(resp, "HTTP/%*d.%*d %d", &code) == 1) {
        if (code == 200) {
            const char *b = strstr(resp, "\r\n\r\n");
            if (b) {
                int chunked = headers_chunked(resp, b);
                /* Reuse the response buffer for the body instead of copying
                 * it a second time. */
                size_t blen = strlen(b + 4);
                memmove(resp, b + 4, blen + 1);
                if (chunked && dechunk(resp, strlen(resp)) == (size_t)-1) {
                    /* The server declared chunked encoding but the body is
                     * not valid chunk framing. *body stays NULL. */
                    free(resp);
                    return -1;
                }
                *body = resp;
                return 0;
            }
        } else if (status) {
            /* Record the status code on every non-200 response so retries
             * don't act on a stale code from a previous attempt. */
            *status = code;
        }
    }
    free(resp);
    return ok ? -2 : -1;
}
/* File-scope storage for DNS results: the detached resolver thread writes
 * only here, so a late result can never touch the caller's stack frame.
 * Protected by dns_mu; the thread may outlive a timed-out lookup. */
static pthread_mutex_t dns_mu = PTHREAD_MUTEX_INITIALIZER;
static int dns_gen = 0; /* generation of the in-flight lookup */
static struct addrinfo *dns_res = NULL;
static int dns_rc = 2; /* 2 = pending, 0 = resolved, -1 = failed */

struct dns_args {
    const char *host;
    const char *port;
    int gen; /* generation of this lookup */
};

/* Detached resolver thread: runs getaddrinfo and writes the result only to
 * file-scope storage, so a late result can never touch the caller's stack. */
static void *dns_resolve_thread(void *arg)
{
    struct dns_args *a = arg;
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(a->host, a->port, &hints, &res) == 0) {
        pthread_mutex_lock(&dns_mu);
        if (a->gen == dns_gen) {
            /* Store in file-scope storage first, then signal completion. */
            dns_res = res;
            dns_rc = 0;
        } else {
            /* A newer lookup has started: discard this stale result. */
            freeaddrinfo(res);
        }
        pthread_mutex_unlock(&dns_mu);
    } else {
        pthread_mutex_lock(&dns_mu);
        if (a->gen == dns_gen)
            dns_rc = -1; /* -1 = failed, 0 = resolved */
        pthread_mutex_unlock(&dns_mu);
    }
    free(a);
    return NULL;
}

/*
 * Resolve host:port with a timeout, so an unresponsive DNS server cannot
 * hang the program. Resolution runs in a detached thread; on success the
 * result is handed to the caller, which must freeaddrinfo() it. Returns 0
 * on success, -1 on failure or timeout.
 */
static int resolve_host(const char *host, const char *port, struct addrinfo **res, int timeout_s)
{
    /* Per-lookup argument, owned by the resolver thread (freed when it
     * exits), so a thread that outlives a timeout can never read a buffer
     * the main thread rewrites for the next lookup. */
    struct dns_args *a = malloc(sizeof *a);
    if (!a)
        return -1;
    pthread_mutex_lock(&dns_mu);
    freeaddrinfo(dns_res); /* free result leaked by a timed-out lookup */
    dns_res = NULL;
    a->host = host;
    a->port = port;
    a->gen = ++dns_gen;
    dns_rc = 2; /* 2 = pending, 0 = resolved, -1 = failed */
    pthread_mutex_unlock(&dns_mu);
    pthread_t t;
    if (pthread_create(&t, NULL, dns_resolve_thread, a) != 0) {
        free(a);
        return -1;
    }
    pthread_detach(t);
    struct timespec ts = {0, 100 * 1000000}; /* 100 ms */
    for (int i = 0; i < timeout_s * 10; i++) {
        nanosleep(&ts, &ts);
        pthread_mutex_lock(&dns_mu);
        if (dns_rc == 0) {
            *res = dns_res;
            dns_res = NULL; /* ownership transfers to the caller */
            pthread_mutex_unlock(&dns_mu);
            return 0;
        }
        if (dns_rc == -1) {
            pthread_mutex_unlock(&dns_mu);
            return -1;
        }
        pthread_mutex_unlock(&dns_mu);
    }
    return -1; /* timed out */
}
/* Build an API query path for the given location and units; returns 0 on
 * success, -1 if the query does not fit in the buffer. */
int build_query(const char *path, const char *lat, const char *lon,
                        const char *api_key, int fahrenheit, const char *lang,
                        char *out, size_t outsz)
{
    if (snprintf(out, outsz, "%s?lat=%s&lon=%s&appid=%s&units=%s",
                 path, lat, lon, api_key, fahrenheit ? "imperial" : "metric")
        >= (int)outsz)
        return -1;
    if (lang[0]) {
        if (snprintf(out + strlen(out), outsz - strlen(out), "&lang=%s", lang)
                >= (int)(outsz - strlen(out)))
            return -1;
    }
    return 0;
}
