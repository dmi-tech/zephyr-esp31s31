/* SPDX-License-Identifier: Apache-2.0 */
/* Pinned TinyStories PLE v1. Keep embeddings, decoder and KV cache in PSRAM.
 * Read just one row of the large PLE tensor per step. No model partition. */
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include "local_story.h"
#include "psram_alloc.h"
#include "prompts.h"
#include "vocab.h"
#include "story.h"
#define DMIS31_SD_PLE
#define LLM_INT8_ACT 1
#include "llm.h"

#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#include <psa/crypto.h>
#include "hw.h"
typedef psa_hash_operation_t digest_t;
static int begin(digest_t *h)
{
    *h = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
    return psa_crypto_init() || psa_hash_setup(h, PSA_ALG_SHA_256);
}
static int add(digest_t *h, const void *p, size_t n) { return psa_hash_update(h, p, n); }
static int finish(digest_t *h, uint8_t *out)
{
    size_t n;
    return psa_hash_finish(h, out, 32, &n) || n != 32;
}
static void release(digest_t *h) { psa_hash_abort(h); }
#else
#include <openssl/evp.h>
int hw_file_part(const char *name, uint32_t off, void *buf, size_t n);
typedef EVP_MD_CTX *digest_t;
static int begin(digest_t *h)
{
    *h = EVP_MD_CTX_new();
    return !*h || EVP_DigestInit_ex(*h, EVP_sha256(), NULL) != 1;
}
static int add(digest_t *h, const void *p, size_t n) { return EVP_DigestUpdate(*h, p, n) != 1; }
static int finish(digest_t *h, uint8_t *out) { return EVP_DigestFinal_ex(*h, out, NULL) != 1; }
static void release(digest_t *h) { EVP_MD_CTX_free(*h); }
#endif

/* Exact dimensions, offsets and digest are a single compatibility contract.
 * Files with other layouts must never be passed to llm_load. */
enum {
    DIM = 96, LAYERS = 6, PLE = 128, FF = 66, VOCAB = 32768, SEQ = 256,
    CODES = LAYERS * PLE / 2, SCALES = 2 * LAYERS,
    START = 1677380, END = START + VOCAB * (CODES + SCALES),
    TOTAL = 14912348, COMPACT = TOTAL - END + START + CODES + SCALES,
    PAGE = 4096, PAGES = (TOTAL + PAGE - 1) / PAGE
};
static const uint8_t expected[32] = {
    0x1d,0x83,0x26,0xc0,0x5c,0x38,0x3c,0xcf,0xa6,0x15,0xf5,0x45,0x55,0x75,0x80,0x28,
    0x17,0xcb,0x45,0x3d,0xbc,0x7a,0xb2,0x88,0x75,0xd4,0x1a,0x9d,0xbb,0x45,0x47,0x7e
};

struct engine {
    Model model;
    struct story story;
    uint32_t mask[(VOCAB_N + 31) / 32];
    float x[DIM], h[DIM], qkv[3 * DIM], attention[DIM], g1[FF], g2[PLE];
    float ple[LAYERS * PLE], tmp[LAYERS * PLE], row[LAYERS * PLE], scores[SEQ];
    float logits[VOCAB_N], key[LAYERS * SEQ * DIM], value[LAYERS * SEQ * DIM];
    uint8_t page[PAGE], hashes[PAGES][32];
    uint8_t weights[COMPACT];
    bool (*stop)(void);
    void (*emit)(const char *, unsigned);
};
_Static_assert(sizeof(struct engine) <= 3584 * 1024, "model PSRAM budget");

static int page_hash(struct engine *e, unsigned n, uint8_t hash[32])
{
    digest_t h;
    int bad = begin(&h) || add(&h, e->page, n) || finish(&h, hash);
    release(&h);
    return bad;
}

