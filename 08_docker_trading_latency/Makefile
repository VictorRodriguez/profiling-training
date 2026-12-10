CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra -fno-omit-frame-pointer
IMAGE ?= profiling-trading-latency
.PHONY: all build test clean
all: trade_server
trade_server: server.c
	$(CC) $(CFLAGS) -pthread $< -o $@
build:
	docker build -t $(IMAGE) .
test: all
	./test.sh
clean:
	rm -f trade_server
