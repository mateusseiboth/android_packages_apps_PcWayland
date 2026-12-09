# pc-notifications, built in the X11 bundle's Fedora container (../build_in_container.sh) and on a host to
# check it compiles. Needs libsystemd (sd-bus); shares pc-tray's icon lookup.
#   make [OUT=build]
CXX ?= c++
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := libsystemd
override CXXFLAGS += -I../pc-tray $(shell pkg-config --cflags $(PKGS))
LIBS := $(shell pkg-config --libs $(PKGS))
SOURCES := $(wildcard *.cc) ../pc-tray/icon_files.cc
HEADERS := $(wildcard *.h) ../pc-tray/icon_files.h ../pc-tray/compositor.h ../pc-tray/bus.h ../pc-tray/sealed_fd.h

$(OUT)/pc-notifications: $(SOURCES) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES) $(LIBS)

clean:
	rm -rf $(OUT)

.PHONY: clean
