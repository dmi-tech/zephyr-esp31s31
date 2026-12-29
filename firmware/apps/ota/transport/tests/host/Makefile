CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic -O2
CPPFLAGS += -I../../include

.PHONY: test clean

test: test_ota_json_member
	./test_ota_json_member

test_ota_json_member: test_ota_json_member.c ../../src/ota_json_member.c ../../include/ota_json_member.h
	$(CC) $(CPPFLAGS) $(CFLAGS) test_ota_json_member.c ../../src/ota_json_member.c -o $@

clean:
	$(RM) test_ota_json_member
