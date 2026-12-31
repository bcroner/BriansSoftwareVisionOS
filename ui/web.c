/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A reader for plain-HTTP pages: text, headings and links. */
#include "shell.h"
#include "kernel.h"
#include "klib.h"
#include "netstack.h"
#include "uart.h"

#define VIEW_X 32
#define VIEW_Y (BAR_H + 66)
#define VIEW_W (WIN_W - 2 * VIEW_X)
#define VIEW_H (WIN_H - VIEW_Y - 24)
#define LINES_MAX 6000
#define HISTORY 16
#define REDIRECTS 5

struct line { int start, len, y; };

static struct doc *doc;
static struct line *lines;
static int nlines, doc_height, scroll;
static char field[URL_MAX];
static int typing, replace_all;
static struct url page;
static int have_page, loading, redirects;
static char notice[160];
static struct url history[HISTORY];
static int nhistory;

static int is_heading(int i) { return doc->attr[i] == ATTR_HEADING; }
static int line_height(int heading) { return heading ? 38 : 26; }

static void layout(void) {
    int i = 0, y = 0;
    nlines = 0;
    while (i < doc->len && nlines < LINES_MAX) {
        int heading = is_heading(i), w = 0, space = -1, j = i, next = -1;
        enum font f = heading ? F_TITLE : F_BODY;
        for (; j < doc->len; j++) {
            char c = doc->text[j];
            if (c == '\n') { next = j + 1; break; }
            if (c == ' ') space = j;
            w += gfx_advance16(f, c);
            if (w > VIEW_W * 16 && j > i) {
                if (space > i) { j = space; next = space + 1; }
                else next = j;
                break;
            }
        }
        if (next < 0) next = doc->len;
        lines[nlines++] = (struct line){ i, j - i, y };
        y += j == i ? 12 : line_height(heading);
        i = next;
    }
    doc_height = y;
    scroll = 0;
}

static void go(const struct url *u, int follow) {
    if (!follow) redirects = 0;
    page = *u;
    have_page = 0;
    url_format(&page, field, sizeof field);
    typing = 0;
    notice[0] = 0;
    loading = 1;
    fetch_start(&page);
    shell_redraw(APP_WEB);
}

static void visit(const struct url *u) {
    if (have_page) {
        if (nhistory == HISTORY) { memmove(history, history + 1, sizeof *history * (HISTORY - 1)); nhistory--; }
        history[nhistory++] = page;
    }
    go(u, 0);
}

static void go_field(void) {
    struct url u;
    typing = 0;
    if (url_parse(field, &u)) { str_copy(notice, "That address is not valid.", sizeof notice); loading = 0; have_page = 0; return; }
    visit(&u);
}

static void fail(const char *why) {
    loading = 0;
    str_copy(notice, why, sizeof notice);
    uart_puts("[web] failed: ");
    uart_puts(why);
    uart_puts("\n");
}

int web_tick(void) {
    static const char *last;
    const char *msg;
    if (!loading) return 0;
    enum fetch_state st = fetch_status(&msg);
    if (st == FETCH_FAILED) { fail(msg); return 1; }
    if (st != FETCH_DONE) {
        int changed = msg != last;
        last = msg;
        return changed;
    }

    struct http_response r;
    int len, truncated;
    char *raw = fetch_data(&len, &truncated);
    char log[URL_MAX + 80], where[URL_MAX];
    if (http_parse(raw, len, &r)) { fail("The reply was not a web page."); return 1; }
    url_format(&page, where, sizeof where);
    kfmt(log, sizeof log, "[web] %d %s (%d bytes)\n", r.status, where, r.body_len);
    uart_puts(log);
    if (r.status >= 300 && r.status < 400 && r.location[0]) {
        struct url next;
        if (++redirects > REDIRECTS) { fail("The site redirected too many times."); return 1; }
        if (url_resolve(&page, r.location, &next)) { fail("The site redirected to an address this system cannot open."); return 1; }
        go(&next, 1);
        return 1;
    }
    loading = 0;
    if (!r.is_text) { fail("That is not a text page, so it cannot be shown."); return 1; }
    if (r.is_html) doc_from_html(doc, r.body, r.body_len);
    else doc_from_text(doc, r.body, r.body_len);
    if (truncated) doc->truncated = 1;
    layout();
    have_page = 1;
    if (!doc->len) str_copy(notice, "This page has no text.", sizeof notice);
    kfmt(log, sizeof log, "[web] title \"%s\", %d links\n", doc->title, doc->nlinks);
    uart_puts(log);
    return 1;
}

