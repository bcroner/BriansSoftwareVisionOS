/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "http.h"
#include "klib.h"

static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int is_alnum(int c) { c = lower(c); return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
static int hexval(int c) {
    c = lower(c);
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* ---- URLs --------------------------------------------------------------- */

int ip_parse(const char *s, uint32_t *ip) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int n = 0, digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 4) { n = n * 10 + (*s++ - '0'); digits++; }
        if (!digits || n > 255) return 0;
        v = v << 8 | (uint32_t)n;
        if (i < 3 && *s++ != '.') return 0;
    }
    if (*s) return 0;
    *ip = v;
    return 1;
}

int url_parse(const char *s, struct url *u) {
    while (is_space(*s)) s++;
    u->https = 0;
    size_t len = strlen(s);
    if (len >= 8 && str_ieq_n(s, "https://", 8)) { u->https = 1; s += 8; }
    else if (len >= 7 && str_ieq_n(s, "http://", 7)) s += 7;
    u->port = u->https ? 443 : 80;

    size_t n = 0;
    while (is_alnum(*s) || *s == '.' || *s == '-') {
        if (n + 1 >= sizeof u->host) return -1;
        u->host[n++] = (char)lower(*s++);
    }
    u->host[n] = 0;
    if (!n) return -1;
    if (*s == ':') {
        uint32_t p = 0;
        s++;
        if (*s < '0' || *s > '9') return -1;
        while (*s >= '0' && *s <= '9') { p = p * 10 + (uint32_t)(*s++ - '0'); if (p > 65535) return -1; }
        if (!p) return -1;
        u->port = (uint16_t)p;
    }
    if (*s && *s != '/' && *s != '?' && *s != '#' && !is_space(*s)) return -1;

    n = 0;
    if (*s != '/') u->path[n++] = '/';
    for (; *s && *s != '#' && !is_space(*s); s++) {
        if ((unsigned char)*s < 0x20 || n + 1 >= sizeof u->path) return -1;
        u->path[n++] = *s;
    }
    u->path[n] = 0;
    return 0;
}

void url_format(const struct url *u, char *out, int cap) {
    if (u->port == (u->https ? 443 : 80))
        kfmt(out, (size_t)cap, "%s://%s%s", u->https ? "https" : "http", u->host, u->path);
    else
        kfmt(out, (size_t)cap, "%s://%s:%u%s", u->https ? "https" : "http", u->host, u->port, u->path);
}

/* Collapse "." and ".." in place, leaving the query alone. */
static void normalize(char *p) {
    char *r = p, *w = p;
    while (*r && *r != '?') {
        char *e = r + 1;
        while (*e && *e != '/' && *e != '?') e++;
        size_t n = (size_t)(e - r);
        int last = *e != '/';
        if (n == 2 && r[1] == '.') {
            if (last) *w++ = '/';
        } else if (n == 3 && r[1] == '.' && r[2] == '.') {
            while (w > p && *--w != '/') {}
            if (last) *w++ = '/';
        } else {
            memmove(w, r, n);
            w += n;
        }
        r = e;
    }
    if (w == p) *w++ = '/';
    memmove(w, r, strlen(r) + 1);
}

