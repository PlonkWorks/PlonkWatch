# Host-side unit tests: pure-C modules, built and run on the PC (no ESP-IDF).
#
#   make -C test/host          build and run every test (exit code 0 = all passed)
#   make -C test/host clean
#
# Strict flags on purpose, plus AddressSanitizer + UndefinedBehaviorSanitizer,
# so overflows and undefined behaviour fail loudly here instead of on the watch.

CC      ?= cc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O1 -g \
           -fsanitize=address,undefined -fno-omit-frame-pointer
LDLIBS  := -lm

PHONE_LINK := ../../components/phone_link

BUILD := build

.PHONY: all test clean
all: test

$(BUILD)/test_phone_link: test_phone_link.c $(PHONE_LINK)/gb_protocol.c $(PHONE_LINK)/line_assembler.c \
                          $(PHONE_LINK)/include/gb_protocol.h $(PHONE_LINK)/include/line_assembler.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I$(PHONE_LINK)/include -o $@ test_phone_link.c \
	      $(PHONE_LINK)/gb_protocol.c $(PHONE_LINK)/line_assembler.c $(LDLIBS)

test: $(BUILD)/test_phone_link
	./$(BUILD)/test_phone_link

clean:
	rm -rf $(BUILD)
