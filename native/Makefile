# Host build and tests of the compositor. The device build uses Android.bp.
#   make test     build and run every tests/test_*.cc
# core/ is plain C++; wl/ needs the host's libwayland-server and libwayland-client (tests drive the
# compositor with a real client); keymap tests compile the generated keymaps with the host's libxkbcommon.
# android/ is never built here (tools/typecheck_native.sh checks it against the tree's headers).
#   make memcheck  the same tests under valgrind (leaks and invalid accesses fail the run)

CXX ?= c++
BUILD := build
# -fno-rtti as on Android: the platform builds C++ without RTTI.
CXXFLAGS ?= -O1 -g -Wall -Wextra -Werror -std=c++20 -fno-rtti
override CXXFLAGS += -Wno-missing-field-initializers -I. -I$(BUILD)/gen
SCANNER := wayland-scanner
PROTOCOLS := $(wildcard ../protocol/*.xml)
GEN_HEADERS := $(patsubst ../protocol/%.xml,$(BUILD)/gen/%-server-protocol.h,$(PROTOCOLS)) \
               $(patsubst ../protocol/%.xml,$(BUILD)/gen/%-client-protocol.h,$(PROTOCOLS))
GEN_SOURCES := $(patsubst ../protocol/%.xml,$(BUILD)/gen/%-protocol.c,$(PROTOCOLS))
GEN_OBJECTS := $(GEN_SOURCES:.c=.o)
SOURCES := $(wildcard core/*.cc wl/*.cc) $(filter-out tests/test_%.cc,$(wildcard tests/*.cc))
OBJECTS := $(patsubst %.cc,$(BUILD)/obj/%.o,$(SOURCES))
HEADERS := $(wildcard core/*.h wl/*.h tests/*.hh)
PKGS := wayland-server wayland-client xkbcommon
LIBS := $(shell pkg-config --libs $(PKGS))
TESTS := $(patsubst tests/%.cc,$(BUILD)/%,$(wildcard tests/test_*.cc))

all: test

$(BUILD)/gen:
	mkdir -p $@

$(BUILD)/gen/%-server-protocol.h: ../protocol/%.xml | $(BUILD)/gen
	$(SCANNER) server-header $< $@

$(BUILD)/gen/%-client-protocol.h: ../protocol/%.xml | $(BUILD)/gen
	$(SCANNER) client-header $< $@

$(BUILD)/gen/%-protocol.c: ../protocol/%.xml | $(BUILD)/gen
	$(SCANNER) private-code $< $@

$(BUILD)/gen/%-protocol.o: $(BUILD)/gen/%-protocol.c
	$(CC) -c -O1 -g -o $@ $<

$(BUILD)/obj/%.o: %.cc $(HEADERS) $(GEN_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(BUILD)/test_%: $(BUILD)/obj/tests/test_%.o $(OBJECTS) $(GEN_OBJECTS)
	$(CXX) -o $@ $^ $(LIBS)

test: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== $$t"; $$t; done

memcheck: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== $$t"; valgrind -q --error-exitcode=1 --leak-check=full \
		--errors-for-leak-kinds=definite --suppressions=tests/valgrind.supp $$t > /dev/null; done

clean:
	rm -rf $(BUILD)

.PHONY: all test memcheck clean
