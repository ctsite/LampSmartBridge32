# SPDX-License-Identifier: GPL-3.0-or-later
#
# Host tests for the code that needs no hardware.
#
#   make -C test/host              build and run every test
#   make -C test/host test_codec   run one
#
# The codec sources are compiled one by one with the flags below, so a
# warning in any of them fails the build.

CC ?= cc
ROOT := ../..
BUILD := build
# Address and undefined-behaviour checks; `make SANITIZE=` builds without.
SANITIZE ?= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
CFLAGS := -std=c11 -Wall -Wextra -Werror -g -O1 $(SANITIZE)

CODEC_DIR := $(ROOT)/components/lsb_codec
CODEC_SRCS := $(wildcard $(CODEC_DIR)/src/*.c)
CODEC_HDRS := $(wildcard $(CODEC_DIR)/include/*.h $(CODEC_DIR)/src/*.h)
CODEC_OBJS := $(patsubst $(CODEC_DIR)/src/%.c,$(BUILD)/lsb_codec/%.o,$(CODEC_SRCS))

TESTS := test_codec

.PHONY: all clean $(TESTS)
all: $(TESTS)

$(TESTS): %: $(BUILD)/%
	./$(BUILD)/$@

$(BUILD)/lsb_codec/%.o: $(CODEC_DIR)/src/%.c $(CODEC_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(CODEC_DIR)/include -c -o $@ $<

$(BUILD)/test_codec: test_codec.c $(CODEC_OBJS) $(CODEC_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(CODEC_DIR)/include -o $@ test_codec.c $(CODEC_OBJS) -lm

clean:
	$(RM) -r $(BUILD)
