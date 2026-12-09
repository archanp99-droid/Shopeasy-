/* ShopEasy - HTTP server + REST API dispatcher (POSIX sockets, one thread per connection). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include "cJSON.h"
#include "catalog.h"
#include "cart.h"
#include "orders.h"
#include "storage.h"

#define MAX_HEADER 8192
#define MAX_BODY 16384
#define MAX_CONN 64

static Catalog g_cat;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_web_dir[256] = "frontend";
static char g_admin_key[64] = "admin123";
static volatile int g_conns = 0;

typedef struct {
    char method[8], path[256], query[512], session[48], admin_key[64];
    char *body; size_t body_len;
} Req;

/* ---------------- response helpers ---------------- */
static int send_all(int fd, const char *p, size_t n) {
    while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w < 0) { if (errno == EINTR) continue; return -1; } p += w; n -= (size_t)w; }
    return 0;
}
static const char *status_text(int s) {
    switch (s) { case 200: return "OK"; case 201: return "Created"; case 204: return "No Content"; case 400: return "Bad Request";
        case 401: return "Unauthorized"; case 404: return "Not Found"; case 405: return "Method Not Allowed"; case 409: return "Conflict";
        case 411: return "Length Required"; case 413: return "Payload Too Large"; case 431: return "Request Header Fields Too Large";
        case 503: return "Service Unavailable"; default: return "Internal Server Error"; }
}
static void send_resp(int fd, int status, const char *ctype, const char *body, size_t len, const char *cache) {
    char hdr[640];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Headers: Content-Type, X-Session, X-Admin-Key\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: same-origin\r\n"
        "Content-Security-Policy: default-src 'self'; img-src 'self' data: https:; style-src 'self' 'unsafe-inline'; script-src 'self'\r\n"
        "Cache-Control: %s\r\n\r\n", status, status_text(status), ctype, len, cache);
    if (send_all(fd, hdr, (size_t)n) == 0 && len) send_all(fd, body, len);
}
static void send_json(int fd, int status, SB *sb) {
    send_resp(fd, status, "application/json; charset=utf-8", sb->buf ? sb->buf : "{}", sb->len ? sb->len : 2, "no-store");
}
static void send_err(int fd, int status, const char *msg) {
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"error\":"); sb_json_str(&sb, msg); sb_printf(&sb, ",\"code\":%d}", status);
    send_json(fd, status, &sb); sb_free(&sb);
}

/* ---------------- parsing helpers ---------------- */
static int hexv(char c) { return isdigit((unsigned char)c) ? c - '0' : (tolower((unsigned char)c) - 'a' + 10); }
static void url_decode(char *dst, size_t n, const char *s, size_t len) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < n; i++) {
        if (s[i] == '%' && i + 2 < len && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { dst[o++] = (char)(hexv(s[i + 1]) * 16 + hexv(s[i + 2])); i += 2; }
        else dst[o++] = s[i] == '+' ? ' ' : s[i];
    }
    dst[o] = 0;
}
static int qget(const char *query, const char *key, char *out, size_t n) {
    size_t kl = strlen(key); const char *p = query; out[0] = 0;
    while (*p) {
        const char *amp = strchr(p, '&'); size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > kl && !strncmp(p, key, kl) && p[kl] == '=') { url_decode(out, n, p + kl + 1, seg - kl - 1); return 1; }
        if (!amp) break; p = amp + 1;
    }
    return 0;
}
/* strip characters that enable XSS / SQL / shell injection; keep letters, digits, UTF-8 and common address punctuation */
static void sanitize(char *dst, size_t n, const char *src) {
    size_t o = 0; int sp = 1;
    for (; *src && o + 1 < n; src++) {
        unsigned char c = (unsigned char)*src;
        if (isspace(c)) { if (!sp) { dst[o++] = ' '; sp = 1; } continue; }
        if (c < 0x20 || c == 0x7f || strchr("<>\"'`\\;{}$|^~", c)) continue;
        dst[o++] = (char)c; sp = 0;
    }
    while (o && dst[o - 1] == ' ') o--;
    dst[o] = 0;
}
static int all_digits(const char *s, size_t len) {
    if (strlen(s) != len) return 0;
    for (size_t i = 0; i < len; i++) if (!isdigit((unsigned char)s[i])) return 0;
    return 1;
}
static double round2(double v) { return floor(v * 100.0 + 0.5) / 100.0; }

/* ---------------- JSON emitters ---------------- */
static void emit_product(SB *sb, const Product *p) {
    int off = p->original_price > p->price ? (int)((p->original_price - p->price) * 100.0 / p->original_price + 0.5) : 0;
    sb_printf(sb, "{\"id\":%d,\"name\":", p->id); sb_json_str(sb, p->name);
    sb_puts(sb, ",\"category\":"); sb_json_str(sb, p->category);
    sb_puts(sb, ",\"brand\":"); sb_json_str(sb, p->brand);
    sb_printf(sb, ",\"price\":%.2f,\"original_price\":%.2f,\"discount_pct\":%d,\"rating\":%.1f,\"stock\":%d,\"image\":", p->price, p->original_price, off, p->rating, p->stock);
    sb_json_str(sb, p->image); sb_puts(sb, ",\"description\":"); sb_json_str(sb, p->desc); sb_putc(sb, '}');
}
static void emit_ids(SB *sb, const int *ids, int n) {
    sb_puts(sb, "{\"products\":[");
    int first = 1;
    for (int i = 0; i < n; i++) { Product *p = catalog_find(&g_cat, ids[i]); if (!p) continue; if (!first) sb_putc(sb, ','); first = 0; emit_product(sb, p); }
    sb_printf(sb, "],\"count\":%d}", n);
}

