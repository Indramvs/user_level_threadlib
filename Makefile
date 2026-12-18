# Compiler and flags
CXX=g++
CXXFLAGS=-Wall -Wextra -O2 -g

# Object files
OBJ=main.o thread.o

# Default target
all: mythreads threadtest threadbench

# Link step
mythreads: $(OBJ)
	$(CXX) $(CXXFLAGS) -o mythreads $(OBJ)

# Tests
threadtest: test.o thread.o
	$(CXX) $(CXXFLAGS) -o threadtest test.o thread.o

# Benchmarks
threadbench: bench.o thread.o
	$(CXX) $(CXXFLAGS) -o threadbench bench.o thread.o

main.o test.o bench.o thread.o: thread.h

test: threadtest
	./threadtest

bench: threadbench
	./threadbench

# Run the demo and the quick tests under valgrind memcheck
valgrind: mythreads threadtest
	valgrind --leak-check=full --error-exitcode=1 ./mythreads
	valgrind --leak-check=full --error-exitcode=1 ./threadtest quick

# Cleanup
clean:
	rm -f *.o mythreads threadtest threadbench

.PHONY: all test valgrind bench clean
