# Makefile – OS 2026W Übungsblatt 1 (POSIX threads)
#
#   make             release build (-O2)        -> build/release/<prog>   (use these for timing)
#   make debug       debug build (-O0 -g)       -> build/debug/<prog>     (valgrind, gdb)
#   make tsan        ThreadSanitizer (-O1 -g)   -> build/tsan/<prog>      (never time these)
#   make test        release build + functional test suite (tests/run_tests.sh)
#   make tsan-test   TSan build + TSan runs of every program (tests/run_sanitizers.sh tsan)
#   make sanitize    TSan + valgrind memcheck/helgrind/drd (tests/run_sanitizers.sh all)
#   (programs: counter buffer bank barrier_test grid)
#   make deadlock-demo  A3 naive lock order demo + ordered control (tests/deadlock_demo.sh; NOT in `make test`)
#   make check-tools list the available tools
#   make clean
#
# Note: on kernels with high mmap ASLR entropy (e.g. WSL2 6.x) TSan binaries abort with
# "unexpected memory mapping". All TSan runs therefore go through $(SETARCH), which disables ASLR
# for that one process.

# Use gcc unless CC is given on the command line or in the environment (make CC=clang).
ifeq ($(origin CC),default)
CC      := gcc
endif

# EXTRA_CFLAGS: e.g. `make clean && make EXTRA_CFLAGS=-DSPIN_SEQCST` builds the A5 spinlock and spin
# barrier with memory_order_seq_cst everywhere (baseline). `make clean` first: flags are not tracked.
EXTRA_CFLAGS ?=
BASE_CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -Werror -pthread -D_POSIX_C_SOURCE=200809L $(EXTRA_CFLAGS)
CFLAGS_release := $(BASE_CFLAGS) -O2
CFLAGS_debug   := $(BASE_CFLAGS) -O0 -g
CFLAGS_tsan    := $(BASE_CFLAGS) -O1 -g -fsanitize=thread -fno-omit-frame-pointer
LDFLAGS_release := -pthread -lm
LDFLAGS_debug   := -pthread -lm
LDFLAGS_tsan    := -pthread -fsanitize=thread -lm

SETARCH := setarch $(shell uname -m) -R
export SETARCH

BUILD := build
MODES := release debug tsan

# Programs and the modules (src/<name>.c) each one is linked from.
PROGS := counter buffer bank barrier_test grid
counter_MODS := counter common spinlock
buffer_MODS  := buffer bounded_buffer common
bank_MODS    := bank accounts common
barrier_test_MODS := barrier_test barrier spin_barrier common
grid_MODS    := grid barrier spin_barrier common

# ---------------------------------------------------------------------------------------------

.PHONY: all release debug tsan test tsan-test sanitize deadlock-demo check-tools clean
all: release

release: $(addprefix $(BUILD)/release/,$(PROGS))
debug:   $(addprefix $(BUILD)/debug/,$(PROGS))
tsan:    $(addprefix $(BUILD)/tsan/,$(PROGS))

# $(1) = mode: object rule and build directory.
define MODE_RULES
$(BUILD)/$(1)/%.o: src/%.c | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS_$(1)) -MMD -MP -c $$< -o $$@
$(BUILD)/$(1):
	mkdir -p $$@
endef

# $(1) = mode, $(2) = program: link rule.
define PROG_RULES
$(BUILD)/$(1)/$(2): $(patsubst %,$(BUILD)/$(1)/%.o,$($(2)_MODS))
	$$(CC) $$^ -o $$@ $$(LDFLAGS_$(1))
endef

$(foreach m,$(MODES),$(eval $(call MODE_RULES,$(m))))
$(foreach m,$(MODES),$(foreach p,$(PROGS),$(eval $(call PROG_RULES,$(m),$(p)))))

-include $(wildcard $(BUILD)/*/*.d)

test: release
	bash tests/run_tests.sh

tsan-test: tsan
	bash tests/run_sanitizers.sh tsan

sanitize: tsan debug
	bash tests/run_sanitizers.sh all

deadlock-demo: release debug
	bash tests/deadlock_demo.sh

check-tools:
	@printf 'gcc:       '; if command -v gcc >/dev/null; then gcc --version 2>/dev/null | head -n1; else echo no; fi
	@printf 'clang:     '; if command -v clang >/dev/null; then clang --version 2>/dev/null | head -n1; else echo no; fi
	@printf 'valgrind:  '; (valgrind --version 2>/dev/null) || echo no
	@printf 'gdb:       '; if command -v gdb >/dev/null; then gdb --version 2>/dev/null | head -n1; else echo no; fi
	@printf 'python3:   '; (python3 -c 'import sys, matplotlib; print(sys.version.split()[0], "matplotlib", matplotlib.__version__)' 2>/dev/null) || echo 'no (or no matplotlib)'
	@printf 'pandoc:    '; if command -v pandoc >/dev/null; then pandoc --version 2>/dev/null | head -n1; else echo no; fi
	@printf 'xelatex:   '; if command -v xelatex >/dev/null; then xelatex --version 2>/dev/null | head -n1; else echo no; fi
	@printf 'TSan:      '; tmp=$$(mktemp -d) && printf 'int main(void){return 0;}\n' > $$tmp/t.c && \
	  if $(CC) -fsanitize=thread $$tmp/t.c -o $$tmp/t 2>/dev/null; then \
	    if $$tmp/t 2>/dev/null; then echo yes; \
	    elif $(SETARCH) $$tmp/t 2>/dev/null; then echo 'yes (needs setarch -R)'; \
	    else echo 'compiles, but does not run'; fi; \
	  else echo no; fi; rm -rf $$tmp
	@printf 'CPUs:      '; nproc

clean:
	rm -rf $(BUILD)