int url_resolve(const struct url *base, const char *ref, struct url *out) {
    char tmp[URL_MAX * 2];
    while (is_space(*ref)) ref++;
    const char *c = ref;
    while (is_alnum(*c) || *c == '+' || *c == '-') c++;
    if (*c == ':' && c != ref) {                            /* has a scheme */
        size_t n = strlen(ref);
        if (!(n > 7 && str_ieq_n(ref, "http://", 7)) && !(n > 8 && str_ieq_n(ref, "https://", 8))) return -1;
        return url_parse(ref, out);
    }
    if (ref[0] == '/' && ref[1] == '/') {
        kfmt(tmp, sizeof tmp, "%s:%s", base->https ? "https" : "http", ref);
        return url_parse(tmp, out);
    }
    *out = *base;
    if (!*ref || *ref == '#') return 0;
    if (*ref == '/') {
        str_copy(tmp, ref, sizeof tmp);
    } else {
        size_t end = 0, slash = 0;
        while (base->path[end] && base->path[end] != '?') { if (base->path[end] == '/') slash = end; end++; }
        size_t keep = *ref == '?' ? end : slash + 1;
        memcpy(tmp, base->path, keep);
        str_copy(tmp + keep, ref, sizeof tmp - keep);
    }
    for (char *p = tmp; *p; p++) if (*p == '#' || is_space(*p)) { *p = 0; break; }
    normalize(tmp);
    if (strlen(tmp) >= sizeof out->path) return -1;
    str_copy(out->path, tmp, sizeof out->path);
    return 0;
}

/* ---- HTTP --------------------------------------------------------------- */

static int header_end(const char *raw, int len) {
    for (int i = 0; i + 1 < len; i++) {
        if (raw[i] != '\n') continue;
        if (raw[i + 1] == '\n') return i + 2;
        if (i + 2 < len && raw[i + 1] == '\r' && raw[i + 2] == '\n') return i + 3;
    }
    return -1;
}

static int find_header(const char *raw, int hdr, const char *name, char *out, int cap) {
    int nl = (int)strlen(name);
    for (int i = 0; i < hdr; i++) {
        if (raw[i] != '\n' || i + 1 + nl >= hdr) continue;
        const char *l = raw + i + 1;
        if (!str_ieq_n(l, name, (size_t)nl) || l[nl] != ':') continue;
        int p = i + 2 + nl, n = 0;
        while (p < hdr && (raw[p] == ' ' || raw[p] == '\t')) p++;
        while (p < hdr && raw[p] != '\r' && raw[p] != '\n' && n + 1 < cap) out[n++] = raw[p++];
        out[n] = 0;
        return 1;
    }
    return 0;
}

static int parse_length(const char *s) {
    long v = 0;
    if (*s < '0' || *s > '9') return -1;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); if (v > 0x3fffffff) return 0x3fffffff; }
    return (int)v;
}

int http_complete(const char *raw, int len) {
    char v[24];
    int h = header_end(raw, len);
    if (h < 0 || find_header(raw, h, "transfer-encoding", v, sizeof v)) return 0;
    if (!find_header(raw, h, "content-length", v, sizeof v)) return 0;
    int cl = parse_length(v);
    return cl >= 0 && len - h >= cl;
}

static int dechunk(char *b, int len) {
    int r = 0, w = 0;
    while (r < len) {
        int size = 0, digits = 0, h;
        while (r < len && (h = hexval((unsigned char)b[r])) >= 0) {
            if (size > len) return w;
            size = size * 16 + h;
            digits++; r++;
        }
        while (r < len && b[r] != '\n') r++;
        r++;
        if (!digits || !size) break;
        if (r >= len) break;
        if (size > len - r) size = len - r;
        memmove(b + w, b + r, (size_t)size);
        w += size;
        r += size;
        while (r < len && (b[r] == '\r' || b[r] == '\n')) r++;
    }
    return w;
}

static int contains(const char *s, const char *what) {
    size_t n = strlen(what);
    for (; strlen(s) >= n; s++) if (str_ieq_n(s, what, n)) return 1;
    return 0;
}

