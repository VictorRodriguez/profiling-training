FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY server.c .
RUN gcc -O2 -g -Wall -Wextra -fno-omit-frame-pointer -pthread server.c -o /trade_server

FROM debian:bookworm-slim
COPY --from=build /trade_server /usr/local/bin/trade_server
ENTRYPOINT ["/usr/local/bin/trade_server"]
CMD ["bad"]
