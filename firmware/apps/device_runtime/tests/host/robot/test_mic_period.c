/* SPDX-License-Identifier: Apache-2.0 */
#include "mic_period.h"
#include <assert.h>
#include <string.h>

static int attempts, aborts, delays, clocks, reads, fail_at, fail_write, fail_start, err;
static bool stop;

static int open_codec(const char **stage)
{
	++attempts;
	*stage = "CODEC";
	return attempts <= fail_start ? err : 0;
}
static void reset_codec(void) { ++aborts; }
static int feed(const int16_t *pcm)
{
	assert(!pcm);
	return ++clocks == fail_write ? err : 0;
}
static int receive(int16_t *pcm)
{
	++reads;
	if (reads == fail_at) return err;
	*pcm = reads;
	return 0;
}
static bool cancelled(const void *flag) { return *(const bool *)flag; }
static void pause_retry(void) { ++delays; }
static int last_warm;
static void settled(const int16_t *p, size_t n) { assert(n == 1); last_warm = *p; }
static const struct mic_port port = {
	open_codec, reset_codec, feed, receive, cancelled, pause_retry, settled
};
static const char *where;
static int16_t pcm[2];
static int period(int settle, int retries)
{
	return mic_period(&port, &stop, pcm, 1, 2, settle, retries, &where);
}

int main(void)
{
	/* Last half lost before delivery. Restart at warm-up, discard stale samples. */
	err = -EAGAIN;
	fail_at = 4;
	assert(period(2, 1) == 0 && attempts == 2 && aborts == 1 && delays == 1);
	assert(pcm[0] == 7 && pcm[1] == 8 && clocks == reads);
	assert(last_warm == 6);
	/* Never restart or re-submit a frame once the turn has begun. */
	fail_at = 10;
	assert(period(0, 3) == err && attempts == 2 && aborts == 2 && delays == 1);
	assert(!strcmp(where, "MIC RX"));
	err = -EIO;
	fail_write = clocks + 1;
	assert(period(2, 0) == err && aborts == 3 && !strcmp(where, "WARM TX"));
	fail_start = attempts + 2;
	assert(period(1, 1) == err && delays == 2 && !strcmp(where, "CODEC"));
	assert(attempts == 5 && aborts == 3);
	err = -EMSGSIZE;
	fail_at = reads + 1;
	assert(period(1, 3) == err && attempts == 6 && !strcmp(where, "WARM RX"));
	assert(aborts == 4 && delays == 2);
	stop = true;
	assert(period(1, 3) == -ECANCELED && attempts == 6 && aborts == 4);
	assert(period(0, 3) == -ECANCELED && attempts == 6 && aborts == 5);
	return 0;
}
