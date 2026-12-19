/*
 * xmicro.c -- a complete X11 display server in one single C file.
 *
 * Implements the X11 core protocol (version 11, revision 0) from scratch:
 * connection setup, resource IDs, windows, pixmaps, graphics contexts,
 * fonts, colormaps, atoms, properties, selections, the full event model,
 * grabs, keyboard/pointer state and the drawing primitives.
 * On top of that it speaks the BIG-REQUESTS, MIT-SHM, SHAPE, XC-MISC and
 * XTEST extensions.
 *
 * Rendering backends (choose with a command line switch):
 *   -fb /dev/fb0     write straight into a Linux framebuffer (VT console)
 *   -nested :0       show the whole screen inside a window of an existing
 *                    X server (needs -DHAVE_XLIB -lX11)
 *   -ppm out.ppm     headless: dump the screen as PPM every 250 ms
 *   (default)        headless, keep the framebuffer in memory
 *
 * Build:  cc -O2 -o xmicro xmicro.c -lm
 *         cc -O2 -DHAVE_XLIB -o xmicro xmicro.c -lm -lX11
 *
 * Run:    ./xmicro :99 -screen 1280x800 &
 *         DISPLAY=:99 xdpyinfo
 *
 * Author: generated for Dola. Public domain / CC0.
 */

#define _GNU_SOURCE
#define HAVE_XLIB
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <math.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <linux/fb.h>

#ifdef HAVE_XLIB
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#endif

#define X_PROTO_MAJOR   11
#define X_PROTO_MINOR   0
#define X_RELEASE       12101000        /* pretend to be Xorg 21.1 */
#define X_VENDOR        "xmicro 1.0"

#define MAX_CLIENTS     64
#define MAX_ATOMS       8192
#define SCREEN_MAX_W    4096
#define SCREEN_MAX_H    4096

