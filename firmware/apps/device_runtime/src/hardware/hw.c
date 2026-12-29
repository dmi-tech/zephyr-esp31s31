/* Robot hardware glue, see hw.h. SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "speaker_clock.h"

#include <ff.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>

#if DT_HAS_COMPAT_STATUS_OKAY(everest_es8311) && defined(CONFIG_I2S)
#include <zephyr/audio/codec.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/dt-bindings/pinctrl/esp32s31-pinctrl.h>
#include <esp_rom_gpio.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_sig_map.h>
#define HAVE_I2S 1
#define I2S_NODE DT_NODELABEL(i2s0)
#define CODEC_NODE DT_NODELABEL(es8311)
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(maxim_max17048) && defined(CONFIG_FUEL_GAUGE)
#include <zephyr/drivers/fuel_gauge.h>
#define HAVE_GAUGE 1
#endif

#include "audio.h"
#include "board_pins.h"
#include "denoise.h"
#include "hw.h"
#include "mic_period.h"
#if defined(CONFIG_DMIS31_TURN_AUDIO) && CONFIG_DMIS31_MIC_GAIN_MAX > 1
#include "mic_level.h"
#endif

/* ------------------------------------------------------------ SD storage */
static FATFS fat_fs;
/* Never format: a card without FAT (64 GB cards come as exFAT) may hold files. */
static struct fs_mount_t sd_mp = {.type = FS_FATFS, .fs_data = &fat_fs, .mnt_point = "/SD:",
				  .flags = FS_MOUNT_FLAG_NO_FORMAT};
static K_MUTEX_DEFINE(sd_lock);
static int sd_state;	/* 0 not tried, 1 mounted, < 0 failed */

bool hw_sd_ready(void)
{
	k_mutex_lock(&sd_lock, K_FOREVER);
	if (sd_state == 0) {
		int r = fs_mount(&sd_mp);

		sd_state = r ? r : 1;
		if (r == -ENODEV) {
			printk("[INFO] SD card has no FAT file system; nothing was changed. "
			       "Format it as FAT32 on a PC to use it\n");
		}
		if (r == 0) {
			struct fs_dirent e;

			if (fs_stat(HW_DIR, &e) != 0) {
				fs_mkdir(HW_DIR);
			}
		}
	}
	k_mutex_unlock(&sd_lock);
	return sd_state == 1;
}

/* "progress.bin" -> "/SD:/ROBOT/progress.<ext>" */
static void path_of(char *out, size_t n, const char *name, const char *ext)
{
	const char *dot = strrchr(name, '.');
	int base = dot ? (int)(dot - name) : (int)strlen(name);

	if (ext) {
		snprintf(out, n, HW_DIR "/%.*s.%s", base, name, ext);
	} else {
		snprintf(out, n, HW_DIR "/%s", name);
	}
}

static int read_whole(const char *path, void *buf, size_t max)
{
	struct fs_file_t f;

	fs_file_t_init(&f);
	int r = fs_open(&f, path, FS_O_READ);

	if (r) {
		return r;
	}
	r = (int)fs_read(&f, buf, max);
	fs_close(&f);
	return r;
}

int hw_file_load(const char *name, void *buf, size_t max,
		 bool (*valid)(const void *buf, size_t n))
{
	static const char *const ext[] = {NULL, "TMP", "BAK"};
	char path[48];
	int r = -ENOENT;

	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	k_mutex_lock(&sd_lock, K_FOREVER);
	for (int i = 0; i < 3; i++) {
		path_of(path, sizeof(path), name, ext[i]);
		r = read_whole(path, buf, max);
		if (r > 0 && (!valid || valid(buf, (size_t)r))) {
			break;
		}
		r = r > 0 ? -EBADMSG : r;
	}
	k_mutex_unlock(&sd_lock);
	return r;
}

int hw_file_save(const char *name, const void *buf, size_t n)
{
	char tmp[48], dst[48], bak[48];
	struct fs_file_t f;
	struct fs_dirent e;

	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	path_of(tmp, sizeof(tmp), name, "TMP");
	path_of(dst, sizeof(dst), name, NULL);
	path_of(bak, sizeof(bak), name, "BAK");
	k_mutex_lock(&sd_lock, K_FOREVER);
	fs_file_t_init(&f);
	int r = fs_open(&f, tmp, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);

	if (r == 0) {
		ssize_t w = fs_write(&f, buf, n);

		r = fs_sync(&f);
		fs_close(&f);
		r = w != (ssize_t)n ? -EIO : r;
	}
	/* tmp is complete on the card: keep the old copy as .BAK, then rename.
	 * A power cut at any point leaves at least one valid copy.
	 */
	if (r == 0 && fs_stat(dst, &e) == 0) {
		r = fs_rename(dst, bak);
	}
	if (r == 0) {
		r = fs_rename(tmp, dst);
	}
	k_mutex_unlock(&sd_lock);
	return r;
}

/* ------------------------------------------------------------ voice pack */
static K_MUTEX_DEFINE(audio_lock);	/* one of hw_say / hw_listen at a time */
static struct fs_file_t vpk_file;
static struct vpk voice;
static bool voice_ok;
static uint32_t vpk_max_read_us;

static int vpk_read(void *ctx, uint32_t off, void *buf, uint32_t n)
{
	ARG_UNUSED(ctx);
	uint32_t t0 = k_cycle_get_32();

	k_mutex_lock(&sd_lock, K_FOREVER);
	int r = fs_seek(&vpk_file, off, FS_SEEK_SET);

	if (r == 0) {
		r = (int)fs_read(&vpk_file, buf, n);
	}
	k_mutex_unlock(&sd_lock);
	uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - t0);

	vpk_max_read_us = MAX(vpk_max_read_us, us);
	return r;
}

int hw_voice_open(void)
{
	char path[48];

	if (voice_ok) {
		return 0;
	}
	if (!hw_sd_ready()) {
		return -ENOENT;
	}
	path_of(path, sizeof(path), "WORDS.VPK", NULL);
	fs_file_t_init(&vpk_file);
	if (fs_open(&vpk_file, path, FS_O_READ) != 0) {
		return -ENOENT;
	}
	struct vpk_io io = {NULL, vpk_read};
	int r = vpk_open(&voice, &io);

	if (r) {
		fs_close(&vpk_file);
		return r == -2 ? -ENOMEM : -EINVAL;
	}
	voice_ok = true;
	return 0;
}

const struct vpk *hw_voice(void)
{
	return voice_ok ? &voice : NULL;
}

/* ---------------------------------------------------------- file upload */
int hw_file_part(const char *name, uint32_t off, void *buf, size_t n)
{
	char path[48];
	struct fs_file_t f;

	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	path_of(path, sizeof(path), name, NULL);
	fs_file_t_init(&f);
	k_mutex_lock(&sd_lock, K_FOREVER);
	int r = fs_open(&f, path, FS_O_READ);

	if (r == 0) {
		r = fs_seek(&f, (off_t)off, FS_SEEK_SET);
		r = r ? r : (int)fs_read(&f, buf, n);
		fs_close(&f);
	}
	k_mutex_unlock(&sd_lock);
	return r;
}

static struct {
	struct fs_file_t f;
	char name[16];
	uint32_t left, crc;
	int err;	/* first write error: the file is not installed */
	bool open;
} upl;

int hw_upload_begin(const char *name, uint32_t size)
{
	char path[48];

	if (upl.open) {
		return -EBUSY;
	}
	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	if (strlen(name) >= sizeof(upl.name) || strchr(name, '/') || size == 0) {
		return -EINVAL;
	}
	strcpy(upl.name, name);
	path_of(path, sizeof(path), "UPLOAD.TMP", NULL);
	fs_file_t_init(&upl.f);
	k_mutex_lock(&sd_lock, K_FOREVER);
	int r = fs_open(&upl.f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);

	k_mutex_unlock(&sd_lock);
	upl.left = size;
	upl.crc = 0;
	upl.err = 0;
	upl.open = r == 0;
	return r;
}

int hw_upload_data(const void *buf, size_t n)
{
	if (!upl.open || n > upl.left) {
		return -EINVAL;
	}
	if (upl.err == 0) {
		k_mutex_lock(&sd_lock, K_FOREVER);
		ssize_t w = fs_write(&upl.f, buf, n);

		k_mutex_unlock(&sd_lock);
		upl.err = w == (ssize_t)n ? 0 : w < 0 ? (int)w : -ENOSPC;
	}
	upl.crc = crc32_ieee_update(upl.crc, buf, n);
	upl.left -= (uint32_t)n;
	return upl.err;
}

