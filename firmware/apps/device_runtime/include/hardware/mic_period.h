/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* A NULL clock means the driver supplies BCLK without playback DMA.
 * Otherwise feed one block per read, including warm-up. Never retry a
 * partial utterance or send a partial frame to a caller. */
struct mic_port {
	int (*start)(const char **stage);
	void (*abort)(void);
	int (*clock)(const int16_t *);
	int (*read)(int16_t *);
	bool (*cancelled)(const void *);
	void (*backoff)(void);
	void (*settled)(const int16_t *, size_t);
};

static inline int mic_period(const struct mic_port *port, const void *stop,
			     int16_t *pcm, int samples, int blocks, int settle,
			     int retries, const char **stage)
{
	bool open = true;

	for (int attempt = 0; ; ++attempt) {
		int rc = 0;

		if (port->cancelled(stop)) {
			if (!settle) port->abort();
			return -ECANCELED;
		}
		if (settle) {
			*stage = "MIC START";
			rc = port->start(stage);
			open = rc == 0;
		}
		for (int i = -settle; !rc && i < blocks; ++i) {
			if (port->cancelled(stop)) {
				rc = -ECANCELED;
				break;
			}
			if (port->clock) {
				*stage = i < 0 ? "WARM TX" : "MIC TX";
				rc = port->clock(NULL);
				if (rc) break;
			}
			*stage = i < 0 ? "WARM RX" : "MIC RX";
			rc = port->read(pcm + (i < 0 ? 0 : i * samples));
			if (i == -1 && !rc && port->settled) port->settled(pcm, samples);
		}
		if (!rc) return 0;
		if (open) port->abort();
		if (!settle || attempt >= retries ||
		    (rc != -EIO && rc != -EAGAIN && rc != -ETIMEDOUT)) return rc;
		port->backoff();
	}
}
