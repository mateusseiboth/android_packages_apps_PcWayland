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

$(OUT)/pc-tray-v1-client-protocol.h: $(PROTOCOL_DIR)/pc-tray-v1.xml
	@mkdir -p $(OUT)
	wayland-scanner client-header $< $@

$(OUT)/pc-tray-v1-protocol.c: $(PROTOCOL_DIR)/pc-tray-v1.xml
	@mkdir -p $(OUT)
	wayland-scanner private-code $< $@

$(OUT)/pc-tray-v1-protocol.o: $(OUT)/pc-tray-v1-protocol.c
	$(CC) -c -O2 -o $@ $<

clean:
	rm -rf $(OUT)

.PHONY: clean