int hw_upload_end(uint32_t crc)
{
	char tmp[48], dst[48];
	struct fs_dirent e;
	bool pack = strcmp(upl.name, "WORDS.VPK") == 0;

	if (!upl.open) {
		return -EINVAL;
	}
	path_of(tmp, sizeof(tmp), "UPLOAD.TMP", NULL);
	path_of(dst, sizeof(dst), upl.name, NULL);
	k_mutex_lock(&audio_lock, K_FOREVER);	/* before sd_lock, as in hw_say() */
	k_mutex_lock(&sd_lock, K_FOREVER);
	int r = fs_close(&upl.f);

	upl.open = false;
	r = upl.err ? upl.err : r;
	if (r == 0 && (upl.left != 0 || upl.crc != crc)) {
		r = -EBADMSG;
	}
	if (r == 0 && voice_ok && pack) {
		/* do not upload a pack during a lesson: its timing looks words up */
		voice_ok = false;
		vpk_close(&voice);
		fs_close(&vpk_file);
	}
	if (r == 0 && fs_stat(dst, &e) == 0) {
		r = fs_unlink(dst);
	}
	if (r == 0) {
		r = fs_rename(tmp, dst);
	} else {
		fs_unlink(tmp);
	}
	k_mutex_unlock(&sd_lock);
	if (r == 0 && pack) {
		r = hw_voice_open();
	}
	k_mutex_unlock(&audio_lock);
	return r;
}

/* ----------------------------------------------------------------- audio */
#define BLOCK_FRAMES 160	/* 10 ms at AUDIO_RATE */
#define VAD_FRAME_MS (VAD_FRAME * 1000 / AUDIO_RATE)
#define CODEC_RATE (2 * AUDIO_RATE)	/* see i2s_setup() */
#define BLOCK_BYTES (2 * BLOCK_FRAMES * 2 * 2)	/* 32 kHz, stereo, 16 bit */
#define N_BLOCKS 4		/* legacy priming and RX geometry */
#define MIC_SETTLE_BLOCKS CONFIG_DMIS31_MIC_SETTLE_BLOCKS

static struct audio_gain gain;
#ifdef CONFIG_DMIS31_TURN_AUDIO
static int nr_db = CONFIG_DMIS31_MIC_FILTER_DB;
#else
static int nr_db = 9;
#endif
BUILD_ASSERT(BLOCK_FRAMES == NR_HOP);
static int volume = 90;	/* chosen by ear; see codec_ctl() about loud sounds */

void hw_volume(int percent)
{
	volume = CLAMP(percent, 0, 100);
}

#ifdef HAVE_I2S
static const struct device *const i2s = DEVICE_DT_GET(I2S_NODE);
static const struct device *const codec = DEVICE_DT_GET(CODEC_NODE);
/* Three 10 ms blocks in flight plus one complete 20 ms duplex period. */
K_MEM_SLAB_DEFINE_STATIC(tx_slab, BLOCK_BYTES, CONFIG_DMIS31_SPEAKER_BLOCKS, 4);
/* RX has twice the blocks: the clocks always run, and 80 ms of margin keep a
 * short stall of the reader from stopping both directions
 */
#define N_RX_BLOCKS (2 * N_BLOCKS)
K_MEM_SLAB_DEFINE_STATIC(rx_slab, BLOCK_BYTES, N_RX_BLOCKS, 4);
static struct audio_resamp up, down;
static struct audio_hpf mic_hpf;
static struct denoise mic_nr;
static bool i2s_ok;

#if DT_NODE_HAS_PROP(DT_PATH(zephyr_user), spk_en_gpios)
/* EN of the NS4150B speaker amplifier, selected by the display overlay. */
static const struct gpio_dt_spec spk_en = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), spk_en_gpios);
static bool spk_en_ok;

/* What holds EN while the ESP32 lets it float (at RESET): read with the
 * weak pull-up, then the weak pull-down. Printed once at boot.
 */
static void spk_en_probe(void)
{
	int up, dn;

	gpio_pin_configure_dt(&spk_en, GPIO_INPUT | GPIO_PULL_UP);
	k_busy_wait(200);
	up = gpio_pin_get_raw(spk_en.port, spk_en.pin);
	gpio_pin_configure_dt(&spk_en, GPIO_INPUT | GPIO_PULL_DOWN);
	k_busy_wait(200);
	dn = gpio_pin_get_raw(spk_en.port, spk_en.pin);
	printk("[hw] amplifier EN IO%d: %s\n", 32 + spk_en.pin,
	       up && dn ? "pulled HIGH by the module (amplifier on during RESET)"
	       : !up && !dn ? "pulled low by the module" : "floating (no pull)");
}
#endif

/* Speaker amplifier on/off; no-op when EN is not wired to a GPIO. */
void hw_spk_amp(bool on)
{
#if DT_NODE_HAS_PROP(DT_PATH(zephyr_user), spk_en_gpios)
	if (spk_en_ok) {
		gpio_pin_set_dt(&spk_en, on);
	}
#else
	ARG_UNUSED(on);
#endif
}

static void codec_wait(void);

/* Direct register write, retried like codec_ctl() (the driver does not
 * touch 0x12/0x13 after configure()).
 */
static int codec_reg(uint8_t reg, uint8_t val)
{
	const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(CODEC_NODE);
	int r = -EIO;

	for (int i = 0; i < 5 && r != 0; i++) {
		if (i > 0) {
			printk("[hw] codec reg 0x%02x retry %d after %d\n", reg, i, r);
			codec_wait();
		}
		r = i2c_reg_write_byte_dt(&bus, reg, val);
	}
	return r;
}

/* H1 has no pin left for MCLK, so the ES8311 makes its master clock from BCLK
 * (x8). That multiplier needs more than 1 MHz in: 32 kHz x 32 bits = 1.024 MHz
 * works, 16 kHz does not. Hence the x2 resamplers between app and codec.
 */
static int i2s_setup(void)
{
	struct i2s_config c = {
		.word_size = 16,
		.channels = 2,
		.format = I2S_FMT_DATA_FORMAT_I2S,
		.options = I2S_OPT_BIT_CLK_CONTROLLER | I2S_OPT_FRAME_CLK_CONTROLLER,
		.frame_clk_freq = CODEC_RATE,
		.mem_slab = &tx_slab,
		.block_size = BLOCK_BYTES,
		.timeout = CONFIG_DMIS31_I2S_TX_MS,
	};
	struct audio_codec_cfg cc = {
		.mclk_freq = 0,	/* from BCLK */
		.dai_type = AUDIO_DAI_TYPE_I2S,
		.dai_route = AUDIO_ROUTE_PLAYBACK_CAPTURE,
		.dai_cfg.i2s = c,
	};

	/* the codec driver reads the chip ID at boot: not ready = not wired */
	if (!device_is_ready(i2s) || !device_is_ready(codec)) {
		return -ENODEV;
	}
	/* TX and RX share BCLK/WS of I2S0 (4 pins), each has its own blocks */
	int r = i2s_configure(i2s, I2S_DIR_TX, &c);

	c.mem_slab = &rx_slab;
	c.timeout = CONFIG_DMIS31_I2S_RX_MS;
	r = r ? r : i2s_configure(i2s, I2S_DIR_RX, &c);

	/* the option flags describe the codec's own role here */
	cc.dai_cfg.i2s.options = I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET;
	r = r ? r : audio_codec_configure(codec, &cc);
	i2s_ok = r == 0;
	if (i2s_ok) {
		/* configure() powers the DAC and its output driver at once, before
		 * any clock: the output then jumps when BCLK starts, a "tick" right
		 * after RESET. Keep both down until the clocks have settled.
		 */
		codec_reg(0x13, 0x00);	/* output driver off */
		codec_reg(0x12, 0x02);	/* PDN_DAC */
	}
	return r;
}

/* Mono 16 kHz -> 32 kHz in both channels; NULL pcm queues silence. */
static int tx_block(const int16_t *pcm)
{
	static const int16_t zero[BLOCK_FRAMES];
	void *mem;
	int r = k_mem_slab_alloc(&tx_slab, &mem, K_MSEC(CONFIG_DMIS31_I2S_TX_MS));

	if (r) {
		return r;
	}
	int16_t *o = mem;

	audio_up2(&up, pcm ? pcm : zero, BLOCK_FRAMES, o);
	for (int i = 2 * BLOCK_FRAMES - 1; i >= 0; i--) {	/* spread in place */
		o[2 * i] = o[2 * i + 1] = o[i];
	}
	r = i2s_write(i2s, mem, BLOCK_BYTES);
	if (r) {
		k_mem_slab_free(&tx_slab, mem);
	}
	return r;
}

/* Microphone (left slot) as 16 kHz mono; NULL pcm drops the block.
 * Waits up to the configured RX timeout; blocks come every 10 ms.
 */
static int rx_block(int16_t *pcm)
{
	void *mem;
	size_t size;
	int r;

	r = i2s_read(i2s, &mem, &size);
	if (r) {
		return r;
	}
	if (size != BLOCK_BYTES) {
		k_mem_slab_free(&rx_slab, mem);
		return -EMSGSIZE;
	}
	if (pcm) {
		int16_t *in = mem;

		for (int i = 1; i < 2 * BLOCK_FRAMES; i++) {
			in[i] = in[2 * i];
		}
		audio_down2(&down, in, BLOCK_FRAMES, pcm);
		audio_highpass(&mic_hpf, pcm, BLOCK_FRAMES);
		denoise_step(&mic_nr, pcm);
	}
	k_mem_slab_free(&rx_slab, mem);
	return 0;
}

