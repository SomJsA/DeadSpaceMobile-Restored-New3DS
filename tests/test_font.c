/* Hand-written mask data. No external font files are needed. */
#include "font.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "font check %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
    static const uint8_t input[] = {1, 2, 3, 99, 0, 5, 0, 99};
    uint8_t pixels[12], before[12];
    memset(pixels, 0x77, sizeof pixels);
    const NfMask mask = {input, sizeof input, 4, 3, 2};
    const NfAtlas atlas = {pixels, sizeof pixels, 4, 3, 3};
    NfStamp stamp;
    CHECK(nf_copy_mask(&mask, &atlas, -1, 1, &stamp) == NF_OK);
    CHECK(stamp.x == 0 && stamp.y == 1 && stamp.w == 2 && stamp.h == 2 && stamp.ink == 3);
    CHECK(pixels[4] == 2 && pixels[5] == 3 && pixels[8] == 5 && pixels[9] == 0);
    CHECK(pixels[2] == 0x77 && pixels[6] == 0x77 && pixels[7] == 0x77 && pixels[11] == 0x77);
    memcpy(before, pixels, sizeof before);
    CHECK(nf_copy_mask(&mask, &atlas, INT32_MIN, INT32_MAX, &stamp) == NF_EMPTY);
    NfMask short_mask = mask;
    short_mask.bytes = 1;
    CHECK(nf_copy_mask(&short_mask, &atlas, 0, 0, &stamp) != NF_OK);
    CHECK(!memcmp(before, pixels, sizeof before));
    NfFont font;
    CHECK(nf_open(&font, input, sizeof input) != NF_OK);
    puts("PASS font clipping, stride, bounds and short input");
    return 0;
}
