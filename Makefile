CC = cc
CFLAGS = -Wall -Wextra -std=c11 -O2

wendc: wendc.c runtime.s
	$(CC) $(CFLAGS) wendc.c -o wendc

test: wendc
	./tests/run_tests.sh

clean:
	rm -f wendc tests/*.bin examples/*.bin

.PHONY: test clean
