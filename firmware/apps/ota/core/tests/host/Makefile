CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic -O2
CPPFLAGS += -I../../include

.PHONY: test clean
test: test_watchdog_policy
	./test_watchdog_policy

test_watchdog_policy: test_watchdog_policy.c ../../src/ota_watchdog_policy.c ../../include/ota_watchdog_policy.h
	$(CC) $(CPPFLAGS) $(CFLAGS) test_watchdog_policy.c ../../src/ota_watchdog_policy.c -o $@

clean:
	$(RM) test_watchdog_policy
