/* Exercise the board-owned OTA response parser through a real Zephyr Ztest. */
#include <errno.h>
#include <string.h>

#include <zephyr/ztest.h>

#include <ota_json_member.h>

ZTEST(ota_json_member, test_extracts_only_one_complete_top_level_object)
{
	static const char document[] = "{\"meta\":{\"quoted\":\"\\\\{not-a-boundary}\\\"\"},"
				       "\"command\":{\"id\":7,\"nested\":[true,{\"ok\":false}]}}";
	static const char expected[] = "{\"id\":7,\"nested\":[true,{\"ok\":false}]}";
	const char *object = NULL;
	size_t object_length = 0U;

	zassert_ok(otafleet_json_extract_top_level_object_member(
		document, strlen(document), "command", &object, &object_length));
	zassert_equal(object_length, strlen(expected));
	zassert_mem_equal(object, expected, object_length);
}

ZTEST(ota_json_member, test_rejects_duplicate_scalar_and_malformed_members)
{
	const char *object = NULL;
	size_t object_length = 0U;
	static const char duplicate[] = "{\"command\":{},\"command\":{}}";
	static const char scalar[] = "{\"command\":false}";
	static const char unterminated[] = "{\"command\":{\"id\":7}";

	zassert_equal(otafleet_json_extract_top_level_object_member(
			      duplicate, strlen(duplicate), "command", &object, &object_length),
		      -EBADMSG);
	zassert_equal(otafleet_json_extract_top_level_object_member(
			      scalar, strlen(scalar), "command", &object, &object_length),
		      -EBADMSG);
	zassert_equal(otafleet_json_extract_top_level_object_member(unterminated,
								    strlen(unterminated), "command",
								    &object, &object_length),
		      -EBADMSG);
}

ZTEST_SUITE(ota_json_member, NULL, NULL, NULL, NULL, NULL);
