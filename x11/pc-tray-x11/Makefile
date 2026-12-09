# pc-tray-x11, built in the X11 bundle's Fedora container (../build_in_container.sh) and on a host to check
# it compiles. Needs libxcb (composite, damage, xfixes, xtest), libwayland-client and wayland-scanner.
#   make [PROTOCOL_DIR=../../protocol] [OUT=build]
CXX ?= c++
PROTOCOL_DIR ?= ../../protocol
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := xcb xcb-composite xcb-damage xcb-xfixes xcb-xtest wayland-client
override CXXFLAGS += -I$(OUT) -I../pc-tray $(shell pkg-config --cflags $(PKGS))
LIBS := $(shell pkg-config --libs $(PKGS))
SOURCES := $(wildcard *.cc) ../pc-tray/compositor.cc

$(OUT)/pc-tray-x11: $(SOURCES) $(wildcard *.h) ../pc-tray/compositor.h ../pc-tray/sealed_fd.h $(OUT)/pc-tray-v1-client-protocol.h $(OUT)/pc-tray-v1-protocol.o
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES) $(OUT)/pc-tray-v1-protocol.o $(LIBS)

include ../pc-tray/protocol.mk
