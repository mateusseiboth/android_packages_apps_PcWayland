# pc-portal, built in the X11 bundle's Fedora container (../build_in_container.sh) and on a host to check it
# compiles. Needs libsystemd (sd-bus); shares pc-notifications' bridge client and JSON.
#   make [OUT=build]
CXX ?= c++
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := libsystemd
override CXXFLAGS += -I. -I../pc-notifications
SOURCES := $(wildcard *.cc) ../pc-notifications/bridge.cc ../pc-notifications/json.cc
HEADERS := $(wildcard *.h) ../pc-notifications/bridge.h ../pc-notifications/json.h

$(OUT)/pc-portal: $(SOURCES) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(PKGS)) -o $@ $(SOURCES) $(shell pkg-config --libs $(PKGS))

clean:
	rm -rf $(OUT)

.PHONY: clean
