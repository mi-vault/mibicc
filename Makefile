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

selfhost: mibicc
	mkdir -p tmp_self/s2 tmp_self/s3
	for f in $(SRCS); do b=$$(basename $$f .c); ./mibicc $$f -o tmp_self/s2/$$b.s || exit 1; done
	$(CC) -no-pie -z noexecstack tmp_self/s2/*.s -o tmp_self/mibicc2
	for f in $(SRCS); do b=$$(basename $$f .c); ./tmp_self/mibicc2 $$f -o tmp_self/s3/$$b.s || exit 1; diff -u tmp_self/s2/$$b.s tmp_self/s3/$$b.s || exit 1; done
	$(CC) -no-pie -z noexecstack tmp_self/s3/*.s -o tmp_self/mibicc3
	rm -rf tmp_self
	@echo "Self-hosting fixed-point verification passed!"

clean:
	rm -rf mibicc src/*.o *.o *~ tmp*

.PHONY: test selfhost clean