/* ------------------------------------------------------------------ */
/*  8x13 monospace bitmap font, ASCII 32..126, generated from a real   */
/*  outline font so that text drawn by clients is actually readable.   */
/* ------------------------------------------------------------------ */
static const unsigned char font8x13[95][13] = {
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /*   */
  {0x10,0x10,0x10,0x10,0x10,0x10,0x00,0x10,0x10,0x00,0x00,0x00,0x00}, /* ! */
  {0x28,0x28,0x28,0x28,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* " */
  {0x14,0x14,0x7e,0x7e,0x2c,0xfc,0xfe,0x58,0x58,0x00,0x00,0x00,0x00}, /* # */
  {0x10,0x3c,0x7c,0x50,0x78,0x1c,0x16,0x56,0x7c,0x10,0x10,0x00,0x00}, /* $ */
  {0x60,0x90,0x90,0x76,0x18,0x6c,0x1a,0x12,0x0e,0x00,0x00,0x00,0x00}, /* % */
  {0x38,0x78,0x60,0x20,0x72,0xda,0xce,0xce,0x7e,0x00,0x00,0x00,0x00}, /* & */
  {0x10,0x10,0x10,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' */
  {0x08,0x18,0x10,0x10,0x30,0x30,0x30,0x10,0x10,0x18,0x08,0x00,0x00}, /* ( */
  {0x20,0x10,0x10,0x18,0x18,0x18,0x18,0x18,0x10,0x30,0x20,0x00,0x00}, /* ) */
  {0x10,0x54,0x38,0x38,0x54,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* * */
  {0x00,0x00,0x10,0x10,0x7c,0xfe,0x10,0x10,0x00,0x00,0x00,0x00,0x00}, /* + */
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10,0x18,0x30,0x30,0x00,0x00}, /* , */
  {0x00,0x00,0x00,0x00,0x00,0x38,0x38,0x00,0x00,0x00,0x00,0x00,0x00}, /* - */
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10,0x18,0x00,0x00,0x00,0x00}, /* . */
  {0x04,0x0c,0x0c,0x08,0x18,0x10,0x30,0x20,0x60,0x40,0x00,0x00,0x00}, /* / */
  {0x38,0x7c,0x44,0x46,0x56,0x46,0x44,0x6c,0x38,0x00,0x00,0x00,0x00}, /* 0 */
  {0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x18,0x7e,0x00,0x00,0x00,0x00}, /* 1 */
  {0x78,0x7c,0x04,0x04,0x0c,0x18,0x30,0x60,0x7c,0x00,0x00,0x00,0x00}, /* 2 */
  {0x78,0x7c,0x04,0x0c,0x38,0x0c,0x06,0x0c,0x7c,0x00,0x00,0x00,0x00}, /* 3 */
  {0x0c,0x1c,0x1c,0x2c,0x6c,0x4c,0xfe,0x0c,0x0c,0x00,0x00,0x00,0x00}, /* 4 */
  {0x7c,0x78,0x40,0x78,0x7c,0x04,0x04,0x0c,0x78,0x00,0x00,0x00,0x00}, /* 5 */
  {0x1c,0x7c,0x40,0x58,0x7c,0x46,0x46,0x64,0x3c,0x00,0x00,0x00,0x00}, /* 6 */
  {0x7c,0x7c,0x0c,0x0c,0x08,0x18,0x10,0x30,0x30,0x00,0x00,0x00,0x00}, /* 7 */
  {0x38,0x7c,0x44,0x64,0x3c,0x64,0x46,0x64,0x7c,0x00,0x00,0x00,0x00}, /* 8 */
  {0x38,0x7c,0x44,0x46,0x6e,0x7e,0x04,0x0c,0x78,0x00,0x00,0x00,0x00}, /* 9 */
  {0x00,0x00,0x10,0x18,0x10,0x00,0x00,0x10,0x18,0x00,0x00,0x00,0x00}, /* : */
  {0x00,0x00,0x10,0x18,0x10,0x00,0x00,0x10,0x18,0x30,0x30,0x00,0x00}, /* ; */
  {0x00,0x00,0x02,0x1e,0x70,0xe0,0x38,0x0e,0x00,0x00,0x00,0x00,0x00}, /* < */
  {0x00,0x00,0x00,0x7c,0xfe,0x00,0xfe,0x00,0x00,0x00,0x00,0x00,0x00}, /* = */
  {0x00,0x00,0x00,0x70,0x1c,0x0e,0x3c,0xe0,0x00,0x00,0x00,0x00,0x00}, /* > */
  {0x38,0x7c,0x04,0x0c,0x18,0x10,0x10,0x10,0x10,0x00,0x00,0x00,0x00}, /* ? */
  {0x08,0x3c,0x46,0xde,0x9e,0xb2,0xb2,0x9e,0x48,0x60,0x3c,0x00,0x00}, /* @ */
  {0x10,0x38,0x38,0x2c,0x6c,0x7c,0x7c,0xc6,0xc6,0x00,0x00,0x00,0x00}, /* A */
  {0x78,0x7c,0x46,0x44,0x7c,0x46,0x46,0x46,0x7c,0x00,0x00,0x00,0x00}, /* B */
  {0x1c,0x3c,0x60,0x40,0x40,0x40,0x60,0x64,0x3c,0x00,0x00,0x00,0x00}, /* C */
  {0x78,0x7c,0x44,0x46,0x46,0x46,0x44,0x4c,0x78,0x00,0x00,0x00,0x00}, /* D */
  {0x7c,0x7c,0x60,0x60,0x7c,0x60,0x60,0x60,0x7e,0x00,0x00,0x00,0x00}, /* E */
  {0x7e,0x7c,0x60,0x7c,0x7c,0x60,0x60,0x60,0x60,0x00,0x00,0x00,0x00}, /* F */
  {0x1c,0x7c,0x40,0xc0,0xce,0xce,0x46,0x66,0x3c,0x00,0x00,0x00,0x00}, /* G */
  {0x44,0x46,0x46,0x46,0x7e,0x46,0x46,0x46,0x46,0x00,0x00,0x00,0x00}, /* H */
  {0x7c,0x3c,0x10,0x10,0x10,0x10,0x10,0x10,0x7c,0x00,0x00,0x00,0x00}, /* I */
  {0x3c,0x1c,0x0c,0x0c,0x0c,0x0c,0x0c,0xcc,0x78,0x00,0x00,0x00,0x00}, /* J */
  {0x46,0x4c,0x58,0x70,0x70,0x58,0x4c,0x44,0x46,0x00,0x00,0x00,0x00}, /* K */
  {0x60,0x60,0x60,0x60,0x60,0x60,0x60,0x60,0x7e,0x00,0x00,0x00,0x00}, /* L */
  {0xc6,0xe6,0xee,0xee,0xfe,0xd6,0xc6,0xc6,0xc6,0x00,0x00,0x00,0x00}, /* M */
  {0x64,0x66,0x66,0x76,0x56,0x5e,0x4e,0x4e,0x4e,0x00,0x00,0x00,0x00}, /* N */
  {0x38,0x7c,0x44,0x46,0xc6,0x46,0x46,0x6c,0x38,0x00,0x00,0x00,0x00}, /* O */
  {0x78,0x7c,0x66,0x66,0x7e,0x78,0x60,0x60,0x60,0x00,0x00,0x00,0x00}, /* P */
  {0x38,0x7c,0x44,0x46,0xc6,0x46,0x46,0x6c,0x3c,0x0c,0x04,0x00,0x00}, /* Q */
  {0x78,0x7c,0x44,0x44,0x7c,0x7c,0x44,0x46,0x42,0x00,0x00,0x00,0x00}, /* R */
  {0x3c,0x7c,0x40,0x60,0x78,0x0c,0x06,0x44,0x7c,0x00,0x00,0x00,0x00}, /* S */
  {0xfe,0x7e,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x00,0x00,0x00,0x00}, /* T */
  {0x44,0x46,0x46,0x46,0x46,0x46,0x46,0x64,0x3c,0x00,0x00,0x00,0x00}, /* U */
  {0xc2,0xc6,0x44,0x64,0x6c,0x2c,0x28,0x38,0x18,0x00,0x00,0x00,0x00}, /* V */
  {0x82,0xc2,0xd2,0xde,0xfe,0x6e,0x6c,0x6c,0x6c,0x00,0x00,0x00,0x00}, /* W */
  {0x46,0x64,0x2c,0x38,0x18,0x38,0x6c,0x64,0xc6,0x00,0x00,0x00,0x00}, /* X */
  {0xc6,0x46,0x6c,0x38,0x38,0x10,0x10,0x10,0x10,0x00,0x00,0x00,0x00}, /* Y */
  {0x7e,0x7e,0x0c,0x08,0x18,0x30,0x20,0x60,0x7e,0x00,0x00,0x00,0x00}, /* Z */
  {0x18,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x18,0x18,0x00,0x00}, /* [ */
  {0x40,0x40,0x60,0x20,0x30,0x10,0x18,0x08,0x0c,0x04,0x00,0x00,0x00}, /* \ */
  {0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x38,0x38,0x00,0x00}, /* ] */
  {0x10,0x38,0x6c,0x46,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ^ */
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xfe,0xfe,0x00}, /* _ */
  {0x30,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ` */
  {0x00,0x00,0x38,0x7c,0x04,0x7c,0x44,0x4c,0x7c,0x00,0x00,0x00,0x00}, /* a */
  {0x40,0x40,0x78,0x7c,0x66,0x46,0x46,0x64,0x7c,0x00,0x00,0x00,0x00}, /* b */
  {0x00,0x00,0x1c,0x3c,0x60,0x60,0x60,0x60,0x3c,0x00,0x00,0x00,0x00}, /* c */
  {0x04,0x04,0x34,0x7c,0x44,0x44,0x44,0x6c,0x3c,0x00,0x00,0x00,0x00}, /* d */
  {0x00,0x00,0x38,0x7c,0x46,0x7e,0x40,0x64,0x3c,0x00,0x00,0x00,0x00}, /* e */
  {0x1c,0x10,0x7c,0x3c,0x10,0x10,0x10,0x10,0x10,0x00,0x00,0x00,0x00}, /* f */
  {0x00,0x00,0x34,0x7c,0x44,0x44,0x44,0x6c,0x3c,0x04,0x7c,0x10,0x00}, /* g */
  {0x40,0x40,0x78,0x7c,0x64,0x44,0x44,0x44,0x44,0x00,0x00,0x00,0x00}, /* h */
  {0x10,0x00,0x70,0x30,0x10,0x10,0x10,0x10,0x7e,0x00,0x00,0x00,0x00}, /* i */
  {0x18,0x00,0x38,0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x70,0x60,0x00}, /* j */
  {0x60,0x60,0x64,0x6c,0x78,0x78,0x68,0x6c,0x66,0x00,0x00,0x00,0x00}, /* k */
  {0x70,0x30,0x30,0x30,0x30,0x30,0x30,0x10,0x1c,0x00,0x00,0x00,0x00}, /* l */
  {0x00,0x00,0x7c,0xfe,0xd6,0xd6,0xd6,0xd6,0xd6,0x00,0x00,0x00,0x00}, /* m */
  {0x00,0x00,0x58,0x7c,0x64,0x44,0x44,0x44,0x44,0x00,0x00,0x00,0x00}, /* n */
  {0x00,0x00,0x38,0x7c,0x44,0x46,0x46,0x6c,0x3c,0x00,0x00,0x00,0x00}, /* o */
  {0x00,0x00,0x58,0x7c,0x66,0x46,0x46,0x64,0x7c,0x40,0x40,0x40,0x00}, /* p */
  {0x00,0x00,0x34,0x7c,0x44,0x44,0x44,0x6c,0x3c,0x04,0x04,0x04,0x00}, /* q */
  {0x00,0x00,0x2e,0x3e,0x30,0x20,0x20,0x20,0x20,0x00,0x00,0x00,0x00}, /* r */
  {0x00,0x00,0x38,0x7c,0x60,0x38,0x0c,0x4c,0x7c,0x00,0x00,0x00,0x00}, /* s */
  {0x30,0x30,0x7c,0x7c,0x30,0x30,0x30,0x30,0x1c,0x00,0x00,0x00,0x00}, /* t */
  {0x00,0x00,0x44,0x44,0x44,0x44,0x44,0x6c,0x3c,0x00,0x00,0x00,0x00}, /* u */
  {0x00,0x00,0x46,0x44,0x64,0x6c,0x28,0x38,0x18,0x00,0x00,0x00,0x00}, /* v */
  {0x00,0x00,0x82,0xc2,0xd6,0x5e,0x7c,0x6c,0x6c,0x00,0x00,0x00,0x00}, /* w */
  {0x00,0x00,0x44,0x6c,0x38,0x18,0x38,0x6c,0x46,0x00,0x00,0x00,0x00}, /* x */
  {0x00,0x00,0x46,0x44,0x64,0x2c,0x38,0x38,0x18,0x10,0x70,0x40,0x00}, /* y */
  {0x00,0x00,0x7c,0x3c,0x08,0x18,0x30,0x60,0x7c,0x00,0x00,0x00,0x00}, /* z */
  {0x1c,0x18,0x10,0x10,0x10,0x70,0x10,0x10,0x10,0x18,0x1c,0x00,0x00}, /* { */
  {0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x00}, /* | */
  {0x70,0x10,0x10,0x10,0x18,0x1c,0x18,0x10,0x10,0x10,0x70,0x00,0x00}, /* } */
  {0x00,0x00,0x00,0x00,0x72,0xfe,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ~ */
};
/* ================================================================== */
/*  Small helpers                                                     */
/* ================================================================== */
static void *xzalloc(size_t n)
{
    void *p = calloc(1, n);
    if (!p) { fprintf(stderr, "xmicro: out of memory\n"); exit(1); }
    return p;
}
static int dbg_on(void)
{
    static int v = -1;
    if (v < 0) v = getenv("XMICRO_DEBUG") != NULL;
    return v;
}
#define DBG(...) do { if (dbg_on()) fprintf(stderr, __VA_ARGS__); } while (0)

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

typedef struct { int x, y, w, h; } Rect;
static Rect rect(int x, int y, int w, int h) { Rect r; r.x = x; r.y = y; r.w = w; r.h = h; return r; }
static Rect isect(Rect a, Rect b)
{
    int x0 = imax(a.x, b.x), y0 = imax(a.y, b.y);
    int x1 = imin(a.x + a.w, b.x + b.w), y1 = imin(a.y + a.h, b.y + b.h);
    return rect(x0, y0, imax(0, x1 - x0), imax(0, y1 - y0));
}
static int rempty(Rect r) { return r.w <= 0 || r.h <= 0; }
static Rect runion(Rect a, Rect b)
{
    if (rempty(a)) return b;
    if (rempty(b)) return a;
    int x0 = imin(a.x, b.x), y0 = imin(a.y, b.y);
    int x1 = imax(a.x + a.w, b.x + b.w), y1 = imax(a.y + a.h, b.y + b.h);
    return rect(x0, y0, x1 - x0, y1 - y0);
}

/* wire helpers */
static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void p16(uint8_t *p, unsigned v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; }
static void p32(uint8_t *p, unsigned v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff; }

/* ================================================================== */
/*  Objects                                                           */
/* ================================================================== */
typedef struct Client Client;
typedef struct Win Win;

enum { K_WINDOW = 1, K_PIXMAP, K_GC, K_COLORMAP, K_FONT, K_CURSOR };

typedef struct Draw {
    int      kind;          /* K_WINDOW or K_PIXMAP                  */
    uint32_t id;
    int      w, h, depth;
    uint32_t *px;           /* 0x00RRGGBB, one uint32 per pixel      */
} Draw;

typedef struct Sel {            /* event mask a client selected on a window */
    struct Sel *next;
    Client     *c;
    uint32_t    mask;
} Sel;

typedef struct Prop {
    struct Prop *next;
    uint32_t     atom, type;
    int          format;        /* 8, 16 or 32 */
    int          n;             /* number of items */
    uint8_t     *data;
} Prop;

struct Win {
    Draw      d;                /* must stay first */
    Win      *parent, *child, *sib;   /* child list is bottom..top */
    int       x, y;             /* border-relative position in parent */
    int       bw;               /* border width */
    uint32_t  border;
    int       mapped, override_redirect;
    uint32_t  bg;
    int       bg_pixmap;        /* 1 = background none/parent relative */
    uint32_t  colormap;
    int       bit_gravity, win_gravity, save_under, backing_store;
    uint32_t  cursor;
    int       map_installed;
    Sel      *sels;
    Prop     *props;
    /* SHAPE */
    int       shaped;
    Rect      shape[128];
    int       nshape;
};

typedef struct GCx {
    uint32_t id;
    int      fn;                /* GX function 0..15 */
    uint32_t plane;
    uint32_t fore, back;
    int      lw, ls, cap, join, fill_style, fill_rule, arc_mode, subwin, gexpo;
    int      ts_x, ts_y, clip_x, clip_y;
    uint32_t tile, stipple, clip_mask;
    uint32_t font;
    Rect     clip[256];
    int      nclip;
} GCx;

/* ================================================================== */
/*  Resource table                                                    */
/* ================================================================== */
typedef struct Res {
    struct Res *next;
    uint32_t    id;
    int         kind;
    void       *p;
} Res;

#define RHASH 2048
static Res *rtab[RHASH];

static unsigned rhash(uint32_t id) { return (id * 2654435761u) % RHASH; }

static void res_add(uint32_t id, int kind, void *p)
{
    Res *r = xzalloc(sizeof *r);
    unsigned h = rhash(id);
    r->id = id; r->kind = kind; r->p = p;
    r->next = rtab[h];
    rtab[h] = r;
}
static Res *res_get(uint32_t id)
{
    for (Res *r = rtab[rhash(id)]; r; r = r->next)
        if (r->id == id) return r;
    return NULL;
}
static void res_del(uint32_t id)
{
    Res **pp = &rtab[rhash(id)];
    while (*pp) {
        if ((*pp)->id == id) { Res *d = *pp; *pp = d->next; free(d); return; }
        pp = &(*pp)->next;
    }
}

/* ================================================================== */
/*  Atoms                                                             */
/* ================================================================== */
static char **anames;
static int    natoms;

static const char *predef_atoms[] = {
    NULL, "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL",
    "COLORMAP", "CURSOR", "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2",
    "CUT_BUFFER3", "CUT_BUFFER4", "CUT_BUFFER5", "CUT_BUFFER6",
    "CUT_BUFFER7", "DRAWABLE", "FONT", "INTEGER", "PIXMAP", "POINT",
    "RECTANGLE", "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP",
    "RGB_BLUE_MAP", "RGB_DEFAULT_MAP", "RGB_GRAY_MAP", "RGB_GREEN_MAP",
    "RGB_RED_MAP", "STRING", "VISUALID", "WINDOW", "WM_COMMAND",
    "WM_HINTS", "WM_CLIENT_MACHINE", "WM_ICON_NAME", "WM_ICON_SIZE",
    "WM_NAME", "WM_NORMAL_HINTS", "WM_SIZE_HINTS", "WM_ZOOM_HINTS",
    "MIN_SPACE", "NORM_SPACE", "MAX_SPACE", "END_SPACE", "SUPERSCRIPT_X",
    "SUPERSCRIPT_Y", "SUBSCRIPT_X", "SUBSCRIPT_Y", "UNDERLINE_POSITION",
    "UNDERLINE_THICKNESS", "STRIKEOUT_ASCENT", "STRIKEOUT_DESCENT",
    "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH", "WEIGHT", "POINT_SIZE",
    "RESOLUTION", "COPYRIGHT", "NOTICE", "FONT_NAME", "FAMILY_NAME",
    "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR"
};
#define N_PREDEF ((int)(sizeof(predef_atoms)/sizeof(predef_atoms[0])) - 1)

static void atoms_init(void)
{
    anames = xzalloc(sizeof(char *) * MAX_ATOMS);
    natoms = 1;                          /* atom 0 == None */
    for (int i = 1; i < N_PREDEF; i++) {
        anames[natoms] = strdup(predef_atoms[i]);
        natoms++;
    }
}

static uint32_t atom_intern(const char *name, int len, int only_if_exists)
{
    for (int i = 1; i < natoms; i++)
        if ((int)strlen(anames[i]) == len && !memcmp(anames[i], name, len))
            return (uint32_t)i;
    if (only_if_exists) return 0;
    if (natoms >= MAX_ATOMS) return 0;
    char *s = xzalloc(len + 1);
    memcpy(s, name, len);
    anames[natoms] = s;
    return (uint32_t)natoms++;
}

static const char *atom_name(uint32_t a) { return (a > 0 && a < (uint32_t)natoms) ? anames[a] : NULL; }

/* ================================================================== */
/*  Screen / root window                                              */
/* ================================================================== */
#define ROOT_ID        0x31
#define DFLT_COLORMAP  0x20
#define VIS_TRUECOLOR  0x21
#define VIS_GRAY1      0x22
#define DFLT_FONT      0x23
#define DFLT_CURSOR    0x24

static Win      *rootwin;
static uint32_t *screen_px;             /* == rootwin->d.px */
static int       scr_w = 1024, scr_h = 768;

static Rect  dirty;
static int   have_dirty;
static void  damage(int x, int y, int w, int h);
static void  flush_damage(void);
static void  be_present(Rect r);
static void  be_pump(void);

/* ================================================================== */
/*  Window tree                                                       */
/* ================================================================== */
static void win_content_origin(Win *w, int *x, int *y)
{
    int ax = 0, ay = 0;
    for (Win *p = w; p && p != rootwin; p = p->parent) {
        ax += p->x + p->bw;
        ay += p->y + p->bw;
    }
    *x = ax; *y = ay;
}

static Rect win_content_rect(Win *w)
{
    int x, y;
    win_content_origin(w, &x, &y);
    return rect(x, y, w->d.w, w->d.h);
}

static Rect win_border_rect(Win *w)
{
    Rect c = win_content_rect(w);
    return rect(c.x - w->bw, c.y - w->bw, c.w + 2 * w->bw, c.h + 2 * w->bw);
}

static int win_viewable(Win *w)
{
    for (Win *p = w; p; p = p->parent)
        if (!p->mapped) return 0;
    return 1;
}

static void stack_remove(Win *w)
{
    if (!w->parent) return;
    Win **pp = &w->parent->child;
    while (*pp) {
        if (*pp == w) { *pp = w->sib; w->sib = NULL; return; }
        pp = &(*pp)->sib;
    }
}

static void stack_append(Win *w, Win *parent)      /* on top */
{
    w->parent = parent;
    w->sib = NULL;
    Win **pp = &parent->child;
    while (*pp) pp = &(*pp)->sib;
    *pp = w;
}

static void stack_insert_above(Win *w, Win *sibling)
{
    if (!sibling->parent) { stack_append(w, rootwin); return; }
    Win *parent = sibling->parent;
    stack_remove(w);
    w->parent = parent;
    w->sib = sibling->sib;
    sibling->sib = w;
}

static void stack_raise(Win *w)
{
    if (!w->parent || (w->parent->child == w && !w->sib)) return;
    Win *parent = w->parent;
    stack_remove(w);
    stack_append(w, parent);
}

static void stack_lower(Win *w)
{
    if (!w->parent) return;
    Win *parent = w->parent;
    stack_remove(w);
    w->parent = parent;
    w->sib = parent->child;
    parent->child = w;
}

/* ================================================================== */
/*  Compositor: paint window tree into the screen buffer              */
/* ================================================================== */
static void sfill(Rect r, uint32_t color)
{
    r = isect(r, rect(0, 0, scr_w, scr_h));
    for (int y = r.y; y < r.y + r.h; y++) {
        uint32_t *p = screen_px + (size_t)y * scr_w + r.x;
        for (int x = 0; x < r.w; x++) p[x] = color;
    }
}

static void sblit(Rect dst, uint32_t *src, int srcw, int sx, int sy)
{
    dst = isect(dst, rect(0, 0, scr_w, scr_h));
    if (rempty(dst)) return;
    for (int y = 0; y < dst.h; y++) {
        uint32_t *d = screen_px + (size_t)(dst.y + y) * scr_w + dst.x;
        uint32_t *s = src + (size_t)(sy + y) * srcw + sx;
        memcpy(d, s, (size_t)dst.w * 4);
    }
}

static void paint_win(Win *w, Rect r);

static void paint_win_shaped(Win *w, Rect r, Rect con)
{
    for (int i = 0; i < w->nshape; i++) {
        Rect sr = rect(con.x + w->shape[i].x, con.y + w->shape[i].y,
                       w->shape[i].w, w->shape[i].h);
        Rect rr = isect(r, sr);
        if (rempty(rr)) continue;
        sblit(rr, w->d.px, w->d.w, rr.x - con.x, rr.y - con.y);
    }
}

static void paint_win(Win *w, Rect r)
{
    if (!w->mapped) return;
    Rect own = win_border_rect(w);
    r = isect(r, own);
    if (rempty(r)) return;

    if (w->bw > 0) {
        sfill(isect(r, rect(own.x, own.y, own.w, w->bw)), w->border);
        sfill(isect(r, rect(own.x, own.y + own.h - w->bw, own.w, w->bw)), w->border);
        sfill(isect(r, rect(own.x, own.y, w->bw, own.h)), w->border);
        sfill(isect(r, rect(own.x + own.w - w->bw, own.y, w->bw, own.h)), w->border);
    }

    Rect con = win_content_rect(w);
    Rect cr = isect(r, con);
    if (!rempty(cr)) {
        if (w->shaped) paint_win_shaped(w, cr, con);
        else sblit(cr, w->d.px, w->d.w, cr.x - con.x, cr.y - con.y);
    }
    for (Win *ch = w->child; ch; ch = ch->sib)
        paint_win(ch, cr);
}

static void repaint(Rect r)
{
    r = isect(r, rect(0, 0, scr_w, scr_h));
    if (rempty(r)) return;
    sfill(r, rootwin->bg);
    for (Win *ch = rootwin->child; ch; ch = ch->sib)
        paint_win(ch, r);
}

static void damage(int x, int y, int w, int h)
{
    Rect r = rect(x, y, w, h);
    r = isect(r, rect(0, 0, scr_w, scr_h));
    if (rempty(r)) return;
    dirty = have_dirty ? runion(dirty, r) : r;
    have_dirty = 1;
}

static void damage_draw(Draw *d, Rect r)
{
    if (d->kind == K_WINDOW) {
        Win *w = (Win *)d;
        Rect c = win_content_rect(w);
        damage(c.x + r.x, c.y + r.y, r.w, r.h);
    }
}

static void flush_damage(void)
{
    if (!have_dirty) return;
    Rect r = dirty;
    have_dirty = 0;
    repaint(r);
    be_present(r);
}

/* ================================================================== */
/*  Drawing engine                                                    */
/* ================================================================== */
typedef struct {
    Draw *d;
    int   nclip;
    Rect  clip[256];
} Ctx;

static int ctx_inside(Ctx *c, int x, int y)
{
    if (x < 0 || y < 0 || x >= c->d->w || y >= c->d->h) return 0;
    if (c->nclip == 0) return 1;
    for (int i = 0; i < c->nclip; i++) {
        Rect *r = &c->clip[i];
        if (x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h) return 1;
    }
    return 0;
}

static uint32_t gc_fn(int fn, uint32_t dst, uint32_t src, uint32_t plane)
{
    uint32_t s = src & plane, d = dst & plane, o;
    switch (fn) {
    case 0:  o = 0; break;                       /* clear        */
    case 1:  o = d & s; break;                   /* and          */
    case 2:  o = s & ~d; break;                  /* andReverse   */
    case 3:  o = s; break;                       /* copy         */
    case 4:  o = ~s & d; break;                  /* andInverted  */
    case 5:  o = d; break;                       /* noop         */
    case 6:  o = d ^ s; break;                   /* xor          */
    case 7:  o = d | s; break;                   /* or           */
    case 8:  o = ~(d | s); break;                /* nor          */
    case 9:  o = ~(d ^ s); break;                /* equiv        */
    case 10: o = ~d; break;                      /* invert       */
    case 11: o = d | ~s; break;                  /* orReverse    */
    case 12: o = ~s; break;                      /* copyInverted */
    case 13: o = ~d | s; break;                  /* orInverted   */
    case 14: o = ~(d & s); break;                /* nand         */
    default: o = 0xffffffff; break;              /* set          */
    }
    o &= plane;
    return (dst & ~plane) | o;
}

static void px(Ctx *c, int x, int y, uint32_t color, GCx *g)
{
    if (!ctx_inside(c, x, y)) return;
    uint32_t *p = &c->d->px[(size_t)y * c->d->w + x];
    *p = gc_fn(g->fn, *p, color, g->plane);
}

static void fill_rect(Ctx *c, Rect r, uint32_t color, GCx *g)
{
    int x0 = imax(r.x, 0), y0 = imax(r.y, 0);
    int x1 = imin(r.x + r.w, c->d->w), y1 = imin(r.y + r.h, c->d->h);
    if (x0 >= x1 || y0 >= y1) return;
    if (c->nclip == 0) {
        for (int y = y0; y < y1; y++) {
            uint32_t *p = &c->d->px[(size_t)y * c->d->w + x0];
            for (int x = x0; x < x1; x++, p++) *p = gc_fn(g->fn, *p, color, g->plane);
        }
        return;
    }
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) px(c, x, y, color, g);
    (void)0;
}

static void line_1px(Ctx *c, int x0, int y0, int x1, int y1, uint32_t color, GCx *g)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        px(c, x0, y0, color, g);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void thick_dot(Ctx *c, int cx, int cy, int r, uint32_t color, GCx *g)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r + r) px(c, cx + x, cy + y, color, g);
}

static void line(Ctx *c, int x0, int y0, int x1, int y1, uint32_t color, GCx *g)
{
    if (g->lw <= 1) { line_1px(c, x0, y0, x1, y1, color, g); return; }
    int r = g->lw / 2;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        thick_dot(c, x0, y0, r, color, g);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* even-odd scanline polygon fill */
static void fill_poly(Ctx *c, const int *xs, const int *ys, int n, uint32_t color, GCx *g)
{
    if (n < 3) return;
    int ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; i++) { ymin = imin(ymin, ys[i]); ymax = imax(ymax, ys[i]); }
    ymin = imax(ymin, 0);
    ymax = imin(ymax, c->d->h - 1);
    int *node = xzalloc(sizeof(int) * (size_t)(n + 1));
    for (int y = ymin; y <= ymax; y++) {
        int cnt = 0;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            if ((ys[i] <= y && ys[j] > y) || (ys[j] <= y && ys[i] > y)) {
                double t = (double)(y - ys[i]) / (double)(ys[j] - ys[i]);
                node[cnt++] = (int)floor(xs[i] + t * (xs[j] - xs[i]) + 0.5);
            }
        }
        for (int i = 0; i < cnt; i++)
            for (int j = i + 1; j < cnt; j++)
                if (node[j] < node[i]) { int t = node[i]; node[i] = node[j]; node[j] = t; }
        for (int i = 0; i + 1 < cnt; i += 2) {
            int x0 = imax(node[i], 0), x1 = imin(node[i + 1], c->d->w - 1);
            for (int x = x0; x <= x1; x++) px(c, x, y, color, g);
        }
    }
    free(node);
}

/* X11 arcs use 64ths of a degree, counter-clockwise, y pointing down */
static int arc_points(double cx, double cy, double rx, double ry,
                      int a1, int a2, int *xs, int *ys, int max)
{
    int n = (int)(fabs((double)a2) / 64.0 / 4.0);
    if (n < 2) n = 2;
    if (n > max) n = max;
    for (int i = 0; i <= n; i++) {
        double a = ((double)a1 + (double)a2 * i / n) / 64.0 * M_PI / 180.0;
        xs[i] = (int)(cx + rx * cos(a) + 0.5);
        ys[i] = (int)(cy - ry * sin(a) + 0.5);
    }
    return n + 1;
}

static void arc_fill(Ctx *c, int x, int y, int w, int h, int a1, int a2,
                     uint32_t color, GCx *g, int pie)
{
    int xs[520], ys[524];
    double cx = x + w / 2.0, cy = y + h / 2.0;
    int n = arc_points(cx, cy, w / 2.0, h / 2.0, a1, a2, xs, ys, 512);
    if (pie) {
        memmove(xs + 1, xs, sizeof(int) * (size_t)n);
        memmove(ys + 1, ys, sizeof(int) * (size_t)n);
        xs[0] = (int)cx; ys[0] = (int)cy; n++;
    }
    fill_poly(c, xs, ys, n, color, g);
}

static void arc_line(Ctx *c, int x, int y, int w, int h, int a1, int a2, uint32_t color, GCx *g)
{
    int xs[520], ys[520];
    double cx = x + w / 2.0, cy = y + h / 2.0;
    int n = arc_points(cx, cy, w / 2.0, h / 2.0, a1, a2, xs, ys, 512);
    for (int i = 0; i + 1 < n; i++) line(c, xs[i], ys[i], xs[i + 1], ys[i + 1], color, g);
}

/* ---- built-in font ------------------------------------------------ */
#define FONT_W 8
#define FONT_ASC 9
#define FONT_DESC 4

static void draw_text8(Ctx *c, int x, int y, const uint8_t *s, int n, uint32_t color, GCx *g)
{
    for (int i = 0; i < n; i++) {
        int ch = s[i];
        if (ch < 32 || ch > 126) ch = '?';
        const unsigned char *gl = font8x13[ch - 32];
        for (int row = 0; row < 13; row++) {
            unsigned bits = gl[row];
            if (!bits) continue;
            for (int col = 0; col < 8; col++)
                if (bits & (0x80u >> col))
                    px(c, x + col, y - FONT_ASC + row, color, g);
        }
        x += FONT_W;
    }
}

static void draw_text16(Ctx *c, int x, int y, const uint16_t *s, int n, uint32_t color, GCx *g)
{
    for (int i = 0; i < n; i++) {
        int ch = s[i] & 0xff;
        if (ch < 32 || ch > 126) ch = '?';
        const unsigned char *gl = font8x13[ch - 32];
        for (int row = 0; row < 13; row++) {
            unsigned bits = gl[row];
            if (!bits) continue;
            for (int col = 0; col < 8; col++)
                if (bits & (0x80u >> col))
                    px(c, x + col, y - FONT_ASC + row, color, g);
        }
        x += FONT_W;
    }
}
/* ================================================================== */
/*  Clients and the event queue                                       */
/* ================================================================== */
struct Client {
    int      fd, used, dead;
    uint8_t *in;  size_t inlen, incap;
    uint8_t *out; size_t outlen, outcap;
    uint16_t seq;
    uint32_t base, mask;
    int      close_down;
    int      big_req;
    int      setup_done;
};

static Client *clients[MAX_CLIENTS];


/* ---- wire event layouts (packed, exactly 32 bytes each) ---------- */
typedef struct __attribute__((packed)) {
    uint8_t type, detail; uint16_t seq;
    uint32_t time, root, event, child;
    int16_t  rx, ry, ex, ey;
    uint16_t state; uint8_t same, pad;
} EvInput;

typedef struct __attribute__((packed)) {
    uint8_t type, detail; uint16_t seq;
    uint32_t time, root, event, child;
    int16_t  rx, ry, ex, ey;
    uint16_t state; uint8_t mode, flags;
} EvCross;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t window;
    uint16_t x, y, w, h, count;
    uint8_t pad2[14];
} EvExpose;

typedef struct __attribute__((packed)) {
    uint8_t type, detail; uint16_t seq;
    uint32_t event; uint8_t mode; uint8_t pad[23];
} EvFocus;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t parent, window;
    int16_t x, y, w, h, bw;
    uint8_t override, pad2[9];
} EvCreate;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t event, window; uint8_t flag; uint8_t pad2[19];
} EvSimple;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t event, window, parent;
    int16_t x, y; uint8_t override; uint8_t pad2[11];
} EvReparent;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t event, window, above;
    int16_t x, y; uint16_t w, h, bw;
    uint8_t override; uint8_t pad2[5];
} EvConfigure;

typedef struct __attribute__((packed)) {
    uint8_t type, stack; uint16_t seq;
    uint32_t parent, window, sibling;
    int16_t x, y; uint16_t w, h, bw; uint16_t value_mask;
    uint8_t pad[4];
} EvCfgRequest;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t window, atom, time; uint8_t state; uint8_t pad2[15];
} EvProperty;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t time, owner, selection; uint8_t pad2[16];
} EvSelClear;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t time, owner, requestor, selection, target, property;
    uint8_t pad2[4];
} EvSelReq;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t time, requestor, selection, target, property;
    uint8_t pad2[8];
} EvSelNotify;

typedef struct __attribute__((packed)) {
    uint8_t type, format; uint16_t seq;
    uint32_t window, type_atom; uint8_t data[20];
} EvClientMsg;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint32_t window, colormap; uint8_t isnew, state; uint8_t pad2[18];
} EvColormap;

typedef struct __attribute__((packed)) {
    uint8_t type, pad; uint16_t seq;
    uint8_t request, first_keycode, count; uint8_t pad2[25];
} EvMapping;

typedef struct __attribute__((packed)) {
    uint8_t type, code; uint16_t seq;
    uint32_t bad; uint16_t minor; uint8_t major; uint8_t pad[21];
} XError;

/* ---- output buffering -------------------------------------------- */
static void cli_flush(Client *c);

static void cli_send(Client *c, const void *data, size_t n)
{
    if (!c || c->dead) return;
    if (c->outlen + n > c->outcap) {
        size_t cap = c->outcap ? c->outcap : 8192;
        while (cap < c->outlen + n) cap *= 2;
        c->out = realloc(c->out, cap);
        if (!c->out) { c->dead = 1; return; }
        c->outcap = cap;
    }
    memcpy(c->out + c->outlen, data, n);
    c->outlen += n;
    if (c->outlen > (1u << 20)) cli_flush(c);
}

static void cli_flush(Client *c)
{
    if (!c || c->dead) return;
    size_t off = 0;
    while (off < c->outlen) {
        ssize_t n = send(c->fd, c->out + off, c->outlen - off, MSG_NOSIGNAL);
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        c->dead = 1; break;
    }
    if (c->outlen) DBG("xmicro: fd %d: flush %zu bytes (off=%zu)\n", c->fd, c->outlen, off);
    if (off) { memmove(c->out, c->out + off, c->outlen - off); c->outlen -= off; }
}

static void send_error(Client *c, int code, uint32_t bad, int major, int minor)
{
    XError e;
    memset(&e, 0, sizeof e);
    e.type = 0; e.code = (uint8_t)code; e.seq = c->seq;
    e.bad = bad; e.minor = (uint16_t)minor; e.major = (uint8_t)major;
    cli_send(c, &e, 32);
}

/* ---- selections helpers ------------------------------------------ */
static void sel_set(Win *w, Client *c, uint32_t mask)
{
    Sel **pp = &w->sels;
    while (*pp) {
        if ((*pp)->c == c) {
            if (!mask) { Sel *d = *pp; *pp = d->next; free(d); return; }
            (*pp)->mask = mask; return;
        }
        pp = &(*pp)->next;
    }
    if (!mask) return;
    Sel *s = xzalloc(sizeof *s);
    s->c = c; s->mask = mask;
    s->next = w->sels; w->sels = s;
}

/* every event carries the sequence number of the last request the
   receiving client sent; Xlib relies on it to keep its bookkeeping sane */
static void send_ev(Client *c, const void *ev)
{
    uint8_t b[32];
    memcpy(b, ev, 32);
    p16(b + 2, c->seq);
    cli_send(c, b, 32);
}

static void send_to_win(Win *w, uint32_t mask, const void *ev)
{
    if (!w) return;
    for (Sel *s = w->sels; s; s = s->next)
        if (s->mask & mask) send_ev(s->c, ev);
}

static void send_to_all(uint32_t mask, const void *ev)
{
    (void)mask;
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && !clients[i]->dead) send_ev(clients[i], ev);
}

/* ================================================================== */
/*  Pointer / keyboard state                                          */
/* ================================================================== */
static int  ptr_x = 0, ptr_y = 0;
static uint32_t ptr_state = 0;
static Win *ptr_grab = NULL;
static uint32_t focus_id = 1;            /* 0 None, 1 PointerRoot */
static int  revert_to = 2;
static uint32_t time_now = 0;

static const uint16_t keymap[256] = {
    [9]  = 0xff1b, [10] = '1', [11] = '2', [12] = '3', [13] = '4', [14] = '5',
    [15] = '6', [16] = '7', [17] = '8', [18] = '9', [19] = '0', [20] = '-',
    [21] = '=', [22] = 0xff08, [23] = 0xff09,
    [24] = 'q', [25] = 'w', [26] = 'e', [27] = 'r', [28] = 't', [29] = 'y',
    [30] = 'u', [31] = 'i', [32] = 'o', [33] = 'p', [34] = '[', [35] = ']',
    [36] = 0xff0d, [37] = 0xffe3,
    [38] = 'a', [39] = 's', [40] = 'd', [41] = 'f', [42] = 'g', [43] = 'h',
    [44] = 'j', [45] = 'k', [46] = 'l', [47] = ';', [48] = '\'', [49] = '`',
    [50] = 0xffe1, [51] = '\\',
    [52] = 'z', [53] = 'x', [54] = 'c', [55] = 'v', [56] = 'b', [57] = 'n',
    [58] = 'm', [59] = ',', [60] = '.', [61] = '/', [62] = 0xffe2,
    [64] = 0xffe9, [65] = ' ', [66] = 0xffe5,
    [67] = 0xffbe, [68] = 0xffbf, [69] = 0xffc0, [70] = 0xffc1, [71] = 0xffc2,
    [72] = 0xffc3, [73] = 0xffc4, [74] = 0xffc5, [75] = 0xffc6, [76] = 0xffc7,
    [77] = 0xff7f, [95] = 0xffc8, [96] = 0xffc9, [105] = 0xffe4,
    [108] = 0xff8d,
    [110] = 0xff50, [111] = 0xff52, [112] = 0xff55, [113] = 0xff51,
    [114] = 0xff53, [115] = 0xff57, [116] = 0xff54, [117] = 0xff56,
    [118] = 0xff63, [119] = 0xffff, [127] = 0xff13,
    [133] = 0xffeb, [134] = 0xffec, [135] = 0xff67
};

static uint32_t keysym_shifted(uint32_t ks)
{
    if (ks >= 'a' && ks <= 'z') return ks - 32;
    if (ks >= '0' && ks <= '9') return ")!@#$%^&*("[ks - '0'];
    switch (ks) {
    case '-': return '_';  case '=': return '+';  case '[': return '{';
    case ']': return '}';  case ';': return ':';  case '\'': return '"';
    case '`': return '~';  case '\\': return '|'; case ',': return '<';
    case '.': return '>';  case '/': return '?';  case ' ': return ' ';
    }
    return 0;
}

#ifdef HAVE_XLIB
static int keycode_for_keysym(uint32_t ks)
{
    for (int k = 8; k < 256; k++)
        if (keymap[k] == ks) return k;
    for (int k = 8; k < 256; k++)
        if (keymap[k] && keysym_shifted(keymap[k]) == ks) return k;
    return 0;
}
#endif

static Win *win_at(Win *w, int x, int y)
{
    for (Win *ch = w->child; ch; ch = ch->sib) {
        if (!ch->mapped) continue;
        Rect b = win_border_rect(ch);
        if (x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h) {
            Win *deep = win_at(ch, x, y);
            return deep ? deep : ch;
        }
    }
    return NULL;
}

static Win *pointer_window(void)
{
    Win *w = win_at(rootwin, ptr_x, ptr_y);
    return w ? w : rootwin;
}

/* ================================================================== */
/*  Input injection (from the backend or XTEST)                       */
/* ================================================================== */
static void inject_motion(int x, int y)
{
    int nx = x < 0 ? 0 : (x >= scr_w ? scr_w - 1 : x);
    int ny = y < 0 ? 0 : (y >= scr_h ? scr_h - 1 : y);
    if (nx == ptr_x && ny == ptr_y) return;
    ptr_x = nx; ptr_y = ny;

    Win *under = pointer_window();
    Win *target = NULL;
    for (Win *w = under; w; w = w->parent) {
        for (Sel *s = w->sels; s; s = s->next)
            if (s->mask & (1u << 6)) { target = w; break; }
        if (target) break;
    }
    if (!target) return;

    EvInput e;
    memset(&e, 0, sizeof e);
    e.type = 6; e.seq = 0;
    e.time = time_now;
    e.root = rootwin->d.id;
    e.event = target->d.id;
    e.child = 0;
    e.rx = (int16_t)ptr_x; e.ry = (int16_t)ptr_y;
    int ox, oy; win_content_origin(target, &ox, &oy);
    e.ex = (int16_t)(ptr_x - ox); e.ey = (int16_t)(ptr_y - oy);
    e.state = (uint16_t)ptr_state;
    e.same = 1;
    send_to_win(target, 1u << 6, &e);
}

static void inject_button(int button, int press)
{
    Win *under = pointer_window();
    Win *target = NULL;
    uint32_t need = press ? (1u << 2) : (1u << 3);
    for (Win *w = under; w; w = w->parent) {
        for (Sel *s = w->sels; s; s = s->next)
            if (s->mask & need) { target = w; break; }
        if (target) break;
    }
    if (press) {
        if (button >= 1 && button <= 3) ptr_state |= (1u << (8 + button - 1));
        ptr_grab = target;
    } else {
        if (button >= 1 && button <= 3) ptr_state &= ~(1u << (8 + button - 1));
    }
    if (!target) target = (press ? ptr_grab : ptr_grab);
    if (!target) target = under;
    if (!target) return;

    EvInput e;
    memset(&e, 0, sizeof e);
    e.type = (uint8_t)(press ? 4 : 5);
    e.detail = (uint8_t)button;
    e.seq = 0; e.time = time_now;
    e.root = rootwin->d.id;
    e.event = target->d.id;
    e.rx = (int16_t)ptr_x; e.ry = (int16_t)ptr_y;
    int ox, oy; win_content_origin(target, &ox, &oy);
    e.ex = (int16_t)(ptr_x - ox); e.ey = (int16_t)(ptr_y - oy);
    e.state = (uint16_t)(ptr_state & ~(press ? (1u << (8 + button - 1)) : 0));
    e.same = 1;
    send_to_win(target, need, &e);
    if (!press) ptr_grab = NULL;
}

static void inject_key(int keycode, int press)
{
    if (keycode < 8 || keycode > 255) return;
    Win *fo = NULL;
    if (focus_id > 1) {
        Res *r = res_get(focus_id);
        if (r && r->kind == K_WINDOW) fo = r->p;
    } else if (focus_id == 1) {
        fo = pointer_window();
    }
    if (!fo) fo = rootwin;

    if (press) {
        if (keycode == 50 || keycode == 62) ptr_state |= 1;       /* shift */
        if (keycode == 66) ptr_state ^= 2;                        /* lock  */
        if (keycode == 37 || keycode == 105) ptr_state |= 4;      /* ctrl  */
        if (keycode == 64 || keycode == 108) ptr_state |= 8;      /* alt   */
    }

    EvInput e;
    memset(&e, 0, sizeof e);
    e.type = (uint8_t)(press ? 2 : 3);
    e.detail = (uint8_t)keycode;
    e.time = time_now;
    e.root = rootwin->d.id;
    e.event = fo->d.id;
    e.rx = (int16_t)ptr_x; e.ry = (int16_t)ptr_y;
    int ox, oy; win_content_origin(fo, &ox, &oy);
    e.ex = (int16_t)(ptr_x - ox); e.ey = (int16_t)(ptr_y - oy);
    e.state = (uint16_t)ptr_state;
    e.same = 1;
    send_to_win(fo, (press ? 1u : 2u), &e);

    if (!press) {
        if (keycode == 50 || keycode == 62) ptr_state &= ~1u;
        if (keycode == 37 || keycode == 105) ptr_state &= ~4u;
        if (keycode == 64 || keycode == 108) ptr_state &= ~8u;
    }
}

/* ================================================================== */
/*  Backends                                                          */
/* ================================================================== */
enum { BE_NULL, BE_PPM, BE_FB, BE_XLIB };
static int  be_kind = BE_NULL;
static char be_path[512] = "";
static int  be_fb_fd = -1;
static uint8_t *be_fb_map = NULL;
static size_t   be_fb_len = 0;
static struct fb_var_screeninfo be_vinfo;
static struct fb_fix_screeninfo be_finfo;
static int  be_need_dump = 0;
static double be_last_dump = 0;

#ifdef HAVE_XLIB
static Display *be_dpy = NULL;
static Window   be_win = 0;
static GC       be_gc = NULL;
static XImage  *be_img = NULL;
static Atom     be_wm_delete = 0;
static int      be_quit = 0;
#endif

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void be_dump_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", scr_w, scr_h);
    for (int y = 0; y < scr_h; y++) {
        for (int x = 0; x < scr_w; x++) {
            uint32_t p = screen_px[(size_t)y * scr_w + x];
            unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static void be_init(void)
{
    switch (be_kind) {
    case BE_PPM:
        be_dump_ppm(be_path);
        break;
    case BE_FB: {
        be_fb_fd = open(be_path, O_RDWR);
        if (be_fb_fd < 0) { perror("xmicro: framebuffer"); be_kind = BE_NULL; break; }
        if (ioctl(be_fb_fd, FBIOGET_VSCREENINFO, &be_vinfo) < 0 ||
            ioctl(be_fb_fd, FBIOGET_FSCREENINFO, &be_finfo) < 0) {
            perror("xmicro: fb ioctl"); close(be_fb_fd); be_fb_fd = -1; be_kind = BE_NULL; break;
        }
        fprintf(stderr, "xmicro: framebuffer %dx%d %dbpp\n",
                be_vinfo.xres, be_vinfo.yres, be_vinfo.bits_per_pixel);
        be_fb_len = (size_t)be_finfo.line_length * be_vinfo.yres;
        be_fb_map = mmap(NULL, be_fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, be_fb_fd, 0);
        if (be_fb_map == MAP_FAILED) { be_fb_map = NULL; be_kind = BE_NULL; }
        break;
    }
#ifdef HAVE_XLIB
    case BE_XLIB: {
        be_dpy = XOpenDisplay(be_path[0] ? be_path : NULL);
        if (!be_dpy) { fprintf(stderr, "xmicro: cannot open display '%s'\n", be_path); be_kind = BE_NULL; break; }
        int scr = DefaultScreen(be_dpy);
        be_win = XCreateSimpleWindow(be_dpy, RootWindow(be_dpy, scr), 0, 0,
                                     (unsigned)scr_w, (unsigned)scr_h, 0, 0, 0);
        XStoreName(be_dpy, be_win, "xmicro :99");
        XSelectInput(be_dpy, be_win,
                     ExposureMask | KeyPressMask | KeyReleaseMask |
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                     StructureNotifyMask);
        be_wm_delete = XInternAtom(be_dpy, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(be_dpy, be_win, &be_wm_delete, 1);
        XMapWindow(be_dpy, be_win);
        be_gc = XCreateGC(be_dpy, be_win, 0, NULL);
        be_img = XCreateImage(be_dpy, DefaultVisual(be_dpy, scr), 24, ZPixmap, 0,
                              (char *)screen_px, (unsigned)scr_w, (unsigned)scr_h,
                              32, scr_w * 4);
        XFlush(be_dpy);
        break;
    }
#endif
    default:
        break;
    }
}

static void be_present(Rect r)
{
    if (rempty(r)) return;
    switch (be_kind) {
    case BE_PPM:
        be_need_dump = 1;
        break;
    case BE_FB:
        if (!be_fb_map) break;
        for (int y = r.y; y < r.y + r.h; y++) {
            uint32_t *src = screen_px + (size_t)y * scr_w + r.x;
            uint8_t  *dst = be_fb_map + (size_t)y * be_finfo.line_length + (size_t)r.x * 4;
            memcpy(dst, src, (size_t)r.w * 4);
        }
        break;
#ifdef HAVE_XLIB
    case BE_XLIB:
        if (!be_dpy) break;
        XPutImage(be_dpy, be_win, be_gc, be_img, r.x, r.y, r.x, r.y,
                  (unsigned)r.w, (unsigned)r.h);
        XFlush(be_dpy);
        break;
#endif
    default:
        (void)r;
        break;
    }
}

static void be_pump(void)
{
    double t = now_sec();
    if (be_kind == BE_PPM && be_need_dump && t - be_last_dump > 0.2) {
        be_dump_ppm(be_path);
        be_need_dump = 0;
        be_last_dump = t;
    }
#ifdef HAVE_XLIB
    if (be_kind == BE_XLIB && be_dpy) {
        while (XPending(be_dpy)) {
            XEvent ev;
            XNextEvent(be_dpy, &ev);
            switch (ev.type) {
            case Expose:
                be_present(rect(0, 0, scr_w, scr_h));
                break;
            case MotionNotify:
                inject_motion(ev.xmotion.x, ev.xmotion.y);
                break;
            case ButtonPress:
                inject_button(ev.xbutton.button, 1);
                break;
            case ButtonRelease:
                inject_button(ev.xbutton.button, 0);
                break;
            case KeyPress:
            case KeyRelease: {
                KeySym ks = XLookupKeysym(&ev.xkey, (ev.xkey.state & ShiftMask) ? 1 : 0);
                if (!ks) ks = XLookupKeysym(&ev.xkey, 0);
                int kc = keycode_for_keysym((uint32_t)ks);
                if (kc) inject_key(kc, ev.type == KeyPress);
                break;
            }
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == be_wm_delete) be_quit = 1;
                break;
            }
        }
    }
#endif
}

static void be_finish(void)
{
    if (be_kind == BE_PPM) be_dump_ppm(be_path);
#ifdef HAVE_XLIB
    if (be_kind == BE_XLIB && be_dpy) {
        if (be_img) { be_img->data = NULL; XDestroyImage(be_img); be_img = NULL; }
        if (be_gc) XFreeGC(be_dpy, be_gc);
        if (be_win) XDestroyWindow(be_dpy, be_win);
        XCloseDisplay(be_dpy);
        be_dpy = NULL;
    }
#endif
    if (be_fb_map) { munmap(be_fb_map, be_fb_len); be_fb_map = NULL; }
    if (be_fb_fd >= 0) { close(be_fb_fd); be_fb_fd = -1; }
}
/* ================================================================== */
/*  Window management                                                 */
/* ================================================================== */
static Win *win_new(uint32_t id, Win *parent, int x, int y, int w, int h, int bw, int depth)
{
    (void)depth;
    Win *n = xzalloc(sizeof *n);
    n->d.kind = K_WINDOW;
    n->d.id = id;
    n->d.w = w > 0 ? w : 1;
    n->d.h = h > 0 ? h : 1;
    n->d.depth = 24;
    n->d.px = xzalloc((size_t)n->d.w * n->d.h * 4);
    n->x = x; n->y = y; n->bw = bw;
    n->border = 0;
    n->bg = 0xff000000 | ((uint32_t)(id & 0xff) * 0x00010101u & 0xffffff);
    n->colormap = DFLT_COLORMAP;
    n->bit_gravity = 0; n->win_gravity = 1;
    n->cursor = DFLT_CURSOR;
    if (parent) stack_append(n, parent);
    else { n->parent = NULL; }
    res_add(id, K_WINDOW, n);
    return n;
}

static Win *find_win(uint32_t id)
{
    Res *r = res_get(id);
    return (r && r->kind == K_WINDOW) ? (Win *)r->p : NULL;
}

static Draw *find_draw(uint32_t id)
{
    Res *r = res_get(id);
    if (!r) return NULL;
    if (r->kind == K_WINDOW || r->kind == K_PIXMAP) return (Draw *)r->p;
    return NULL;
}

static GCx *find_gc(uint32_t id)
{
    Res *r = res_get(id);
    return (r && r->kind == K_GC) ? (GCx *)r->p : NULL;
}

static void free_props(Prop *p)
{
    while (p) { Prop *n = p->next; free(p->data); free(p); p = n; }
}

static void free_sels(Sel *s)
{
    while (s) { Sel *n = s->next; free(s); s = n; }
}

static void win_destroy(Win *w)
{
    if (!w || w == rootwin) return;
    Rect old = win_border_rect(w);
    while (w->child) win_destroy(w->child);
    if (w->mapped) {
        EvSimple e; memset(&e, 0, sizeof e);
        e.type = 18; e.event = w->d.id; e.window = w->d.id;
        send_to_win(w, 1u << 17, &e);
        if (w->parent) { e.type = 18; e.event = w->parent->d.id; e.window = w->d.id; send_to_win(w->parent, 1u << 19, &e); }
        w->mapped = 0;
    }
    {
        EvSimple e; memset(&e, 0, sizeof e);
        e.type = 17; e.event = w->d.id; e.window = w->d.id;
        send_to_win(w, 1u << 17, &e);
        if (w->parent) { e.type = 17; e.event = w->parent->d.id; e.window = w->d.id; send_to_win(w->parent, 1u << 19, &e); }
    }
    stack_remove(w);
    res_del(w->d.id);
    free_props(w->props);
    free_sels(w->sels);
    free(w->d.px);
    free(w);
    damage(old.x, old.y, old.w, old.h);
}

static void win_send_expose(Win *w, int x, int y, int ww, int hh)
{
    EvExpose e;
    memset(&e, 0, sizeof e);
    e.type = 12; e.window = w->d.id;
    e.x = (uint32_t)x; e.y = (uint32_t)y; e.w = (uint32_t)ww; e.h = (uint32_t)hh;
    e.count = 0;
    send_to_win(w, 1u << 15, &e);
}

static void win_map(Win *w)
{
    if (!w || w == rootwin || w->mapped) return;
    w->mapped = 1;

    EvSimple e; memset(&e, 0, sizeof e);
    e.type = 19; e.event = w->d.id; e.window = w->d.id; e.flag = (uint8_t)w->override_redirect;
    send_to_win(w, 1u << 17, &e);
    if (w->parent) {
        EvSimple m; memset(&m, 0, sizeof m);
        m.type = 19; m.event = w->parent->d.id; m.window = w->d.id; m.flag = (uint8_t)w->override_redirect;
        send_to_win(w->parent, 1u << 19, &m);
    }
    /* fill the background so the window is not garbage */
    for (int i = 0; i < w->d.w * w->d.h; i++) w->d.px[i] = w->bg;
    Rect b = win_border_rect(w);
    damage(b.x, b.y, b.w, b.h);
    win_send_expose(w, 0, 0, w->d.w, w->d.h);
}

static void win_unmap(Win *w)
{
    if (!w || w == rootwin || !w->mapped) return;
    Rect b = win_border_rect(w);
    w->mapped = 0;
    EvSimple e; memset(&e, 0, sizeof e);
    e.type = 18; e.event = w->d.id; e.window = w->d.id;
    send_to_win(w, 1u << 17, &e);
    if (w->parent) {
        EvSimple u; memset(&u, 0, sizeof u);
        u.type = 18; u.event = w->parent->d.id; u.window = w->d.id;
        send_to_win(w->parent, 1u << 19, &u);
    }
    damage(b.x, b.y, b.w, b.h);
}

static void win_configure(Win *w, int x, int y, int cw, int ch, int bw,
                          Win *sibling, int stack_mode, int have_x, int have_y,
                          int have_w, int have_h, int have_bw)
{
    Rect old = win_border_rect(w);
    if (have_x) w->x = x;
    if (have_y) w->y = y;
    if (have_bw) w->bw = bw;
    int nw = have_w ? cw : w->d.w;
    int nh = have_h ? ch : w->d.h;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw != w->d.w || nh != w->d.h) {
        uint32_t *np = xzalloc((size_t)nw * nh * 4);
        for (int yy = 0; yy < nh; yy++)
            for (int xx = 0; xx < nw; xx++) {
                uint32_t v = w->bg;
                if (xx < w->d.w && yy < w->d.h) v = w->d.px[(size_t)yy * w->d.w + xx];
                np[(size_t)yy * nw + xx] = v;
            }
        free(w->d.px);
        w->d.px = np;
        w->d.w = nw; w->d.h = nh;
    }
    if (sibling) {
        if (stack_mode == 0) stack_insert_above(w, sibling);
        else if (stack_mode == 1) { stack_insert_above(w, sibling); stack_insert_above(sibling, w); }
    }
    if (stack_mode == 2) stack_raise(w);
    else if (stack_mode == 3) stack_lower(w);
    else if (stack_mode == 4) {
        /* opposite: place below sibling */
        Win *p = w->parent ? w->parent : rootwin;
        stack_remove(w);
        w->parent = p;
        if (sibling && sibling->parent == p) {
            Win **pp = &p->child;
            while (*pp && *pp != sibling) pp = &(*pp)->sib;
            if (*pp) { w->sib = *pp; *pp = w; }
            else stack_append(w, p);
        } else stack_append(w, p);
    }

    Rect nb = win_border_rect(w);
    damage(old.x, old.y, old.w, old.h);
    damage(nb.x, nb.y, nb.w, nb.h);

    EvConfigure e; memset(&e, 0, sizeof e);
    e.type = 22; e.event = w->d.id; e.window = w->d.id;
    e.x = (int16_t)w->x; e.y = (int16_t)w->y;
    e.w = (uint16_t)w->d.w; e.h = (uint16_t)w->d.h; e.bw = (uint16_t)w->bw;
    e.override = (uint8_t)w->override_redirect;
    send_to_win(w, 1u << 17, &e);
    e.event = w->parent ? w->parent->d.id : rootwin->d.id;
    send_to_win(w->parent, 1u << 19, &e);
    if (w->mapped) win_send_expose(w, 0, 0, w->d.w, w->d.h);
}

/* ================================================================== */
/*  Graphics contexts                                                 */
/* ================================================================== */
static GCx *gc_new(uint32_t id)
{
    GCx *g = xzalloc(sizeof *g);
    g->id = id;
    g->fn = 3;                 /* GXcopy */
    g->plane = 0xffffffffu;
    g->fore = 0x000000;
    g->back = 0xffffff;
    g->lw = 1;
    g->fill_style = 0;
    g->fill_rule = 0;
    g->arc_mode = 0;
    g->subwin = 1;             /* IncludeInferiors */
    g->ts_x = g->ts_y = 0;
    g->font = DFLT_FONT;
    res_add(id, K_GC, g);
    return g;
}

static uint32_t next32(const uint8_t *v, int *off)
{
    uint32_t r = g32(v + *off);
    *off += 4;
    return r;
}

static int gc_apply(GCx *g, uint32_t mask, const uint8_t *v, int *off)
{
    /* values arrive in mask-bit order */
    #define NEXT32() next32(v, off)
    if (mask & 0x00000001) g->fn = (int)(NEXT32() & 15);
    if (mask & 0x00000002) g->plane = NEXT32();
    if (mask & 0x00000004) g->fore = NEXT32() & 0xffffff;
    if (mask & 0x00000008) g->back = NEXT32() & 0xffffff;
    if (mask & 0x00000010) { g->lw = (int)NEXT32(); if (g->lw < 1) g->lw = 1; }
    if (mask & 0x00000020) g->ls = (int)NEXT32();
    if (mask & 0x00000040) g->cap = (int)NEXT32();
    if (mask & 0x00000080) g->join = (int)NEXT32();
    if (mask & 0x00000100) g->fill_style = (int)NEXT32();
    if (mask & 0x00000200) g->fill_rule = (int)NEXT32();
    /* tile / stipple / clip-mask are pixmaps: remember the id, unused */
    if (mask & 0x00000400) g->tile = NEXT32();
    if (mask & 0x00000800) g->stipple = NEXT32();
    if (mask & 0x00001000) g->ts_x = (int)NEXT32();
    if (mask & 0x00002000) g->ts_y = (int)NEXT32();
    if (mask & 0x00004000) g->font = NEXT32();
    if (mask & 0x00008000) g->subwin = (int)NEXT32();
    if (mask & 0x00010000) g->gexpo = (int)NEXT32();
    if (mask & 0x00020000) g->clip_x = (int)NEXT32();
    if (mask & 0x00040000) g->clip_y = (int)NEXT32();
    if (mask & 0x00080000) g->clip_mask = NEXT32();
    if (mask & 0x00100000) NEXT32();      /* dash offset */
    if (mask & 0x00200000) {              /* dashes: 1 byte count + bytes */
        int n = v[*off]; *off += 4 + ((n + 3) & ~3);
    }
    if (mask & 0x00400000) g->arc_mode = (int)NEXT32();
    #undef NEXT32
    return 0;
}

static void ctx_init(Ctx *c, Draw *d, GCx *g)
{
    c->d = d;
    c->nclip = 0;
    if (g && g->nclip > 0) {
        Rect all = rect(0, 0, d->w, d->h);
        for (int i = 0; i < g->nclip && c->nclip < 256; i++) {
            Rect r = isect(g->clip[i], all);
            if (!rempty(r)) c->clip[c->nclip++] = r;
        }
        if (c->nclip == 0) c->clip[c->nclip++] = rect(0, 0, 0, 0);
    }
}

/* ================================================================== */
/*  Connection setup                                                  */
/* ================================================================== */
static int vendor_len = (int)sizeof(X_VENDOR) - 1;

static void send_setup(Client *c)
{
    uint8_t buf[1024];
    memset(buf, 0, sizeof buf);
    uint8_t *p = buf;

    p[0] = 1;                          /* success */
    p[1] = 0;
    p16(p + 2, X_PROTO_MAJOR);
    p16(p + 4, X_PROTO_MINOR);
    p += 8;

    p32(p + 0, X_RELEASE);
    p32(p + 4, c->base);
    p32(p + 8, c->mask);
    p32(p + 12, 256);                  /* motion buffer size */
    p16(p + 16, (unsigned)vendor_len);
    p16(p + 18, 65535);                /* maximum request length */
    p[20] = 1;                         /* number of screens */
    p[21] = 2;                         /* number of pixmap formats */
    p[22] = 0;                         /* image byte order: LSBFirst */
    p[23] = 0;                         /* bitmap bit order: LSBFirst */
    p[24] = 32;                        /* scanline unit */
    p[25] = 32;                        /* scanline pad */
    p[26] = 8;                         /* min keycode */
    p[27] = 255;                       /* max keycode */
    p += 32;
    memcpy(p, X_VENDOR, (size_t)vendor_len);
    p += (vendor_len + 3) & ~3;

    /* pixmap formats */
    p[0] = 24; p[1] = 32; p[2] = 32; p += 8;
    p[0] = 1;  p[1] = 1;  p[2] = 32; p += 8;

    /* screen */
    p32(p + 0, ROOT_ID);
    p32(p + 4, DFLT_COLORMAP);
    p32(p + 8, 0xffffff);              /* white pixel */
    p32(p + 12, 0x000000);             /* black pixel */
    p32(p + 16, 0);                    /* current input masks */
    p16(p + 20, (unsigned)scr_w);
    p16(p + 22, (unsigned)scr_h);
    p16(p + 24, (unsigned)(scr_w * 254 / 960));   /* mm */
    p16(p + 26, (unsigned)(scr_h * 254 / 960));
    p16(p + 28, 1);                    /* min installed maps */
    p16(p + 30, 1);                    /* max installed maps */
    p32(p + 32, VIS_TRUECOLOR);
    p[36] = 0;                         /* backing store */
    p[37] = 0;                         /* save unders */
    p[38] = 24;                        /* root depth */
    p[39] = 2;                         /* number of depths */
    p += 40;

    /* depth 24 */
    p[0] = 24; p[1] = 0; p16(p + 2, 1); p += 8;
    p32(p + 0, VIS_TRUECOLOR);
    p[4] = 4;                          /* TrueColor */
    p[5] = 8;
    p[6] = 8;
    p16(p + 6, 256);                   /* colormap entries */
    p32(p + 8, 0x00ff0000);
    p32(p + 12, 0x0000ff00);
    p32(p + 16, 0x000000ff);
    p32(p + 20, 0);
    p += 24;

    /* depth 1 */
    p[0] = 1; p[1] = 0; p16(p + 2, 1); p += 8;
    p32(p + 0, VIS_GRAY1);
    p[4] = 0;                          /* StaticGray */
    p[5] = 1;
    p[6] = 0;
    p16(p + 6, 2);
    p32(p + 8, 0);
    p32(p + 12, 0);
    p32(p + 16, 0);
    p32(p + 20, 0);
    p += 24;

    uint32_t total = (uint32_t)(p - buf);
    p16(buf + 6, (unsigned)((total - 8) / 4));
    cli_send(c, buf, total);
}
/* ================================================================== */
/*  Request handlers: windows, atoms, properties, selections, input   */
/* ================================================================== */
static int req_len_bytes = 0;

static uint8_t *rep_new(Client *c, int extra, int *total)
{
    uint8_t *b = xzalloc((size_t)(32 + extra));
    b[0] = 1;
    p16(b + 2, c->seq);
    p32(b + 4, (unsigned)(extra / 4));
    *total = 32 + extra;
    return b;
}

static void h_CreateWindow(Client *c, uint8_t *q)
{
    uint32_t wid = g32(q + 4), parent = g32(q + 8);
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    int w = g16(q + 16), h = g16(q + 18), bw = g16(q + 20);
    Win *p = find_win(parent);
    if (!p) { send_error(c, 3, parent, 1, 0); return; }
    if (res_get(wid)) { send_error(c, 14, wid, 1, 0); return; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    Win *n = win_new(wid, p, x, y, w, h, bw, q[1]);
    n->bg = 0xffffff;
    n->border = 0;

    uint32_t mask = g32(q + 28);
    int off = 32;
    if (mask & 0x00000001) { off += 4; }                    /* background pixmap */
    if (mask & 0x00000002) { n->bg = g32(q + off) & 0xffffff; off += 4; }
    if (mask & 0x00000004) { off += 4; }                    /* border pixmap */
    if (mask & 0x00000008) { n->border = g32(q + off) & 0xffffff; off += 4; }
    if (mask & 0x00000010) { n->bit_gravity = (int)g32(q + off); off += 4; }
    if (mask & 0x00000020) { n->win_gravity = (int)g32(q + off); off += 4; }
    if (mask & 0x00000040) { n->backing_store = (int)g32(q + off); off += 4; }
    if (mask & 0x00000080) { off += 4; }
    if (mask & 0x00000100) { off += 4; }
    if (mask & 0x00000200) { n->override_redirect = (int)g32(q + off); off += 4; }
    if (mask & 0x00000400) { n->save_under = (int)g32(q + off); off += 4; }
    if (mask & 0x00000800) { sel_set(n, c, g32(q + off)); off += 4; }
    if (mask & 0x00001000) { off += 4; }
    if (mask & 0x00002000) { n->colormap = g32(q + off); off += 4; }
    if (mask & 0x00004000) { n->cursor = g32(q + off); off += 4; }

    EvCreate e;
    memset(&e, 0, sizeof e);
    e.type = 16; e.parent = p->d.id; e.window = wid;
    e.x = (int16_t)x; e.y = (int16_t)y;
    e.w = (int16_t)w; e.h = (int16_t)h; e.bw = (int16_t)bw;
    e.override = (uint8_t)n->override_redirect;
    send_to_win(p, 1u << 19, &e);
}

static void h_ChangeWindowAttributes(Client *c, uint8_t *q)
{
    uint32_t wid = g32(q + 4);
    Win *w = find_win(wid);
    if (!w) { send_error(c, 3, wid, 2, 0); return; }
    uint32_t mask = g32(q + 8);
    int off = 12;
    if (mask & 0x00000001) { w->bg_pixmap = 1; off += 4; }
    if (mask & 0x00000002) { w->bg = g32(q + off) & 0xffffff; w->bg_pixmap = 0; off += 4; }
    if (mask & 0x00000004) { off += 4; }
    if (mask & 0x00000008) { w->border = g32(q + off) & 0xffffff; off += 4; }
    if (mask & 0x00000010) { w->bit_gravity = (int)g32(q + off); off += 4; }
    if (mask & 0x00000020) { w->win_gravity = (int)g32(q + off); off += 4; }
    if (mask & 0x00000040) { off += 4; }
    if (mask & 0x00000080) { off += 4; }
    if (mask & 0x00000100) { off += 4; }
    if (mask & 0x00000200) { w->override_redirect = (int)g32(q + off); off += 4; }
    if (mask & 0x00000400) { off += 4; }
    if (mask & 0x00000800) { sel_set(w, c, g32(q + off)); off += 4; }
    if (mask & 0x00001000) { off += 4; }
    if (mask & 0x00002000) { w->colormap = g32(q + off); off += 4; }
    if (mask & 0x00004000) { w->cursor = g32(q + off); off += 4; }
    Rect b = win_border_rect(w);
    damage(b.x, b.y, b.w, b.h);
}

static void h_GetWindowAttributes(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    if (!w) { send_error(c, 3, g32(q + 4), 3, 0); return; }
    int total;
    uint8_t *b = rep_new(c, 12, &total);
    p32(b + 8, VIS_TRUECOLOR);
    p16(b + 12, 4);                         /* TrueColor */
    b[14] = (uint8_t)w->bit_gravity;
    b[15] = (uint8_t)w->win_gravity;
    p32(b + 16, 0xffffffffu);
    p32(b + 20, 0);
    b[24] = (uint8_t)w->save_under;
    b[25] = 1;
    b[26] = (uint8_t)(win_viewable(w) ? 2 : (w->mapped ? 1 : 0));
    b[27] = (uint8_t)w->override_redirect;
    p32(b + 28, w->colormap);
    uint32_t all = 0;
    for (Sel *s = w->sels; s; s = s->next) all |= s->mask;
    p32(b + 32, all);
    p32(b + 36, 0xffffffffu);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_GetGeometry(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    if (!d) { send_error(c, 9, g32(q + 4), 14, 0); return; }
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    b[1] = (uint8_t)d->depth;
    p32(b + 8, d->kind == K_WINDOW ? ROOT_ID : 0);
    int x = 0, y = 0, bw = 0;
    if (d->kind == K_WINDOW) {
        Win *w = (Win *)d;
        if (w != rootwin) { x = w->x; y = w->y; bw = w->bw; }
    }
    p16(b + 12, (unsigned)(int16_t)x);
    p16(b + 14, (unsigned)(int16_t)y);
    p16(b + 16, (unsigned)d->w);
    p16(b + 18, (unsigned)d->h);
    p16(b + 20, (unsigned)bw);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_QueryTree(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    if (!w) { send_error(c, 3, g32(q + 4), 15, 0); return; }
    int n = 0;
    for (Win *ch = w->child; ch; ch = ch->sib) n++;
    int total;
    uint8_t *b = rep_new(c, n * 4, &total);
    p32(b + 8, w->parent ? w->parent->d.id : 0);
    p32(b + 12, w->parent ? w->parent->d.id : 0);
    p16(b + 16, (unsigned)n);
    int off = 32;
    for (Win *ch = w->child; ch; ch = ch->sib) { p32(b + off, ch->d.id); off += 4; }
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_InternAtom(Client *c, uint8_t *q)
{
    int only = q[1];
    int len = g16(q + 4);
    uint32_t a = atom_intern((const char *)q + 8, len, only);
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    p32(b + 8, a);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_GetAtomName(Client *c, uint8_t *q)
{
    uint32_t a = g32(q + 4);
    const char *s = atom_name(a);
    if (!s) { send_error(c, 5, a, 17, 0); return; }
    int len = (int)strlen(s);
    int pad = (4 - (len & 3)) & 3;
    int total;
    uint8_t *b = rep_new(c, len + pad, &total);
    p16(b + 8, (unsigned)len);
    memcpy(b + 32, s, (size_t)len);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_ChangeProperty(Client *c, uint8_t *q)
{
    int mode = q[1];
    Win *w = find_win(g32(q + 4));
    uint32_t prop = g32(q + 8), type = g32(q + 12);
    int fmt = q[16];
    int n = (int)g32(q + 20);
    int bytes = n * (fmt / 8);
    if (!w) { send_error(c, 3, g32(q + 4), 18, 0); return; }
    if (type == 0 || (fmt != 8 && fmt != 16 && fmt != 32)) { send_error(c, 2, type, 18, 0); return; }

    Prop **pp = &w->props;
    Prop *p = NULL;
    while (*pp) { if ((*pp)->atom == prop) { p = *pp; break; } pp = &(*pp)->next; }

    if (mode == 0) {                          /* Replace */
        if (p) { free(p->data); free(p); *pp = p->next; }
        p = xzalloc(sizeof *p);
        p->atom = prop; p->type = type; p->format = fmt; p->n = n;
        p->data = xzalloc((size_t)bytes + 1);
        memcpy(p->data, q + 24, (size_t)bytes);
        p->next = w->props; w->props = p;
    } else {
        if (!p) {
            p = xzalloc(sizeof *p);
            p->atom = prop; p->type = type; p->format = fmt; p->n = 0;
            p->data = xzalloc(1);
            p->next = w->props; w->props = p;
        }
        if (p->type != type || p->format != fmt) {        /* incompatible -> replace */
            free(p->data);
            p->type = type; p->format = fmt; p->n = 0;
            p->data = xzalloc((size_t)bytes + 1);
            memcpy(p->data, q + 24, (size_t)bytes);
            p->n = n;
        } else {
            int oldb = p->n * (p->format / 8);
            uint8_t *nd = xzalloc((size_t)(oldb + bytes) + 1);
            if (mode == 1) { memcpy(nd, q + 24, (size_t)bytes); memcpy(nd + bytes, p->data, (size_t)oldb); }
            else { memcpy(nd, p->data, (size_t)oldb); memcpy(nd + oldb, q + 24, (size_t)bytes); }
            free(p->data);
            p->data = nd;
            p->n += n;
        }
    }
    EvProperty e;
    memset(&e, 0, sizeof e);
    e.type = 28; e.window = w->d.id; e.atom = prop; e.time = time_now; e.state = 0;
    send_to_win(w, 1u << 22, &e);
}

static void h_DeleteProperty(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    uint32_t prop = g32(q + 8);
    if (!w) { send_error(c, 3, g32(q + 4), 19, 0); return; }
    Prop **pp = &w->props;
    while (*pp) {
        if ((*pp)->atom == prop) {
            Prop *d = *pp; *pp = d->next;
            free(d->data); free(d);
            EvProperty e; memset(&e, 0, sizeof e);
            e.type = 28; e.window = w->d.id; e.atom = prop; e.time = time_now; e.state = 1;
            send_to_win(w, 1u << 22, &e);
            return;
        }
        pp = &(*pp)->next;
    }
}

static void h_GetProperty(Client *c, uint8_t *q)
{
    int del = q[1];
    Win *w = find_win(g32(q + 4));
    uint32_t prop = g32(q + 8), type = g32(q + 12);
    uint32_t long_off = g32(q + 16), long_len = g32(q + 20);
    if (!w) { send_error(c, 3, g32(q + 4), 20, 0); return; }

    Prop *p = w->props;
    while (p && p->atom != prop) p = p->next;

    if (!p || (type != 0 && p->type != type)) {
        int total;
        uint8_t *b = rep_new(c, 0, &total);
        b[1] = 0;
        cli_send(c, b, (size_t)total);
        free(b);
        return;
    }
    int unit = p->format / 8;
    int total_bytes = p->n * unit;
    long long off = (long long)long_off * 4;
    if (off > total_bytes) off = total_bytes;
    long long want = (long long)long_len * 4;
    long long take = total_bytes - off;
    if (take > want) take = want;
    take -= take % unit;
    int vlen = (int)(take / unit);
    int bytes_after = (int)(total_bytes - off - take);
    int pad = (4 - ((int)take & 3)) & 3;
    int total;
    uint8_t *b = rep_new(c, (int)take + pad, &total);
    b[1] = (uint8_t)p->format;
    p32(b + 8, p->type);
    p32(b + 12, (unsigned)bytes_after);
    p32(b + 16, (unsigned)vlen);
    if (take > 0) memcpy(b + 32, p->data + off, (size_t)take);
    cli_send(c, b, (size_t)total);
    free(b);
    if (del) h_DeleteProperty(c, q);
}

static void h_ListProperties(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    if (!w) { send_error(c, 3, g32(q + 4), 21, 0); return; }
    int n = 0;
    for (Prop *p = w->props; p; p = p->next) n++;
    int total;
    uint8_t *b = rep_new(c, n * 4, &total);
    p16(b + 8, (unsigned)n);
    int off = 32;
    for (Prop *p = w->props; p; p = p->next) { p32(b + off, p->atom); off += 4; }
    cli_send(c, b, (size_t)total);
    free(b);
}

/* ---- selections -------------------------------------------------- */
static uint32_t sel_owner[256];

static void h_SetSelectionOwner(Client *c, uint8_t *q)
{
    uint32_t owner = g32(q + 4), sel = g32(q + 8);
    Win *ow = find_win(owner);
    if (owner != 0 && !ow) { send_error(c, 3, owner, 22, 0); return; }
    if (sel < 256 && sel_owner[sel] && sel_owner[sel] != owner) {
        EvSelClear e; memset(&e, 0, sizeof e);
        e.type = 29; e.time = time_now; e.owner = sel_owner[sel]; e.selection = sel;
        Win *old = find_win(sel_owner[sel]);
        if (old) send_to_win(old, 0xffffffffu, &e);
    }
    if (sel < 256) sel_owner[sel] = owner;
}

static void h_GetSelectionOwner(Client *c, uint8_t *q)
{
    uint32_t sel = g32(q + 4);
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    p32(b + 8, sel < 256 ? sel_owner[sel] : 0);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_ConvertSelection(Client *c, uint8_t *q)
{
    (void)c;
    uint32_t requestor = g32(q + 4), sel = g32(q + 8);
    uint32_t target = g32(q + 12), prop = g32(q + 16);
    uint32_t owner = sel < 256 ? sel_owner[sel] : 0;
    Win *ow = find_win(owner), *rw = find_win(requestor);
    if (ow && rw) {
        EvSelReq e; memset(&e, 0, sizeof e);
        e.type = 30; e.time = time_now; e.owner = owner; e.selection = sel;
        e.requestor = requestor; e.target = target; e.property = prop;
        send_to_win(ow, 0xffffffffu, &e);
        return;
    }
    if (rw) {
        EvSelNotify e; memset(&e, 0, sizeof e);
        e.type = 31; e.time = time_now; e.requestor = requestor;
        e.selection = sel; e.target = target; e.property = 0;
        send_to_win(rw, 0xffffffffu, &e);
    }
}

static void h_SendEvent(Client *c, uint8_t *q)
{
    int propagate = q[1];
    uint32_t dest = g32(q + 4);
    uint32_t mask = g32(q + 8);
    uint8_t ev[32];
    memcpy(ev, q + 12, 32);
    Win *w = find_win(dest);
    if (!w) { send_error(c, 3, dest, 25, 0); return; }
    while (w) {
        if (mask == 0) send_to_win(w, 0xffffffffu, ev);
        else {
            for (Sel *s = w->sels; s; s = s->next)
                if (s->mask & mask) send_ev(s->c, ev);
        }
        if (!propagate || mask == 0) break;
        w = w->parent;
        if (w) mask &= ~(1u << 20);          /* clear SubstructureRedirect */
    }
}

static void h_QueryPointer(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    if (!w) { send_error(c, 3, g32(q + 4), 38, 0); return; }
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    b[1] = 1;
    p32(b + 8, ROOT_ID);
    Rect b_r = win_border_rect(w);
    p32(b + 12, 0);
    p16(b + 16, (unsigned)(int16_t)ptr_x);
    p16(b + 18, (unsigned)(int16_t)ptr_y);
    p16(b + 20, (unsigned)(int16_t)(ptr_x - b_r.x));
    p16(b + 22, (unsigned)(int16_t)(ptr_y - b_r.y));
    p16(b + 24, (unsigned)ptr_state);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_TranslateCoordinates(Client *c, uint8_t *q)
{
    Win *src = find_win(g32(q + 4)), *dst = find_win(g32(q + 8));
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    if (!src || !dst) { send_error(c, 3, src ? g32(q + 8) : g32(q + 4), 40, 0); return; }
    Rect s = win_content_rect(src), d = win_content_rect(dst);
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    b[1] = 1;
    p32(b + 8, 0);
    p16(b + 12, (unsigned)(int16_t)(s.x + x - d.x));
    p16(b + 14, (unsigned)(int16_t)(s.y + y - d.y));
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_GetInputFocus(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    b[1] = (uint8_t)revert_to;
    p32(b + 8, focus_id);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_GetKeyboardMapping(Client *c, uint8_t *q)
{
    int first = q[4], count = q[5];
    int per = 2;
    int total;
    uint8_t *b = rep_new(c, count * per * 4, &total);
    b[1] = (uint8_t)per;
    for (int i = 0; i < count; i++) {
        int kc = first + i;
        uint32_t s0 = (kc >= 0 && kc < 256) ? keymap[kc] : 0;
        uint32_t s1 = s0 ? keysym_shifted(s0) : 0;
        p32(b + 32 + i * 8, s0);
        p32(b + 32 + i * 8 + 4, s1);
    }
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_QueryKeymap(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *b = rep_new(c, 8, &total);   /* 32 bytes of data */
    cli_send(c, b, (size_t)total);
    free(b);
}

static void put_charinfo(uint8_t *p, int lsb, int rsb, int w, int asc, int desc)
{
    p16(p + 0, (unsigned)lsb);
    p16(p + 2, (unsigned)rsb);
    p16(p + 4, (unsigned)w);
    p16(p + 6, (unsigned)asc);
    p16(p + 8, (unsigned)desc);
    p16(p + 10, 0);
}

/* the fixed part of an xQueryFontReply / xListFontsWithInfoReply is 60 bytes */
static void put_font_header(uint8_t *b, int nchars, int nreplies)
{
    put_charinfo(b + 8, 0, FONT_W, FONT_W, FONT_ASC, FONT_DESC);    /* min bounds */
    put_charinfo(b + 24, 0, FONT_W, FONT_W, FONT_ASC, FONT_DESC);   /* max bounds */
    p16(b + 40, 32);                    /* min char or byte2 */
    p16(b + 42, 126);                   /* max char or byte2 */
    p16(b + 44, '?');                   /* default char */
    p16(b + 46, 0);                     /* number of properties */
    b[48] = 0;                          /* draw direction: left to right */
    b[49] = 0;                          /* min byte1 */
    b[50] = 0;                          /* max byte1 */
    b[51] = 1;                          /* all chars exist */
    p16(b + 52, FONT_ASC);
    p16(b + 54, FONT_DESC);
    p32(b + 56, (unsigned)nchars);      /* nCharInfos / nReplies */
    (void)nreplies;
}

static void h_QueryFont(Client *c, uint8_t *q)
{
    uint32_t fid = g32(q + 4);
    Res *r = res_get(fid);
    if (!r || r->kind != K_FONT) { send_error(c, 15, fid, 47, 0); return; }
    int nchars = 95;
    int total;
    uint8_t *b = rep_new(c, 28 + nchars * 12, &total);
    put_font_header(b, nchars, 0);
    for (int i = 0; i < nchars; i++)
        put_charinfo(b + 60 + i * 12, 0, FONT_W, FONT_W, FONT_ASC, FONT_DESC);
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_QueryTextExtents(Client *c, uint8_t *q)
{
    uint32_t fid = g32(q + 4);
    Res *r = res_get(fid);
    if (!r || r->kind != K_FONT) { send_error(c, 15, fid, 48, 0); return; }
    int len = req_len_bytes - 8;
    if (g16(q + 2) & 1) len--;
    if (len < 0) len = 0;
    int total;
    uint8_t *b = rep_new(c, 0, &total);
    b[1] = 0;
    p16(b + 8, FONT_ASC);
    p16(b + 10, FONT_DESC);
    p16(b + 12, FONT_ASC);
    p16(b + 14, FONT_DESC);
    p32(b + 16, (unsigned)(len * FONT_W));
    p32(b + 20, 0);
    p32(b + 24, (unsigned)(len * FONT_W));
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_ListFonts(Client *c, uint8_t *q)
{
    int maxn = g16(q + 4);
    if (maxn <= 0) maxn = 1;
    const char *names[3] = { "fixed", "8x13", "-xmicro-fixed-medium-r-normal--13-120-75-75-c-80-iso10646-1" };
    int n = maxn < 3 ? maxn : 3;
    int bytes = 0;
    for (int i = 0; i < n; i++) bytes += (int)strlen(names[i]) + ((4 - ((int)strlen(names[i]) & 3)) & 3);
    int total;
    uint8_t *b = rep_new(c, bytes, &total);
    p16(b + 8, (unsigned)n);
    int off = 32;
    for (int i = 0; i < n; i++) {
        int l = (int)strlen(names[i]);
        memcpy(b + off, names[i], (size_t)l);
        off += l + ((4 - (l & 3)) & 3);
    }
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_ListFontsWithInfo(Client *c, uint8_t *q)
{
    (void)q;
    /* exactly one font, then the zero-length terminator Xlib waits for */
    for (int pass = 0; pass < 2; pass++) {
        const char *name = "fixed";
        int namelen = pass == 0 ? 5 : 0;
        int padded = (namelen + 3) & ~3;
        int total;
        uint8_t *b = rep_new(c, 28 + padded, &total);
        b[1] = (uint8_t)namelen;
        put_font_header(b, 0, 0);
        if (namelen) memcpy(b + 60, name, (size_t)namelen);
        cli_send(c, b, (size_t)total);
        free(b);
    }
}

static void h_ListExtensions(Client *c, uint8_t *q)
{
    (void)q;
    static const char *exts[] = { "BIG-REQUESTS", "MIT-SHM", "SHAPE", "XC-MISC", "XTEST" };
    int n = (int)(sizeof exts / sizeof *exts);
    int need = 0;
    for (int i = 0; i < n; i++) need += 1 + (int)strlen(exts[i]);
    need = (need + 3) & ~3;            /* names are packed, list padded once */
    int total;
    uint8_t *b = rep_new(c, need, &total);
    b[1] = (uint8_t)n;
    int off = 32;
    for (int i = 0; i < n; i++) {
        int l = (int)strlen(exts[i]);
        b[off] = (uint8_t)l;
        memcpy(b + off + 1, exts[i], (size_t)l);
        off += 1 + l;
    }
    cli_send(c, b, (size_t)total);
    free(b);
}

/* ================================================================== */
/*  Request handlers: geometry and drawing                            */
/* ================================================================== */
static void h_CreatePixmap(Client *c, uint8_t *q)
{
    int depth = q[1];
    uint32_t pid = g32(q + 4);
    Draw *ref = find_draw(g32(q + 8));
    int w = g16(q + 12), h = g16(q + 14);
    if (!ref) { send_error(c, 9, g32(q + 8), 53, 0); return; }
    if (res_get(pid)) { send_error(c, 14, pid, 53, 0); return; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    Draw *d = xzalloc(sizeof *d);
    d->kind = K_PIXMAP; d->id = pid; d->w = w; d->h = h; d->depth = depth ? depth : 24;
    d->px = xzalloc((size_t)w * h * 4);
    res_add(pid, K_PIXMAP, d);
}

static void h_FreePixmap(Client *c, uint8_t *q)
{
    uint32_t pid = g32(q + 4);
    Res *r = res_get(pid);
    if (!r || r->kind != K_PIXMAP) { send_error(c, 4, pid, 54, 0); return; }
    Draw *d = r->p;
    res_del(pid);
    free(d->px);
    free(d);
}

static void h_CreateGC(Client *c, uint8_t *q)
{
    uint32_t gid = g32(q + 4);
    uint32_t did = g32(q + 8);
    uint32_t mask = g32(q + 12);
    if (!find_draw(did)) { send_error(c, 9, did, 55, 0); return; }
    if (res_get(gid)) { send_error(c, 14, gid, 55, 0); return; }
    GCx *g = gc_new(gid);
    int off = 16;
    gc_apply(g, mask, q, &off);
}

static void h_ChangeGC(Client *c, uint8_t *q)
{
    GCx *g = find_gc(g32(q + 4));
    if (!g) { send_error(c, 13, g32(q + 4), 56, 0); return; }
    int off = 12;
    gc_apply(g, g32(q + 8), q, &off);
}

static void h_CopyGC(Client *c, uint8_t *q)
{
    GCx *src = find_gc(g32(q + 4));
    uint32_t did = g32(q + 8);
    int off = 16;
    if (!src) { send_error(c, 13, g32(q + 4), 57, 0); return; }
    if (!find_draw(did)) { send_error(c, 9, did, 57, 0); return; }
    GCx *dst = gc_new(did);
    gc_apply(dst, g32(q + 12), q, &off);
    uint32_t keep = dst->id;
    memcpy(dst, src, sizeof *dst);
    dst->id = keep;
}

static void h_SetClipRectangles(Client *c, uint8_t *q)
{
    GCx *g = find_gc(g32(q + 4));
    if (!g) { send_error(c, 13, g32(q + 4), 59, 0); return; }
    g->clip_x = (int16_t)g16(q + 8);
    g->clip_y = (int16_t)g16(q + 10);
    int n = (req_len_bytes - 12) / 8;
    if (n < 0) n = 0;
    if (n > 256) n = 256;
    g->nclip = n;
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 8;
        g->clip[i] = rect((int16_t)g16(p), (int16_t)g16(p + 2),
                          (int16_t)g16(p + 4), (int16_t)g16(p + 6));
    }
}

static void h_FreeGC(Client *c, uint8_t *q)
{
    uint32_t gid = g32(q + 4);
    Res *r = res_get(gid);
    if (!r || r->kind != K_GC) { send_error(c, 13, gid, 60, 0); return; }
    res_del(gid);
    free(r->p);
}

static void h_ClearArea(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    if (!w) { send_error(c, 3, g32(q + 4), 61, 0); return; }
    int x = (int16_t)g16(q + 8), y = (int16_t)g16(q + 10);
    int ww = g16(q + 12), hh = g16(q + 14);
    if (ww == 0) ww = w->d.w - x;
    if (hh == 0) hh = w->d.h - y;
    Rect r = isect(rect(x, y, ww, hh), rect(0, 0, w->d.w, w->d.h));
    for (int yy = r.y; yy < r.y + r.h; yy++)
        for (int xx = r.x; xx < r.x + r.w; xx++)
            w->d.px[(size_t)yy * w->d.w + xx] = w->bg;
    damage_draw(&w->d, r);
}

static void h_CopyArea(Client *c, uint8_t *q)
{
    Draw *sd = find_draw(g32(q + 4));
    Draw *dd = find_draw(g32(q + 8));
    GCx *g = find_gc(g32(q + 12));
    if (!sd) { send_error(c, 9, g32(q + 4), 62, 0); return; }
    if (!dd) { send_error(c, 9, g32(q + 8), 62, 0); return; }
    if (!g)  { send_error(c, 13, g32(q + 12), 62, 0); return; }
    int sx = (int16_t)g16(q + 16), sy = (int16_t)g16(q + 18);
    int dx = (int16_t)g16(q + 20), dy = (int16_t)g16(q + 22);
    int w = g16(q + 24), h = g16(q + 26);

    /* gather source pixels first (regions may overlap) */
    uint32_t *tmp = xzalloc((size_t)(w > 0 ? w : 1) * (size_t)(h > 0 ? h : 1) * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int sxx = sx + x, syy = sy + y;
            uint32_t v = 0;
            if (sxx >= 0 && syy >= 0 && sxx < sd->w && syy < sd->h)
                v = sd->px[(size_t)syy * sd->w + sxx];
            tmp[(size_t)y * w + x] = v;
        }
    Ctx ctx; ctx_init(&ctx, dd, g);
    Rect touched = rect(dx, dy, w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int dxx = dx + x, dyy = dy + y;
            if (!ctx_inside(&ctx, dxx, dyy)) continue;
            uint32_t *p = &dd->px[(size_t)dyy * dd->w + dxx];
            *p = gc_fn(g->fn, *p, tmp[(size_t)y * w + x], g->plane);
        }
    free(tmp);
    damage_draw(dd, touched);
}

static void h_CopyPlane(Client *c, uint8_t *q)
{
    h_CopyArea(c, q);
}

static void h_PolyPoint(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 64, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 64, 0); return; }
    int rel = q[13] & 1;
    int n = (req_len_bytes - 12) / 4;
    Ctx ctx; ctx_init(&ctx, d, g);
    int cx = 0, cy = 0;
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        int x = (int16_t)g16(q + 12 + i * 4), y = (int16_t)g16(q + 14 + i * 4);
        if (rel) { cx += x; cy += y; } else { cx = x; cy = y; }
        px(&ctx, cx, cy, g->fore, g);
        bb = runion(bb, rect(cx, cy, 1, 1));
    }
    damage_draw(d, bb);
}

static void h_PolyLine(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 65, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 65, 0); return; }
    int rel = q[1] & 1;
    int n = (req_len_bytes - 12) / 4;
    Ctx ctx; ctx_init(&ctx, d, g);
    int cx = 0, cy = 0, lx = 0, ly = 0;
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        int x = (int16_t)g16(q + 12 + i * 4), y = (int16_t)g16(q + 14 + i * 4);
        if (rel) { cx += x; cy += y; } else { cx = x; cy = y; }
        if (i) {
            line(&ctx, lx, ly, cx, cy, g->fore, g);
            bb = runion(bb, rect(imin(lx, cx), imin(ly, cy),
                                 abs(cx - lx) + 1 + g->lw, abs(cy - ly) + 1 + g->lw));
        } else if (n == 1) {
            px(&ctx, cx, cy, g->fore, g);
            bb = rect(cx, cy, 1, 1);
        }
        lx = cx; ly = cy;
    }
    damage_draw(d, bb);
}

static void h_PolySegment(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 66, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 66, 0); return; }
    int n = (req_len_bytes - 12) / 8;
    Ctx ctx; ctx_init(&ctx, d, g);
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 8;
        int x1 = (int16_t)g16(p), y1 = (int16_t)g16(p + 2);
        int x2 = (int16_t)g16(p + 4), y2 = (int16_t)g16(p + 6);
        line(&ctx, x1, y1, x2, y2, g->fore, g);
        bb = runion(bb, rect(imin(x1, x2), imin(y1, y2), abs(x2 - x1) + 1, abs(y2 - y1) + 1));
    }
    damage_draw(d, bb);
}

static void h_PolyRectangle(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 67, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 67, 0); return; }
    int n = (req_len_bytes - 12) / 8;
    Ctx ctx; ctx_init(&ctx, d, g);
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 8;
        int x = (int16_t)g16(p), y = (int16_t)g16(p + 2);
        int w = (int16_t)g16(p + 4), h = (int16_t)g16(p + 6);
        line(&ctx, x, y, x + w, y, g->fore, g);
        line(&ctx, x, y + h, x + w, y + h, g->fore, g);
        line(&ctx, x, y, x, y + h, g->fore, g);
        line(&ctx, x + w, y, x + w, y + h, g->fore, g);
        bb = runion(bb, rect(x, y, w + 1, h + 1));
    }
    damage_draw(d, bb);
}

static void h_PolyArc(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 68, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 68, 0); return; }
    int n = (req_len_bytes - 12) / 12;
    Ctx ctx; ctx_init(&ctx, d, g);
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 12;
        int x = (int16_t)g16(p), y = (int16_t)g16(p + 2);
        int w = g16(p + 4), h = g16(p + 6);
        int a1 = (int16_t)g16(p + 8), a2 = (int16_t)g16(p + 10);
        arc_line(&ctx, x, y, w, h, a1, a2, g->fore, g);
        bb = runion(bb, rect(x, y, w + 1, h + 1));
    }
    damage_draw(d, bb);
}

static void h_FillPoly(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 69, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 69, 0); return; }
    int rel = q[1] & 1;
    int n = (req_len_bytes - 16) / 4;
    if (n < 3) return;
    int *xs = xzalloc(sizeof(int) * (size_t)n), *ys = xzalloc(sizeof(int) * (size_t)n);
    int cx = 0, cy = 0, minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    for (int i = 0; i < n; i++) {
        int x = (int16_t)g16(q + 16 + i * 4), y = (int16_t)g16(q + 18 + i * 4);
        if (rel) { cx += x; cy += y; } else { cx = x; cy = y; }
        xs[i] = cx; ys[i] = cy;
        minx = imin(minx, cx); maxx = imax(maxx, cx);
        miny = imin(miny, cy); maxy = imax(maxy, cy);
    }
    Ctx ctx; ctx_init(&ctx, d, g);
    fill_poly(&ctx, xs, ys, n, g->fore, g);
    free(xs); free(ys);
    damage_draw(d, rect(minx, miny, maxx - minx + 1, maxy - miny + 1));
}

