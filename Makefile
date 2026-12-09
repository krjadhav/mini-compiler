CC = cc
CFLAGS = -Wall -Wextra -std=c11 -O2

irukac: irukac.c
	$(CC) $(CFLAGS) $< -o $@

runtime.o: runtime.c
	$(CC) $(CFLAGS) -c $< -o $@

test: irukac runtime.o
	./tests/run_tests.sh

wasm-test: irukac
	./tests/run_wasm.sh

bench: irukac runtime.o
	./bench/run.sh

clean:
	rm -f irukac runtime.o tests/*.bin tests/*.gen.s examples/*.bin examples/*.gen.s

.PHONY: test wasm-test bench clean
