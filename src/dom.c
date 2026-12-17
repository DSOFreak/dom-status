/* SPDX-License-Identifier: MIT */
#include "dom.h"

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct dom_memory {
	struct dom_memory *next;
	char *value;
	char command[];
};

void dom_init(struct dom *dom, int fd)
{
	memset(dom, 0, sizeof(*dom));
	dom->fd = fd;
}

void dom_free(struct dom *dom)
{
	while (dom->memory) {
		struct dom_memory *next = dom->memory->next;

		free(dom->memory->value);
		free(dom->memory);
		dom->memory = next;
	}
}

void dom_flush(struct dom *dom)
{
	size_t done = 0;

	while (!dom->failed && done < dom->out_length) {
		ssize_t n = write(dom->fd, dom->out + done, dom->out_length - done);

		if (n > 0)
			done += (size_t)n;
		else if (n == 0 || errno != EINTR)
			dom->failed = true;
	}
	dom->out_length = 0;
}

static void append_line(struct dom *dom, const char *line, size_t length)
{
	if (dom->out_length + length + 1 > sizeof(dom->out))
		dom_flush(dom);
	memcpy(dom->out + dom->out_length, line, length);
	dom->out_length += length;
	dom->out[dom->out_length++] = '\n';
}

void dom_send(struct dom *dom, const char *format, ...)
{
	char line[DOM_LINE];
	va_list arguments;
	int length;

	va_start(arguments, format);
	length = vsnprintf(line, sizeof(line), format, arguments);
	va_end(arguments);
	if (length > 0 && (size_t)length < sizeof(line))
		append_line(dom, line, (size_t)length);
}

/* The length of a valid UTF-8 sequence at `s`, and its character, or 0 */
static size_t utf8(const unsigned char *s, uint32_t *character)
{
	static const uint32_t least[] = { 0, 0, 0x80, 0x800, 0x10000 };
	size_t length = s[0] < 0x80 ? 1 :
			(s[0] & 0xe0) == 0xc0 ? 2 :
			(s[0] & 0xf0) == 0xe0 ? 3 :
			(s[0] & 0xf8) == 0xf0 ? 4 :
						0;
	uint32_t c;

	if (length < 2) {
		*character = s[0];
		return length;
	}
	c = s[0] & (0x7fu >> length);
	for (size_t i = 1; i < length; i++) {
		if ((s[i] & 0xc0) != 0x80) /* also stops at the end of the string */
			return 0;
		c = c << 6 | (s[i] & 0x3f);
	}
	if (c < least[length] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
		return 0;
	*character = c;
	return length;
}

static bool printable(uint32_t c)
{
	return c >= 0x20 && !(c >= 0x7f && c < 0xa0) && c != 0x061c && c != 0x200e &&
	       c != 0x200f && !(c >= 0x2028 && c <= 0x202e) && !(c >= 0x2066 && c <= 0x2069);
}

size_t dom_escape(char *out, size_t size, const char *text)
{
	const unsigned char *s = (const unsigned char *)text;
	size_t length = 0;

	while (*s) {
		uint32_t c;
		size_t step = utf8(s, &c), piece;
		const char *copy = (const char *)s;

		if (!step) {
			step = 1;
			c = 0;
		}
		piece = step;
		if (c == '\\') {
			copy = "\\\\";
			piece = 2;
		} else if (c == '\n') {
			copy = "\\n";
			piece = 2;
		} else if (!printable(c)) {
			copy = "\uFFFD";
			piece = 3;
		}
		if (length + piece >= size)
			break;
		memcpy(out + length, copy, piece);
		length += piece;
		s += step;
	}
	out[length] = '\0';
	return length;
}

void dom_set(struct dom *dom, const char *command, const char *value)
{
	struct dom_memory *entry;
	char line[DOM_LINE];
	size_t length = strlen(command);

	for (entry = dom->memory; entry; entry = entry->next)
		if (!strcmp(entry->command, command))
			break;
	if (entry && entry->value && !strcmp(entry->value, value))
		return;
	if (!entry) {
		entry = calloc(1, sizeof(*entry) + length + 1);
		if (entry) {
			memcpy(entry->command, command, length + 1);
			entry->next = dom->memory;
			dom->memory = entry;
		}
	}
	if (entry) {
		free(entry->value);
		entry->value = strdup(value);
	}

	if (length + 2 > sizeof(line))
		return;
	memcpy(line, command, length);
	line[length++] = ' ';
	length += dom_escape(line + length, sizeof(line) - length, value);
	append_line(dom, line, length);
}

bool dom_receive(struct dom *dom, void (*handle)(void *, char *), void *context)
{
	char *start = dom->in, *end;
	ssize_t n = read(dom->fd, dom->in + dom->in_length, sizeof(dom->in) - dom->in_length);

	if (n < 0)
		return errno == EINTR || errno == EAGAIN;
	if (n == 0)
		return false;
	dom->in_length += (size_t)n;

	while ((end = memchr(start, '\n', dom->in_length - (size_t)(start - dom->in)))) {
		*end = '\0';
		if (!dom->in_skip)
			handle(context, start);
		dom->in_skip = false;
		start = end + 1;
	}
	dom->in_length -= (size_t)(start - dom->in);
	memmove(dom->in, start, dom->in_length);
	if (dom->in_length == sizeof(dom->in)) {
		dom->in_length = 0;
		dom->in_skip = true;
	}
	return true;
}
