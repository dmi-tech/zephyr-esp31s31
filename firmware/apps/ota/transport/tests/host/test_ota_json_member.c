/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <string.h>

#include <ota_json_member.h>

static void expect_object(const char *json, const char *expected)
{
	const char *object = NULL;
	size_t length = 0U;

	assert(otafleet_json_extract_top_level_object_member(json, strlen(json), "manifest",
							     &object, &length) == 0);
	assert(length == strlen(expected));
	assert(memcmp(object, expected, length) == 0);
}

static void test_braces_and_escaped_quotes_are_content(void)
{
	static const char json[] = "{\"note\":\"brace { and escaped quote \\\" are content\","
				   "\"manifest\":{\"signed\":\"brace } and escaped \\\" quote\"},"
				   "\"tail\":[\"[\",\"]\"]}";
	static const char expected[] = "{\"signed\":\"brace } and escaped \\\" quote\"}";

	expect_object(json, expected);
}

static void test_top_level_member_is_not_confused_with_nested_member(void)
{
	static const char json[] = "{\"route\":{\"manifest\":{\"wrong\":true}},"
				   "\"manifest\":{\"right\":true}}";

	expect_object(json, "{\"right\":true}");
}

static void test_escaped_or_duplicate_member_is_rejected(void)
{
	const char *object = NULL;
	size_t length = 0U;

	assert(otafleet_json_extract_top_level_object_member(
		       "{\"man\\u0069fest\":{\"bad\":true}}",
		       strlen("{\"man\\u0069fest\":{\"bad\":true}}"), "manifest", &object,
		       &length) == -ENOENT);
	assert(otafleet_json_extract_top_level_object_member(
		       "{\"manifest\":{\"first\":true},\"manifest\":{\"second\":true}}",
		       strlen("{\"manifest\":{\"first\":true},\"manifest\":{\"second\":true}}"),
		       "manifest", &object, &length) == -EBADMSG);
}

int main(void)
{
	test_braces_and_escaped_quotes_are_content();
	test_top_level_member_is_not_confused_with_nested_member();
	test_escaped_or_duplicate_member_is_rejected();
	return 0;
}
