/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <ota_wss_tls.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/tls_credentials.h>

void otafleet_ota_wss_tls_init(struct otafleet_ota_wss_tls *tls)
{
	if (tls == NULL) {
		return;
	}
	memset(tls, 0, sizeof(*tls));
	mbedtls_ssl_init(&tls->ssl);
	mbedtls_ssl_config_init(&tls->config);
	mbedtls_x509_crt_init(&tls->ca);
	mbedtls_x509_crt_init(&tls->certificate);
	mbedtls_pk_init(&tls->key);
	tls->initialized = true;
}

void otafleet_ota_wss_tls_free(struct otafleet_ota_wss_tls *tls)
{
	if (tls == NULL || !tls->initialized) {
		return;
	}
	mbedtls_ssl_free(&tls->ssl);
	mbedtls_ssl_config_free(&tls->config);
	mbedtls_x509_crt_free(&tls->certificate);
	mbedtls_x509_crt_free(&tls->ca);
	/* The opaque wrapper does not own/destroy the persistent PSA key. */
	mbedtls_pk_free(&tls->key);
	memset(tls, 0, sizeof(*tls));
}

static int certificate_load(struct otafleet_ota_wss_tls *tls, int tag,
			    enum tls_credential_type type, mbedtls_x509_crt *certificate)
{
	size_t size = sizeof(tls->certificate_scratch);
	int ret = tls_credential_get(tag, type, tls->certificate_scratch, &size);
	if (ret == 0 && size > 0 && size <= sizeof(tls->certificate_scratch)) {
		ret = mbedtls_x509_crt_parse(certificate, tls->certificate_scratch, size);
	} else {
		ret = -EINVAL;
	}
	memset(tls->certificate_scratch, 0, sizeof(tls->certificate_scratch));
	/* A positive parse result means part of the chain failed. Reject it. */
	return ret == 0 ? 0 : -EACCES;
}

int otafleet_ota_wss_tls_open(struct otafleet_ota_wss_tls *tls, int websocket_fd,
			      const char *gateway_hostname, int ca_tag, int identity_tag,
			      int32_t timeout_ms, void (*progress)(void))
{
	if (tls == NULL || !tls->initialized || tls->ready) {
		return -EINVAL;
	}
	if (websocket_fd < 0 || gateway_hostname == NULL || gateway_hostname[0] == '\0' ||
	    ca_tag <= 0 || identity_tag <= 0 || timeout_ms <= 0) {
		return -EINVAL;
	}
	/* k_uptime_get() is monotonic and non-negative; the positive timeout
	 * was validated above. Prove the absolute deadline fits in int64_t.
	 */
	int64_t started_ms = k_uptime_get();
	int ret;
	if (started_ms > INT64_MAX - (int64_t)timeout_ms) {
		ret = -EOVERFLOW;
		goto fail;
	}
	int64_t deadline = started_ms + (int64_t)timeout_ms;
	ret = mbedtls_ssl_config_defaults(&tls->config, MBEDTLS_SSL_IS_CLIENT,
					  MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		goto fail;
	}
	mbedtls_ssl_conf_authmode(&tls->config, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_min_tls_version(&tls->config, MBEDTLS_SSL_VERSION_TLS1_3);
	ret = certificate_load(tls, ca_tag, TLS_CREDENTIAL_CA_CERTIFICATE, &tls->ca);
	if (ret != 0) {
		goto fail;
	}
	ret = certificate_load(tls, identity_tag, TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
			       &tls->certificate);
	if (ret != 0) {
		goto fail;
	}
	psa_key_id_t key_id = 0;
	size_t key_size = sizeof(key_id);
	ret = tls_credential_get(identity_tag, TLS_CREDENTIAL_PRIVATE_KEY_PSA, &key_id, &key_size);
	if (ret != 0 || key_size != sizeof(key_id) || key_id == 0) {
		ret = -EACCES;
		goto fail;
	}
	ret = mbedtls_pk_wrap_psa(&tls->key, mbedtls_svc_key_id_make(0, key_id));
	if (ret != 0) {
		goto fail;
	}
	mbedtls_ssl_conf_ca_chain(&tls->config, &tls->ca, NULL);
	ret = mbedtls_ssl_conf_own_cert(&tls->config, &tls->certificate, &tls->key);
	if (ret != 0) {
		goto fail;
	}
	ret = mbedtls_ssl_setup(&tls->ssl, &tls->config);
	if (ret != 0) {
		goto fail;
	}
	ret = mbedtls_ssl_set_hostname(&tls->ssl, gateway_hostname);
	if (ret != 0) {
		goto fail;
	}
	int64_t remaining = deadline - k_uptime_get();
	/* The BIO API takes int32_t milliseconds. The range check proves the
	 * narrowing cast below and rejects an expired request.
	 */
	if ((remaining <= 0) || (remaining > INT32_MAX)) {
		ret = -ETIMEDOUT;
		goto fail;
	}
	ret = otafleet_ota_wss_bio_init(&tls->bio, websocket_fd, (int32_t)remaining);
	if (ret != 0) {
		goto fail;
	}
	mbedtls_ssl_set_bio(&tls->ssl, &tls->bio, otafleet_ota_wss_send, otafleet_ota_wss_recv,
			    NULL);
	while (!mbedtls_ssl_is_handshake_over(&tls->ssl)) {
		if (k_uptime_get() >= deadline) {
			ret = -ETIMEDOUT;
			goto fail;
		}
		ret = mbedtls_ssl_handshake_step(&tls->ssl);
		if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			k_msleep(1);
			continue;
		}
		if (ret != 0) {
			goto fail;
		}
		if (progress != NULL) {
			progress();
		}
	}
	if (mbedtls_ssl_get_verify_result(&tls->ssl) != 0U) {
		ret = -EACCES;
		goto fail;
	}
	tls->ready = true;
	return 0;
fail:
	otafleet_ota_wss_tls_free(tls);
	return ret < 0 ? ret : -EACCES;
}
