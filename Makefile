########################################################
# make        build ./platerunner
# make test   build and run the tests
# make web    rebuild web/platerunner.html (needs emscripten)
# make clean  remove build output
########################################################
CXX      := g++
#CXX := clang++

# Use the first for release, the second for debugging
CXXFLAGS := -O3 -Wall -Wextra -std=c++17 -pthread
#CXXFLAGS := -g -Wall -Wextra -std=c++17 -pthread -fsanitize=address,undefined

EXEC     := platerunner
TESTEXEC := tests/tests.out
LIBOBJS  := src/Stats.o src/Sim.o src/Pitches.o
OBJS     := src/Main.o $(LIBOBJS)
TESTOBJS := tests/tests.o $(LIBOBJS)

.PHONY : all test web clean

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

# The page runs the same engine as the terminal game, compiled to JavaScript,
# with the stats and teams embedded so that it is one file.
WEBSRCS := web/bridge.cpp src/Stats.cpp src/Sim.cpp src/Pitches.cpp
web/engine.js : $(WEBSRCS) $(wildcard src/*.h)
	emcc -O2 -std=c++17 -fexceptions -Isrc $(WEBSRCS) -o $@ \
	  -sWASM=0 -sENVIRONMENT=web -sMODULARIZE -sEXPORT_NAME=PlateRunnerEngine \
	  -sALLOW_MEMORY_GROWTH --memory-init-file 0 \
	  -sFORCE_FILESYSTEM -sEXPORTED_RUNTIME_METHODS=cwrap,FS

web : web/engine.js
	for f in data/*.csv teams/*.txt; do \
	  echo "<script type=\"text/plain\" data-file=\"$$f\">"; cat $$f; echo "</script>"; \
	done > web/files.tmp
	sed -e '/@ENGINE@/{r web/engine.js' -e 'd}' -e '/@FILES@/{r web/files.tmp' -e 'd}' \
	  web/page.html > web/platerunner.html
	$(RM) web/files.tmp

clean :
	$(RM) $(EXEC) $(TESTEXEC) src/*.o src/*.d tests/*.o tests/*.d

-include $(OBJS:.o=.d) $(TESTOBJS:.o=.d)
