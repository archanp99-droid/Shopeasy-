#include "orders.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <float.h>

const char *STAGE_NAMES[STAGE_COUNT] = { "Order Placed", "Packed", "Shipped", "Out for Delivery", "Delivered" };

/* ---------- FIFO queue ---------- */
void oq_init(OrderQueue *q) { q->head = q->tail = NULL; q->size = 0; }
void oq_enqueue(OrderQueue *q, Order *o) {
    o->qnext = NULL;
    if (q->tail) q->tail->qnext = o; else q->head = o;
    q->tail = o; q->size++;
}
Order *oq_dequeue(OrderQueue *q) {
    Order *o = q->head; if (!o) return NULL;
    q->head = o->qnext; if (!q->head) q->tail = NULL;
    o->qnext = NULL; q->size--; return o;
}
Order *oq_peek(const OrderQueue *q) { return q->head; }

/* ---------- stage list ---------- */
StageNode *stages_append(Order *o, int stage, time_t ts) {
    StageNode *n = calloc(1, sizeof *n); if (!n) return NULL;
    n->stage = stage; n->ts = ts;
    if (!o->stages) o->stages = n;
    else { StageNode *t = o->stages; while (t->next) t = t->next; t->next = n; }
    return n;
}
void stages_free(Order *o) { StageNode *n = o->stages; while (n) { StageNode *nx = n->next; free(n); n = nx; } o->stages = NULL; }
void stages_rebuild(Order *o) {
    stages_free(o);
    for (int s = 0; s <= o->rec.stage && s < STAGE_COUNT; s++) stages_append(o, s, o->rec.stage_ts[s]);
}
int order_advance(Order *o, time_t now) {
    if (o->rec.stage >= ST_DELIVERED) return -1;
    o->rec.stage++; o->rec.stage_ts[o->rec.stage] = now;
    stages_append(o, o->rec.stage, now); return 0;
}
int order_set_stage(Order *o, int stage, time_t now) {
    if (stage < 0 || stage >= STAGE_COUNT || stage <= o->rec.stage) return -1;
    while (o->rec.stage < stage) order_advance(o, now);
    return 0;
}

/* ---------- order store ---------- */
#define OHASH 1024
static Order **g_orders = NULL; static int g_n = 0, g_cap = 0, g_next_id = 1;
static Order *g_hash[OHASH];
static OrderQueue g_queue;

static unsigned th(const char *s) { unsigned x = 5381; while (*s) x = x * 33 + (unsigned char)*s++; return x % OHASH; }

void orders_init(void) {
    for (int i = 0; i < g_n; i++) { stages_free(g_orders[i]); free(g_orders[i]); }
    free(g_orders); g_orders = NULL; g_n = g_cap = 0; g_next_id = 1;
    memset(g_hash, 0, sizeof g_hash); oq_init(&g_queue);
}
OrderQueue *orders_queue(void) { return &g_queue; }
int orders_count(void) { return g_n; }
Order *orders_at(int i) { return (i >= 0 && i < g_n) ? g_orders[i] : NULL; }

static Order *store(const OrderRec *rec) {
    if (g_n == g_cap) {
        int nc = g_cap ? g_cap * 2 : 64; Order **na = realloc(g_orders, (size_t)nc * sizeof *na);
        if (!na) return NULL;
        g_orders = na; g_cap = nc;
    }
    Order *o = calloc(1, sizeof *o); if (!o) return NULL;
    o->rec = *rec; g_orders[g_n++] = o;
    unsigned b = th(o->rec.tracking); o->hnext = g_hash[b]; g_hash[b] = o;
    if (o->rec.order_id >= g_next_id) g_next_id = o->rec.order_id + 1;
    return o;
}
Order *orders_adopt(const OrderRec *rec) { Order *o = store(rec); if (o) stages_rebuild(o); return o; }
void orders_rebuild_queue(void) {
    oq_init(&g_queue);
    for (int i = 0; i < g_n; i++) if (g_orders[i]->rec.stage == ST_PLACED) oq_enqueue(&g_queue, g_orders[i]);
}

