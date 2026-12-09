#include "storage.h"
#include "orders.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

#ifdef USE_SQLITE
#include <sqlite3.h>
static sqlite3 *g_db = NULL;
#endif

static char g_dir[256] = "data";
#define MAGIC 0x53484F50u  /* 'SHOP' */

static void path_of(char *out, size_t n, const char *file) { snprintf(out, n, "%s/%s", g_dir, file); }

/* Write header + count + array atomically (tmp file then rename). */
static int write_records(const char *file, const void *recs, size_t size, unsigned count) {
    char p[300], t[310]; path_of(p, sizeof p, file); snprintf(t, sizeof t, "%s.tmp", p);
    FILE *f = fopen(t, "wb"); if (!f) return -1;
    unsigned hdr[3] = { MAGIC, (unsigned)size, count };
    int ok = fwrite(hdr, sizeof hdr, 1, f) == 1 && (count == 0 || fwrite(recs, size, count, f) == count);
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(t); return -1; }
    return rename(t, p);
}
/* Returns malloc'd array (or NULL with *count=0). -1 on corrupt, 0 on ok/missing. */
static int read_records(const char *file, size_t size, void **recs, unsigned *count) {
    char p[300]; path_of(p, sizeof p, file); *recs = NULL; *count = 0;
    FILE *f = fopen(p, "rb"); if (!f) return 0;
    unsigned hdr[3];
    if (fread(hdr, sizeof hdr, 1, f) != 1 || hdr[0] != MAGIC || hdr[1] != size || hdr[2] > 1000000u) { fclose(f); return -1; }
    if (hdr[2]) {
        *recs = malloc(size * hdr[2]);
        if (!*recs || fread(*recs, size, hdr[2], f) != hdr[2]) { free(*recs); *recs = NULL; fclose(f); return -1; }
    }
    *count = hdr[2]; fclose(f); return 0;
}

int storage_init(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    if (mkdir(g_dir, 0755) != 0 && errno != EEXIST) return -1;
    char probe[300]; path_of(probe, sizeof probe, ".probe");
    FILE *f = fopen(probe, "w"); if (!f) return -1;
    fclose(f); remove(probe);
#ifdef USE_SQLITE
    char dbp[300]; path_of(dbp, sizeof dbp, "shopeasy.db");
    if (sqlite3_open(dbp, &g_db) != SQLITE_OK) { fprintf(stderr, "sqlite open failed\n"); g_db = NULL; }
    else sqlite3_exec(g_db,
        "CREATE TABLE IF NOT EXISTS products(id INTEGER PRIMARY KEY,name TEXT,category TEXT,brand TEXT,price REAL,original_price REAL,rating REAL,stock INTEGER,image TEXT);"
        "CREATE TABLE IF NOT EXISTS orders(order_id INTEGER PRIMARY KEY,tracking_id TEXT UNIQUE,customer_name TEXT,phone TEXT,full_address TEXT,pincode TEXT,items_json TEXT,total REAL,current_stage TEXT,created INTEGER,updated INTEGER);",
        NULL, NULL, NULL);
#endif
    return 0;
}

/* ---------- products ---------- */
static void add_seed(Catalog *c, JNode *arr) {
    for (JNode *it = arr->child; it; it = it->next) {
        Product p; memset(&p, 0, sizeof p);
        p.id = (int)json_num(it, "id", 0);
        snprintf(p.name, sizeof p.name, "%s", json_str(it, "name", ""));
        snprintf(p.category, sizeof p.category, "%s", json_str(it, "category", ""));
        snprintf(p.brand, sizeof p.brand, "%s", json_str(it, "brand", ""));
        snprintf(p.image, sizeof p.image, "%s", json_str(it, "image", ""));
        snprintf(p.desc, sizeof p.desc, "%s", json_str(it, "description", ""));
        p.price = json_num(it, "price", 0); p.original_price = json_num(it, "original_price", p.price);
        p.rating = json_num(it, "rating", 0); p.stock = (int)json_num(it, "stock", 0);
        if (p.id > 0 && p.name[0] && p.price > 0) catalog_insert(c, &p);
    }
}
static void collect_cb(Product *p, void *ud) { Product **w = ud; **w = *p; (*w)++; }