int http_parse(char *raw, int len, struct http_response *r) {
    char v[80];
    memset(r, 0, sizeof *r);
    int h = header_end(raw, len);
    if (h < 0 || len < 12 || !str_ieq_n(raw, "HTTP/", 5)) return -1;
    int i = 5;
    while (i < h && raw[i] != ' ' && raw[i] != '\n') i++;
    while (i < h && raw[i] == ' ') i++;
    r->status = parse_length(raw + i);
    if (r->status < 100 || r->status > 599) return -1;
    find_header(raw, h, "location", r->location, sizeof r->location);
    if (find_header(raw, h, "content-type", v, sizeof v)) {
        r->is_html = contains(v, "html");
        r->is_text = r->is_html || contains(v, "text/") || contains(v, "json") || contains(v, "xml");
    } else r->is_html = r->is_text = 1;
    r->body = raw + h;
    r->body_len = len - h;
    if (find_header(raw, h, "transfer-encoding", v, sizeof v) && contains(v, "chunked"))
        r->body_len = dechunk(r->body, r->body_len);
    else if (find_header(raw, h, "content-length", v, sizeof v)) {
        int cl = parse_length(v);
        if (cl >= 0 && cl < r->body_len) r->body_len = cl;
    }
    return 0;
}

/* ---- HTML to styled text ------------------------------------------------ */

struct builder { struct doc *d; int attr; int space; int pre; };

static void put(struct builder *b, char c) {
    struct doc *d = b->d;
    if (d->len >= DOC_TEXT_MAX - 1) { d->truncated = 1; return; }
    d->attr[d->len] = (uint16_t)b->attr;
    d->text[d->len++] = c;
}

static void put_text(struct builder *b, char c) {
    if (is_space(c) && !b->pre) { b->space = 1; return; }
    if (c == '\r') return;
    if (b->space && b->d->len && b->d->text[b->d->len - 1] != '\n') {
        int attr = b->attr;
        b->attr = b->d->attr[b->d->len - 1];    /* keep the gap out of a link that starts here */
        if (b->attr >= ATTR_LINK && b->attr != attr) b->attr = ATTR_BODY;
        put(b, ' ');
        b->attr = attr;
    }
    b->space = 0;
    put(b, c);
}

static void put_break(struct builder *b, int blank) {
    struct doc *d = b->d;
    b->space = 0;
    if (!d->len) return;
    if (d->text[d->len - 1] != '\n') put(b, '\n');
    if (blank && !(d->len > 1 && d->text[d->len - 2] == '\n')) put(b, '\n');
}

/* The fonts are ASCII, so common typography is mapped to its plain equivalent. */
static void put_code(struct builder *b, uint32_t cp) {
    const char *s = 0;
    if (cp == 0xa0 || cp == '\t') { put_text(b, ' '); return; }
    if (cp == '\n' || (cp >= 32 && cp < 127)) { put_text(b, (char)cp); return; }
    switch (cp) {
    case 0x2018: case 0x2019: s = "'"; break;
    case 0x201c: case 0x201d: s = "\""; break;
    case 0x2013: case 0x2212: s = "-"; break;
    case 0x2014: s = "--"; break;
    case 0x2026: s = "..."; break;
    case 0x2022: case 0xb7: s = "*"; break;
    case 0xa9: s = "(c)"; break;
    case 0xae: s = "(R)"; break;
    case 0x2122: s = "(TM)"; break;
    case 0xab: s = "<<"; break;
    case 0xbb: s = ">>"; break;
    case 0x2192: s = "->"; break;
    case 0x2190: s = "<-"; break;
    case 0x200b: case 0xad: case 0xfeff: return;
    }
    if (!s && cp >= 0xc0 && cp <= 0xff) {
        static const char fold[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
        put_text(b, fold[cp - 0xc0]);
        return;
    }
    if (!s) s = "?";
    while (*s) put_text(b, *s++);
}

static int utf8(const char *s, int len, uint32_t *cp) {
    const unsigned char *p = (const unsigned char *)s;
    int n = p[0] < 0x80 ? 1 : (p[0] & 0xe0) == 0xc0 ? 2 : (p[0] & 0xf0) == 0xe0 ? 3 : (p[0] & 0xf8) == 0xf0 ? 4 : 0;
    if (n == 1) { *cp = p[0]; return 1; }
    if (!n || n > len) { *cp = p[0]; return 1; }            /* treat as Latin-1 */
    uint32_t v = p[0] & (0x7fu >> n);
    for (int i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) { *cp = p[0]; return 1; }
        v = v << 6 | (p[i] & 0x3f);
    }
    *cp = v;
    return n;
}

