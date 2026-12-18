/* Run from source root: cc -std=c11 -O2 Extensions/Tests/decoder_rgb_test.c -lm -o decoder_rgb_test && ./decoder_rgb_test */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STB_IMAGE_RESIZE2_IMPLEMENTATION
#include "../../stubs/stb_image_resize2.h"
#include "../../stubs/decoder_rgb.h"

int main(void)
{
    /* Four unequal pixels of different colors detect a vertical flip,
       accidental horizontal mirroring, and a red/blue channel swap. */
    unsigned char rgb[2*2*3] = {255,0,0, 0,255,0, 0,0,255, 255,255,255};
    unsigned char expected[2*2*3] = {255,0,0, 255,255,255, 0,0,255, 0,255,0};
    unsigned char dst[2*2*3] = {0};
    decoder_rgb_to_dib(rgb,dst,2,2);
    assert(memcmp(expected,dst,sizeof dst)==0);
    memset(dst,0,sizeof dst);
    assert(resize_decoded_rgb_to_dib(rgb,2,2,dst,2,2));
    assert(memcmp(expected,dst,sizeof dst)==0);

    /* Decode four blocks of solid asymmetric colors, including bottom
       padding. Verify resize orientation, component order and cropping. */
    unsigned char padded[8*10*3], out[4*4*3];
    for (int y=0;y<10;y++) for (int x=0;x<8;x++) {
        unsigned char *p=padded+(y*8+x)*3;
        p[0]=(y<4 && x<4)?255:0;
        p[1]=(y<4 && x>=4)?255:0;
        p[2]=(y>=4 && y<8 && x<4)?255:0;
        if(y>=8) p[0]=p[1]=p[2]=255; /* cropped padding */
    }
    assert(resize_decoded_rgb_to_dib(padded,8,8,out,4,4));
    assert(out[0]>220 && out[1]<40 && out[2]<40); /* bottom-left blue */
    assert(out[9]<40 && out[10]<40 && out[11]<40); /* bottom-right black */
    assert(out[36]<40 && out[37]<40 && out[38]>220); /* top-left red */
    assert(out[45]<40 && out[46]>220 && out[47]<40); /* top-right green */
    assert(!resize_decoded_rgb_to_dib(NULL,2,2,dst,2,2));
    puts("Decoder RGB orientation, color order, resize and crop: PASS");
    return 0;
}
