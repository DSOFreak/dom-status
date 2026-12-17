# SPDX-License-Identifier: MIT
CC ?= cc
CFLAGS ?= -O2 -g
NODE ?= node
prefix ?= /usr
bindir ?= $(prefix)/bin

BUILD ?= build
SOURCES = main.c dom.c proc.c sample.c ui.c
HEADERS = $(wildcard src/*.h)
OWN_CFLAGS = -std=c11 -D_GNU_SOURCE -Wall -Wextra
SANITIZE = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all

all: dom-status

dom-status: $(SOURCES:%.c=$(BUILD)/%.o)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD)/%.o: src/%.c $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(OWN_CFLAGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: dom-status
	install -d $(DESTDIR)$(bindir)
	install -m 0755 dom-status $(DESTDIR)$(bindir)/dom-status

# Both test programs use AddressSanitizer and UndefinedBehaviorSanitizer
$(BUILD)/unit: tests/unit.c src/dom.c src/proc.c src/sample.c src/ui.c $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(OWN_CFLAGS) $(SANITIZE) -Isrc -o $@ $(filter %.c,$^) -lm

$(BUILD)/dom-status-asan: $(SOURCES:%=src/%) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(OWN_CFLAGS) $(SANITIZE) -o $@ $(filter %.c,$^)

test: test-unit test-protocol

test-unit: $(BUILD)/unit
	$(BUILD)/unit tests/data

# Needs Node.js 24 or newer
test-protocol: $(BUILD)/dom-status-asan
	$(NODE) --disable-warning=ExperimentalWarning --test tests/*.test.ts

clean:
	rm -rf $(BUILD) dom-status

.PHONY: all install test test-unit test-protocol clean
