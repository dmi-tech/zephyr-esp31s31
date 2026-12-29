/* Host-only benchmark of the pinned backend, using synthetic opaque values. */
#include <string.h>
#include <zephyr/settings/settings.h>
#include <zephyr/stats/stats.h>
#include <zephyr/ztest.h>
#include "cmdline.h"
#include "soc.h"

static int seed_updates = -1;
static int churn_updates;
static uint8_t value[6144];
static uint8_t loaded[6144];

static void benchmark_options(void)
{
	static struct args_struct_t options[] = {
		{.option = "seed_updates",
		 .type = 'i',
		 .dest = &seed_updates,
		 .descript = "Create synthetic settings and append this many state updates"},
		{.option = "churn_updates",
		 .type = 'i',
		 .dest = &churn_updates,
		 .descript = "After measuring, overwrite/delete/reinsert and append updates"},
		ARG_TABLE_ENDMARKER};
	native_add_command_line_opts(options);
}
NATIVE_TASK(benchmark_options, PRE_BOOT_1, 1);

struct metric {
	const char *name;
	uint32_t value;
};

static int read_stat(struct stats_hdr *hdr, void *arg, const char *name, uint16_t off)
{
	struct metric *metric = arg;
	if (strcmp(name, metric->name) == 0) {
		memcpy(&metric->value, (uint8_t *)hdr + off, sizeof(metric->value));
	}
	return 0;
}

static uint32_t stat_value(struct stats_hdr *stats, const char *name)
{
	struct metric metric = {.name = name};
	zassert_ok(stats_walk(stats, read_stat, &metric));
	return metric.value;
}

static uint32_t reads(struct stats_hdr *stats)
{
	return stat_value(stats, "flash_read_calls");
}

struct result {
	ssize_t size;
	unsigned int calls;
};

/* Matches secure_storage/its/store/settings.c: successful callback returns 0. */
static int load_value(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
		      void *param)
{
	struct result *result = param;
	ARG_UNUSED(name);
	result->calls++;
	result->size = read_cb(cb_arg, loaded, MIN(len, sizeof(loaded)));
	return 0;
}

static void expect_value(const char *key, size_t size, uint8_t fill)
{
	struct result result = {0};
	memset(loaded, 0, sizeof(loaded));
	zassert_ok(settings_load_subtree_direct(key, load_value, &result));
	zassert_equal(result.calls, size ? 1 : 0, "%s callback count", key);
	zassert_equal(result.size, size, "%s length", key);
	for (size_t i = 0; i < size; ++i) {
		zassert_equal(loaded[i], fill, "%s byte %zu", key, i);
	}
}

static void save_value(const char *key, size_t size, uint8_t fill)
{
	memset(value, fill, size);
	zassert_ok(settings_save_one(key, value, size));
}

static void append_history(int count)
{
	for (int i = 0; i < count; ++i) {
		save_value("its/state", sizeof(value), (uint8_t)(i % 251));
	}
	save_value("its/state", sizeof(value), 0xa5);
}

ZTEST(zms_lookup, test_cold_point_reads_and_mutation)
{
	struct stats_hdr *stats = stats_group_find("flash_sim_stats");
	char key[32];
	zassert_not_null(stats);
	stats_reset(stats);
	zassert_ok(settings_subsys_init());
	uint32_t mount_reads = reads(stats);
	/* Native argument parser defaults unspecified signed options to INT32_MAX. */
	if (seed_updates != INT32_MAX) {
		zassert_between_inclusive(seed_updates, 0, 4096);
		for (int i = 0; i < 16; ++i) {
			snprintk(key, sizeof(key), "its/credential/%02d", i);
			save_value(key, 512, (uint8_t)(i + 1));
		}
		append_history(seed_updates);
		printk("BENCH seeded=%d\n", seed_updates);
		return;
	}
	for (int round = 0; round < 4; ++round) {
		for (int i = 0; i < 16; ++i) {
			snprintk(key, sizeof(key), "its/credential/%02d", i);
			expect_value(key, 512, (uint8_t)(i + 1));
		}
		expect_value("its/state", sizeof(value), 0xa5);
		expect_value("its/absent", 0, 0);
	}
	printk("BENCH mount_reads=%u query_reads=%u total_reads=%u lookup=%d ll=%d\n", mount_reads,
	       reads(stats) - mount_reads, reads(stats), IS_ENABLED(CONFIG_ZMS_LOOKUP_CACHE),
	       IS_ENABLED(CONFIG_SETTINGS_ZMS_LL_CACHE));
	if (churn_updates != INT32_MAX) {
		zassert_between_inclusive(churn_updates, 1, 4096);
		uint32_t erase_before = stat_value(stats, "flash_erase_calls");
		save_value("its/credential/00", 512, 0xcc);
		expect_value("its/credential/00", 512, 0xcc);
		zassert_ok(settings_delete("its/credential/00"));
		expect_value("its/credential/00", 0, 0);
		save_value("its/credential/00", 512, 1);
		append_history(churn_updates);
		expect_value("its/credential/00", 512, 1);
		expect_value("its/state", sizeof(value), 0xa5);
		if (churn_updates >= 128) {
			zassert_true(
				stat_value(stats, "flash_erase_calls") > erase_before,
				"Aged fixture must exercise actual backend garbage collection");
		}
	}
}
ZTEST_SUITE(zms_lookup, NULL, NULL, NULL, NULL, NULL);
