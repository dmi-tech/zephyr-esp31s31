/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_TEST_WIFI_RUNTIME_SHIM_H_
#define OTAFLEET_ESP32S3_TEST_WIFI_RUNTIME_SHIM_H_
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CONFIG_OTAFLEET_WIFI_RUNTIME_CONFIG       1
#define CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE   6144
#define CONFIG_OTAFLEET_WIFI_CONFIG_TRIAL_SECONDS 180
#define BUILD_ASSERT(...)                         _Static_assert(__VA_ARGS__, "build assertion")
#define LOG_LEVEL_INF                             0
#define LOG_MODULE_REGISTER(...)                  _Static_assert(1, "log")
#define LOG_INF(...)                              ((void)0)
#define LOG_WRN(...)                              ((void)0)
#define K_FOREVER                                 0
#define K_SECONDS(value)                          ((value) * INT64_C(1000))
#define K_MUTEX_DEFINE(name)                      int name
#define SYS_REBOOT_COLD                           0
struct k_work {
	int unused;
};
struct k_work_delayable {
	void (*handler)(struct k_work *);
	bool scheduled;
};
#define K_WORK_DELAYABLE_DEFINE(name, callback) struct k_work_delayable name = {.handler = callback}
static inline void k_mutex_lock(int *mutex, int wait)
{
	(void)mutex;
	(void)wait;
}
static inline void k_mutex_unlock(int *mutex)
{
	(void)mutex;
}
static inline int k_work_reschedule(struct k_work_delayable *work, int64_t delay)
{
	(void)delay;
	work->scheduled = true;
	return 0;
}
static inline int k_work_cancel_delayable(struct k_work_delayable *work)
{
	work->scheduled = false;
	return 0;
}
int64_t k_uptime_get(void);
bool boot_is_img_confirmed(void);
void sys_reboot(int type);
typedef int psa_status_t;
#define PSA_SUCCESS              0
#define PSA_ERROR_DOES_NOT_EXIST (-1)
#define PSA_STORAGE_FLAG_NONE    0
struct psa_storage_info_t {
	size_t size;
};
psa_status_t psa_its_get_info(uint64_t uid, struct psa_storage_info_t *info);
psa_status_t psa_its_get(uint64_t uid, size_t offset, size_t size, void *data, size_t *length);
psa_status_t psa_its_set(uint64_t uid, size_t size, const void *data, int flags);
#endif
