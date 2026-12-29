/* SPDX-License-Identifier: Apache-2.0 */
/* A single session owns the microphone, SD deck and lesson state. */
#include <zephyr/kernel.h>
#include <stdio.h>
#include <string.h>
#include "companion_ui.h"
#include "hw.h"
#include "practice.h"
#include "lesson_store.h"
#include "prompts.h"
#include "readings.h"
#ifdef CONFIG_DMIS31_CAMERA_UART
#include "card_camera.h"
#endif
#ifdef CONFIG_DMIS31_STORY_MODEL
#include "local_story.h"
#endif

static struct lesson book;
static struct lesson_store storage;
static atomic_t stop, selection;
static bool loaded;
static unsigned locale;
enum { INACTIVE, WAITING, NEXT, CONFIRM };
enum { SCAN = LM__N, GENERATE, CHAT_PREF, LESSON_PREF, SIZE_PREF, EXIT_MENU };
#define LABEL(key) label_##key[locale]

static const char *word(int i) { return THEMES[i].word; }

static int index_of(const char *text)
{
    for (int i = 0; i < THEME_N; i++)
        if (!strcmp(text, word(i))) return i;
    return -1;
}

void practice_locale(unsigned language) { locale = language == 1; }
void practice_prepare(void) { atomic_clear(&stop); }
void practice_stop(void) { atomic_set(&stop, 1); }
static bool cancelled(void) { return atomic_get(&stop) != 0; }

bool practice_input(bool confirm)
{
    return atomic_cas(&selection, WAITING, confirm ? CONFIRM : NEXT);
}

static void delay(unsigned ms)
{
    while (ms && !cancelled()) {
        unsigned slice = MIN(ms, 25);
        k_msleep(slice);
        ms -= slice;
    }
}

static void notice(const char *text, unsigned ms)
{
    if (!cancelled()) {
        ui_notice(text);
        delay(ms);
    }
}

struct choice { int value; const char *title; };

static int choose(const struct choice *items, size_t count, int current)
{
    size_t pos = 0;
    for (size_t i = 0; i < count; ++i)
        if (items[i].value == current) pos = i;
    int result = -1;
    int64_t until = k_uptime_get() + LESSON_SCAN_MS;
    while (!cancelled() && k_uptime_get() < until) {
        char text[128];
        snprintf(text, sizeof text, "%s\n%s\n%s", items[pos].title, LABEL(next), LABEL(choose));
        ui_notice(text);
        atomic_set(&selection, WAITING);
        while (atomic_get(&selection) == WAITING && !cancelled() && k_uptime_get() < until)
            k_msleep(20);
        if (atomic_get(&selection) == CONFIRM) {
            result = items[pos].value;
            break;
        }
        pos = (pos + 1) % count;
    }
    atomic_clear(&selection);
    ui_notice(NULL);
    return cancelled() ? -1 : result;
}

static bool has_story(int index)
{
    for (size_t i = 0; i < ARRAY_SIZE(readings); ++i)
        if (!strcmp(word(index), readings[i].card)) return true;
    return false;
}

static int next_card(bool story)
{
    int pick = -1;
    for (int i = 0; i < THEME_N; i++) {
        if (story && !has_story(i)) continue;
        if (pick < 0 || book.seen[i] < book.seen[pick]) pick = i;
    }
    return pick;
}

static int scan(void)
{
#ifdef CONFIG_DMIS31_CAMERA_UART
    struct vision_card card;
    ui_state(DMI_FACE_CURIOUS, 0);
    ui_notice(LABEL(scan));
    int rc = camera_scan(index_of, cancelled, &card);
    ui_notice(NULL);
    if (!rc && card.kind == VK_WORD) return card.index;
    if (!rc && card.kind == VK_MENU) return -2;
    /* Mode cards only preselect. A card alone cannot activate a microphone. */
    if (!rc && card.kind == VK_MODE) return -3 - card.index;
#endif
    return -1;
}

static void event(enum lesson_ev ev, int value)
{
    struct lesson_event e = {.ev = ev, .arg = value, .step = book.step};
    struct lesson_action actions[LESSON_MAX_ACTIONS];
    lesson_handle(&book, &e, actions);
}

static bool speak(const char *text)
{
    if (cancelled() || !hw_audio_out() || !tts_covers(hw_voice(), text)) return false;
    ui_notice(NULL);
    ui_state(DMI_FACE_SPEAKING, 0);
    ui_text(true, (const uint8_t *)text, strlen(text), tts_length_ms(hw_voice(), text), true);
    struct hw_say_stats st = {0};
    int rc = hw_say(text, NULL, &stop, &st);
    return !rc && st.samples && !st.tts.missing && !cancelled();
}

#ifdef CONFIG_DMIS31_STORY_MODEL
/* Render a complete sentence if any word is unavailable. Never speak a
 * misleading sentence with the unknown tokens removed. */
static void tell(const char *line, unsigned ms)
{
    if (speak(line)) return;
    size_t total = strlen(line);
    while (*line && !cancelled()) {
        char page[33];
        size_t n = MIN(strlen(line), sizeof page - 1);
        if (line[n]) {
            size_t cut = n;
            while (cut && line[cut] != ' ') --cut;
            if (cut) n = cut;
        }
        memcpy(page, line, n);
        page[n] = 0;
        notice(page, MAX(1400u, (unsigned)(ms * n / total)));
        line += n;
        while (*line == ' ') ++line;
    }
}
#endif

