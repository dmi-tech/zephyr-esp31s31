/* SPDX-License-Identifier: Apache-2.0 */
#include "robot_profile.h"
#include <string.h>

bool avatar_valid(const struct avatar *a)
{
    return a->mode < 3 && a->idle && a->idle <= 64 &&
           a->tint < 6 && a->style < 3 && a->voice < 4;
}

/* X-DMI-Avatar: one digit per field, two digits for the local expression.
 * The server uses 4 for the provisioned voice. Reject the whole invalid tuple. */
bool avatar_read(struct avatar *a, const char *text, size_t n)
{
    if (n != 6) return false;
    uint8_t v[6];
    for (size_t i = 0; i < n; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
        v[i] = text[i] - '0';
    }
    struct avatar next = {v[0], v[1]*10 + v[2], v[3], v[4], v[5] == 4 ? a->voice : v[5]};
    if (!avatar_valid(&next)) return false;
    *a = next;
    return true;
}

bool profile_valid(const struct robot_profile *p, bool wifi)
{
    if (memcmp(p->magic, "S31P", 4) || !(p->port[0] || p->port[1]) ||
        p->host[0] == 0 || p->host[127] || p->token[64] || p->ssid[32] || p->password[63] ||
        !avatar_valid(&p->face) || p->speed >= 5 || p->language > 1 || p->activity > 2 ||
        (p->activity == 1 && !p->language) || p->volume > 100 ||
        (p->subtitles & 0xc0) != 0x80 || (p->subtitles & 0x30) == 0x30) return false;
    unsigned size = p->size[0]*256u + p->size[1];
    if (!size || size > sizeof(p->ca)) return false;
    if (!wifi && (p->ssid[0] || p->password[0])) return false;
    if (wifi && (!p->ssid[0] || strlen(p->password) < 8)) return false;
    for (unsigned i = 0; i < 64; i++)
        if (!p->token[i] || !strchr("0123456789abcdef", p->token[i])) return false;
    for (const char *c = p->host; *c; ++c)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') ||
              *c == '.' || *c == '-')) return false;
    return true;
}
