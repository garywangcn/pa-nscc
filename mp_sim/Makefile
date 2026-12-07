# mp_sim: packet-level simulator for UET on dual-homed hosts.
CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -g -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L
CPPFLAGS = -Iinclude -I../imp_shim
BUILD   := build

SRCS    := $(wildcard src/*.c)
LIBSRCS := $(filter-out src/main.c,$(SRCS))
TOML    := ../imp_shim/tomlc17.c
TSRCS   := $(wildcard tests/*.c)

LIBOBJS := $(LIBSRCS:src/%.c=$(BUILD)/%.o)
TOBJS   := $(TSRCS:tests/%.c=$(BUILD)/t_%.o)

.PHONY: all test clean
all: $(BUILD)/mp_sim

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c $(wildcard include/*.h) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/t_%.o: tests/%.c $(wildcard include/*.h tests/*.h) | $(BUILD)
	$(CC) $(CPPFLAGS) -Itests $(CFLAGS) -c $< -o $@

$(BUILD)/toml.o: $(TOML) | $(BUILD)
	$(CC) $(CPPFLAGS) -std=c99 -O2 -w -c $< -o $@

$(BUILD)/mp_sim: $(LIBOBJS) $(BUILD)/toml.o $(if $(wildcard src/main.c),$(BUILD)/main.o) | $(BUILD)
	$(CC) $^ -lm -o $@

$(BUILD)/test_all: $(LIBOBJS) $(BUILD)/toml.o $(TOBJS) | $(BUILD)
	$(CC) $^ -lm -o $@

test: $(BUILD)/test_all
	./$(BUILD)/test_all

clean:
	rm -rf $(BUILD)