int web_typing(void) { return typing; }

void web_key(int k) {
    int n = (int)strlen(field);
    if (k == KEY_ESC) { typing = 0; if (have_page) url_format(&page, field, sizeof field); }
    else if (k == '\r') go_field();
    else if (k == KEY_BKSP) { if (replace_all) field[0] = 0; else if (n) field[n - 1] = 0; replace_all = 0; }
    else if (k > 32 && k < 127) {
        if (replace_all) n = 0;
        if (n + 1 < (int)sizeof field) { field[n] = (char)k; field[n + 1] = 0; }
        replace_all = 0;
    } else if (k == KEY_LEFT || k == KEY_RIGHT) replace_all = 0;
}

void web_dial(int n) { scroll -= n * 60; }

static void draw_page(struct ui *u) {
    struct rect view = { VIEW_X, VIEW_Y, VIEW_W, VIEW_H };
    int most = doc_height > VIEW_H ? doc_height - VIEW_H : 0, chosen = -1;
    scroll = i_clamp(scroll, 0, most);
    gfx_clip(view);
    for (int i = 0; i < nlines; i++) {
        const struct line *l = &lines[i];
        int y = VIEW_Y + l->y - scroll;
        if (y + 38 < VIEW_Y || !l->len) continue;
        if (y >= VIEW_Y + VIEW_H) break;
        enum font f = is_heading(l->start) ? F_TITLE : F_BODY;
        int x = VIEW_X, end = l->start + l->len;
        for (int a = l->start; a < end;) {
            int b = a, attr = doc->attr[a];
            while (b < end && doc->attr[b] == attr) b++;
            int w = gfx_widthn(f, doc->text + a, b - a);
            uint32_t colour = C_TEXT;
            if (attr >= ATTR_LINK) {
                colour = C_ACCENT;
                /* links are only pinchable where they are visible */
                int ty = y > VIEW_Y ? y : VIEW_Y, by = i_clamp(y + 25, VIEW_Y, VIEW_Y + VIEW_H);
                int z = by > ty ? ui_zone(u, (struct rect){ x - 2, ty, w + 4, by - ty }) : 0;
                char name[44];
                str_copy(name, doc->text + a, (size_t)i_clamp(b - a + 1, 1, (int)sizeof name));
                ui_label(u, z, name);
                if (z) gfx_rrect(u->s, (struct rect){ x - 3, y, w + 6, 25 }, 5, C_HOT);
                gfx_rrect(u->s, (struct rect){ x, y + 22, w, 1 }, 0, C_ACCENT);
                if (z & ZONE_PINCHED) chosen = attr - ATTR_LINK;
            }
            gfx_textn(u->s, f, x, y, doc->text + a, b - a, colour);
            x += w;
            a = b;
        }
    }
    gfx_clip((struct rect){ 0, 0, 0, 0 });
    if (most) {
        int h = i_clamp(VIEW_H * VIEW_H / doc_height, 24, VIEW_H);
        gfx_rrect(u->s, (struct rect){ WIN_W - 18, VIEW_Y + (VIEW_H - h) * scroll / most, 5, h }, 2, C_DIM);
    }
    if (doc->truncated && scroll == most)
        gfx_text(u->s, F_BODY, VIEW_X, WIN_H - 24, "The rest of this page was too long to load.", C_DIM);
    if (chosen >= 0) {
        struct url next;
        if (url_resolve(&page, doc->links[chosen], &next)) {
            have_page = 0;
            str_copy(notice, "That link does not lead to a web page.", sizeof notice);
        } else visit(&next);
    }
}

