# arqft — Makefile

CC      = gcc
CFLAGS  = -Wall -Wextra -Wpedantic -pthread -O2 -std=c11 -D_POSIX_C_SOURCE=200809L
COMMON  = src/common/queue.c

.PHONY: all clean test

all: sender receiver

sender: src/main_send.c src/sender/sender.c $(COMMON)
	$(CC) $(CFLAGS) $^ -o $@

receiver: src/main_recv.c src/receiver/receiver.c $(COMMON)
	$(CC) $(CFLAGS) $^ -o $@

clean:
	rm -f sender receiver /tmp/rudp_test_*

test: all
	@bash tests/test_transfer.sh
