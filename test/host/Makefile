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

PHONE_LINK    := ../../components/phone_link
NOTIFICATIONS := ../../components/notifications
POWER         := ../../components/power
WATCH_CORE    := ../../components/watch_core

BUILD := build

.PHONY: all test clean
all: test

$(BUILD)/test_phone_link: test_phone_link.c check.h $(PHONE_LINK)/gb_protocol.c $(PHONE_LINK)/line_assembler.c \
                          $(PHONE_LINK)/include/gb_protocol.h $(PHONE_LINK)/include/line_assembler.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I$(PHONE_LINK)/include -o $@ test_phone_link.c \
	      $(PHONE_LINK)/gb_protocol.c $(PHONE_LINK)/line_assembler.c $(LDLIBS)

$(BUILD)/test_notifications: test_notifications.c check.h \
                             $(NOTIFICATIONS)/notification_store.c $(NOTIFICATIONS)/display_text.c \
                             $(NOTIFICATIONS)/include/notification_store.h $(NOTIFICATIONS)/include/display_text.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Wno-unused-parameter -I$(NOTIFICATIONS)/include -o $@ test_notifications.c \
	      $(NOTIFICATIONS)/notification_store.c $(NOTIFICATIONS)/display_text.c $(LDLIBS)

$(BUILD)/test_raise: test_raise.c check.h raise_recordings.h \
                     $(POWER)/raise_detector.c $(POWER)/include/raise_detector.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I$(POWER)/include -o $@ test_raise.c $(POWER)/raise_detector.c $(LDLIBS)

# rest.c is the one tested file that calls ESP-IDF, so it builds against stand-ins (stubs/).
$(BUILD)/test_rest: test_rest.c check.h $(wildcard stubs/*.h) $(POWER)/rest.c \
                    $(POWER)/include/rest.h $(POWER)/include/screen.h $(WATCH_CORE)/include/watch_events.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Istubs -I$(POWER)/include -I$(WATCH_CORE)/include -o $@ \
	      test_rest.c $(POWER)/rest.c $(LDLIBS)

# raise_recordings.h is generated from the recording; regenerate it with
#   python3 make_raise_recordings.py > raise_recordings.h

# Runs every test program, even if an earlier one fails, then fails if any did.
$(BUILD)/test_radio_session: test_radio_session.c check.h \
                             $(PHONE_LINK)/radio_session.c $(PHONE_LINK)/radio_session.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I$(PHONE_LINK) -o $@ test_radio_session.c $(PHONE_LINK)/radio_session.c $(LDLIBS)

TESTS := test_phone_link test_notifications test_raise test_rest test_radio_session
test: $(addprefix $(BUILD)/,$(TESTS))
	@status=0; \
	for t in $(TESTS); do \
	    echo "=== $$t"; ./$(BUILD)/$$t || status=1; \
	done; \
	exit $$status

clean:
	rm -rf $(BUILD)
