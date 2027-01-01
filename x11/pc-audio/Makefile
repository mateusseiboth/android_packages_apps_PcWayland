# pc-audio, built in the X11 bundle's Fedora container (../build_in_container.sh, which installs it as pc-audio.bin
# behind a launcher) and on a host to check it compiles. Needs libpipewire-0.3; shares pc-notifications' bridge
# client and JSON.
#   make [OUT=build]
#   make test     the host tests (tests/test_*.cc, with native/tests/check.hh)
CXX ?= c++
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := libpipewire-0.3
# PipeWire's headers are C, warned about as system headers are not.
override CXXFLAGS += -I. -I../pc-notifications $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(PKGS)))
LIBS := $(shell pkg-config --libs $(PKGS))
SOURCES := $(wildcard *.cc) ../pc-notifications/bridge.cc ../pc-notifications/json.cc
HEADERS := $(wildcard *.h) ../pc-notifications/bridge.h ../pc-notifications/json.h
TESTS := $(patsubst tests/%.cc,$(OUT)/%,$(wildcard tests/test_*.cc))

$(OUT)/pc-audio: $(SOURCES) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES) $(LIBS)

$(OUT)/test_tunnels: tests/test_tunnels.cc tunnels.cc tunnels.h ../../native/tests/check.hh
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -I../../native/tests -o $@ tests/test_tunnels.cc tunnels.cc $(LIBS)

$(OUT)/test_idle: tests/test_idle.cc idle.cc idle.h ../../native/tests/check.hh
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -I../../native/tests -o $@ tests/test_idle.cc idle.cc

test: $(TESTS)
	@for t in $(TESTS); do $$t || exit 1; done

clean:
	rm -rf $(OUT)

.PHONY: clean test
