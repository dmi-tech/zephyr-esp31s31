/*
 * Robot hardware glue on Zephyr (board side of audio.c, vad.c, tts.c,
 * progress.c and robot_io.c). Everything degrades gracefully when a part is
 * missing, so the same image runs on the bare board:
 *
 *   SD card      FAT on /SD: (SPI3 slot of the board); files in /SD:/ROBOT/
 *                progress.bin is written atomically (tmp file, then rename,
 *                previous copy kept as .bak)
 *   voice        /SD:/ROBOT/WORDS.VPK (scripts/gen_robot_voice.py); without it
 *                hw_say() returns -ENOENT and the caller keeps its own timing
 *   audio out    I2S0 -> ES8311 codec -> NS4150B amplifier when
 *                robot_hw.overlay adds the codec; without it (or with the
 *                module unplugged), hw_say() still decodes the voice in real time
 *                (same SD reads, same CPU load, same word timing) and drops
 *                the samples, and cues go to the PWM buzzer
 *   microphone   I2S0 RX <- ES8311 (one mono microphone); hw_listen() runs
 *                the VAD. Without the codec it returns -ENOTSUP
 *   talk button  IO60 (IO61 with robot_boot_talk.overlay), polled every
 *                10 ms by the io thread; on the bare board a wire from H1
 *                pin 40 to GND is the button
 *   LEDs         WS2812 chain (led_strip), effects of robot_io.c at 30 ms
 *   battery      MAX17048 when the overlay has it (I2C0 0x36), every 10 s
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_HW_H
#define DMIS31_ROBOT_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/sys/atomic.h>

#include "robot_io.h"
#include "tts.h"
#include "vad.h"

#define HW_DIR "/SD:/ROBOT"

/* Starts the io thread; mounts the SD card and opens the voice pack if they
 * are there. Safe to call once from main().
 */
void hw_init(void (*button)(int btn_flags));
/* One-time alternative for playback tests without SD, mic or the I/O thread. */
int hw_speaker_init(void);
/* One line about every part, for the boot log and "hw info". */
void hw_describe(char *buf, size_t n);

/* SD files (name relative to HW_DIR). */
bool hw_sd_ready(void);
/* Loads the newest copy that valid() accepts: name, then the .TMP and .BAK
 * left by an interrupted save. Returns its size, or < 0.
 */
int hw_file_load(const char *name, void *buf, size_t max,
		 bool (*valid)(const void *buf, size_t n));
int hw_file_save(const char *name, const void *buf, size_t n);	/* 0, or < 0 */

/* File upload over the console (shell hw put, scripts/robot_upload.py): data
 * goes to UPLOAD.TMP and gets its name only when the CRC-32 matches.
 */
/* Part of HW_DIR/name at off: bytes read (0 at the end) or < 0. */
int hw_file_part(const char *name, uint32_t off, void *buf, size_t n);
int hw_upload_begin(const char *name, uint32_t size);
int hw_upload_data(const void *buf, size_t n);
int hw_upload_end(uint32_t crc);	/* 0, -EBADMSG (size or CRC); WORDS.VPK is put to use at once */

/* Voice pack */
int hw_voice_open(void);	/* 0, -ENOENT, -EINVAL, -ENOMEM */
const struct vpk *hw_voice(void);
bool hw_audio_out(void);	/* real speaker path (I2S) */

struct hw_say_stats {
	uint32_t samples, late_blocks, max_read_us;
	uint32_t empty_blocks, longest_empty;
	struct tts_stats tts;
};

/* Speaks text with the voice pack; blocks until done or *stop is set.
 * on_word(word) is called when that word starts to sound. Returns 0,
 * -ENOENT without a pack, -ECANCELED when stopped.
 */
int hw_say(const char *text, void (*on_word)(int word), const atomic_t *stop,
	   struct hw_say_stats *st);
void hw_volume(int percent);
/* Speaker amplifier enable (NS4150B EN on a GPIO, dmis31-display-talk): on
 * once the codec output has settled, off before a reboot. No-op without it.
 */
