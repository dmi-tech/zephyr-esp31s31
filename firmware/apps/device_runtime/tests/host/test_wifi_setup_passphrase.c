/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

bool otafleet_wifi_setup_password_valid(const char password[33]);

int main(void)
{
	char value[33] = "Test!56789";
	assert(otafleet_wifi_setup_password_valid(value));
	memset(value, 'a', 32);
	value[32] = 0;
	assert(otafleet_wifi_setup_password_valid(value));
	memset(value, 0, sizeof(value));
	memcpy(value, "test1234", 8);
	assert(otafleet_wifi_setup_password_valid(value));
	value[7] = 0;
	assert(!otafleet_wifi_setup_password_valid(value));
	value[7] = '\n';
	assert(!otafleet_wifi_setup_password_valid(value));
	value[7] = 127;
	assert(!otafleet_wifi_setup_password_valid(value));
	value[7] = (char)0x80;
	assert(!otafleet_wifi_setup_password_valid(value));
	value[7] = '4';
	value[32] = 'x';
	assert(!otafleet_wifi_setup_password_valid(value));
	memset(value, 'a', sizeof(value));
	assert(!otafleet_wifi_setup_password_valid(value));
	assert(!otafleet_wifi_setup_password_valid(NULL));
	puts("AP passphrase boundaries and zero padding passed");
}
