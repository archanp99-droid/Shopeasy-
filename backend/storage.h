#ifndef STORAGE_H
#define STORAGE_H
#include "catalog.h"
#include "cart.h"

#define MAX_SAVED_ADDR 5
typedef struct AddressRec {
    char name[64], phone[16], pincode[8], locality[64], address[192], city[48], state[48], type[8];
} AddressRec;
typedef struct UserRec { char session[40]; int n; AddressRec addr[MAX_SAVED_ADDR]; } UserRec;

int  storage_init(const char *data_dir);
int  storage_seed_products(Catalog *c, const char *seed_json_path); /* loads products.dat, else seed JSON */
int  storage_save_products(Catalog *c);
int  storage_save_orders(void);
int  storage_save_carts(void);
int  storage_load_orders(void);
int  storage_load_carts(void);
/* users.dat: saved addresses per session */
UserRec *users_get(const char *session, int create);
int  users_save(void);
int  users_load(void);
void storage_sync_sqlite(void);    /* no-op unless built with USE_SQLITE */
#endif
