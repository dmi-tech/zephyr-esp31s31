/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "local_story.h"
#include "psram_alloc.h"

static FILE *image;
static size_t allocated;
static int reads, sentences;
static bool cancel;
static enum { GOOD, ABSENT, SHORT_READ, EXTRA, WRONG, REPLACED, NO_MEMORY, STOP } fault;

void *robot_psram_calloc(size_t n, size_t size)
{
    if (fault == NO_MEMORY) return NULL;
    allocated += n * size;
    assert(allocated <= 3584 * 1024);
    return calloc(n, size);
}

void robot_psram_free(void *p)
{
    assert(allocated);
    allocated = 0;
    free(p);
}

int hw_file_part(const char *name, uint32_t off, void *buf, size_t n)
{
    assert(!strcmp(name, "STORY.BIN"));
    if (fault == ABSENT) return -ENOENT;
    assert(fseek(image, off, SEEK_SET) == 0);
    int got = (int)fread(buf, 1, n, image);
    if (fault == SHORT_READ && off == 0) return got - 1;
    if (fault == EXTRA && got == 0) return 1;
    if ((fault == WRONG && off == 0) || (fault == REPLACED && reads > 3642))
        ((unsigned char *)buf)[0] ^= 1;
    if (fault == STOP && reads == 7) cancel = true;
    ++reads;
    return got;
}

static bool stopped(void) { return cancel; }

static void emit(const char *s, unsigned ms)
{
    assert(*s && ms && fault == GOOD);
    puts(s);
    sentences++;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    image = fopen(argv[1], "rb");
    assert(image);
    for (fault = ABSENT; fault <= STOP; fault++) {
        reads = 0;
        int error = local_story(0, stopped, emit);
        assert(error < 0 && !sentences && !allocated);
        if (fault == STOP) assert(error == -ECANCELED && reads == 8);
    }
    fault = GOOD;
    cancel = false;
    reads = 0;
    assert(local_story(0, stopped, emit) == 0 && sentences > 0 && !allocated);
    fclose(image);
    return 0;
}
