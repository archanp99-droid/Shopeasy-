# ---- build stage ----
FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends gcc make libc6-dev libsqlite3-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./
COPY backend ./backend
COPY tests ./tests
RUN make USE_SQLITE=1 && make USE_SQLITE=1 test

# ---- runtime stage ----
FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends libsqlite3-0 ca-certificates && rm -rf /var/lib/apt/lists/* \
    && useradd --system --create-home --uid 10001 shop && mkdir -p /var/lib/shopeasy && chown shop /var/lib/shopeasy
WORKDIR /app
COPY --from=build /src/shopeasy /app/shopeasy
COPY frontend /app/frontend
COPY data/seed_products.json /app/data/seed_products.json
ENV PORT=8080 DATA_DIR=/var/lib/shopeasy WEB_DIR=/app/frontend SEED_FILE=/app/data/seed_products.json
# Set a strong ADMIN_KEY in your host's environment settings; the default below is for local demos only.
ENV ADMIN_KEY=admin123
USER shop
EXPOSE 8080
VOLUME ["/var/lib/shopeasy"]
HEALTHCHECK --interval=30s --timeout=3s CMD bash -c 'exec 3<>/dev/tcp/127.0.0.1/${PORT}; printf "GET /api/health HTTP/1.0\r\n\r\n" >&3; grep -q "\"ok\"" <&3' || exit 1
CMD ["/app/shopeasy"]
