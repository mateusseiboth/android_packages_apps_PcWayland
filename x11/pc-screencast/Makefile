# pc-screencast, built in the X11 bundle's Fedora container (../build_in_container.sh, which installs it as
# pc-screencast.bin behind a launcher) and on a host to check it compiles. Needs libpipewire-0.3.
#   make [OUT=build]
CXX ?= c++
OUT ?= build
CXXFLAGS ?= -O2 -g -Wall -Wextra -Werror -std=c++20
PKGS := libpipewire-0.3
# PipeWire's headers are C, warned about as system headers are not.
override CXXFLAGS += $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(PKGS)))
LIBS := $(shell pkg-config --libs $(PKGS))
SOURCES := $(wildcard *.cc)
HEADERS := $(wildcard *.h)

$(OUT)/pc-screencast: $(SOURCES) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES) $(LIBS)

clean:
	rm -rf $(OUT)

.PHONY: clean
