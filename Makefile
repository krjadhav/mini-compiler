CC = cc
CFLAGS = -Wall -Wextra -std=c11 -O2

wendc: wendc.c
	$(CC) $(CFLAGS) $< -o $@

runtime.o: runtime.c
	$(CC) $(CFLAGS) -c $< -o $@

test: wendc runtime.o
	./tests/run_tests.sh

wasm-test: wendc
	./tests/run_wasm.sh

bench: wendc runtime.o
	./bench/run.sh

clean:
	rm -f wendc runtime.o tests/*.bin tests/*.gen.s examples/*.bin examples/*.gen.s

.PHONY: test wasm-test bench clean
