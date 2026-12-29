/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_io.h>
#include <errno.h>
#include <limits.h>
#include <zephyr/kernel.h>

static int terminate(struct otafleet_ota_wss_session *session, int error)
{
	session->inner.bio.failure = error;
	otafleet_ota_wss_session_close(session);
	return error;
}

static int transfer(struct otafleet_ota_wss_session *session, unsigned char *read_buffer,
		    const unsigned char *write_buffer, size_t length, void (*progress)(void))
{
	if (session == NULL || !session->initialized || !session->ready || !session->inner.ready ||
	    (read_buffer == NULL && write_buffer == NULL) || length > INT_MAX) {
		return -EINVAL;
	}
	if (length == 0) {
		return 0;
	}
	for (;;) {
		if (k_uptime_get() >= session->inner.bio.deadline_ms) {
			return terminate(session, -ETIMEDOUT);
		}
		int result = read_buffer != NULL
				     ? mbedtls_ssl_read(&session->inner.ssl, read_buffer, length)
				     : mbedtls_ssl_write(&session->inner.ssl, write_buffer, length);
		if (k_uptime_get() >= session->inner.bio.deadline_ms) {
			return terminate(session, -ETIMEDOUT);
		}
		if (result == MBEDTLS_ERR_SSL_WANT_READ || result == MBEDTLS_ERR_SSL_WANT_WRITE) {
			k_msleep(1);
			continue;
		}
		if (read_buffer != NULL &&
		    (result == 0 || result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)) {
			otafleet_ota_wss_session_close(session);
			return 0;
		}
		if (result <= 0 || (size_t)result > length) {
			return terminate(session,
					 result == MBEDTLS_ERR_SSL_TIMEOUT ? -ETIMEDOUT : -EIO);
		}
		if (progress != NULL) {
			progress();
		}
		return result;
	}
}

int otafleet_ota_wss_read(struct otafleet_ota_wss_session *session, unsigned char *buffer,
			  size_t length, void (*progress)(void))
{
	return transfer(session, buffer, NULL, length, progress);
}

int otafleet_ota_wss_write(struct otafleet_ota_wss_session *session, const unsigned char *buffer,
			   size_t length, void (*progress)(void))
{
	return transfer(session, NULL, buffer, length, progress);
}
