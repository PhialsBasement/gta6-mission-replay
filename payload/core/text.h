/* Bounded string building, and the last error (the payload is single-threaded). */
#ifndef TEXT_H
#define TEXT_H
#include <stddef.h>
#include <stdint.h>

/* dst = the formatted text, cut to fit cap. */
void text_set(char *dst, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* Appends the formatted text to dst, cut to fit cap. */
void text_add(char *dst, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* The 16 bytes as 32 lowercase hex digits; out holds at least 33 bytes. */
void text_hex16(char *out, const uint8_t bytes[16]);

/* Every failing function sets the error and returns -1; the caller shows last_error(). */
void set_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *last_error(void);
#endif