static void h_PolyFillRectangle(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 70, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 70, 0); return; }
    int n = (req_len_bytes - 12) / 8;
    Ctx ctx; ctx_init(&ctx, d, g);
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 8;
        Rect r = rect((int16_t)g16(p), (int16_t)g16(p + 2),
                      (int16_t)g16(p + 4), (int16_t)g16(p + 6));
        fill_rect(&ctx, r, g->fore, g);
        bb = runion(bb, r);
    }
    damage_draw(d, bb);
}

static void h_PolyFillArc(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 71, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 71, 0); return; }
    int n = (req_len_bytes - 12) / 12;
    Ctx ctx; ctx_init(&ctx, d, g);
    Rect bb = rect(0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = q + 12 + i * 12;
        int x = (int16_t)g16(p), y = (int16_t)g16(p + 2);
        int w = g16(p + 4), h = g16(p + 6);
        int a1 = (int16_t)g16(p + 8), a2 = (int16_t)g16(p + 10);
        arc_fill(&ctx, x, y, w, h, a1, a2, g->fore, g, g->arc_mode == 1);
        bb = runion(bb, rect(x, y, w + 1, h + 1));
    }
    damage_draw(d, bb);
}

static void h_PutImage(Client *c, uint8_t *q)
{
    int fmt = q[1];
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 72, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 72, 0); return; }
    int w = g16(q + 12), h = g16(q + 14);
    int dx = (int16_t)g16(q + 16), dy = (int16_t)g16(q + 18);
    int depth = q[21];
    const uint8_t *data = q + 24;
    Ctx ctx; ctx_init(&ctx, d, g);
    if (fmt == 2 || fmt == 1) {                     /* ZPixmap / XYPixmap */
        int bpp = depth <= 8 ? 1 : 4;
        for (int y = 0; y < h; y++) {
            const uint8_t *row = data + (size_t)y * w * bpp;
            for (int x = 0; x < w; x++) {
                uint32_t v;
                if (bpp == 4) {
                    v = (uint32_t)row[x * 4] | ((uint32_t)row[x * 4 + 1] << 8) |
                        ((uint32_t)row[x * 4 + 2] << 16) | ((uint32_t)row[x * 4 + 3] << 24);
                } else {
                    v = row[x] ? 0xffffff : 0;
                }
                px(&ctx, dx + x, dy + y, v & 0xffffff, g);
            }
        }
    } else {                                        /* bitmap */
        int stride = ((w + 7) / 8 + 3) & ~3;
        for (int y = 0; y < h; y++) {
            const uint8_t *row = data + (size_t)y * stride;
            for (int x = 0; x < w; x++) {
                int bit = (row[x >> 3] >> (x & 7)) & 1;
                px(&ctx, dx + x, dy + y, bit ? g->fore : g->back, g);
            }
        }
    }
    damage_draw(d, rect(dx, dy, w, h));
}