typedef struct { double subtotal, mrp, discount, gst, delivery, total; int coupon_ok; char coupon_msg[96]; } Totals;
static void apply_coupon(const char *code, double sub, double *disc, int *ok, char *msg, size_t mn) {
    *disc = 0; *ok = 0; msg[0] = 0;
    if (!code || !*code) return;
    char up[24]; size_t i = 0; for (; code[i] && i < sizeof up - 1; i++) up[i] = (char)toupper((unsigned char)code[i]); up[i] = 0;
    if (!strcmp(up, "SAVE10")) {
        if (sub < 999) { snprintf(msg, mn, "SAVE10 needs a cart value of at least Rs.999"); return; }
        *disc = fmin(sub * 0.10, 1000.0); *ok = 1; snprintf(msg, mn, "SAVE10 applied: 10%% off (up to Rs.1000)");
    } else if (!strcmp(up, "FLAT200")) {
        if (sub < 1999) { snprintf(msg, mn, "FLAT200 needs a cart value of at least Rs.1999"); return; }
        *disc = 200; *ok = 1; snprintf(msg, mn, "FLAT200 applied: Rs.200 off");
    } else if (!strcmp(up, "NEWUSER")) {
        *disc = fmin(sub * 0.05, 500.0); *ok = 1; snprintf(msg, mn, "NEWUSER applied: 5%% off (up to Rs.500)");
    } else snprintf(msg, mn, "Coupon code is not valid");
    *disc = round2(*disc);
}
static void compute_totals(Session *s, const char *coupon, Totals *t) {
    memset(t, 0, sizeof *t);
    for (CartNode *n = s->cart.head; n; n = n->next) {
        Product *p = catalog_find(&g_cat, n->product_id); if (!p) continue;
        t->subtotal += p->price * n->qty; t->mrp += p->original_price * n->qty;
    }
    apply_coupon(coupon, t->subtotal, &t->discount, &t->coupon_ok, t->coupon_msg, sizeof t->coupon_msg);
    double taxable = t->subtotal - t->discount;
    t->gst = round2(taxable * 0.18);
    t->delivery = (s->cart.count > 0 && taxable < 499) ? 40 : 0;
    t->total = round2(taxable + t->gst + t->delivery);
}
static void emit_totals(SB *sb, const Totals *t) {
    sb_printf(sb, "\"totals\":{\"subtotal\":%.2f,\"mrp_total\":%.2f,\"savings\":%.2f,\"discount\":%.2f,\"gst\":%.2f,\"gst_rate\":18,\"delivery\":%.2f,\"total\":%.2f},",
              t->subtotal, t->mrp, t->mrp - t->subtotal, t->discount, t->gst, t->delivery, t->total);
    sb_printf(sb, "\"coupon_ok\":%s,\"coupon_message\":", t->coupon_ok ? "true" : "false"); sb_json_str(sb, t->coupon_msg);
}
static void emit_cart(SB *sb, Session *s, const char *coupon) {
    Totals t; compute_totals(s, coupon, &t);
    sb_puts(sb, "{\"items\":[");
    int qty_total = 0;
    for (CartNode *n = s->cart.head; n; n = n->next) {
        Product *p = catalog_find(&g_cat, n->product_id); if (!p) continue;
        if (n != s->cart.head) sb_putc(sb, ',');
        sb_printf(sb, "{\"qty\":%d,\"line_total\":%.2f,\"product\":", n->qty, p->price * n->qty); emit_product(sb, p); sb_putc(sb, '}');
        qty_total += n->qty;
    }
    sb_printf(sb, "],\"count\":%d,\"qty_total\":%d,\"can_undo\":%s,", s->cart.count, qty_total, s->undo.top > 0 ? "true" : "false");
    emit_totals(sb, &t); sb_putc(sb, '}');
}
static void emit_order(SB *sb, Order *o, int detail) {
    const OrderRec *r = &o->rec; char masked[16];
    size_t pl = strlen(r->phone); snprintf(masked, sizeof masked, "XXXXXX%s", pl >= 4 ? r->phone + pl - 4 : "");
    sb_puts(sb, "{\"tracking_id\":"); sb_json_str(sb, r->tracking);
    sb_printf(sb, ",\"order_id\":%d,\"stage\":%d,\"stage_name\":", r->order_id, r->stage); sb_json_str(sb, STAGE_NAMES[r->stage]);
    sb_printf(sb, ",\"created\":%lld,\"eta_start\":%lld,\"eta_end\":%lld,\"distance_km\":%.0f,\"total\":%.2f,\"items\":%s",
              (long long)r->created, (long long)r->eta, (long long)(r->eta + 86400), r->distance_km, r->total, r->items_json[0] ? r->items_json : "[]");
    sb_puts(sb, ",\"customer\":"); sb_json_str(sb, r->name);
    if (detail) {
        sb_puts(sb, ",\"phone\":"); sb_json_str(sb, masked);
        sb_puts(sb, ",\"address\":{\"line\":"); sb_json_str(sb, r->address);
        sb_puts(sb, ",\"locality\":"); sb_json_str(sb, r->locality);
        sb_puts(sb, ",\"city\":"); sb_json_str(sb, r->city);
        sb_puts(sb, ",\"state\":"); sb_json_str(sb, r->state);
        sb_puts(sb, ",\"pincode\":"); sb_json_str(sb, r->pincode);
        sb_puts(sb, ",\"type\":"); sb_json_str(sb, r->addr_type); sb_putc(sb, '}');
        sb_printf(sb, ",\"pricing\":{\"subtotal\":%.2f,\"discount\":%.2f,\"gst\":%.2f,\"delivery\":%.2f,\"total\":%.2f},\"coupon\":", r->subtotal, r->discount, r->gst, r->delivery, r->total);
        sb_json_str(sb, r->coupon);
        RouteInfo ri; const char *st;
        int hub = hub_for_pincode(r->pincode, &st);
        sb_puts(sb, ",\"route\":[");
        if (hub >= 0 && graph_shortest(WAREHOUSE_HUB, hub, &ri) == 0)
            for (int i = 0; i < ri.hops; i++) { if (i) sb_putc(sb, ','); sb_json_str(sb, hub_name(ri.route[i])); }
        sb_putc(sb, ']');
    }
    sb_puts(sb, ",\"timeline\":[");
    for (int i = 0; i < STAGE_COUNT; i++) {
        if (i) sb_putc(sb, ',');
        sb_printf(sb, "{\"stage\":%d,\"name\":", i); sb_json_str(sb, STAGE_NAMES[i]);
        sb_printf(sb, ",\"done\":%s,\"ts\":%lld}", i <= r->stage ? "true" : "false", i <= r->stage ? (long long)r->stage_ts[i] : 0LL);
    }
    sb_puts(sb, "]}");
}

