# rakam — C11 phone number parser
# build: make            -> build/librakam.a
# test:  make test
# clean: make clean

CC        ?= clang
AR        ?= ar

ROOT      := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BUILD     := $(ROOT)/build
SRC       := $(ROOT)/src
INC       := $(ROOT)/include
GEN       := $(ROOT)/generated
TESTS     := $(ROOT)/tests

DECODER   := $(abspath $(ROOT)/../decoder)
DEC_INC   := $(DECODER)/include
DEC_LIB   := $(DECODER)/build/libunicode.a

CFLAGS    ?= -std=c11 -O3 -Wall -Wextra -Wpedantic -fPIC
CPPFLAGS  += -I$(INC) -I$(GEN) -I$(DEC_INC)
LDFLAGS   +=
LDLIBS    += $(DEC_LIB) -lm

SRCS      := $(wildcard $(SRC)/*.c)
GEN_SRCS  := $(wildcard $(GEN)/*.c)
OBJS      := $(patsubst $(SRC)/%.c,$(BUILD)/%.o,$(SRCS)) \
             $(patsubst $(GEN)/%.c,$(BUILD)/gen_%.o,$(GEN_SRCS))
DEPS      := $(OBJS:.o=.d)

LIB       := $(BUILD)/librakam.a

.PHONY: all clean test decoder

all: $(LIB)

$(LIB): $(OBJS) | $(BUILD)
	$(AR) rcs $@ $(OBJS)

$(BUILD)/%.o: $(SRC)/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/gen_%.o: $(GEN)/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD):
	mkdir -p $@

decoder:
	$(MAKE) -C $(DECODER)

TEST_BINS := $(BUILD)/test_parse $(BUILD)/test_format $(BUILD)/test_validate $(BUILD)/test_extension $(BUILD)/test_letterphone $(BUILD)/test_leading_zero $(BUILD)/test_out_of_country $(BUILD)/test_api $(BUILD)/test_wrappers $(BUILD)/test_short_numbers $(BUILD)/test_aytf $(BUILD)/test_matcher $(BUILD)/test_bulk
BENCH_BIN := $(BUILD)/bench_sanitize

$(BUILD)/test_%: $(TESTS)/test_%.c $(LIB) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $< $(LIB) $(DEC_LIB) $(LDFLAGS) -o $@

$(BUILD)/bench_%: $(TESTS)/bench_%.c $(LIB) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $< $(LIB) $(DEC_LIB) $(LDFLAGS) -o $@

test: $(TEST_BINS)
	@set -e; for t in $(TEST_BINS); do echo "--- $$t ---"; $$t; done

bench: $(BENCH_BIN)
	$(BENCH_BIN)

clean:
	rm -rf $(BUILD)

-include $(DEPS)