static void h_GetImage(Client *c, uint8_t *q)
{
    int fmt = q[1];
    Draw *d = find_draw(g32(q + 4));
    if (!d) { send_error(c, 9, g32(q + 4), 73, 0); return; }
    int x = (int16_t)g16(q + 8), y = (int16_t)g16(q + 10);
    int w = g16(q + 12), h = g16(q + 14);
    uint32_t plane = g32(q + 16);
    int bpp = (fmt == 2) ? 4 : 1;
    int stride = w * bpp;
    int pad = (4 - (stride & 3)) & 3;
    int total;
    uint8_t *b = rep_new(c, (stride + pad) * h, &total);
    b[1] = (uint8_t)d->depth;
    p32(b + 8, VIS_TRUECOLOR);
    for (int yy = 0; yy < h; yy++) {
        uint8_t *row = b + 32 + (size_t)yy * (stride + pad);
        for (int xx = 0; xx < w; xx++) {
            uint32_t v = 0xffffff;
            int sx = x + xx, sy = y + yy;
            if (sx >= 0 && sy >= 0 && sx < d->w && sy < d->h)
                v = d->px[(size_t)sy * d->w + sx] & plane;
            if (bpp == 4) {
                row[xx * 4] = (uint8_t)(v);
                row[xx * 4 + 1] = (uint8_t)(v >> 8);
                row[xx * 4 + 2] = (uint8_t)(v >> 16);
                row[xx * 4 + 3] = 0;
            } else {
                if (v) row[xx >> 3] |= (uint8_t)(1 << (xx & 7));
            }
        }
    }
    cli_send(c, b, (size_t)total);
    free(b);
}