/* I2S0 runs only while somebody plays or records, as before 2026-12-24: with
 * the clocks always running the microphone broke now and then (tx -5, 3 of
 * 10 life cycles, R-AUD07). The codec makes its master clock from BCLK, so
 * each start and stop of BCLK makes a "tick" at its output: the NS4150B
 * amplifier (EN on a GPIO) is on only while the clocks are settled.
 *
 * The driver keeps one state for both directions: a receive overflow (nobody
 * reads in time) also kills the transmitter. The speaker runs TX alone.
 * With both units configured, ESP32 can clock RX without a TX DMA queue.
 */
static audio_dai_dir_t cur_dir;	/* what runs now, 0: stopped; under audio_lock */
static bool analog_on;	/* DAC and output driver powered, see i2s_setup() */

static enum i2s_dir i2s_dir_of(audio_dai_dir_t dir)
{
	if (dir == AUDIO_DAI_DIR_RX && IS_ENABLED(CONFIG_DMIS31_MIC_RX_ONLY)) {
		return I2S_DIR_RX;
	}
	return dir == AUDIO_DAI_DIR_TX ? I2S_DIR_TX : I2S_DIR_BOTH;
}

/* Service only active queues during codec settling and I2C retries. */
static int silence(int n)
{
	enum i2s_dir active = i2s_dir_of(cur_dir);

	for (int i = 0; i < n; i++) {
		int r = active == I2S_DIR_RX ? 0 : tx_block(NULL);

		if (r) {
			return r;
		}
		/* In the acoustic test the TX clock must never stall waiting for
		 * RX DMA to rearm. One slab belongs to the active RX transfer. */
#ifdef CONFIG_DMIS31_AUDIO_CHECK
		if (active == I2S_DIR_BOTH && k_mem_slab_num_used_get(&rx_slab) <= 1)
			continue;
#endif
		if (active != I2S_DIR_TX) {
			r = rx_block(NULL);
			if (r) {
				return r;
			}
		}
	}
	return 0;
}

/* 10 ms between two codec writes; a running stream is fed meanwhile, so a
 * retry cannot empty its queue (R-LIFE02 cycle 122: codec -5)
 */
static void codec_wait(void)
{
	if (!cur_dir || silence(1) != 0) {
		k_msleep(10);
	}
}

/* Open or mute the codec. A loud sound can disturb I2C for a moment (R-A02),
 * and a lost write here would mean a silent sentence: try again.
 */
static int codec_ctl(int (*op)(const struct device *dev, audio_dai_dir_t dir),
		     audio_dai_dir_t dir)
{
	int r = -EIO;

	for (int i = 0; i < 5 && r != 0; i++) {
		if (i > 0) {
			printk("[hw] codec write retry %d after %d\n", i, r);
			codec_wait();
		}
		r = op(codec, dir);
	}
	return r;
}

/* Stops the clocks; the amplifier is off and the codec muted already. */
static void clocks_stop(void)
{
	if (cur_dir && i2s_dir_of(cur_dir) == I2S_DIR_RX) {
		/* No audio to drain. Discard the tail before another turn. */
		i2s_trigger(i2s, I2S_DIR_RX, I2S_TRIGGER_DROP);
		cur_dir = 0;
		return;
	}
	if (cur_dir && i2s_trigger(i2s, i2s_dir_of(cur_dir), I2S_TRIGGER_DRAIN) != 0) {
		i2s_trigger(i2s, I2S_DIR_BOTH, I2S_TRIGGER_DROP);
	}
	k_msleep(DIV_ROUND_UP(CONFIG_DMIS31_SPEAKER_BLOCKS * BLOCK_FRAMES * MSEC_PER_SEC,
	                      AUDIO_RATE));
	while (cur_dir != AUDIO_DAI_DIR_TX && rx_block(NULL) == 0) {
	}
	cur_dir = 0;
}

#define CLOCK_SETTLE_BLOCKS 6	/* 60 ms: the codec clock locks to BCLK */
#define AMP_BLOCKS 3		/* 30 ms around switching the amplifier */

/* dir: what the codec opens, AUDIO_DAI_DIR_TX (speaker), _RX (microphone)
 * or both. Order: clocks, settle, (first time: DAC and output driver),
 * codec open, and for the speaker the amplifier last.
 */
static int stream_start_checked(audio_dai_dir_t dir, const char **stage)
{
	enum i2s_dir active = i2s_dir_of(dir);

	memset(&up, 0, sizeof(up));
	memset(&down, 0, sizeof(down));
	memset(&mic_hpf, 0, sizeof(mic_hpf));
	denoise_init(&mic_nr, nr_db);
	hw_spk_amp(false);
	/* The stream stopped last time may still be draining: START then fails
	 * with -EIO. DROP brings both directions back to READY at once.
	 */
	*stage = "I2S DROP";
	int r = i2s_trigger(i2s, I2S_DIR_BOTH, I2S_TRIGGER_DROP);
	if (r) return r;
	/* DROP purges the driver's RX queue. A blocking read here used to
	 * add the entire RX timeout to every change of direction. */
	cur_dir = 0;
	if (active != I2S_DIR_RX) {
		*stage = "I2S PRIME";
		for (int i = 0; i < N_BLOCKS - 1 && !r; ++i) r = tx_block(NULL);
		if (r) {
			i2s_trigger(i2s, I2S_DIR_BOTH, I2S_TRIGGER_DROP);
			return r;
		}
	}
	*stage = "I2S START";
	r = i2s_trigger(i2s, active, I2S_TRIGGER_START);
	if (r) {
		printk("[hw] stream start: trigger %d\n", r);
		i2s_trigger(i2s, I2S_DIR_BOTH, I2S_TRIGGER_DROP);
		return r;
	}
	cur_dir = dir;
	bool spk = (dir & AUDIO_DAI_DIR_TX) != 0;

	*stage = "I2S CLOCK";
	if (spk || !analog_on) {
		r = silence(CLOCK_SETTLE_BLOCKS);
	}
	if (r == 0 && !analog_on) {
		/* first start after boot: the DAC, then its output driver, each on
		 * running clocks and silence (see i2s_setup())
		 */
		r = codec_reg(0x12, 0x00);
		r = r ? r : silence(5);
		r = r ? r : codec_reg(0x13, 0x10);
		r = r ? r : silence(10);
		analog_on = r == 0;
		printk("[hw] codec output stage on: %d\n", r);
	}
	if (!r) {
		*stage = "CODEC";
		r = codec_ctl(audio_codec_start, dir);
	}
	if (r == 0 && spk) {
		r = silence(AMP_BLOCKS);
		if (r == 0) {
			hw_spk_amp(true);
			r = silence(AMP_BLOCKS);
		}
	}
	if (r) {
		printk("[hw] stream start: codec %d\n", r);
		hw_spk_amp(false);
		audio_codec_stop(codec, dir);
		clocks_stop();
	}
	return r;
}

static int stream_start(audio_dai_dir_t dir)
{
	const char *stage;

	return stream_start_checked(dir, &stage);
}

static int mic_start(const char **stage)
{
	return stream_start_checked(AUDIO_DAI_DIR_RX, stage);
}

static void mic_abort(void)
{
	hw_spk_amp(false);
	i2s_trigger(i2s, i2s_dir_of(AUDIO_DAI_DIR_RX), I2S_TRIGGER_DROP);
	cur_dir = 0;
	codec_ctl(audio_codec_stop, AUDIO_DAI_DIR_RX);
}

static bool mic_cancelled(const void *stop)
{
	return stop && atomic_get((const atomic_t *)stop);
}

static void mic_backoff(void)
{
	k_msleep(CONFIG_DMIS31_MIC_RETRY_MS);
}

#if defined(CONFIG_DMIS31_TURN_AUDIO) && CONFIG_DMIS31_MIC_GAIN_MAX > 1
/* The capture callback and warm-up both run under audio_lock. */
static struct mic_level input_level;

static void learn_ambient(const int16_t *p, size_t n)
{
	mic_level_begin(&input_level, p, n);
}

void hw_level_speech(int16_t *pcm, size_t count)
{
	mic_level_apply(&input_level, pcm, count);
}
#endif

static int mic_frame(int16_t *pcm, bool first, const atomic_t *stop, const char **stage)
{
	static const struct mic_port port = {
#if defined(CONFIG_DMIS31_TURN_AUDIO) && CONFIG_DMIS31_MIC_GAIN_MAX > 1
		.settled = learn_ambient,
#endif
		.start = mic_start, .abort = mic_abort, .read = rx_block,
		.clock = IS_ENABLED(CONFIG_DMIS31_MIC_RX_ONLY) ? NULL : tx_block,
		.cancelled = mic_cancelled, .backoff = mic_backoff,
	};

	BUILD_ASSERT(VAD_FRAME % BLOCK_FRAMES == 0);
	return mic_period(&port, stop, pcm, BLOCK_FRAMES, VAD_FRAME / BLOCK_FRAMES,
			  first ? MIC_SETTLE_BLOCKS : 0, CONFIG_DMIS31_MIC_START_RETRIES, stage);
}