int storage_save_products(Catalog *c) {
    Product *arr = malloc((size_t)(c->count ? c->count : 1) * sizeof *arr); if (!arr) return -1;
    Product *w = arr; catalog_inorder(c, collect_cb, &w);
    int rc = write_records("products.dat", arr, sizeof *arr, (unsigned)c->count);
#ifdef USE_SQLITE
    if (g_db) {
        sqlite3_stmt *st = NULL;
        sqlite3_exec(g_db, "BEGIN", NULL, NULL, NULL);
        if (sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO products VALUES(?,?,?,?,?,?,?,?,?)", -1, &st, NULL) == SQLITE_OK) {
            for (int i = 0; i < c->count; i++) {
                sqlite3_bind_int(st, 1, arr[i].id); sqlite3_bind_text(st, 2, arr[i].name, -1, SQLITE_STATIC);
                sqlite3_bind_text(st, 3, arr[i].category, -1, SQLITE_STATIC); sqlite3_bind_text(st, 4, arr[i].brand, -1, SQLITE_STATIC);
                sqlite3_bind_double(st, 5, arr[i].price); sqlite3_bind_double(st, 6, arr[i].original_price);
                sqlite3_bind_double(st, 7, arr[i].rating); sqlite3_bind_int(st, 8, arr[i].stock);
                sqlite3_bind_text(st, 9, arr[i].image, -1, SQLITE_STATIC);
                sqlite3_step(st); sqlite3_reset(st);
            }
            sqlite3_finalize(st);
        }
        sqlite3_exec(g_db, "COMMIT", NULL, NULL, NULL);
    }
#endif
    free(arr); return rc;
}

int storage_seed_products(Catalog *c, const char *seed_path) {
    Product *recs; unsigned n;
    if (read_records("products.dat", sizeof(Product), (void **)&recs, &n) == 0 && n > 0) {
        for (unsigned i = 0; i < n; i++) catalog_insert(c, &recs[i]);
        free(recs); return (int)n;
    }
    FILE *f = fopen(seed_path, "rb"); if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return -1; }
    char *buf = malloc((size_t)sz + 1); if (!buf) { fclose(f); return -1; }
    size_t rd = fread(buf, 1, (size_t)sz, f); buf[rd] = 0; fclose(f);
    JNode *root = json_parse(buf); free(buf);
    if (!root) return -1;
    JNode *arr = root->type == J_ARR ? root : json_get(root, "products");
    if (arr) add_seed(c, arr);
    json_free(root);
    storage_save_products(c);
    return c->count;
}

