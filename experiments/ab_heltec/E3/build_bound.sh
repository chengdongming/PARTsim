#!/bin/bash
set -eu
p=librtsim/scheduler/gpfp_asap_block_scheduler.cpp
python "$(dirname "$0")/make_bound.py"
g++ -std=gnu++17 -O0 -g0 -fPIC -DNDEBUG -Ilibmetasim/include -Ilibrtsim/include -Irtsim/cmdarg/include/public -Irtsim/cmdarg/include/private $(python3-config --includes) -pthread -c build/limit.cxx -o build/limit.o
g++ -o build/rtsim/limit $(find libmetasim librtsim rtsim -name '*.cpp' -o -name '*.cc' |sed "s|^$p$|build/limit|;s|$|.o|") $(python3-config --ldflags --embed) -pthread -Wl,-rpath,$(python3-config --prefix)/lib