/* ---------------- session / auth ---------------- */
static Session *need_session(int fd, Req *rq) {
    Session *s = session_get(rq->session, 1);
    if (!s) send_err(fd, 400, "Missing or invalid X-Session header");
    return s;
}
static int need_admin(int fd, Req *rq) {
    size_t a = strlen(rq->admin_key), b = strlen(g_admin_key); unsigned diff = (unsigned)(a ^ b);
    for (size_t i = 0; i < a && i < b; i++) diff |= (unsigned)(rq->admin_key[i] ^ g_admin_key[i]);
    if (diff || a == 0) { send_err(fd, 401, "Admin key required"); return 0; }
    return 1;
}
static JNode *body_json(int fd, Req *rq) {
    if (!rq->body || rq->body_len == 0) { send_err(fd, 400, "Request body must be JSON"); return NULL; }
    JNode *j = json_parse(rq->body);
    if (!j || j->type != J_OBJ) { json_free(j); send_err(fd, 400, "Malformed JSON body"); return NULL; }
    return j;
}

/* ---------------- handlers ---------------- */
typedef struct { int id; double price, rating; } SortRow;
static int cmp_price_asc(const void *a, const void *b) { double d = ((const SortRow *)a)->price - ((const SortRow *)b)->price; return d < 0 ? -1 : d > 0; }
static int cmp_price_desc(const void *a, const void *b) { return cmp_price_asc(b, a); }
static int cmp_rating(const void *a, const void *b) { double d = ((const SortRow *)b)->rating - ((const SortRow *)a)->rating; return d < 0 ? -1 : d > 0; }
typedef struct { int *ids; int n; } IdCollect;
static void collect_ids(Product *p, void *ud) { IdCollect *c = ud; if (c->n < CAT_MAX_RESULTS) c->ids[c->n++] = p->id; }

