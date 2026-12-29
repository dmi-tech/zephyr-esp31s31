/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_TLS_H_
#define OTAFLEET_ESP32S3_OTA_WSS_TLS_H_
#include <ota_wss_bio.h>
#include <mbedtls/ssl.h>

/* Caller-owned, single-task context. Initialize once, close before reuse.
 * Never put this object on the OTA task stack. No private key bytes are read.
 */
struct otafleet_ota_wss_tls {
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config config;
	mbedtls_x509_crt ca;
	mbedtls_x509_crt certificate;
	mbedtls_pk_context key;
	struct otafleet_ota_wss_bio bio;
	unsigned char certificate_scratch[4096];
	bool initialized;
	bool ready;
};
void otafleet_ota_wss_tls_init(struct otafleet_ota_wss_tls *tls);
void otafleet_ota_wss_tls_free(struct otafleet_ota_wss_tls *tls);
/* websocket_fd must already have verified outer TLS and negotiated v1.
 * This function does not own/close it. PSA-backed identity is mandatory.
 * progress is optional; called only after a completed handshake step.
 */
int otafleet_ota_wss_tls_open(struct otafleet_ota_wss_tls *tls, int websocket_fd,
			      const char *gateway_hostname, int ca_tag, int identity_tag,
			      int32_t timeout_ms, void (*progress)(void));
#endif
