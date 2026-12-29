/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_IO_H_
#define OTAFLEET_ESP32S3_OTA_WSS_IO_H_
#include <ota_wss_session.h>
/* Serialized blocking stream I/O for the HTTP adapter. Retains the original
 * BIO absolute deadline. WANT retries use identical pointer/length. Returns
 * partial positive results without replay; fatal error/EOF consumes session.
 * Returns byte count, zero EOF, or negative errno (does not set errno itself).
 */
int otafleet_ota_wss_read(struct otafleet_ota_wss_session *session, unsigned char *buffer,
			  size_t length, void (*progress)(void));
int otafleet_ota_wss_write(struct otafleet_ota_wss_session *session, const unsigned char *buffer,
			   size_t length, void (*progress)(void));
#endif
