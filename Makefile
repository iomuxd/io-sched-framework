CC      := gcc
CFLAGS  := -Wall -Wextra -std=c11 -D_GNU_SOURCE
INCLUDES := -Icommon/include -Idaemon/include -Ilibiosched/include -Ifirmware

BUILDDIR := build

# Daemon
DAEMON_SRCDIR := daemon/src
DAEMON_SRCS := $(DAEMON_SRCDIR)/main.c \
               $(DAEMON_SRCDIR)/client_handler.c \
               $(DAEMON_SRCDIR)/scheduler.c \
               $(DAEMON_SRCDIR)/request_queue.c \
               $(DAEMON_SRCDIR)/serial.c \
               $(DAEMON_SRCDIR)/device_registry.c \
               $(wildcard $(DAEMON_SRCDIR)/policy/*.c)
DAEMON_OBJS := $(patsubst $(DAEMON_SRCDIR)/%.c,$(BUILDDIR)/daemon/%.o,$(DAEMON_SRCS))
DAEMON_TARGET := $(BUILDDIR)/ioschedd

# Client library
LIB_SRCDIR := libiosched/src
LIB_SRCS   := $(LIB_SRCDIR)/iosched.c
LIB_OBJS   := $(patsubst $(LIB_SRCDIR)/%.c,$(BUILDDIR)/libiosched/%.o,$(LIB_SRCS))
LIB_TARGET := $(BUILDDIR)/libiosched.a

# Examples (skip empty placeholder files)
EXAMPLE_SRCS    := $(shell find examples -name '*.c' -not -empty 2>/dev/null)
EXAMPLE_TARGETS := $(patsubst examples/%.c,$(BUILDDIR)/examples/%,$(EXAMPLE_SRCS))

# Host-testable daemon objects shared by the benchmark and unit tests
# (no serial/socket dependencies).
POLICY_OBJS := $(patsubst $(DAEMON_SRCDIR)/%.c,$(BUILDDIR)/daemon/%.o,$(wildcard $(DAEMON_SRCDIR)/policy/*.c))
CORE_OBJS   := $(BUILDDIR)/daemon/request_queue.o \
               $(BUILDDIR)/daemon/device_registry.o \
               $(POLICY_OBJS)

BENCH_TARGET := $(BUILDDIR)/bench/sched_bench
TEST_TARGET  := $(BUILDDIR)/tests/test_runner
SIM_TARGET   := $(BUILDDIR)/sim/bus_sim

.PHONY: all clean bench test sim sweep sweep2

all: $(DAEMON_TARGET) $(LIB_TARGET) $(EXAMPLE_TARGETS)

$(DAEMON_TARGET): $(DAEMON_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILDDIR)/daemon/%.o: $(DAEMON_SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

$(LIB_TARGET): $(LIB_OBJS)
	ar rcs $@ $^

$(BUILDDIR)/libiosched/%.o: $(LIB_SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

$(BUILDDIR)/examples/%: examples/%.c $(LIB_TARGET)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $< $(LIB_TARGET)

# Benchmark: offline policy comparison (links real policy code, no hardware)
bench: $(BENCH_TARGET)

$(BENCH_TARGET): bench/sched_bench.c $(CORE_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $^

# Unit tests: build and run
test: $(TEST_TARGET)
	./$(TEST_TARGET)

$(TEST_TARGET): tests/test_runner.c $(CORE_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $^

# Bus simulation: deterministic FIFO-vs-EDF comparison, no hardware
sim: $(SIM_TARGET)
	./$(SIM_TARGET)

# Load sweep #1 (single critical class): CSV + plot (if matplotlib present)
sweep: $(SIM_TARGET)
	@mkdir -p $(BUILDDIR)/sim
	./$(SIM_TARGET) sweep > $(BUILDDIR)/sim/sweep.csv
	@echo "wrote $(BUILDDIR)/sim/sweep.csv"
	@python3 -c "import matplotlib" 2>/dev/null \
	  && python3 sim/plot_sweep.py $(BUILDDIR)/sim/sweep.csv -o sim/sweep.png \
	  || echo "(install matplotlib for the plot: pip install matplotlib)"

# Load sweep #2 (two critical classes — static priority misranks urgency)
sweep2: $(SIM_TARGET)
	@mkdir -p $(BUILDDIR)/sim
	./$(SIM_TARGET) sweep2 > $(BUILDDIR)/sim/sweep2.csv
	@echo "wrote $(BUILDDIR)/sim/sweep2.csv"
	@python3 -c "import matplotlib" 2>/dev/null \
	  && python3 sim/plot_sweep.py $(BUILDDIR)/sim/sweep2.csv -o sim/sweep2.png --deadline 18 \
	  || echo "(install matplotlib for the plot: pip install matplotlib)"

# Links the real policy code (CORE_OBJS) so the simulation runs the same
# scheduler selectors as the daemon.
$(SIM_TARGET): sim/bus_sim.c $(CORE_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $^ -lm

clean:
	rm -rf $(BUILDDIR)
