########################################################
# make        build ./platerunner
# make test   build and run the tests
# make clean  remove build output
########################################################
CXX      := g++
#CXX := clang++

# Use the first for release, the second for debugging
CXXFLAGS := -O3 -Wall -Wextra -std=c++17 -pthread
#CXXFLAGS := -g -Wall -Wextra -std=c++17 -pthread -fsanitize=address,undefined

EXEC     := platerunner
TESTEXEC := tests/tests.out
LIBOBJS  := src/Stats.o src/Sim.o
OBJS     := src/Main.o $(LIBOBJS)
TESTOBJS := tests/tests.o $(LIBOBJS)

.PHONY : all test clean

all : $(EXEC)

$(EXEC) : $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(TESTEXEC) : $(TESTOBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

# -MMD -MP writes header dependencies next to each object file.
%.o : %.cpp
	$(CXX) $(CXXFLAGS) -Isrc -MMD -MP -c $< -o $@

test : $(TESTEXEC)
	./$(TESTEXEC)

clean :
	$(RM) $(EXEC) $(TESTEXEC) src/*.o src/*.d tests/*.o tests/*.d

-include $(OBJS:.o=.d) $(TESTOBJS:.o=.d)
