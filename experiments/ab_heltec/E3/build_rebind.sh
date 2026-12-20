#!/bin/bash
set -eu
p=librtsim/mrtkernel.cpp
patch --silent -o librtsim/mrt_rebind.cxx "$p" < "$(dirname "$0")/rebind.patch"
g++ -std=gnu++17 -O0 -g0 -fPIC -DNDEBUG -Ilibmetasim/include -Ilibrtsim/include -Irtsim/cmdarg/include/public -Irtsim/cmdarg/include/private $(python3-config --includes) -pthread -c librtsim/mrt_rebind.cxx -o build/rebind.o
g++ -o build/rtsim/rebind $(find libmetasim librtsim rtsim -name '*.cpp' -o -name '*.cc' |sed "s|^$p$|build/rebind|;s|$|.o|") $(python3-config --ldflags --embed) -pthread -Wl,-rpath,$(python3-config --prefix)/lib
