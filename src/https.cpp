#include "https.h"

#include <nsysnet/_netdb.h>
#include <nsysnet/_socket.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

struct Conn {
    int sock;
    KeepGoing keep;
};

static bool wait_sock(const Conn &c, bool rd, int ms) {
    for (int t = 0; t < ms && c.keep(); t += 250) {
        nsysnet_fd_set fs;
        struct nsysnet_timeval tv = {0, 250000};
        NSYSNET_FD_ZERO(&fs);
        NSYSNET_FD_SET(c.sock, &fs);
        int r = rd ? RPLWRAP(select)(c.sock + 1, &fs, nullptr, nullptr, &tv) : RPLWRAP(select)(c.sock + 1, nullptr, &fs, nullptr, &tv);
        if (r > 0) return true;
        if (r < 0) return false;
    }
    return false;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    Conn &c = *(Conn *) ctx;
    if (!wait_sock(c, false, 10000)) return MBEDTLS_ERR_NET_SEND_FAILED;
    int r = RPLWRAP(send)(c.sock, buf, (int) len, 0);
    return r > 0 ? r : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    Conn &c = *(Conn *) ctx;
    if (!wait_sock(c, true, 15000)) return MBEDTLS_ERR_NET_RECV_FAILED;
    int r = RPLWRAP(recv)(c.sock, buf, (int) len, 0);
    if (r == 0) return MBEDTLS_ERR_NET_CONN_RESET;
    return r > 0 ? r : MBEDTLS_ERR_NET_RECV_FAILED;
}

static int tcp_connect(const char *host, int port, KeepGoing keep) {
    struct hostent *he = RPLWRAP(gethostbyname)(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    memcpy(&a.sin_addr, he->h_addr_list[0], 4);
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    if (s >= NSYSNET_FD_SETSIZE) { RPLWRAP(socketclose)(s); return -1; }
    int one = 1;
    RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_NBIO, &one, sizeof(one));
    RPLWRAP(connect)(s, (struct sockaddr *) &a, sizeof(a));
    Conn c = {s, keep};
    bool ok = wait_sock(c, false, 8000);
    if (ok) {
        int err = 0;
        socklen_t el = sizeof(err);
        ok = RPLWRAP(getsockopt)(s, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0;
    }
    if (!ok) { RPLWRAP(socketclose)(s); return -1; }
    RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_BIO, &one, sizeof(one)); // blocking again: every call waits on select first
    return s;
}

// "HTTP/1.x <code> ..." + headers + body: body moved to the start of buf, detail = status code.
static int parse_answer(uint8_t *buf, int got, int *detail) {
    if (got < 12 || strncmp((char *) buf, "HTTP/1.", 7) != 0) return -5;
    int code = atoi((char *) buf + 9);
    uint8_t *body = nullptr;
    for (int i = 0; i + 3 < got; i++)
        if (memcmp(buf + i, "\r\n\r\n", 4) == 0) { body = buf + i + 4; break; }
    if (!body) return -5;
    int len = got - (int) (body - buf);
    memmove(buf, body, len);
    *detail = code; // any HTTP answer: the caller decides what the status means
    return len;
}

// All mbedtls state of one request, on the heap (the callers' threads have small stacks).
struct Tls {
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
};

