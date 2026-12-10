MPICC ?= mpicc
OMPFLAGS ?= -fopenmp
CFLAGS ?= -O2 -g -Wall -Wextra -fno-omit-frame-pointer
.PHONY: all run test clean
all: hybrid
hybrid: hybrid.c
	$(MPICC) $(CFLAGS) $(OMPFLAGS) $< -o $@
run: all
	./run.sh good
test: all
	./test.sh
clean:
	rm -f hybrid