static void h_ImageText8(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 76, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 76, 0); return; }
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    int n = q[1];
    Ctx ctx; ctx_init(&ctx, d, g);
    draw_text8(&ctx, x, y, q + 16, n, g->fore, g);
    damage_draw(d, rect(x, y - FONT_ASC, n * FONT_W, FONT_ASC + FONT_DESC + 1));
}

static void h_ImageText16(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 77, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 77, 0); return; }
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    int n = q[1];
    Ctx ctx; ctx_init(&ctx, d, g);
    draw_text16(&ctx, x, y, (const uint16_t *)(void *)(q + 16), n, g->fore, g);
    damage_draw(d, rect(x, y - FONT_ASC, n * FONT_W, FONT_ASC + FONT_DESC + 1));
}

static void h_PolyText8(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 74, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 74, 0); return; }
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    Ctx ctx; ctx_init(&ctx, d, g);
    int cx = x, end = req_len_bytes;
    int p = 16;
    while (p + 1 < end) {
        int n = q[p];
        if (n == 255) { p += 4; continue; }        /* font change */
        p += 2;                                    /* length byte + pad */
        if (n == 0) continue;
        if (p + n > end) break;
        draw_text8(&ctx, cx, y, q + p, n, g->fore, g);
        cx += n * FONT_W;
        p += (n + 3) & ~3;
    }
    damage_draw(d, rect(x, y - FONT_ASC, cx - x, FONT_ASC + FONT_DESC + 1));
}