static int stream_finish(audio_dai_dir_t dir, struct speaker_clock *clock)
{
	int rc = 0;
	/* Replace the entire slab, including the active and linked DMA blocks.
	 * Reconcile each write before muting, even on a one-frame reply. */
	if (i2s_dir_of(dir) != I2S_DIR_RX) {
		for (unsigned n = 0; n < CONFIG_DMIS31_SPEAKER_BLOCKS; ++n) {
			rc = silence(1);
			if (rc) break;
			if (clock && !speaker_submitted(clock, k_mem_slab_num_used_get(&tx_slab), 0, false)) {
				rc = -EIO;
				break;
			}
		}
	}
	if (dir & AUDIO_DAI_DIR_TX) {
		hw_spk_amp(false);	/* before the clocks stop */
		silence(AMP_BLOCKS);
	}
	codec_ctl(audio_codec_stop, dir);
	clocks_stop();
	return rc;
}

static void stream_stop(audio_dai_dir_t dir)
{
	(void)stream_finish(dir, NULL);
}

/* Queues one block for the speaker. When the queue ran dry (a slow SD read)
 * the driver is in its error state: restart it and go on. Returns 0, 1 after
 * such a gap, or < 0 when the stream cannot be restarted.
 */
static int play_block(const int16_t *pcm)
{
	if (tx_block(pcm) == 0) {
		return 0;
	}
	hw_spk_amp(false);
	codec_ctl(audio_codec_stop, AUDIO_DAI_DIR_TX);
	int r = stream_start(AUDIO_DAI_DIR_TX);

	if (r) return r;
	r = tx_block(pcm);
	if (!r) return 1;
	/* The restart enabled the amplifier. Leave TX idle on a failed retry. */
	stream_stop(AUDIO_DAI_DIR_TX);
	return r;
}
#endif

bool hw_audio_out(void)
{
#ifdef HAVE_I2S
	return i2s_ok;
#else
	return false;
#endif
}

/* word marks waiting for their sample to be played */
static struct {
	uint32_t at[TTS_TEXT_MAX / 2];
	int16_t word[TTS_TEXT_MAX / 2];
	int n, next;
} marks;

static void mark_cb(void *ctx, int word, uint32_t sample)
{
	ARG_UNUSED(ctx);
	if (marks.n < (int)ARRAY_SIZE(marks.at)) {
		marks.at[marks.n] = sample;
		marks.word[marks.n++] = (int16_t)word;
	}
}

static void marks_fire(uint32_t played, void (*on_word)(int word))
{
	while (marks.next < marks.n && marks.at[marks.next] <= played) {
		if (on_word) {
			on_word(marks.word[marks.next]);
		}
		marks.next++;
	}
}

int hw_say(const char *text, void (*on_word)(int word), const atomic_t *stop,
	   struct hw_say_stats *st)
{
	static struct tts t;
	int16_t pcm[BLOCK_FRAMES];
	uint32_t written = 0, late = 0;
	int r = 0;

	k_mutex_lock(&audio_lock, K_FOREVER);
	if (!voice_ok) {
		k_mutex_unlock(&audio_lock);
		return -ENOENT;
	}
	memset(&marks, 0, sizeof(marks));
	vpk_max_read_us = 0;
	tts_begin(&t, &voice, text, mark_cb, NULL);
	audio_gain_init(&gain, 0);
	audio_gain_set(&gain, volume, 10);
#ifdef HAVE_I2S
	bool out = i2s_ok && stream_start(AUDIO_DAI_DIR_TX) == 0;
	if (i2s_ok && !out) {
		k_mutex_unlock(&audio_lock);
		return -EIO;
	}
#endif
	int64_t t0 = k_uptime_get();

	for (;;) {
		if (stop && atomic_get(stop)) {
			r = -ECANCELED;
			break;
		}
		int n = tts_read(&t, pcm, BLOCK_FRAMES);

		if (n <= 0) {
			break;
		}
		memset(&pcm[n], 0, (size_t)(BLOCK_FRAMES - n) * 2);
		audio_gain_apply(&gain, pcm, BLOCK_FRAMES);
		written += BLOCK_FRAMES;
#ifdef HAVE_I2S
		if (out) {
			int p = play_block(pcm);

			if (p < 0) {
				r = p;
				out = false;	/* nothing left to stop */
				break;
			}
			late += (uint32_t)p;
			/* about N_BLOCKS/2 blocks are queued ahead of the speaker */
			uint32_t q = (N_BLOCKS / 2) * BLOCK_FRAMES;

			marks_fire(written > q ? written - q : 0, on_word);
			continue;
		}
#endif
		/* no speaker: keep real time so timing and load match */
		int64_t due = t0 + (int64_t)written * 1000 / AUDIO_RATE;

		if (k_uptime_get() > due + 10) {
			late++;
		}
		marks_fire(written - BLOCK_FRAMES, on_word);
		k_sleep(K_TIMEOUT_ABS_MS(due));
	}
#ifdef HAVE_I2S
	if (out) {
		stream_stop(AUDIO_DAI_DIR_TX);
	}
#endif
	marks_fire(UINT32_MAX, r == 0 ? on_word : NULL);
	if (st) {
		st->samples = written;
		st->late_blocks = late;
		st->max_read_us = vpk_max_read_us;
		st->tts = t.st;
	}
	k_mutex_unlock(&audio_lock);
	return r;
}

int hw_tone(int hz, int ms)
{
#ifdef HAVE_I2S
	int16_t pcm[BLOCK_FRAMES];
	uint32_t ph = 0;
	int r = 0;

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	r = stream_start(AUDIO_DAI_DIR_TX);
	if (r == 0) {
		audio_gain_init(&gain, 0);
		audio_gain_set(&gain, volume, 20);
		for (int t = 0; t < ms && r == 0; t += 10) {
			if (t + 20 >= ms) {
				audio_gain_set(&gain, 0, 10);
			}
			audio_tone(pcm, BLOCK_FRAMES, hz, 16384, &ph);	/* -6 dBFS */
			audio_gain_apply(&gain, pcm, BLOCK_FRAMES);
			r = MIN(play_block(pcm), 0);
		}
		if (r == 0) {
			stream_stop(AUDIO_DAI_DIR_TX);
		}
	}
	k_mutex_unlock(&audio_lock);
	return r;
#else
	ARG_UNUSED(hz);
	ARG_UNUSED(ms);
	return -ENOTSUP;
#endif
}

int hw_play(const char *name, struct hw_say_stats *st)
{
	memset(st, 0, sizeof(*st));
#ifdef HAVE_I2S
	static int16_t buf[1024];
	char path[48];
	struct fs_file_t f;
	struct wav_info w;

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	path_of(path, sizeof(path), name, NULL);
	fs_file_t_init(&f);
	k_mutex_lock(&audio_lock, K_FOREVER);
	k_mutex_lock(&sd_lock, K_FOREVER);
	int r = fs_open(&f, path, FS_O_READ);

	if (r) {
		k_mutex_unlock(&sd_lock);
		goto out;
	}
	int n = (int)fs_read(&f, buf, sizeof(buf));

	if (n <= 0 || wav_parse((const uint8_t *)buf, (size_t)n, &w) != 0 || w.format != 1 ||
	    w.bits != 16 || w.rate != AUDIO_RATE || w.channels != 1) {
		r = -EINVAL;
	} else {
		r = fs_seek(&f, (off_t)w.data_off, FS_SEEK_SET);
	}
	k_mutex_unlock(&sd_lock);
	if (r == 0) {
		r = stream_start(AUDIO_DAI_DIR_TX);
	}
	if (r) {
		goto close;
	}
	uint32_t left = w.data_len / 2;
	int have = 0, at = 0;

	audio_gain_init(&gain, 0);
	audio_gain_set(&gain, volume, 10);
	while (left > 0) {
		int16_t pcm[BLOCK_FRAMES] = {0};
		int fill = 0;

		while (fill < BLOCK_FRAMES && left > 0) {
			if (at == have) {
				uint32_t t0 = k_cycle_get_32();

				k_mutex_lock(&sd_lock, K_FOREVER);
				n = (int)fs_read(&f, buf, sizeof(buf));
				k_mutex_unlock(&sd_lock);
				st->max_read_us = MAX(st->max_read_us,
						      k_cyc_to_us_floor32(k_cycle_get_32() - t0));
				have = n / 2;
				at = 0;
				if (have <= 0) {	/* shorter than its header says */
					r = n < 0 ? n : 0;
					have = 0;
					left = 0;
					break;
				}
			}
			int k = MIN(MIN(BLOCK_FRAMES - fill, have - at), (int)left);

			memcpy(&pcm[fill], &buf[at], (size_t)k * 2);
			fill += k;
			at += k;
			left -= (uint32_t)k;
		}
		audio_gain_apply(&gain, pcm, BLOCK_FRAMES);
		int p = play_block(pcm);

		if (p < 0) {
			r = p;
			goto close;	/* the stream is already down */
		}
		st->late_blocks += (uint32_t)p;
		st->samples += (uint32_t)fill;
	}
	stream_stop(AUDIO_DAI_DIR_TX);
close:
	k_mutex_lock(&sd_lock, K_FOREVER);
	fs_close(&f);
	k_mutex_unlock(&sd_lock);
out:
	k_mutex_unlock(&audio_lock);
	return r;
#else
	ARG_UNUSED(name);
	return -ENOTSUP;
#endif
}

