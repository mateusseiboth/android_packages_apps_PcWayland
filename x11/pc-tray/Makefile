# pc-tray, built in the X11 bundle's Fedora container (../build_in_container.sh) and on a host to check it
# compiles. Needs libsystemd (sd-bus), libwayland-client and wayland-scanner.
#   make [PROTOCOL_DIR=../../protocol] [OUT=build]
CXX ?= c++
PROTOCOL_DIR ?= ../../protocol
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := libsystemd wayland-client
override CXXFLAGS += -I$(OUT) $(shell pkg-config --cflags $(PKGS))
LIBS := $(shell pkg-config --libs $(PKGS))
SOURCES := $(wildcard *.cc)

$(OUT)/pc-tray: $(SOURCES) $(wildcard *.h) $(OUT)/pc-tray-v1-client-protocol.h $(OUT)/pc-tray-v1-protocol.o
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES) $(OUT)/pc-tray-v1-protocol.o $(LIBS)

include protocol.mk
