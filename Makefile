CC     ?= cc
CFLAGS ?= -O2 -std=gnu11 -Wall -Wextra

all: createHash queryHash

createHash: createHash.c common.h
	$(CC) $(CFLAGS) -o $@ createHash.c

queryHash: queryHash.c common.h
	$(CC) $(CFLAGS) -o $@ queryHash.c

test: all
	sh test.sh

clean:
	rm -f createHash queryHash

.PHONY: all test clean
