/* SPDX-License-Identifier: MIT */
/*
 * The line protocol of /dev/dom.
 *
 * Commands are collected in a buffer and written together by dom_flush(): one
 * system call per update instead of one per line. Texts and attributes are
 * remembered, so setting the same value again sends nothing.
 */
#ifndef DOM_H
#define DOM_H

#include <stdbool.h>
#include <stddef.h>

#define DOM_LINE 8192 /* longest line, with its newline */

struct dom_memory;

struct dom {
	int fd;
	bool failed; /* the page is gone; nothing is sent any more */
	char out[2 * DOM_LINE];
	size_t out_length;
	char in[DOM_LINE];
	size_t in_length;
	bool in_skip; /* dropping the rest of a line that was too long */
	struct dom_memory *memory;
};

void dom_init(struct dom *dom, int fd);
void dom_free(struct dom *dom);

/* Send one line. The format must not produce text from outside: use dom_set(). */
__attribute__((format(printf, 2, 3))) void dom_send(struct dom *dom, const char *format, ...);

/*
 * Send "COMMAND VALUE", for example "text cpu" and "12 %", unless the same
 * command had the same value last time. The value may hold any bytes.
 */
void dom_set(struct dom *dom, const char *command, const char *value);

void dom_flush(struct dom *dom);

/*
 * Read once and call `handle` for each complete line. Returns false when the
 * page has closed the connection.
 */
bool dom_receive(struct dom *dom, void (*handle)(void *context, char *line), void *context);

/*
 * Make any bytes fit for the last field of a line: escape backslash and
 * newline, replace other control characters, invalid UTF-8 and characters that
 * change the direction of text. Returns the length.
 */
size_t dom_escape(char *out, size_t size, const char *text);

#endif
