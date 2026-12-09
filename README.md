# ShopEasy – Online Shopping Cart and Order Tracking System

A Flipkart-inspired store whose backend is a single C program. Every core feature is built on a hand-written data structure.

## Run it locally

```bash
make            # builds ./shopeasy  (add USE_SQLITE=1 to mirror data into SQLite; needs libsqlite3-dev)
make test       # runs the C unit tests (test_dsa.c)
ADMIN_KEY=choose-a-secret ./shopeasy
# open http://localhost:8080
```

Environment variables: `PORT` (8080), `DATA_DIR` (`data`), `WEB_DIR` (`frontend`), `SEED_FILE` (`data/seed_products.json`), `ADMIN_KEY` (`admin123`, change it).

## Deploy (get a public link)

**Render:** push this folder to GitHub, then New → Blueprint (uses `render.yaml`). Render gives you `https://shopeasy-xxxx.onrender.com`.
**Railway:** New Project → Deploy from GitHub repo (it detects the Dockerfile). Add `ADMIN_KEY` under Variables, then Generate Domain.
**Google Cloud Run:** `gcloud run deploy shopeasy --source . --allow-unauthenticated --set-env-vars ADMIN_KEY=choose-a-secret`
**AWS EC2:** `docker build -t shopeasy . && docker run -d -p 80:8080 -e ADMIN_KEY=choose-a-secret -v shop-data:/var/lib/shopeasy shopeasy`

Free tiers use temporary disks, so orders reset on redeploy unless you attach a persistent volume at `/var/lib/shopeasy`.

## Where each data structure is used

| Feature | Structure | File |
|---|---|---|
| Product lookup by ID | AVL tree, O(log n) | `catalog.c` |
| Category, keyword search, suggestions | Hash table with chaining | `catalog.c` |
| Shopping cart | Doubly linked list | `cart.c` |
| Undo remove, recently viewed | Stacks (LIFO) | `cart.c` |
| Order processing | FIFO linked queue | `orders.c` |
| Shipment stages | Singly linked list | `orders.c` |
| Delivery distance and ETA | Dijkstra on a 16-hub graph | `orders.c` |
| Persistence | Binary `.dat` files (atomic write), optional SQLite mirror | `storage.c` |

`cJSON.c/.h` is a small JSON parser and builder written for this project, so there are no third-party dependencies.

## API

| Method | Path | Notes |
|---|---|---|
| GET | `/api/products?category=&sort=&q=` | sort: `price_asc`, `price_desc`, `rating` |
| GET | `/api/search?q=` , `/api/suggest?q=` | search results and typeahead |
| GET | `/api/product?id=` | also records a "recently viewed" entry |
| GET/POST | `/api/cart` | actions: `add`, `inc`, `dec`, `set`, `remove`, `undo`, `clear` |
| GET | `/api/pincode?pin=` | city, state, distance and ETA |
| GET | `/api/addresses`, POST `/api/addresses/delete` | saved addresses |
| POST | `/api/order/book` (alias `/api/checkout`) | validates, books and enqueues |
| GET | `/api/order/track?id=` | live status |
| GET | `/api/orders` | the shopper's own orders |
| POST | `/api/admin/update-status`, `/api/admin/process-next`, `/api/admin/stock`; GET `/api/admin/orders` | need `X-Admin-Key` |

Shoppers are identified by an `X-Session` header (a random ID the browser creates). Coupons: `SAVE10`, `FLAT200`, `NEWUSER`. GST is 18%. Delivery is free on orders of ₹499 or more.

## cURL examples

```bash
B=http://localhost:8080; S="X-Session: demo-session-12345678"
curl "$B/api/search?q=galaxy"
curl -H "$S" -X POST $B/api/cart -d '{"action":"add","product_id":101,"qty":1}'
curl -H "$S" -X POST $B/api/cart -d '{"action":"remove","product_id":101}'
curl -H "$S" -X POST $B/api/cart -d '{"action":"undo"}'
curl -H "$S" "$B/api/cart?coupon=NEWUSER"
curl "$B/api/pincode?pin=110001"
curl -H "$S" -X POST $B/api/checkout -d '{"name":"Asha Rao","phone":"9876543210","pincode":"560001","locality":"MG Road","address":"12 Church Street","type":"Home","coupon":"NEWUSER"}'
curl "$B/api/order/track?id=SHP-2026-XXXX"
curl -H "X-Admin-Key: $ADMIN_KEY" -X POST $B/api/admin/process-next
curl -H "X-Admin-Key: $ADMIN_KEY" -X POST $B/api/admin/update-status -d '{"tracking_id":"SHP-2026-XXXX"}'
```

Error cases: `400` validation, `401` admin key, `404` unknown tracking ID, `409` out of stock or FIFO violation, `413` body over 16 KB.

## Browser test cases (run at 390 px and 1366 px wide)

1. Home loads 30 skeleton-then-real cards; category bar filters; sort by price and rating works.
2. Typing "phil" shows suggestions; Enter opens results.
3. Open a product, Add to cart: toast appears and the cart badge increments. Buy now goes to checkout.
4. Cart: +/− quantity, Remove then Undo restores the item in its original position, `NEWUSER` shows a coupon discount.
5. Checkout with empty fields shows five inline errors; entering pincode `400001` fills Mumbai / Maharashtra.
6. Place order: confirmation shows `SHP-YYYY-XXXX`; Track order shows a stepper at "Order Placed".
7. Admin (`#/admin`): the queue lists orders oldest first; "Pack next order" moves the first one; trying to advance a later order first returns a 409 message. The tracker page updates within 15 seconds.
8. Track page with `SHP-2026-ABCD` shows "Invalid Tracking ID — Please check and try again". Stop the server to see the offline banner.

## Security notes

Bounded `snprintf`/`strncpy` everywhere, 8 KB header and 16 KB body limits, path traversal and `%` in static paths rejected, text fields stripped of `< > " ' \` ; { } $ |`, JSON output escapes `< > &`, a Content-Security-Policy blocks inline scripts, and storage uses no SQL string building. There is no payment gateway (cash on delivery only) and no user accounts or passwords; shoppers are identified by a browser-generated session ID.