static int entity(const char *s, int len, uint32_t *cp) {
    static const struct { const char *name; uint32_t cp; } names[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xa0},
        {"copy", 0xa9}, {"reg", 0xae}, {"trade", 0x2122}, {"mdash", 0x2014}, {"ndash", 0x2013},
        {"hellip", 0x2026}, {"bull", 0x2022}, {"middot", 0xb7}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
        {"ldquo", 0x201c}, {"rdquo", 0x201d}, {"laquo", 0xab}, {"raquo", 0xbb}, {"rarr", 0x2192},
        {"larr", 0x2190}, {"eacute", 0xe9}, {"shy", 0xad},
    };
    int e = 1;
    while (e < len && e < 12 && (is_alnum(s[e]) || s[e] == '#')) e++;
    int body = e - 1, used = e < len && s[e] == ';' ? e + 1 : e;
    if (body < 1) return 0;
    if (s[1] == '#') {
        uint32_t v = 0;
        int hex = body > 1 && lower(s[2]) == 'x', i = hex ? 3 : 2;
        if (i >= e) return 0;
        for (; i < e; i++) {
            int h = hexval((unsigned char)s[i]);
            if (h < 0 || (!hex && h > 9) || v > 0x110000) return 0;
            v = v * (hex ? 16 : 10) + (uint32_t)h;
        }
        *cp = v;
        return used;
    }
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if ((int)strlen(names[i].name) == body && !memcmp(names[i].name, s + 1, (size_t)body)) {
            *cp = names[i].cp;
            return used;
        }
    return 0;
}

static int next_code(const char *s, int len, uint32_t *cp) {
    int n;
    if (*s == '&' && (n = entity(s, len, cp))) return n;
    return utf8(s, len, cp);
}

static int attribute(const char *tag, int len, const char *name, char *out, int cap) {
    int nl = (int)strlen(name);
    for (int i = 0; i < len;) {
        while (i < len && (is_space(tag[i]) || tag[i] == '/')) i++;
        int start = i;
        while (i < len && !is_space(tag[i]) && tag[i] != '=' && tag[i] != '/') i++;
        int match = i - start == nl && str_ieq_n(tag + start, name, (size_t)nl);
        if (i == start) { i++; continue; }
        while (i < len && is_space(tag[i])) i++;
        if (i >= len || tag[i] != '=') continue;
        i++;
        while (i < len && is_space(tag[i])) i++;
        char q = i < len && (tag[i] == '"' || tag[i] == '\'') ? tag[i++] : 0;
        int n = 0;
        while (i < len && (q ? tag[i] != q : !is_space(tag[i]))) {
            uint32_t cp;
            int used = next_code(tag + i, len - i, &cp);
            if (match) {
                if (n + 1 >= cap) return 0;                 /* too long to follow */
                if (cp > 32 && cp < 127) out[n++] = (char)cp;
            }
            i += used;
        }
        if (q) i++;
        if (match) { out[n] = 0; return 1; }
    }
    return 0;
}

static int name_is(const char *s, int n, const char *list) {
    /* list: space-separated lowercase names */
    while (*list) {
        int l = 0;
        while (list[l] && list[l] != ' ') l++;
        if (l == n && str_ieq_n(s, list, (size_t)n)) return 1;
        list += l;
        while (*list == ' ') list++;
    }
    return 0;
}

void doc_from_text(struct doc *d, const char *t, int len) {
    struct builder b = { d, ATTR_BODY, 0, 1 };
    d->len = d->nlinks = d->truncated = 0;
    d->title[0] = 0;
    for (int i = 0; i < len;) {
        uint32_t cp;
        i += utf8(t + i, len - i, &cp);
        put_code(&b, cp);
    }
    d->text[d->len] = 0;
}

