CXXFLAGS=-std=gnu++17 -O0 -g0 -fPIC -DNDEBUG -Ilibmetasim/include -Ilibrtsim/include -Irtsim/cmdarg/include/public -Irtsim/cmdarg/include/private $(shell python3-config --includes) -pthread -MMD -MP
SOURCES=$(shell find libmetasim librtsim rtsim -name '*.cpp' -o -name '*.cc')
OBJS=$(addsuffix .o,$(SOURCES))
build/rtsim/rtsim: $(OBJS)
	mkdir -p build/rtsim
	$(CXX) -o $@ $^ $(shell python3-config --ldflags --embed) -pthread -Wl,-rpath,$(shell python3-config --prefix)/lib
%.cpp.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@
%.cc.o: %.cc
	$(CXX) $(CXXFLAGS) -c $< -o $@
-include $(OBJS:.o=.d)