/* Bijective scramble of the id into 20 bits -> 4 chars from a 32-symbol alphabet: unique per order */
void make_tracking_id(int order_id, time_t now, char *out, size_t n) {
    static const char ALPHA[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    unsigned v = ((unsigned)order_id * 7919u + 12345u) & 0xFFFFFu;
    char code[5];
    for (int i = 3; i >= 0; i--) { code[i] = ALPHA[v & 31u]; v >>= 5; }
    code[4] = 0;
    struct tm tmv; gmtime_r(&now, &tmv);
    snprintf(out, n, "SHP-%d-%s", tmv.tm_year + 1900, code);
}
int tracking_format_ok(const char *s) {
    if (!s || strlen(s) != 13 || strncmp(s, "SHP-", 4) || s[8] != '-') return 0;
    for (int i = 4; i < 8; i++) if (!isdigit((unsigned char)s[i])) return 0;
    for (int i = 9; i < 13; i++) if (!isalnum((unsigned char)s[i])) return 0;
    return 1;
}

Order *orders_create(const OrderRec *tmpl) {
    OrderRec r = *tmpl; time_t now = time(NULL);
    r.order_id = g_next_id; r.created = now; r.stage = ST_PLACED;
    memset(r.stage_ts, 0, sizeof r.stage_ts); r.stage_ts[ST_PLACED] = now;
    make_tracking_id(r.order_id, now, r.tracking, sizeof r.tracking);
    Order *o = store(&r); if (!o) return NULL;
    stages_append(o, ST_PLACED, now);
    oq_enqueue(&g_queue, o); return o;
}
Order *orders_find_tracking(const char *t) {
    if (!tracking_format_ok(t)) return NULL;
    char up[24]; size_t i = 0; for (; t[i] && i < sizeof up - 1; i++) up[i] = (char)toupper((unsigned char)t[i]); up[i] = 0;
    for (Order *o = g_hash[th(up)]; o; o = o->hnext) if (!strcmp(o->rec.tracking, up)) return o;
    return NULL;
}

/* ---------- delivery graph ---------- */
const int WAREHOUSE_HUB = 0;  /* Bengaluru fulfilment centre */
static const char *HUBS[HUB_COUNT] = {
    "Bengaluru", "Mumbai", "Delhi", "Chennai", "Hyderabad", "Kolkata", "Pune", "Ahmedabad",
    "Jaipur", "Lucknow", "Nagpur", "Bhopal", "Guwahati", "Kochi", "Patna", "Chandigarh"
};
static const struct { int a, b, km; } EDGES[] = {
    {0,3,350},{0,4,570},{0,13,550},{0,6,840},{0,1,980},{3,4,630},{3,5,1670},{3,13,700},
    {4,10,500},{4,6,560},{4,1,710},{1,6,150},{1,7,530},{7,8,670},{8,2,280},{2,15,245},
    {2,9,555},{9,14,530},{14,5,580},{5,12,1030},{10,11,350},{11,8,600},{11,2,780},{10,5,1100},{10,6,710}
};
const char *hub_name(int i) { return (i >= 0 && i < HUB_COUNT) ? HUBS[i] : "Unknown"; }

/* pincode first-two-digit ranges -> hub + state (approximation of India Post zones) */
static const struct { int lo, hi, hub; const char *state; } ZONES[] = {
    {11,12,2,"Delhi NCR"},{13,13,15,"Haryana"},{14,16,15,"Punjab"},{17,17,15,"Himachal Pradesh"},{18,19,15,"Jammu & Kashmir"},
    {20,28,9,"Uttar Pradesh"},{30,34,8,"Rajasthan"},{36,39,7,"Gujarat"},{40,40,1,"Maharashtra"},{41,43,6,"Maharashtra"},
    {44,44,10,"Maharashtra"},{45,48,11,"Madhya Pradesh"},{49,49,10,"Chhattisgarh"},{50,53,4,"Telangana"},
    {56,59,0,"Karnataka"},{60,64,3,"Tamil Nadu"},{67,69,13,"Kerala"},{70,74,5,"West Bengal"},{75,77,5,"Odisha"},
    {78,79,12,"Assam & North East"},{80,85,14,"Bihar / Jharkhand"}
};
int hub_for_pincode(const char *pin, const char **state_out) {
    if (!pin || strlen(pin) != 6) return -1;
    for (int i = 0; i < 6; i++) if (!isdigit((unsigned char)pin[i])) return -1;
    int p2 = (pin[0] - '0') * 10 + (pin[1] - '0');
    for (size_t i = 0; i < sizeof ZONES / sizeof ZONES[0]; i++)
        if (p2 >= ZONES[i].lo && p2 <= ZONES[i].hi) { if (state_out) *state_out = ZONES[i].state; return ZONES[i].hub; }
    return -1;
}

int graph_shortest(int src, int dst, RouteInfo *out) {
    if (src < 0 || src >= HUB_COUNT || dst < 0 || dst >= HUB_COUNT) return -1;
    int w[HUB_COUNT][HUB_COUNT]; memset(w, 0, sizeof w);
    for (size_t i = 0; i < sizeof EDGES / sizeof EDGES[0]; i++) { w[EDGES[i].a][EDGES[i].b] = EDGES[i].km; w[EDGES[i].b][EDGES[i].a] = EDGES[i].km; }
    double dist[HUB_COUNT]; int prev[HUB_COUNT], done[HUB_COUNT];
    for (int i = 0; i < HUB_COUNT; i++) { dist[i] = DBL_MAX; prev[i] = -1; done[i] = 0; }
    dist[src] = 0;
    for (int it = 0; it < HUB_COUNT; it++) {
        int u = -1;
        for (int i = 0; i < HUB_COUNT; i++) if (!done[i] && dist[i] != DBL_MAX && (u < 0 || dist[i] < dist[u])) u = i;
        if (u < 0) break;
        done[u] = 1;
        for (int v = 0; v < HUB_COUNT; v++)
            if (w[u][v] && !done[v] && dist[u] + w[u][v] < dist[v]) { dist[v] = dist[u] + w[u][v]; prev[v] = u; }
    }
    if (dist[dst] == DBL_MAX) return -1;
    int tmp[HUB_COUNT], n = 0;
    for (int v = dst; v != -1; v = prev[v]) tmp[n++] = v;
    out->src = src; out->dst = dst; out->distance_km = dist[dst]; out->hops = n;
    for (int i = 0; i < n; i++) out->route[i] = tmp[n - 1 - i];
    return 0;
}
int eta_days_for(double km) { return 1 + (int)((km + 699.0) / 700.0); }  /* 1 day handling + 1 per 700 km */