void hw_spk_amp(bool on);
/* Sine at -6 dBFS times the volume (R-A02). 0, -ENOTSUP without the codec. */
int hw_tone(int hz, int ms);
/* Plays HW_DIR/name (WAV, 16 kHz, mono, PCM 16 bit; 8.3 name). late_blocks
 * counts gaps. 0, -ENOTSUP, -ENODEV (no card), -ENOENT, -EINVAL (format).
 */
int hw_play(const char *name, struct hw_say_stats *st);
/* Beeps, records ms (500..10000) from the microphone into HW_DIR/name (WAV,
 * 16 kHz, mono) and measures it; the VAD runs over the recording.
 */
struct hw_rec_stats {
	int ms, clipped;
	int floor_cdb, rms_cdb, peak_cdb;	/* peak_cdb: highest sample */
	int utterances, utt_ms, utt_mean_cdb;	/* the longest utterance */
	int nbins;
	int8_t bin_db[40];	/* level of each 250 ms, dBFS */
};
int hw_rec(const char *name, int ms, struct hw_rec_stats *st);
void hw_noise_filter(int db);	/* microphone noise suppressor: 0 off .. 20, default 9 */
int hw_mic_gain(int db);	/* 0..30 in steps of 3, until the next reset */
/* Looks for the ES8311 on I2C and compares its key registers; text in buf. */
int hw_codec_check(char *buf, size_t n);
/* Measures the codec wiring at the pads: clock activity, which of IO33/IO34
 * the module drives, a digital loop through the codec, the tone in the
 * microphone. One text per call of line(). 0 or < 0 (stream error).
 */
int hw_wires(void (*line)(const char *s));

/* Microphone: waits up to max_ms for an utterance; fills v. Returns
 * VAD_END, VAD_NONE (nothing said), -ENOTSUP without a microphone.
 */
int hw_listen(int max_ms, struct vad *v, const atomic_t *stop);

/* Microphone as a stream, for the talk link (net_talk.c): after the codec
 * settles, sink() gets every 20 ms (n = 320 samples, 16 kHz mono, the same
 * filters as hw_listen) until *stop is set, sink() returns < 0 or max_ms
 * have passed. sink() runs on the caller's thread and must not block: the
 * I2S receiver has a bounded DMA queue. Returns ms or the original driver
 * error. Optional stage receives a local label, never sample data.
 */
/* On entry out contains the preceding block as scaled for the codec. */
int hw_duplex(bool (*period)(int16_t *mic, int16_t *out, bool continuous));
#if defined(CONFIG_DMIS31_TURN_AUDIO) && CONFIG_DMIS31_MIC_GAIN_MAX > 1
void hw_level_speech(int16_t *pcm, size_t count);
#endif
int hw_mic_stream(int max_ms, int (*sink)(void *ctx, const int16_t *pcm, int n), void *ctx,
		  const atomic_t *stop, const char **stage);

/* Speaker as a stream, for replies from the server: src() fills up to n
 * samples (16 kHz mono) and returns how many, 0 at the end, or < 0 when
 * nothing has arrived yet (a 10 ms gap of silence is played and counted in
 * st->late_blocks). Runs until the end, *stop, or a stream error; the
 * volume of hw_volume() applies. The optional retired callback receives
 * completed mono source sample counts on the audio task, excluding silence
 * inserted by the driver. Neither callback may block. A failed drain or
 * ambiguous release is an error. Returns 0, -ENOTSUP, -ECANCELED, < 0.
 */
int hw_spk_stream(int (*src)(void *ctx, int16_t *pcm, int n), void *ctx, const atomic_t *stop,
		  struct hw_say_stats *st, void (*retired)(unsigned samples));

void hw_leds(enum led_effect e);
void hw_led_level(int level);
void hw_cue(enum cue c);	/* asynchronous */
struct battery hw_battery(void);
bool hw_button_down(void);

#endif
