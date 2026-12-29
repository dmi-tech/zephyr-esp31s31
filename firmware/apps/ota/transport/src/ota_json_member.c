/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_json_member.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define OTAFLEET_JSON_MAX_NESTING 64U

static bool whitespace(char character)
{
	return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}
static void skip_whitespace(const char **cursor, const char *limit)
{
	while (*cursor < limit && whitespace(**cursor)) {
		++*cursor;
	}
}

static int scan_string(const char **cursor, const char *limit, const char **content,
		       size_t *content_length, bool *has_escape)
{
	const char *start;
	bool escaped = false;
	bool escaped_content = false;

	if (*cursor >= limit || **cursor != '"') {
		return -EBADMSG;
	}
	start = ++*cursor;
	while (*cursor < limit) {
		const unsigned char character = (unsigned char)**cursor;

		if (character < 0x20U) {
			return -EBADMSG;
		}
		if (escaped) {
			escaped = false;
			++*cursor;
			continue;
		}
		if (character == '\\') {
			escaped = true;
			escaped_content = true;
			++*cursor;
			continue;
		}
		if (character == '"') {
			if (content != NULL) {
				*content = start;
			}
			if (content_length != NULL) {
				*content_length = (size_t)(*cursor - start);
			}
			if (has_escape != NULL) {
				*has_escape = escaped_content;
			}
			++*cursor;
			return 0;
		}
		++*cursor;
	}
	return -EBADMSG;
}

static int scan_compound(const char **cursor, const char *limit)
{
	char closing[OTAFLEET_JSON_MAX_NESTING];
	size_t depth = 0U;

	if (*cursor >= limit || (**cursor != '{' && **cursor != '[')) {
		return -EBADMSG;
	}
	for (;;) {
		char character;

		if (*cursor >= limit) {
			return -EBADMSG;
		}
		character = **cursor;
		if (character == '"') {
			int result = scan_string(cursor, limit, NULL, NULL, NULL);

			if (result != 0) {
				return result;
			}
			continue;
		}
		if (character == '{' || character == '[') {
			if (depth >= (sizeof(closing) / sizeof(closing[0]))) {
				return -E2BIG;
			}
			closing[depth++] = character == '{' ? '}' : ']';
			++*cursor;
			continue;
		}
		if (character == '}' || character == ']') {
			if (depth == 0U || character != closing[depth - 1U]) {
				return -EBADMSG;
			}
			--depth;
			++*cursor;
			if (depth == 0U) {
				return 0;
			}
			continue;
		}
		if ((unsigned char)character < 0x20U) {
			return -EBADMSG;
		}
		++*cursor;
	}
}

static int skip_value(const char **cursor, const char *limit)
{
	if (*cursor >= limit) {
		return -EBADMSG;
	}
	if (**cursor == '"') {
		return scan_string(cursor, limit, NULL, NULL, NULL);
	}
	if (**cursor == '{' || **cursor == '[') {
		return scan_compound(cursor, limit);
	}
	if (**cursor == ',' || **cursor == '}' || **cursor == ']') {
		return -EBADMSG;
	}
	while (*cursor < limit && !whitespace(**cursor) && **cursor != ',' && **cursor != '}' &&
	       **cursor != ']') {
		++*cursor;
	}
	return 0;
}

int otafleet_json_extract_top_level_object_member(const char *json, size_t json_length,
						  const char *member, const char **object,
						  size_t *object_length)
{
	const char *cursor;
	const char *limit;
	const char *found = NULL;
	size_t found_length = 0U;
	size_t member_length;
	bool found_member = false;

	if (json == NULL || json_length == 0U || member == NULL || member[0] == '\0' ||
	    object == NULL || object_length == NULL) {
		return -EINVAL;
	}
	cursor = json;
	limit = json + json_length;
	member_length = strlen(member);
	skip_whitespace(&cursor, limit);
	if (cursor >= limit || *cursor++ != '{') {
		return -EBADMSG;
	}

	for (;;) {
		const char *key;
		size_t key_length;
		bool key_has_escape;
		bool is_member;
		int result;

		skip_whitespace(&cursor, limit);
		if (cursor >= limit) {
			return -EBADMSG;
		}
		if (*cursor == '}') {
			++cursor;
			break;
		}
		result = scan_string(&cursor, limit, &key, &key_length, &key_has_escape);
		if (result != 0) {
			return result;
		}
		skip_whitespace(&cursor, limit);
		if (cursor >= limit || *cursor++ != ':') {
			return -EBADMSG;
		}
		skip_whitespace(&cursor, limit);
		is_member = !key_has_escape && key_length == member_length &&
			    memcmp(key, member, member_length) == 0;
		if (is_member) {
			const char *value = cursor;

			if (found_member || cursor >= limit || *cursor != '{') {
				return -EBADMSG;
			}
			result = scan_compound(&cursor, limit);
			if (result != 0) {
				return result;
			}
			found = value;
			found_length = (size_t)(cursor - value);
			found_member = true;
		} else {
			result = skip_value(&cursor, limit);
			if (result != 0) {
				return result;
			}
		}
		skip_whitespace(&cursor, limit);
		if (cursor >= limit) {
			return -EBADMSG;
		}
		if (*cursor == ',') {
			++cursor;
			continue;
		}
		if (*cursor == '}') {
			++cursor;
			break;
		}
		return -EBADMSG;
	}
	skip_whitespace(&cursor, limit);
	if (cursor != limit) {
		return -EBADMSG;
	}
	if (!found_member) {
		return -ENOENT;
	}
	*object = found;
	*object_length = found_length;
	return 0;
}
