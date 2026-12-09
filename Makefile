CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-misleading-indentation -std=gnu11 -pthread
USE_SQLITE ?= 0
LDFLAGS += -lm -pthread
SRC_LIB = backend/catalog.c backend/cart.c backend/orders.c backend/storage.c backend/cJSON.c

ifeq ($(USE_SQLITE),1)
CFLAGS  += -DUSE_SQLITE
LDFLAGS += -lsqlite3
endif

all: shopeasy

shopeasy: backend/main.c $(SRC_LIB)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_dsa: tests/test_dsa.c $(SRC_LIB)
	$(CC) $(CFLAGS) -Ibackend -o $@ $^ $(LDFLAGS)

test: test_dsa
	./test_dsa

run: shopeasy
	./shopeasy

clean:
	rm -f shopeasy test_dsa

.PHONY: all test run clean