int hw_spk_stream(int (*src)(void *ctx, int16_t *pcm, int n), void *ctx, const atomic_t *stop,
		  struct hw_say_stats *st, void (*retired)(unsigned samples))
{
	memset(st, 0, sizeof(*st));
#ifdef HAVE_I2S
	struct speaker_clock clock = {.retired = retired};
	uint32_t empty_run = 0;
	if (!i2s_ok) {
		return -ENOTSUP;
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	int r = stream_start(AUDIO_DAI_DIR_TX);

	if (r) {
		k_mutex_unlock(&audio_lock);
		return r;
	}
	audio_gain_init(&gain, 0);
	audio_gain_set(&gain, volume, 10);
	for (;;) {
		int16_t pcm[BLOCK_FRAMES] = {0};
		int fill = 0;

		if (stop && atomic_get(stop)) {
			r = -ECANCELED;
			break;
		}
		while (fill < BLOCK_FRAMES) {
			int k = src(ctx, &pcm[fill], BLOCK_FRAMES - fill);

			if (k <= 0) {
				break;
			}
			fill += k;
		}
		if (fill == 0) {
			int k = src(ctx, pcm, 0);	/* end, or nothing yet? */

			if (k == 0) {
				break;
			}
			st->late_blocks++;
			st->empty_blocks++;
			++empty_run;
			if (st->longest_empty < empty_run) st->longest_empty = empty_run;
		} else {
			empty_run = 0;
		}
		audio_gain_apply(&gain, pcm, BLOCK_FRAMES);
		int p = play_block(pcm);

		if (p < 0) {
			k_mutex_unlock(&audio_lock);
			return p;	/* the stream is already down */
		}
		st->late_blocks += (uint32_t)p;
		if (retired && !speaker_submitted(&clock, k_mem_slab_num_used_get(&tx_slab),
		                                 (unsigned)fill, p != 0)) {
			r = -EPIPE;
			break;
		}
		st->samples += (uint32_t)fill;
	}
	int drain = stream_finish(AUDIO_DAI_DIR_TX, r || !retired ? NULL : &clock);
	k_mutex_unlock(&audio_lock);
	if (r || drain) return r ? r : drain;
	return clock.pending ? -EIO : 0;
#else
	ARG_UNUSED(retired);
	ARG_UNUSED(src);
	ARG_UNUSED(ctx);
	ARG_UNUSED(stop);
	return -ENOTSUP;
#endif
}

int hw_codec_check(char *buf, size_t n)
{
#ifdef HAVE_I2S
	static const struct {
		uint8_t reg, want;
	} regs[] = {
		{0x01, 0xBF},	/* clocks on, master clock from BCLK */
		{0x02, 0x18},	/* x8 */
		{0x09, 0x0C},	/* I2S, 16 bit, DAC port open */
		{0x12, 0x00},	/* DAC powered */
		{0x13, 0x10},	/* output driver */
		{0x32, 0xBF},	/* 0 dB */
	};
	const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(CODEC_NODE);
	int found = 0, bad = 0;

	/* ES8311 CE selects the low address bit. Check the configured strap first. */
	const uint16_t addresses[] = {bus.addr, bus.addr ^ BIT(0)};

	if (!i2c_is_ready_dt(&bus)) {
		snprintf(buf, n, "ES8311 I2C bus unavailable");
		return -ENODEV;
	}
	for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
		const uint16_t a = addresses[i];
		uint8_t hi = 0, lo = 0;

		if (i2c_reg_read_byte(bus.bus, a, 0xFD, &hi) == 0 &&
		    i2c_reg_read_byte(bus.bus, a, 0xFE, &lo) == 0 && hi == 0x83 && lo == 0x11) {
			found = a;
			break;
		}
	}
	if (!found) {
		snprintf(buf, n, "no ES8311 at 0x%02x or 0x%02x: check power, GND, SDA, SCL",
			 addresses[0], addresses[1]);
		return -ENODEV;
	}
	if (found != bus.addr) {
		snprintf(buf, n, "ES8311 answers at 0x%02x, devicetree selects 0x%02x", found,
			 bus.addr);
		return -ENXIO;
	}
	if (!i2s_ok) {
		snprintf(buf, n, "ES8311 found at 0x%02x but not set up at boot (connected "
			 "later?): press RESET", found);
		return -EAGAIN;
	}
	int at = snprintf(buf, n, "ES8311 at 0x%02x, registers", found);

	for (size_t i = 0; i < ARRAY_SIZE(regs) && at < (int)n; i++) {
		uint8_t v = 0;
		bool ok = i2c_reg_read_byte_dt(&bus, regs[i].reg, &v) == 0 && v == regs[i].want;

		bad += !ok;
		at += snprintf(buf + at, n - (size_t)at, " %02x=%02x%s", regs[i].reg, v,
			       ok ? "" : "(!)");
	}
	return bad ? -EIO : 0;
#else
	snprintf(buf, n, "no codec in this image, use dmis31-robot-hw");
	return -ENOTSUP;
#endif
}

void hw_noise_filter(int db)
{
	nr_db = CLAMP(db, 0, 20);
}

int hw_mic_gain(int db)
{
#ifdef HAVE_I2S
	const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(CODEC_NODE);

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	/* 0x14: differential MIC1 + PGA code, as the codec driver sets it */
	return i2c_reg_write_byte_dt(&bus, 0x14, 0x10 | (uint8_t)(CLAMP(db, 0, 30) / 3));
#else
	ARG_UNUSED(db);
	return -ENOTSUP;
#endif
}

extern void *robot_psram_malloc(size_t n);
extern void robot_psram_free(void *p);

int hw_rec(const char *name, int ms, struct hw_rec_stats *st)
{
	memset(st, 0, sizeof(*st));
#ifdef HAVE_I2S
	int blocks = CLAMP(ms, 500, 10000) / 20 * 2, peak = 0;
	uint32_t n = (uint32_t)blocks * BLOCK_FRAMES;
	char path[48];
	struct fs_file_t f;
	static struct vad v;

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	if (!hw_sd_ready()) {
		return -ENODEV;
	}
	/* whole take in PSRAM: a slow SD write must not overflow the receiver */
	uint8_t *mem = robot_psram_malloc(44 + n * 2);

	if (!mem) {
		return -ENOMEM;
	}
	int16_t *pcm = (int16_t *)(mem + 44);
	int r = hw_tone(880, 150);

	k_mutex_lock(&audio_lock, K_FOREVER);
	r = r ? r : stream_start(AUDIO_DAI_DIR_RX);
	for (int i = -MIC_SETTLE_BLOCKS; r == 0 && i < blocks; i++) {
		r = i2s_dir_of(cur_dir) == I2S_DIR_RX ? 0 : tx_block(NULL);
		r = r ? r : rx_block(&pcm[MAX(i, 0) * BLOCK_FRAMES]);
		if (r || i == blocks - 1) {
			stream_stop(AUDIO_DAI_DIR_RX);
		}
	}
	k_mutex_unlock(&audio_lock);
	if (r) {
		goto out;
	}
	st->ms = (int)(n / (AUDIO_RATE / 1000));
	st->rms_cdb = audio_rms_cdb(pcm, (int)n);
	for (uint32_t i = 0; i < n; i++) {
		int a = pcm[i] < 0 ? -pcm[i] : pcm[i];

		peak = MAX(peak, a);
		st->clipped += a >= 32700;
	}
	for (uint32_t i = 0; i + AUDIO_RATE / 4 <= n && st->nbins < (int)ARRAY_SIZE(st->bin_db);
	     i += AUDIO_RATE / 4) {
		st->bin_db[st->nbins++] = (int8_t)(audio_rms_cdb(&pcm[i], AUDIO_RATE / 4) / 100);
	}
	int16_t p = (int16_t)MIN(peak, 32767);

	st->peak_cdb = audio_rms_cdb(&p, 1);
	vad_init(&v);
	for (uint32_t i = 0; i + VAD_FRAME <= n; i += VAD_FRAME) {
		enum vad_event e = vad_feed(&v, &pcm[i]);

		if (e == VAD_END) {
			st->utterances++;
			if (v.utt_ms > st->utt_ms) {
				st->utt_ms = v.utt_ms;
				st->utt_mean_cdb = v.utt_mean_cdb;
			}
		}
	}
	st->floor_cdb = v.floor_cdb;
	wav_header_pcm16(mem, AUDIO_RATE, n);
	path_of(path, sizeof(path), name, NULL);
	fs_file_t_init(&f);
	k_mutex_lock(&sd_lock, K_FOREVER);
	r = fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (r == 0) {
		ssize_t w = fs_write(&f, mem, 44 + n * 2);

		r = fs_close(&f);
		r = w != (ssize_t)(44 + n * 2) ? -EIO : r;
	}
	k_mutex_unlock(&sd_lock);
out:
	robot_psram_free(mem);
	return r;
#else
	ARG_UNUSED(name);
	ARG_UNUSED(ms);
	return -ENOTSUP;
#endif
}