static void draw_start(struct ui *u) {
    static const char *const places[] = { "http://example.com/", "http://info.cern.ch/", "http://neverssl.com/" };
    gfx_text(u->s, F_TITLE, VIEW_X, VIEW_Y + 6, "Where to?", C_TEXT);
    gfx_text(u->s, F_BODY, VIEW_X, VIEW_Y + 46, "Pinch the address field and type, or pick one of these.", C_DIM);
    for (unsigned i = 0; i < sizeof places / sizeof *places; i++) {
        struct url next;
        if (ui_button(u, (struct rect){ VIEW_X, VIEW_Y + 90 + (int)i * 58, 330, 46 }, places[i], 0) && !url_parse(places[i], &next))
            visit(&next);
    }
    gfx_text(u->s, F_BODY, VIEW_X, WIN_H - 58, "Sites that need HTTPS cannot be opened yet.", C_DIM);
}

void web_draw(struct ui *u) {
    if (!doc) {
        doc = kalloc(sizeof *doc);
        lines = kalloc(sizeof *lines * LINES_MAX);
    }
    struct rect bar = { 116, BAR_H + 8, WIN_W - 116 - 32 - 84, 44 };
    if (ui_button(u, (struct rect){ 32, BAR_H + 8, 74, 44 }, "Back", 0)) {
        if (nhistory) { struct url prev = history[--nhistory]; go(&prev, 0); }
        else if (!loading) { have_page = 0; notice[0] = field[0] = 0; }
    }
    int z = ui_zone(u, bar);
    ui_label(u, z, "Address");
    if (z & ZONE_PINCHED) { typing = 1; replace_all = field[0] != 0; }
    gfx_rrect(u->s, bar, 10, typing ? C_ACCENT : z ? C_HOT : C_RAISED);
    gfx_rrect(u->s, (struct rect){ bar.x + 2, bar.y + 2, bar.w - 4, bar.h - 4 }, 9, C_FIELD);
    /* Keep the end of a long address in view while typing, else its start. */
    int from = 0, n = (int)strlen(field), room = bar.w - 32;
    if (typing) while (gfx_widthn(F_BODY, field + from, n - from) > room) from++;
    else while (gfx_widthn(F_BODY, field, n) > room) n--;
    int w = gfx_widthn(F_BODY, field + from, n - (typing ? from : 0));
    if (typing && replace_all) gfx_rrect(u->s, (struct rect){ bar.x + 14, bar.y + 9, w + 4, 26 }, 4, C_HOT);
    if (field[0]) gfx_textn(u->s, F_BODY, bar.x + 16, bar.y + 10, field + from, n - (typing ? from : 0), C_TEXT);
    else if (!typing) gfx_text(u->s, F_BODY, bar.x + 16, bar.y + 10, "Type an address", 0xff66788a);
    if (typing) gfx_rrect(u->s, (struct rect){ bar.x + 17 + w, bar.y + 10, 2, 24 }, 0, C_ACCENT);
    if (ui_button(u, (struct rect){ WIN_W - 32 - 74, BAR_H + 8, 74, 44 }, "Go", 1) && field[0]) go_field();

    const char *msg = notice;
    if (loading) fetch_status(&msg);
    if (loading || notice[0]) {
        gfx_text(u->s, F_TITLE, VIEW_X, VIEW_Y + 6, loading ? "One moment" : "Can't show this page", C_TEXT);
        gfx_text(u->s, F_BODY, VIEW_X, VIEW_Y + 46, msg, C_DIM);
    } else if (have_page) draw_page(u);
    else draw_start(u);
}
