/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <string.h>
#include "lesson_store.h"

static const char *const files[][3] = {
    {"DMIWORDS.BIN", "DMIWORDS.TMP", "DMIWORDS.BAK"},
    {"PROGRESS.BIN", "PROGRESS.TMP", "PROGRESS.BAK"}
};

static bool valid_entries(const uint8_t *data, size_t size)
{
    if (size < 20 || (size - 20) % 20) return false;
    for (size_t i = 16; i < size - 4; i += 20) {
        if (!data[i] || !memchr(data + i, 0, PROGRESS_WORD_MAX)) return false;
        for (size_t j = 16; j < i; j += 20)
            if (!strcmp((const char *)data + i, (const char *)data + j)) return false;
    }
    return true;
}

int lesson_restore(struct lesson_store *s, struct lesson *book,
                   int (*find)(const char *),
                   int (*read)(const char *, uint32_t, void *, size_t),
                   int (*write)(const char *, const void *, size_t))
{
    s->saves = 0;
    s->writable = false;
    for (unsigned legacy = 0; legacy < 2; ++legacy) {
        bool damaged = false;
        for (unsigned i = 0; i < 3; ++i) {
            int n = read(files[legacy][i], 0, s->buf, sizeof s->buf);
            if (n == -ENOENT) continue;
            if (n < 0) return n;
            if (n > PROGRESS_MAX_BYTES || !valid_entries(s->buf, n) ||
                progress_load(book, find, &s->saves, s->buf, n) < 0) {
                damaged = true;
                continue;
            }
            if (!legacy && i) return -EROFS;
            if (legacy) {
                /* Preserve all RPG1 entries on import, including retired cards. */
                int err = write(files[0][0], s->buf, n);
                if (err) return err;
            }
            s->writable = true;
            return 0;
        }
        if (damaged) return -EBADMSG;
    }
    s->writable = true;
    return 0;
}

int lesson_commit(struct lesson_store *s, const struct lesson *book,
                  const char *(*word)(int),
                  int (*write)(const char *, const void *, size_t))
{
    if (!s->writable) return -EROFS;
    uint32_t next = s->saves;
    int n = progress_save(book, word, &next, s->buf, PROGRESS_MAX_BYTES);
    if (n < 0) return -EOVERFLOW;
    int err = write(files[0][0], s->buf, n);
    if (!err) s->saves = next;
    else s->writable = false;
    return err;
}