#ifdef HAVE_I2S
/* Wiring check of the codec, measured at the pads (hw wires). */
enum {
	W_BCK = DMIS31_I2S_PAD(group1, 0),
	W_WS = DMIS31_I2S_PAD(group1, 1),
	W_OUT = DMIS31_I2S_PAD(group1, 2),
	W_IN = DMIS31_I2S_PAD(group2, 0),
};

/* Never drive a pad selected for a different signal during the wire test. */
BUILD_ASSERT(DMIS31_MUX(I2S_NODE, group1, 0) ==
	     ESP32_PINMUX(W_BCK, ESP_I2S0O_BCK_IN, ESP_I2S0O_BCK_OUT));
BUILD_ASSERT(DMIS31_MUX(I2S_NODE, group1, 1) ==
	     ESP32_PINMUX(W_WS, ESP_I2S0O_WS_IN, ESP_I2S0O_WS_OUT));
BUILD_ASSERT(DMIS31_MUX(I2S_NODE, group1, 2) ==
	     ESP32_PINMUX(W_OUT, ESP_NOSIG, ESP_I2S0O_SD_OUT));
BUILD_ASSERT(DMIS31_MUX(I2S_NODE, group2, 0) ==
	     ESP32_PINMUX(W_IN, ESP_I2S0I_SD_IN, ESP_NOSIG));

struct pad_stat {
	int high, edges, n;
};

/* Runs the stream for blocks of 10 ms (tone or silence) and, when pads are
 * given, samples them for 2 ms of each block. Keeps the last microphone
 * samples in mic (n of them). Returns 0 or the stream error.
 */
static int wires_run(int blocks, bool tone, uint32_t *ph, const uint8_t *pin, struct pad_stat *st,
		     int npin, int16_t *mic, int n)
{
	int16_t pcm[BLOCK_FRAMES], in[BLOCK_FRAMES];

	for (int b = 0; b < blocks; b++) {
		audio_tone(pcm, BLOCK_FRAMES, 1000, tone ? 8192 : 0, ph);
		int r = tx_block(pcm);

		r = r ? r : rx_block(in);
		if (r) {
			return r;
		}
		int at = (b - (blocks - n / BLOCK_FRAMES)) * BLOCK_FRAMES;

		if (mic && at >= 0) {
			memcpy(&mic[at], in, sizeof(in));
		}
		uint32_t t0 = k_cycle_get_32(), span = k_us_to_cyc_floor32(2000), last = 0;

		for (bool first = true; npin && k_cycle_get_32() - t0 < span; first = false) {
			uint32_t v = 0;

			/* Read each selected bank once per sample. */
			uint32_t low = MIN(MIN(W_BCK, W_WS), MIN(W_OUT, W_IN)) < DMIS31_BANK_WIDTH
				? GPIO.in.val : 0;
			uint32_t high = MAX(MAX(W_BCK, W_WS), MAX(W_OUT, W_IN)) >= DMIS31_BANK_WIDTH
				? GPIO.in1.val : 0;

			for (int i = 0; i < npin; i++) {
				uint32_t bank = pin[i] < DMIS31_BANK_WIDTH ? low : high;
				uint32_t m = BIT(i);

				if (bank & BIT(pin[i] % DMIS31_BANK_WIDTH)) {
					v |= m;
				}

				st[i].n++;
				st[i].high += !!(v & m);
				st[i].edges += !first && ((v ^ last) & m);
			}
			last = v;
		}
	}
	return 0;
}

/* Level of the 1 kHz tone in x, hundredths of dBFS (RMS); n a multiple of 16. */
static int tone_level(const int16_t *x, int n)
{
	static const int16_t c16[16] = {256, 237, 181, 98, 0, -98, -181, -237,
					-256, -237, -181, -98, 0, 98, 181, 237};
	int64_t re = 0, im = 0;

	for (int i = 0; i < n; i++) {
		re += x[i] * c16[i % 16];
		im += x[i] * c16[(i + 12) % 16];
	}
	int16_t v[2] = {(int16_t)CLAMP(re * 2 / n / 256, -32768, 32767),
			(int16_t)CLAMP(im * 2 / n / 256, -32768, 32767)};

	return audio_rms_cdb(v, 2);	/* sqrt((re^2 + im^2) / 2) = tone RMS */
}

/* Releases a pad and looks who holds it: 1 driven by the module, 0 not. */
static int wires_driven(uint8_t pin, uint32_t *ph, char *txt, size_t n)
{
	struct pad_stat up = {0}, dn = {0};
	uint32_t sel = GPIO.func_out_sel_cfg[pin].val;
	bool oe = gpio_ll_output_is_enabled(&GPIO, pin);

	esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
	gpio_ll_output_disable(&GPIO, pin);
	gpio_ll_pulldown_dis(&GPIO, pin);
	gpio_ll_pullup_en(&GPIO, pin);
	int r = wires_run(5, false, ph, &pin, &up, 1, NULL, 0);

	gpio_ll_pullup_dis(&GPIO, pin);
	gpio_ll_pulldown_en(&GPIO, pin);
	r = r ? r : wires_run(5, false, ph, &pin, &dn, 1, NULL, 0);
	gpio_ll_pulldown_dis(&GPIO, pin);
	GPIO.func_out_sel_cfg[pin].val = sel;
	if (oe) {
		gpio_ll_output_enable(&GPIO, pin);
	}
	if (r) {
		return r;
	}
	int pu = up.high * 100 / MAX(up.n, 1), pd = dn.high * 100 / MAX(dn.n, 1);
	bool driven = pu < 95 || pd > 5;

	snprintf(txt, n, "IO%d released: high %d %% with pull-up, %d %% with pull-down -> %s", pin,
		 pu, pd, driven ? "driven by the module" : "not driven");
	return driven;
}
#endif

int hw_wires(void (*line)(const char *s))
{
#ifdef HAVE_I2S
	static const uint8_t pins[4] = {W_BCK, W_WS, W_OUT, W_IN};
	static const char *const name[4] = {"BCK", "WS", "data out", "data in"};
	const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(CODEC_NODE);
	static int16_t mic[10 * BLOCK_FRAMES];
	struct pad_stat st[4] = {0};
	uint32_t ph = 0;
	char s[160];

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	int nr = nr_db;

	nr_db = 0;	/* measure the plain signal */
	int r = stream_start(AUDIO_DAI_DIR_TXRX);

	nr_db = nr;

	if (r) {
		k_mutex_unlock(&audio_lock);
		return r;
	}
	for (int i = 0; i < 4; i++) {
		gpio_ll_input_enable(&GPIO, pins[i]);
	}
	r = wires_run(20, true, &ph, pins, st, 4, NULL, 0);
	for (int i = 0; r == 0 && i < 4; i++) {
		snprintf(s, sizeof(s), "pad %s IO%d: high %d %%, %d edges in %d samples", name[i],
			 pins[i], st[i].high * 100 / MAX(st[i].n, 1), st[i].edges, st[i].n);
		line(s);
	}
	int di = r ? r : wires_driven(W_OUT, &ph, s, sizeof(s));

	if (di >= 0) {
		line(s);
	}
	int dout = di < 0 ? di : wires_driven(W_IN, &ph, s, sizeof(s));

	if (dout >= 0) {
		line(s);
	}
	r = MIN(MIN(di, dout), 0);
	bool swapped = di == 1 && dout == 0;

	if (swapped) {
		/* the data wires are crossed: use the pads the other way round for
		 * the rest of the test; W_IN then meets an input of the module
		 */
		gpio_ll_output_disable(&GPIO, W_OUT);
		esp_rom_gpio_connect_out_signal(W_OUT, SIG_GPIO_OUT_IDX, false, false);
		gpio_ll_output_disable(&GPIO, W_OUT);
		esp_rom_gpio_connect_in_signal(W_OUT, ESP_I2S0I_SD_IN, false);
		gpio_ll_output_enable(&GPIO, W_IN);
		esp_rom_gpio_connect_out_signal(W_IN, ESP_I2S0O_SD_OUT, false, false);
		line("data wires look crossed: continuing with the two pads exchanged");
	}
	if (r == 0) {	/* codec returns the DAC input on its data output */
		i2c_reg_write_byte_dt(&bus, 0x44, 0x68);
		r = wires_run(30, true, &ph, NULL, NULL, 0, mic, ARRAY_SIZE(mic));
		int lv = tone_level(mic, ARRAY_SIZE(mic)), all = audio_rms_cdb(mic, ARRAY_SIZE(mic));

		i2c_reg_write_byte_dt(&bus, 0x44, 0x08);
		snprintf(s, sizeof(s), "digital loop through the codec: 1 kHz at %d dBFS, all %d dBFS "
			 "(sent -15) -> %s", lv / 100, all / 100,
			 lv > -2100 && lv < -900 ? "clocks and both data wires work" : "no valid echo");
		line(s);
	}
	if (r == 0) {	/* microphone: is the tone in the air? */
		r = wires_run(40, false, &ph, NULL, NULL, 0, mic, ARRAY_SIZE(mic));
		int q = tone_level(mic, ARRAY_SIZE(mic)), qa = audio_rms_cdb(mic, ARRAY_SIZE(mic));

		r = r ? r : wires_run(60, true, &ph, NULL, NULL, 0, mic, ARRAY_SIZE(mic));
		int t = tone_level(mic, ARRAY_SIZE(mic));

		snprintf(s, sizeof(s), "microphone: room %d dBFS; 1 kHz part %d dBFS silent, %d dBFS "
			 "with the tone -> %s", qa / 100, q / 100, t / 100,
			 qa <= -9000 ? "no microphone signal" :
			 t > q + 1500 ? "the speaker sounds" : "tone not heard");
		line(s);
	}
	stream_stop(AUDIO_DAI_DIR_TXRX);
	if (swapped) {	/* back to the wiring of the overlay */
		gpio_ll_output_disable(&GPIO, W_IN);
		esp_rom_gpio_connect_out_signal(W_IN, SIG_GPIO_OUT_IDX, false, false);
		gpio_ll_output_disable(&GPIO, W_IN);
		esp_rom_gpio_connect_in_signal(W_IN, ESP_I2S0I_SD_IN, false);
		gpio_ll_output_enable(&GPIO, W_OUT);
		esp_rom_gpio_connect_out_signal(W_OUT, ESP_I2S0O_SD_OUT, false, false);
	}
	k_mutex_unlock(&audio_lock);
	return r;
#else
	ARG_UNUSED(line);
	return -ENOTSUP;
#endif
}

