/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_HTTP_H_
#define OTAFLEET_ESP32S3_OTA_WSS_HTTP_H_
#include <ota_wss_session.h>
#include <zephyr/net/http/client.h>

/* One synchronous HTTP request over an already authenticated WSS session.
 * Invalid arguments retain ownership; a valid call closes the session on all
 * outcomes. Neither request nor callbacks may outlive this call. Its budget
 * can shorten, never extend, the original session deadline.
 */
int otafleet_ota_wss_http_request(struct otafleet_ota_wss_session *session,
				  struct http_request *request, int32_t timeout_ms, void *user_data,
				  void (*progress)(void));
#endif
