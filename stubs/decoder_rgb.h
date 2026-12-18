/* Decoder RGB24 helpers. Decoders provide tightly packed RGB, top row
   first; the ImgSource replacement stores tightly packed bottom-up BGR.
   Include after stb_image_resize2.h (and stdlib.h). */
#ifndef TSREADER_DECODER_RGB_H
#define TSREADER_DECODER_RGB_H

static void decoder_rgb_to_dib(const unsigned char *src, unsigned char *dst,
                               int w, int h)
{
    size_t row_bytes = (size_t)w * 3;
    int y, x;
    for (y = 0; y < h; ++y)
    {
        const unsigned char *s = src + (size_t)y * row_bytes;
        unsigned char *d = dst + (size_t)(h - 1 - y) * row_bytes;
        for (x = 0; x < w; ++x, s += 3, d += 3)
        {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
        }
    }
}

/* Resize while pixels are still top-down RGB. Convert only the result to
   the existing internal bitmap convention. srcH can exclude decoder
   padding at the bottom (1088 -> 1080), so crop before flipping. */
static int resize_decoded_rgb_to_dib(const unsigned char *src, int srcW, int srcH,
                                      unsigned char *dst, int dstW, int dstH)
{
    unsigned char *rgb;
    if (!src || !dst || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0)
        return 0;
    rgb = stbir_resize_uint8_linear(src, srcW, srcH, 0,
                                    NULL, dstW, dstH, 0, STBIR_RGB);
    if (!rgb)
        return 0;
    decoder_rgb_to_dib(rgb, dst, dstW, dstH);
    free(rgb);
    return 1;
}

#endif