int hw_listen(int max_ms, struct vad *v, const atomic_t *stop)
{
#ifdef HAVE_I2S
	int16_t pcm[VAD_FRAME];
	int res = VAD_NONE;

	if (!i2s_ok) {
		return -ENOTSUP;
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	vad_init(v);
	const char *stage;
	/* An utterance that has started may run past max_ms (VAD_MAX_MS ends it). */
	for (int ms = 0; v->speaking || ms < max_ms + VAD_CAL_MS; ms += VAD_FRAME_MS) {
		int rc = mic_frame(pcm, ms == 0, stop, &stage);

		if (rc) {
			k_mutex_unlock(&audio_lock);
			return rc == -ECANCELED ? VAD_NONE : rc;
		}
		enum vad_event e = vad_feed(v, pcm);

		hw_led_level(audio_meter(v->last_cdb));
		if (e == VAD_END) {
			res = VAD_END;
			break;
		}
	}
	stream_stop(AUDIO_DAI_DIR_RX);
	k_mutex_unlock(&audio_lock);
	return res;
#else
	ARG_UNUSED(max_ms);
	ARG_UNUSED(v);
	ARG_UNUSED(stop);
	return -ENOTSUP;
#endif
}

int hw_mic_stream(int max_ms, int (*sink)(void *ctx, const int16_t *pcm, int n), void *ctx,
		  const atomic_t *stop, const char **stage)
{
#ifdef HAVE_I2S
	int16_t pcm[VAD_FRAME];
	struct vad level;
	const char *unused;
	int ms = 0, rc = 0;

	if (!stage) stage = &unused;
	*stage = "MIC INIT";
	if (!i2s_ok) return -ENOTSUP;
	if (max_ms <= 0) return 0;
	k_mutex_lock(&audio_lock, K_FOREVER);
	vad_init(&level);
	for (; ms < max_ms; ms += VAD_FRAME_MS) {
		rc = mic_frame(pcm, ms == 0, stop, stage);
		if (rc) break;
		*stage = "MIC QUEUE";
		if (sink(ctx, pcm, VAD_FRAME) < 0) break;
		vad_feed(&level, pcm);
		hw_led_level(audio_meter(level.last_cdb));
	}
	if (!rc) stream_stop(AUDIO_DAI_DIR_RX);
	k_mutex_unlock(&audio_lock);
	return rc && rc != -ECANCELED ? rc : ms;
#else
	ARG_UNUSED(stage);
	ARG_UNUSED(max_ms);
	ARG_UNUSED(sink);
	ARG_UNUSED(ctx);
	ARG_UNUSED(stop);
	return -ENOTSUP;
#endif
}

/* ------------------------------------------------------------ io thread */
#define USER_NODE DT_PATH(zephyr_user)
#if DT_NODE_HAS_PROP(USER_NODE, talk_gpios)
static const struct gpio_dt_spec talk = GPIO_DT_SPEC_GET(USER_NODE, talk_gpios);
#define HAVE_TALK 1
#endif
#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(led_strip)) && defined(CONFIG_LED_STRIP)
static const struct device *const strip = DEVICE_DT_GET(DT_NODELABEL(led_strip));
#define N_LEDS DT_PROP(DT_NODELABEL(led_strip), chain_length)
#define HAVE_LEDS 1
#endif
#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(buzzer))
static const struct pwm_dt_spec buzz = PWM_DT_SPEC_GET(DT_NODELABEL(buzzer));
#define HAVE_BUZZER 1
#endif
#ifdef HAVE_GAUGE
static const struct device *const gauge = DEVICE_DT_GET_ONE(maxim_max17048);
#endif

static void (*button_cb)(int flags);
static atomic_t led_effect = ATOMIC_INIT(LED_IDLE);
static atomic_t led_level;
static atomic_t cue_req = ATOMIC_INIT(-1);
static struct battery bat;
static struct button btn;
static bool talk_ok, buzz_ok, gauge_ok;
#ifdef HAVE_LEDS
static bool leds_ok;
#endif

void hw_leds(enum led_effect e)
{
	atomic_set(&led_effect, e);
}

void hw_led_level(int level)
{
	atomic_set(&led_level, level);
}

void hw_cue(enum cue c)
{
	atomic_set(&cue_req, c);
}

struct battery hw_battery(void)
{
	return bat;
}

bool hw_button_down(void)
{
	return btn.stable;
}

static void buzzer_tone(uint16_t hz)
{
#ifdef HAVE_BUZZER
	if (!buzz_ok) {
		return;
	}
	if (hz) {
		pwm_set_dt(&buzz, PWM_HZ(hz), PWM_HZ(hz) / 2);
	} else {
		pwm_set_dt(&buzz, buzz.period, 0);
	}
#else
	ARG_UNUSED(hz);
#endif
}

static void read_battery(void)
{
#ifdef HAVE_GAUGE
	union fuel_gauge_prop_val soc, full;

	if (!gauge_ok ||
	    fuel_gauge_get_prop(gauge, FUEL_GAUGE_RELATIVE_STATE_OF_CHARGE_PCT, &soc) != 0) {
		return;
	}
	bool charging = fuel_gauge_get_prop(gauge, FUEL_GAUGE_RUNTIME_TO_FULL_MINS, &full) == 0 &&
			full.runtime_to_full_mins > 0;

	if (battery_update(&bat, soc.relative_state_of_charge_pct, charging) &&
	    bat.state >= BAT_LOW) {
		hw_cue(CUE_LOW_BAT);
	}
#endif
}

static void io_thread(void *a, void *b, void *c)
{
	const struct note *cue = NULL;
	int64_t note_end = 0;
	uint32_t tick = 0;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;; tick++) {
		int64_t now = k_uptime_get();
#ifdef HAVE_TALK
		if (talk_ok) {
			int ev = button_feed(&btn, gpio_pin_get_dt(&talk) > 0, (uint32_t)now);

			if (ev && button_cb) {
				button_cb(ev);
			}
		}
#endif
		int req = (int)atomic_set(&cue_req, -1);

		if (req >= 0) {
			cue = cue_notes((enum cue)req);
			note_end = now;
		}
		if (cue && now >= note_end) {
			if (cue->ms == 0) {
				buzzer_tone(0);
				cue = NULL;
			} else {
				buzzer_tone(cue->hz);
				note_end = now + cue->ms;
				cue++;
			}
		}
#ifdef HAVE_LEDS
		if (leds_ok && tick % 3 == 0) {
			struct rgb8 px[N_LEDS];
			struct led_rgb out[N_LEDS];
			enum led_effect e = (enum led_effect)atomic_get(&led_effect);

			if (bat.state == BAT_CRITICAL) {
				e = LED_LOW_BAT;
			}
			leds_render(e, (uint32_t)now, (int)atomic_get(&led_level), px, N_LEDS);
			for (int i = 0; i < N_LEDS; i++) {
				out[i] = (struct led_rgb){.r = px[i].r, .g = px[i].g, .b = px[i].b};
			}
			led_strip_update_rgb(strip, out, N_LEDS);
		}
#endif
		if (tick % 1000 == 0) {
			read_battery();
		}
		k_sleep(K_TIMEOUT_ABS_MS(now + 10));
	}
}