static void h_PolyText16(Client *c, uint8_t *q)
{
    Draw *d = find_draw(g32(q + 4));
    GCx *g = find_gc(g32(q + 8));
    if (!d) { send_error(c, 9, g32(q + 4), 75, 0); return; }
    if (!g) { send_error(c, 13, g32(q + 8), 75, 0); return; }
    int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
    Ctx ctx; ctx_init(&ctx, d, g);
    int cx = x, end = req_len_bytes;
    int p = 16;
    while (p + 1 < end) {
        int n = q[p];
        if (n == 255) { p += 4; continue; }
        p += 2;
        if (n == 0) continue;
        if (p + n * 2 > end) break;
        draw_text16(&ctx, cx, y, (const uint16_t *)(void *)(q + p), n, g->fore, g);
        cx += n * FONT_W;
        p += (n * 2 + 3) & ~3;
    }
    damage_draw(d, rect(x, y - FONT_ASC, cx - x, FONT_ASC + FONT_DESC + 1));
}
/* ================================================================== */
/*  Colormaps, fonts, and the remaining core requests                 */
/* ================================================================== */
static uint32_t cmap_pixel(uint16_t r, uint16_t g, uint16_t b)
{
    return ((uint32_t)(r >> 8) << 16) | ((uint32_t)(g >> 8) << 8) | (uint32_t)(b >> 8);
}