static int quiz_answer(void)
{
    int target = book.target;
    struct choice answers[5];
    int offset = book.rng % 3;
    for (int i = 0; i < 3; ++i) {
        int card = (target + i - offset + THEME_N) % THEME_N;
        answers[i] = (struct choice){card, word(card)};
    }
    int n = 3;
#ifdef CONFIG_DMIS31_CAMERA_UART
    answers[n++] = (struct choice){-2, LABEL(scan)};
#endif
    answers[n++] = (struct choice){-1, LABEL(exit)};
    int choice = choose(answers, n, answers[0].value);
    return choice == -2 ? scan() : choice;
}

static bool run_lesson(int mode, int card, bool generate)
{
    event(EV_MODE, mode);
    if (mode == LM_QUIZ) {
        if (book.target < 0 || !speak(word(book.target))) return false;
        event(EV_SPEECH_DONE, 0);
        ui_clear();
        card = quiz_answer();
    } else if (card < 0) {
        card = next_card(mode == LM_STORY && !generate);
    }
    if (card < 0 || card >= THEME_N || cancelled()) return false;
    event(EV_CARD, card);
    if (mode == LM_QUIZ) {
        bool ok = card == book.target;
        ui_state(ok ? DMI_FACE_HAPPY : DMI_FACE_CONFUSED, 0);
        notice(ok ? LABEL(correct) : LABEL(retry), LESSON_FEEDBACK_MS);
    } else if (mode == LM_STORY) {
        if (generate) {
#ifdef CONFIG_DMIS31_STORY_MODEL
            ui_state(DMI_FACE_THINKING, 0);
            ui_notice(LABEL(reading));
            if (local_story(card, cancelled, tell)) return false;
#else
            return false;
#endif
        } else {
            if (!has_story(card)) return false;
            for (unsigned i = 0; i < ARRAY_SIZE(readings); ++i)
                if (!strcmp(readings[i].card, word(card)) && !speak(readings[i].line))
                    return false;
        }
        event(EV_STORY_DONE, 0);
    } else {
        if (!speak(word(card))) return false;
        event(EV_SPEECH_DONE, 0);
        if (mode == LM_REPEAT) {
            struct vad result = {0};
            ui_state(DMI_FACE_LISTENING, 0);
            ui_notice(LABEL(listen));
            int answer = hw_listen(LESSON_LISTEN_WAIT_MS, &result, &stop);
            if (answer < 0 || cancelled()) return false;
            /* VAD measures activity only. Never send a pronunciation score. */
            event(EV_BUTTON, 0);
            ui_state(answer == VAD_END ? DMI_FACE_HAPPY : DMI_FACE_CONFUSED, 0);
            notice(answer == VAD_END ? LABEL(heard) : LABEL(quiet), LESSON_FEEDBACK_MS);
        } else {
            delay(LESSON_FEEDBACK_MS);
        }
    }
    return !cancelled();
}

void practice_run(void)
{
    if (!loaded) {
        lesson_init(&book, THEME_N, k_cycle_get_32());
        int rc = lesson_restore(&storage, &book, index_of, hw_file_part, hw_file_save);
        loaded = rc == 0 || rc == -EROFS;
        if (rc) notice(LABEL(readonly), 1200);
    }
    const struct choice modes[] = {
        {LM_FLASHCARD, LABEL(cards)}, {LM_STORY, LABEL(story)},
        {LM_REPEAT, LABEL(repeat)}, {LM_QUIZ, LABEL(quiz)},
#ifdef CONFIG_DMIS31_CAMERA_UART
        {SCAN, LABEL(scan)},
#endif
#ifdef CONFIG_DMIS31_STORY_MODEL
        {GENERATE, LABEL(generate)},
#endif
#ifndef CONFIG_LV_Z_POINTER_FROM_CHOSEN_TOUCH
        {CHAT_PREF, LABEL(chat_cc)}, {LESSON_PREF, LABEL(lesson_cc)}, {SIZE_PREF, LABEL(size_cc)},
#endif
        {EXIT_MENU, LABEL(exit)}
    };
    int card = -1, initial = LM_FLASHCARD;
    int mode;
    do {
        mode = choose(modes, ARRAY_SIZE(modes), initial);
        if (mode == SCAN) {
            card = scan();
            if (card == -1) notice(LABEL(failed), 1200);
            if (card == -2) return;
            initial = card <= -3 ? -3 - card : LM_FLASHCARD;
        }
    } while (mode == SCAN && !cancelled());
    if (mode < 0 || mode == EXIT_MENU || cancelled()) return;
    if (mode >= CHAT_PREF && mode <= SIZE_PREF) {
        ui_caption(mode == CHAT_PREF ? CHAT_CC : mode == LESSON_PREF ? LESSON_CC : SIZE_CC);
        delay(1800);
        ui_notice(NULL);
        return;
    }
    struct lesson before = book;
    bool generated = mode == GENERATE;
    bool ok = run_lesson(generated ? LM_STORY : mode, card, generated);
    event(EV_MENU, 0);
    if (!ok || cancelled()) {
        book = before;
        ui_state(DMI_FACE_CONFUSED, 0);
        notice(LABEL(failed), 1400);
    } else if (lesson_commit(&storage, &book, word, hw_file_save)) {
        notice(LABEL(readonly), 1400);
    }
    ui_notice(NULL);
    ui_clear();
}