int https_get(const char *host, const char *path, uint8_t *buf, int cap, int *detail, KeepGoing keepGoing) {
    *detail = 0;
    Tls *t = (Tls *) malloc(sizeof(Tls));
    if (!t) return -7;
    mbedtls_entropy_init(&t->ent);
    mbedtls_ctr_drbg_init(&t->drbg);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_ssl_init(&t->ssl);
    int res = -2, got = 0, r;
    Conn c = {-1, keepGoing};
    r = mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->ent, (const unsigned char *) "eShop-U", 7);
    if (r == 0) r = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (r == 0) {
        mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);
        r = mbedtls_ssl_setup(&t->ssl, &t->conf);
    }
    if (r == 0) r = mbedtls_ssl_set_hostname(&t->ssl, host);
    if (r == 0) {
        c.sock = tcp_connect(host, 443, keepGoing);
        if (c.sock < 0) res = -1;
    }
    if (r == 0 && c.sock >= 0) {
        mbedtls_ssl_set_bio(&t->ssl, &c, bio_send, bio_recv, nullptr);
        while ((r = mbedtls_ssl_handshake(&t->ssl)) == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            if (!keepGoing()) break;
        if (r == 0) {
            char req[1100];
            int n = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: eShop-U\r\nConnection: close\r\n\r\n", path, host);
            int sent = 0;
            if (n > 0 && n < (int) sizeof(req))
                while (sent < n && (r = mbedtls_ssl_write(&t->ssl, (const unsigned char *) req + sent, n - sent)) > 0) sent += r;
            res = n > 0 && sent == n ? 0 : -3;
            while (res == 0) {
                if (got >= cap) { res = -6; break; }
                r = mbedtls_ssl_read(&t->ssl, buf + got, cap - got);
                if (r > 0) { got += r; continue; }
                if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
                if (r != 0 && r != MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY && r != MBEDTLS_ERR_NET_CONN_RESET) res = -4;
                break;
            }
            if (res == 0) mbedtls_ssl_close_notify(&t->ssl);
        }
    }
    if (r < 0) *detail = r;
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_ctr_drbg_free(&t->drbg);
    mbedtls_entropy_free(&t->ent);
    free(t);
    if (c.sock >= 0) RPLWRAP(socketclose)(c.sock);
    if (res != 0) return res;
    return parse_answer(buf, got, detail);
}

// Plain HTTP request: GET when body is null, otherwise POST of head+body (two pieces, sent back to back).
static int http_req(const char *host, const char *path, const uint8_t *head, int headLen, const uint8_t *body, int bodyLen,
                    uint8_t *buf, int cap, int *detail, KeepGoing keepGoing) {
    *detail = 0;
    Conn c  = {tcp_connect(host, 80, keepGoing), keepGoing};
    if (c.sock < 0) return -1;
    char req[1300];
    int n = head || body
        ? snprintf(req, sizeof(req), "POST %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: eShop-U\r\nContent-Type: application/octet-stream\r\n"
                   "Content-Length: %d\r\nConnection: close\r\n\r\n", path, host, headLen + bodyLen)
        : snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: eShop-U\r\nConnection: close\r\n\r\n", path, host);
    int res = n > 0 && n < (int) sizeof(req) ? 0 : -3, got = 0;
    const uint8_t *parts[3] = {(const uint8_t *) req, head, body};
    int lens[3] = {n, head ? headLen : 0, body ? bodyLen : 0};
    for (int k = 0; k < 3 && res == 0; k++)
        for (int sent = 0; res == 0 && sent < lens[k];) {
            int r = wait_sock(c, false, 10000) ? RPLWRAP(send)(c.sock, parts[k] + sent, lens[k] - sent, 0) : -1;
            if (r <= 0) res = -3;
            else sent += r;
        }
    while (res == 0) {
        if (got >= cap) { res = -6; break; }
        if (!wait_sock(c, true, 15000)) { res = -4; break; }
        int r = RPLWRAP(recv)(c.sock, buf + got, cap - got, 0);
        if (r == 0) break; // the server closed: complete
        if (r < 0) { res = -4; break; }
        got += r;
    }
    RPLWRAP(socketclose)(c.sock);
    if (res != 0) return res;
    return parse_answer(buf, got, detail);
}

int http_get(const char *host, const char *path, uint8_t *buf, int cap, int *detail, KeepGoing keepGoing) {
    return http_req(host, path, nullptr, 0, nullptr, 0, buf, cap, detail, keepGoing);
}

int http_post(const char *host, const char *path, const uint8_t *head, int headLen, const uint8_t *body, int bodyLen,
              uint8_t *buf, int cap, int *detail, KeepGoing keepGoing) {
    return http_req(host, path, head, headLen, body, bodyLen, buf, cap, detail, keepGoing);
}
