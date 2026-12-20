CXXFLAGS = -std=gnu++17 -O0 -g0 -fPIC -DNDEBUG -Ilibmetasim/include -Ilibrtsim/include -Irtsim/cmdarg/include/public -Irtsim/cmdarg/include/private $(shell python3-config --includes) -pthread -MMD -MP
LDLIBS = $(shell python3-config --ldflags --embed) -pthread -Wl,-rpath,$(shell python3-config --prefix)/lib
SOURCES := $(shell find libmetasim librtsim rtsim -name '*.cpp' -o -name '*.cc')
OBJS := $(addsuffix .o,$(SOURCES))
KERNEL := librtsim/mrtkernel.cpp
SCHED := librtsim/scheduler/gpfp_asap_block_scheduler.cpp
VARIANTS := aff rebind fast limit cpubench

.PHONY: all
all: build/rtsim/rtsim $(addprefix build/rtsim/,$(VARIANTS))

build/rtsim/rtsim: $(OBJS)
	mkdir -p $(@D)
	$(CXX) -o $@ $^ $(LDLIBS)

# Patch private copies. All variants start from the same unmodified sources.
librtsim/mrt_aff.cxx: $(KERNEL) ../affinity.patch
librtsim/mrt_rebind.cxx: $(KERNEL) ../rebind.patch
build/fast.cxx: $(SCHED) ../fast.patch
build/limit.cxx: $(SCHED) ../limit.patch
librtsim/mrt_aff.cxx librtsim/mrt_rebind.cxx build/fast.cxx build/limit.cxx:
	mkdir -p $(@D)
	patch --batch --silent -o $@ $< < $(word 2,$^)

build/cpubench.cxx: $(SCHED) build/fast.cxx build/limit.cxx ../bench.py
	python ../bench.py

%.cpp.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@
%.cc.o: %.cc
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/cpubench.o: OPT = -O2
build/aff.o: librtsim/mrt_aff.cxx
build/rebind.o: librtsim/mrt_rebind.cxx
build/fast.o: build/fast.cxx
build/limit.o: build/limit.cxx
build/cpubench.o: build/cpubench.cxx
$(addprefix build/,$(addsuffix .o,$(VARIANTS))):
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(OPT) -c $< -o $@

# Keep the baseline link order and replace just the modified translation unit.
define variant
build/rtsim/$(1): $(subst $(2).o,build/$(1).o,$(OBJS))
	mkdir -p $$(@D)
	$$(CXX) -o $$@ $$^ $$(LDLIBS)
endef
$(foreach v,aff rebind,$(eval $(call variant,$(v),$(KERNEL))))
$(foreach v,fast limit cpubench,$(eval $(call variant,$(v),$(SCHED))))
-include $(OBJS:.o=.d) $(addprefix build/,$(addsuffix .d,$(VARIANTS)))
.DELETE_ON_ERROR:
