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

REFINC := -Itests/ref_shim/include -include tests/ref_shim/sim_clock.h
$(BUILD)/ref_cc.o: ../cc/uet_cc_st.c tests/ref_shim/sim_clock.h | $(BUILD)
	$(CC) -std=gnu99 -O2 -w $(REFINC) -I../cc -c $< -o $@

$(BUILD)/ref_ccc.o: tests/ref_shim/ref_ccc.c $(wildcard include/*.h) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/test_all: $(LIBOBJS) $(BUILD)/toml.o $(TOBJS) $(BUILD)/ref_cc.o $(BUILD)/ref_ccc.o | $(BUILD)
	$(CC) $^ -lm -o $@

test: $(BUILD)/test_all $(BUILD)/mp_sim
	./$(BUILD)/test_all
	bash tests/test_repro.sh

clean:
	rm -rf $(BUILD)
