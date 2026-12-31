/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* URL, HTTP response and HTML handling. No I/O, so it is unit-tested on the host. */
#ifndef BV_HTTP_H
#define BV_HTTP_H

#include <stdint.h>

#define URL_MAX 256

struct url { int https; char host[100]; uint16_t port; char path[URL_MAX]; };

int url_parse(const char *s, struct url *out);              /* 0 on success */
void url_format(const struct url *u, char *out, int cap);
/* Resolve a link against the page it appeared on. */
int url_resolve(const struct url *base, const char *ref, struct url *out);
int ip_parse(const char *s, uint32_t *ip);                  /* 1 if dotted-quad */

struct http_response {
    int status;
    int is_html, is_text;
    char location[URL_MAX];
    char *body;
    int body_len;
};
/* Parse a complete response in place, undoing chunked encoding. */
int http_parse(char *raw, int len, struct http_response *r);
/* 1 once the buffer holds everything Content-Length promised. */
int http_complete(const char *raw, int len);

#define DOC_TEXT_MAX 60000
#define DOC_LINKS_MAX 200
enum { ATTR_BODY = 0, ATTR_HEADING = 1, ATTR_LINK = 2 };    /* ATTR_LINK + n: link n */
struct doc {
    char title[80];
    char text[DOC_TEXT_MAX];
    uint16_t attr[DOC_TEXT_MAX];
    int len;
    char links[DOC_LINKS_MAX][URL_MAX];
    int nlinks;
    int truncated;
};
void doc_from_html(struct doc *d, const char *html, int len);
void doc_from_text(struct doc *d, const char *text, int len);

#endif
