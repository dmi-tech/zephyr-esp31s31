/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_PROFILE_RUNTIME_H_
#define OTAFLEET_ESP32S3_PROFILE_RUNTIME_H_

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_profile_start(void);
bool otafleet_profile_is_healthy(void);

/* A product source supplied through ESP32S3_APPLICATION_SOURCE overrides this
 * weak hook. It must return after starting its own worker(s).
 */
int otafleet_business_application_start(void);
bool otafleet_business_application_is_healthy(void);
bool otafleet_business_application_health_vote_available(void);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_PROFILE_RUNTIME_H_ */