/* ---------- orders ---------- */
int storage_save_orders(void) {
    int n = orders_count();
    OrderRec *arr = malloc((size_t)(n ? n : 1) * sizeof *arr); if (!arr) return -1;
    for (int i = 0; i < n; i++) arr[i] = orders_at(i)->rec;
    int rc = write_records("orders.dat", arr, sizeof *arr, (unsigned)n);
    free(arr);
    storage_sync_sqlite();
    return rc;
}
int storage_load_orders(void) {
    OrderRec *recs; unsigned n;
    if (read_records("orders.dat", sizeof(OrderRec), (void **)&recs, &n) != 0) return -1;
    for (unsigned i = 0; i < n; i++) orders_adopt(&recs[i]);
    free(recs); orders_rebuild_queue(); return (int)n;
}
void storage_sync_sqlite(void) {
#ifdef USE_SQLITE
    if (!g_db) return;
    sqlite3_stmt *st = NULL;
    sqlite3_exec(g_db, "BEGIN", NULL, NULL, NULL);
    if (sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO orders VALUES(?,?,?,?,?,?,?,?,?,?,?)", -1, &st, NULL) == SQLITE_OK) {
        for (int i = 0; i < orders_count(); i++) {
            const OrderRec *r = &orders_at(i)->rec;
            sqlite3_bind_int(st, 1, r->order_id); sqlite3_bind_text(st, 2, r->tracking, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 3, r->name, -1, SQLITE_STATIC); sqlite3_bind_text(st, 4, r->phone, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 5, r->address, -1, SQLITE_STATIC); sqlite3_bind_text(st, 6, r->pincode, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 7, r->items_json, -1, SQLITE_STATIC); sqlite3_bind_double(st, 8, r->total);
            sqlite3_bind_text(st, 9, STAGE_NAMES[r->stage], -1, SQLITE_STATIC);
            sqlite3_bind_int64(st, 10, (sqlite3_int64)r->created); sqlite3_bind_int64(st, 11, (sqlite3_int64)r->stage_ts[r->stage]);
            sqlite3_step(st); sqlite3_reset(st);
        }
        sqlite3_finalize(st);
    }
    sqlite3_exec(g_db, "COMMIT", NULL, NULL, NULL);
#endif
}

/* ---------- carts ---------- */
typedef struct { char session[40]; int n; int ids[CART_MAX_ITEMS]; int qty[CART_MAX_ITEMS]; } CartRec;
int storage_save_carts(void) {
    CartRec *arr = calloc((size_t)session_count(), sizeof *arr); if (!arr) return -1;
    unsigned n = 0;
    for (int i = 0; i < session_count(); i++) {
        Session *s = session_at(i); if (!s || s->cart.count == 0) continue;
        CartRec *r = &arr[n++]; snprintf(r->session, sizeof r->session, "%s", s->id);
        for (CartNode *c = s->cart.head; c && r->n < CART_MAX_ITEMS; c = c->next) { r->ids[r->n] = c->product_id; r->qty[r->n] = c->qty; r->n++; }
    }
    int rc = write_records("carts.dat", arr, sizeof *arr, n); free(arr); return rc;
}
int storage_load_carts(void) {
    CartRec *recs; unsigned n;
    if (read_records("carts.dat", sizeof(CartRec), (void **)&recs, &n) != 0) return -1;
    for (unsigned i = 0; i < n; i++) {
        Session *s = session_get(recs[i].session, 1); if (!s) continue;
        for (int k = 0; k < recs[i].n && k < CART_MAX_ITEMS; k++) cart_add(&s->cart, recs[i].ids[k], recs[i].qty[k]);
    }
    free(recs); return (int)n;
}

/* ---------- users.dat (saved addresses) ---------- */
static UserRec *g_users = NULL; static int g_nusers = 0, g_cusers = 0;
UserRec *users_get(const char *session, int create) {
    for (int i = 0; i < g_nusers; i++) if (!strcmp(g_users[i].session, session)) return &g_users[i];
    if (!create) return NULL;
    if (g_nusers == g_cusers) {
        int nc = g_cusers ? g_cusers * 2 : 32; UserRec *nu = realloc(g_users, (size_t)nc * sizeof *nu);
        if (!nu) return NULL;
        g_users = nu; g_cusers = nc;
    }
    UserRec *u = &g_users[g_nusers++]; memset(u, 0, sizeof *u);
    snprintf(u->session, sizeof u->session, "%s", session); return u;
}
int users_save(void) { return write_records("users.dat", g_users, sizeof(UserRec), (unsigned)g_nusers); }
int users_load(void) {
    UserRec *recs; unsigned n;
    if (read_records("users.dat", sizeof(UserRec), (void **)&recs, &n) != 0) return -1;
    free(g_users); g_users = recs; g_nusers = (int)n; g_cusers = (int)n; return (int)n;
}
