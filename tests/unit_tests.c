/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host tests for the parts of the OS that do no I/O. Run with `make unit`. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "http.h"
#include "klib.h"
#include "scene.h"

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
static void same(const char *got, const char *want, int line) {
    checks++;
    if (strcmp(got, want)) { failures++; printf("FAIL line %d: got \"%s\", want \"%s\"\n", line, got, want); }
}
#define SAME(a, b) same(a, b, __LINE__)

static void test_klib(void) {
    char b[64];
    for (float x = -30; x < 30; x += 0.013f) {
        CHECK(fabsf(k_sin(x) - sinf(x)) < 2e-5f);
        CHECK(fabsf(k_cos(x) - cosf(x)) < 2e-5f);
    }
    for (int i = 0; i < 3600; i++) {
        float a = (float)i * 0.001745f, y = sinf(a) * 3, x = cosf(a) * 3;
        CHECK(fabsf(k_atan2(y, x) - atan2f(y, x)) < 1e-4f || fabsf(fabsf(k_atan2(y, x)) - K_PI) < 1e-3f);
    }
    kfmt(b, sizeof b, "%d|%5d|%05d|%02d|%x|%s|%c|%%|%u", -7, 42, -42, 3, 0xbeefu, "hi", 'z', 4000000000u);
    SAME(b, "-7|   42|-0042|03|beef|hi|z|%|4000000000");
    CHECK(kfmt(b, 5, "%s", "truncated") == 4);
    SAME(b, "trun");
    kfmt(b, sizeof b, "%d", -2147483647 - 1);
    SAME(b, "-2147483648");
    int y, mo, d, h, mi;
    utc_from_unix(0, &y, &mo, &d, &h, &mi);
    CHECK(y == 1970 && mo == 1 && d == 1 && h == 0 && mi == 0);
    utc_from_unix(951827696u, &y, &mo, &d, &h, &mi);            /* leap day */
    CHECK(y == 2000 && mo == 2 && d == 29 && h == 12 && mi == 34);
    utc_from_unix(4102444799u, &y, &mo, &d, &h, &mi);
    CHECK(y == 2099 && mo == 12 && d == 31 && h == 23 && mi == 59);
}

static void resolves(const char *base, const char *ref, const char *want, int line) {
    struct url b, u;
    char out[400] = "error";
    CHECK(!url_parse(base, &b));
    if (!url_resolve(&b, ref, &u)) url_format(&u, out, sizeof out);
    same(out, want, line);
}
#define RESOLVES(b, r, w) resolves(b, r, w, __LINE__)

static void test_urls(void) {
    struct url u;
    char out[400];
    uint32_t ip;
    CHECK(!url_parse("  Example.COM ", &u) && u.port == 80 && !u.https);
    url_format(&u, out, sizeof out);
    SAME(out, "http://example.com/");
    CHECK(!url_parse("HTTP://a.b:8080?q=1#frag", &u) && u.port == 8080);
    url_format(&u, out, sizeof out);
    SAME(out, "http://a.b:8080/?q=1");
    CHECK(!url_parse("https://x.org/p", &u) && u.https && u.port == 443);
    CHECK(url_parse("", &u) && url_parse("http://", &u) && url_parse("http://a:0/", &u) && url_parse("a:99999", &u));
    CHECK(url_parse("a b.com!", &u) == 0);                      /* stops at the space */
    CHECK(url_parse("a@b.com", &u) != 0);
    RESOLVES("http://a.com/x/y.html?z", "w.html", "http://a.com/x/w.html");
    RESOLVES("http://a.com/x/y.html", "../../../w", "http://a.com/w");
    RESOLVES("http://a.com/x/y/", "./.", "http://a.com/x/y/");
    RESOLVES("http://a.com/x/y/z", "..", "http://a.com/x/");
    RESOLVES("http://a.com/x/y?a/b", "?c=../d", "http://a.com/x/y?c=../d");
    RESOLVES("http://a.com/x", "//b.com:81/q", "http://b.com:81/q");
    RESOLVES("http://a.com/x", "https://b.com", "https://b.com/");
    RESOLVES("http://a.com/x", "mailto:me@b.com", "error");
    RESOLVES("http://a.com/x", "javascript:void(0)", "error");
    RESOLVES("http://a.com/x", "#top", "http://a.com/x");
    CHECK(ip_parse("10.0.2.15", &ip) && ip == 0x0a00020f);
    CHECK(!ip_parse("10.0.2", &ip) && !ip_parse("1.2.3.256", &ip) && !ip_parse("1.2.3.4.", &ip) && !ip_parse("a.b", &ip));
}

