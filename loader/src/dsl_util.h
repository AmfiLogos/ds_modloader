// dsl_util.h - shared internal helpers for the loader core and UI (not part of the module SDK).
#pragma once
#include <stddef.h>

/* Escape s for a JSON string body (" and \, plus control chars < 0x20 as \u00xx). Always NUL-terminated when n > 0. */
void dsl_util_jesc(char *out, size_t n, const char *s);

/* Read up to max bytes of path into a NUL-terminated malloc'd buffer (NULL on error).
   If got != NULL, stores bytes read. If reject_oversize != 0 and file size > max, returns NULL. */
char *dsl_util_slurp(const char *path, size_t max, size_t *got, int reject_oversize);

/* Atomically write data (n bytes) or text to path via <path>.tmp-<pid> + rename.
   do_fsync != 0 flushes to disk before close. Returns 0 on success, -1 on error (old file stays). */
int dsl_util_put_file(const char *path, const void *data, size_t n, int do_fsync);
int dsl_util_put_text(const char *path, const char *text, int do_fsync);

/* Format local wall time as YYYYMMDD-HHMMSS into out[n]. */
void dsl_util_stamp(char *out, size_t n);

/* Decode an IL2CPP System.String (UTF-16, len @+0x10, chars @+0x14) to UTF-8 in out[cap]. */
void dsl_util_utf8_of(const void *il2cpp_str, char *out, size_t cap);

/* Create directory path and any missing parent directories (handles both '/' and '\\'). */
void dsl_util_mkdirs(const char *path);

/* Monotonic clock in seconds (CLOCK_MONOTONIC). */
double dsl_util_now_s(void);