static void h_products(int fd, Req *rq) {
    char q[96], cat[48], sort[24]; qget(rq->query, "q", q, sizeof q); qget(rq->query, "category", cat, sizeof cat); qget(rq->query, "sort", sort, sizeof sort);
    int ids[CAT_MAX_RESULTS], n = 0;
    if (q[0]) n = catalog_search(&g_cat, q, ids, CAT_MAX_RESULTS);
    else { IdCollect c = { ids, 0 }; catalog_inorder(&g_cat, collect_ids, &c); n = c.n; }
    if (cat[0] && strcasecmp(cat, "all")) {          /* intersect with category hash bucket */
        int cids[CAT_MAX_RESULTS], cn = catalog_by_category(&g_cat, cat, cids, CAT_MAX_RESULTS), k = 0;
        for (int i = 0; i < n; i++) for (int j = 0; j < cn; j++) if (ids[i] == cids[j]) { ids[k++] = ids[i]; break; }
        n = k;
    }
    if (sort[0] && n > 1) {
        SortRow rows[CAT_MAX_RESULTS];
        for (int i = 0; i < n; i++) { Product *p = catalog_find(&g_cat, ids[i]); rows[i].id = ids[i]; rows[i].price = p ? p->price : 0; rows[i].rating = p ? p->rating : 0; }
        if (!strcmp(sort, "price_asc")) qsort(rows, (size_t)n, sizeof *rows, cmp_price_asc);
        else if (!strcmp(sort, "price_desc")) qsort(rows, (size_t)n, sizeof *rows, cmp_price_desc);
        else if (!strcmp(sort, "rating")) qsort(rows, (size_t)n, sizeof *rows, cmp_rating);
        for (int i = 0; i < n; i++) ids[i] = rows[i].id;
    }
    SB sb; sb_init(&sb); emit_ids(&sb, ids, n); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_product(int fd, Req *rq) {
    char s[16]; qget(rq->query, "id", s, sizeof s);
    Product *p = all_digits(s, strlen(s)) && s[0] ? catalog_find(&g_cat, atoi(s)) : NULL;
    if (!p) { send_err(fd, 404, "Product not found"); return; }
    Session *se = session_get(rq->session, 1); if (se) view_push(&se->viewed, p->id);
    SB sb; sb_init(&sb); emit_product(&sb, p); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_suggest(int fd, Req *rq) {
    char q[64]; qget(rq->query, "q", q, sizeof q);
    char out[8][96]; int n = catalog_suggest(&g_cat, q, out, 8);
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"suggestions\":[");
    for (int i = 0; i < n; i++) { if (i) sb_putc(&sb, ','); sb_json_str(&sb, out[i]); }
    sb_puts(&sb, "]}"); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_categories(int fd) {
    char out[16][32]; int n = catalog_categories(&g_cat, out, 16);
    static const char *order[] = { "Mobiles", "Electronics", "Fashion", "Home", "Appliances" };
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"categories\":["); int first = 1;
    for (size_t o = 0; o < 5; o++) for (int i = 0; i < n; i++) if (!strcmp(out[i], order[o])) { if (!first) sb_putc(&sb, ','); first = 0; sb_json_str(&sb, out[i]); }
    sb_puts(&sb, "]}"); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_history(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    int ids[HISTORY_MAX], n = 0;
    for (int i = s->viewed.top - 1; i >= 0; i--) ids[n++] = s->viewed.a[i];    /* LIFO: most recent first */
    SB sb; sb_init(&sb); emit_ids(&sb, ids, n); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_cart_get(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    char coupon[24]; qget(rq->query, "coupon", coupon, sizeof coupon);
    SB sb; sb_init(&sb); emit_cart(&sb, s, coupon); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_cart_post(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    JNode *j = body_json(fd, rq); if (!j) return;
    const char *act = json_str(j, "action", "add");
    int pid = (int)json_num(j, "product_id", 0), qty = (int)json_num(j, "qty", 1);
    char coupon[24]; sanitize(coupon, sizeof coupon, json_str(j, "coupon", ""));
    int status = 200; const char *err = NULL;
    Product *p = pid > 0 ? catalog_find(&g_cat, pid) : NULL;

    if (!strcmp(act, "add") || !strcmp(act, "inc") || !strcmp(act, "set")) {
        if (!p) { status = 404; err = "Product not found"; }
        else if (qty < 1 || qty > CART_MAX_QTY) { status = 400; err = "Quantity must be between 1 and 10"; }
        else {
            CartNode *ex = cart_find(&s->cart, pid);
            int want = !strcmp(act, "set") ? qty : (ex ? ex->qty : 0) + (!strcmp(act, "inc") ? 1 : qty);
            if (want > CART_MAX_QTY) { status = 400; err = "You can buy at most 10 units of one item"; }
            else if (want > p->stock) { status = 409; err = p->stock > 0 ? "Not enough stock for that quantity" : "Out of stock"; }
            else if (ex) ex->qty = want;
            else if (!cart_add(&s->cart, pid, want)) { status = 400; err = "Cart is full"; }
        }
    } else if (!strcmp(act, "dec")) {
        CartNode *ex = cart_find(&s->cart, pid);
        if (!ex) { status = 404; err = "Item is not in your cart"; }
        else if (ex->qty > 1) ex->qty--;
        else { UndoEntry u = { pid, ex->qty, cart_position(&s->cart, ex) }; undo_push(&s->undo, u); cart_unlink(&s->cart, ex); }
    } else if (!strcmp(act, "remove")) {
        CartNode *ex = cart_find(&s->cart, pid);
        if (!ex) { status = 404; err = "Item is not in your cart"; }
        else { UndoEntry u = { pid, ex->qty, cart_position(&s->cart, ex) }; undo_push(&s->undo, u); cart_unlink(&s->cart, ex); }
    } else if (!strcmp(act, "undo")) {
        UndoEntry u;
        if (undo_pop(&s->undo, &u) != 0) { status = 400; err = "Nothing to undo"; }
        else if (!cart_insert_at(&s->cart, u.pos, u.product_id, u.qty)) { status = 409; err = "Could not restore that item"; }
    } else if (!strcmp(act, "clear")) {
        cart_clear(&s->cart); s->undo.top = 0;
    } else { status = 400; err = "Unknown cart action"; }

    if (err) send_err(fd, status, err);
    else { storage_save_carts(); SB sb; sb_init(&sb); emit_cart(&sb, s, coupon); send_json(fd, 200, &sb); sb_free(&sb); }
    json_free(j);
}
static void h_pincode(int fd, Req *rq) {
    char pin[16]; qget(rq->query, "pin", pin, sizeof pin);
    if (!all_digits(pin, 6)) { send_err(fd, 400, "Pincode must be exactly 6 digits"); return; }
    const char *state = NULL; int hub = hub_for_pincode(pin, &state);
    if (hub < 0) { send_err(fd, 404, "We do not deliver to this pincode yet"); return; }
    RouteInfo ri; graph_shortest(WAREHOUSE_HUB, hub, &ri);
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"pincode\":\"");  sb_puts(&sb, pin); sb_puts(&sb, "\",\"city\":"); sb_json_str(&sb, hub_name(hub));
    sb_puts(&sb, ",\"state\":"); sb_json_str(&sb, state);
    sb_printf(&sb, ",\"distance_km\":%.0f,\"eta_days\":%d}", ri.distance_km, eta_days_for(ri.distance_km));
    send_json(fd, 200, &sb); sb_free(&sb);
}
static void emit_addresses(SB *sb, UserRec *u) {
    sb_puts(sb, "{\"addresses\":[");
    for (int i = 0; u && i < u->n; i++) {
        AddressRec *a = &u->addr[i]; if (i) sb_putc(sb, ',');
        sb_printf(sb, "{\"index\":%d,\"name\":", i); sb_json_str(sb, a->name);
        sb_puts(sb, ",\"phone\":"); sb_json_str(sb, a->phone); sb_puts(sb, ",\"pincode\":"); sb_json_str(sb, a->pincode);
        sb_puts(sb, ",\"locality\":"); sb_json_str(sb, a->locality); sb_puts(sb, ",\"address\":"); sb_json_str(sb, a->address);
        sb_puts(sb, ",\"city\":"); sb_json_str(sb, a->city); sb_puts(sb, ",\"state\":"); sb_json_str(sb, a->state);
        sb_puts(sb, ",\"type\":"); sb_json_str(sb, a->type); sb_putc(sb, '}');
    }
    sb_puts(sb, "]}");
}
static void h_addresses_get(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    SB sb; sb_init(&sb); emit_addresses(&sb, users_get(s->id, 0)); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_addresses_delete(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    JNode *j = body_json(fd, rq); if (!j) return;
    int idx = (int)json_num(j, "index", -1); json_free(j);
    UserRec *u = users_get(s->id, 0);
    if (!u || idx < 0 || idx >= u->n) { send_err(fd, 404, "Saved address not found"); return; }
    memmove(&u->addr[idx], &u->addr[idx + 1], (size_t)(u->n - idx - 1) * sizeof(AddressRec)); u->n--; users_save();
    SB sb; sb_init(&sb); emit_addresses(&sb, u); send_json(fd, 200, &sb); sb_free(&sb);
}

static void h_checkout(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    if (s->cart.count == 0) { send_err(fd, 400, "Your cart is empty"); return; }
    JNode *j = body_json(fd, rq); if (!j) return;
    AddressRec a; memset(&a, 0, sizeof a); char coupon[24];
    sanitize(a.name, sizeof a.name, json_str(j, "name", ""));
    sanitize(a.phone, sizeof a.phone, json_str(j, "phone", ""));
    sanitize(a.pincode, sizeof a.pincode, json_str(j, "pincode", ""));
    sanitize(a.locality, sizeof a.locality, json_str(j, "locality", ""));
    sanitize(a.address, sizeof a.address, json_str(j, "address", ""));
    sanitize(a.city, sizeof a.city, json_str(j, "city", ""));
    sanitize(a.state, sizeof a.state, json_str(j, "state", ""));
    sanitize(a.type, sizeof a.type, json_str(j, "type", "Home"));
    sanitize(coupon, sizeof coupon, json_str(j, "coupon", ""));
    JNode *sv = json_get(j, "save_address"); int save = sv && sv->type == J_BOOL && sv->num != 0;
    json_free(j);

    SB ferr; sb_init(&ferr); int nerr = 0;
#define FERR(k, m) do { if (nerr++) sb_putc(&ferr, ','); sb_json_str(&ferr, k); sb_putc(&ferr, ':'); sb_json_str(&ferr, m); } while (0)
    if (strlen(a.name) < 2) FERR("name", "Enter the full name of the receiver");
    if (!all_digits(a.phone, 10)) FERR("phone", "Enter a valid 10-digit mobile number");
    const char *zone = NULL; int hub = -1;
    if (!all_digits(a.pincode, 6)) FERR("pincode", "Enter a valid 6-digit pincode");
    else if ((hub = hub_for_pincode(a.pincode, &zone)) < 0) FERR("pincode", "We do not deliver to this pincode yet");
    if (strlen(a.locality) < 2) FERR("locality", "Enter your locality or area");
    if (strlen(a.address) < 5) FERR("address", "Enter the full street address (house no., building, street)");
    if (strcasecmp(a.type, "Home") && strcasecmp(a.type, "Work")) FERR("type", "Choose Home or Work");
    if (nerr) {
        SB sb; sb_init(&sb); sb_puts(&sb, "{\"error\":\"Please fix the highlighted fields\",\"code\":400,\"fields\":{"); sb_puts(&sb, ferr.buf); sb_puts(&sb, "}}");
        send_json(fd, 400, &sb); sb_free(&sb); sb_free(&ferr); return;
    }
    sb_free(&ferr);
    snprintf(a.type, sizeof a.type, "%s", strcasecmp(a.type, "Work") == 0 ? "Work" : "Home");
    if (!a.city[0]) snprintf(a.city, sizeof a.city, "%s", hub_name(hub));
    if (!a.state[0]) snprintf(a.state, sizeof a.state, "%s", zone);

    /* stock check */
    for (CartNode *n = s->cart.head; n; n = n->next) {
        Product *p = catalog_find(&g_cat, n->product_id);
        if (!p || p->stock < n->qty) {
            char m[160]; snprintf(m, sizeof m, "%s is out of stock or has fewer units than in your cart", p ? p->name : "An item");
            send_err(fd, 409, m); return;
        }
    }
    Totals t; compute_totals(s, coupon, &t);
    if (coupon[0] && !t.coupon_ok) { send_err(fd, 400, t.coupon_msg); return; }

    OrderRec r; memset(&r, 0, sizeof r);
    SB items; sb_init(&items); sb_putc(&items, '[');
    for (CartNode *n = s->cart.head; n; n = n->next) {
        Product *p = catalog_find(&g_cat, n->product_id);
        if (n != s->cart.head) sb_putc(&items, ',');
        sb_printf(&items, "{\"id\":%d,\"name\":", p->id); sb_json_str(&items, p->name);
        sb_puts(&items, ",\"image\":"); sb_json_str(&items, p->image);
        sb_printf(&items, ",\"qty\":%d,\"price\":%.2f}", n->qty, p->price);
    }
    sb_putc(&items, ']');
    if (items.len >= sizeof r.items_json) { sb_free(&items); send_err(fd, 400, "Order is too large; remove a few items and try again"); return; }
    snprintf(r.items_json, sizeof r.items_json, "%s", items.buf); sb_free(&items);

    snprintf(r.session, sizeof r.session, "%s", s->id); snprintf(r.name, sizeof r.name, "%s", a.name);
    snprintf(r.phone, sizeof r.phone, "%s", a.phone); snprintf(r.address, sizeof r.address, "%s", a.address);
    snprintf(r.locality, sizeof r.locality, "%s", a.locality); snprintf(r.city, sizeof r.city, "%s", a.city);
    snprintf(r.state, sizeof r.state, "%s", a.state); snprintf(r.pincode, sizeof r.pincode, "%s", a.pincode);
    snprintf(r.addr_type, sizeof r.addr_type, "%s", a.type); snprintf(r.coupon, sizeof r.coupon, "%s", t.coupon_ok ? coupon : "");
    r.subtotal = t.subtotal; r.discount = t.discount; r.gst = t.gst; r.delivery = t.delivery; r.total = t.total;
    RouteInfo ri; graph_shortest(WAREHOUSE_HUB, hub, &ri);          /* Dijkstra on the hub graph */
    r.distance_km = ri.distance_km; r.eta_days = eta_days_for(ri.distance_km);

    Order *o = orders_create(&r);
    if (!o) { send_err(fd, 500, "Could not create the order"); return; }
    o->rec.eta = o->rec.created + (time_t)o->rec.eta_days * 86400;
    for (CartNode *n = s->cart.head; n; n = n->next) { Product *p = catalog_find(&g_cat, n->product_id); if (p) p->stock -= n->qty; }
    cart_clear(&s->cart); s->undo.top = 0;
    if (save) {
        UserRec *u = users_get(s->id, 1);
        if (u) {
            int dup = 0; for (int i = 0; i < u->n; i++) if (!strcmp(u->addr[i].address, a.address) && !strcmp(u->addr[i].pincode, a.pincode)) dup = 1;
            if (!dup) { if (u->n == MAX_SAVED_ADDR) { memmove(&u->addr[0], &u->addr[1], (MAX_SAVED_ADDR - 1) * sizeof(AddressRec)); u->n--; } u->addr[u->n++] = a; }
        }
        users_save();
    }
    storage_save_orders(); storage_save_products(&g_cat); storage_save_carts();
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"ok\":true,\"order\":"); emit_order(&sb, o, 1); sb_putc(&sb, '}');
    send_json(fd, 201, &sb); sb_free(&sb);
}
static void h_track(int fd, Req *rq) {
    char id[32]; qget(rq->query, "id", id, sizeof id);
    Order *o = orders_find_tracking(id);
    if (!o) { send_err(fd, 404, "Tracking ID not found"); return; }
    SB sb; sb_init(&sb); emit_order(&sb, o, 1); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_my_orders(int fd, Req *rq) {
    Session *s = need_session(fd, rq); if (!s) return;
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"orders\":["); int first = 1;
    for (int i = orders_count() - 1; i >= 0; i--) {
        Order *o = orders_at(i); if (strcmp(o->rec.session, s->id)) continue;
        if (!first) sb_putc(&sb, ','); first = 0; emit_order(&sb, o, 0);
    }
    sb_puts(&sb, "]}"); send_json(fd, 200, &sb); sb_free(&sb);
}
static void emit_admin(SB *sb) {
    OrderQueue *q = orders_queue();
    sb_printf(sb, "{\"queue_size\":%d,\"queue\":[", q->size);
    for (Order *o = oq_peek(q); o; o = o->qnext) { if (o != oq_peek(q)) sb_putc(sb, ','); sb_json_str(sb, o->rec.tracking); }
    sb_puts(sb, "],\"orders\":[");
    int shown = 0;
    for (int i = orders_count() - 1; i >= 0 && shown < 100; i--, shown++) { if (shown) sb_putc(sb, ','); emit_order(sb, orders_at(i), 0); }
    sb_puts(sb, "],\"products\":[");
    int ids[CAT_MAX_RESULTS]; IdCollect c = { ids, 0 }; catalog_inorder(&g_cat, collect_ids, &c);
    for (int i = 0; i < c.n; i++) { Product *p = catalog_find(&g_cat, ids[i]); if (i) sb_putc(sb, ','); sb_printf(sb, "{\"id\":%d,\"name\":", p->id); sb_json_str(sb, p->name); sb_printf(sb, ",\"stock\":%d}", p->stock); }
    sb_puts(sb, "]}");
}
static void h_admin_orders(int fd, Req *rq) {
    if (!need_admin(fd, rq)) return;
    SB sb; sb_init(&sb); emit_admin(&sb); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_admin_update(int fd, Req *rq) {
    if (!need_admin(fd, rq)) return;
    JNode *j = body_json(fd, rq); if (!j) return;
    char tid[32]; snprintf(tid, sizeof tid, "%s", json_str(j, "tracking_id", json_str(j, "tracking", "")));
    int target = (int)json_num(j, "stage", -1); json_free(j);
    Order *o = orders_find_tracking(tid);
    if (!o) { send_err(fd, 404, "Tracking ID not found"); return; }
    if (o->rec.stage >= ST_DELIVERED) { send_err(fd, 409, "Order is already delivered"); return; }
    if (o->rec.stage == ST_PLACED) {                       /* strict FIFO: only the queue front may leave the queue */
        Order *front = oq_peek(orders_queue());
        if (front != o) { char m[160]; snprintf(m, sizeof m, "Orders are processed in booking order. Process %s first", front ? front->rec.tracking : "the earlier order"); send_err(fd, 409, m); return; }
        oq_dequeue(orders_queue());
    }
    time_t now = time(NULL);
    if (target < 0) order_advance(o, now);
    else if (order_set_stage(o, target, now) != 0) { send_err(fd, 400, "Stage can only move forward (1-4)"); return; }
    storage_save_orders();
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"ok\":true,\"order\":"); emit_order(&sb, o, 0); sb_putc(&sb, '}'); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_admin_next(int fd, Req *rq) {
    if (!need_admin(fd, rq)) return;
    Order *o = oq_dequeue(orders_queue());
    if (!o) { send_err(fd, 404, "The order queue is empty"); return; }
    order_advance(o, time(NULL)); storage_save_orders();
    SB sb; sb_init(&sb); sb_puts(&sb, "{\"ok\":true,\"order\":"); emit_order(&sb, o, 0); sb_putc(&sb, '}'); send_json(fd, 200, &sb); sb_free(&sb);
}
static void h_admin_stock(int fd, Req *rq) {
    if (!need_admin(fd, rq)) return;
    JNode *j = body_json(fd, rq); if (!j) return;
    int pid = (int)json_num(j, "product_id", 0), stock = (int)json_num(j, "stock", -1); json_free(j);
    Product *p = catalog_find(&g_cat, pid);
    if (!p) { send_err(fd, 404, "Product not found"); return; }
    if (stock < 0 || stock > 100000) { send_err(fd, 400, "Stock must be between 0 and 100000"); return; }
    p->stock = stock; storage_save_products(&g_cat);
    SB sb; sb_init(&sb); emit_product(&sb, p); send_json(fd, 200, &sb); sb_free(&sb);
}

static void api_dispatch(int fd, Req *rq) {
    const char *m = rq->method, *p = rq->path;
    int get = !strcmp(m, "GET"), post = !strcmp(m, "POST");
    if (get && !strcmp(p, "/api/health")) { SB sb; sb_init(&sb); sb_printf(&sb, "{\"status\":\"ok\",\"products\":%d,\"orders\":%d,\"avl_height\":%d}", g_cat.count, orders_count(), catalog_height(&g_cat)); send_json(fd, 200, &sb); sb_free(&sb); }
    else if (get && !strcmp(p, "/api/products")) h_products(fd, rq);
    else if (get && !strcmp(p, "/api/product")) h_product(fd, rq);
    else if (get && !strcmp(p, "/api/search")) h_products(fd, rq);
    else if (get && !strcmp(p, "/api/suggest")) h_suggest(fd, rq);
    else if (get && !strcmp(p, "/api/categories")) h_categories(fd);
    else if (get && !strcmp(p, "/api/history")) h_history(fd, rq);
    else if (get && !strcmp(p, "/api/cart")) h_cart_get(fd, rq);
    else if (post && !strcmp(p, "/api/cart")) h_cart_post(fd, rq);
    else if (get && !strcmp(p, "/api/pincode")) h_pincode(fd, rq);
    else if (get && !strcmp(p, "/api/addresses")) h_addresses_get(fd, rq);
    else if (post && !strcmp(p, "/api/addresses/delete")) h_addresses_delete(fd, rq);
    else if (post && (!strcmp(p, "/api/order/book") || !strcmp(p, "/api/checkout"))) h_checkout(fd, rq);
    else if (get && !strcmp(p, "/api/order/track")) h_track(fd, rq);
    else if (get && !strcmp(p, "/api/orders")) h_my_orders(fd, rq);
    else if (get && !strcmp(p, "/api/admin/orders")) h_admin_orders(fd, rq);
    else if (post && !strcmp(p, "/api/admin/update-status")) h_admin_update(fd, rq);
    else if (post && !strcmp(p, "/api/admin/process-next")) h_admin_next(fd, rq);
    else if (post && !strcmp(p, "/api/admin/stock")) h_admin_stock(fd, rq);
    else send_err(fd, 404, "Unknown API endpoint");
}

/* ---------------- static files ---------------- */
static const char *mime_of(const char *path) {
    const char *e = strrchr(path, '.'); if (!e) return "application/octet-stream";
    if (!strcmp(e, ".html")) return "text/html; charset=utf-8"; if (!strcmp(e, ".css")) return "text/css; charset=utf-8";
    if (!strcmp(e, ".js")) return "application/javascript; charset=utf-8"; if (!strcmp(e, ".svg")) return "image/svg+xml";
    if (!strcmp(e, ".png")) return "image/png"; if (!strcmp(e, ".jpg") || !strcmp(e, ".jpeg")) return "image/jpeg";
    if (!strcmp(e, ".ico")) return "image/x-icon"; if (!strcmp(e, ".json")) return "application/json"; if (!strcmp(e, ".webp")) return "image/webp";
    return "application/octet-stream";
}
static void serve_static(int fd, const char *urlpath) {
    char rel[256];
    snprintf(rel, sizeof rel, "%s", strcmp(urlpath, "/") ? urlpath : "/index.html");
    if (strstr(rel, "..") || strchr(rel, '%') || strchr(rel, '\\') || strstr(rel, "//")) { send_err(fd, 400, "Bad path"); return; }
    char full[600]; snprintf(full, sizeof full, "%s%s", g_web_dir, rel);
    int f = open(full, O_RDONLY); struct stat st;
    if (f < 0 || fstat(f, &st) != 0 || !S_ISREG(st.st_mode)) { if (f >= 0) close(f); send_err(fd, 404, "Page not found"); return; }
    char *buf = malloc((size_t)st.st_size + 1);
    if (!buf) { close(f); send_err(fd, 500, "Out of memory"); return; }
    size_t got = 0; ssize_t r;
    while (got < (size_t)st.st_size && (r = read(f, buf + got, (size_t)st.st_size - got)) > 0) got += (size_t)r;
    close(f);
    const char *mt = mime_of(rel);
    send_resp(fd, 200, mt, buf, got, strstr(mt, "html") ? "no-cache" : "public, max-age=300");
    free(buf);
}

/* ---------------- connection handling ---------------- */
static void handle_conn(int fd) {
    struct timeval tv = { 8, 0 }; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char buf[MAX_HEADER + MAX_BODY + 1]; size_t len = 0; char *hend = NULL;
    while (!hend) {
        if (len >= MAX_HEADER) { send_err(fd, 431, "Headers too large"); return; }
        ssize_t r = recv(fd, buf + len, MAX_HEADER - len, 0);
        if (r <= 0) return;
        len += (size_t)r; buf[len] = 0; hend = strstr(buf, "\r\n\r\n");
    }
    *hend = 0; size_t hlen = (size_t)(hend - buf) + 4;
    Req rq; memset(&rq, 0, sizeof rq);
    char target[600] = "";
    if (sscanf(buf, "%7s %599s", rq.method, target) != 2) { send_err(fd, 400, "Malformed request line"); return; }
    char *qm = strchr(target, '?'); if (qm) { *qm = 0; snprintf(rq.query, sizeof rq.query, "%s", qm + 1); }
    snprintf(rq.path, sizeof rq.path, "%s", target);

    long clen = 0; int chunked = 0;
    for (char *line = strstr(buf, "\r\n"); line; line = strstr(line + 2, "\r\n")) {
        char *l = line + 2;
        if (!strncasecmp(l, "Content-Length:", 15)) { char *e; clen = strtol(l + 15, &e, 10); if (clen < 0) clen = -1; }
        else if (!strncasecmp(l, "Transfer-Encoding:", 18)) chunked = 1;
        else if (!strncasecmp(l, "X-Session:", 10)) { char *v = l + 10; while (*v == ' ') v++; size_t n = strcspn(v, "\r\n"); snprintf(rq.session, sizeof rq.session, "%.*s", (int)(n < 47 ? n : 47), v); }
        else if (!strncasecmp(l, "X-Admin-Key:", 12)) { char *v = l + 12; while (*v == ' ') v++; size_t n = strcspn(v, "\r\n"); snprintf(rq.admin_key, sizeof rq.admin_key, "%.*s", (int)(n < 63 ? n : 63), v); }
    }
    if (chunked) { send_err(fd, 411, "Chunked bodies are not supported; send Content-Length"); return; }
    if (clen < 0 || clen > MAX_BODY) { send_err(fd, 413, "Request body too large (limit 16 KB)"); return; }
    size_t have = len - hlen;
    memmove(buf, buf + hlen, have);      /* body now starts at buf[0] */
    while (have < (size_t)clen) {
        ssize_t r = recv(fd, buf + have, (size_t)clen - have, 0);
        if (r <= 0) { send_err(fd, 400, "Incomplete request body"); return; }
        have += (size_t)r;
    }
    buf[clen] = 0; rq.body = buf; rq.body_len = (size_t)clen;

    if (!strcmp(rq.method, "OPTIONS")) { send_resp(fd, 204, "text/plain", "", 0, "no-store"); return; }
    if (!strncmp(rq.path, "/api/", 5)) {
        pthread_mutex_lock(&g_lock); api_dispatch(fd, &rq); pthread_mutex_unlock(&g_lock);
    } else if (!strcmp(rq.method, "GET") || !strcmp(rq.method, "HEAD")) serve_static(fd, rq.path);
    else send_err(fd, 405, "Method not allowed");
}
static void *conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg; handle_conn(fd); close(fd);
    __sync_fetch_and_sub(&g_conns, 1); return NULL;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    const char *port_s = getenv("PORT"), *dd = getenv("DATA_DIR"), *wd = getenv("WEB_DIR"), *ak = getenv("ADMIN_KEY"), *seed = getenv("SEED_FILE");
    int port = port_s ? atoi(port_s) : 8080; if (port <= 0 || port > 65535) port = 8080;
    if (wd) snprintf(g_web_dir, sizeof g_web_dir, "%s", wd);
    if (ak && *ak) snprintf(g_admin_key, sizeof g_admin_key, "%s", ak);
    if (storage_init(dd ? dd : "data") != 0) { fprintf(stderr, "cannot use data dir\n"); return 1; }
    catalog_init(&g_cat); orders_init();
    int np = storage_seed_products(&g_cat, seed ? seed : "data/seed_products.json");
    if (np <= 0) { fprintf(stderr, "no products loaded (seed file missing?)\n"); return 1; }
    int no = storage_load_orders(), nu = users_load(), nc = storage_load_carts();
    printf("ShopEasy: %d products (AVL height %d), %d orders, %d queued, %d users, %d carts\n", g_cat.count, catalog_height(&g_cat), no < 0 ? 0 : no, orders_queue()->size, nu < 0 ? 0 : nu, nc < 0 ? 0 : nc);

    int srv = socket(AF_INET, SOCK_STREAM, 0); int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr; memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_ANY); addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(srv, 128) != 0) { perror("bind/listen"); return 1; }
    printf("Listening on http://0.0.0.0:%d  (admin key from ADMIN_KEY env)\n", port); fflush(stdout);
    for (;;) {
        int c = accept(srv, NULL, NULL); if (c < 0) { if (errno == EINTR) continue; continue; }
        if (g_conns >= MAX_CONN) { send_err(c, 503, "Server busy, retry shortly"); close(c); continue; }
        __sync_fetch_and_add(&g_conns, 1);
        pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &at, conn_thread, (void *)(intptr_t)c) != 0) { __sync_fetch_and_sub(&g_conns, 1); close(c); }
        pthread_attr_destroy(&at);
    }
}
