#ifndef TTF_RENDERER_H
#define TTF_RENDERER_H

#include <stdint.h>

/* 32-bit framebuffer in 0xAARRGGBB format; pitch is measured in bytes. */
struct display {
    uint32_t *pixels;
    int width;
    int height;
    int pitch;
    uint32_t color;
    void *font; /* private */
};

int  display_init(struct display *d, uint32_t *pixels,
                  int width, int height, int pitch);
int  ttf_load(struct display *d, const char *filename, int pixel_height);
void printxy(struct display *d, int x, int y, const char *utf8_text);
void setcolor(struct display *d, uint32_t color);
void cls(struct display *d, uint32_t color);
int  text_width(struct display *d, const char *utf8_text);
void display_destroy(struct display *d);

#endif