void doc_from_html(struct doc *d, const char *s, int len) {
    struct builder b = { d, ATTR_BODY, 0, 0 };
    int link = 0, heading = 0;
    d->len = d->nlinks = d->truncated = 0;
    d->title[0] = 0;

    for (int i = 0; i < len;) {
        if (s[i] != '<') {
            uint32_t cp;
            i += next_code(s + i, len - i, &cp);
            put_code(&b, cp);
            continue;
        }
        if (i + 3 < len && !memcmp(s + i, "<!--", 4)) {
            i += 4;
            while (i < len && !(s[i] == '-' && i + 2 < len && s[i + 1] == '-' && s[i + 2] == '>')) i++;
            i += 3;
            continue;
        }
        int close = i + 1 < len && s[i + 1] == '/';
        int ns = i + 1 + close, ne = ns;
        while (ne < len && is_alnum(s[ne])) ne++;
        if (ne == ns && !(ns < len && (s[ns] == '!' || s[ns] == '?'))) { put_code(&b, '<'); i++; continue; }
        int e = ne;
        char q = 0;
        while (e < len && (q || s[e] != '>')) {
            if (q) { if (s[e] == q) q = 0; }
            else if (s[e] == '"' || s[e] == '\'') q = s[e];
            e++;
        }
        const char *name = s + ns;
        int nn = ne - ns;
        i = e + 1;

        if (!close && name_is(name, nn, "script style title noscript svg template textarea")) {
            int body = i, end = i;
            for (; end < len; end++)
                if (s[end] == '<' && end + 2 + nn <= len && s[end + 1] == '/' &&
                    str_ieq_n(s + end + 2, name, (size_t)nn)) break;
            if (name_is(name, nn, "title") && !d->title[0]) {
                int n = 0;
                for (int k = body; k < end && k < len && n < (int)sizeof d->title - 1;) {
                    uint32_t cp;
                    k += next_code(s + k, len - k, &cp);
                    char c = cp >= 33 && cp < 127 ? (char)cp : cp == 0x2014 || cp == 0x2013 ? '-' : ' ';
                    if (c == ' ' && (!n || d->title[n - 1] == ' ')) continue;
                    d->title[n++] = c;
                }
                while (n && d->title[n - 1] == ' ') n--;
                d->title[n] = 0;
            }
            i = end;
            while (i < len && s[i] != '>') i++;
            i++;
            continue;
        }
        if (nn == 2 && lower(name[0]) == 'h' && name[1] >= '1' && name[1] <= '6') {
            put_break(&b, 1);
            heading = !close;
        } else if (nn == 1 && lower(name[0]) == 'a') {
            link = 0;
            if (!close && d->nlinks < DOC_LINKS_MAX &&
                attribute(s + ne, (e < len ? e : len) - ne, "href", d->links[d->nlinks], URL_MAX) &&
                d->links[d->nlinks][0] && d->links[d->nlinks][0] != '#')
                link = ATTR_LINK + d->nlinks++;
        } else if (name_is(name, nn, "p ul ol table blockquote pre dl figure form")) {
            put_break(&b, 1);
            if (name_is(name, nn, "pre")) b.pre = !close;
        } else if (name_is(name, nn, "br")) {
            put(&b, '\n');
            b.space = 0;
        } else if (name_is(name, nn, "li") && !close) {
            put_break(&b, 0);
            int a = b.attr;
            b.attr = ATTR_BODY;
            put(&b, '*');
            put(&b, ' ');
            b.attr = a;
        } else if (name_is(name, nn, "div tr section article header footer nav main dt dd hr option")) {
            put_break(&b, 0);
        } else if (name_is(name, nn, "td th")) {
            b.space = 1;
        }
        b.attr = link ? link : heading ? ATTR_HEADING : ATTR_BODY;
    }
    while (d->len && is_space(d->text[d->len - 1])) d->len--;
    d->text[d->len] = 0;
}
