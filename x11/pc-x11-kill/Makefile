# pc-x11-kill, built in the X11 bundle's Fedora container (../build_in_container.sh). Needs libxcb.
#   make [OUT=build]
CC ?= cc
OUT ?= build
CFLAGS ?= -O2 -g -Wall -Wextra -Werror
override CFLAGS += $(shell pkg-config --cflags xcb)
LIBS := $(shell pkg-config --libs xcb)

$(OUT)/pc-x11-kill: main.c
	mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ main.c $(LIBS)
