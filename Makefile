CFLAGS=-std=c99 -Wall -Wextra -pedantic -g -Isrc
SRCS=$(wildcard src/*.c)
OBJS=$(SRCS:.c=.o)

mibicc: $(OBJS)
	$(CC) $(CFLAGS) -o mibicc $(OBJS)

$(OBJS): src/mibicc.h

test_helpers.o: test_helpers.c
	$(CC) -c -o test_helpers.o test_helpers.c

test: mibicc test_helpers.o
	./test.sh

clean:
	rm -f mibicc src/*.o *.o *~ tmp*

.PHONY: test clean
