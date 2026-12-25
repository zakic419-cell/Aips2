#include "font.h"
/* For U+0621..U+064A: isolated presentation form and number of forms. */
static const unsigned short iso[42] = {0xFE80,0xFE81,0xFE83,0xFE85,0xFE87,0xFE89,0xFE8D,0xFE8F,0xFE93,0xFE95,
    0xFE99,0xFE9D,0xFEA1,0xFEA5,0xFEA9,0xFEAB,0xFEAD,0xFEAF,0xFEB1,0xFEB5,0xFEB9,0xFEBD,0xFEC1,0xFEC5,0xFEC9,0xFECD,
    0,0,0,0,0,0x640,0xFED1,0xFED5,0xFED9,0xFEDD,0xFEE1,0xFEE5,0xFEE9,0xFEED,0xFEEF,0xFEF1};
static const char forms[] = "122224" "24244" "4442222444444" "4" "00000" "4" "4444444224";

static int utf8(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++, more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more) c &= 0x3F >> more;
    while (more-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return c;
}

static int is_ar(int c) { return c >= 0x621 && c <= 0x64A && iso[c - 0x621]; }
static int nforms(int c) { return is_ar(c) ? (c == 0x640 ? 4 : forms[c - 0x621] - '0') : 0; }

static const glyph_t *glyph(int c)
{
    unsigned int i;
    for (i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); i++)
        if (glyphs[i].code == c) return &glyphs[i];
    return &glyphs['?' - 32];
}

/* Joins the letters and puts them in screen order. Returns the glyph count. */
static int shape(const char *s, unsigned short *out, int *rtl)
{
    int in[256], v[256], n = 0, m = 0, i, prev = 0;
    *rtl = -1;
    while (*s && n < 255) {
        int c = utf8(&s);
        if (c >= 0x64B && c <= 0x65F) continue;          /* vowel marks */
        if (*rtl < 0 && is_ar(c)) *rtl = 1;
        if (*rtl < 0 && ((c | 32) >= 'a' && (c | 32) <= 'z')) *rtl = 0;
        in[n++] = c;
    }
    if (*rtl < 0) *rtl = 0;
    for (i = 0; i < n; i++) {
        int c = in[i], next = i + 1 < n ? in[i + 1] : 0;
        int back = prev && nforms(c) > 1, fwd = nforms(c) == 4 && nforms(next) > 1;
        if (c == 0x644 && (next == 0x622 || next == 0x623 || next == 0x625 || next == 0x627)) {
            int lig = next == 0x622 ? 0xFEF5 : next == 0x623 ? 0xFEF7 : next == 0x625 ? 0xFEF9 : 0xFEFB;
            v[m++] = lig + (prev ? 1 : 0);
            prev = 0;
            i++;
            continue;
        }
        v[m++] = !is_ar(c) || c == 0x640 ? c : iso[c - 0x621] + (back && fwd ? 3 : fwd ? 2 : back ? 1 : 0);
        prev = fwd;
    }
    for (i = 0; i < m; i++) out[i] = v[*rtl ? m - 1 - i : i];
    /* Latin words and numbers stay left to right inside Arabic, and the reverse. */
    for (i = 0; i < m; ) {
        int j = i, a, b;
#define OTHER(c) (*rtl ? ((c) < 128 && ((((c) | 32) >= 'a' && ((c) | 32) <= 'z') || ((c) >= '0' && (c) <= '9'))) \
                       : ((c) >= 0x600))
        while (j < m && OTHER(out[j])) j++;
        for (a = i, b = j - 1; a < b; a++, b--) { unsigned short t = out[a]; out[a] = out[b]; out[b] = t; }
        i = j > i ? j : i + 1;
    }
    return m;
}
