/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_http.h>
#include <ota_wss_io.h>
#include <errno.h>
#include <zephyr/kernel.h>

struct stream_context {
	struct otafleet_ota_wss_session *session;
	void (*progress)(void);
};

static int constrain(struct stream_context *context, int32_t timeout_ms)
{
	int64_t now = k_uptime_get();
	int64_t *deadline = &context->session->inner.bio.deadline_ms;

	if (timeout_ms <= 0 || *deadline <= now) {
		return -ETIMEDOUT;
	}
	if (*deadline - now > timeout_ms) {
		*deadline = now + timeout_ms;
	}
	return 0;
}

static int send_stream(void *opaque, const void *data, size_t size, int32_t timeout_ms)
{
	struct stream_context *context = opaque;
	int ret = constrain(context, timeout_ms);

	return ret < 0 ? ret
		       : otafleet_ota_wss_write(context->session, data, size, context->progress);
}

static int receive_stream(void *opaque, void *data, size_t size, int32_t timeout_ms)
{
	struct stream_context *context = opaque;
	int ret = constrain(context, timeout_ms);

	return ret < 0 ? ret
		       : otafleet_ota_wss_read(context->session, data, size, context->progress);
}

int otafleet_ota_wss_http_request(struct otafleet_ota_wss_session *session,
				  struct http_request *request, int32_t timeout_ms, void *user_data,
				  void (*progress)(void))
{
	if (session == NULL || request == NULL || timeout_ms <= 0 || !session->initialized ||
	    !session->ready || !session->inner.ready) {
		return -EINVAL;
	}
	struct stream_context context = {.session = session, .progress = progress};
	struct http_client_io io = {
		.context = &context,
		.send = send_stream,
		.recv = receive_stream,
	};
	int ret = constrain(&context, timeout_ms);

	if (ret == 0) {
		ret = http_client_req_with_io(request, timeout_ms, user_data, &io);
	}
	otafleet_ota_wss_session_close(session);
	return ret;
}
