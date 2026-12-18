# Compiler and flags
CXX=g++
CXXFLAGS=-Wall -Wextra -g

# Object files
OBJ=main.o thread.o

# Default target
all: mythreads

# Link step
mythreads: $(OBJ)
	$(CXX) $(CXXFLAGS) -o mythreads $(OBJ)

main.o thread.o: thread.h

# Run under valgrind memcheck
valgrind: mythreads
	valgrind --leak-check=full --show-leak-kinds=all ./mythreads

# Cleanup
clean:
	rm -f *.o mythreads
