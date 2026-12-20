#!/bin/bash
set -eu
p=librtsim/mrtkernel.cpp
patch --silent -o librtsim/mrt_aff.cxx "$p" < "$(dirname "$0")/affinity.patch"
g++ -std=gnu++17 -O0 -g0 -fPIC -DNDEBUG -Ilibmetasim/include -Ilibrtsim/include -Irtsim/cmdarg/include/public -Irtsim/cmdarg/include/private $(python3-config --includes) -pthread -c librtsim/mrt_aff.cxx -o build/aff.o
g++ -o build/rtsim/aff $(find libmetasim librtsim rtsim -name '*.cpp' -o -name '*.cc' |sed "s|^$p$|build/aff|;s|$|.o|") $(python3-config --ldflags --embed) -pthread -Wl,-rpath,$(python3-config --prefix)/lib