static void test_http(void) {
    struct http_response r;
    char a[] = "HTTP/1.1 200 OK\r\nContent-Type: text/HTML; charset=utf-8\r\ncontent-LENGTH: 5\r\n\r\nhelloEXTRA";
    CHECK(!http_parse(a, (int)strlen(a), &r) && r.status == 200 && r.is_html && r.body_len == 5);
    CHECK(http_complete(a, (int)strlen(a) - 5) && !http_complete(a, (int)strlen(a) - 6));
    char b[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n6;x=y\r\npedia \r\n0\r\n\r\n";
    CHECK(!http_parse(b, (int)strlen(b), &r) && r.body_len == 10 && !memcmp(r.body, "Wikipedia ", 10));
    char c[] = "HTTP/1.0 301 Moved\nLocation: /new\n\n";
    CHECK(!http_parse(c, (int)strlen(c), &r) && r.status == 301);
    SAME(r.location, "/new");
    char d[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nffffffff\r\nabc";
    CHECK(!http_parse(d, (int)strlen(d), &r) && r.body_len >= 0 && r.body_len <= 3);
    char e[] = "SSH-2.0-OpenSSH_9.6 not http\r\n\r\n";
    CHECK(http_parse(e, (int)strlen(e), &r));
    char f[] = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n\r\nxx";
    CHECK(!http_parse(f, (int)strlen(f), &r) && !r.is_text);
}

static struct doc doc;
static const char *html(const char *s) { doc_from_html(&doc, s, (int)strlen(s)); return doc.text; }

static void test_html(void) {
    SAME(html("<title> A &amp; B </title><p>One   two\n three</p><p>Four</p>"), "One two three\n\nFour");
    SAME(doc.title, "A & B");
    SAME(html("a<br>b<br><br>c"), "a\nb\n\nc");
    SAME(html("<ul><li>x<li>y</ul>z"), "* x\n* y\n\nz");
    SAME(html("<script>if (a<b) '</p>'</script>k<style>p{}</style><!-- <b> -->m"), "km");
    SAME(html("&lt;tag&gt; &#65;&#x42; &bogus; &copy;2026 caf\xc3\xa9 \xe2\x80\x9cq\xe2\x80\x9d"), "<tag> AB &bogus; (c)2026 cafe \"q\"");
    SAME(html("1 < 2 and <b>3</b> > 2"), "1 < 2 and 3 > 2");
    SAME(html("<pre>a\n  b</pre>"), "a\n  b");
    html("<h1>Head</h1>see <a class=x href='/p?a=1&amp;b=2'>this</a>, <a name=y>no</a> <a href=\"#f\">f</a>");
    CHECK(doc.nlinks == 1);
    SAME(doc.links[0], "/p?a=1&b=2");
    CHECK(doc.attr[0] == ATTR_HEADING);
    CHECK(doc.attr[strstr(doc.text, "this") - doc.text] == ATTR_LINK && doc.attr[strstr(doc.text, ", no") - doc.text] == ATTR_BODY);

    CHECK(doc.attr[strstr(doc.text, " this") - doc.text] == ATTR_BODY);

    /* Every truncation of a tricky page, then random damage: must stay in bounds. */
    const char *page = "<!DOCTYPE html><title>T&#x2014;t</title><h2 a='>'>H</h2><a href=\"x&amp;y\">l&hellip;</a><script>s</script><pre>\xe2\x80";
    int n = (int)strlen(page);
    for (int i = 0; i <= n; i++) {
        char *copy = malloc((size_t)i + 1);                     /* exact size, for ASan */
        memcpy(copy, page, (size_t)i);
        doc_from_html(&doc, copy, i);
        free(copy);
    }
    srand(1);
    for (int round = 0; round < 20000; round++) {
        int len = rand() % 120;
        char *copy = malloc((size_t)len + 1);
        for (int i = 0; i < len; i++) copy[i] = rand() % 4 ? page[(i + round) % n] : "<>&;/='\"#!-a \n\xc3"[rand() % 15];
        doc_from_html(&doc, copy, len);
        CHECK(doc.len >= 0 && doc.len < DOC_TEXT_MAX);
        struct http_response r;
        copy[len] = 0;
        http_parse(copy, len, &r);
        http_complete(copy, len);
        struct url u;
        url_parse(copy, &u);
        struct url base = { 0, "h", 80, "/a/b" };
        url_resolve(&base, copy, &u);
        free(copy);
    }
    char *big = malloc(300000);
    memset(big, 'w', 300000);
    doc_from_html(&doc, big, 300000);
    CHECK(doc.truncated && doc.len < DOC_TEXT_MAX);
    free(big);
}

static void test_scene(void) {
    static uint32_t fb[320 * 200], tex[64 * 64];
    struct view v = { .fb = fb, .stride = 320, .w = 320, .h = 200 };
    for (int i = 0; i < 64 * 64; i++) tex[i] = 0xff000000u | (uint32_t)(i % 64 * 4) << 16 | (uint32_t)(i / 64 * 4);
    struct texture t = { { tex, 64, 64 }, { 0, 0, 0 } };
    float x, y, a, b, d;

    view_setup(&v, v3(0, 0, 0), 0, 0, 0);
    CHECK(view_project(&v, v3(0, 0, 2), &x, &y) && fabsf(x - 160) < 0.01f && fabsf(y - 100) < 0.01f);
    CHECK(view_project(&v, v3(1, 1, 2), &x, &y) && x > 160 && y < 100);
    CHECK(!view_project(&v, v3(0, 0, -2), &x, &y));

    struct quad q = quad_facing(v3(0, 0, 0), v3(0.4f, 0.2f, 2), 0.5f, 0.4f);
    for (float py = 5; py < 200; py += 13)
        for (float px = 5; px < 320; px += 13)
            if (quad_hit(&q, v.eye, view_ray(&v, px, py), &a, &b, &d)) {
                struct vec3 p = v3_add(q.c, v3_add(v3_mul(q.u, a), v3_mul(q.v, b)));
                CHECK(view_project(&v, p, &x, &y) && fabsf(x - px) < 0.05f && fabsf(y - py) < 0.05f);
            }

    /* What is drawn matches what is hit, from any angle and even up close. */
    srand(2);
    for (int round = 0; round < 300; round++) {
        float yaw = (float)(rand() % 628) / 100 - 3.14f, pitch = (float)(rand() % 140) / 100 - 0.7f;
        struct vec3 eye = v3((float)(rand() % 100) / 100, (float)(rand() % 100) / 200, (float)(rand() % 180) / 100);
        view_setup(&v, eye, yaw, pitch, 0);
        memset(fb, 0, sizeof fb);
        draw_quad(&v, &q, &t, 0);
        for (int py = 3; py < 200; py += 17)
            for (int px = 3; px < 320; px += 17) {
                int hit = quad_hit(&q, eye, view_ray(&v, (float)px + 0.5f, (float)py + 0.5f), &a, &b, &d);
                int near_edge = fabsf(fabsf(a) - 1) < 0.03f || fabsf(fabsf(b) - 1) < 0.03f || d > 50 || d < 0.01f;
                uint32_t c = fb[py * 320 + px];
                if (near_edge) continue;
                CHECK(!hit == !c);
                if (hit && c && d > 0.4f) {
                    CHECK(fabsf((float)(c >> 16 & 255) - (a + 1) * 126) < 14);
                    CHECK(fabsf((float)(c & 255) - (1 - b) * 126) < 14);
                }
            }
    }
}

int main(void) {
    test_klib();
    test_urls();
    test_http();
    test_html();
    test_scene();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
