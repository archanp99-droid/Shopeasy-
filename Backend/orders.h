#ifndef ORDERS_H
#define ORDERS_H
#include <time.h>

#define STAGE_COUNT 5
typedef enum { ST_PLACED, ST_PACKED, ST_SHIPPED, ST_OUT_FOR_DELIVERY, ST_DELIVERED } Stage;
extern const char *STAGE_NAMES[STAGE_COUNT];

/* Plain-old-data record: written verbatim to orders.dat */
typedef struct OrderRec {
    int order_id;
    char tracking[24];
    char session[40];
    char name[64];
    char phone[16];
    char address[192];
    char locality[64];
    char city[48];
    char state[48];
    char pincode[8];
    char addr_type[8];
    char coupon[16];
    char items_json[4096];
    double subtotal, discount, gst, delivery, total;
    int stage;
    time_t created;
    time_t stage_ts[STAGE_COUNT];
    double distance_km;
    int eta_days;
    time_t eta;
} OrderRec;

/* Singly linked list of shipment stages */
typedef struct StageNode { int stage; time_t ts; struct StageNode *next; } StageNode;

typedef struct Order {
    OrderRec rec;
    StageNode *stages;          /* head = Order Placed */
    struct Order *hnext;        /* tracking-id hash chain */
    struct Order *qnext;        /* FIFO queue link */
} Order;

/* FIFO linked queue of orders awaiting processing */
typedef struct { Order *head, *tail; int size; } OrderQueue;
void oq_init(OrderQueue *q);
void oq_enqueue(OrderQueue *q, Order *o);
Order *oq_dequeue(OrderQueue *q);
Order *oq_peek(const OrderQueue *q);

/* Stage list helpers */
StageNode *stages_append(Order *o, int stage, time_t ts);   /* append node at tail */
void stages_rebuild(Order *o);                              /* build list from rec.stage_ts */
void stages_free(Order *o);
int  order_advance(Order *o, time_t now);                   /* next stage; 0 ok, -1 already delivered */
int  order_set_stage(Order *o, int stage, time_t now);      /* only forward moves; fills skipped stages */

/* Order store: dynamic array + hash by tracking id */
void orders_init(void);
Order *orders_create(const OrderRec *tmpl);                 /* assigns id + tracking, enqueues */
Order *orders_find_tracking(const char *tracking);
Order *orders_at(int i);
int orders_count(void);
OrderQueue *orders_queue(void);
Order *orders_adopt(const OrderRec *rec);                   /* used when loading from disk */
void orders_rebuild_queue(void);
void make_tracking_id(int order_id, time_t now, char *out, size_t n);
int tracking_format_ok(const char *s);

/* Delivery graph (Dijkstra) */
#define HUB_COUNT 16
typedef struct { double distance_km; int hops; int route[HUB_COUNT]; int src, dst; } RouteInfo;
const char *hub_name(int idx);
int hub_for_pincode(const char *pin, const char **state_out);   /* -1 if unserviceable */
int graph_shortest(int src, int dst, RouteInfo *out);           /* Dijkstra */
int eta_days_for(double km);
extern const int WAREHOUSE_HUB;
#endif