K_THREAD_STACK_DEFINE(io_stack, 2048);
static struct k_thread io_t;

int hw_speaker_init(void)
{
#ifdef HAVE_I2S
#if DT_NODE_HAS_PROP(DT_PATH(zephyr_user), spk_en_gpios)
	if (gpio_is_ready_dt(&spk_en)) {
		spk_en_probe();
		spk_en_ok = gpio_pin_configure_dt(&spk_en, GPIO_OUTPUT_INACTIVE) == 0;
	}
#endif
	return i2s_setup();
#else
	return -ENOTSUP;
#endif
}

void hw_init(void (*button)(int btn_flags))
{
	button_cb = button;
	battery_init(&bat);
	button_init(&btn);
#ifdef HAVE_TALK
	talk_ok = gpio_is_ready_dt(&talk) && gpio_pin_configure_dt(&talk, GPIO_INPUT) == 0;
#endif
#ifdef HAVE_LEDS
	leds_ok = device_is_ready(strip);
#endif
#ifdef HAVE_BUZZER
	buzz_ok = pwm_is_ready_dt(&buzz);
#endif
#ifdef HAVE_GAUGE
	gauge_ok = device_is_ready(gauge);
#endif
#ifdef HAVE_I2S
	if (hw_speaker_init() == 0 && !IS_ENABLED(CONFIG_DMIS31_TURN_AUDIO)) {
		/* power the DAC and its output driver now (first clock start, about
		 * 0.2 s), not in the first listening turn; the amplifier stays off
		 */
		k_mutex_lock(&audio_lock, K_FOREVER);
		if (stream_start(AUDIO_DAI_DIR_RX) == 0) {
			stream_stop(AUDIO_DAI_DIR_RX);
		}
		k_mutex_unlock(&audio_lock);
	}
#endif
	hw_voice_open();
	k_thread_create(&io_t, io_stack, K_THREAD_STACK_SIZEOF(io_stack), io_thread, NULL, NULL,
			NULL, 8, 0, K_NO_WAIT);
	k_thread_name_set(&io_t, "io");
}

void hw_describe(char *buf, size_t n)
{
	char button[] = "none";

#ifdef HAVE_TALK
	if (talk_ok) {
		snprintf(button, sizeof(button), "IO%u", (unsigned)DMIS31_GPIO(USER_NODE, talk_gpios));
	}
#endif
	snprintf(buf, n,
		 "SD %s, voice %s%s, speaker %s, mic %s, button %s, LEDs %s, buzzer %s, "
		 "battery %s",
		 sd_state == 1 ? "mounted" : "none", voice_ok ? "pack " : "none",
		 voice_ok ? "ok" : "", hw_audio_out() ? "ES8311" : "none (timing only)",
		 hw_audio_out() ? "ES8311" : "none",
		 button,
#ifdef HAVE_LEDS
		 leds_ok ? "WS2812" : "none",
#else
		 "none",
#endif
		 buzz_ok ? "PWM" : "none", gauge_ok ? "MAX17048" : "none");
}

/* Keep the ES8311 clocks running in both directions. The callback must never
 * block on network, SD or LVGL. One period is exactly two 10 ms DMA blocks. */
int hw_duplex(bool (*period)(int16_t *, int16_t *, bool))
{
#ifdef HAVE_I2S
    BUILD_ASSERT(BLOCK_FRAMES == 160);
    if (!i2s_ok) return -ENOTSUP;
    int16_t mic[320] = {0}, out[320] = {0};
    k_mutex_lock(&audio_lock, K_FOREVER);
    int rc = stream_start(AUDIO_DAI_DIR_TXRX);
    if (rc == 0) {
        /* Feed the clocks with silence first. Do not publish a synthetic
         * input frame or confirm an OTA trial before RX actually succeeds. */
        bool continuous;
        do {
            continuous = true;
            bool playing = false;
            const int block_volume = volume;
            for (size_t i = 0; i < ARRAY_SIZE(out); i++) {
                out[i] = (int32_t)out[i] * block_volume / 100;
                playing |= out[i] != 0;
            }
            /* RX reloads and TX chaining have different latency on S31.
             * Restore the clock lead only in silence. Never insert a gap
             * inside a reply or wait for the mic before queuing both halves. */
            if (!playing) {
                int missing = 3 - (int)k_mem_slab_num_used_get(&tx_slab);
                if (missing > 0) continuous = false;
                for (int i = 0; i < missing && !rc; ++i) rc = tx_block(NULL);
            }
            if (rc || tx_block(out) || tx_block(out + BLOCK_FRAMES) || rx_block(mic)) {
                rc = -EIO;
                break;
            }
            /* During playback, a late second RX block must not starve
             * TX. Use silence for the missing half of the echo reference
             * input rather than repeating stale microphone samples. */
            if (playing && k_mem_slab_num_used_get(&tx_slab) <= 2 &&
                k_mem_slab_num_used_get(&rx_slab) <= 1) {
                memset(mic + BLOCK_FRAMES, 0, sizeof(mic) / 2);
                continuous = false;
            } else if (rx_block(mic + BLOCK_FRAMES)) {
                rc = -EIO;
                break;
            }
        } while (period(mic, out, continuous));
        stream_stop(AUDIO_DAI_DIR_TXRX);
    }
    k_mutex_unlock(&audio_lock);
    return rc;
#else
    ARG_UNUSED(period);
    return -ENOTSUP;
#endif
}

#if defined(CONFIG_DMIS31_AUDIO_CHECK) && defined(HAVE_I2S)
#include "audio_check.h"

/* Compare energy at the requested frequency to the quiet window. The
 * phase-independent projection accommodates codec and acoustic delay.
 * Samples never leave this function, even if the DMA queue stalls. */
static int echo_window(bool tone, bool (*stop)(void), unsigned *energy)
{
	const int hz = CONFIG_DMIS31_CHECK_HZ;
	const int periods = CONFIG_DMIS31_CHECK_BLOCKS;
	const int reference = 8192;
	uint32_t phase = 0;
	int16_t sig[BLOCK_FRAMES], mic[BLOCK_FRAMES], quad[BLOCK_FRAMES];
	int64_t power = 0;
	double projection = 0.0;
	unsigned blocks = 0;

	for (int b = 0; b < periods; ++b) {
		if (stop()) return -ECANCELED;
		uint32_t other = phase + (1U << 30);
		audio_tone(sig, BLOCK_FRAMES, hz, reference, &phase);
		const int gain = tone ? CONFIG_DMIS31_CHECK_LEVEL * volume / 100 : 0;
		for (int i = 0; i < BLOCK_FRAMES; ++i)
			quad[i] = (int32_t)sig[i] * gain / reference;
		int rc = tx_block(quad);
		if (rc) return rc;
		if (k_mem_slab_num_used_get(&rx_slab) <= 1) continue;
		rc = rx_block(mic);
		if (rc) return rc;
		if (b < periods / 2) continue; /* discard DMA lead and settling */
		/* Use independent phase for each RX period. A missing or delayed
		 * transfer must not cancel the energy of adjacent periods. */
		int64_t x = 0, y = 0;
		audio_tone(quad, BLOCK_FRAMES, hz, reference, &other);
		for (int i = 0; i < BLOCK_FRAMES; ++i) {
			x += (int32_t)mic[i] * sig[i];
			y += (int32_t)mic[i] * quad[i];
			power += (int32_t)mic[i] * mic[i];
		}
		projection += (double)x * x + (double)y * y;
		++blocks;
	}
	if (blocks * 4U < (unsigned)periods) return -ENODATA;
	double norm = (double)BLOCK_FRAMES * reference * reference * power;
	double share = norm ? 2.0 * projection / norm : 0.0;
	*energy = (unsigned)(MIN(share, 1.0) * 1000.0);
	return 0;
}

int hw_check_echo(unsigned *score, bool (*stop)(void))
{
	unsigned baseline = 0, tone = 0;
	*score = 0;
	if (!i2s_ok) return -ENOTSUP;
	k_mutex_lock(&audio_lock, K_FOREVER);
	int rc;
	unsigned attempt = 0;
	do {
		rc = stop() ? -ECANCELED : stream_start(AUDIO_DAI_DIR_TXRX);
		if (!rc) {
			rc = echo_window(false, stop, &baseline);
			if (!rc) rc = echo_window(true, stop, &tone);
			stream_stop(AUDIO_DAI_DIR_TXRX);
		}
	} while (rc == -EIO && ++attempt < CONFIG_DMIS31_CHECK_ATTEMPTS && !stop());
	if (!rc && tone > baseline) *score = tone - baseline;
	k_mutex_unlock(&audio_lock);
	return rc;
}
#endif