static int load(struct engine *e)
{
    uint8_t hash[32];
    digest_t h;
    int err = -EBADMSG;
    if (begin(&h)) goto done;
    for (unsigned off = 0; off < TOTAL; off += PAGE) {
        if (e->stop()) { err = -ECANCELED; goto done; }
        unsigned n = TOTAL - off < PAGE ? TOTAL - off : PAGE;
        if (hw_file_part("STORY.BIN", off, e->page, n) != (int)n ||
            add(&h, e->page, n) || page_hash(e, n, e->hashes[off / PAGE])) goto done;
        if (off < START)
            memcpy(e->weights + off, e->page, START - off < n ? START - off : n);
        if (off + n > END) {
            unsigned first = off < END ? END : off;
            memcpy(e->weights + START + CODES + SCALES + (first - END),
                   e->page + (first - off), off + n - first);
        }
    }
    if (hw_file_part("STORY.BIN", TOTAL, e->page, 1) != 0 ||
        finish(&h, hash) || memcmp(hash, expected, 32)) goto done;
    if (!llm_load(e->weights, &e->model) && e->model.image_bytes == COMPACT &&
        e->model.out_vocab == VOCAB_N && e->model.c.seq_len == SEQ) err = 0;
done:
    release(&h);
    return err;
}

/* Detect card replacement or corruption between verification and inference. */
static bool fetch(struct engine *e, uint8_t *dst, unsigned off, unsigned n)
{
    while (n) {
        unsigned base = off - off % PAGE;
        unsigned part = PAGE - off % PAGE;
        if (part > n) part = n;
        uint8_t hash[32];
        if (e->stop() || hw_file_part("STORY.BIN", base, e->page, PAGE) != PAGE ||
            page_hash(e, PAGE, hash) || memcmp(hash, e->hashes[base / PAGE], 32)) return false;
        memcpy(dst, e->page + off % PAGE, part);
        dst += part;
        off += part;
        n -= part;
    }
    return true;
}

static const float *step(void *ctx, int token, int pos)
{
    struct engine *e = ctx;
    if ((unsigned)token >= VOCAB || (unsigned)pos >= SEQ ||
        !fetch(e, e->weights + START, START + token * CODES, CODES) ||
        !fetch(e, e->weights + START + CODES, START + VOCAB * CODES + token * SCALES, SCALES))
        return NULL;
    Scratch buf = {.x=e->x, .h=e->h, .qkv=e->qkv, .att=e->attention,
                   .g1=e->g1, .g2=e->g2, .ple=e->ple, .tmpP=e->tmp, .trow=e->row,
                   .logits=e->logits, .scores=e->scores, .kcache=e->key, .vcache=e->value};
    llm_forward(&e->model, token, pos, &buf);
    return buf.logits;
}

static bool stopped(void *ctx) { return ((struct engine *)ctx)->stop(); }
static void sentence(void *ctx, const char *s, int len, int index)
{
    struct engine *e = ctx;
    if (!e->stop() && len > 0) e->emit(s, 1000u + len * 67u);
}

int local_story(int card, bool (*stop)(void), void (*emit)(const char *, unsigned))
{
    if ((unsigned)card >= THEME_N || !stop || !emit) return -EINVAL;
    struct engine *e = robot_psram_calloc(1, sizeof *e);
    if (!e) return -ENOMEM;
    e->stop = stop;
    e->emit = emit;
    int err = load(e);
    if (!err) {
        struct story_model model = {.ctx=e, .forward=step, .vocab_n=VOCAB_N, .seq_len=SEQ,
                                    .eos=0, .vocab_blob=VOCAB_BLOB, .vocab_off=VOCAB_OFF};
        struct story_sink sink = {.ctx=e, .on_sentence=sentence, .should_stop=stopped};
        struct story_params p = STORY_PARAMS_DEFAULT;
#ifdef __ZEPHYR__
        p.seed = k_cycle_get_32();
#endif
        const struct theme *th = &THEMES[card];
        struct story_result result = {0};
        story_init(&e->story, &model, e->mask);
        err = story_run(&e->story, &p, THEME_IDS + th->first, th->n, th->word, &sink, &result);
        if (!err && (!result.sentences || result.end == STORY_END_FILTER)) err = -ENODATA;
    }
    robot_psram_free(e);
    return stop() ? -ECANCELED : err;
}
