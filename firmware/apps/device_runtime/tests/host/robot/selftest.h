/* SPDX-License-Identifier: Apache-2.0 */
#ifndef DMIS31_ROBOT_SELFTEST_H
#define DMIS31_ROBOT_SELFTEST_H

typedef void (*selftest_out_fn)(const char *line);

/* Prints one [PASS]/[FAIL] line per check; returns the number of failures. */
int selftest_run(selftest_out_fn out);

/* Card reader on the first n synthetic frames of testframe.c. Returns -1 when
 * quirc cannot get its buffers.
 */
int selftest_vision_frames(int n, int *ok, int *wrong, int *missed, int *false_pos);

#endif
