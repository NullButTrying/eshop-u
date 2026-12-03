#pragma once
/**
 * Minimal HTTPS GET client: mbedtls over the system sockets (nsysnet), so it works in any process
 * without wut's socket layer. Waits are cut in 250 ms slices and stop as soon as keep_going()
 * returns false. The server certificate is not checked: callers only fetch public data and check
 * it themselves (SHA-256 pins) or only show it (reviews).
 */
#include <cstdint>

typedef bool (*KeepGoing)();

// GET https://host/path (path starts with '/'). When the server answers, returns the body length
// (body moved to the start of buf) and detail = the HTTP status code, whatever it is.
// Otherwise a negative step: -1 connect, -2 TLS, -3 request, -4 read, -5 not HTTP,
// -6 response larger than cap, -7 out of memory; detail = the mbedtls error code if any.
int https_get(const char *host, const char *path, uint8_t *buf, int cap, int *detail, KeepGoing keepGoing);

// Same, over plain HTTP (port 80): no cryptography at all. Used inside the eShop, where the TLS
// handshake's maths (ECDSA/ECDHE on this CPU) froze the browser.
int http_get(const char *host, const char *path, uint8_t *buf, int cap, int *detail, KeepGoing keepGoing);
// POST head+body (application/octet-stream) over plain HTTP; the answer like http_get.
int http_post(const char *host, const char *path, const uint8_t *head, int headLen, const uint8_t *body, int bodyLen,
              uint8_t *buf, int cap, int *detail, KeepGoing keepGoing);