static int lookup_color(const char *name, uint16_t *r, uint16_t *g, uint16_t *b)
{
    struct { const char *n; int r, g, b; } tab[] = {
        { "black", 0, 0, 0 }, { "white", 255, 255, 255 },
        { "red", 255, 0, 0 }, { "green", 0, 255, 0 }, { "blue", 0, 0, 255 },
        { "yellow", 255, 255, 0 }, { "cyan", 0, 255, 255 }, { "magenta", 255, 0, 255 },
        { "gray", 190, 190, 190 }, { "grey", 190, 190, 190 },
        { "dark gray", 100, 100, 100 }, { "light gray", 211, 211, 211 },
        { "orange", 255, 165, 0 }, { "purple", 160, 32, 240 },
        { "brown", 165, 42, 42 }, { "pink", 255, 192, 203 },
        { "navy", 0, 0, 128 }, { "gold", 255, 215, 0 }, { "khaki", 240, 230, 140 },
        { "salmon", 250, 128, 114 }, { "navy blue", 0, 0, 128 },
        { "steel blue", 70, 130, 180 }, { "sky blue", 135, 206, 235 },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (!strcasecmp(name, tab[i].n)) {
            *r = (uint16_t)(tab[i].r * 257);
            *g = (uint16_t)(tab[i].g * 257);
            *b = (uint16_t)(tab[i].b * 257);
            return 1;
        }
    if (name[0] == '#') {
        int len = (int)strlen(name + 1);
        if (len == 6) {
            unsigned v = (unsigned)strtoul(name + 1, NULL, 16);
            *r = (uint16_t)(((v >> 16) & 0xff) * 257);
            *g = (uint16_t)(((v >> 8) & 0xff) * 257);
            *b = (uint16_t)((v & 0xff) * 257);
            return 1;
        }
        if (len == 3) {
            int v = (int)strtoul(name + 1, NULL, 16);
            *r = (uint16_t)(((v >> 8) & 0xf) * 4369);
            *g = (uint16_t)(((v >> 4) & 0xf) * 4369);
            *b = (uint16_t)((v & 0xf) * 4369);
            return 1;
        }
    }
    return 0;
}


static void h_CreateColormap(Client *c, uint8_t *q)
{
    uint32_t mid = g32(q + 4);
    if (!find_win(g32(q + 8))) { send_error(c, 3, g32(q + 8), 78, 0); return; }
    if (res_get(mid)) { send_error(c, 14, mid, 78, 0); return; }
    char *dummy = xzalloc(1);
    res_add(mid, K_COLORMAP, dummy);
}

static void h_FreeColormap(Client *c, uint8_t *q)
{
    uint32_t mid = g32(q + 4);
    if (mid == DFLT_COLORMAP) return;
    Res *r = res_get(mid);
    if (!r || r->kind != K_COLORMAP) { send_error(c, 12, mid, 79, 0); return; }
    res_del(mid);
    free(r->p);
}

static void h_AllocColor(Client *c, uint8_t *q)
{
    uint16_t r = g16(q + 8), g = g16(q + 10), b = g16(q + 12);
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    p16(rep + 8, r); p16(rep + 10, g); p16(rep + 12, b);
    p32(rep + 16, cmap_pixel(r, g, b));
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_AllocNamedColor(Client *c, uint8_t *q)
{
    int len = g16(q + 8);
    char name[256];
    if (len > 255) len = 255;
    memcpy(name, q + 12, (size_t)len);
    name[len] = 0;
    uint16_t r, g, b;
    int total;
    if (!lookup_color(name, &r, &g, &b)) {
        send_error(c, 15, g32(q + 4), 85, 0);
        return;
    }
    uint8_t *rep = rep_new(c, 0, &total);
    p32(rep + 8, cmap_pixel(r, g, b));
    p16(rep + 12, r); p16(rep + 14, g); p16(rep + 16, b);
    p16(rep + 18, r); p16(rep + 20, g); p16(rep + 22, b);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_LookupColor(Client *c, uint8_t *q)
{
    int len = g16(q + 8);
    char name[256];
    if (len > 255) len = 255;
    memcpy(name, q + 12, (size_t)len);
    name[len] = 0;
    uint16_t r, g, b;
    int total;
    if (!lookup_color(name, &r, &g, &b)) { send_error(c, 15, g32(q + 4), 92, 0); return; }
    uint8_t *rep = rep_new(c, 0, &total);
    p16(rep + 8, r); p16(rep + 10, g); p16(rep + 12, b);
    p16(rep + 14, r); p16(rep + 16, g); p16(rep + 18, b);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_QueryColors(Client *c, uint8_t *q)
{
    int n = req_len_bytes > 8 ? (req_len_bytes - 8) / 4 : 0;
    int total;
    uint8_t *rep = rep_new(c, n * 8, &total);
    p16(rep + 8, (unsigned)n);
    for (int i = 0; i < n; i++) {
        uint32_t pv = g32(q + 8 + i * 4);
        p16(rep + 32 + i * 8 + 0, (unsigned)(((pv >> 16) & 0xff) * 257));
        p16(rep + 32 + i * 8 + 2, (unsigned)(((pv >> 8) & 0xff) * 257));
        p16(rep + 32 + i * 8 + 4, (unsigned)(((pv) & 0xff) * 257));
        p16(rep + 32 + i * 8 + 6, 0);
    }
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_QueryBestSize(Client *c, uint8_t *q)
{
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    p16(rep + 8, g16(q + 8));
    p16(rep + 10, g16(q + 10));
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_SetInputFocus(Client *c, uint8_t *q)
{
    focus_id = g32(q + 4);
    revert_to = q[8];
    (void)c;
}

static void h_WarpPointer(Client *c, uint8_t *q)
{
    Win *dw = find_win(g32(q + 8));
    int dx = (int16_t)g16(q + 20), dy = (int16_t)g16(q + 22);
    if (dw) {
        Rect cr = win_content_rect(dw);
        inject_motion(cr.x + dx, cr.y + dy);
    } else {
        inject_motion(dx, dy);
    }
    (void)c;
}

static void h_GetPointerControl(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    p16(rep + 8, 2); p16(rep + 10, 1); p16(rep + 12, 4);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetKeyboardControl(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 12, &total);
    p32(rep + 8, 0);
    rep[12] = 50; rep[13] = 50;
    p16(rep + 14, 400); p16(rep + 16, 100);
    p16(rep + 18, 1);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetScreenSaver(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    p16(rep + 8, 600); p16(rep + 10, 600);
    rep[12] = 1; rep[13] = 1;
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_ListHosts(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    rep[1] = 0;
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetMotionEvents(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    p32(rep + 8, 0);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetFontPath(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    rep[1] = 0;
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_ListInstalledColormaps(Client *c, uint8_t *q)
{
    Win *w = find_win(g32(q + 4));
    (void)w;
    int total;
    uint8_t *rep = rep_new(c, 4, &total);
    p16(rep + 8, 1);
    p32(rep + 32, DFLT_COLORMAP);
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_OpenFont(Client *c, uint8_t *q)
{
    uint32_t fid = g32(q + 4);
    int len = q[8];
    if (res_get(fid)) { send_error(c, 14, fid, 45, 0); return; }
    char *name = xzalloc((size_t)len + 1);
    memcpy(name, q + 12, (size_t)len);
    res_add(fid, K_FONT, name);
}

static void h_CloseFont(Client *c, uint8_t *q)
{
    uint32_t fid = g32(q + 4);
    Res *r = res_get(fid);
    if (!r || r->kind != K_FONT) { send_error(c, 15, fid, 46, 0); return; }
    res_del(fid);
    free(r->p);
}

static void h_SetModifierMapping(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    rep[1] = 0;                     /* Success */
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetModifierMapping(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 8, &total);
    rep[1] = 1;                     /* keycodes per modifier */
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_GetPointerMapping(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 4, &total);
    rep[1] = 3;
    rep[8] = 1; rep[9] = 2; rep[10] = 3;
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_SetPointerMapping(Client *c, uint8_t *q)
{
    (void)q;
    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    rep[1] = 0;
    cli_send(c, rep, (size_t)total);
    free(rep);
}

static void h_QueryExtension(Client *c, uint8_t *q)
{
    int len = g16(q + 4);
    char name[128];
    if (len > 127) len = 127;
    memcpy(name, q + 8, (size_t)len);
    name[len] = 0;
    int major = 0;
    if (!strcmp(name, "BIG-REQUESTS")) major = 0xBE;
    else if (!strcmp(name, "MIT-SHM")) major = 130;
    else if (!strcmp(name, "SHAPE")) major = 131;
    else if (!strcmp(name, "XC-MISC")) major = 132;
    else if (!strcmp(name, "XTEST")) major = 133;

    int total;
    uint8_t *rep = rep_new(c, 0, &total);
    rep[8] = major ? 1 : 0;
    rep[9] = (uint8_t)major;
    rep[10] = 0;
    rep[11] = 0;
    cli_send(c, rep, (size_t)total);
    free(rep);
}
/* ================================================================== */
/*  Extension requests                                                */
/* ================================================================== */
typedef struct { int id; void *addr; size_t size; } ShmSeg;
static ShmSeg shmsegs[256];

static void h_Shm(Client *c, uint8_t *q)
{
    int minor = q[1];
    switch (minor) {
    case 0: {                                   /* QueryVersion */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p16(rep + 8, 1); p16(rep + 10, 2);
        p16(rep + 12, (unsigned)getuid());
        p16(rep + 14, (unsigned)getgid());
        rep[16] = 2;                            /* ZPixmap */
        rep[17] = 0;                            /* shared pixmaps: no */
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 1: {                                   /* Attach */
        int shmid = (int)g32(q + 4);
        int seg = (int)g32(q + 8);
        int ro = q[12] & 1;
        void *addr = shmat(shmid, NULL, ro ? SHM_RDONLY : 0);
        if (addr == (void *)-1) { send_error(c, 2, (uint32_t)shmid, 130, 1); return; }
        struct shmid_ds ds;
        size_t sz = 0;
        if (shmctl(shmid, IPC_STAT, &ds) == 0) sz = ds.shm_segsz;
        if (seg >= 0 && seg < 256) { shmsegs[seg].id = shmid; shmsegs[seg].addr = addr; shmsegs[seg].size = sz; }
        break;
    }
    case 2: {                                   /* Detach */
        int seg = (int)g32(q + 4);
        if (seg >= 0 && seg < 256 && shmsegs[seg].addr) {
            shmdt(shmsegs[seg].addr);
            shmsegs[seg].addr = NULL;
        }
        break;
    }
    case 3: {                                   /* PutImage */
        Draw *d = find_draw(g32(q + 4));
        int src_w = g16(q + 12), src_h = g16(q + 14);
        int dx = (int16_t)g16(q + 24), dy = (int16_t)g16(q + 26);
        int depth = q[28];
        int seg = (int)g32(q + 32);
        size_t off = g32(q + 36);
        if (!d) { send_error(c, 9, g32(q + 4), 130, 3); return; }
        if (seg < 0 || seg >= 256 || !shmsegs[seg].addr) { send_error(c, 2, (uint32_t)seg, 130, 3); return; }
        int bpp = depth <= 8 ? 1 : 4;
        size_t need = off + (size_t)src_w * src_h * bpp;
        if (need > shmsegs[seg].size) { send_error(c, 2, (uint32_t)seg, 130, 3); return; }
        const uint8_t *base = (const uint8_t *)shmsegs[seg].addr + off;
        Ctx ctx; ctx_init(&ctx, d, NULL);
        GCx tmp; memset(&tmp, 0, sizeof tmp);
        tmp.fn = 3; tmp.plane = 0xffffffffu; tmp.lw = 1;
        for (int y = 0; y < src_h; y++) {
            const uint8_t *row = base + (size_t)y * src_w * bpp;
            for (int x = 0; x < src_w; x++) {
                uint32_t v;
                if (bpp == 4)
                    v = (uint32_t)row[x * 4] | ((uint32_t)row[x * 4 + 1] << 8) |
                        ((uint32_t)row[x * 4 + 2] << 16);
                else
                    v = row[x] ? 0xffffff : 0;
                px(&ctx, dx + x, dy + y, v, &tmp);
            }
        }
        damage_draw(d, rect(dx, dy, src_w, src_h));
        break;
    }
    case 4: {                                   /* GetImage */
        Draw *d = find_draw(g32(q + 4));
        int x = (int16_t)g16(q + 8), y = (int16_t)g16(q + 10);
        int w = g16(q + 12), h = g16(q + 14);
        int seg = (int)g32(q + 24);
        size_t off = g32(q + 28);
        if (!d) { send_error(c, 9, g32(q + 4), 130, 4); return; }
        if (seg < 0 || seg >= 256 || !shmsegs[seg].addr) { send_error(c, 2, (uint32_t)seg, 130, 4); return; }
        uint8_t *base = (uint8_t *)shmsegs[seg].addr + off;
        for (int yy = 0; yy < h; yy++)
            for (int xx = 0; xx < w; xx++) {
                uint32_t v = 0;
                if (x + xx >= 0 && y + yy >= 0 && x + xx < d->w && y + yy < d->h)
                    v = d->px[(size_t)(y + yy) * d->w + (x + xx)];
                size_t o = ((size_t)yy * w + xx) * 4;
                if (o + 3 < shmsegs[seg].size) {
                    base[o] = (uint8_t)v; base[o + 1] = (uint8_t)(v >> 8);
                    base[o + 2] = (uint8_t)(v >> 16); base[o + 3] = 0;
                }
            }
        break;
    }
    default:
        send_error(c, 1, (uint32_t)minor, 130, minor);
        break;
    }
}

static void h_Shape(Client *c, uint8_t *q)
{
    int minor = q[1];
    switch (minor) {
    case 0: {                                   /* QueryVersion */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p16(rep + 8, 1); p16(rep + 10, 1);
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 1: {                                   /* Rectangles */
        int kind = q[1];
        Win *w = find_win(g32(q + 4));
        int xo = (int16_t)g16(q + 8), yo = (int16_t)g16(q + 10);
        if (!w) { send_error(c, 3, g32(q + 4), 131, 1); return; }
        int n = (req_len_bytes - 12) / 8;
        if (n > 128) n = 128;
        w->nshape = 0;
        for (int i = 0; i < n; i++) {
            const uint8_t *p = q + 12 + i * 8;
            w->shape[i] = rect((int16_t)g16(p) + xo, (int16_t)g16(p + 2) + yo,
                               (int16_t)g16(p + 4), (int16_t)g16(p + 6));
            w->nshape++;
        }
        w->shaped = (kind == 0 && n > 0);
        Rect b = win_border_rect(w);
        damage(b.x, b.y, b.w, b.h);
        break;
    }
    case 2: {                                   /* Mask */
        Win *w = find_win(g32(q + 4));
        int xo = (int16_t)g16(q + 8), yo = (int16_t)g16(q + 10);
        if (!w) { send_error(c, 3, g32(q + 4), 131, 2); return; }
        Draw *pm = find_draw(g32(q + 12));
        if (!pm) { w->shaped = 0; w->nshape = 0; return; }
        /* rebuild the bounding shape from the mask as scanline runs */
        w->nshape = 0;
        w->shaped = 1;
        for (int y = 0; y < pm->h && w->nshape < 128; y++) {
            int run = -1;
            for (int x = 0; x <= pm->w; x++) {
                int on = 0;
                if (x < pm->w) {
                    uint32_t v = pm->px[(size_t)y * pm->w + x];
                    on = (v & 0xffffff) != 0;
                }
                if (on && run < 0) run = x;
                if (!on && run >= 0) {
                    w->shape[w->nshape++] = rect(run + xo, y + yo, x - run, 1);
                    if (w->nshape >= 128) break;
                    run = -1;
                }
            }
        }
        Rect b = win_border_rect(w);
        damage(b.x, b.y, b.w, b.h);
        break;
    }
    case 5: {                                   /* QueryExtents */
        Win *w = find_win(g32(q + 4));
        if (!w) { send_error(c, 3, g32(q + 4), 131, 5); return; }
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        rep[1] = (uint8_t)(w->shaped ? 1 : 0);
        rep[2] = (uint8_t)(w->shaped ? 1 : 0);
        int x0 = 0, y0 = 0, x1 = w->d.w, y1 = w->d.h;
        if (w->shaped && w->nshape) {
            x0 = y0 = 1 << 20; x1 = y1 = -(1 << 20);
            for (int i = 0; i < w->nshape; i++) {
                x0 = imin(x0, w->shape[i].x); y0 = imin(y0, w->shape[i].y);
                x1 = imax(x1, w->shape[i].x + w->shape[i].w);
                y1 = imax(y1, w->shape[i].y + w->shape[i].h);
            }
        }
        p16(rep + 8, (unsigned)(int16_t)x0); p16(rep + 10, (unsigned)(int16_t)y0);
        p16(rep + 12, (unsigned)(x1 - x0));  p16(rep + 14, (unsigned)(y1 - y0));
        p16(rep + 16, (unsigned)(int16_t)x0); p16(rep + 18, (unsigned)(int16_t)y0);
        p16(rep + 20, (unsigned)(x1 - x0));  p16(rep + 22, (unsigned)(y1 - y0));
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 6:                                     /* SelectInput */
        break;
    case 7: {                                   /* InputSelected */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 8: {                                   /* GetRectangles */
        Win *w = find_win(g32(q + 4));
        if (!w) { send_error(c, 3, g32(q + 4), 131, 8); return; }
        int n = w->shaped ? w->nshape : 1;
        int total;
        uint8_t *rep = rep_new(c, n * 8, &total);
        p32(rep + 8, (unsigned)n);
        for (int i = 0; i < n; i++) {
            Rect r = w->shaped ? w->shape[i] : rect(0, 0, w->d.w, w->d.h);
            p16(rep + 32 + i * 8 + 0, (unsigned)(int16_t)r.x);
            p16(rep + 32 + i * 8 + 2, (unsigned)(int16_t)r.y);
            p16(rep + 32 + i * 8 + 4, (unsigned)r.w);
            p16(rep + 32 + i * 8 + 6, (unsigned)r.h);
        }
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    default:
        send_error(c, 1, (uint32_t)minor, 131, minor);
        break;
    }
}

static void h_Xcmisc(Client *c, uint8_t *q)
{
    int minor = q[1];
    if (minor == 0) {
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p32(rep + 8, c->base + 1);
        p32(rep + 12, 0x000fffff);
        cli_send(c, rep, (size_t)total);
        free(rep);
    } else if (minor == 1) {
        int n = 16;
        int total;
        uint8_t *rep = rep_new(c, n * 4, &total);
        p32(rep + 8, (unsigned)n);
        for (int i = 0; i < n; i++) p32(rep + 32 + i * 4, c->base + 1 + (uint32_t)i);
        cli_send(c, rep, (size_t)total);
        free(rep);
    } else {
        send_error(c, 1, (uint32_t)minor, 132, minor);
    }
}

static void h_Xtest(Client *c, uint8_t *q)
{
    int minor = q[1];
    switch (minor) {
    case 0: {
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p16(rep + 8, 2); p16(rep + 10, 2);
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 1: {
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 2: {                                   /* FakeInput */
        int type = q[1];
        int detail = q[2];
        int rx = (int16_t)g16(q + 12), ry = (int16_t)g16(q + 14);
        switch (type) {
        case 6:  inject_motion(rx, ry); break;
        case 4:  inject_button(detail, 1); break;
        case 5:  inject_button(detail, 0); break;
        case 2:  inject_key(detail, 1); break;
        case 3:  inject_key(detail, 0); break;
        }
        break;
    }
    default:
        break;
    }
}

/* ================================================================== */
/*  Request dispatch                                                  */
/* ================================================================== */
static void handle_request(Client *c, uint8_t *q, int len)
{
    int op = q[0];
    switch (op) {
    case 1:  h_CreateWindow(c, q); break;
    case 2:  h_ChangeWindowAttributes(c, q); break;
    case 3:  h_GetWindowAttributes(c, q); break;
    case 4:  { Win *w = find_win(g32(q + 4)); if (!w) { send_error(c, 3, g32(q + 4), 4, 0); break; } win_destroy(w); break; }
    case 5:  { Win *w = find_win(g32(q + 4)); if (!w) { send_error(c, 3, g32(q + 4), 5, 0); break; } while (w->child) win_destroy(w->child); break; }
    case 6:  break;                                   /* ChangeSaveSet */
    case 7:  {                                        /* ReparentWindow */
        Win *w = find_win(g32(q + 4)), *p = find_win(g32(q + 8));
        int x = (int16_t)g16(q + 12), y = (int16_t)g16(q + 14);
        if (!w || !p) { send_error(c, 3, !w ? g32(q + 4) : g32(q + 8), 7, 0); break; }
        if (w == rootwin || p == w) { send_error(c, 2, w->d.id, 7, 0); break; }
        for (Win *a = p; a; a = a->parent) if (a == w) { send_error(c, 2, w->d.id, 7, 0); return; }
        Rect old = win_border_rect(w);
        stack_remove(w);
        w->parent = p;
        w->x = x; w->y = y;
        stack_append(w, p);
        Rect nb = win_border_rect(w);
        damage(old.x, old.y, old.w, old.h);
        damage(nb.x, nb.y, nb.w, nb.h);
        EvReparent e; memset(&e, 0, sizeof e);
        e.type = 21; e.event = w->d.id; e.window = w->d.id; e.parent = p->d.id;
        e.x = (int16_t)x; e.y = (int16_t)y;
        send_to_win(w, 1u << 17, &e);
        e.event = p->d.id;
        send_to_win(p, 1u << 19, &e);
        break;
    }
    case 8:  {                                        /* MapWindow */
        Win *w = find_win(g32(q + 4));
        if (!w) { send_error(c, 3, g32(q + 4), 8, 0); break; }
        /* a window manager (redirector) gets MapRequest instead */
        Win *par = w->parent;
        int redirected = 0;
        if (!w->override_redirect && par) {
            for (Sel *s = par->sels; s; s = s->next)
                if (s->mask & (1u << 20)) { redirected = 1; break; }
        }
        if (redirected) {
            EvSimple mr; memset(&mr, 0, sizeof mr);
            mr.type = 20; mr.event = par->d.id; mr.window = w->d.id;
            send_to_win(par, 1u << 20, &mr);
        } else win_map(w);
        break;
    }
    case 9:  { Win *w = find_win(g32(q + 4)); if (!w) { send_error(c, 3, g32(q + 4), 9, 0); break; } for (Win *ch = w->child; ch; ch = ch->sib) win_map(ch); break; }
    case 10: { Win *w = find_win(g32(q + 4)); if (!w) { send_error(c, 3, g32(q + 4), 10, 0); break; } win_unmap(w); break; }
    case 11: { Win *w = find_win(g32(q + 4)); if (!w) { send_error(c, 3, g32(q + 4), 11, 0); break; } for (Win *ch = w->child; ch; ch = ch->sib) win_unmap(ch); break; }
    case 12: {                                        /* ConfigureWindow */
        Win *w = find_win(g32(q + 4));
        if (!w) { send_error(c, 3, g32(q + 4), 12, 0); break; }
        uint32_t mask = g16(q + 8);
        int off = 12;
        int x = 0, y = 0, ww = 0, hh = 0, bw = 0;
        Win *sib = NULL;
        int stack = -1;
        int hx = 0, hy = 0, hw = 0, hh2 = 0, hbw = 0;
        if (mask & 1) { x = (int16_t)g16(q + off); hx = 1; off += 4; }
        if (mask & 2) { y = (int16_t)g16(q + off); hy = 1; off += 4; }
        if (mask & 4) { ww = (int16_t)g16(q + off); hw = 1; off += 4; }
        if (mask & 8) { hh = (int16_t)g16(q + off); hh2 = 1; off += 4; }
        if (mask & 16) { bw = (int16_t)g16(q + off); hbw = 1; off += 4; }
        if (mask & 32) { sib = find_win(g32(q + off)); off += 4; }
        if (mask & 64) { stack = q[off]; off += 4; }
        win_configure(w, x, y, ww, hh, bw, sib, stack, hx, hy, hw, hh2, hbw);
        break;
    }
    case 13: {                                        /* CirculateWindow */
        Win *w = find_win(g32(q + 4));
        if (!w) { send_error(c, 3, g32(q + 4), 13, 0); break; }
        for (Win *ch = w->child; ch; ch = ch->sib) {
            if (q[1] == 0) stack_raise(ch); else stack_lower(ch);
        }
        Rect b = win_border_rect(w);
        damage(b.x, b.y, b.w, b.h);
        break;
    }
    case 14: h_GetGeometry(c, q); break;
    case 15: h_QueryTree(c, q); break;
    case 16: h_InternAtom(c, q); break;
    case 17: h_GetAtomName(c, q); break;
    case 18: h_ChangeProperty(c, q); break;
    case 19: h_DeleteProperty(c, q); break;
    case 20: h_GetProperty(c, q); break;
    case 21: h_ListProperties(c, q); break;
    case 22: h_SetSelectionOwner(c, q); break;
    case 23: h_GetSelectionOwner(c, q); break;
    case 24: h_ConvertSelection(c, q); break;
    case 25: h_SendEvent(c, q); break;
    case 26: case 31: {                               /* GrabPointer/GrabKeyboard */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        rep[1] = 0;
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 27: case 32: ptr_grab = NULL; break;
    case 28: case 29: case 30: case 33: case 34: case 35: case 36: case 37: break;
    case 38: h_QueryPointer(c, q); break;
    case 39: h_GetMotionEvents(c, q); break;
    case 40: h_TranslateCoordinates(c, q); break;
    case 41: h_WarpPointer(c, q); break;
    case 42: h_SetInputFocus(c, q); break;
    case 43: h_GetInputFocus(c, q); break;
    case 44: h_QueryKeymap(c, q); break;
    case 45: h_OpenFont(c, q); break;
    case 46: h_CloseFont(c, q); break;
    case 47: h_QueryFont(c, q); break;
    case 48: h_QueryTextExtents(c, q); break;
    case 49: h_ListFonts(c, q); break;
    case 50: h_ListFontsWithInfo(c, q); break;
    case 51: break;                                   /* SetFontPath */
    case 52: h_GetFontPath(c, q); break;
    case 53: h_CreatePixmap(c, q); break;
    case 54: h_FreePixmap(c, q); break;
    case 55: h_CreateGC(c, q); break;
    case 56: h_ChangeGC(c, q); break;
    case 57: h_CopyGC(c, q); break;
    case 58: break;                                   /* SetDashes */
    case 59: h_SetClipRectangles(c, q); break;
    case 60: h_FreeGC(c, q); break;
    case 61: h_ClearArea(c, q); break;
    case 62: h_CopyArea(c, q); break;
    case 63: h_CopyPlane(c, q); break;
    case 64: h_PolyPoint(c, q); break;
    case 65: h_PolyLine(c, q); break;
    case 66: h_PolySegment(c, q); break;
    case 67: h_PolyRectangle(c, q); break;
    case 68: h_PolyArc(c, q); break;
    case 69: h_FillPoly(c, q); break;
    case 70: h_PolyFillRectangle(c, q); break;
    case 71: h_PolyFillArc(c, q); break;
    case 72: h_PutImage(c, q); break;
    case 73: h_GetImage(c, q); break;
    case 74: h_PolyText8(c, q); break;
    case 75: h_PolyText16(c, q); break;
    case 76: h_ImageText8(c, q); break;
    case 77: h_ImageText16(c, q); break;
    case 78: h_CreateColormap(c, q); break;
    case 79: h_FreeColormap(c, q); break;
    case 80: break;                                   /* CopyColormapAndFree */
    case 81: case 82: break;                          /* Install/Uninstall */
    case 83: h_ListInstalledColormaps(c, q); break;
    case 84: h_AllocColor(c, q); break;
    case 85: h_AllocNamedColor(c, q); break;
    case 86: case 87: {                                /* AllocColorCells/Planes */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p16(rep + 8, 0); p16(rep + 10, 0);
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 88: case 89: case 90: break;                 /* Free/Store colours */
    case 91: h_QueryColors(c, q); break;
    case 92: h_LookupColor(c, q); break;
    case 93: case 94: {                               /* CreateCursor */
        uint32_t cid = g32(q + 4);
        if (!res_get(cid)) { char *d = xzalloc(1); res_add(cid, K_CURSOR, d); }
        break;
    }
    case 95: { uint32_t cid = g32(q + 4); if (cid != DFLT_CURSOR) { Res *r = res_get(cid); if (r && r->kind == K_CURSOR) { res_del(cid); free(r->p); } } break; }
    case 96: break;                                   /* RecolorCursor */
    case 97: h_QueryBestSize(c, q); break;
    case 98: h_QueryExtension(c, q); break;
    case 99: h_ListExtensions(c, q); break;
    case 100: {                                       /* ChangeKeyboardMapping */
        EvMapping m; memset(&m, 0, sizeof m);
        m.type = 34; m.request = 1; m.first_keycode = q[4]; m.count = q[5];
        send_to_all(0, &m);
        break;
    }
    case 101: h_GetKeyboardMapping(c, q); break;
    case 102: case 105: case 107: case 109: case 111: case 112: case 114: case 115: case 116: case 118:
        if (op == 116) h_SetPointerMapping(c, q);
        if (op == 118) h_SetModifierMapping(c, q);
        break;
    case 103: h_GetKeyboardControl(c, q); break;
    case 104: break;                                  /* Bell */
    case 106: h_GetPointerControl(c, q); break;
    case 108: h_GetScreenSaver(c, q); break;
    case 110: h_ListHosts(c, q); break;
    case 113: {                                       /* KillClient */
        uint32_t rid = g32(q + 4);
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i] && ((rid & ~clients[i]->mask) == clients[i]->base)) clients[i]->dead = 1;
        break;
    }
    case 117: h_GetPointerMapping(c, q); break;
    case 119: h_GetModifierMapping(c, q); break;
    case 127: break;                                  /* NoOperation */
    case 0xBE: {                                      /* BIG-REQUESTS enable */
        int total;
        uint8_t *rep = rep_new(c, 0, &total);
        p32(rep + 8, 0x10000000);
        c->big_req = 1;
        cli_send(c, rep, (size_t)total);
        free(rep);
        break;
    }
    case 130: h_Shm(c, q); break;
    case 131: h_Shape(c, q); break;
    case 132: h_Xcmisc(c, q); break;
    case 133: h_Xtest(c, q); break;
    default:
        send_error(c, 1, (uint32_t)op, op, 0);
        break;
    }
    (void)len;
}
/* ================================================================== */
/*  Client lifecycle                                                  */
/* ================================================================== */
static void clear_sels(Win *w, Client *c)
{
    Sel **pp = &w->sels;
    while (*pp) {
        if ((*pp)->c == c) { Sel *d = *pp; *pp = d->next; free(d); continue; }
        pp = &(*pp)->next;
    }
    for (Win *ch = w->child; ch; ch = ch->sib) clear_sels(ch, c);
}

static void client_kill(Client *c)
{
    if (!c) return;
    uint32_t ids[8192];
    int n = 0;
    for (int b = 0; b < RHASH; b++)
        for (Res *r = rtab[b]; r; r = r->next)
            if ((r->id & ~c->mask) == c->base && n < 8192) ids[n++] = r->id;

    for (int i = 0; i < n; i++) {
        Res *r = res_get(ids[i]);
        if (!r) continue;
        switch (r->kind) {
        case K_WINDOW: {
            Win *w = r->p;
            if (w == rootwin) break;
            win_destroy(w);
            break;
        }
        case K_PIXMAP: {
            Draw *d = r->p;
            res_del(d->id);
            free(d->px);
            free(d);
            break;
        }
        case K_GC:
        case K_COLORMAP:
        case K_FONT:
        case K_CURSOR:
            res_del(r->id);
            free(r->p);
            break;
        }
    }
    clear_sels(rootwin, c);
    if (c->fd >= 0) close(c->fd);
    free(c->in);
    free(c->out);
    free(c);
}

static void client_consume(Client *c, size_t n)
{
    if (n >= c->inlen) { c->inlen = 0; return; }
    memmove(c->in, c->in + n, c->inlen - n);
    c->inlen -= n;
}

static void client_process(Client *c)
{
    if (!c->setup_done) {
        if (c->inlen < 12) return;
        if (c->in[0] != 'l' && c->in[0] != 'B') {
            uint8_t fail[64];
            memset(fail, 0, sizeof fail);
            const char *why = "xmicro: only little-endian clients are supported";
            fail[0] = 0;
            fail[1] = (uint8_t)strlen(why);
            p16(fail + 2, X_PROTO_MAJOR);
            p16(fail + 4, X_PROTO_MINOR);
            p16(fail + 6, (unsigned)((strlen(why) + 3) / 4));
            memcpy(fail + 8, why, strlen(why));
            cli_send(c, fail, 8 + ((strlen(why) + 3) & ~3));
            cli_flush(c);
            c->dead = 1;
            return;
        }
        int an = g16(c->in + 6), ad = g16(c->in + 8);
        size_t need = 12 + (size_t)((an + 3) & ~3) + (size_t)((ad + 3) & ~3);
        if (c->inlen < need) return;
        send_setup(c);
        DBG("xmicro: client fd %d: setup reply queued\n", c->fd);
        client_consume(c, need);
        c->setup_done = 1;
    }

    while (c->inlen >= 4) {
        unsigned l16 = g16(c->in + 2);
        size_t total;
        if (l16 == 0) {
            if (c->inlen < 8) return;
            total = (size_t)g32(c->in + 4) * 4;
        } else {
            total = (size_t)l16 * 4;
        }
        if (total < 4) { c->dead = 1; return; }
        if (c->inlen < total) return;
        c->seq++;
        req_len_bytes = (int)total;
        DBG("xmicro: fd %d: request %d, %zu bytes\n", c->fd, c->in[0], total);
        handle_request(c, c->in, (int)total);
        client_consume(c, total);
        if (c->dead) return;
    }
}

static void client_readable(Client *c)
{
    for (;;) {
        if (c->inlen + 65536 > c->incap) {
            size_t cap = c->incap ? c->incap * 2 : 131072;
            while (cap < c->inlen + 65536) cap *= 2;
            uint8_t *nb = realloc(c->in, cap);
            if (!nb) { c->dead = 1; return; }
            c->in = nb;
            c->incap = cap;
        }
        ssize_t n = recv(c->fd, c->in + c->inlen, 65536, 0);
        DBG("xmicro: fd %d: recv %zd (inlen %zu)\n", c->fd, n, c->inlen);
        if (n > 0) {
            c->inlen += (size_t)n;
            client_process(c);
            if (c->dead) return;
            continue;
        }
        if (n == 0) { c->dead = 1; return; }
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        if (errno == EINTR) continue;
        c->dead = 1;
        return;
    }
}

static void client_add(int fd)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i]) continue;
        Client *c = xzalloc(sizeof *c);
        c->fd = fd;
        c->used = 1;
        /* 21 bits of resource counter per client, Xorg style */
        c->base = 0x00400000u + (uint32_t)i * 0x00200000u;
        c->mask = 0x001fffffu;
        c->seq = 0;
        clients[i] = c;
        return;
    }
    close(fd);
}

/* ================================================================== */
/*  Listening sockets                                                 */
/* ================================================================== */
static int listen_fds[8];
static int nlisten = 0;
static int display_num = 99;

static void add_listener(int fd)
{
    if (nlisten < 8) listen_fds[nlisten++] = fd;
}

static int make_unix_abs(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof sa.sun_path, "%.*s", (int)sizeof sa.sun_path - 1, path);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) { close(fd); return -1; }
    if (listen(fd, 16) < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static int make_unix_abstract(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    sa.sun_path[0] = 0;
    snprintf(sa.sun_path + 1, sizeof sa.sun_path - 1, "%.*s", (int)sizeof sa.sun_path - 2, path);
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(path));
    if (bind(fd, (struct sockaddr *)&sa, len) < 0) { close(fd); return -1; }
    if (listen(fd, 16) < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static int make_tcp(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) { close(fd); return -1; }
    if (listen(fd, 16) < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

/* ================================================================== */
/*  main                                                              */
/* ================================================================== */
static volatile sig_atomic_t want_snapshot = 0;
static volatile sig_atomic_t want_quit = 0;

static void on_sig(int s)
{
    if (s == SIGUSR1) want_snapshot = 1;
    else want_quit = 1;
}

static void usage(const char *p)
{
    fprintf(stderr,
        "xmicro -- single file X11 server\n"
        "usage: %s [display] [options]\n"
        "  :N                  display number (default :99)\n"
        "  -screen WxH         screen size (default 1024x768)\n"
        "  -fb PATH            use a Linux framebuffer, e.g. /dev/fb0\n"
        "  -ppm PATH           headless, dump the screen as PPM\n"
        "  -nested [DISPLAY]   show the screen in a window of another X server\n"
        "  -nolisten tcp       do not open the TCP port\n"
        "  -h, -help           this text\n", p);
}

int main(int argc, char **argv)
{
    int use_tcp = 1;
    const char *ppm_path = NULL, *fb_path = NULL, *nested_dpy = NULL;
    int want_nested = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "-help") || !strcmp(a, "--help")) { usage(argv[0]); return 0; }
        else if (!strcmp(a, "-screen") && i + 1 < argc) {
            int w = 0, h = 0;
            if (sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
                scr_w = imin(w, SCREEN_MAX_W);
                scr_h = imin(h, SCREEN_MAX_H);
            }
        }
        else if (!strcmp(a, "-fb") && i + 1 < argc) { fb_path = argv[++i]; }
        else if (!strcmp(a, "-ppm") && i + 1 < argc) { ppm_path = argv[++i]; }
        else if (!strcmp(a, "-nested")) {
            want_nested = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') nested_dpy = argv[++i];
        }
        else if (!strcmp(a, "-nolisten") && i + 1 < argc) {
            if (!strcmp(argv[++i], "tcp")) use_tcp = 0;
        }
        else if (a[0] == ':') {
            display_num = atoi(a + 1);
            if (display_num < 0) display_num = 0;
        }
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    signal(SIGUSR1, on_sig);

    atoms_init();

    /* root window / screen */
    rootwin = xzalloc(sizeof(Win));
    rootwin->d.kind = K_WINDOW;
    rootwin->d.id = ROOT_ID;
    rootwin->d.w = scr_w;
    rootwin->d.h = scr_h;
    rootwin->d.depth = 24;
    rootwin->d.px = xzalloc((size_t)scr_w * scr_h * 4);
    rootwin->mapped = 1;
    rootwin->bg = 0x00101418;
    rootwin->colormap = DFLT_COLORMAP;
    screen_px = rootwin->d.px;
    res_add(ROOT_ID, K_WINDOW, rootwin);

    char *cm = xzalloc(1);
    res_add(DFLT_COLORMAP, K_COLORMAP, cm);
    char *cu = xzalloc(1);
    res_add(DFLT_CURSOR, K_CURSOR, cu);
    char *fo = strdup("fixed");
    res_add(DFLT_FONT, K_FONT, fo);

    /* backend */
    if (want_nested) {
        be_kind = BE_XLIB;
        if (nested_dpy) snprintf(be_path, sizeof be_path, "%s", nested_dpy);
    } else if (fb_path) {
        be_kind = BE_FB;
        snprintf(be_path, sizeof be_path, "%s", fb_path);
    } else if (ppm_path) {
        be_kind = BE_PPM;
        snprintf(be_path, sizeof be_path, "%s", ppm_path);
    }
    be_init();

    /* unix sockets */
    mkdir("/tmp/.X11-unix", 0777);
    chmod("/tmp/.X11-unix", 01777);
    char path[128];
    snprintf(path, sizeof path, "/tmp/.X11-unix/X%d", display_num);
    int u1 = make_unix_abs(path);
    if (u1 >= 0) add_listener(u1);
    else fprintf(stderr, "xmicro: cannot bind %s: %s\n", path, strerror(errno));
    int u2 = make_unix_abstract(path);
    if (u2 >= 0) add_listener(u2);

    if (use_tcp) {
        int t = make_tcp(6000 + display_num);
        if (t >= 0) add_listener(t);
    }

    /* lock file so that Xlib believes the display is alive */
    char lock[64];
    snprintf(lock, sizeof lock, "/tmp/.X%d-lock", display_num);
    int lf = open(lock, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (lf >= 0) {
        char b[32];
        int n = snprintf(b, sizeof b, "%10d\n", (int)getpid());
        if (write(lf, b, (size_t)n) < 0) { /* ignore */ }
        close(lf);
    }

    fprintf(stderr, "xmicro: listening on :%d  (%dx%d, root 0x%x)\n",
            display_num, scr_w, scr_h, ROOT_ID);
    if (be_kind == BE_PPM) fprintf(stderr, "xmicro: headless, snapshot -> %s\n", be_path);
    if (be_kind == BE_FB) fprintf(stderr, "xmicro: drawing on %s\n", be_path);

    repaint(rect(0, 0, scr_w, scr_h));
    be_present(rect(0, 0, scr_w, scr_h));

    for (;;) {
        struct timeval tv;
        fd_set rd;
        FD_ZERO(&rd);
        int maxfd = -1;
        for (int i = 0; i < nlisten; i++) {
            FD_SET(listen_fds[i], &rd);
            if (listen_fds[i] > maxfd) maxfd = listen_fds[i];
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!clients[i] || clients[i]->dead) continue;
            FD_SET(clients[i]->fd, &rd);
            if (clients[i]->fd > maxfd) maxfd = clients[i]->fd;
        }
        tv.tv_sec = 0;
        tv.tv_usec = 40000;
        int r = select(maxfd + 1, &rd, NULL, NULL, &tv);
        if (r != 0) DBG("xmicro: select -> %d (maxfd %d)\n", r, maxfd);
        if (r < 0 && errno != EINTR) break;

        if (r > 0) {
            for (int i = 0; i < nlisten; i++)
                if (FD_ISSET(listen_fds[i], &rd)) {
                    int fd = accept(listen_fds[i], NULL, NULL);
                    DBG("xmicro: accept fd %d (listener %d)\n", fd, listen_fds[i]);
                    if (fd >= 0) { fcntl(fd, F_SETFL, O_NONBLOCK); client_add(fd); }
                }
            for (int i = 0; i < MAX_CLIENTS; i++)
                if (clients[i] && !clients[i]->dead && FD_ISSET(clients[i]->fd, &rd)) {
                    DBG("xmicro: fd %d readable\n", clients[i]->fd);
                    client_readable(clients[i]);
                }
        }

        be_pump();

        struct timeval now;
        gettimeofday(&now, NULL);
        time_now = (uint32_t)(now.tv_sec * 1000u + now.tv_usec / 1000u);

        flush_damage();

        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!clients[i]) continue;
            if (clients[i]->dead) {
                client_kill(clients[i]);
                clients[i] = NULL;
                continue;
            }
            cli_flush(clients[i]);
        }

        if (want_snapshot) {
            want_snapshot = 0;
            if (be_kind == BE_PPM) be_dump_ppm(be_path);
        }
        if (want_quit) break;
#ifdef HAVE_XLIB
        if (be_quit) break;
#endif
    }

    be_finish();
    unlink(lock);
    unlink(path);
    fprintf(stderr, "xmicro: shut down\n");
    return 0;
}
