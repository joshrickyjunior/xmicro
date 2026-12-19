/*
 * xserv.c -- compact, dependency-free X11 core protocol server.
 *
 * This is a self-contained X11R7.7 CORE protocol server implementation
 * intended as a small userspace display-server base.  It uses only the C
 * library plus POSIX socket/process interfaces; it does not link Xlib, XCB,
 * Xorg, SDL, Cairo, OpenGL, or another graphics toolkit.
 *
 * The server exposes :0 via /tmp/.X11-unix/X0 and TCP localhost:6000.
 * Linux backend: maps /dev/fb0 (or XSERV_FB), composites X11 windows to the
 * framebuffer, optionally switches the controlling VT to KD_GRAPHICS, and reads
 * physical keyboard/mouse events from /dev/input/event*.  It starts xterm by
 * default after creating the display socket (disable with XSERV_AUTOSTART_XTERM=0).
 * It implements the connection handshake, resource namespaces, windows,
 * atoms/properties, event selection/delivery, basic geometry, software
 * drawable storage, a useful subset of GC/raster operations, images,
 * Schrift-based TrueType glyph rasterization using embedded Arial and console
 * fonts, plus basic fonts/colormaps, pointer/focus queries, and introspection.
 * This is a practical subset implementation, not a complete X server.  A few
 * core requests are intentionally simplified, and unsupported operations are
 * marked in the dispatcher rather than claimed to have full X semantics.
 * X11 extensions (RENDER, SHAPE, XInput2, BIG-REQUESTS, etc.) are not part
 * of the core protocol document and are not advertised.
 *
 * Build: cc -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror xserv.c -lm -o xserv
 *        (run from the directory containing xserv.c, arial.ttf, console.ttf)
 * Run:   ./xserv                 (display :0, /dev/fb0, autostart xterm)
 *        ./xserv 1              (display :1)
 * Linux options: XSERV_FB=/dev/fb0, XSERV_FB_REQUIRED=1,
 *                XSERV_VT_GRAPHICS=0, XSERV_XTERM=/path/to/xterm,
 *                XSERV_AUTOSTART_XTERM=0, XSERV_LOG=xserv.log
 *
 * Core protocol wire layouts follow X Window System Protocol, X11R7.7,
 * Appendix B.  All multibyte protocol values are encoded per client byte
 * order, except image data, which uses the server's advertised LSBFirst
 * format.  See the supplied protocol document, pp. 129-175.
 */
#define _POSIX_C_SOURCE 200809L
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <dirent.h>
#include <poll.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <time.h>
#include <ctype.h>
#include <stdarg.h>

/* ---- libschrift public API (amalgamated) ---- */
/* This file is part of libschrift.
 *
 * © 2019-2022 Thomas Oltmann and contributors
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE. */

#ifndef SCHRIFT_H
#define SCHRIFT_H 1

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint_fast32_t, uint_least32_t */

#ifdef __cplusplus
extern "C" {
#endif

#define SFT_DOWNWARD_Y 0x01

typedef struct SFT          SFT;
typedef struct SFT_Font     SFT_Font;
typedef uint_least32_t      SFT_UChar; /* Guaranteed to be compatible with char32_t. */
typedef uint_fast32_t       SFT_Glyph;
typedef struct SFT_LMetrics SFT_LMetrics;
typedef struct SFT_GMetrics SFT_GMetrics;
typedef struct SFT_Kerning  SFT_Kerning;
typedef struct SFT_Image    SFT_Image;

struct SFT
{
	SFT_Font *font;
	double    xScale;
	double    yScale;
	double    xOffset;
	double    yOffset;
	int       flags;
};

struct SFT_LMetrics
{
	double ascender;
	double descender;
	double lineGap;
};

struct SFT_GMetrics
{
	double advanceWidth;
	double leftSideBearing;
	int    yOffset;
	int    minWidth;
	int    minHeight;
};

struct SFT_Kerning
{
	double xShift;
	double yShift;
};

struct SFT_Image
{
	void *pixels;
	int   width;
	int   height;
};

const char *sft_version(void);

SFT_Font *sft_loadmem (const void *mem, size_t size);
SFT_Font *sft_loadfile(const char *filename);
void      sft_freefont(SFT_Font *font);

int sft_lmetrics(const SFT *sft, SFT_LMetrics *metrics);
int sft_lookup  (const SFT *sft, SFT_UChar codepoint, SFT_Glyph *glyph);
int sft_gmetrics(const SFT *sft, SFT_Glyph glyph, SFT_GMetrics *metrics);
int sft_kerning (const SFT *sft, SFT_Glyph leftGlyph, SFT_Glyph rightGlyph,
                 SFT_Kerning *kerning);
int sft_render  (const SFT *sft, SFT_Glyph glyph, SFT_Image image);

#ifdef __cplusplus
}
#endif

#endif



#define XS_VERSION_MAJOR 11
#define XS_VERSION_MINOR 0
#define XS_VENDOR "xserv stdlib"
#define XS_VENDOR_LEN ((uint16_t)(sizeof(XS_VENDOR)-1))
#define XS_ROOT       0x00000100u
#define XS_VISUAL     0x00000021u
#define XS_CMAP       0x00000020u
#define XS_ID_BASE    0x01000000u
#define XS_ID_MASK    0x0003ffffu
#define XS_MAX_CLIENTS 32
#define XS_MAX_WINDOWS 2048
#define XS_MAX_PIXMAPS 512
#define XS_MAX_GCS 1024
#define XS_MAX_FONTS 256
#define XS_MAX_CMAPS 128
#define XS_MAX_ATOMS 1024
#define XS_MAX_REQ (1024u * 1024u)
#define XS_MAX_SURFACE_PIXELS (16u * 1024u * 1024u)
#define XS_DEPTH 24
#define XS_WHITE 0x00ffffffu
#define XS_BLACK 0x00000000u

/* Core event bits (Chapter 3 / Appendix B). */
#define EV_KEY_PRESS          0x00000001u
#define EV_KEY_RELEASE        0x00000002u
#define EV_BUTTON_PRESS       0x00000004u
#define EV_BUTTON_RELEASE     0x00000008u
#define EV_ENTER              0x00000010u
#define EV_LEAVE              0x00000020u
#define EV_POINTER_MOTION     0x00000040u
#define EV_POINTER_HINT       0x00000080u
#define EV_BUTTON1_MOTION     0x00000100u
#define EV_BUTTON2_MOTION     0x00000200u
#define EV_BUTTON3_MOTION     0x00000400u
#define EV_BUTTON4_MOTION     0x00000800u
#define EV_BUTTON5_MOTION     0x00001000u
#define EV_BUTTON_MOTION      0x00002000u
#define EV_KEYMAP_STATE       0x00004000u
#define EV_EXPOSURE           0x00008000u
#define EV_VISIBILITY         0x00010000u
#define EV_STRUCTURE          0x00020000u
#define EV_RESIZE_REDIRECT    0x00040000u
#define EV_SUBSTRUCTURE       0x00080000u
#define EV_SUBSTRUCT_REDIRECT 0x00100000u
#define EV_FOCUS_CHANGE       0x00200000u
#define EV_PROPERTY_CHANGE    0x00400000u
#define EV_COLORMAP_CHANGE    0x00800000u
#define EV_OWNER_GRAB_BUTTON  0x01000000u

/* X11 core error codes. */
enum { XE_BAD_REQUEST=1, XE_BAD_VALUE=2, XE_BAD_WINDOW=3, XE_BAD_PIXMAP=4,
       XE_BAD_ATOM=5, XE_BAD_CURSOR=6, XE_BAD_FONT=7, XE_BAD_MATCH=8,
       XE_BAD_DRAWABLE=9, XE_BAD_ACCESS=10, XE_BAD_ALLOC=11, XE_BAD_COLORMAP=12,
       XE_BAD_GC=13, XE_BAD_ID=14, XE_BAD_NAME=15, XE_BAD_LENGTH=16,
       XE_BAD_IMPLEMENTATION=17 };

typedef struct Client Client;
typedef struct Property Property;
typedef struct Window Window;
typedef struct Pixmap Pixmap;
typedef struct GC GC;
typedef struct Font Font;
typedef struct Colormap Colormap;

struct Client {
    int fd, alive, little;
    int slot;
    uint32_t idbase, idmask, nextid;
    uint32_t seq;
    uint32_t close_mode;
    uint32_t focus;
    uint8_t keymap[32];
    uint32_t save_set[256];
    size_t save_set_count;
    uint8_t *input;
    size_t input_len, input_cap;
};
struct Property {
    uint32_t atom, type;
    uint8_t format;
    size_t bytes;
    uint8_t *data;
    Property *next;
};
struct Window {
    int live;
    uint32_t id, parent, owner;
    uint64_t stack_order;
    int16_t x, y;
    uint16_t w, h, border;
    uint8_t depth, klass, mapped, override_redirect;
    uint32_t visual;
    uint32_t background, border_pixel, colormap;
    uint32_t background_pixmap, border_pixmap, cursor;
    uint32_t event_mask[XS_MAX_CLIENTS];
    uint32_t do_not_propagate[XS_MAX_CLIENTS];
    uint32_t bit_gravity, win_gravity, backing_store;
    uint32_t backing_planes, backing_pixel;
    uint8_t save_under;
    uint32_t *pixels;
    Property *props;
};
struct Pixmap {
    int live;
    uint32_t id, owner, drawable_root;
    uint16_t w,h;
    uint8_t depth;
    uint32_t *pixels;
};
struct GC {
    int live;
    uint32_t id, owner, drawable_root;
    uint32_t fg, bg, plane_mask, function, fill_style, line_width;
    uint32_t font, subwindow_mode, graphics_exposures;
    uint32_t tile, stipple, clip_mask;
    int16_t clip_x, clip_y, tile_x, tile_y;
    uint8_t line_style, cap_style, join_style, fill_rule, arc_mode;
    uint8_t clip_enabled, dash_count;
    uint16_t dash_offset;
    uint8_t dashes[64];
    struct { int16_t x, y; uint16_t w, h; } clip_rects[64];
    size_t clip_rect_count;
};
struct Font { int live; uint32_t id, owner; char name[128]; SFT_Font *renderer; };
struct Colormap { int live, installed; uint32_t id, owner, visual; };
typedef struct { uint32_t id; char name[128]; } Atom;
typedef struct {
    int live, glyph;
    uint32_t id, owner, source, mask, source_font, mask_font;
    uint16_t source_char, mask_char, xhot, yhot;
    uint16_t fr, fg, fb, br, bg, bb;
} Cursor;
typedef struct { uint16_t w,h; uint32_t *pixels; uint8_t depth; } Surface;

/* Embedded TrueType assets.  Build xserv.c from the directory containing
 * arial.ttf and console.ttf; GNU as copies both files into the executable. */
extern const unsigned char xserv_arial_ttf_start[], xserv_arial_ttf_end[];
extern const unsigned char xserv_console_ttf_start[], xserv_console_ttf_end[];
static SFT_Font *xserv_arial_font;
static SFT_Font *xserv_console_font;
static int xserv_fonts_init(void);
static void xserv_fonts_fini(void);
static int draw_ttf_char(Surface s, GC *g, int x, int baseline, uint32_t cp, uint32_t color);

/* Linux evdev input devices.  One device may provide both keyboard and pointer events. */
#define XS_MAX_INPUT_DEVS 64
#define XS_EVDEV_PATH "/dev/input"
typedef struct {
    int fd;
    unsigned keyboard : 1;
    unsigned pointer : 1;
    unsigned abs_x_valid : 1;
    unsigned abs_y_valid : 1;
    struct input_absinfo abs_x, abs_y;
    int abs_x_value, abs_y_value;
    int abs_seen_x, abs_seen_y;
    int rel_dx, rel_dy;
    int wheel_v, wheel_h;
    char path[128];
} LinuxInput;

static Client clients[XS_MAX_CLIENTS];
static Window windows[XS_MAX_WINDOWS];
static Pixmap pixmaps[XS_MAX_PIXMAPS];
static GC gcs[XS_MAX_GCS];
static Font fonts[XS_MAX_FONTS];
static Colormap cmaps[XS_MAX_CMAPS];
static Cursor cursors[XS_MAX_CMAPS];
static Atom atoms[XS_MAX_ATOMS];
static size_t atom_count;
static uint64_t next_stack_order=1;
static uint32_t next_atom = 69;
static uint16_t screen_w = 1024, screen_h = 768;
static uint32_t pointer_x, pointer_y, input_focus = XS_ROOT;
static uint8_t pressed_keys[32];
static uint32_t keyboard_map[248][8];
static uint8_t keyboard_per_keycode = 2;
static uint8_t modifier_map[8][8];
static uint8_t modifier_width = 2;
static uint8_t pointer_map[32] = {1,2,3};
static uint8_t pointer_map_count = 3;
static uint32_t keyboard_led_mask;
static uint8_t keyboard_click_percent, keyboard_bell_percent;
static uint16_t keyboard_bell_pitch = 400, keyboard_bell_duration = 100;
static uint8_t keyboard_auto_repeat[32];
static uint8_t global_auto_repeat = 1;
static int16_t pointer_accel_num = 1, pointer_accel_den = 1, pointer_threshold;
static int16_t screensaver_timeout, screensaver_interval;
static uint8_t screensaver_blanking = 2, screensaver_exposures = 2;
static uint8_t access_control_enabled;
static int pointer_grab_slot=-1, keyboard_grab_slot=-1, server_grab_slot=-1;
static uint32_t pointer_grab_window, keyboard_grab_window, active_cursor;
typedef struct { uint32_t atom, owner; uint32_t time; } Selection;
static Selection selections[128];
static size_t selection_count;
static int listen_unix = -1, listen_tcp = -1;
static char socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];

/* Linux framebuffer backend.  Pixels in the X server remain canonical 0xRRGGBB. */
static int fb_fd = -1;
static uint8_t *fb_memory;
static size_t fb_memory_size;
static struct fb_fix_screeninfo fb_fix;
static struct fb_var_screeninfo fb_var;
static unsigned fb_bytes_per_pixel;
static int fb_ready;
/* Microwindows linux-fb compatibility: preserve and restore an 8-bit palette. */
static uint16_t fb_saved_red[256], fb_saved_green[256], fb_saved_blue[256], fb_saved_transp[256];
static int fb_palette_saved;
static int fb_palette_installed;
static int fb_tty_fd = -1;
static int fb_tty_old_mode = -1;
/* fbcon's hardware text cursor is independent of our software framebuffer.
 * Save and disable its sysfs blink setting while xserv owns the display. */
static int fbcon_cursor_blink_saved;
static char fbcon_cursor_blink_old[16];
static LinuxInput input_devs[XS_MAX_INPUT_DEVS];
static size_t input_dev_count;
static uint16_t input_state;
static char fb_device_path[PATH_MAX] = "/dev/fb0";
static volatile sig_atomic_t stop_requested;

/* Diagnostics and every decoded incoming core request are written to xserv.log by default. */
static FILE *xs_log_file;
static char xs_log_path[PATH_MAX] = "xserv.log";
static int xs_log_requests;
static FILE *xs_proto_file;
static void xs_proto_log(const char *direction, int client, uint32_t seq, const char *kind, const uint8_t *data, size_t n);
#define XS_TERM_LOG_LINES 256u
#define XS_TERM_LOG_CHARS 256u
static char xs_term_log[XS_TERM_LOG_LINES][XS_TERM_LOG_CHARS];
static size_t xs_term_log_head, xs_term_log_count;
static Window *xs_log_terminal;
static int xs_log_terminal_refreshing;
static void xs_terminal_add_line(const char *line);
static void xs_terminal_redraw(void);

static const char *xs_request_name(uint8_t op) {
    static const char *const names[128] = {
        [1]="CreateWindow", [2]="ChangeWindowAttributes", [3]="GetWindowAttributes",
        [4]="DestroyWindow", [5]="DestroySubwindows", [6]="ChangeSaveSet",
        [7]="ReparentWindow", [8]="MapWindow", [9]="MapSubwindows",
        [10]="UnmapWindow", [11]="UnmapSubwindows", [12]="ConfigureWindow",
        [13]="CirculateWindow", [14]="GetGeometry", [15]="QueryTree",
        [16]="InternAtom", [17]="GetAtomName", [18]="ChangeProperty",
        [19]="DeleteProperty", [20]="GetProperty", [21]="ListProperties",
        [22]="SetSelectionOwner", [23]="GetSelectionOwner", [24]="ConvertSelection",
        [25]="SendEvent", [26]="GrabPointer", [27]="UngrabPointer",
        [28]="GrabButton", [29]="UngrabButton", [30]="ChangeActivePointerGrab",
        [31]="GrabKeyboard", [32]="UngrabKeyboard", [33]="GrabKey",
        [34]="UngrabKey", [35]="AllowEvents", [36]="GrabServer",
        [37]="UngrabServer", [38]="QueryPointer", [39]="GetMotionEvents",
        [40]="TranslateCoordinates", [41]="WarpPointer", [42]="SetInputFocus",
        [43]="GetInputFocus", [44]="QueryKeymap", [45]="OpenFont",
        [46]="CloseFont", [47]="QueryFont", [48]="QueryTextExtents",
        [49]="ListFonts", [50]="ListFontsWithInfo", [51]="SetFontPath",
        [52]="GetFontPath", [53]="CreatePixmap", [54]="FreePixmap",
        [55]="CreateGC", [56]="ChangeGC", [57]="CopyGC", [58]="SetDashes",
        [59]="SetClipRectangles", [60]="FreeGC", [61]="ClearArea",
        [62]="CopyArea", [63]="CopyPlane", [64]="PolyPoint", [65]="PolyLine",
        [66]="PolySegment", [67]="PolyRectangle", [68]="PolyArc", [69]="FillPoly",
        [70]="PolyFillRectangle", [71]="PolyFillArc", [72]="PutImage",
        [73]="GetImage", [74]="PolyText8", [75]="PolyText16", [76]="ImageText8",
        [77]="ImageText16", [78]="CreateColormap", [79]="FreeColormap",
        [80]="CopyColormapAndFree", [81]="InstallColormap", [82]="UninstallColormap",
        [83]="ListInstalledColormaps", [84]="AllocColor", [85]="AllocNamedColor",
        [86]="AllocColorCells", [87]="AllocColorPlanes", [88]="FreeColors",
        [89]="StoreColors", [90]="StoreNamedColor", [91]="QueryColors",
        [92]="LookupColor", [93]="CreateCursor", [94]="CreateGlyphCursor",
        [95]="FreeCursor", [96]="RecolorCursor", [97]="QueryBestSize",
        [98]="QueryExtension", [99]="ListExtensions", [100]="ChangeKeyboardMapping",
        [101]="GetKeyboardMapping", [102]="ChangeKeyboardControl",
        [103]="GetKeyboardControl", [104]="Bell", [105]="ChangePointerControl",
        [106]="GetPointerControl", [107]="SetScreenSaver", [108]="GetScreenSaver",
        [109]="ChangeHosts", [110]="ListHosts", [111]="SetAccessControl",
        [112]="SetCloseDownMode", [113]="KillClient", [114]="RotateProperties",
        [115]="ForceScreenSaver", [116]="SetPointerMapping", [117]="GetPointerMapping",
        [118]="SetModifierMapping", [119]="GetModifierMapping", [127]="NoOperation"
    };
    return op < 128 && names[op] ? names[op] : "UnknownRequest";
}

static const char *xs_error_name(uint8_t code) {
    static const char *const names[] = { "Success", "Request", "Value", "Window",
        "Pixmap", "Atom", "Cursor", "Font", "Match", "Drawable", "Access",
        "Alloc", "Colormap", "GContext", "IDChoice", "Name", "Length",
        "Implementation" };
    return code < sizeof(names)/sizeof(names[0]) ? names[code] : "ExtensionError";
}

static void xs_log_init(void) {
    const char *requested = getenv("XSERV_LOG");
    int fd;
    if (requested && *requested) (void)snprintf(xs_log_path, sizeof(xs_log_path), "%s", requested);
    fd = open(xs_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0 && strcmp(xs_log_path, "/tmp/xserv.log") != 0) {
        (void)snprintf(xs_log_path, sizeof(xs_log_path), "%s", "/tmp/xserv.log");
        fd = open(xs_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    }
    if (fd >= 0) {
        xs_log_file = fdopen(fd, "a");
        if (!xs_log_file) close(fd);
        else setvbuf(xs_log_file, NULL, _IOLBF, 0);
    }
    /* Protocol wire trace is intentionally separate from diagnostic logging. */
    {
        int pfd = open("xproto.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (pfd >= 0) {
            xs_proto_file = fdopen(pfd, "a");
            if (!xs_proto_file) close(pfd);
            else setvbuf(xs_proto_file, NULL, _IOLBF, 0);
        }
    }
    /* Request tracing is enabled by default so every complete incoming request is recorded. */
    xs_log_requests = 1;
}

static void xs_proto_log(const char *direction, int client, uint32_t seq,
                         const char *kind, const uint8_t *data, size_t n) {
    size_t i;
    struct timespec ts;
    if (!xs_proto_file) return;
    (void)clock_gettime(CLOCK_REALTIME, &ts);
    (void)fprintf(xs_proto_file, "%lld.%03ld %s client=%d seq=%u %s bytes=%zu hex=",
                  (long long)ts.tv_sec, ts.tv_nsec / 1000000L,
                  direction, client, seq, kind, n);
    for (i = 0; i < n; ++i) (void)fprintf(xs_proto_file, "%02x", data[i]);
    (void)fputc('\n', xs_proto_file);
}

static void xs_log(const char *level, const char *fmt, ...) {
    FILE *out = xs_log_file ? xs_log_file : stderr;
    time_t now = time(NULL);
    struct tm tmv;
    char stamp[32], line[XS_TERM_LOG_CHARS];
    va_list ap;
    if (localtime_r(&now, &tmv) != NULL) (void)strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tmv);
    else (void)snprintf(stamp, sizeof(stamp), "time-unknown");
    (void)snprintf(line, sizeof(line), "%s [%-5s] ", stamp, level ? level : "LOG");
    {
        size_t used = strlen(line);
        va_start(ap, fmt);
        (void)vsnprintf(line + used, sizeof(line) - used, fmt, ap);
        va_end(ap);
    }
    (void)fprintf(out, "%s pid=%ld %s\n", stamp, (long)getpid(), line + strlen(stamp) + 1u);
    (void)fflush(out);
    xs_terminal_add_line(line);
}

static void xs_log_errno(const char *level, const char *context) {
    int saved = errno;
    xs_log(level, "%s: %s (errno=%d)", context, strerror(saved), saved);
}

static void xs_log_close(void) {
    if (xs_proto_file) { (void)fflush(xs_proto_file); (void)fclose(xs_proto_file); xs_proto_file = NULL; }
    if (xs_log_file) {
        (void)fflush(xs_log_file);
        (void)fclose(xs_log_file);
        xs_log_file = NULL;
    }
}

static size_t pad4(size_t n) { return (n + 3u) & ~3u; }
static uint16_t rd16(const Client *c, const uint8_t *p) {
    return c->little ? (uint16_t)(p[0] | ((uint16_t)p[1] << 8)) :
                       (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static uint32_t rd32(const Client *c, const uint8_t *p) {
    if (c->little) return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
    return ((uint32_t)p[0]<<24) | ((uint32_t)p[1]<<16) | ((uint32_t)p[2]<<8) | p[3];
}
static void wr16(const Client *c, uint8_t *p, uint16_t v) {
    if (c->little) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
    else { p[0]=(uint8_t)(v>>8); p[1]=(uint8_t)v; }
}
static void wr32(const Client *c, uint8_t *p, uint32_t v) {
    if (c->little) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }
    else { p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16); p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v; }
}
static int read_full(int fd, void *buf, size_t n) {
    uint8_t *p=(uint8_t *)buf;
    while (n) { ssize_t r=recv(fd,p,n,0); if (r==0) return 0; if (r<0) { if(errno==EINTR) continue; return -1; } p+=(size_t)r; n-=(size_t)r; }
    return 1;
}
static int write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p=(const uint8_t *)buf;
    while(n) { ssize_t r=send(fd,p,n,MSG_NOSIGNAL); if(r<0) { if(errno==EINTR) continue; return -1; } if(r==0) return -1; p+=(size_t)r; n-=(size_t)r; }
    return 0;
}
static void reply(Client *c, uint8_t data1, const uint8_t fixed[24], const void *extra, size_t n) {
    uint8_t h[32]; memset(h,0,sizeof(h)); h[0]=1; h[1]=data1;
    wr16(c,h+2,(uint16_t)c->seq); wr32(c,h+4,(uint32_t)(n/4));
    if (fixed) memcpy(h+8,fixed,24);
    if (write_full(c->fd,h,sizeof(h))<0 || (n && write_full(c->fd,extra,n)<0)) {
        xs_log("WARN", "client=%d seq=%u reply write failed; disconnecting client: %s",
               c->slot, c->seq, strerror(errno));
        c->alive=0;
    } else {
        xs_proto_log("S->C", c->slot, c->seq, "REPLY", h, sizeof(h));
        if (n) xs_proto_log("S->C", c->slot, c->seq, "REPLY-DATA", (const uint8_t *)extra, n);
    }
}
static void error_reply(Client *c, uint8_t code, uint32_t bad, uint8_t major, uint16_t minor) {
    uint8_t e[32]; memset(e,0,sizeof(e)); e[0]=0; e[1]=code;
    wr16(c,e+2,(uint16_t)c->seq); wr32(c,e+4,bad);
    wr16(c,e+8,minor); e[10]=major;
    xs_log("ERROR", "client=%d seq=%u request=%s(%u) error=%s(%u) bad=0x%08x minor=%u",
           c->slot, c->seq, xs_request_name(major), major, xs_error_name(code), code, bad, minor);
    if (write_full(c->fd,e,sizeof(e))<0) {
        xs_log("ERROR", "client=%d seq=%u could not send protocol error: %s", c->slot, c->seq, strerror(errno));
        c->alive=0;
    } else xs_proto_log("S->C", c->slot, c->seq, "ERROR", e, sizeof(e));
}
static void no_reply(Client *c) { (void)c; }
static void send_event(Client *c, uint8_t ev[32]) {
    if (!c || !c->alive) return;
    wr16(c,ev+2,(uint16_t)c->seq);
    if (write_full(c->fd,ev,32)<0) {
        xs_log("ERROR", "client=%d seq=%u event type=%u write failed: %s", c->slot, c->seq, ev[0] & 0x7fu, strerror(errno));
        c->alive=0;
    } else xs_proto_log("S->C", c->slot, c->seq, "EVENT", ev, 32);
}

/* CopyArea/CopyPlane completion notification (GraphicsExpose/NoExposure).
 * Source clipping is split into non-overlapping strips in destination space. */
static void send_copy_exposure(Client *c, uint8_t opcode, uint32_t drawable,
                               int sx, int sy, int dx, int dy,
                               int width, int height, int srcw, int srch) {
    struct CopyRect { int x, y, w, h; } rects[4];
    int nrect = 0, top, bottom, left, right, y0, y1;
    uint8_t ev[32];

    if (!c || !c->alive) return;
    top = sy < 0 ? (-sy < height ? -sy : height) : 0;
    bottom = sy + height > srch ?
        (sy + height - srch < height ? sy + height - srch : height) : 0;
    if (top > 0) rects[nrect++] = (struct CopyRect){dx, dy, width, top};
    if (bottom > 0)
        rects[nrect++] = (struct CopyRect){dx, dy + height - bottom, width, bottom};
    y0 = top;
    y1 = height - bottom;
    if (y1 > y0) {
        left = sx < 0 ? (-sx < width ? -sx : width) : 0;
        right = sx + width > srcw ?
            (sx + width - srcw < width ? sx + width - srcw : width) : 0;
        if (left > 0)
            rects[nrect++] = (struct CopyRect){dx, dy + y0, left, y1 - y0};
        if (right > 0)
            rects[nrect++] = (struct CopyRect){dx + width - right, dy + y0, right, y1 - y0};
    }

    if (nrect == 0) {
        memset(ev, 0, sizeof(ev));
        ev[0] = 14;                         /* NoExposure */
        wr32(c, ev + 4, drawable);
        wr16(c, ev + 8, 0);                /* minor opcode */
        ev[10] = opcode;                   /* major opcode */
        send_event(c, ev);
        return;
    }
    for (int i = 0; i < nrect && c->alive; ++i) {
        memset(ev, 0, sizeof(ev));
        ev[0] = 13;                         /* GraphicsExpose */
        wr32(c, ev + 4, drawable);
        wr16(c, ev + 8, (uint16_t)rects[i].x);
        wr16(c, ev + 10, (uint16_t)rects[i].y);
        wr16(c, ev + 12, (uint16_t)rects[i].w);
        wr16(c, ev + 14, (uint16_t)rects[i].h);
        wr16(c, ev + 16, 0);               /* minor opcode */
        wr16(c, ev + 18, (uint16_t)(nrect - i - 1));
        ev[20] = opcode;
        send_event(c, ev);
    }
}
static Window *win(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live && windows[i].id==id) return &windows[i]; return NULL;
}
static Pixmap *pix(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_PIXMAPS;i++) if(pixmaps[i].live && pixmaps[i].id==id) return &pixmaps[i]; return NULL;
}
static GC *gc(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_GCS;i++) if(gcs[i].live && gcs[i].id==id) return &gcs[i]; return NULL;
}
static Font *font(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_FONTS;i++) if(fonts[i].live && fonts[i].id==id) return &fonts[i]; return NULL;
}
static Colormap *cmap(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_CMAPS;i++) if(cmaps[i].live && cmaps[i].id==id) return &cmaps[i]; return NULL;
}
static Cursor *cursor(uint32_t id) {
    size_t i; for(i=0;i<XS_MAX_CMAPS;i++) if(cursors[i].live && cursors[i].id==id) return &cursors[i]; return NULL;
}
static int valid_new_id(Client *c,uint32_t id) { return id && ((id & ~c->idmask)==c->idbase) && !win(id) && !pix(id) && !gc(id) && !font(id) && !cmap(id) && !cursor(id); }
static Window *new_window(uint32_t id,uint32_t parent,uint32_t owner,int x,int y,int w,int h,uint8_t depth,uint8_t klass) {
    size_t i; Window *q=NULL; if(w<=0||h<=0||(uint64_t)w*(uint64_t)h>XS_MAX_SURFACE_PIXELS) return NULL;
    for(i=0;i<XS_MAX_WINDOWS;i++) if(!windows[i].live) { q=&windows[i]; break; }
    if(!q) return NULL;
    memset(q,0,sizeof(*q)); q->pixels=(uint32_t *)calloc((size_t)w*(size_t)h,sizeof(uint32_t)); if(!q->pixels) return NULL;
    q->live=1; q->id=id; q->parent=parent; q->owner=owner; q->stack_order=next_stack_order++; q->x=(int16_t)x; q->y=(int16_t)y;
    q->w=(uint16_t)w; q->h=(uint16_t)h; q->depth=depth; q->klass=klass; q->visual=XS_VISUAL; q->background=0;
    q->border_pixel=XS_BLACK; q->colormap=XS_CMAP; q->backing_planes=0xffffffffu; q->win_gravity=1; return q;
}
static Surface surface(uint32_t id) {
    Surface s; Window *w=win(id); Pixmap *p=pix(id); memset(&s,0,sizeof(s));
    if(w && w->klass!=2) { s.w=w->w; s.h=w->h; s.depth=w->depth; s.pixels=w->pixels; }
    else if(p) { s.w=p->w; s.h=p->h; s.depth=p->depth; s.pixels=p->pixels; }
    return s;
}
static void free_props(Property *p) { while(p){ Property *n=p->next; free(p->data); free(p); p=n; } }
static void event_simple(Window *w,uint32_t mask,uint8_t type,uint32_t event_id,uint32_t window_id) {
    int i; for(i=0;i<XS_MAX_CLIENTS;i++) if(clients[i].alive && w->event_mask[i] && (w->event_mask[i]&mask)) {
        uint8_t e[32]; memset(e,0,sizeof(e)); e[0]=type; wr32(&clients[i],e+4,event_id); wr32(&clients[i],e+8,window_id); send_event(&clients[i],e);
    }
}
static void event_expose(Window *w,int x,int y,int ww,int hh) {
    int i; for(i=0;i<XS_MAX_CLIENTS;i++) if(clients[i].alive && (w->event_mask[i]&EV_EXPOSURE)) {
        uint8_t e[32]; memset(e,0,sizeof(e)); e[0]=12; wr32(&clients[i],e+4,w->id); wr16(&clients[i],e+8,(uint16_t)x); wr16(&clients[i],e+10,(uint16_t)y); wr16(&clients[i],e+12,(uint16_t)ww); wr16(&clients[i],e+14,(uint16_t)hh); send_event(&clients[i],e);
    }
}
static void prop_event(Window *w,uint32_t atom,uint8_t state) {
    int i; for(i=0;i<XS_MAX_CLIENTS;i++) if(clients[i].alive && (w->event_mask[i]&EV_PROPERTY_CHANGE)) {
        uint8_t e[32]; memset(e,0,sizeof(e)); e[0]=28; wr32(&clients[i],e+4,w->id); wr32(&clients[i],e+8,atom); wr32(&clients[i],e+12,(uint32_t)time(NULL)); e[16]=state; send_event(&clients[i],e);
    }
}
static uint32_t atom_by_name(const char *s,size_t n,int create) {
    size_t i; for(i=0;i<atom_count;i++) if(strlen(atoms[i].name)==n && memcmp(atoms[i].name,s,n)==0) return atoms[i].id;
    if(!create || atom_count>=XS_MAX_ATOMS) return 0;
    atoms[atom_count].id=next_atom++; if(atoms[atom_count].id<69) atoms[atom_count].id=69;
    if(n>=sizeof(atoms[atom_count].name)) n=sizeof(atoms[atom_count].name)-1;
    memcpy(atoms[atom_count].name,s,n); atoms[atom_count].name[n]=0; atom_count++; return atoms[atom_count-1].id;
}
static const char *atom_name(uint32_t id) { size_t i; for(i=0;i<atom_count;i++) if(atoms[i].id==id) return atoms[i].name; return NULL; }
static void init_atoms(void) {
    static const char *pre[] = {"PRIMARY","SECONDARY","ARC","ATOM","BITMAP","CARDINAL","COLORMAP","CURSOR","CUT_BUFFER0","CUT_BUFFER1","CUT_BUFFER2","CUT_BUFFER3","CUT_BUFFER4","CUT_BUFFER5","CUT_BUFFER6","CUT_BUFFER7","DRAWABLE","FONT","INTEGER","PIXMAP","POINT","RECTANGLE","RESOURCE_MANAGER","RGB_COLOR_MAP","RGB_BEST_MAP","RGB_BLUE_MAP","RGB_DEFAULT_MAP","RGB_GRAY_MAP","RGB_GREEN_MAP","RGB_RED_MAP","STRING","VISUALID","WINDOW","WM_COMMAND","WM_HINTS","WM_CLIENT_MACHINE","WM_ICON_NAME","WM_ICON_SIZE","WM_NAME","WM_NORMAL_HINTS","WM_SIZE_HINTS","WM_ZOOM_HINTS","MIN_SPACE","NORM_SPACE","MAX_SPACE","END_SPACE","SUPERSCRIPT_X","SUPERSCRIPT_Y","SUBSCRIPT_X","SUBSCRIPT_Y","UNDERLINE_POSITION","UNDERLINE_THICKNESS","STRIKEOUT_ASCENT","STRIKEOUT_DESCENT","ITALIC_ANGLE","X_HEIGHT","QUAD_WIDTH","WEIGHT","POINT_SIZE","RESOLUTION","COPYRIGHT","NOTICE","FONT_NAME","FAMILY_NAME","FULL_NAME","CAP_HEIGHT","WM_CLASS","WM_TRANSIENT_FOR"};
    size_t i; atom_count=0; for(i=0;i<sizeof(pre)/sizeof(pre[0]);i++){ atoms[atom_count].id=(uint32_t)i+1; strncpy(atoms[atom_count].name,pre[i],sizeof(atoms[atom_count].name)-1); atom_count++; }
}
static Property *find_prop(Window *w,uint32_t atom) { Property *p; for(p=w->props;p;p=p->next) if(p->atom==atom) return p; return NULL; }
static uint32_t gx(Client *c,const uint8_t *p,size_t off) { return rd32(c,p+off); }
static uint16_t gu(Client *c,const uint8_t *p,size_t off) { return rd16(c,p+off); }
static int16_t gs(Client *c,const uint8_t *p,size_t off) { return (int16_t)rd16(c,p+off); }
static void rinit(Client *c,uint8_t *r,uint8_t d1,uint32_t bytes) { memset(r,0,32); r[0]=1; r[1]=d1; wr16(c,r+2,(uint16_t)c->seq); wr32(c,r+4,bytes/4); }
static void send_error_for(Client *c,uint8_t op,uint8_t code,uint32_t bad) { error_reply(c,code,bad,op,0); }
static void destroy_window(Window *w) {
    size_t i; uint32_t id=w->id;
    for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live && windows[i].parent==id) destroy_window(&windows[i]);
    free_props(w->props); free(w->pixels); memset(w,0,sizeof(*w));
}
static int root_of(uint32_t id) { Window *w=win(id); while(w && w->parent) w=win(w->parent); return w ? (int)w->id : (int)XS_ROOT; }
static void window_root_xy(Window *w, int *x, int *y) {
    /* X window coordinates are relative to the parent's inner origin. */
    int xx=0, yy=0;
    while (w && w->parent) {
        xx += (int)w->x + (int)w->border;
        yy += (int)w->y + (int)w->border;
        w = win(w->parent);
    }
    *x=xx; *y=yy;
}
static Selection *selection_for(uint32_t atom, int create) {
    size_t i;
    for(i=0;i<selection_count;i++) if(selections[i].atom==atom) return &selections[i];
    if(!create || selection_count>=sizeof(selections)/sizeof(selections[0])) return NULL;
    selections[selection_count].atom=atom; selections[selection_count].owner=0; selections[selection_count].time=0;
    return &selections[selection_count++];
}

static uint32_t fb_component(uint8_t value, const struct fb_bitfield *field) {
    uint64_t max_value, scaled;
    uint32_t v;
    unsigned i;
    if (!field || field->length == 0 || field->length > 32u || field->offset >= 32u ||
        field->offset + field->length > 32u) return 0;
    max_value = field->length == 32u ? UINT32_MAX : ((1ull << field->length) - 1ull);
    scaled = ((uint64_t)value * max_value + 127ull) / 255ull;
    v = (uint32_t)scaled;
    if (field->msb_right) {
        uint32_t reversed = 0;
        for (i = 0; i < field->length; ++i)
            reversed = (reversed << 1) | ((v >> i) & 1u);
        v = reversed;
    }
    return (uint32_t)((uint64_t)v << field->offset);
}

static void fb_put_pixel(unsigned x, unsigned y, uint32_t rgb) {
    uint64_t offset;
    uint32_t packed;
    uint8_t *dst;
    unsigned r = (rgb >> 16) & 255u;
    unsigned g = (rgb >> 8) & 255u;
    unsigned b = rgb & 255u;
    if (!fb_ready || x >= screen_w || y >= screen_h) return;
    offset = ((uint64_t)y + fb_var.yoffset) * fb_fix.line_length +
             ((uint64_t)x + fb_var.xoffset) * fb_bytes_per_pixel;
    if (offset > fb_memory_size || fb_bytes_per_pixel > fb_memory_size - (size_t)offset) return;
    dst = fb_memory + (size_t)offset;
    if (fb_var.bits_per_pixel == 8u) {
        if (fb_fix.visual == FB_VISUAL_PSEUDOCOLOR) {
            /* 3:3:2 palette installed by fb_init(), matching classic linux-fb
             * packed-pixel operation while keeping X11 pixels canonical RGB. */
            dst[0] = (uint8_t)(((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6));
        } else {
            dst[0] = (uint8_t)((77u*r + 150u*g + 29u*b + 128u) >> 8);
        }
        return;
    }
    packed = fb_component((uint8_t)r, &fb_var.red) |
             fb_component((uint8_t)g, &fb_var.green) |
             fb_component((uint8_t)b, &fb_var.blue) |
             fb_component(255u, &fb_var.transp);
    memcpy(dst, &packed, fb_bytes_per_pixel);
}

static int fb_bitfield_valid(const struct fb_bitfield *f, unsigned bpp) {
    return f->length > 0u && f->length <= bpp && f->offset < bpp &&
           f->offset + f->length <= bpp && f->msb_right <= 1u;
}

static int fb_init(void) {
    uint64_t visible_row, last_row, required;
    const char *path = getenv("XSERV_FB");
    const char *vt_graphics = getenv("XSERV_VT_GRAPHICS");
    /* Accept both xserv's XSERV_FB and Microwindows' FRAMEBUFFER variable. */
    if (!path || !*path) path = getenv("FRAMEBUFFER");
    if (path && *path) (void)snprintf(fb_device_path, sizeof(fb_device_path), "%s", path);
    fb_fd = open(fb_device_path, O_RDWR | O_CLOEXEC);
    if (fb_fd < 0) {
        xs_log("WARN", "%s unavailable (%s); running headless", fb_device_path, strerror(errno));
        return -1;
    }
    memset(&fb_fix, 0, sizeof(fb_fix));
    memset(&fb_var, 0, sizeof(fb_var));
    if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &fb_fix) < 0 ||
        ioctl(fb_fd, FBIOGET_VSCREENINFO, &fb_var) < 0) {
        xs_log("ERROR", "framebuffer information query failed: %s", strerror(errno));
        close(fb_fd); fb_fd = -1; return -1;
    }
    if (!fb_var.xres || !fb_var.yres || fb_var.xres > 65535u || fb_var.yres > 65535u ||
        (fb_var.bits_per_pixel != 8u && fb_var.bits_per_pixel != 16u &&
         fb_var.bits_per_pixel != 24u && fb_var.bits_per_pixel != 32u) ||
        !fb_fix.line_length || !fb_fix.smem_len || fb_var.nonstd != 0u ||
        fb_fix.type != FB_TYPE_PACKED_PIXELS) {
        xs_log("ERROR", "unsupported framebuffer mode/type (%ux%u, %u bpp, type=%u, nonstd=%u)",
               fb_var.xres, fb_var.yres, fb_var.bits_per_pixel, fb_fix.type, fb_var.nonstd);
        close(fb_fd); fb_fd = -1; return -1;
    }
    fb_bytes_per_pixel = (fb_var.bits_per_pixel + 7u) / 8u;
    if (fb_var.bits_per_pixel == 8u) {
        if (fb_var.grayscale == 1u) {
            /* Grayscale framebuffer: no hardware palette is needed. */
        } else if (fb_fix.visual == FB_VISUAL_PSEUDOCOLOR && fb_var.grayscale == 0u) {
            struct fb_cmap cmap;
            memset(&cmap, 0, sizeof(cmap));
            cmap.start = 0;
            cmap.len = 256;
            cmap.red = fb_saved_red;
            cmap.green = fb_saved_green;
            cmap.blue = fb_saved_blue;
            cmap.transp = fb_saved_transp;
            if (ioctl(fb_fd, FBIOGETCMAP, &cmap) < 0) {
                xs_log("ERROR", "cannot save 8-bit framebuffer palette: %s", strerror(errno));
                close(fb_fd); fb_fd = -1; return -1;
            }
            fb_palette_saved = 1;
        } else {
            xs_log("ERROR", "unsupported 8-bit framebuffer visual=%u grayscale=%u",
                   fb_fix.visual, fb_var.grayscale);
            close(fb_fd); fb_fd = -1; return -1;
        }
    } else {
        uint32_t masks[4];
        unsigned k;
        if (fb_fix.visual != FB_VISUAL_TRUECOLOR || fb_var.grayscale != 0u ||
            !fb_bitfield_valid(&fb_var.red, fb_var.bits_per_pixel) ||
            !fb_bitfield_valid(&fb_var.green, fb_var.bits_per_pixel) ||
            !fb_bitfield_valid(&fb_var.blue, fb_var.bits_per_pixel) ||
            (fb_var.transp.length && !fb_bitfield_valid(&fb_var.transp, fb_var.bits_per_pixel))) {
            xs_log("ERROR", "unsupported truecolor layout (visual=%u, grayscale=%u)", fb_fix.visual, fb_var.grayscale);
            close(fb_fd); fb_fd = -1; return -1;
        }
        masks[0] = ((fb_var.red.length == 32u ? UINT32_MAX : ((1u << fb_var.red.length)-1u)) << fb_var.red.offset);
        masks[1] = ((fb_var.green.length == 32u ? UINT32_MAX : ((1u << fb_var.green.length)-1u)) << fb_var.green.offset);
        masks[2] = ((fb_var.blue.length == 32u ? UINT32_MAX : ((1u << fb_var.blue.length)-1u)) << fb_var.blue.offset);
        masks[3] = fb_var.transp.length ? ((fb_var.transp.length == 32u ? UINT32_MAX : ((1u << fb_var.transp.length)-1u)) << fb_var.transp.offset) : 0u;
        for (k=0;k<4u;k++) { unsigned q; for(q=k+1u;q<4u;q++) if(masks[k]&masks[q]) {
            xs_log("ERROR", "overlapping framebuffer component bitfields"); close(fb_fd); fb_fd=-1; return -1;
        }}
    }
    visible_row = ((uint64_t)fb_var.xoffset + fb_var.xres) * fb_bytes_per_pixel;
    if (visible_row > fb_fix.line_length || fb_var.xoffset + (uint64_t)fb_var.xres > fb_var.xres_virtual ||
        fb_var.yoffset + (uint64_t)fb_var.yres > fb_var.yres_virtual) {
        xs_log("ERROR", "framebuffer virtual geometry/stride is inconsistent");
        close(fb_fd); fb_fd = -1; return -1;
    }
    last_row = ((uint64_t)fb_var.yoffset + fb_var.yres - 1u) * fb_fix.line_length;
    required = last_row + visible_row;
    if (required > fb_fix.smem_len || required > SIZE_MAX) {
        xs_log("ERROR", "framebuffer visible region exceeds mapped memory (%llu > %u)",
               (unsigned long long)required, fb_fix.smem_len);
        close(fb_fd); fb_fd = -1; return -1;
    }
    fb_memory_size = fb_fix.smem_len;
    fb_memory = (uint8_t *)mmap(NULL, fb_memory_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_memory == MAP_FAILED) {
        fb_memory = NULL;
        xs_log("ERROR", "mmap(%s) failed: %s", fb_device_path, strerror(errno));
        close(fb_fd); fb_fd = -1; return -1;
    }
    if (fb_palette_saved) {
        struct fb_cmap cmap;
        uint16_t red[256], green[256], blue[256], transp[256];
        unsigned i;
        for (i = 0; i < 256u; ++i) {
            red[i] = (uint16_t)((((i >> 5) & 7u) * 65535u) / 7u);
            green[i] = (uint16_t)((((i >> 2) & 7u) * 65535u) / 7u);
            blue[i] = (uint16_t)(((i & 3u) * 65535u) / 3u);
            transp[i] = 0;
        }
        memset(&cmap, 0, sizeof(cmap));
        cmap.start = 0; cmap.len = 256;
        cmap.red = red; cmap.green = green; cmap.blue = blue; cmap.transp = transp;
        if (ioctl(fb_fd, FBIOPUTCMAP, &cmap) < 0) {
            xs_log("ERROR", "cannot install 3:3:2 framebuffer palette: %s", strerror(errno));
            (void)munmap(fb_memory, fb_memory_size); fb_memory = NULL;
            close(fb_fd); fb_fd = -1; fb_palette_saved = 0; return -1;
        }
        fb_palette_installed = 1;
    }
    screen_w = (uint16_t)fb_var.xres;
    screen_h = (uint16_t)fb_var.yres;
    fb_ready = 1;
    if (!vt_graphics || strcmp(vt_graphics, "0") != 0) {
        fb_tty_fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
        if (fb_tty_fd >= 0) {
            int mode;
            if (ioctl(fb_tty_fd, KDGETMODE, &mode) == 0) {
                fb_tty_old_mode = mode;
                if (mode != KD_GRAPHICS && ioctl(fb_tty_fd, KDSETMODE, KD_GRAPHICS) < 0)
                    xs_log("WARN", "cannot switch VT to graphics mode: %s", strerror(errno));
            } else { close(fb_tty_fd); fb_tty_fd = -1; }
        }
        /* KD_GRAPHICS normally hides the VT cursor, but fbcon cursor blinking
         * can remain enabled by the console driver. Disable it explicitly. */
        {
            int cfd = open("/sys/class/graphics/fbcon/cursor_blink", O_RDWR | O_CLOEXEC);
            if (cfd >= 0) {
                ssize_t n = read(cfd, fbcon_cursor_blink_old, sizeof(fbcon_cursor_blink_old) - 1u);
                if (n > 0) {
                    fbcon_cursor_blink_old[n] = '\0';
                    if (lseek(cfd, 0, SEEK_SET) >= 0 && write(cfd, "0\n", 2) == 2) {
                        fbcon_cursor_blink_saved = 1;
                        xs_log("INFO", "disabled Linux fbcon cursor blinking (previous setting: %s)",
                               fbcon_cursor_blink_old);
                    } else {
                        xs_log("WARN", "cannot disable fbcon cursor blinking: %s", strerror(errno));
                    }
                } else {
                    xs_log("DEBUG", "fbcon cursor_blink setting is not readable");
                }
                close(cfd);
            } else {
                xs_log("DEBUG", "fbcon cursor_blink control unavailable: %s", strerror(errno));
            }
        }
    }
    xs_log("INFO", "Microwindows linux-fb compatible backend: %s: %ux%u, %u bpp, stride=%u, visual=%u, offsets=%u,%u, smem_len=%u",
           fb_device_path, fb_var.xres, fb_var.yres, fb_var.bits_per_pixel,
           fb_fix.line_length, fb_fix.visual, fb_var.xoffset, fb_var.yoffset, fb_fix.smem_len);
    return 0;
}

static void fb_close(void) {
    if (fb_ready) xs_log("INFO", "closing framebuffer %s", fb_device_path);
    if (fb_fd >= 0 && fb_palette_saved && fb_palette_installed) {
        struct fb_cmap cmap;
        memset(&cmap, 0, sizeof(cmap));
        cmap.start = 0; cmap.len = 256;
        cmap.red = fb_saved_red; cmap.green = fb_saved_green;
        cmap.blue = fb_saved_blue; cmap.transp = fb_saved_transp;
        if (ioctl(fb_fd, FBIOPUTCMAP, &cmap) < 0)
            xs_log("WARN", "cannot restore framebuffer palette: %s", strerror(errno));
    }
    fb_palette_saved = 0;
    fb_palette_installed = 0;
    fb_ready = 0;
    if (fb_memory) { munmap(fb_memory, fb_memory_size); fb_memory = NULL; }
    if (fb_fd >= 0) { close(fb_fd); fb_fd = -1; }
    if (fbcon_cursor_blink_saved) {
        int cfd = open("/sys/class/graphics/fbcon/cursor_blink", O_WRONLY | O_CLOEXEC);
        if (cfd >= 0) {
            size_t n = strcspn(fbcon_cursor_blink_old, "\r\n");
            if (n > 0u) {
                char restore[18];
                if (n > sizeof(restore) - 2u) n = sizeof(restore) - 2u;
                memcpy(restore, fbcon_cursor_blink_old, n);
                restore[n++] = '\n';
                (void)write(cfd, restore, n);
            }
            close(cfd);
        }
        fbcon_cursor_blink_saved = 0;
    }
    if (fb_tty_fd >= 0) {
        if (fb_tty_old_mode >= 0) (void)ioctl(fb_tty_fd, KDSETMODE, fb_tty_old_mode);
        close(fb_tty_fd);
        fb_tty_fd = -1;
        fb_tty_old_mode = -1;
    }
}

static void fb_blit_window(Window *w, int ix, int iy,
                           int cx0, int cy0, int cx1, int cy1) {
    int x0 = ix > cx0 ? ix : cx0;
    int y0 = iy > cy0 ? iy : cy0;
    int x1 = ix + (int)w->w < cx1 ? ix + (int)w->w : cx1;
    int y1 = iy + (int)w->h < cy1 ? iy + (int)w->h : cy1;
    int y, x;
    if (!w->pixels || x0 >= x1 || y0 >= y1) return;
    for (y = y0; y < y1; ++y) {
        size_t row = (size_t)(y - iy) * w->w;
        for (x = x0; x < x1; ++x)
            fb_put_pixel((unsigned)x, (unsigned)y,
                         w->pixels[row + (size_t)(x - ix)]);
    }
}

static void fb_draw_tree(Window *parent, int parent_ix, int parent_iy,
                         int cx0, int cy0, int cx1, int cy1, unsigned depth) {
    Window *children[XS_MAX_WINDOWS];
    size_t count = 0, i, j;
    if (depth >= 64u) return; /* Defensive limit for malformed/reparented trees. */
    for (i = 0; i < XS_MAX_WINDOWS; ++i) {
        if (windows[i].live && windows[i].mapped && windows[i].klass != 2 &&
            windows[i].parent == parent->id) {
            if (count < XS_MAX_WINDOWS) children[count++] = &windows[i];
        }
    }
    /* The protocol's child list is bottom-to-top. */
    for (i = 1; i < count; ++i) {
        Window *key = children[i];
        j = i;
        while (j > 0 && (children[j-1]->stack_order > key->stack_order ||
               (children[j-1]->stack_order == key->stack_order && children[j-1]->id > key->id))) {
            children[j] = children[j-1];
            --j;
        }
        children[j] = key;
    }
    for (i = 0; i < count; ++i) {
        Window *w = children[i];
        int ox = parent_ix + (int)w->x;
        int oy = parent_iy + (int)w->y;
        int border = (int)w->border;
        int ix = ox + border;
        int iy = oy + border;
        int outer_x1 = ox + (int)w->w + 2 * border;
        int outer_y1 = oy + (int)w->h + 2 * border;
        int bx0 = ox > cx0 ? ox : cx0;
        int by0 = oy > cy0 ? oy : cy0;
        int bx1 = outer_x1 < cx1 ? outer_x1 : cx1;
        int by1 = outer_y1 < cy1 ? outer_y1 : cy1;
        int x, y;
        int ix0 = ix > cx0 ? ix : cx0;
        int iy0 = iy > cy0 ? iy : cy0;
        int ix1 = ix + (int)w->w < cx1 ? ix + (int)w->w : cx1;
        int iy1 = iy + (int)w->h < cy1 ? iy + (int)w->h : cy1;
        if (bx0 >= bx1 || by0 >= by1) continue;
        /* Draw the border as an opaque ring, then the window's pixel store. */
        if (border > 0) {
            for (y = by0; y < by1; ++y) for (x = bx0; x < bx1; ++x) {
                if (x < ix || x >= ix + (int)w->w || y < iy || y >= iy + (int)w->h)
                    fb_put_pixel((unsigned)x, (unsigned)y, w->border_pixel);
            }
        }
        fb_blit_window(w, ix, iy, cx0, cy0, cx1, cy1);
        if (ix0 < ix1 && iy0 < iy1)
            fb_draw_tree(w, ix, iy, ix0, iy0, ix1, iy1, depth + 1u);
    }
}

static void fb_present(void) {
    Window *root;
    int x, y;
    if (!fb_ready) return;
    root = win(XS_ROOT);
    if (!root || !root->pixels) return;
    /* Root window covers the physical display. */
    for (y = 0; y < (int)screen_h; ++y) {
        size_t row = (size_t)y * root->w;
        for (x = 0; x < (int)screen_w; ++x)
            fb_put_pixel((unsigned)x, (unsigned)y, root->pixels[row + (size_t)x]);
    }
    fb_draw_tree(root, 0, 0, 0, 0, (int)screen_w, (int)screen_h, 0);
}

/* ---------- Linux evdev input backend ---------- */
#define XS_BITS_PER_LONG (sizeof(unsigned long) * 8u)
#define XS_NBITS(n) (((n) + XS_BITS_PER_LONG - 1u) / XS_BITS_PER_LONG)
#define XS_TEST_BIT(bit, array) (((array)[(bit) / XS_BITS_PER_LONG] >> ((bit) % XS_BITS_PER_LONG)) & 1ul)

static uint32_t linux_event_time(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return (uint32_t)(time(NULL) * 1000u);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static Window *window_at_point_inner(Window *parent, int px, int py,
                                     int parent_ix, int parent_iy, unsigned depth) {
    Window *best = NULL;
    size_t i;
    uint64_t best_order = 0;
    if (!parent || depth >= 64u) return parent;
    for (i = 0; i < XS_MAX_WINDOWS; ++i) {
        Window *w = &windows[i];
        int ox, oy, outer_w, outer_h;
        if (!w->live || !w->mapped || w->parent != parent->id) continue;
        ox = parent_ix + (int)w->x;
        oy = parent_iy + (int)w->y;
        outer_w = (int)w->w + 2 * (int)w->border;
        outer_h = (int)w->h + 2 * (int)w->border;
        if (px < ox || py < oy || px >= ox + outer_w || py >= oy + outer_h) continue;
        if (!best || w->stack_order >= best_order) { best = w; best_order = w->stack_order; }
    }
    if (best) {
        int ix = parent_ix + (int)best->x + (int)best->border;
        int iy = parent_iy + (int)best->y + (int)best->border;
        Window *child = window_at_point_inner(best, px, py, ix, iy, depth + 1u);
        return child ? child : best;
    }
    return parent;
}

static Window *window_at_pointer(void) {
    Window *root = win(XS_ROOT);
    if (!root) return NULL;
    return window_at_point_inner(root, (int)pointer_x, (int)pointer_y, 0, 0, 0);
}

static uint32_t child_below(Window *ancestor, Window *target) {
    Window *cur = target;
    while (cur && cur->parent && cur->parent != ancestor->id) cur = win(cur->parent);
    return (cur && cur->parent == ancestor->id) ? cur->id : 0;
}

static void send_core_input(uint8_t type, uint8_t detail, Window *target,
                            uint32_t mask, uint16_t state, int forced_slot) {
    int slot;
    if (!target) return;
    for (slot = 0; slot < XS_MAX_CLIENTS; ++slot) {
        Window *at = target;
        if (!clients[slot].alive) continue;
        if (forced_slot >= 0 && slot != forced_slot) continue;
        while (at) {
            if ((at->event_mask[slot] & mask) != 0 || forced_slot == slot) {
                uint8_t ev[32];
                int ox, oy;
                memset(ev, 0, sizeof(ev));
                ev[0] = type;
                ev[1] = detail;
                wr32(&clients[slot], ev + 4, linux_event_time());
                wr32(&clients[slot], ev + 8, XS_ROOT);
                wr32(&clients[slot], ev + 12, at->id);
                wr32(&clients[slot], ev + 16, child_below(at, target));
                wr16(&clients[slot], ev + 20, (uint16_t)pointer_x);
                wr16(&clients[slot], ev + 22, (uint16_t)pointer_y);
                window_root_xy(at, &ox, &oy);
                wr16(&clients[slot], ev + 24, (uint16_t)((int)pointer_x - ox));
                wr16(&clients[slot], ev + 26, (uint16_t)((int)pointer_y - oy));
                wr16(&clients[slot], ev + 28, state);
                ev[30] = 1;
                send_event(&clients[slot], ev);
                break;
            }
            if (at->do_not_propagate[slot] & mask) break;
            if (!at->parent) break;
            at = win(at->parent);
        }
    }
}

static void send_key_event(unsigned keycode, int pressed, int forced_slot) {
    Window *target;
    uint32_t mask = pressed ? EV_KEY_PRESS : EV_KEY_RELEASE;
    uint8_t type = pressed ? 2u : 3u;
    if (keycode < 8u || keycode > 255u) return;
    if (input_focus == 0) return;
    if (forced_slot >= 0 && keyboard_grab_window)
        target = win(keyboard_grab_window);
    else
        target = (input_focus == 1u) ? window_at_pointer() : win(input_focus);
    if (!target) target = win(XS_ROOT);
    send_core_input(type, (uint8_t)keycode, target, mask, input_state, forced_slot);
}

static void update_key_state(unsigned code, int value) {
    unsigned xcode;
    if (code > 247u) return;
    xcode = code + 8u;
    if (value == 0) pressed_keys[xcode >> 3] &= (uint8_t)~(1u << (xcode & 7u));
    else pressed_keys[xcode >> 3] |= (uint8_t)(1u << (xcode & 7u));
    switch (code) {
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:
        if (value == 0) input_state &= (uint16_t)~1u; else input_state |= 1u; break;
    case KEY_CAPSLOCK:
        if (value == 1) input_state ^= 2u;
        break;
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
        if (value == 0) input_state &= (uint16_t)~4u; else input_state |= 4u; break;
    case KEY_LEFTALT: case KEY_RIGHTALT:
        if (value == 0) input_state &= (uint16_t)~8u; else input_state |= 8u; break;
    case KEY_NUMLOCK:
        if (value == 1) input_state ^= 16u;
        break;
    case KEY_LEFTMETA: case KEY_RIGHTMETA:
        if (value == 0) input_state &= (uint16_t)~64u; else input_state |= 64u; break;
    default: break;
    }
}

static unsigned linux_button_number(unsigned code) {
    switch (code) {
    case BTN_LEFT: case BTN_TOUCH: return 1;
    case BTN_MIDDLE: return 2;
    case BTN_RIGHT: return 3;
    case BTN_SIDE: return 8;
    case BTN_EXTRA: return 9;
    default: return 0;
    }
}

static void send_button_event(unsigned button, int pressed) {
    Window *target;
    uint32_t mask = pressed ? EV_BUTTON_PRESS : EV_BUTTON_RELEASE;
    uint16_t old_state = input_state;
    if (button == 0 || button > 31) return;
    target = (pointer_grab_slot >= 0 && pointer_grab_window) ? win(pointer_grab_window) : window_at_pointer();
    if (!target) target = win(XS_ROOT);
    if (pressed && pointer_grab_slot < 0 && target && target->klass != 2) input_focus = target->id;
    if (button <= 5 && pressed) input_state |= (uint16_t)(1u << (7u + button));
    send_core_input(pressed ? 4u : 5u, (uint8_t)button, target, mask,
                    old_state, pointer_grab_slot);
    if (button <= 5 && !pressed) input_state &= (uint16_t)~(1u << (7u + button));
}

static void send_motion_event(void) {
    Window *target = (pointer_grab_slot >= 0 && pointer_grab_window) ?
                    win(pointer_grab_window) : window_at_pointer();
    uint32_t mask = EV_POINTER_MOTION;
    if (input_state & 0x1f00u) mask |= EV_BUTTON_MOTION;
    if (input_state & 0x0100u) mask |= EV_BUTTON1_MOTION;
    if (input_state & 0x0200u) mask |= EV_BUTTON2_MOTION;
    if (input_state & 0x0400u) mask |= EV_BUTTON3_MOTION;
    if (input_state & 0x0800u) mask |= EV_BUTTON4_MOTION;
    if (input_state & 0x1000u) mask |= EV_BUTTON5_MOTION;
    if (!target) target = win(XS_ROOT);
    send_core_input(6u, 0u, target, mask, input_state, pointer_grab_slot);
}

static void clamp_pointer(void) {
    if (screen_w == 0) pointer_x = 0;
    else if (pointer_x >= screen_w) pointer_x = screen_w - 1u;
    if (screen_h == 0) pointer_y = 0;
    else if (pointer_y >= screen_h) pointer_y = screen_h - 1u;
}

static int linux_bit_test(unsigned bit, const unsigned long *bits) {
    return (int)XS_TEST_BIT(bit, bits);
}

static void evdev_dispatch(LinuxInput *dev, const struct input_event *ev) {
    if (ev->type == EV_KEY) {
        unsigned button = linux_button_number(ev->code);
        if (button) {
            if (ev->value == 0 || ev->value == 1) send_button_event(button, ev->value != 0);
        } else if (dev->keyboard && ev->code <= 247u) {
            if (ev->value == 0 || ev->value == 1 || ev->value == 2) {
                send_key_event(ev->code + 8u, ev->value != 0, keyboard_grab_slot);
                if (ev->value != 2) update_key_state(ev->code, ev->value);
            }
        }
    } else if (ev->type == EV_REL && dev->pointer) {
        if (ev->code == REL_X) dev->rel_dx += ev->value;
        else if (ev->code == REL_Y) dev->rel_dy += ev->value;
        else if (ev->code == REL_WHEEL) dev->wheel_v += ev->value;
        else if (ev->code == REL_HWHEEL) dev->wheel_h += ev->value;
    } else if (ev->type == EV_ABS && dev->pointer) {
        if (ev->code == ABS_X) { dev->abs_x_value = ev->value; dev->abs_seen_x = 1; }
        else if (ev->code == ABS_Y) { dev->abs_y_value = ev->value; dev->abs_seen_y = 1; }
    } else if (ev->type == EV_SYN && ev->code == SYN_REPORT && dev->pointer) {
        int moved = 0;
        if (dev->rel_dx || dev->rel_dy) {
            int nx = (int)pointer_x + dev->rel_dx;
            int ny = (int)pointer_y + dev->rel_dy;
            pointer_x = (uint32_t)(nx < 0 ? 0 : nx);
            pointer_y = (uint32_t)(ny < 0 ? 0 : ny);
            dev->rel_dx = dev->rel_dy = 0;
            moved = 1;
        }
        if (dev->abs_x_valid && dev->abs_y_valid && dev->abs_seen_x && dev->abs_seen_y) {
            int xr = dev->abs_x.maximum - dev->abs_x.minimum;
            int yr = dev->abs_y.maximum - dev->abs_y.minimum;
            if (xr > 0 && yr > 0) {
                int ax = dev->abs_x_value - dev->abs_x.minimum;
                int ay = dev->abs_y_value - dev->abs_y.minimum;
                if (ax < 0) ax = 0;
                if (ax > xr) ax = xr;
                if (ay < 0) ay = 0;
                if (ay > yr) ay = yr;
                pointer_x = (uint32_t)(((uint64_t)ax * (screen_w - 1u)) / (unsigned)xr);
                pointer_y = (uint32_t)(((uint64_t)ay * (screen_h - 1u)) / (unsigned)yr);
                moved = 1;
            }
        }
        clamp_pointer();
        if (moved) send_motion_event();
        while (dev->wheel_v > 0) { send_button_event(4, 1); send_button_event(4, 0); --dev->wheel_v; }
        while (dev->wheel_v < 0) { send_button_event(5, 1); send_button_event(5, 0); ++dev->wheel_v; }
        while (dev->wheel_h > 0) { send_button_event(7, 1); send_button_event(7, 0); --dev->wheel_h; }
        while (dev->wheel_h < 0) { send_button_event(6, 1); send_button_event(6, 0); ++dev->wheel_h; }
    }
}

static void linux_input_service(LinuxInput *dev) {
    struct input_event events[32];
    for (;;) {
        ssize_t n = read(dev->fd, events, sizeof(events));
        if (n > 0) {
            size_t count = (size_t)n / sizeof(events[0]);
            size_t i;
            for (i = 0; i < count; ++i) evdev_dispatch(dev, &events[i]);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n == 0) {
            xs_log("WARN", "evdev %s disconnected (end of file); disabling this device", dev->path);
            break;
        }
        if (errno == ENODEV || errno == ENXIO || errno == EIO || errno == EBADF) {
            int saved_errno = errno;
            xs_log("WARN", "evdev %s disconnected: %s; disabling this device",
                   dev->path, strerror(saved_errno));
            break;
        }
        xs_log("ERROR", "evdev read %s: %s; disabling this device", dev->path, strerror(errno));
        break;
    }
    /* A dead evdev fd remains readable in select(). Close it and mark it
     * inactive, otherwise the event loop will report the same ENODEV forever. */
    if (dev->fd >= 0) {
        close(dev->fd);
        dev->fd = -1;
    }
}

static void linux_input_close(void) {
    size_t i;
    for (i = 0; i < input_dev_count; ++i) {
        if (input_devs[i].fd >= 0) close(input_devs[i].fd);
        input_devs[i].fd = -1;
    }
    input_dev_count = 0;
}

static void linux_input_init(void) {
    DIR *dir = opendir(XS_EVDEV_PATH);
    struct dirent *entry;
    if (!dir) {
        xs_log("WARN", "cannot open %s (%s); physical input disabled", XS_EVDEV_PATH, strerror(errno));
        return;
    }
    while ((entry = readdir(dir)) != NULL && input_dev_count < XS_MAX_INPUT_DEVS) {
        char path[sizeof(input_devs[0].path)];
        unsigned long evbits[XS_NBITS(EV_MAX + 1u)];
        unsigned long keybits[XS_NBITS(KEY_MAX + 1u)];
        unsigned long relbits[XS_NBITS(REL_MAX + 1u)];
        unsigned long absbits[XS_NBITS(ABS_MAX + 1u)];
        LinuxInput dev;
        int fd;
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        if (snprintf(path, sizeof(path), "%s/%.100s", XS_EVDEV_PATH, entry->d_name) >= (int)sizeof(path))
            continue;
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        memset(&dev, 0, sizeof(dev));
        memset(evbits, 0, sizeof(evbits)); memset(keybits, 0, sizeof(keybits));
        memset(relbits, 0, sizeof(relbits)); memset(absbits, 0, sizeof(absbits));
        if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) { close(fd); continue; }
        if (linux_bit_test(EV_KEY, evbits)) (void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
        if (linux_bit_test(EV_REL, evbits)) (void)ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relbits)), relbits);
        if (linux_bit_test(EV_ABS, evbits)) (void)ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
        dev.keyboard = linux_bit_test(KEY_A, keybits) && linux_bit_test(KEY_Z, keybits) && linux_bit_test(KEY_ENTER, keybits);
        dev.pointer = (linux_bit_test(REL_X, relbits) && linux_bit_test(REL_Y, relbits)) ||
                      (linux_bit_test(ABS_X, absbits) && linux_bit_test(ABS_Y, absbits));
        if (dev.pointer && linux_bit_test(EV_ABS, evbits)) {
            if (ioctl(fd, EVIOCGABS(ABS_X), &dev.abs_x) == 0) dev.abs_x_valid = 1;
            if (ioctl(fd, EVIOCGABS(ABS_Y), &dev.abs_y) == 0) dev.abs_y_valid = 1;
        }
        if (!dev.keyboard && !dev.pointer) { close(fd); continue; }
        dev.fd = fd;
        (void)snprintf(dev.path, sizeof(dev.path), "%s", path);
        input_devs[input_dev_count++] = dev;
        xs_log("INFO", "evdev %s: %s%s", path,
               dev.keyboard ? "keyboard" : "", dev.pointer ? (dev.keyboard ? "+pointer" : "pointer") : "");
    }
    closedir(dir);
    if (input_dev_count == 0)
        xs_log("WARN", "no readable evdev keyboard/pointer found; physical input disabled");
}

static void spawn_xterm(int display) {
    const char *enabled = getenv("XSERV_AUTOSTART_XTERM");
    const char *program = getenv("XSERV_XTERM");
    char display_name[32];
    pid_t pid;
    if (enabled && strcmp(enabled, "0") == 0) {
        xs_log("INFO", "automatic xterm startup disabled by XSERV_AUTOSTART_XTERM");
        return;
    }
    if (!program || !*program) program = "/usr/bin/xterm";
    (void)snprintf(display_name, sizeof(display_name), ":%d", display);
    pid = fork();
    if (pid < 0) {
        xs_log("ERROR", "cannot fork xterm: %s", strerror(errno));
        return;
    }
    if (pid == 0) {
        if (listen_unix >= 0) close(listen_unix);
        if (listen_tcp >= 0) close(listen_tcp);
        (void)setenv("DISPLAY", display_name, 1);
        /* This server deliberately runs without Xauthority cookie support. */
        (void)setenv("XAUTHORITY", "/dev/null", 1);
        (void)unsetenv("XAUTHLOCALHOSTNAME");
        /* Use the requested absolute executable by default; do not depend on PATH. */
        execl(program, program, "+bc", "-geometry", "100x30+20+20", "-title", "xserv terminal", (char *)NULL);
        xs_log("ERROR", "cannot execute %s: %s", program, strerror(errno));
        _exit(127);
    }
    xs_log("INFO", "started xterm pid=%ld on DISPLAY=%s executable=%s", (long)pid, display_name, program);
}
static void draw_pixel(Surface s,GC *g,int x,int y,uint32_t color) {
    uint32_t old, v, pm;
    if(!s.pixels||x<0||y<0||x>=s.w||y>=s.h) return;
    if(g && g->clip_enabled) {
        int inside = 0; size_t ci;
        for (ci=0; ci<g->clip_rect_count; ci++) {
            int cx=(int)g->clip_rects[ci].x+g->clip_x;
            int cy=(int)g->clip_rects[ci].y+g->clip_y;
            if(x>=cx && y>=cy && x<cx+g->clip_rects[ci].w && y<cy+g->clip_rects[ci].h){inside=1;break;}
        }
        if(!inside) return;
    }
    if(g && g->clip_mask) {
        Pixmap *cp=pix(g->clip_mask);
        if(cp && cp->depth==1) {
            int cx=x-g->clip_x, cy=y-g->clip_y;
            if(cx<0||cy<0||cx>=cp->w||cy>=cp->h||!cp->pixels[(size_t)cy*cp->w+(size_t)cx]) return;
        }
    }
    if(g && g->fill_style==1 && g->tile) {
        Pixmap *tp=pix(g->tile);
        if(tp && tp->w && tp->h) {
            int tx=(x-g->tile_x)%(int)tp->w, ty=(y-g->tile_y)%(int)tp->h;
            if(tx<0)tx+=tp->w;
            if(ty<0)ty+=tp->h;
            color=tp->pixels[(size_t)ty*tp->w+(size_t)tx];
        }
    } else if(g && (g->fill_style==2 || g->fill_style==3) && g->stipple) {
        Pixmap *sp=pix(g->stipple); int bit=0;
        if(sp && sp->w && sp->h && sp->depth==1) {
            int sx=(x-g->tile_x)%(int)sp->w, sy=(y-g->tile_y)%(int)sp->h;
            if(sx<0)sx+=sp->w;
            if(sy<0)sy+=sp->h;
            bit=sp->pixels[(size_t)sy*sp->w+(size_t)sx]!=0;
        }
        if(!bit && g->fill_style==2) return;
        color=bit?g->fg:g->bg;
    }
    old=s.pixels[(size_t)y*s.w+(size_t)x]; pm=g?g->plane_mask:0xffffffffu;
    switch(g?g->function:3u) {
    case 0: v=0; break;                 /* GXclear */
    case 1: v=old&color; break;         /* GXand */
    case 2: v=color&~old; break;        /* GXandReverse */
    case 3: v=color; break;             /* GXcopy */
    case 4: v=old&~color; break;        /* GXandInverted */
    case 5: v=old; break;               /* GXnoop */
    case 6: v=old^color; break;         /* GXxor */
    case 7: v=old|color; break;         /* GXor */
    case 8: v=~(old|color); break;      /* GXnor */
    case 9: v=~(old^color); break;      /* GXequiv */
    case 10: v=~old; break;             /* GXinvert */
    case 11: v=~old|color; break;       /* GXorReverse */
    case 12: v=~color; break;           /* GXcopyInverted */
    case 13: v=old|~color; break;       /* GXorInverted */
    case 14: v=~(old&color); break;     /* GXnand */
    default: v=~0u; break;              /* GXset */
    }
    s.pixels[(size_t)y*s.w+(size_t)x]=(old&~pm)|(v&pm);
}
static void draw_line(Surface s,GC *g,int x0,int y0,int x1,int y1,uint32_t color) {
    int dx=abs(x1-x0), sx=x0<x1?1:-1, dy=-abs(y1-y0), sy=y0<y1?1:-1, err=dx+dy;
    unsigned step=0, dashidx=0, dashremain=0; int dash_on=1;
    if(g && g->dash_count) {
        unsigned off=g->dash_offset; dashidx=0;
        while(off && dashidx<g->dash_count){unsigned d=g->dashes[dashidx]?g->dashes[dashidx]:1;if(off<d){dashremain=d-off;break;}off-=d;dashidx=(dashidx+1u)%g->dash_count;}
        if(!dashremain)dashremain=g->dashes[dashidx]?g->dashes[dashidx]:1;
        dash_on=(dashidx%2u)==0;
    }
    for(;;) {
        if(!g || g->line_style==0 || !g->dash_count || dash_on) {
            unsigned lw=g?(g->line_width?g->line_width:1u):1u;
            int ox,oy,lo=-(int)(lw/2u);
            for(oy=lo;oy<lo+(int)lw;oy++)for(ox=lo;ox<lo+(int)lw;ox++)draw_pixel(s,g,x0+ox,y0+oy,color);
        } else if(g->line_style==2 && !dash_on) {
            draw_pixel(s,g,x0,y0,g->bg);
        }
        if(x0==x1&&y0==y1)break;
        {int e2=2*err;if(e2>=dy){err+=dy;x0+=sx;}if(e2<=dx){err+=dx;y0+=sy;}}
        step++;
        if(g && g->line_style!=0 && g->dash_count){if(dashremain>0)dashremain--;if(!dashremain){dashidx=(dashidx+1u)%g->dash_count;dashremain=g->dashes[dashidx]?g->dashes[dashidx]:1;dash_on=(dashidx%2u)==0;}}
        if(step>131072u)break;
    }
}
static void fill_rect(Surface s,GC *g,int x,int y,int w,int h,uint32_t color) {
    int xx,yy; if(w<0||h<0) return; for(yy=y;yy<y+h;yy++) for(xx=x;xx<x+w;xx++) draw_pixel(s,g,xx,yy,color);
}
static SFT_Font *font_renderer_for_gc(GC *g)
{
    Font *f = g && g->font ? font(g->font) : NULL;
    return f && f->renderer ? f->renderer : xserv_console_font;
}
static int draw_ttf_char(Surface s, GC *g, int x, int baseline, uint32_t cp, uint32_t color)
{
    SFT_Font *font_data = font_renderer_for_gc(g);
    SFT sft;
    SFT_Glyph glyph;
    SFT_GMetrics gm;
    SFT_LMetrics lm;
    SFT_Image image;
    uint8_t *coverage;
    int xx, yy, advance;
    if (!font_data) return -1;
    memset(&sft, 0, sizeof(sft));
    sft.font = font_data;
    sft.xScale = 16.0;
    sft.yScale = 16.0;
    sft.flags = SFT_DOWNWARD_Y;
    if (sft_lookup(&sft, cp, &glyph) < 0 || sft_gmetrics(&sft, glyph, &gm) < 0)
        return -1;
    advance = (int)(gm.advanceWidth + 0.5);
    if (gm.minWidth <= 0 || gm.minHeight <= 0 || gm.minWidth > 256 || gm.minHeight > 256)
        return advance;
    coverage = (uint8_t *)calloc((size_t)gm.minWidth * (size_t)gm.minHeight, 1);
    if (!coverage) return advance;
    image.pixels = coverage; image.width = gm.minWidth; image.height = gm.minHeight;
    if (sft_render(&sft, glyph, image) == 0) {
        int ox = x + (int)(gm.leftSideBearing + 0.5);
        int oy = baseline + gm.yOffset;
        for (yy = 0; yy < image.height; ++yy) for (xx = 0; xx < image.width; ++xx) {
            unsigned a = coverage[(size_t)yy * (size_t)image.width + (size_t)xx];
            if (a) {
                int px = ox + xx, py = oy + yy;
                if (px >= 0 && py >= 0 && px < s.w && py < s.h) {
                    size_t at = (size_t)py * s.w + (size_t)px;
                    uint32_t old = s.pixels[at];
                    unsigned inv = 255u - a;
                    uint32_t blended = (((((color >> 16) & 255u) * a + ((old >> 16) & 255u) * inv) / 255u) << 16) |
                                       (((((color >> 8) & 255u) * a + ((old >> 8) & 255u) * inv) / 255u) << 8) |
                                       ((((color) & 255u) * a + ((old) & 255u) * inv) / 255u);
                    draw_pixel(s, g, px, py, blended);
                }
            }
        }
    }
    free(coverage);
    (void)sft_lmetrics(&sft, &lm);
    return advance;
}
static void draw_text8(Surface s, GC *g, int x, int baseline, const uint8_t *text, size_t count) {
    size_t i;
    for (i=0;i<count;i++) { int adv=draw_ttf_char(s,g,x,baseline,text[i],g?g->fg:XS_BLACK); x += adv > 0 ? adv : 8; }
}
/* Internal X-style diagnostic terminal, rendered with the embedded console.ttf. */
#define XS_LOG_TERM_ID 0xfffffff0u
#define XS_LOG_TERM_BG 0x101820u
#define XS_LOG_TERM_FG 0xd8e2eau
#define XS_LOG_TERM_TITLE 0x244b68u
#define XS_LOG_TERM_ACCENT 0x68c7e8u

static void xs_terminal_redraw(void)
{
    Surface s;
    size_t visible, first, i;
    int x, y, line_height = 18;
    static const uint8_t title[] = " xserv | system log | console.ttf ";
    if (!xs_log_terminal || !xs_log_terminal->pixels || xs_log_terminal_refreshing) return;
    xs_log_terminal_refreshing = 1;
    s.w = xs_log_terminal->w; s.h = xs_log_terminal->h;
    s.depth = xs_log_terminal->depth; s.pixels = xs_log_terminal->pixels;
    for (y = 0; y < (int)s.h; ++y)
        for (x = 0; x < (int)s.w; ++x)
            s.pixels[(size_t)y * s.w + (size_t)x] = XS_LOG_TERM_BG;
    fill_rect(s, NULL, 0, 0, s.w, 27, XS_LOG_TERM_TITLE);
    fill_rect(s, NULL, 0, 27, s.w, 1, XS_LOG_TERM_ACCENT);
    draw_text8(s, NULL, 10, 19, title, sizeof(title) - 1u);
    visible = s.h > 38u ? (s.h - 38u) / (unsigned)line_height : 0u;
    if (visible > XS_TERM_LOG_LINES) visible = XS_TERM_LOG_LINES;
    first = xs_term_log_count > visible ? xs_term_log_count - visible : 0;
    for (i = first; i < xs_term_log_count; ++i) {
        size_t slot = (xs_term_log_head + i) % XS_TERM_LOG_LINES;
        int baseline = 46 + (int)(i - first) * line_height;
        uint32_t color = XS_LOG_TERM_FG;
        GC text_gc;
        if (strstr(xs_term_log[slot], "[ERROR]") || strstr(xs_term_log[slot], "[FATAL]")) color = 0xff8888u;
        else if (strstr(xs_term_log[slot], "[WARN ")) color = 0xffd27fu;
        else if (strstr(xs_term_log[slot], "[DEBUG]")) color = 0x91a7b7u;
        memset(&text_gc, 0, sizeof(text_gc)); text_gc.fg = color;
        draw_text8(s, &text_gc, 10, baseline, (const uint8_t *)xs_term_log[slot], strlen(xs_term_log[slot]));
    }
    xs_log_terminal_refreshing = 0;
    fb_present();
}

static void xs_terminal_add_line(const char *line)
{
    size_t slot;
    if (!line) return;
    if (xs_term_log_count < XS_TERM_LOG_LINES) {
        slot = (xs_term_log_head + xs_term_log_count) % XS_TERM_LOG_LINES;
        ++xs_term_log_count;
    } else {
        slot = xs_term_log_head;
        xs_term_log_head = (xs_term_log_head + 1u) % XS_TERM_LOG_LINES;
    }
    (void)snprintf(xs_term_log[slot], sizeof(xs_term_log[slot]), "%s", line);
    if (xs_log_terminal) xs_terminal_redraw();
}

static int xs_terminal_create(void)
{
    int width = (int)screen_w;
    int height = (int)screen_h;
    Window *term;
    if (!win(XS_ROOT)) return -1;
    if (width <= 0 || height <= 0) return -1;
    /* The built-in console is the framebuffer UI; do not create a floating
     * diagnostic window or require an external terminal emulator. */
    term = new_window(XS_LOG_TERM_ID, XS_ROOT, 0, 0, 0, width, height, XS_DEPTH, 1);
    if (!term) return -1;
    term->mapped = 1; term->border = 0;
    term->border_pixel = XS_LOG_TERM_ACCENT; term->background = XS_LOG_TERM_BG;
    term->stack_order = UINT64_MAX;
    xs_log_terminal = term;
    xs_log("INFO", "diagnostic terminal created (%dx%d); renderer=console.ttf", width, height);
    xs_terminal_redraw();
    return 0;
}

static void outline_rect(Surface s, GC *g, int x, int y, int w, int h, uint32_t color) {
    if (w<=0 || h<=0) return;
    draw_line(s,g,x,y,x+w-1,y,color); draw_line(s,g,x,y+h-1,x+w-1,y+h-1,color);
    draw_line(s,g,x,y,x,y+h-1,color); draw_line(s,g,x+w-1,y,x+w-1,y+h-1,color);
}
static void fill_polygon(Surface s, GC *g, const int *xs, const int *ys, size_t n, uint32_t color) {
    int miny, maxy, y; size_t i;
    if (n<3) return;
    miny=maxy=ys[0]; for(i=1;i<n;i++){if(ys[i]<miny)miny=ys[i];if(ys[i]>maxy)maxy=ys[i];}
    if (maxy-miny > 65535) return;
    for (y=miny; y<=maxy; y++) {
        int intersections[2048]; size_t ni=0, j;
        for (i=0,j=n-1;i<n;j=i++) {
            int y1=ys[j], y2=ys[i], x1=xs[j], x2=xs[i];
            if ((y1<=y && y2>y) || (y2<=y && y1>y)) {
                long num=(long)(y-y1)*(long)(x2-x1);
                long den=(long)(y2-y1);
                int xx=x1+(int)(num/den);
                if (ni<sizeof(intersections)/sizeof(intersections[0])) intersections[ni++]=xx;
            }
        }
        for(i=0;i<ni;i++) for(j=i+1;j<ni;j++) if(intersections[j]<intersections[i]){int t=intersections[i];intersections[i]=intersections[j];intersections[j]=t;}
        for(i=0;i+1<ni;i+=2) { int x; for(x=intersections[i];x<=intersections[i+1];x++) draw_pixel(s,g,x,y,color); }
    }
}
static void draw_ellipse(Surface s, GC *g, int x0, int y0, int width, int height, uint32_t color, int fill) {
    /* Integer midpoint ellipse; handles full arcs without libm. */
    long rx,ry,rx2,ry2,x,y,px,py,tworx2,twory2,p;
    if(width<=0||height<=0)return;
    rx=(width-1)/2; ry=(height-1)/2; if(rx==0||ry==0){draw_line(s,g,x0,y0,x0+width-1,y0+height-1,color);return;}
    rx2=rx*rx; ry2=ry*ry; x=0; y=ry; px=0; py=2*rx2*y; tworx2=2*rx2; twory2=2*ry2;
    p=ry2-rx2*ry+rx2/4;
    while(px<py){
        if(fill){draw_line(s,g,x0+(int)(rx-x),y0+(int)(ry+y),x0+(int)(rx+x),y0+(int)(ry+y),color);draw_line(s,g,x0+(int)(rx-x),y0+(int)(ry-y),x0+(int)(rx+x),y0+(int)(ry-y),color);}
        else {draw_pixel(s,g,x0+(int)(rx+x),y0+(int)(ry+y),color);draw_pixel(s,g,x0+(int)(rx-x),y0+(int)(ry+y),color);draw_pixel(s,g,x0+(int)(rx+x),y0+(int)(ry-y),color);draw_pixel(s,g,x0+(int)(rx-x),y0+(int)(ry-y),color);}
        x++; px+=twory2; if(p<0)p+=ry2+px;else{y--;py-=tworx2;p+=ry2+px-py;}
    }
    p=ry2*(x*x+x)+rx2*(y-1)*(y-1)-rx2*ry2;
    while(y>=0){
        if(fill){draw_line(s,g,x0+(int)(rx-x),y0+(int)(ry+y),x0+(int)(rx+x),y0+(int)(ry+y),color);draw_line(s,g,x0+(int)(rx-x),y0+(int)(ry-y),x0+(int)(rx+x),y0+(int)(ry-y),color);}
        else {draw_pixel(s,g,x0+(int)(rx+x),y0+(int)(ry+y),color);draw_pixel(s,g,x0+(int)(rx-x),y0+(int)(ry+y),color);draw_pixel(s,g,x0+(int)(rx+x),y0+(int)(ry-y),color);draw_pixel(s,g,x0+(int)(rx-x),y0+(int)(ry-y),color);}
        y--; py-=tworx2; if(p>0)p+=rx2-py;else{x++;px+=twory2;p+=rx2-py+px;}
    }
}

static uint32_t rgb_pixel(uint16_t r, uint16_t g, uint16_t b) {
    uint32_t rr=((uint32_t)r*255u+32767u)/65535u;
    uint32_t gg=((uint32_t)g*255u+32767u)/65535u;
    uint32_t bb=((uint32_t)b*255u+32767u)/65535u;
    return (rr<<16)|(gg<<8)|bb;
}
static void pixel_rgb(uint32_t pixel, uint16_t *r, uint16_t *g, uint16_t *b) {
    *r=(uint16_t)(((pixel>>16)&255u)*257u); *g=(uint16_t)(((pixel>>8)&255u)*257u); *b=(uint16_t)((pixel&255u)*257u);
}
static int named_rgb(const uint8_t *name, size_t n, uint16_t *r, uint16_t *g, uint16_t *b) {
    char s[64]; size_t i;
    static const struct { const char *name; uint8_t r,g,b; } colors[] = {
        {"black",0,0,0},{"white",255,255,255},{"red",255,0,0},
        {"green",0,255,0},{"blue",0,0,255},{"yellow",255,255,0},
        {"cyan",0,255,255},{"magenta",255,0,255},{"gray",190,190,190},
        {"grey",190,190,190},{"darkgray",169,169,169},{"darkgrey",169,169,169},
        {"lightgray",211,211,211},{"lightgrey",211,211,211},{"orange",255,165,0},
        {"purple",160,32,240},{"pink",255,192,203},{"brown",165,42,42},
        {"navy",0,0,128},{"gold",255,215,0},{"lime",0,255,0},
        {"maroon",128,0,0},{"olive",128,128,0},{"teal",0,128,128},
        {"silver",192,192,192},{"transparent",0,0,0}
    };
    if(!n || n>=sizeof(s))return 0;
    for(i=0;i<n;i++)s[i]=(char)tolower((unsigned char)name[i]);
    s[n]=0;
    for(i=0;i<sizeof(colors)/sizeof(colors[0]);i++)if(strcmp(s,colors[i].name)==0){*r=(uint16_t)(colors[i].r*257u);*g=(uint16_t)(colors[i].g*257u);*b=(uint16_t)(colors[i].b*257u);return 1;}
    if(n==7 && s[0]=='#') { unsigned rr=0,gg=0,bb=0; for(i=1;i<7;i++)if(!isxdigit((unsigned char)s[i]))return 0; rr=(unsigned)strtoul((char[]){s[1],s[2],0},NULL,16);gg=(unsigned)strtoul((char[]){s[3],s[4],0},NULL,16);bb=(unsigned)strtoul((char[]){s[5],s[6],0},NULL,16);*r=(uint16_t)(rr*257u);*g=(uint16_t)(gg*257u);*b=(uint16_t)(bb*257u);return 1; }
    return 0;
}

static void set_key(unsigned code, uint32_t a, uint32_t b) {
    if (code>=8 && code<=255) { keyboard_map[code-8][0]=a; keyboard_map[code-8][1]=b; }
}
static void init_keyboard(void) {
    unsigned i; memset(keyboard_map,0,sizeof(keyboard_map));
    for(i=0;i<32;i++) { keyboard_auto_repeat[i]=0xff; }
    set_key(9,0xff1b,0); set_key(10,'1','!'); set_key(11,'2','@'); set_key(12,'3','#'); set_key(13,'4','$');
    set_key(14,'5','%'); set_key(15,'6','^'); set_key(16,'7','&'); set_key(17,'8','*'); set_key(18,'9','('); set_key(19,'0',')');
    set_key(20,'-','_'); set_key(21,'=','+'); set_key(22,0xff08,0); set_key(23,0xff09,0);
    set_key(24,'q','Q'); set_key(25,'w','W'); set_key(26,'e','E'); set_key(27,'r','R'); set_key(28,'t','T');
    set_key(29,'y','Y'); set_key(30,'u','U'); set_key(31,'i','I'); set_key(32,'o','O'); set_key(33,'p','P');
    set_key(34,'[','{'); set_key(35,']','}'); set_key(36,0xff0d,0); set_key(37,0xffe3,0);
    set_key(38,'a','A'); set_key(39,'s','S'); set_key(40,'d','D'); set_key(41,'f','F'); set_key(42,'g','G');
    set_key(43,'h','H'); set_key(44,'j','J'); set_key(45,'k','K'); set_key(46,'l','L'); set_key(47,';',':');
    set_key(48,'\'','"'); set_key(49,'`','~'); set_key(50,0xffe1,0); set_key(51,'\\','|');
    set_key(52,'z','Z'); set_key(53,'x','X'); set_key(54,'c','C'); set_key(55,'v','V'); set_key(56,'b','B');
    set_key(57,'n','N'); set_key(58,'m','M'); set_key(59,',','<'); set_key(60,'.','>'); set_key(61,'/','?');
    set_key(62,0xffe2,0); set_key(63,0xffaa,0); set_key(64,0xffe9,0); set_key(65,' ',0); set_key(66,0xffe5,0);
    for(i=0;i<12;i++)set_key(67+i,0xffbe + i,0);
    set_key(105,0xffe4,0); set_key(108,0xffea,0); set_key(110,0xff50,0); set_key(111,0xff52,0);
    set_key(113,0xff51,0); set_key(114,0xff53,0); set_key(115,0xff57,0); set_key(116,0xff54,0);
    set_key(118,0xff56,0); set_key(119,0xff63,0); set_key(127,0xff13,0);
    memset(modifier_map,0,sizeof(modifier_map)); modifier_width=2;
    modifier_map[0][0]=50; modifier_map[0][1]=62; modifier_map[1][0]=66;
    modifier_map[2][0]=37; modifier_map[2][1]=105; modifier_map[3][0]=64; modifier_map[3][1]=108;
    modifier_map[4][0]=77; modifier_map[5][0]=133; modifier_map[5][1]=134;
    pointer_map[0]=1;pointer_map[1]=2;pointer_map[2]=3;pointer_map_count=3;
}

/* Build the X11 setup-success packet. */
static int setup_client(Client *c) {
    uint8_t init[12], *tail=NULL, *out=NULL; uint16_t nname,ndata,maj; size_t tlen, total, p;
    int rr=read_full(c->fd,init,sizeof(init));
    if(rr!=1) { xs_log("WARN", "client=%d setup header read failed (status=%d): %s", c->slot, rr, rr < 0 ? strerror(errno) : "peer closed"); return -1; }
    xs_proto_log("C->S", c->slot, 0, "SETUP-HEADER", init, sizeof(init));
    if(init[0]=='l') c->little=1; else if(init[0]=='B') c->little=0;
    else { xs_log("WARN", "client=%d invalid X11 byte-order marker 0x%02x", c->slot, init[0]); return -1; }
    maj=rd16(c,init+2); nname=rd16(c,init+6); ndata=rd16(c,init+8);
    tlen=pad4(nname)+pad4(ndata); if(tlen>65536) { xs_log("WARN", "client=%d setup authorization fields too large (%zu bytes)", c->slot, tlen); return -1; }
    tail=(uint8_t *)malloc(tlen?tlen:1); if(!tail) { xs_log_errno("ERROR", "allocating X11 setup data"); return -1; }
    if(tlen && read_full(c->fd,tail,tlen)!=1){xs_log("WARN", "client=%d setup authorization data was truncated", c->slot);free(tail);return -1;}
    if (tlen) xs_proto_log("C->S", c->slot, 0, "SETUP-AUTH-DATA", tail, tlen);
    if(maj!=11){ xs_log("WARN", "client=%d requested unsupported X protocol major version %u", c->slot, maj); free(tail); return -1; }
    if(nname && !(nname==18 && memcmp(tail,"MIT-MAGIC-COOKIE-1",18)==0)) { /* no non-core auth mechanism */ }
    if(nname || ndata) {
        const char why[]="xserv: authentication is not configured"; size_t rn=sizeof(why)-1, ex=pad4(rn);
        uint8_t h[8]={0}; h[0]=0; h[1]=(uint8_t)rn; wr16(c,h+2,11); wr16(c,h+4,0); wr16(c,h+6,(uint16_t)(ex/4));
        xs_proto_log("S->C", c->slot, 0, "SETUP-FAILED", h, sizeof(h));
        (void)write_full(c->fd,h,8); (void)write_full(c->fd,why,rn); {uint8_t z[4]={0}; if(ex>rn)(void)write_full(c->fd,z,ex-rn);} xs_log("WARN", "client=%d rejected authorization name length=%u data length=%u; server has no Xauthority support", c->slot, nname, ndata); free(tail); return -1;
    }
    free(tail);
    /* 32-byte fixed setup body + vendor + 2 formats + one 104-byte
     * screen (five supported pixmap depths, with a visual only at depth 24). */
    total=8+32+pad4(XS_VENDOR_LEN)+16+104;
    out=(uint8_t *)calloc(1,total); if(!out) { xs_log_errno("ERROR", "allocating X11 setup success packet"); return -1; }
    out[0]=1; wr16(c,out+2,11); wr16(c,out+4,0); wr16(c,out+6,(uint16_t)((total-8)/4));
    p=8; wr32(c,out+p,1); p+=4; wr32(c,out+p,c->idbase); p+=4; wr32(c,out+p,c->idmask); p+=4;
    wr32(c,out+p,256); p+=4; wr16(c,out+p,XS_VENDOR_LEN); p+=2; wr16(c,out+p,65535); p+=2;
    out[p++]=1; out[p++]=2; out[p++]=0; out[p++]=0; out[p++]=32; out[p++]=32; out[p++]=8; out[p++]=255; p+=4;
    memcpy(out+p,XS_VENDOR,XS_VENDOR_LEN); p+=pad4(XS_VENDOR_LEN);
    out[p++]=1; out[p++]=1; out[p++]=32; p+=5;
    out[p++]=24; out[p++]=32; out[p++]=32; p+=5;
    /* SCREEN: root/cmap/white/black/input mask. */
    wr32(c,out+p,XS_ROOT); p+=4; wr32(c,out+p,XS_CMAP); p+=4; wr32(c,out+p,XS_WHITE); p+=4; wr32(c,out+p,XS_BLACK); p+=4; wr32(c,out+p,0); p+=4;
    wr16(c,out+p,screen_w); p+=2; wr16(c,out+p,screen_h); p+=2; wr16(c,out+p,270); p+=2; wr16(c,out+p,203); p+=2;
    wr16(c,out+p,1); p+=2; wr16(c,out+p,1); p+=2; wr32(c,out+p,XS_VISUAL); p+=4;
    out[p++]=0; out[p++]=0; out[p++]=XS_DEPTH; out[p++]=5;
    /* Pixmap depths 1, 4 and 8 have no visuals in this minimal server. */
    out[p++]=1; out[p++]=0; wr16(c,out+p,0); p+=2; p+=4;
    out[p++]=4; out[p++]=0; wr16(c,out+p,0); p+=2; p+=4;
    out[p++]=8; out[p++]=0; wr16(c,out+p,0); p+=2; p+=4;
    /* DEPTH 24 has the screen's TrueColor visual. */
    out[p++]=XS_DEPTH; out[p++]=0; wr16(c,out+p,1); p+=2; p+=4;
    wr32(c,out+p,XS_VISUAL); p+=4; out[p++]=4; out[p++]=8; wr16(c,out+p,256); p+=2;
    wr32(c,out+p,0x00ff0000u); p+=4; wr32(c,out+p,0x0000ff00u); p+=4; wr32(c,out+p,0x000000ffu); p+=4; p+=4;
    out[p++]=32; out[p++]=0; wr16(c,out+p,0); p+=2; p+=4;
    if(p!=total){ xs_log("ERROR", "internal setup packet size mismatch: built=%zu expected=%zu", p, total); free(out); return -1; }
    xs_proto_log("S->C", c->slot, 0, "SETUP-SUCCESS", out, total);
    rr=write_full(c->fd,out,total); free(out);
    if (rr < 0) xs_log("WARN", "client=%d setup success packet write failed: %s", c->slot, strerror(errno));
    else xs_log("INFO", "client=%d completed X11 setup (byte-order=%s resource-base=0x%08x)", c->slot, c->little ? "LSBFirst" : "MSBFirst", c->idbase);
    return rr;
}

static int create_unix_listener(const char *path) {
    int fd; struct sockaddr_un a; fd=socket(AF_UNIX,SOCK_STREAM,0); if(fd<0) return -1;
    memset(&a,0,sizeof(a)); a.sun_family=AF_UNIX;
    (void)snprintf(a.sun_path,sizeof(a.sun_path),"%s",path);
    (void)unlink(path);
    if(bind(fd,(struct sockaddr *)&a,sizeof(a))<0 || listen(fd,32)<0){int saved=errno;xs_log("ERROR", "cannot bind/listen on UNIX socket %s: %s", path, strerror(saved));close(fd);errno=saved;return -1;}
    (void)chmod(path,0600); xs_log("INFO", "created UNIX listener %s", path); return fd;
}
static int create_tcp_listener(unsigned port) {
    int fd,one=1; struct sockaddr_in a; fd=socket(AF_INET,SOCK_STREAM,0); if(fd<0)return -1;
    (void)setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one)); memset(&a,0,sizeof(a)); a.sin_family=AF_INET; a.sin_port=htons((uint16_t)port); a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(bind(fd,(struct sockaddr *)&a,sizeof(a))<0||listen(fd,32)<0){int saved=errno;xs_log("ERROR", "cannot bind/listen on TCP 127.0.0.1:%u: %s", port, strerror(saved));close(fd);errno=saved;return -1;}
    xs_log("INFO", "created TCP listener 127.0.0.1:%u", port); return fd;
}
static void cleanup_client(Client *c) {
    size_t i; int slot=c->slot;
    if (c->alive) xs_log("INFO", "client=%d disconnected after sequence=%u", slot, c->seq);
    if(pointer_grab_slot==slot){pointer_grab_slot=-1;pointer_grab_window=0;}
    if(keyboard_grab_slot==slot){keyboard_grab_slot=-1;keyboard_grab_window=0;}
    if(server_grab_slot==slot)server_grab_slot=-1;
    /* Preserve save-set windows that would otherwise be destroyed with their parent. */
    for (i=0;i<c->save_set_count;i++) { Window *sw=win(c->save_set[i]); if(sw){ Window *pw=win(sw->parent); if(pw && pw->owner==c->idbase){ sw->parent=XS_ROOT; sw->x=(int16_t)(sw->x+pw->x); sw->y=(int16_t)(sw->y+pw->y); if(!sw->mapped) sw->mapped=1; } } }
    for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live){ windows[i].event_mask[slot]=0; windows[i].do_not_propagate[slot]=0; }
    for(i=0;i<XS_MAX_PIXMAPS;i++) if(pixmaps[i].live&&pixmaps[i].owner==c->idbase){free(pixmaps[i].pixels);memset(&pixmaps[i],0,sizeof(pixmaps[i]));}
    for(i=0;i<XS_MAX_GCS;i++) if(gcs[i].live&&gcs[i].owner==c->idbase) memset(&gcs[i],0,sizeof(gcs[i]));
    for(i=0;i<XS_MAX_FONTS;i++) if(fonts[i].live&&fonts[i].owner==c->idbase) memset(&fonts[i],0,sizeof(fonts[i]));
    for(i=0;i<XS_MAX_CMAPS;i++) if(cmaps[i].live&&cmaps[i].owner==c->idbase) memset(&cmaps[i],0,sizeof(cmaps[i]));
    for(i=0;i<XS_MAX_CMAPS;i++) if(cursors[i].live&&cursors[i].owner==c->idbase) memset(&cursors[i],0,sizeof(cursors[i]));
    for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live&&windows[i].owner==c->idbase) destroy_window(&windows[i]);
    if(c->fd>=0) close(c->fd);
    free(c->input);
    memset(c,0,sizeof(*c)); c->fd=-1;
}

static size_t fixed_request_size(uint8_t op) {
    static const uint8_t sizes[128] = {
        [3]=8, [4]=8, [5]=8, [6]=8, [7]=16,
        [8]=8, [9]=8, [10]=8, [11]=8, [13]=8, [14]=8, [15]=8,
        [17]=8, [19]=12, [20]=24, [21]=8, [22]=16, [23]=8, [24]=24,
        [25]=44, [26]=24, [27]=8, [28]=24, [29]=12, [30]=16, [31]=16,
        [32]=8, [33]=16, [34]=12, [35]=8, [36]=4, [37]=4, [38]=8,
        [39]=16, [40]=16, [41]=24, [42]=12, [43]=4, [44]=4, [46]=8,
        [47]=8, [52]=4, [53]=16, [54]=8, [57]=16, [60]=8, [61]=16,
        [62]=28, [63]=32, [73]=20, [78]=16, [79]=8, [80]=12, [81]=8,
        [82]=8, [83]=8, [84]=16, [86]=12, [87]=16, [93]=32, [94]=32,
        [95]=8, [96]=20, [97]=12, [99]=4, [101]=8, [103]=4, [104]=4,
        [105]=12, [106]=4, [107]=12, [108]=4, [110]=4, [111]=4, [112]=4,
        [113]=8, [115]=4, [117]=4, [119]=4
    };
    return op < sizeof(sizes) ? sizes[op] : 0;
}

/* Handle a single complete core request.  p includes its 4-byte header. */
static void handle_request(Client *c,uint8_t *p,size_t n) {
    uint8_t op=p[0], d=p[1], r[32], *extra=NULL; uint32_t id,a,mask,v; uint16_t count; Window *w,*par; GC *g; Surface s; size_t i,j,bytes; Property *pr;
    c->seq++; memset(r,0,sizeof(r));
    if (xs_log_requests) xs_log("DEBUG", "client=%d seq=%u request=%s(%u) bytes=%zu data=0x%02x", c->slot, c->seq, xs_request_name(op), op, n, d);
    xs_proto_log("C->S", c->slot, c->seq, xs_request_name(op), p, n);
#define NEED(z) do { if(n<(size_t)(z)){ send_error_for(c,op,XE_BAD_LENGTH,0); return; } } while(0)
#define ERR(code,bad) do { send_error_for(c,op,(code),(bad)); return; } while(0)
#define REP(d1,exlen) do { rinit(c,r,(d1),(uint32_t)(exlen)); } while(0)
    { size_t fixed=fixed_request_size(op); if(fixed && n!=fixed){send_error_for(c,op,XE_BAD_LENGTH,0);return;} }
    switch(op) {
    case 1: { /* CreateWindow */
        uint32_t wid,parent,vm,visual; uint16_t klass,border; int x,y,ww,hh; uint8_t depth; size_t off=32; uint32_t validmask=0x7fffu;
        NEED(32); depth=d; wid=gx(c,p,4); parent=gx(c,p,8); x=gs(c,p,12); y=gs(c,p,14); ww=gu(c,p,16); hh=gu(c,p,18); border=gu(c,p,20); klass=gu(c,p,22); visual=gx(c,p,24); vm=gx(c,p,28);
        par=win(parent); if(!par)ERR(XE_BAD_WINDOW,parent); if(!valid_new_id(c,wid))ERR(XE_BAD_ID,wid);
        if(!ww||!hh)ERR(XE_BAD_VALUE,!ww?ww:hh);
        if(klass>2)ERR(XE_BAD_VALUE,klass);
        if(vm&~validmask)ERR(XE_BAD_VALUE,vm);
        if(klass==0)klass=par->klass;
        if(klass==1 && par->klass==2)ERR(XE_BAD_MATCH,parent);
        if(klass==2 && (depth!=0||border!=0))ERR(XE_BAD_MATCH,0);
        if(visual!=0 && visual!=XS_VISUAL)ERR(XE_BAD_MATCH,visual);
        if(klass==2){if(visual==0)visual=par->visual;depth=0;}
        else {if(depth==0)depth=par->depth;if(depth!=24||(visual!=0&&visual!=XS_VISUAL))ERR(XE_BAD_MATCH,depth);if(visual==0)visual=par->visual;}
        if(klass==2){uint32_t allowed=(1u<<5)|(1u<<9)|(1u<<11)|(1u<<12)|(1u<<14);if(vm&~allowed)ERR(XE_BAD_MATCH,vm);}
        w=new_window(wid,parent,c->idbase,x,y,ww,hh,depth,(uint8_t)klass); if(!w)ERR(XE_BAD_ALLOC,0);
        w->visual=visual;w->background=0;w->border_pixel=par->border_pixel;w->colormap=par->colormap;w->border=border;
        for(i=0;i<15;i++)if(vm&(1u<<i)){
            if(off+4>n){destroy_window(w);ERR(XE_BAD_LENGTH,0);} v=gx(c,p,off);off+=4;
            switch(i){
            case 0: if(v>1 && !pix(v)){destroy_window(w);ERR(XE_BAD_PIXMAP,v);} if(v>1){Pixmap *bp=pix(v);if(bp->depth!=depth||(uint32_t)root_of(v)!=(uint32_t)root_of(parent)){destroy_window(w);ERR(XE_BAD_MATCH,v);}} w->background_pixmap=v;break;
            case 1: w->background=v;w->background_pixmap=0;break;
            case 2: if(v && !pix(v)){destroy_window(w);ERR(XE_BAD_PIXMAP,v);} if(v){Pixmap *bp=pix(v);if(bp->depth!=depth||(uint32_t)root_of(v)!=(uint32_t)root_of(parent)){destroy_window(w);ERR(XE_BAD_MATCH,v);}} w->border_pixmap=v;break;
            case 3: w->border_pixel=v;w->border_pixmap=0;break;
            case 4: if(v>10) {destroy_window(w);ERR(XE_BAD_VALUE,v);}w->bit_gravity=v;break;
            case 5: if(v>10) {destroy_window(w);ERR(XE_BAD_VALUE,v);}w->win_gravity=v;break;
            case 6: if(v>2) {destroy_window(w);ERR(XE_BAD_VALUE,v);}w->backing_store=v;break;
            case 7: w->backing_planes=v;break;
            case 8: w->backing_pixel=v;break;
            case 9: if(v>1){destroy_window(w);ERR(XE_BAD_VALUE,v);}w->override_redirect=(uint8_t)v;break;
            case 10: if(v>1){destroy_window(w);ERR(XE_BAD_VALUE,v);}w->save_under=(uint8_t)v;break;
            case 11: if(v&~0x01ffffffu){destroy_window(w);ERR(XE_BAD_VALUE,v);}for(j=0;j<XS_MAX_CLIENTS;j++)if(j!=(size_t)c->slot&&(v&w->event_mask[j]&(EV_BUTTON_PRESS|EV_RESIZE_REDIRECT|EV_SUBSTRUCT_REDIRECT))){destroy_window(w);ERR(XE_BAD_ACCESS,v);}w->event_mask[c->slot]=v;break;
            case 12: if(v&~(EV_KEY_PRESS|EV_KEY_RELEASE|EV_BUTTON_PRESS|EV_BUTTON_RELEASE|EV_POINTER_MOTION|EV_BUTTON1_MOTION|EV_BUTTON2_MOTION|EV_BUTTON3_MOTION|EV_BUTTON4_MOTION|EV_BUTTON5_MOTION|EV_BUTTON_MOTION)){destroy_window(w);ERR(XE_BAD_VALUE,v);}w->do_not_propagate[c->slot]=v;break;
            case 13: if(v && !cmap(v)){destroy_window(w);ERR(XE_BAD_COLORMAP,v);}w->colormap=v?v:par->colormap;break;
            case 14: if(v && !cursor(v)){destroy_window(w);ERR(XE_BAD_CURSOR,v);}w->cursor=v;break;
            }
        }
        if((size_t)rd16(c,p+2)*4!=n||off!=n){destroy_window(w);ERR(XE_BAD_LENGTH,0);}
        if (!w->background_pixmap) {
            size_t pixel_count = (size_t)w->w * (size_t)w->h;
            size_t pixel_index;
            for (pixel_index = 0; pixel_index < pixel_count; ++pixel_index)
                w->pixels[pixel_index] = w->background;
        }
        {uint8_t ev[32]={0};ev[0]=16;wr32(c,ev+4,parent);wr32(c,ev+8,wid);wr16(c,ev+12,(uint16_t)x);wr16(c,ev+14,(uint16_t)y);wr16(c,ev+16,(uint16_t)ww);wr16(c,ev+18,(uint16_t)hh);wr16(c,ev+20,border);ev[22]=w->override_redirect;for(j=0;j<XS_MAX_CLIENTS;j++)if(clients[j].alive&&(par->event_mask[j]&EV_SUBSTRUCTURE))send_event(&clients[j],ev);}
        no_reply(c);break;
    }
    case 2: { /* ChangeWindowAttributes */
        NEED(12); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); mask=gx(c,p,8); if(mask&~0x7fffu)ERR(XE_BAD_VALUE,mask); bytes=12;
        if(w->klass==2){uint32_t allowed=(1u<<5)|(1u<<9)|(1u<<11)|(1u<<12)|(1u<<14);if(mask&~allowed)ERR(XE_BAD_MATCH,mask);}
        for(i=0;i<15;i++)if(mask&(1u<<i)){
            if(bytes+4>n)ERR(XE_BAD_LENGTH,0);
            v=gx(c,p,bytes);bytes+=4;
            switch(i){
            case 0: if(v>1 && !pix(v))ERR(XE_BAD_PIXMAP,v);if(v>1){Pixmap *bp=pix(v);if(bp->depth!=w->depth||(uint32_t)root_of(v)!=(uint32_t)root_of(w->id))ERR(XE_BAD_MATCH,v);}w->background_pixmap=v;break;
            case 1: w->background=v;w->background_pixmap=0;break;
            case 2: if(v&&!pix(v))ERR(XE_BAD_PIXMAP,v);if(v){Pixmap *bp=pix(v);if(bp->depth!=w->depth||(uint32_t)root_of(v)!=(uint32_t)root_of(w->id))ERR(XE_BAD_MATCH,v);}w->border_pixmap=v;break;
            case 3: w->border_pixel=v;w->border_pixmap=0;break;
            case 4: if(v>10)ERR(XE_BAD_VALUE,v);w->bit_gravity=v;break;
            case 5: if(v>10)ERR(XE_BAD_VALUE,v);w->win_gravity=v;break;
            case 6: if(v>2)ERR(XE_BAD_VALUE,v);w->backing_store=v;break;
            case 7:w->backing_planes=v;break;case 8:w->backing_pixel=v;break;
            case 9:if(v>1)ERR(XE_BAD_VALUE,v);w->override_redirect=(uint8_t)v;break;
            case 10:if(v>1)ERR(XE_BAD_VALUE,v);w->save_under=(uint8_t)v;break;
            case 11:if(v&~0x01ffffffu)ERR(XE_BAD_VALUE,v);for(j=0;j<XS_MAX_CLIENTS;j++)if(j!=(size_t)c->slot&&(v&w->event_mask[j]&(EV_BUTTON_PRESS|EV_RESIZE_REDIRECT|EV_SUBSTRUCT_REDIRECT)))ERR(XE_BAD_ACCESS,v);w->event_mask[c->slot]=v;break;
            case 12:if(v&~(EV_KEY_PRESS|EV_KEY_RELEASE|EV_BUTTON_PRESS|EV_BUTTON_RELEASE|EV_POINTER_MOTION|EV_BUTTON1_MOTION|EV_BUTTON2_MOTION|EV_BUTTON3_MOTION|EV_BUTTON4_MOTION|EV_BUTTON5_MOTION|EV_BUTTON_MOTION))ERR(XE_BAD_VALUE,v);w->do_not_propagate[c->slot]=v;break;
            case 13:if(v&&!cmap(v))ERR(XE_BAD_COLORMAP,v);par=win(w->parent);w->colormap=v?v:(par?par->colormap:XS_CMAP);break;
            case 14:if(v&&!cursor(v))ERR(XE_BAD_CURSOR,v);w->cursor=v;break;
            }
        }
        if(bytes!=n)ERR(XE_BAD_LENGTH,0);
        if ((mask & (1u << 1)) && w->pixels) {
            size_t pixel_count = (size_t)w->w * (size_t)w->h;
            size_t pixel_index;
            for (pixel_index = 0; pixel_index < pixel_count; ++pixel_index)
                w->pixels[pixel_index] = w->background;
        }
        no_reply(c);break;
    }
    case 3: { /* GetWindowAttributes */
        NEED(8); w=win(gx(c,p,4)); if(!w) ERR(XE_BAD_WINDOW,gx(c,p,4)); REP(0,0);
        wr32(c,r+8,w->visual); wr16(c,r+12,w->klass); r[14]=0; r[15]=(uint8_t)w->win_gravity; wr32(c,r+16,w->backing_planes); wr32(c,r+20,w->backing_pixel); r[24]=w->save_under; r[25]=0; r[26]=w->mapped?2:0; r[27]=w->override_redirect; wr32(c,r+28,w->colormap); /* tail fields fit standard reply at 32+; emit extended fields separately */
        {uint8_t ex[12]={0}; uint32_t all=0; for(i=0;i<XS_MAX_CLIENTS;i++) all|=w->event_mask[i]; wr32(c,ex,all); wr32(c,ex+4,w->event_mask[c->slot]); wr16(c,ex+8,(uint16_t)w->do_not_propagate[c->slot]); reply(c,(uint8_t)w->backing_store,r+8,ex,12);} break;
    }
    case 4: case 5: { /* DestroyWindow / DestroySubwindows */
        NEED(8); id=gx(c,p,4); w=win(id); if(!w) ERR(XE_BAD_WINDOW,id); if(id==XS_ROOT) ERR(XE_BAD_WINDOW,id);
        event_simple(w,EV_STRUCTURE,17,id,id); par=win(w->parent); if(par) event_simple(par,EV_SUBSTRUCTURE,17,id,id);
        if(op==4) destroy_window(w); else { for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live&&windows[i].parent==id) destroy_window(&windows[i]); }
        no_reply(c); break;
    }
    case 6: { /* ChangeSaveSet */
        NEED(8); id=gx(c,p,4); w=win(id);
        if (d>1) ERR(XE_BAD_VALUE,d);
        if (!w) ERR(XE_BAD_WINDOW,id);
        if (w->owner==c->idbase) ERR(XE_BAD_MATCH,id);
        if (d==0) {
            for (i=0;i<c->save_set_count;i++) if (c->save_set[i]==id) break;
            if (i==c->save_set_count) { if (i>=256) ERR(XE_BAD_ALLOC,0); c->save_set[c->save_set_count++]=id; }
        } else {
            for (i=0;i<c->save_set_count;i++) if (c->save_set[i]==id) { c->save_set[i]=c->save_set[--c->save_set_count]; break; }
        }
        no_reply(c); break;
    }
    case 7: { NEED(16); w=win(gx(c,p,4)); par=win(gx(c,p,8)); if(!w) ERR(XE_BAD_WINDOW,gx(c,p,4)); if(!par) ERR(XE_BAD_WINDOW,gx(c,p,8)); if(w->id==XS_ROOT||w->id==par->id) ERR(XE_BAD_MATCH,0); {Window *old=win(w->parent); if(old) event_simple(old,EV_SUBSTRUCTURE,21,w->id,w->id); w->parent=par->id; w->x=gs(c,p,12);w->y=gs(c,p,14); event_simple(par,EV_SUBSTRUCTURE,21,w->id,w->id); } no_reply(c); break; }
    case 8: case 9: { NEED(8); id=gx(c,p,4); w=win(id); if(!w)ERR(XE_BAD_WINDOW,id);
        if(op==8){par=win(w->parent);if(!w->mapped&&par&&!w->override_redirect){for(i=0;i<XS_MAX_CLIENTS;i++)if(clients[i].alive&&(par->event_mask[i]&EV_SUBSTRUCT_REDIRECT)){uint8_t ev[32]={0};ev[0]=20;wr32(&clients[i],ev+4,par->id);wr32(&clients[i],ev+8,w->id);send_event(&clients[i],ev);no_reply(c);return;}}
            if(!w->mapped){w->mapped=1;w->stack_order=next_stack_order++;
                if (input_focus == XS_ROOT && w->parent == XS_ROOT && w->klass != 2) input_focus = w->id;
                event_simple(w,EV_STRUCTURE,19,w->id,w->id);if(par)event_simple(par,EV_SUBSTRUCTURE,19,par->id,w->id);event_expose(w,0,0,w->w,w->h);}}
        else {for(i=0;i<XS_MAX_WINDOWS;i++)if(windows[i].live&&windows[i].parent==id){Window *ch=&windows[i];if(!ch->mapped){ch->mapped=1;ch->stack_order=next_stack_order++;event_simple(ch,EV_STRUCTURE,19,ch->id,ch->id);event_simple(w,EV_SUBSTRUCTURE,19,w->id,ch->id);event_expose(ch,0,0,ch->w,ch->h);}}}
        no_reply(c);break;
    }
    case 10: case 11: { NEED(8); id=gx(c,p,4); w=win(id); if(!w)ERR(XE_BAD_WINDOW,id);
        if(op==10){if(w->mapped){w->mapped=0;event_simple(w,EV_STRUCTURE,18,w->id,w->id);par=win(w->parent);if(par)event_simple(par,EV_SUBSTRUCTURE,18,par->id,w->id);}}
        else {for(i=0;i<XS_MAX_WINDOWS;i++)if(windows[i].live&&windows[i].parent==id&&windows[i].mapped){Window *ch=&windows[i];ch->mapped=0;event_simple(ch,EV_STRUCTURE,18,ch->id,ch->id);event_simple(w,EV_SUBSTRUCTURE,18,w->id,ch->id);}}
        no_reply(c);break;
    }
    case 12: { /* ConfigureWindow */
        NEED(12); w=win(gx(c,p,4)); if(!w) ERR(XE_BAD_WINDOW,gx(c,p,4)); mask=gu(c,p,8); bytes=12;
        { uint16_t oldw=w->w, oldh=w->h; int changed=0;
        for(i=0;i<7;i++) if(mask&(1u<<i)){ if(bytes+4>n) ERR(XE_BAD_LENGTH,0); v=gx(c,p,bytes); bytes+=4; switch(i){case 0:w->x=(int16_t)v;changed=1;break;case 1:w->y=(int16_t)v;changed=1;break;case 2:if(!v)ERR(XE_BAD_VALUE,v);w->w=(uint16_t)v;changed=1;break;case 3:if(!v)ERR(XE_BAD_VALUE,v);w->h=(uint16_t)v;changed=1;break;case 4:w->border=(uint16_t)v;changed=1;break;case 5:if(!win(v))ERR(XE_BAD_WINDOW,v);else if(win(v)->parent!=w->parent)ERR(XE_BAD_MATCH,v);break;case 6:if(v>4)ERR(XE_BAD_VALUE,v);break;} }
        if(bytes!=n)ERR(XE_BAD_LENGTH,0);
        if(w->w!=oldw||w->h!=oldh){
            uint32_t *np; size_t yy,copyw=(size_t)(w->w<oldw?w->w:oldw);
            if((uint64_t)w->w*(uint64_t)w->h>XS_MAX_SURFACE_PIXELS){w->w=oldw;w->h=oldh;ERR(XE_BAD_ALLOC,0);}
            np=(uint32_t *)calloc((size_t)w->w*(size_t)w->h,sizeof(*np));
            if(!np){w->w=oldw;w->h=oldh;ERR(XE_BAD_ALLOC,0);}
            for(yy=0;yy<(size_t)(w->h<oldh?w->h:oldh);yy++)memcpy(np+yy*w->w,w->pixels+yy*oldw,copyw*sizeof(*np));
            free(w->pixels);w->pixels=np;
        }
        no_reply(c);
        if(mask&(1u<<6)) {
            uint32_t mode=0,sibling=0; size_t off2=12; for(i=0;i<7;i++)if(mask&(1u<<i)){if(i==5)sibling=gx(c,p,off2);if(i==6)mode=gx(c,p,off2);off2+=4;}
            if(mode==0)w->stack_order=next_stack_order++;
            else if(mode==1)w->stack_order=0;
            else if(mode==2){if(w->mapped)w->stack_order=next_stack_order++;}
            else if(mode==3)w->stack_order=0;
            else if(mode==4)w->stack_order=next_stack_order++;
            if(sibling){Window *sw=win(sibling);if(sw&&mode==1)w->stack_order=sw->stack_order?sw->stack_order-1:0;else if(sw)w->stack_order=sw->stack_order+1;}
        }
        { uint8_t ev[32]={0}; ev[0]=22; wr32(c,ev+4,w->id); wr32(c,ev+8,w->id); wr16(c,ev+16,(uint16_t)w->x); wr16(c,ev+18,(uint16_t)w->y); wr16(c,ev+20,w->w); wr16(c,ev+22,w->h); wr16(c,ev+24,w->border); send_event(c,ev); }
        if(changed && (w->w!=oldw || w->h!=oldh)) event_expose(w,0,0,w->w,w->h);
        } break;
    }
    case 13: { /* CirculateWindow: raise the lowest or lower the highest sibling. */
        Window *chosen=NULL,*parent; Window *siblings[XS_MAX_WINDOWS]; size_t ns=0,k;
        NEED(8); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); if(d>1)ERR(XE_BAD_VALUE,d);
        parent=win(w->id); /* The request names the parent whose children are circulated. */
        for(i=0;i<XS_MAX_WINDOWS;i++)if(windows[i].live&&windows[i].parent==parent->id&&windows[i].mapped){
            Window *q=&windows[i]; if(!chosen||(d==0?q->stack_order<chosen->stack_order:q->stack_order>chosen->stack_order))chosen=q;
        }
        if(chosen){
            Window *par=win(chosen->parent); int redirected=0;
            if(par&&!chosen->override_redirect){
                for(i=0;i<XS_MAX_CLIENTS;i++)if(clients[i].alive&&(par->event_mask[i]&EV_SUBSTRUCT_REDIRECT)){
                    uint8_t ev[32]={0}; ev[0]=27; wr32(&clients[i],ev+4,par->id); wr32(&clients[i],ev+8,chosen->id); send_event(&clients[i],ev); redirected=1;
                }
            }
            if(!redirected){
                for(i=0;i<XS_MAX_WINDOWS;i++)if(windows[i].live&&windows[i].parent==parent->id)siblings[ns++]=&windows[i];
                for(i=0;i<ns;i++)for(j=i+1;j<ns;j++)if(siblings[j]->stack_order<siblings[i]->stack_order){Window *tmp=siblings[i];siblings[i]=siblings[j];siblings[j]=tmp;}
                if(ns>1){
                    if(d==0){Window *tmp=siblings[0];for(k=1;k<ns;k++)siblings[k-1]=siblings[k];siblings[ns-1]=tmp;}
                    else {Window *tmp=siblings[ns-1];for(k=ns-1;k>0;k--)siblings[k]=siblings[k-1];siblings[0]=tmp;}
                    for(k=0;k<ns;k++)siblings[k]->stack_order=k+1;
                }
                {uint8_t ev[32]={0};ev[0]=26;wr32(c,ev+4,parent->id);wr32(c,ev+8,chosen->id);ev[12]=d?1:0;
                    for(i=0;i<XS_MAX_CLIENTS;i++)if(clients[i].alive){
                        if(chosen->event_mask[i]&EV_STRUCTURE)send_event(&clients[i],ev);
                        else if(par&&(par->event_mask[i]&EV_SUBSTRUCTURE))send_event(&clients[i],ev);
                    }
                }
            }
        }
        no_reply(c); break;
    }
    case 14: { NEED(8); id=gx(c,p,4); w=win(id); {Pixmap *px=pix(id); if(!w&&!px)ERR(XE_BAD_DRAWABLE,id); REP(0,0); r[1]=w?w->depth:px->depth; wr32(c,r+8,w?(uint32_t)root_of(id):(uint32_t)px->drawable_root); wr16(c,r+12,(uint16_t)(w?w->x:0)); wr16(c,r+14,(uint16_t)(w?w->y:0)); wr16(c,r+16,w?w->w:px->w); wr16(c,r+18,w?w->h:px->h); wr16(c,r+20,w?w->border:0); reply(c,w?w->depth:px->depth,r+8,NULL,0); } break; }
    case 15: { NEED(8); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); count=0; for(i=0;i<XS_MAX_WINDOWS;i++) if(windows[i].live&&windows[i].parent==w->id) count++;
        bytes=(size_t)count*4; extra=(uint8_t *)calloc(1,bytes?bytes:1); if(!extra)ERR(XE_BAD_ALLOC,0); {size_t out=0;uint64_t last=0;while(out<count){Window *best=NULL;for(i=0;i<XS_MAX_WINDOWS;i++)if(windows[i].live&&windows[i].parent==w->id&&windows[i].stack_order>=last&&(!best||windows[i].stack_order<best->stack_order))best=&windows[i];if(!best)break;wr32(c,extra+out*4,best->id);out++;last=best->stack_order+1;}}
        REP(0,bytes); wr32(c,r+8,(uint32_t)root_of(w->id)); wr32(c,r+12,w->parent); wr16(c,r+16,count); reply(c,0,r+8,extra,bytes); free(extra); break; }
    case 16: { /* InternAtom */
        NEED(8); count=gu(c,p,4); if(8+pad4(count)>n)ERR(XE_BAD_LENGTH,0); id=atom_by_name((const char *)p+8,count,!d); REP(0,0); wr32(c,r+8,id); reply(c,0,r+8,NULL,0); break;
    }
    case 17: { NEED(8); id=gx(c,p,4); {const char *nm=atom_name(id); if(!nm)ERR(XE_BAD_ATOM,id); bytes=strlen(nm); REP(0,pad4(bytes)); wr16(c,r+8,(uint16_t)bytes); extra=(uint8_t *)calloc(1,pad4(bytes)?pad4(bytes):1); if(!extra)ERR(XE_BAD_ALLOC,0); memcpy(extra,nm,bytes); reply(c,0,r+8,extra,pad4(bytes)); free(extra);} break; }
    case 18: { /* ChangeProperty */
        NEED(24); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); id=gx(c,p,8); a=gx(c,p,12); if(!atom_name(id)||!atom_name(a))ERR(XE_BAD_ATOM,!atom_name(id)?id:a); d=p[16]; {uint32_t item_count=gx(c,p,20); bytes=d==8?(size_t)item_count:d==16?(size_t)item_count*2:d==32?(size_t)item_count*4:SIZE_MAX;} if(bytes==SIZE_MAX)ERR(XE_BAD_VALUE,d); if(24+pad4(bytes)>n)ERR(XE_BAD_LENGTH,0);
        pr=find_prop(w,id); if(!pr){pr=(Property *)calloc(1,sizeof(*pr));if(!pr)ERR(XE_BAD_ALLOC,0);pr->atom=id;pr->next=w->props;w->props=pr;} if(p[1]!=0 && pr->format && (pr->format!=d || pr->type!=a))ERR(XE_BAD_MATCH,0);
        {uint8_t *nd; size_t nb=bytes+(p[1]==2?pr->bytes:0); if(p[1]==1)nb=bytes+pr->bytes; nd=(uint8_t *)malloc(nb?nb:1); if(!nd)ERR(XE_BAD_ALLOC,0); if(p[1]==1){memcpy(nd,p+24,bytes);if(pr->bytes)memcpy(nd+bytes,pr->data,pr->bytes);}else if(p[1]==2){if(pr->bytes)memcpy(nd,pr->data,pr->bytes);memcpy(nd+pr->bytes,p+24,bytes);}else memcpy(nd,p+24,bytes); free(pr->data);pr->data=nd;pr->bytes=nb;pr->type=a;pr->format=d;}
        prop_event(w,id,0); no_reply(c); break;
    }
    case 19: { NEED(12); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); id=gx(c,p,8); if(!atom_name(id))ERR(XE_BAD_ATOM,id); pr=find_prop(w,id); if(pr){Property **pp=&w->props;while(*pp&&*pp!=pr)pp=&(*pp)->next;if(*pp){*pp=pr->next;free(pr->data);free(pr);}prop_event(w,id,1);} no_reply(c); break; }
    case 20: { /* GetProperty */
        NEED(24); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); id=gx(c,p,8); a=gx(c,p,12); pr=find_prop(w,id);
        if(!pr){REP(0,0);wr32(c,r+8,0);reply(c,0,r+8,NULL,0);break;}
        if(a && a!=pr->type){REP(0,0);wr32(c,r+8,pr->type);wr32(c,r+12,(uint32_t)pr->bytes);reply(c,0,r+8,NULL,0);break;}
        {uint32_t off=gx(c,p,16)*4u, lim=gx(c,p,20)*4u; size_t remain=off<pr->bytes?pr->bytes-off:0; size_t take=remain<lim?remain:lim; take-=take% (pr->format/8); bytes=pad4(take); extra=(uint8_t *)calloc(1,bytes?bytes:1); if(!extra)ERR(XE_BAD_ALLOC,0); if(take)memcpy(extra,pr->data+off,take); REP(0,bytes); r[1]=pr->format; wr32(c,r+8,pr->type);wr32(c,r+12,(uint32_t)(remain-take));wr32(c,r+16,(uint32_t)(take/(pr->format/8)));reply(c,pr->format,r+8,extra,bytes);free(extra);if(d&&remain==take){Property **pp=&w->props;while(*pp&&*pp!=pr)pp=&(*pp)->next;if(*pp){*pp=pr->next;free(pr->data);free(pr);prop_event(w,id,1);}} }
        break;
    }
    case 21: { NEED(8); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); count=0;for(pr=w->props;pr;pr=pr->next)count++;bytes=(size_t)count*4;extra=(uint8_t *)calloc(1,bytes?bytes:1);if(!extra)ERR(XE_BAD_ALLOC,0);j=0;for(pr=w->props;pr;pr=pr->next){wr32(c,extra+j,pr->atom);j+=4;}REP(0,bytes);wr16(c,r+8,count);reply(c,0,r+8,extra,bytes);free(extra);break; }
    case 22: { /* SetSelectionOwner */
        NEED(16); id=gx(c,p,4); a=gx(c,p,8); if(!atom_name(a))ERR(XE_BAD_ATOM,a); if(id && !win(id))ERR(XE_BAD_WINDOW,id);
        {Selection *sel=selection_for(a,1);if(!sel)ERR(XE_BAD_ALLOC,0);if(sel->owner && sel->owner!=id){Window *old=win(sel->owner);if(old){int oi;for(oi=0;oi<XS_MAX_CLIENTS;oi++)if(clients[oi].alive&&old->event_mask[oi]){uint8_t ev[32]={0};ev[0]=29;wr32(&clients[oi],ev+4,old->id);wr32(&clients[oi],ev+8,a);wr32(&clients[oi],ev+12,gx(c,p,12));send_event(&clients[oi],ev);}}}sel->owner=id;sel->time=gx(c,p,12);}
        no_reply(c);break;
    }
    case 23: { NEED(8);a=gx(c,p,4);if(!atom_name(a))ERR(XE_BAD_ATOM,a);Selection *sel=selection_for(a,0);REP(0,0);wr32(c,r+8,sel?sel->owner:0);reply(c,0,r+8,NULL,0);break; }
    case 24: { /* ConvertSelection */
        NEED(24);id=gx(c,p,4);w=win(id);if(!w)ERR(XE_BAD_WINDOW,id);a=gx(c,p,8);if(!atom_name(a))ERR(XE_BAD_ATOM,a);uint32_t target=gx(c,p,12),property=gx(c,p,16),when=gx(c,p,20);if(!atom_name(target))ERR(XE_BAD_ATOM,target);if(property&&!atom_name(property))ERR(XE_BAD_ATOM,property);Selection *sel=selection_for(a,0);uint32_t owner=sel?sel->owner:0;Window *ow=win(owner);if(!ow){uint8_t ev[32]={0};ev[0]=31;wr32(c,ev+4,id);wr32(c,ev+8,a);wr32(c,ev+12,target);wr32(c,ev+16,0);wr32(c,ev+20,when);send_event(c,ev);}else{int oi;for(oi=0;oi<XS_MAX_CLIENTS;oi++)if(clients[oi].alive){uint8_t ev[32]={0};ev[0]=30;wr32(&clients[oi],ev+4,when);wr32(&clients[oi],ev+8,owner);wr32(&clients[oi],ev+12,id);wr32(&clients[oi],ev+16,a);wr32(&clients[oi],ev+20,target);wr32(&clients[oi],ev+24,property);send_event(&clients[oi],ev);}}no_reply(c);break;
    }
    case 25: { NEED(44); id=gx(c,p,4); w=win(id); if(!w)ERR(XE_BAD_WINDOW,id); if(d&0x80){}; /* propagate only to selected event mask */
        {uint32_t want=gx(c,p,8); int sent=0; Window *at=w; for(;;){
            for(i=0;i<XS_MAX_CLIENTS;i++) if(clients[i].alive && ((at->event_mask[i]&want)!=0 || want==0)){uint8_t e[32];memcpy(e,p+12,32);e[0]|=0x80;send_event(&clients[i],e);sent++;}
            if(sent || !d || !at->parent) break;
            at=win(at->parent); if(!at) break;
        }} no_reply(c);break; }
    case 26: { /* GrabPointer: serialize ownership even without a host input backend. */
        NEED(24);
        id=gx(c,p,4); w=win(id); if(!w)ERR(XE_BAD_WINDOW,id);
        if(w->mapped==0){REP(3,0);reply(c,3,r+8,NULL,0);break;}
        if((gu(c,p,8)&~0x7ffcu)!=0)ERR(XE_BAD_VALUE,gu(c,p,8));
        if(p[10]>1||p[11]>1)ERR(XE_BAD_VALUE,p[10]>1?p[10]:p[11]);
        a=gx(c,p,12); if(a&&!win(a))ERR(XE_BAD_WINDOW,a);
        v=gx(c,p,16); if(v&&!cursor(v))ERR(XE_BAD_CURSOR,v);
        if(pointer_grab_slot>=0&&pointer_grab_slot!=c->slot){REP(1,0);reply(c,1,r+8,NULL,0);break;}
        pointer_grab_slot=c->slot; pointer_grab_window=id; active_cursor=v?v:w->cursor;
        REP(0,0); reply(c,0,r+8,NULL,0); break;
    }
    case 27: { NEED(8); if(pointer_grab_slot==c->slot){pointer_grab_slot=-1;pointer_grab_window=0;active_cursor=0;} no_reply(c);break; }
    case 28: { /* Passive button grabs are validated but input delivery is backend-dependent. */
        NEED(24); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4));
        if((gu(c,p,8)&~0x7ffcu)!=0)ERR(XE_BAD_VALUE,gu(c,p,8));
        if(p[10]>1||p[11]>1)ERR(XE_BAD_VALUE,p[10]>1?p[10]:p[11]);
        id=gx(c,p,12); if(id&&!win(id))ERR(XE_BAD_WINDOW,id);
        id=gx(c,p,16); if(id&&!cursor(id))ERR(XE_BAD_CURSOR,id);
        if(p[20]!=0 && (p[20]>5 && p[20]!=255))ERR(XE_BAD_VALUE,p[20]);
        if(gu(c,p,22)!=0x8000u && (gu(c,p,22)&~0x00ffu))ERR(XE_BAD_VALUE,gu(c,p,22));
        no_reply(c);break;
    }
    case 29: { NEED(12); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); if(p[1]!=0&&p[1]>5&&p[1]!=255)ERR(XE_BAD_VALUE,p[1]); if(gu(c,p,8)!=0x8000u&&(gu(c,p,8)&~0x00ffu))ERR(XE_BAD_VALUE,gu(c,p,8)); no_reply(c);break; }
    case 30: { NEED(16); id=gx(c,p,4); if(id&&!cursor(id))ERR(XE_BAD_CURSOR,id); if(gu(c,p,12)&~0x7ffcu)ERR(XE_BAD_VALUE,gu(c,p,12)); if(pointer_grab_slot==c->slot)active_cursor=id; no_reply(c);break; }
    case 31: { /* GrabKeyboard */
        NEED(16); id=gx(c,p,4); w=win(id); if(!w)ERR(XE_BAD_WINDOW,id);
        if(p[13]>1||p[14]>1)ERR(XE_BAD_VALUE,p[13]>1?p[13]:p[14]);
        if(!w->mapped){REP(3,0);reply(c,3,r+8,NULL,0);break;}
        if(keyboard_grab_slot>=0&&keyboard_grab_slot!=c->slot){REP(1,0);reply(c,1,r+8,NULL,0);break;}
        keyboard_grab_slot=c->slot; keyboard_grab_window=id; REP(0,0);reply(c,0,r+8,NULL,0);break;
    }
    case 32: { NEED(8); if(keyboard_grab_slot==c->slot){keyboard_grab_slot=-1;keyboard_grab_window=0;} no_reply(c);break; }
    case 33: { NEED(16); w=win(gx(c,p,4));if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4));if(gu(c,p,8)!=0x8000u&&(gu(c,p,8)&~0x00ffu))ERR(XE_BAD_VALUE,gu(c,p,8));if(p[10]&&p[10]<8)ERR(XE_BAD_VALUE,p[10]);if(p[11]>1||p[12]>1)ERR(XE_BAD_VALUE,p[11]>1?p[11]:p[12]);no_reply(c);break; }
    case 34: { NEED(12); w=win(gx(c,p,4));if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4));if(gu(c,p,8)!=0x8000u&&(gu(c,p,8)&~0x00ffu))ERR(XE_BAD_VALUE,gu(c,p,8));if(p[1]&&p[1]<8)ERR(XE_BAD_VALUE,p[1]);no_reply(c);break; }
    case 35: { NEED(8); if(d>7)ERR(XE_BAD_VALUE,d); no_reply(c);break; }
    case 36: { NEED(4); if(server_grab_slot>=0&&server_grab_slot!=c->slot){/* A client cannot pass another client's server grab. */no_reply(c);break;}server_grab_slot=c->slot;no_reply(c);break; }
    case 37: { NEED(4); if(server_grab_slot==c->slot)server_grab_slot=-1; no_reply(c);break; }
    case 38: { /* QueryPointer */
        NEED(8); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); {int ox,oy;window_root_xy(w,&ox,&oy);REP(1,0);wr32(c,r+8,XS_ROOT);wr32(c,r+12,0);wr16(c,r+16,(uint16_t)pointer_x);wr16(c,r+18,(uint16_t)pointer_y);wr16(c,r+20,(uint16_t)((int)pointer_x-ox));wr16(c,r+22,(uint16_t)((int)pointer_y-oy));wr16(c,r+24,input_state);r[26]=1;reply(c,1,r+8,NULL,0);}break;
    }
    case 39: { NEED(16); REP(0,0); reply(c,0,r+8,NULL,0);break; }
    case 40: { NEED(16); w=win(gx(c,p,4)); par=win(gx(c,p,8)); if(!w||!par)ERR(XE_BAD_WINDOW,!w?gx(c,p,4):gx(c,p,8)); {int sx,sy,dx,dy;window_root_xy(w,&sx,&sy);window_root_xy(par,&dx,&dy);int tx=sx+gs(c,p,12)-dx,ty=sy+gs(c,p,14)-dy;REP(1,0);wr32(c,r+8,0);wr16(c,r+12,(uint16_t)tx);wr16(c,r+14,(uint16_t)ty);reply(c,1,r+8,NULL,0);}break; }
    case 41: { NEED(24);uint32_t srcid=gx(c,p,4),dstid=gx(c,p,8);Window *src=srcid?win(srcid):NULL,*dst=dstid?win(dstid):NULL;if(srcid&&!src)ERR(XE_BAD_WINDOW,srcid);if(dstid&&!dst)ERR(XE_BAD_WINDOW,dstid);int ok=1;if(src){int ox,oy;window_root_xy(src,&ox,&oy);int xx=ox+gs(c,p,20);int yy=oy+gs(c,p,22);if(xx<ox+gs(c,p,12)||yy<oy+gs(c,p,14)||xx>=ox+gs(c,p,12)+gu(c,p,16)||yy>=oy+gs(c,p,14)+gu(c,p,18))ok=0;}if(ok){if(dst){int ox,oy;window_root_xy(dst,&ox,&oy);pointer_x=(uint32_t)(ox+gs(c,p,20));pointer_y=(uint32_t)(oy+gs(c,p,22));}else{pointer_x=(uint32_t)gs(c,p,20);pointer_y=(uint32_t)gs(c,p,22);}}no_reply(c);break; }
    case 42: { NEED(12);id=gx(c,p,4);if(id>1&&!win(id))ERR(XE_BAD_WINDOW,id);input_focus=id;no_reply(c);break; }
    case 43: REP(1,0);wr32(c,r+8,input_focus);reply(c,1,r+8,NULL,0);break;
    case 44: { REP(0,32); reply(c,0,r+8,pressed_keys,sizeof(pressed_keys)); break; }
    case 45: { /* OpenFont */
        NEED(12); id=gx(c,p,4); count=gu(c,p,8); if(12+pad4(count)>n)ERR(XE_BAD_LENGTH,0); if(!valid_new_id(c,id))ERR(XE_BAD_ID,id);
        for(i=0;i<XS_MAX_FONTS;i++) if(!fonts[i].live) {
            fonts[i].live=1; fonts[i].id=id; fonts[i].owner=c->idbase;
            memcpy(fonts[i].name,p+12,count<127?count:127); fonts[i].name[count<127?count:127]=0;
            /* XLFD aliases containing Arial use Arial; fixed/console/mono use console.ttf. */
            { char lname[128]; size_t q; for(q=0;q<sizeof(lname)-1 && q<count;q++) lname[q]=(char)tolower(p[12+q]); lname[q]=0;
              fonts[i].renderer = (strstr(lname,"arial") || strstr(lname,"helvetica") || strstr(lname,"sans")) ? xserv_arial_font : xserv_console_font; }
            break;
        }
        if(i==XS_MAX_FONTS) ERR(XE_BAD_ALLOC,0);
        no_reply(c); break;
    }
    case 46: { NEED(8); id=gx(c,p,4); {Font *f=font(id);if(!f)ERR(XE_BAD_FONT,id);if(f->owner!=c->idbase)ERR(XE_BAD_ACCESS,id);memset(f,0,sizeof(*f));}no_reply(c);break; }
    case 47: { /* QueryFont: X11's 48-byte FontInfo followed by CHARINFO records. */
        NEED(8);
        id=gx(c,p,4);
        {
            Font *f=font(id);
            GC *qg=gc(id);
            SFT_Font *renderer;
            SFT sft;
            SFT_LMetrics lm;
            uint8_t *body;
            int16_t min_l=0x7fff, min_r=0x7fff, min_w=0x7fff, min_a=0x7fff, min_d=0x7fff;
            int16_t max_l=(int16_t)-0x7fff, max_r=(int16_t)-0x7fff, max_w=(int16_t)-0x7fff;
            int16_t max_a=(int16_t)-0x7fff, max_d=(int16_t)-0x7fff;
            int16_t font_ascent=12, font_descent=4;
            unsigned all_exist=1;
            if(!f && !qg) ERR(XE_BAD_FONT,id);
            renderer=f ? f->renderer : font_renderer_for_gc(qg);
            memset(&sft,0,sizeof(sft)); sft.font=renderer; sft.xScale=16.0; sft.yScale=16.0; sft.flags=SFT_DOWNWARD_Y;
            if(renderer && sft_lmetrics(&sft,&lm)==0) {
                font_ascent=(int16_t)(lm.ascender>=0?lm.ascender+0.5:lm.ascender-0.5);
                font_descent=(int16_t)(lm.descender<=0?-(lm.descender-0.5):-(lm.descender+0.5));
            }
            body=(uint8_t *)calloc(1,52u+256u*12u);
            if(!body) ERR(XE_BAD_ALLOC,0);
            for(i=0;i<256;i++) {
                SFT_Glyph glyph; SFT_GMetrics gm;
                int16_t l=0,rgt=0,cw=0,asc=0,desc=0;
                if(!renderer || sft_lookup(&sft,(uint32_t)i,&glyph)<0 || sft_gmetrics(&sft,glyph,&gm)<0) {
                    all_exist=0;
                } else {
                    double v;
                    v=gm.leftSideBearing; l=(int16_t)(v>=0?v+0.5:v-0.5);
                    v=gm.advanceWidth; cw=(int16_t)(v>=0?v+0.5:v-0.5);
                    rgt=(int16_t)(l+(gm.minWidth>0?gm.minWidth:0));
                    if(gm.yOffset<0) asc=(int16_t)(-gm.yOffset);
                    if(gm.yOffset+gm.minHeight>0) desc=(int16_t)(gm.yOffset+gm.minHeight);
                }
                { uint8_t *ci=body+52u+(size_t)i*12u;
                  wr16(c,ci,(uint16_t)l); wr16(c,ci+2,(uint16_t)rgt); wr16(c,ci+4,(uint16_t)cw);
                  wr16(c,ci+6,(uint16_t)asc); wr16(c,ci+8,(uint16_t)desc); wr16(c,ci+10,0); }
                if(l<min_l) min_l=l;
                if(rgt<min_r) min_r=rgt;
                if(cw<min_w) min_w=cw;
                if(asc<min_a) min_a=asc;
                if(desc<min_d) min_d=desc;
                if(l>max_l) max_l=l;
                if(rgt>max_r) max_r=rgt;
                if(cw>max_w) max_w=cw;
                if(asc>max_a) max_a=asc;
                if(desc>max_d) max_d=desc;
            }
            /* XCharInfo: lbearing, rbearing, width, ascent, descent, attributes. */
            wr16(c,body,(uint16_t)min_l); wr16(c,body+2,(uint16_t)min_r); wr16(c,body+4,(uint16_t)min_w);
            wr16(c,body+6,(uint16_t)min_a); wr16(c,body+8,(uint16_t)min_d);
            wr16(c,body+16,(uint16_t)max_l); wr16(c,body+18,(uint16_t)max_r); wr16(c,body+20,(uint16_t)max_w);
            wr16(c,body+22,(uint16_t)max_a); wr16(c,body+24,(uint16_t)max_d);
            /* XQueryFontReply has a second 32-bit alignment pad after maxBounds. */
            wr16(c,body+32,0); wr16(c,body+34,255); wr16(c,body+36,0); wr16(c,body+38,0);
            body[40]=0; body[41]=0; body[42]=0; body[43]=(uint8_t)all_exist;
            wr16(c,body+44,(uint16_t)font_ascent); wr16(c,body+46,(uint16_t)font_descent); wr32(c,body+48,256);
            REP(0,28u+256u*12u); reply(c,0,body,body+24,28u+256u*12u); free(body);
        }
        break;
    }
    case 48: { /* QueryTextExtents: calculate advances and vertical bounds from Schrift. */
        NEED(8); id=gx(c,p,4); if(!font(id)&&!gc(id))ERR(XE_BAD_FONT,id); if((n-8)%2)ERR(XE_BAD_LENGTH,0);
        {
            Font *f=font(id); GC *qg=gc(id); SFT_Font *renderer=f?f->renderer:font_renderer_for_gc(qg);
            SFT sft; SFT_LMetrics lm; int32_t width=0,left=0,right=0; int16_t ascent=0,descent=0,fa=12,fd=4;
            size_t nch=(n-8)/2;
            memset(&sft,0,sizeof(sft)); sft.font=renderer; sft.xScale=16.0; sft.yScale=16.0; sft.flags=SFT_DOWNWARD_Y;
            if(renderer && sft_lmetrics(&sft,&lm)==0){fa=(int16_t)(lm.ascender>=0?lm.ascender+0.5:lm.ascender-0.5);fd=(int16_t)(lm.descender<=0?-(lm.descender-0.5):-(lm.descender+0.5));}
            for(i=0;i<nch;i++) {
                uint32_t cp=gu(c,p,8+i*2); SFT_Glyph glyph; SFT_GMetrics gm;
                if(renderer && sft_lookup(&sft,cp,&glyph)==0 && sft_gmetrics(&sft,glyph,&gm)==0) {
                    int32_t l=width+(int32_t)(gm.leftSideBearing+(gm.leftSideBearing>=0?0.5:-0.5));
                    int32_t rr=l+(gm.minWidth>0?gm.minWidth:0);
                    int32_t a=gm.yOffset<0?-gm.yOffset:0, dsc=gm.yOffset+gm.minHeight>0?gm.yOffset+gm.minHeight:0;
                    if(a>ascent) ascent=(int16_t)a;
                    if(dsc>descent) descent=(int16_t)dsc;
                    if(l<left) left=l;
                    if(rr>right) right=rr;
                    width+=(int32_t)(gm.advanceWidth+(gm.advanceWidth>=0?0.5:-0.5));
                }
            }
            REP(0,0); wr16(c,r+8,(uint16_t)fa); wr16(c,r+10,(uint16_t)fd);
            wr16(c,r+12,(uint16_t)ascent); wr16(c,r+14,(uint16_t)descent);
            wr32(c,r+16,(uint32_t)width); wr32(c,r+20,(uint32_t)left); wr32(c,r+24,(uint32_t)right);
            reply(c,0,r+8,NULL,0);
        }
        break;
    }
    case 49: { /* ListFonts: return fixed */
        NEED(8); {const char *nm="fixed";uint8_t ex[8]={5,'f','i','x','e','d',0,0};REP(1,8);wr16(c,r+8,1);reply(c,1,r+8,ex,8);(void)nm;}break;
    }
    case 50: { /* ListFontsWithInfo: empty match list, terminated per protocol. */
        uint8_t body[52]; memset(body,0,sizeof(body)); REP(0,28); reply(c,0,body,(const uint8_t *)body+24,28); break;
    }
    case 51: no_reply(c);break;
    case 52: {uint8_t ex[4]={0};REP(0,4);wr16(c,r+8,0);reply(c,0,r+8,ex,4);break;}
    case 53: { /* CreatePixmap */
        NEED(16); id=gx(c,p,4); a=gx(c,p,8); w=win(a); {Pixmap *pp=pix(a);if(!w&&!pp)ERR(XE_BAD_DRAWABLE,a);} if(!valid_new_id(c,id))ERR(XE_BAD_ID,id); count=gu(c,p,12);{uint16_t hh=gu(c,p,14);uint8_t depth=d; if(depth!=1&&depth!=4&&depth!=8&&depth!=24&&depth!=32)ERR(XE_BAD_VALUE,depth); if(!count||!hh||(uint64_t)count*hh>XS_MAX_SURFACE_PIXELS)ERR(XE_BAD_VALUE,0);for(i=0;i<XS_MAX_PIXMAPS;i++)if(!pixmaps[i].live)break;if(i==XS_MAX_PIXMAPS)ERR(XE_BAD_ALLOC,0);pixmaps[i].pixels=(uint32_t *)calloc((size_t)count*hh,sizeof(uint32_t));if(!pixmaps[i].pixels)ERR(XE_BAD_ALLOC,0);pixmaps[i].live=1;pixmaps[i].id=id;pixmaps[i].owner=c->idbase;pixmaps[i].w=count;pixmaps[i].h=hh;pixmaps[i].depth=depth;pixmaps[i].drawable_root=(uint32_t)root_of(a);}no_reply(c);break;
    }
    case 54: { NEED(8); id=gx(c,p,4); {Pixmap *pp=pix(id);if(!pp)ERR(XE_BAD_PIXMAP,id);free(pp->pixels);memset(pp,0,sizeof(*pp));}no_reply(c);break; }
    case 55: { /* CreateGC */
        NEED(16); id=gx(c,p,4); a=gx(c,p,8); s=surface(a); if(!s.pixels)ERR(XE_BAD_DRAWABLE,a); if(!valid_new_id(c,id))ERR(XE_BAD_ID,id); for(i=0;i<XS_MAX_GCS;i++)if(!gcs[i].live)break;if(i==XS_MAX_GCS)ERR(XE_BAD_ALLOC,0);g=&gcs[i];memset(g,0,sizeof(*g));g->live=1;g->id=id;g->owner=c->idbase;g->drawable_root=(uint32_t)root_of(a);g->fg=XS_BLACK;g->bg=XS_WHITE;g->plane_mask=0xffffffffu;g->function=3;g->graphics_exposures=1;g->line_width=0;mask=gx(c,p,12);bytes=16;for(i=0;i<23;i++)if(mask&(1u<<i)){if(bytes+4>n)ERR(XE_BAD_LENGTH,0);
            v=gx(c,p,bytes);bytes+=4;switch(i){case 0:if(v>15)ERR(XE_BAD_VALUE,v);g->function=v;break;case 1:g->plane_mask=v;break;case 2:g->fg=v;break;case 3:g->bg=v;break;case 4:g->line_width=v;break;case 5:if(v>2)ERR(XE_BAD_VALUE,v);g->line_style=(uint8_t)v;break;case 6:if(v>3)ERR(XE_BAD_VALUE,v);g->cap_style=(uint8_t)v;break;case 7:if(v>2)ERR(XE_BAD_VALUE,v);g->join_style=(uint8_t)v;break;case 8:if(v>3)ERR(XE_BAD_VALUE,v);g->fill_style=(uint8_t)v;break;case 9:if(v>1)ERR(XE_BAD_VALUE,v);g->fill_rule=(uint8_t)v;break;case 10:g->tile=v;break;case 11:g->stipple=v;break;case 12:g->tile_x=(int16_t)v;break;case 13:g->tile_y=(int16_t)v;break;case 14:g->font=v;break;case 15:g->subwindow_mode=v;break;case 16:g->graphics_exposures=v;break;case 17:g->clip_x=(int16_t)v;break;case 18:g->clip_y=(int16_t)v;break;case 19:g->clip_mask=v;break;case 20:g->dash_offset=(uint16_t)v;break;case 21:g->dashes[0]=(uint8_t)v;g->dash_count=1;break;case 22:if(v>1)ERR(XE_BAD_VALUE,v);g->arc_mode=(uint8_t)v;break;default:break;}}no_reply(c);break;
    }
    case 56: { NEED(12);g=gc(gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,4));mask=gx(c,p,8);bytes=12;for(i=0;i<23;i++)if(mask&(1u<<i)){if(bytes+4>n)ERR(XE_BAD_LENGTH,0);
            v=gx(c,p,bytes);bytes+=4;switch(i){case 0:if(v>15)ERR(XE_BAD_VALUE,v);g->function=v;break;case 1:g->plane_mask=v;break;case 2:g->fg=v;break;case 3:g->bg=v;break;case 4:g->line_width=v;break;case 5:if(v>2)ERR(XE_BAD_VALUE,v);g->line_style=(uint8_t)v;break;case 6:if(v>3)ERR(XE_BAD_VALUE,v);g->cap_style=(uint8_t)v;break;case 7:if(v>2)ERR(XE_BAD_VALUE,v);g->join_style=(uint8_t)v;break;case 8:if(v>3)ERR(XE_BAD_VALUE,v);g->fill_style=(uint8_t)v;break;case 9:if(v>1)ERR(XE_BAD_VALUE,v);g->fill_rule=(uint8_t)v;break;case 10:g->tile=v;break;case 11:g->stipple=v;break;case 12:g->tile_x=(int16_t)v;break;case 13:g->tile_y=(int16_t)v;break;case 14:g->font=v;break;case 15:g->subwindow_mode=v;break;case 16:g->graphics_exposures=v;break;case 17:g->clip_x=(int16_t)v;break;case 18:g->clip_y=(int16_t)v;break;case 19:g->clip_mask=v;break;case 20:g->dash_offset=(uint16_t)v;break;case 21:g->dashes[0]=(uint8_t)v;g->dash_count=1;break;case 22:if(v>1)ERR(XE_BAD_VALUE,v);g->arc_mode=(uint8_t)v;break;default:break;}}no_reply(c);break; }
    case 57: { NEED(16);GC *src=gc(gx(c,p,4)),*dst=gc(gx(c,p,8));if(!src||!dst)ERR(XE_BAD_GC,!src?gx(c,p,4):gx(c,p,8));mask=gx(c,p,12);if(mask&1)dst->function=src->function;if(mask&2)dst->plane_mask=src->plane_mask;if(mask&4)dst->fg=src->fg;if(mask&8)dst->bg=src->bg;if(mask&16)dst->line_width=src->line_width;if(mask&32)dst->line_style=src->line_style;if(mask&64)dst->cap_style=src->cap_style;if(mask&128)dst->join_style=src->join_style;if(mask&256)dst->fill_style=src->fill_style;if(mask&512)dst->fill_rule=src->fill_rule;if(mask&1024)dst->tile=src->tile;if(mask&2048)dst->stipple=src->stipple;if(mask&4096)dst->tile_x=src->tile_x;if(mask&8192)dst->tile_y=src->tile_y;if(mask&16384)dst->font=src->font;if(mask&32768)dst->subwindow_mode=src->subwindow_mode;if(mask&65536)dst->graphics_exposures=src->graphics_exposures;if(mask&131072)dst->clip_x=src->clip_x;if(mask&262144)dst->clip_y=src->clip_y;if(mask&524288)dst->clip_mask=src->clip_mask;if(mask&1048576)dst->dash_offset=src->dash_offset;if(mask&2097152){dst->dash_count=src->dash_count;memcpy(dst->dashes,src->dashes,sizeof(dst->dashes));}if(mask&4194304)dst->arc_mode=src->arc_mode;no_reply(c);break; }
    case 58: { /* SetDashes */
        NEED(12); g=gc(gx(c,p,4)); if(!g)ERR(XE_BAD_GC,gx(c,p,4));
        count=gu(c,p,10); if(!count || count>64)ERR(XE_BAD_VALUE,count);
        if(12+pad4(count)!=n)ERR(XE_BAD_LENGTH,0);
        g->dash_offset=gu(c,p,8); g->dash_count=(uint8_t)count; memcpy(g->dashes,p+12,count); no_reply(c); break;
    }
    case 59: { /* SetClipRectangles */
        NEED(12); g=gc(gx(c,p,4)); if(!g)ERR(XE_BAD_GC,gx(c,p,4));
        if(d>3 || ((n-12)%8)!=0)ERR(XE_BAD_VALUE,d);
        g->clip_x=gs(c,p,8); g->clip_y=gs(c,p,10); g->clip_rect_count=(n-12)/8;
        if(g->clip_rect_count>64)ERR(XE_BAD_ALLOC,0);
        for(i=0;i<g->clip_rect_count;i++){g->clip_rects[i].x=gs(c,p,12+i*8);g->clip_rects[i].y=gs(c,p,14+i*8);g->clip_rects[i].w=gu(c,p,16+i*8);g->clip_rects[i].h=gu(c,p,18+i*8);}
        g->clip_enabled=1; no_reply(c); break;
    }
    case 60: { NEED(8);g=gc(gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,4));memset(g,0,sizeof(*g));no_reply(c);break; }
    case 61: { NEED(16);w=win(gx(c,p,4));if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4));int x=gs(c,p,8),y=gs(c,p,10),ww=gu(c,p,12),hh=gu(c,p,14);if(!ww)ww=w->w;if(!hh)hh=w->h;fill_rect(surface(w->id),NULL,x,y,ww,hh,w->background);if(d)event_expose(w,x,y,ww,hh);no_reply(c);break; }
    case 62: case 63: { /* CopyArea / CopyPlane */
        NEED(op==62?28:32);
        if (d != 0) ERR(XE_BAD_VALUE, d);
        Surface src=surface(gx(c,p,4)),dst=surface(gx(c,p,8)); g=gc(gx(c,p,12));
        if(!src.pixels||!dst.pixels)ERR(XE_BAD_DRAWABLE,!src.pixels?gx(c,p,4):gx(c,p,8));
        if(!g)ERR(XE_BAD_GC,gx(c,p,12));
        if((op==62 && src.depth!=dst.depth) || (uint32_t)root_of(gx(c,p,8))!=g->drawable_root)ERR(XE_BAD_MATCH,0);
        {int sx=gs(c,p,16),sy=gs(c,p,18),dx=gs(c,p,20),dy=gs(c,p,22),ww=gu(c,p,24),hh=gu(c,p,26); uint32_t *tmp=NULL; size_t np=(size_t)ww*hh;
         if(np>XS_MAX_SURFACE_PIXELS)ERR(XE_BAD_ALLOC,0);
         tmp=(uint32_t *)calloc(np?np:1,sizeof(uint32_t)); if(!tmp)ERR(XE_BAD_ALLOC,0);
         if(op==63){uint32_t plane=gx(c,p,28),valid=(src.depth>=32?0xffffffffu:((1u<<src.depth)-1u)); if(!plane || (plane&(plane-1u)) || (plane&~valid)){free(tmp);ERR(XE_BAD_VALUE,plane);} }
         for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){int ax=sx+xx,ay=sy+yy;if(ax>=0&&ay>=0&&ax<src.w&&ay<src.h)tmp[(size_t)yy*ww+xx]=src.pixels[(size_t)ay*src.w+(size_t)ax];}
         for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){uint32_t px=tmp[(size_t)yy*ww+xx]; if(op==63)px=(px&gx(c,p,28))?g->fg:g->bg; draw_pixel(dst,g,dx+xx,dy+yy,px);}
         free(tmp);
         if (g->graphics_exposures)
             send_copy_exposure(c, op, gx(c,p,8), sx, sy, dx, dy, ww, hh, src.w, src.h);
        } no_reply(c);break;
    }
    case 64: case 65: { NEED(12);s=surface(gx(c,p,4));g=gc(gx(c,p,8));if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,8));int x=0,y=0;for(i=12;i+4<=n;i+=4){int nx=gs(c,p,i),ny=gs(c,p,i+2);if(d==1){nx+=x;ny+=y;}if(op==64)draw_pixel(s,g,nx,ny,g->fg);else if(i>12)draw_line(s,g,x,y,nx,ny,g->fg);x=nx;y=ny;}no_reply(c);break; }
    case 66: { NEED(12);s=surface(gx(c,p,4));g=gc(gx(c,p,8));if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,8));for(i=12;i+8<=n;i+=8)draw_line(s,g,gs(c,p,i),gs(c,p,i+2),gs(c,p,i+4),gs(c,p,i+6),g->fg);no_reply(c);break; }
    case 67: { NEED(12);s=surface(gx(c,p,4));g=gc(gx(c,p,8));if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,8));if((n-12)%8)ERR(XE_BAD_LENGTH,0);for(i=12;i+8<=n;i+=8)outline_rect(s,g,gs(c,p,i),gs(c,p,i+2),gu(c,p,i+4),gu(c,p,i+6),g->fg);no_reply(c);break; }
    case 68: case 71: { /* PolyArc / PolyFillArc; angle spans use a complete ellipse in this compact raster backend. */
        NEED(12); s=surface(gx(c,p,4)); g=gc(gx(c,p,8)); if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4)); if(!g)ERR(XE_BAD_GC,gx(c,p,8)); if((n-12)%12)ERR(XE_BAD_LENGTH,0);
        for(i=12;i+12<=n;i+=12) draw_ellipse(s,g,gs(c,p,i),gs(c,p,i+2),gu(c,p,i+4),gu(c,p,i+6),g->fg,op==71);
        no_reply(c); break;
    }
    case 69: { /* FillPoly */
        NEED(16); s=surface(gx(c,p,4)); g=gc(gx(c,p,8));
        if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));
        if(!g)ERR(XE_BAD_GC,gx(c,p,8));
        if(d!=0 || p[12]>2 || p[13]>1 || ((n-16)%4))
            ERR(XE_BAD_VALUE,d!=0?d:(p[13]>1?p[13]:p[12]));
        count=(uint16_t)((n-16)/4); if(count>2048)ERR(XE_BAD_ALLOC,0);
        {int *xs=(int *)malloc((size_t)count*sizeof(int));
         int *ys=(int *)malloc((size_t)count*sizeof(int));
         if(!xs||!ys){free(xs);free(ys);ERR(XE_BAD_ALLOC,0);}
         int px=0,py=0;
         for(i=0;i<count;i++){
             int xx=gs(c,p,16+i*4),yy=gs(c,p,18+i*4);
             if(p[13]){xx+=px;yy+=py;}
             xs[i]=xx;ys[i]=yy;px=xx;py=yy;
         }
         fill_polygon(s,g,xs,ys,count,g->fg); free(xs);free(ys);}
        no_reply(c); break;
    }
    case 70: { NEED(12);s=surface(gx(c,p,4));g=gc(gx(c,p,8));if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,8));for(i=12;i+8<=n;i+=8)fill_rect(s,g,gs(c,p,i),gs(c,p,i+2),gu(c,p,i+4),gu(c,p,i+6),g->fg);no_reply(c);break; }
    case 72: { /* PutImage: Bitmap, XYPixmap and ZPixmap. */
        NEED(24);s=surface(gx(c,p,4));g=gc(gx(c,p,8));if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));if(!g)ERR(XE_BAD_GC,gx(c,p,8));
        {int ww=gu(c,p,12),hh=gu(c,p,14),dx=gs(c,p,16),dy=gs(c,p,18),left=p[20],depth=p[21],fmt=p[1];size_t stride,need,pos=24;
         if(fmt==2){unsigned bpp=s.depth==24?32u:1u;stride=pad4(((size_t)ww*bpp+7u)/8u);need=stride*(size_t)hh;if(depth!=s.depth)ERR(XE_BAD_MATCH,depth);if(24+need>n)ERR(XE_BAD_LENGTH,0);
            for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){uint32_t px=0;if(s.depth==24){size_t q=pos+(size_t)yy*stride+(size_t)xx*4;px=(uint32_t)p[q]|((uint32_t)p[q+1]<<8)|((uint32_t)p[q+2]<<16)|((uint32_t)p[q+3]<<24);}else{size_t q=pos+(size_t)yy*stride+(size_t)xx/8u;px=(p[q]>>(xx&7))&1u;}if(dx+xx>=0&&dy+yy>=0&&dx+xx<s.w&&dy+yy<s.h)draw_pixel(s,g,dx+xx,dy+yy,px);}
         } else if(fmt==0){stride=pad4(((size_t)left+(size_t)ww+7u)/8u);need=stride*(size_t)hh;if(depth!=1||24+need>n)ERR(depth!=1?XE_BAD_MATCH:XE_BAD_LENGTH,depth);for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){size_t q=pos+(size_t)yy*stride+((size_t)left+(size_t)xx)/8u;uint32_t px=(p[q]>>(((unsigned)left+(unsigned)xx)&7u))&1u;draw_pixel(s,g,dx+xx,dy+yy,px?g->fg:g->bg);}
         } else if(fmt==1){unsigned planes=(unsigned)depth;if(!planes||planes>24||depth!=s.depth)ERR(XE_BAD_MATCH,depth);stride=pad4(((size_t)left+(size_t)ww+7u)/8u);need=stride*(size_t)hh*planes;if(24+need>n)ERR(XE_BAD_LENGTH,0);for(unsigned pl=0;pl<planes;pl++){unsigned bit=planes-1u-pl;for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){size_t q=pos+((size_t)pl*hh+(size_t)yy)*stride+((size_t)left+(size_t)xx)/8u;uint32_t one=(p[q]>>(((unsigned)left+(unsigned)xx)&7u))&1u;if(one&&dx+xx>=0&&dy+yy>=0&&dx+xx<s.w&&dy+yy<s.h){size_t at=(size_t)(dy+yy)*s.w+(size_t)(dx+xx);uint32_t old=s.pixels[at];draw_pixel(s,g,dx+xx,dy+yy,old|(1u<<bit));}}}
         } else ERR(XE_BAD_VALUE,fmt);
        }
        no_reply(c);break;
    }
    case 73: { /* GetImage: XY and Z image formats. */
        NEED(20); s=surface(gx(c,p,4)); if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4));
        {int x=gs(c,p,8),y=gs(c,p,10),ww=gu(c,p,12),hh=gu(c,p,14); uint32_t pm=gx(c,p,16); size_t stride, raw, padded, k=0;
         if(d!=1 && d!=2)ERR(XE_BAD_VALUE,d);
         if(!ww || !hh)ERR(XE_BAD_VALUE,!ww?ww:hh);
         if(d==2) {
             if(s.depth==24){stride=pad4((size_t)ww*4u);raw=stride*(size_t)hh;}
             else {stride=pad4(((size_t)ww+7u)/8u);raw=stride*(size_t)hh;}
         } else {
             uint32_t valid=s.depth>=32?0xffffffffu:((1u<<s.depth)-1u); unsigned planes=0; pm &= valid;
             for(i=0;i<32;i++)if(pm&(1u<<i))planes++;
             stride=pad4(((size_t)ww+7u)/8u); raw=stride*(size_t)hh*planes;
         }
         padded=pad4(raw); if(padded>XS_MAX_REQ)ERR(XE_BAD_ALLOC,0); extra=(uint8_t *)calloc(1,padded?padded:1); if(!extra)ERR(XE_BAD_ALLOC,0);
         if(d==2) {
             for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){uint32_t z=0;if(x+xx>=0&&y+yy>=0&&x+xx<s.w&&y+yy<s.h)z=s.pixels[(size_t)(y+yy)*s.w+(size_t)(x+xx)]; if(s.depth==24){size_t q=(size_t)yy*stride+(size_t)xx*4u;extra[q]=(uint8_t)z;extra[q+1]=(uint8_t)(z>>8);extra[q+2]=(uint8_t)(z>>16);extra[q+3]=(uint8_t)(z>>24);}else if(z&1u)extra[(size_t)yy*stride+(size_t)xx/8u]|=(uint8_t)(1u<<(xx&7));}
         } else {
             uint32_t valid=s.depth>=32?0xffffffffu:((1u<<s.depth)-1u); unsigned plane_count=0; for(i=0;i<32;i++)if((pm&valid)&(1u<<i))plane_count++;
             for(int bit=s.depth-1;bit>=0;bit--)if(pm&(1u<<bit)){ for(int yy=0;yy<hh;yy++)for(int xx=0;xx<ww;xx++){uint32_t z=0;if(x+xx>=0&&y+yy>=0&&x+xx<s.w&&y+yy<s.h)z=s.pixels[(size_t)(y+yy)*s.w+(size_t)(x+xx)];if(z&(1u<<bit)){size_t q=k+(size_t)yy*stride+(size_t)xx/8u;extra[q]|=(uint8_t)(1u<<(xx&7));}}k+=stride*(size_t)hh; }
             (void)plane_count;
         }
         REP(0,padded); r[1]=s.depth; wr32(c,r+8,win(gx(c,p,4))?XS_VISUAL:0); reply(c,s.depth,r+8,extra,padded); free(extra);
        } break;
    }
    case 74: case 75: { /* PolyText8 / PolyText16 */
        NEED(16); s=surface(gx(c,p,4)); g=gc(gx(c,p,8)); if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4)); if(!g)ERR(XE_BAD_GC,gx(c,p,8));
        {int x=gs(c,p,12),baseline=gs(c,p,14); size_t off=16; while(off<n){
            size_t rem=n-off; uint8_t len,delta; int padding=1;
            /* Protocol text lists are padded to a four-byte boundary. */
            if(rem<=3){for(i=0;i<rem;i++)if(p[off+i]!=0){padding=0;break;}if(padding)break;}
            len=p[off++];
            if(len==255){if(off+4>n)ERR(XE_BAD_LENGTH,0);off+=4;continue;}
            if(off>=n)ERR(XE_BAD_LENGTH,0);
            delta=p[off++];x+=(int8_t)delta;
            if(op==74){if(off+(size_t)len>n)ERR(XE_BAD_LENGTH,0);draw_text8(s,g,x,baseline,p+off,len);off+=len;x+=(int)len*8;}
            else{if(off+(size_t)len*2>n)ERR(XE_BAD_LENGTH,0);for(i=0;i<len;i++){uint32_t ch=((uint32_t)p[off+i*2]<<8)|p[off+i*2+1];int adv=draw_ttf_char(s,g,x,baseline,ch,g->fg);x+=adv>0?adv:8;}off+=(size_t)len*2;}
        } }
        no_reply(c); break;
    }
    case 76: case 77: { /* ImageText8 / ImageText16 */
        NEED(16); s=surface(gx(c,p,4)); g=gc(gx(c,p,8)); if(!s.pixels)ERR(XE_BAD_DRAWABLE,gx(c,p,4)); if(!g)ERR(XE_BAD_GC,gx(c,p,8));
        {size_t chars=p[1], unit=op==76?1u:2u, data_bytes=chars*unit; int x=gs(c,p,12),baseline=gs(c,p,14); if(16+data_bytes>n)ERR(XE_BAD_LENGTH,0); fill_rect(s,g,x,baseline-8,(int)chars*8,8,g->bg); if(op==76)draw_text8(s,g,x,baseline,p+16,chars);else for(i=0;i<chars;i++){uint32_t ch=((uint32_t)p[16+i*2]<<8)|p[17+i*2];int adv=draw_ttf_char(s,g,x,baseline,ch,g->fg);x+=adv>0?adv:8;} }
        no_reply(c); break;
    }
    case 78: { /* CreateColormap */
        NEED(16); id=gx(c,p,4); w=win(gx(c,p,8)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,8));
        if(d>1)ERR(XE_BAD_VALUE,d);
        if(gx(c,p,12)!=XS_VISUAL)ERR(XE_BAD_MATCH,gx(c,p,12));
        if(!valid_new_id(c,id))ERR(XE_BAD_ID,id);
        for(i=0;i<XS_MAX_CMAPS;i++)if(!cmaps[i].live)break;
        if(i==XS_MAX_CMAPS)ERR(XE_BAD_ALLOC,0);
        memset(&cmaps[i],0,sizeof(cmaps[i]));
        cmaps[i].live=1;cmaps[i].id=id;cmaps[i].owner=c->idbase;cmaps[i].visual=XS_VISUAL; no_reply(c);break;
    }
    case 79: { /* FreeColormap */
        NEED(8); id=gx(c,p,4); {Colormap *cm=cmap(id);if(!cm)ERR(XE_BAD_COLORMAP,id);if(id==XS_CMAP||cm->installed)ERR(XE_BAD_ACCESS,id);if(cm->owner!=c->idbase)ERR(XE_BAD_ACCESS,id);memset(cm,0,sizeof(*cm));} no_reply(c);break;
    }
    case 80: { /* CopyColormapAndFree */
        NEED(12); id=gx(c,p,4); {Colormap *src=cmap(gx(c,p,8));if(!src)ERR(XE_BAD_COLORMAP,gx(c,p,8));if(!valid_new_id(c,id))ERR(XE_BAD_ID,id);for(i=0;i<XS_MAX_CMAPS;i++)if(!cmaps[i].live)break;if(i==XS_MAX_CMAPS)ERR(XE_BAD_ALLOC,0);cmaps[i]=*src;cmaps[i].id=id;cmaps[i].owner=c->idbase;cmaps[i].installed=0;if(src->id!=XS_CMAP&&!src->installed&&src->owner==c->idbase)memset(src,0,sizeof(*src));}no_reply(c);break;
    }
    case 81: case 82: { NEED(8); id=gx(c,p,4); {Colormap *cm=cmap(id);if(!cm)ERR(XE_BAD_COLORMAP,id);if(op==81)cm->installed=1;else if(id!=XS_CMAP)cm->installed=0;}no_reply(c);break; }
    case 83: { /* ListInstalledColormaps */
        NEED(8); w=win(gx(c,p,4)); if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4)); count=0;for(i=0;i<XS_MAX_CMAPS;i++)if(cmaps[i].live&&cmaps[i].installed)count++;
        bytes=(size_t)count*4;extra=(uint8_t *)calloc(1,bytes?bytes:1);if(!extra)ERR(XE_BAD_ALLOC,0);j=0;for(i=0;i<XS_MAX_CMAPS;i++)if(cmaps[i].live&&cmaps[i].installed){wr32(c,extra+j,cmaps[i].id);j+=4;}REP(0,bytes);wr16(c,r+8,count);reply(c,0,r+8,extra,bytes);free(extra);break;
    }
    case 84: { /* AllocColor: pixel precedes the exact RGB values in the reply. */
        NEED(16);
        if(!cmap(gx(c,p,4))) ERR(XE_BAD_COLORMAP,gx(c,p,4));
        {
            uint16_t rr=gu(c,p,8), gg=gu(c,p,10), bb=gu(c,p,12);
            uint32_t px=rgb_pixel(rr,gg,bb);
            REP(0,0);
            /* X11 AllocColor reply: pixel, exact-red, exact-green, exact-blue. */
            wr32(c,r+8,px);
            wr16(c,r+12,rr);
            wr16(c,r+14,gg);
            wr16(c,r+16,bb);
            reply(c,0,r+8,NULL,0);
            if(xs_log_requests)
                xs_log("DEBUG", "client=%d seq=%u AllocColor rgb=(%u,%u,%u) pixel=0x%08x",
                       c->slot,c->seq,(unsigned)rr,(unsigned)gg,(unsigned)bb,px);
        }
        break;
    }
    case 85: { /* AllocNamedColor */
        NEED(12); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4)); count=gu(c,p,8);if(12+pad4(count)!=n)ERR(XE_BAD_LENGTH,0);
        {uint16_t rr,gg,bb,vr,vg,vb;uint32_t px;if(!named_rgb(p+12,count,&rr,&gg,&bb))ERR(XE_BAD_NAME,0);px=rgb_pixel(rr,gg,bb);pixel_rgb(px,&vr,&vg,&vb);REP(0,0);wr32(c,r+8,px);wr16(c,r+12,rr);wr16(c,r+14,gg);wr16(c,r+16,bb);wr16(c,r+18,vr);wr16(c,r+20,vg);wr16(c,r+22,vb);reply(c,0,r+8,NULL,0);}break;
    }
    case 86: case 87: { /* TrueColor has no writable color cells/planes. */
        uint32_t cmid=gx(c,p,4); if(!cmap(cmid))ERR(XE_BAD_COLORMAP,cmid); ERR(XE_BAD_MATCH,cmid);
    }
    case 88: { NEED(12); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4)); if((n-12)%4)ERR(XE_BAD_LENGTH,0); no_reply(c);break; }
    case 89: { NEED(8); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4)); if((n-8)%12)ERR(XE_BAD_LENGTH,0); ERR(XE_BAD_ACCESS,gx(c,p,4)); }
    case 90: { NEED(16); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4)); count=gu(c,p,12); if(16+pad4(count)!=n)ERR(XE_BAD_LENGTH,0); ERR(XE_BAD_ACCESS,gx(c,p,4)); }
    case 91: { /* QueryColors */
        NEED(8); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4)); if((n-8)%4)ERR(XE_BAD_LENGTH,0); count=(uint16_t)((n-8)/4);bytes=(size_t)count*8;extra=(uint8_t *)calloc(1,bytes?bytes:1);if(!extra)ERR(XE_BAD_ALLOC,0);for(i=0;i<count;i++){uint16_t rr,gg,bb;pixel_rgb(gx(c,p,8+i*4),&rr,&gg,&bb);wr16(c,extra+i*8,rr);wr16(c,extra+i*8+2,gg);wr16(c,extra+i*8+4,bb);}REP(0,bytes);wr16(c,r+8,count);reply(c,0,r+8,extra,bytes);free(extra);break;
    }
    case 92: { /* LookupColor */
        NEED(8); if(!cmap(gx(c,p,4)))ERR(XE_BAD_COLORMAP,gx(c,p,4));count=gu(c,p,8);if(12+pad4(count)!=n)ERR(XE_BAD_LENGTH,0);
        {uint16_t rr,gg,bb,vr,vg,vb;uint32_t px;if(!named_rgb(p+12,count,&rr,&gg,&bb))ERR(XE_BAD_NAME,0);px=rgb_pixel(rr,gg,bb);pixel_rgb(px,&vr,&vg,&vb);REP(0,0);wr16(c,r+8,rr);wr16(c,r+10,gg);wr16(c,r+12,bb);wr16(c,r+14,vr);wr16(c,r+16,vg);wr16(c,r+18,vb);reply(c,0,r+8,NULL,0);}break;
    }
    case 93: { /* CreateCursor */
        NEED(32); id=gx(c,p,4); {Pixmap *src=pix(gx(c,p,8)),*msk=gx(c,p,12)?pix(gx(c,p,12)):NULL;if(!src)ERR(XE_BAD_PIXMAP,gx(c,p,8));if(src->depth!=1)ERR(XE_BAD_MATCH,src->depth);if(gx(c,p,12)&&!msk)ERR(XE_BAD_PIXMAP,gx(c,p,12));if(msk&&(msk->w!=src->w||msk->h!=src->h||msk->depth!=1))ERR(XE_BAD_MATCH,0);if(!valid_new_id(c,id))ERR(XE_BAD_ID,id);if(gu(c,p,28)>=src->w||gu(c,p,30)>=src->h)ERR(XE_BAD_VALUE,0);for(i=0;i<XS_MAX_CMAPS;i++)if(!cursors[i].live)break;if(i==XS_MAX_CMAPS)ERR(XE_BAD_ALLOC,0);memset(&cursors[i],0,sizeof(cursors[i]));cursors[i].live=1;cursors[i].id=id;cursors[i].owner=c->idbase;cursors[i].source=src->id;cursors[i].mask=msk?msk->id:0;cursors[i].fr=gu(c,p,16);cursors[i].fg=gu(c,p,18);cursors[i].fb=gu(c,p,20);cursors[i].br=gu(c,p,22);cursors[i].bg=gu(c,p,24);cursors[i].bb=gu(c,p,26);cursors[i].xhot=gu(c,p,28);cursors[i].yhot=gu(c,p,30);}no_reply(c);break;
    }
    case 94: { /* CreateGlyphCursor */
        NEED(32); id=gx(c,p,4); if(!font(gx(c,p,8)))ERR(XE_BAD_FONT,gx(c,p,8));if(gx(c,p,12)&&!font(gx(c,p,12)))ERR(XE_BAD_FONT,gx(c,p,12));if(!valid_new_id(c,id))ERR(XE_BAD_ID,id);for(i=0;i<XS_MAX_CMAPS;i++)if(!cursors[i].live)break;if(i==XS_MAX_CMAPS)ERR(XE_BAD_ALLOC,0);memset(&cursors[i],0,sizeof(cursors[i]));cursors[i].live=1;cursors[i].glyph=1;cursors[i].id=id;cursors[i].owner=c->idbase;cursors[i].source_font=gx(c,p,8);cursors[i].mask_font=gx(c,p,12);cursors[i].source_char=gu(c,p,16);cursors[i].mask_char=gu(c,p,18);cursors[i].fr=gu(c,p,20);cursors[i].fg=gu(c,p,22);cursors[i].fb=gu(c,p,24);cursors[i].br=gu(c,p,26);cursors[i].bg=gu(c,p,28);cursors[i].bb=gu(c,p,30);no_reply(c);break;
    }
    case 95: { NEED(8); id=gx(c,p,4); {Cursor *cu=cursor(id);if(!cu)ERR(XE_BAD_CURSOR,id);memset(cu,0,sizeof(*cu));}no_reply(c);break; }
    case 96: { NEED(20); id=gx(c,p,4); {Cursor *cu=cursor(id);if(!cu)ERR(XE_BAD_CURSOR,id);cu->fr=gu(c,p,8);cu->fg=gu(c,p,10);cu->fb=gu(c,p,12);cu->br=gu(c,p,14);cu->bg=gu(c,p,16);cu->bb=gu(c,p,18);}no_reply(c);break; }
    case 97: { /* QueryBestSize */
        NEED(12); if(d>2)ERR(XE_BAD_VALUE,d); if(!win(gx(c,p,4))&&!pix(gx(c,p,4)))ERR(XE_BAD_DRAWABLE,gx(c,p,4)); {uint16_t ww=gu(c,p,8),hh=gu(c,p,10);if(d==0){if(ww>64)ww=64;if(hh>64)hh=64;}REP(0,0);wr16(c,r+8,ww);wr16(c,r+10,hh);reply(c,0,r+8,NULL,0);}break;
    }
    case 98: { /* QueryExtension -- none supported */
        NEED(8);count=gu(c,p,4);if(8+pad4(count)>n)ERR(XE_BAD_LENGTH,0);REP(0,0);r[8]=0;r[9]=0;r[10]=0;r[11]=0;reply(c,0,r+8,NULL,0);break;
    }
    case 99: { REP(0,0);wr16(c,r+8,0);reply(c,0,r+8,NULL,0);break; }
    case 100: { /* ChangeKeyboardMapping */
        NEED(8); {unsigned first=p[4], per=p[5], keys=p[1]; if(!per||first<8||first+keys>256)ERR(XE_BAD_VALUE,first); if(8u+(size_t)keys*per*4u!=n)ERR(XE_BAD_LENGTH,0); if(per>8)ERR(XE_BAD_VALUE,per); keyboard_per_keycode=(uint8_t)per; for(i=0;i<keys;i++)for(j=0;j<per;j++)keyboard_map[first-8+i][j]=gx(c,p,8+(i*per+j)*4); } no_reply(c); break;
    }
    case 101: { /* GetKeyboardMapping */
        NEED(8); {unsigned first=p[4], cnt=p[5], per=keyboard_per_keycode; if(first<8||first+cnt>256)ERR(XE_BAD_VALUE,first); bytes=(size_t)cnt*per*4; extra=(uint8_t *)calloc(1,bytes?bytes:1); if(!extra)ERR(XE_BAD_ALLOC,0); for(i=0;i<cnt;i++)for(j=0;j<per;j++)wr32(c,extra+(i*per+j)*4,keyboard_map[first-8+i][j]); REP(0,bytes); reply(c,(uint8_t)per,r+8,extra,bytes); free(extra); } break;
    }
    case 102: { /* ChangeKeyboardControl */
        NEED(8); mask=gx(c,p,4); bytes=8; for(i=0;i<8;i++)if(mask&(1u<<i)){if(bytes+4>n)ERR(XE_BAD_LENGTH,0);
            v=gx(c,p,bytes);bytes+=4;switch(i){case 0:keyboard_click_percent=(uint8_t)v;break;case 1:keyboard_bell_percent=(uint8_t)v;break;case 2:keyboard_bell_pitch=(uint16_t)v;break;case 3:keyboard_bell_duration=(uint16_t)v;break;case 4:if(v>32)ERR(XE_BAD_VALUE,v);break;case 5:if(v>1)ERR(XE_BAD_VALUE,v);break;case 6:if(v<8||v>255)ERR(XE_BAD_VALUE,v);break;case 7:if(v>2)ERR(XE_BAD_VALUE,v);else if(v==2)global_auto_repeat=1;else global_auto_repeat=(uint8_t)v;break;}} if(bytes!=n)ERR(XE_BAD_LENGTH,0); no_reply(c); break;
    }
    case 103: { /* GetKeyboardControl */
        uint8_t ex[20]; REP(0,20); wr32(c,r+8,keyboard_led_mask); r[12]=keyboard_click_percent; r[13]=keyboard_bell_percent; wr16(c,r+14,keyboard_bell_pitch); wr16(c,r+16,keyboard_bell_duration); memcpy(r+20,keyboard_auto_repeat,12); memcpy(ex,keyboard_auto_repeat+12,20); reply(c,global_auto_repeat,r+8,ex,sizeof(ex)); break;
    }
    case 104: no_reply(c);break; /* Bell: no physical bell backend */
    case 105: { NEED(12); if(p[10] && (int16_t)gu(c,p,4)!=-1)pointer_accel_num=(int16_t)gu(c,p,4); if(p[10] && (int16_t)gu(c,p,6)!=-1){if((int16_t)gu(c,p,6)==0)ERR(XE_BAD_VALUE,0);pointer_accel_den=(int16_t)gu(c,p,6);} if(p[11] && (int16_t)gu(c,p,8)!=-1)pointer_threshold=(int16_t)gu(c,p,8); no_reply(c); break; }
    case 106: { REP(0,0);wr16(c,r+8,(uint16_t)pointer_accel_num);wr16(c,r+10,(uint16_t)pointer_accel_den);wr16(c,r+12,(uint16_t)pointer_threshold);reply(c,0,r+8,NULL,0);break; }
    case 107: { NEED(12); screensaver_timeout=(int16_t)gu(c,p,4);screensaver_interval=(int16_t)gu(c,p,6);if(p[8]>2||p[9]>2)ERR(XE_BAD_VALUE,p[8]>2?p[8]:p[9]);screensaver_blanking=p[8];screensaver_exposures=p[9];no_reply(c);break; }
    case 108: { REP(0,0);wr16(c,r+8,(uint16_t)screensaver_timeout);wr16(c,r+10,(uint16_t)screensaver_interval);r[12]=screensaver_blanking==2?1:screensaver_blanking;r[13]=screensaver_exposures==2?1:screensaver_exposures;reply(c,0,r+8,NULL,0);break; }
    case 109: no_reply(c);break; /* Host ACL requires a policy/auth backend. */
    case 110: { REP(0,0);wr16(c,r+8,0);reply(c,0,r+8,NULL,0);break; }
    case 111: if(d>1)ERR(XE_BAD_VALUE,d);else{access_control_enabled=(uint8_t)d;no_reply(c);}break;
    case 112: if(d>2)ERR(XE_BAD_VALUE,d);else{c->close_mode=d;no_reply(c);}break;
    case 113: { NEED(8); id=gx(c,p,4); if(!id){for(i=0;i<XS_MAX_CLIENTS;i++)if(clients[i].alive&&clients[i].close_mode==2){clients[i].alive=0;}}else{uint32_t owner=0;Window *kw=win(id);Pixmap *kp=pix(id);GC *kg=gc(id);Font *kf=font(id);Colormap *kc=cmap(id);if(kw)owner=kw->owner;else if(kp)owner=kp->owner;else if(kg)owner=kg->owner;else if(kf)owner=kf->owner;else if(kc)owner=kc->owner;else ERR(XE_BAD_VALUE,id);for(i=0;i<XS_MAX_CLIENTS;i++)if(clients[i].alive&&clients[i].idbase==owner)clients[i].alive=0;} no_reply(c);break; }
    case 114: { /* RotateProperties */
        NEED(12); w=win(gx(c,p,4));if(!w)ERR(XE_BAD_WINDOW,gx(c,p,4));count=gu(c,p,8);if(12+(size_t)count*4!=n)ERR(XE_BAD_LENGTH,0);if(count<2)ERR(XE_BAD_MATCH,0);{Property **list=(Property **)calloc(count,sizeof(*list));if(!list)ERR(XE_BAD_ALLOC,0);for(i=0;i<count;i++){uint32_t at=gx(c,p,12+i*4);if(!atom_name(at)){free(list);ERR(XE_BAD_ATOM,at);}list[i]=find_prop(w,at);if(!list[i]){free(list);ERR(XE_BAD_MATCH,at);}}{int delta=(int16_t)gu(c,p,10),rot=delta%(int)count;if(rot<0)rot+=(int)count;if(rot){Property **tmp=(Property **)malloc(count*sizeof(*tmp));if(!tmp){free(list);ERR(XE_BAD_ALLOC,0);}for(i=0;i<count;i++)tmp[(i+(size_t)rot)%count]=list[i];for(i=0;i<count;i++){list[i]->data=tmp[i]->data;list[i]->bytes=tmp[i]->bytes;list[i]->format=tmp[i]->format;list[i]->type=tmp[i]->type;}free(tmp);}}free(list);}no_reply(c);break;
    }
    case 115: no_reply(c);break;
    case 116: { /* SetPointerMapping */
        NEED(4);count=p[1];if(count>32||4+pad4(count)!=n)ERR(XE_BAD_LENGTH,0);{uint8_t seen[256]={0};for(i=0;i<count;i++){uint8_t b=p[4+i];if(b&&seen[b])ERR(XE_BAD_VALUE,b);seen[b]=1;}memcpy(pointer_map,p+4,count);pointer_map_count=(uint8_t)count;}REP(0,0);reply(c,0,r+8,NULL,0);break;
    }
    case 117: { REP(0,pad4(pointer_map_count));extra=(uint8_t *)calloc(1,pad4(pointer_map_count)?pad4(pointer_map_count):1);if(!extra)ERR(XE_BAD_ALLOC,0);memcpy(extra,pointer_map,pointer_map_count);reply(c,pointer_map_count,r+8,extra,pad4(pointer_map_count));free(extra);break; }
    case 118: { /* SetModifierMapping */
        NEED(4);count=p[1];if(count>8||4u+(size_t)count*8u!=n)ERR(XE_BAD_LENGTH,0);memset(modifier_map,0,sizeof(modifier_map));modifier_width=(uint8_t)count;for(i=0;i<8;i++)for(j=0;j<count;j++){uint8_t key=p[4+i*count+j];if(key&&key<8)ERR(XE_BAD_VALUE,key);modifier_map[i][j]=key;}REP(0,0);reply(c,0,r+8,NULL,0);break;
    }
    case 119: { size_t sz=(size_t)modifier_width*8;extra=(uint8_t *)calloc(1,sz?sz:1);if(!extra)ERR(XE_BAD_ALLOC,0);for(i=0;i<8;i++)for(j=0;j<modifier_width;j++)extra[i*modifier_width+j]=modifier_map[i][j];REP(0,pad4(sz));reply(c,modifier_width,r+8,extra,pad4(sz));free(extra);break; }
    case 120: case 121: case 122: case 123: case 124: case 125: case 126: ERR(XE_BAD_REQUEST,0);
    case 127: no_reply(c);break;
    default: ERR(XE_BAD_REQUEST,0);
    }
#undef NEED
#undef ERR
#undef REP
}

static int process_client_buffer(Client *c) {
    int processed = 0;
    while (c->input_len >= 4) {
        uint16_t units = rd16(c, c->input + 2);
        size_t req_len;
        if (units == 0) {
            xs_log("ERROR", "client=%d malformed request header: zero length, opcode=%u", c->slot, c->input[0]);
            error_reply(c, XE_BAD_LENGTH, 0, c->input[0], 0);
            return -1;
        }
        req_len = (size_t)units * 4u;
        if (req_len < 4 || req_len > XS_MAX_REQ) {
            xs_log("ERROR", "client=%d invalid request length=%zu opcode=%u (limit=%u)", c->slot, req_len, c->input[0], XS_MAX_REQ);
            error_reply(c, XE_BAD_LENGTH, 0, c->input[0], 0);
            return -1;
        }
        if (c->input_len < req_len) break;
        handle_request(c, c->input, req_len);
        processed = 1;
        if (!c->alive) return -1;
        c->input_len -= req_len;
        if (c->input_len) memmove(c->input, c->input + req_len, c->input_len);
    }
    if (processed) fb_present();
    return c->alive ? 0 : -1;
}

/* Read only currently available bytes; a slow client cannot stall other clients. */
static int serve_available(Client *c) {
    uint8_t tmp[8192];
    for (;;) {
        ssize_t got = recv(c->fd, tmp, sizeof(tmp), MSG_DONTWAIT);
        if (got > 0) {
            size_t need = c->input_len + (size_t)got;
            if (need > XS_MAX_REQ + 4u) { xs_log("ERROR", "client=%d input buffer limit exceeded (%zu bytes)", c->slot, need); return -1; }
            if (need > c->input_cap) {
                size_t cap = c->input_cap ? c->input_cap : 4096u;
                uint8_t *next;
                while (cap < need) cap *= 2u;
                if (cap > XS_MAX_REQ + 4u) cap = XS_MAX_REQ + 4u;
                next = (uint8_t *)realloc(c->input, cap);
                if (!next) { xs_log_errno("ERROR", "growing client input buffer"); return -1; }
                c->input = next;
                c->input_cap = cap;
            }
            memcpy(c->input + c->input_len, tmp, (size_t)got);
            c->input_len += (size_t)got;
            if (process_client_buffer(c) < 0) return -1;
            continue;
        }
        if (got == 0) return -1;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        xs_log("ERROR", "client=%d socket read failed: %s", c->slot, strerror(errno));
        return -1;
    }
    return c->alive ? 0 : -1;
}


static int xserv_fonts_init(void)
{
    size_t alen = (size_t)(xserv_arial_ttf_end - xserv_arial_ttf_start);
    size_t clen = (size_t)(xserv_console_ttf_end - xserv_console_ttf_start);
    xserv_arial_font = sft_loadmem(xserv_arial_ttf_start, alen);
    xserv_console_font = sft_loadmem(xserv_console_ttf_start, clen);
    if (!xserv_arial_font || !xserv_console_font) {
        xs_log("ERROR", "could not initialize embedded TTF fonts (Arial=%s console=%s)",
               xserv_arial_font ? "ok" : "invalid", xserv_console_font ? "ok" : "invalid");
        return -1;
    }
    xs_log("INFO", "Schrift %s loaded embedded fonts: arial.ttf=%lu bytes console.ttf=%lu bytes",
           sft_version(), (unsigned long)alen, (unsigned long)clen);
    return 0;
}
static void xserv_fonts_fini(void)
{
    sft_freefont(xserv_arial_font); xserv_arial_font = NULL;
    sft_freefont(xserv_console_font); xserv_console_font = NULL;
}

static void on_signal(int sig) { (void)sig; stop_requested = 1; }

static int test_read_full(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    while (n) {
        ssize_t r = recv(fd, p, n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += (size_t)r; n -= (size_t)r;
    }
    return 0;
}

static int test_write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += (size_t)w; n -= (size_t)w;
    }
    return 0;
}

static int test_send_request(int fd, uint16_t *seq, const char *name,
                             const uint8_t *req, size_t req_len,
                             uint8_t *reply_out, size_t reply_cap) {
    uint8_t h[32];
    uint32_t extra;
    if (test_write_full(fd, req, req_len) < 0) {
        (void)fprintf(stderr, "TEST FAIL: send %s: %s\n", name, strerror(errno));
        return -1;
    }
    ++*seq;
    (void)fprintf(stdout, "[TEST] -> %s (%zu bytes)\n", name, req_len);
    if (test_read_full(fd, h, sizeof(h)) < 0) {
        (void)fprintf(stderr, "TEST FAIL: read %s response\n", name);
        return -1;
    }
    if (h[0] == 0) {
        (void)fprintf(stderr, "TEST FAIL: %s returned X11 error=%u major=%u bad=0x%02x%02x%02x%02x\n",
                      name, h[1], h[10], h[7], h[6], h[5], h[4]);
        return -1;
    }
    if (h[0] != 1) {
        (void)fprintf(stderr, "TEST FAIL: %s expected reply, got packet type=%u\n", name, h[0]);
        return -1;
    }
    extra = (uint32_t)h[4] | ((uint32_t)h[5] << 8) | ((uint32_t)h[6] << 16) | ((uint32_t)h[7] << 24);
    if ((size_t)extra * 4u > reply_cap - 32u) {
        (void)fprintf(stderr, "TEST FAIL: %s response too large\n", name);
        return -1;
    }
    memcpy(reply_out, h, 32);
    if (extra && test_read_full(fd, reply_out + 32, (size_t)extra * 4u) < 0) return -1;
    (void)fprintf(stdout, "[TEST] <- %s reply data=%u extra-bytes=%u\n", name, h[1], extra * 4u);
    return 0;
}

static int xserv_test_driver(void) {
    int fd, display = 0;
    struct sockaddr_un un;
    const char *disp = getenv("DISPLAY");
    const char *test_disp = getenv("XSERV_TEST_DISPLAY");
    uint8_t setup[12] = { 'l', 0, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t sh[8], *setup_body = NULL, req[64], response[4096];
    uint16_t seq = 0;
    uint32_t body_len;
    int ok = 0;
    if (test_disp && *test_disp) disp = test_disp;
    if (disp && *disp == ':') {
        char *end;
        long v = strtol(disp + 1, &end, 10);
        if (end != disp + 1 && v >= 0 && v <= 99) display = (int)v;
    }
    (void)snprintf(socket_path, sizeof(socket_path), "/tmp/.X11-unix/X%d", display);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("xserv test: socket"); return 1; }
    memset(&un, 0, sizeof(un)); un.sun_family = AF_UNIX;
    (void)snprintf(un.sun_path, sizeof(un.sun_path), "%s", socket_path);
    if (connect(fd, (struct sockaddr *)&un, sizeof(un)) < 0) {
        (void)fprintf(stderr, "xserv test: cannot connect to %s: %s\nStart xserv normally first, or set XSERV_TEST_DISPLAY.\n", socket_path, strerror(errno));
        close(fd); return 1;
    }
    { struct timeval tv; tv.tv_sec = 5; tv.tv_usec = 0; (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)); }
    (void)fprintf(stdout, "[TEST] connected to %s\n", socket_path);
    if (test_write_full(fd, setup, sizeof(setup)) < 0 ||
        test_read_full(fd, sh, sizeof(sh)) < 0 || sh[0] != 1) {
        (void)fprintf(stderr, "TEST FAIL: X11 setup handshake rejected (status=%u)\n", sh[0]);
        close(fd); return 1;
    }
    body_len = (uint32_t)sh[6] | ((uint32_t)sh[7] << 8);
    body_len *= 4u;
    if (body_len > 65536u) { close(fd); return 1; }
    setup_body = (uint8_t *)malloc(body_len ? body_len : 1u);
    if (!setup_body || test_read_full(fd, setup_body, body_len) < 0) {
        free(setup_body); close(fd); return 1;
    }
    free(setup_body);
    (void)fprintf(stdout, "[TEST] PASS X11 setup handshake\n");

    memset(req, 0, sizeof(req)); req[0] = 43; req[2] = 1;
    if (test_send_request(fd, &seq, "GetInputFocus", req, 4, response, sizeof(response)) < 0) goto done;
    (void)fprintf(stdout, "[TEST] PASS GetInputFocus\n");

    memset(req, 0, sizeof(req)); req[0] = 15; req[2] = 2;
    req[4] = (uint8_t)XS_ROOT; req[5] = (uint8_t)(XS_ROOT >> 8);
    req[6] = (uint8_t)(XS_ROOT >> 16); req[7] = (uint8_t)(XS_ROOT >> 24);
    if (test_send_request(fd, &seq, "QueryTree(root)", req, 8, response, sizeof(response)) < 0) goto done;
    (void)fprintf(stdout, "[TEST] PASS QueryTree(root)\n");

    memset(req, 0, sizeof(req)); req[0] = 14; req[2] = 2;
    req[4] = (uint8_t)XS_ROOT; req[5] = (uint8_t)(XS_ROOT >> 8);
    req[6] = (uint8_t)(XS_ROOT >> 16); req[7] = (uint8_t)(XS_ROOT >> 24);
    if (test_send_request(fd, &seq, "GetGeometry(root)", req, 8, response, sizeof(response)) < 0) goto done;
    (void)fprintf(stdout, "[TEST] PASS GetGeometry(root)\n");

    memset(req, 0, sizeof(req)); req[0] = 16; req[2] = 3; req[4] = 1;
    req[6] = 4; memcpy(req + 8, "TEST", 4);
    if (test_send_request(fd, &seq, "InternAtom(TEST)", req, 12, response, sizeof(response)) < 0) goto done;
    (void)fprintf(stdout, "[TEST] PASS InternAtom(TEST)\n");
    ok = 1;
done:
    close(fd);
    (void)fprintf(stdout, "[TEST] %s\n", ok ? "ALL TESTS PASSED" : "TESTS FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "test") == 0) return xserv_test_driver();
    int display = 0, i, fd;
    struct sigaction sa;
    const char *required_fb;

    xs_log_init();
    xs_log("INFO", "xserv startup; log=%s", xs_log_file ? xs_log_path : "stderr (xserv.log could not be opened)");
    if (xserv_fonts_init() < 0) { xserv_fonts_fini(); xs_log_close(); return 1; }

    screen_w = 1980;
    screen_h = (uint16_t)(getenv("XSERV_HEIGHT") ? atoi(getenv("XSERV_HEIGHT")) : 768);
    if (!screen_w) screen_w = 1024;
    if (!screen_h) screen_h = 768;

    if (fb_init() < 0) {
        required_fb = getenv("XSERV_FB_REQUIRED");
        if (required_fb && strcmp(required_fb, "1") == 0) {
            xs_log("FATAL", "framebuffer is required; refusing headless startup");
            (void)fprintf(stderr, "xserv: framebuffer is required; refusing headless startup\n");
            xs_log_close();
            return 1;
        }
    }

    memset(clients, 0, sizeof(clients));
    for (i = 0; i < XS_MAX_CLIENTS; i++) clients[i].fd = -1;
    memset(windows, 0, sizeof(windows));
    init_keyboard();
    linux_input_init();
    pointer_x = screen_w / 2u;
    pointer_y = screen_h / 2u;

    if (!new_window(XS_ROOT, 0, 0, 0, 0, screen_w, screen_h, XS_DEPTH, 1)) {
        xs_log("FATAL", "cannot allocate root window surface (%ux%u)", screen_w, screen_h);
        fb_close();
        xs_log_close();
        return 1;
    }
    {
        Window *root = win(XS_ROOT);
        root->mapped = 1;
        root->background = XS_WHITE;
        /* calloc() initializes surfaces to black; initialize every root pixel
         * explicitly so the first framebuffer presentation is solid white. */
        {
            size_t pixel_count = (size_t)screen_w * (size_t)screen_h;
            size_t pixel_index;
            for (pixel_index = 0; pixel_index < pixel_count; ++pixel_index)
                root->pixels[pixel_index] = XS_WHITE;
        }
        root->colormap = XS_CMAP;
        root->visual = XS_VISUAL;
    }
    cmaps[0].live = 1;
    cmaps[0].installed = 1;
    cmaps[0].id = XS_CMAP;
    cmaps[0].owner = 0;
    cmaps[0].visual = XS_VISUAL;
    init_atoms();
    if (fb_ready && xs_terminal_create() < 0)
        xs_log("WARN", "could not create framebuffer diagnostic terminal; continuing with file logging");

    (void)snprintf(socket_path, sizeof(socket_path), "/tmp/.X11-unix/X%d", display);
    if (mkdir("/tmp/.X11-unix", 0777) < 0 && errno != EEXIST) {
        xs_log_errno("FATAL", "creating /tmp/.X11-unix");
        fb_close();
        xs_log_close();
        return 1;
    }
    listen_unix = create_unix_listener(socket_path);
    if (listen_unix < 0) {
        xs_log_errno("FATAL", "creating X11 UNIX socket");
        fb_close();
        xs_log_close();
        return 1;
    }
    listen_tcp = create_tcp_listener(6000u + (unsigned)display);
    if (listen_tcp < 0) {
        xs_log_errno("FATAL", "creating X11 TCP socket");
        close(listen_unix);
        listen_unix = -1;
        unlink(socket_path);
        fb_close();
        xs_log_close();
        return 1;
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    xs_log("INFO", "X11 core server :%d listening on %s and 127.0.0.1:%u; screen=%ux%u input-devices=%zu",
           display, socket_path, 6000u + (unsigned)display, screen_w, screen_h, input_dev_count);
    (void)fprintf(stderr, "xserv: X11 core server :%d listening on %s and 127.0.0.1:%u\n",
                  display, socket_path, 6000u + (unsigned)display);
    fb_present();
    /* Framebuffer-only console mode: the embedded console.ttf terminal is
     * the visible UI.  Do not launch xterm or any other X11 client. */
    xs_log("INFO", "framebuffer console mode active; external xterm disabled");
    (void)signal(SIGCHLD, SIG_IGN);

    for (;;) {
        fd_set rfds;
        int maxfd = listen_unix > listen_tcp ? listen_unix : listen_tcp;
        size_t di;
        FD_ZERO(&rfds);
        FD_SET(listen_unix, &rfds);
        FD_SET(listen_tcp, &rfds);
        for (di = 0; di < input_dev_count; di++) {
            if (input_devs[di].fd >= 0 && input_devs[di].fd < FD_SETSIZE) {
                FD_SET(input_devs[di].fd, &rfds);
                if (input_devs[di].fd > maxfd) maxfd = input_devs[di].fd;
            }
        }
        for (i = 0; i < XS_MAX_CLIENTS; i++) {
            if (clients[i].alive && (server_grab_slot < 0 || server_grab_slot == i)) {
                FD_SET(clients[i].fd, &rfds);
                if (clients[i].fd > maxfd) maxfd = clients[i].fd;
            }
        }
        if (select(maxfd + 1, &rfds, NULL, NULL, NULL) < 0) {
            if (errno == EINTR) {
                if (stop_requested) break;
                continue;
            }
            xs_log_errno("FATAL", "select event loop");
            break;
        }

        for (di = 0; di < input_dev_count; di++) {
            if (input_devs[di].fd >= 0 && input_devs[di].fd < FD_SETSIZE &&
                FD_ISSET(input_devs[di].fd, &rfds))
                linux_input_service(&input_devs[di]);
        }

        for (int which = 0; which < 2; which++) {
            int lfd = which ? listen_tcp : listen_unix;
            if (FD_ISSET(lfd, &rfds)) {
                struct sockaddr_storage ss;
                socklen_t sl = sizeof(ss);
                fd = accept(lfd, (struct sockaddr *)&ss, &sl);
                if (fd >= 0) {
                    int slot;
                    for (slot = 0; slot < XS_MAX_CLIENTS; slot++)
                        if (!clients[slot].alive) break;
                    if (slot == XS_MAX_CLIENTS) {
                        xs_log("WARN", "rejecting new %s client: client table full", which ? "TCP" : "UNIX");
                        close(fd);
                    } else {
                        Client *c = &clients[slot];
                        memset(c, 0, sizeof(*c));
                        c->fd = fd;
                        c->alive = 1;
                        c->slot = slot;
                        c->idbase = XS_ID_BASE + (uint32_t)slot * (XS_ID_MASK + 1u);
                        c->idmask = XS_ID_MASK;
                        c->nextid = 1;
                        c->focus = XS_ROOT;
                        xs_log("INFO", "accepted client=%d transport=%s fd=%d", slot, which ? "TCP" : "UNIX", fd);
                        if (setup_client(c) < 0) {
                            xs_log("WARN", "client=%d X11 setup failed", slot);
                            cleanup_client(c);
                        }
                    }
                } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                    xs_log_errno("ERROR", which ? "accept TCP client" : "accept UNIX client");
                }
            }
        }

        for (i = 0; i < XS_MAX_CLIENTS; i++) {
            if (clients[i].alive && (server_grab_slot < 0 || server_grab_slot == i) &&
                FD_ISSET(clients[i].fd, &rfds)) {
                if (serve_available(&clients[i]) < 0) cleanup_client(&clients[i]);
            }
        }
    }

    xs_log("INFO", "shutting down X11 server :%d", display);
    if (listen_unix >= 0) close(listen_unix);
    if (listen_tcp >= 0) close(listen_tcp);
    if (socket_path[0]) (void)unlink(socket_path);
    for (i = 0; i < XS_MAX_CLIENTS; i++) if (clients[i].alive) cleanup_client(&clients[i]);
    linux_input_close();
    fb_close();
    xs_log("INFO", "xserv shutdown complete");
    xserv_fonts_fini();
    xs_log_close();
    return 0;
}

/* ---- libschrift 0.10.2 amalgamated implementation ---- */
/* This file is part of libschrift.
 *
 * © 2019-2022 Thomas Oltmann and contributors
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE. */

#ifndef SCHRIFT_H
#define SCHRIFT_H 1

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint_fast32_t, uint_least32_t */

#ifdef __cplusplus
extern "C" {
#endif

#define SFT_DOWNWARD_Y 0x01

typedef struct SFT          SFT;
typedef struct SFT_Font     SFT_Font;
typedef uint_least32_t      SFT_UChar; /* Guaranteed to be compatible with char32_t. */
typedef uint_fast32_t       SFT_Glyph;
typedef struct SFT_LMetrics SFT_LMetrics;
typedef struct SFT_GMetrics SFT_GMetrics;
typedef struct SFT_Kerning  SFT_Kerning;
typedef struct SFT_Image    SFT_Image;

struct SFT
{
	SFT_Font *font;
	double    xScale;
	double    yScale;
	double    xOffset;
	double    yOffset;
	int       flags;
};

struct SFT_LMetrics
{
	double ascender;
	double descender;
	double lineGap;
};

struct SFT_GMetrics
{
	double advanceWidth;
	double leftSideBearing;
	int    yOffset;
	int    minWidth;
	int    minHeight;
};

struct SFT_Kerning
{
	double xShift;
	double yShift;
};

struct SFT_Image
{
	void *pixels;
	int   width;
	int   height;
};

const char *sft_version(void);

SFT_Font *sft_loadmem (const void *mem, size_t size);
SFT_Font *sft_loadfile(const char *filename);
void      sft_freefont(SFT_Font *font);

int sft_lmetrics(const SFT *sft, SFT_LMetrics *metrics);
int sft_lookup  (const SFT *sft, SFT_UChar codepoint, SFT_Glyph *glyph);
int sft_gmetrics(const SFT *sft, SFT_Glyph glyph, SFT_GMetrics *metrics);
int sft_kerning (const SFT *sft, SFT_Glyph leftGlyph, SFT_Glyph rightGlyph,
                 SFT_Kerning *kerning);
int sft_render  (const SFT *sft, SFT_Glyph glyph, SFT_Image image);

#ifdef __cplusplus
}
#endif

#endif


/* This file is part of libschrift.
 *
 * © 2019-2022 Thomas Oltmann and contributors
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE. */

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
# define restrict __restrict
#endif

#if defined(_WIN32)
# define WIN32_LEAN_AND_MEAN 1
# include <windows.h>
#else
/* POSIX feature level is set by xserv.c. */
# include <fcntl.h>
# include <sys/mman.h>
# include <sys/stat.h>
# include <unistd.h>
#endif



#define SCHRIFT_VERSION "0.10.2"

#define FILE_MAGIC_ONE             0x00010000
#define FILE_MAGIC_TWO             0x74727565

#define HORIZONTAL_KERNING         0x01
#define MINIMUM_KERNING            0x02
#define CROSS_STREAM_KERNING       0x04
#define OVERRIDE_KERNING           0x08

#define POINT_IS_ON_CURVE          0x01
#define X_CHANGE_IS_SMALL          0x02
#define Y_CHANGE_IS_SMALL          0x04
#define REPEAT_FLAG                0x08
#define X_CHANGE_IS_ZERO           0x10
#define X_CHANGE_IS_POSITIVE       0x10
#define Y_CHANGE_IS_ZERO           0x20
#define Y_CHANGE_IS_POSITIVE       0x20

#define OFFSETS_ARE_LARGE          0x001
#define ACTUAL_XY_OFFSETS          0x002
#define GOT_A_SINGLE_SCALE         0x008
#define THERE_ARE_MORE_COMPONENTS  0x020
#define GOT_AN_X_AND_Y_SCALE       0x040
#define GOT_A_SCALE_MATRIX         0x080

/* macros */
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define SIGN(x)   (((x) > 0) - ((x) < 0))
/* Allocate values on the stack if they are small enough, else spill to heap. */
#define STACK_ALLOC(var, type, thresh, count) \
	type var##_stack_[thresh]; \
	var = (count) <= (thresh) ? var##_stack_ : calloc(count, sizeof(type));
#define STACK_FREE(var) \
	if (var != var##_stack_) free(var);

enum { SrcMapping, SrcUser };

/* structs */
typedef struct Point   Point;
typedef struct Line    Line;
typedef struct Curve   Curve;
typedef struct Cell    Cell;
typedef struct Outline Outline;
typedef struct Raster  Raster;

struct Point { double x, y; };
struct Line  { uint_least16_t beg, end; };
struct Curve { uint_least16_t beg, end, ctrl; };
struct Cell  { double area, cover; };

struct Outline
{
	Point *points;
	Curve *curves;
	Line  *lines;
	uint_least16_t numPoints;
	uint_least16_t capPoints;
	uint_least16_t numCurves;
	uint_least16_t capCurves;
	uint_least16_t numLines;
	uint_least16_t capLines;
};

struct Raster
{
	Cell *cells;
	int   width;
	int   height;
};

struct SFT_Font
{
	const uint8_t *memory;
	uint_fast32_t  size;
#if defined(_WIN32)
	HANDLE         mapping;
#endif
	int            source;
	
	uint_least16_t unitsPerEm;
	int_least16_t  locaFormat;
	uint_least16_t numLongHmtx;
};

/* function declarations */
/* generic utility functions */
static void *reallocarray(void *optr, size_t nmemb, size_t size);
static inline int fast_floor(double x);
static inline int fast_ceil (double x);
/* file loading */
static int  map_file  (SFT_Font *font, const char *filename);
static void unmap_file(SFT_Font *font);
static int  init_font (SFT_Font *font);
/* simple mathematical operations */
static Point midpoint(Point a, Point b);
static void transform_points(unsigned int numPts, Point *points, double trf[6]);
static void clip_points(unsigned int numPts, Point *points, int width, int height);
/* 'outline' data structure management */
static int  init_outline(Outline *outl);
static void free_outline(Outline *outl);
static int  grow_points (Outline *outl);
static int  grow_curves (Outline *outl);
static int  grow_lines  (Outline *outl);
/* TTF parsing utilities */
static inline int is_safe_offset(SFT_Font *font, uint_fast32_t offset, uint_fast32_t margin);
static void *csearch(const void *key, const void *base,
	size_t nmemb, size_t size, int (*compar)(const void *, const void *));
static int  cmpu16(const void *a, const void *b);
static int  cmpu32(const void *a, const void *b);
static inline uint_least8_t  getu8 (SFT_Font *font, uint_fast32_t offset);
static inline int_least8_t   geti8 (SFT_Font *font, uint_fast32_t offset);
static inline uint_least16_t getu16(SFT_Font *font, uint_fast32_t offset);
static inline int_least16_t  geti16(SFT_Font *font, uint_fast32_t offset);
static inline uint_least32_t getu32(SFT_Font *font, uint_fast32_t offset);
static int gettable(SFT_Font *font, char tag[4], uint_fast32_t *offset);
/* codepoint to glyph id translation */
static int  cmap_fmt4(SFT_Font *font, uint_fast32_t table, SFT_UChar charCode, uint_fast32_t *glyph);
static int  cmap_fmt6(SFT_Font *font, uint_fast32_t table, SFT_UChar charCode, uint_fast32_t *glyph);
static int  glyph_id(SFT_Font *font, SFT_UChar charCode, uint_fast32_t *glyph);
/* glyph metrics lookup */
static int  hor_metrics(SFT_Font *font, uint_fast32_t glyph, int *advanceWidth, int *leftSideBearing);
static int  glyph_bbox(const SFT *sft, uint_fast32_t outline, int box[4]);
/* decoding outlines */
static int  outline_offset(SFT_Font *font, uint_fast32_t glyph, uint_fast32_t *offset);
static int  simple_flags(SFT_Font *font, uint_fast32_t *offset, uint_fast16_t numPts, uint8_t *flags);
static int  simple_points(SFT_Font *font, uint_fast32_t offset, uint_fast16_t numPts, uint8_t *flags, Point *points);
static int  decode_contour(uint8_t *flags, uint_fast16_t basePoint, uint_fast16_t count, Outline *outl);
static int  simple_outline(SFT_Font *font, uint_fast32_t offset, unsigned int numContours, Outline *outl);
static int  compound_outline(SFT_Font *font, uint_fast32_t offset, int recDepth, Outline *outl);
static int  decode_outline(SFT_Font *font, uint_fast32_t offset, int recDepth, Outline *outl);
/* tesselation */
static int  is_flat(Outline *outl, Curve curve);
static int  tesselate_curve(Curve curve, Outline *outl);
static int  tesselate_curves(Outline *outl);
/* silhouette rasterization */
static void sft_draw_line(Raster buf, Point origin, Point goal);
static void draw_lines(Outline *outl, Raster buf);
/* post-processing */
static void post_process(Raster buf, uint8_t *image);
/* glyph rendering */
static int  render_outline(Outline *outl, double transform[6], SFT_Image image);

/* function implementations */

const char *
sft_version(void)
{
	return SCHRIFT_VERSION;
}

/* Loads a font from a user-supplied memory range. */
SFT_Font *
sft_loadmem(const void *mem, size_t size)
{
	SFT_Font *font;
	if (size > UINT32_MAX) {
		return NULL;
	}
	if (!(font = calloc(1, sizeof *font))) {
		return NULL;
	}
	font->memory = mem;
	font->size   = (uint_fast32_t) size;
	font->source = SrcUser;
	if (init_font(font) < 0) {
		sft_freefont(font);
		return NULL;
	}
	return font;
}

/* Loads a font from the file system. To do so, it has to map the entire font into memory. */
SFT_Font *
sft_loadfile(char const *filename)
{
	SFT_Font *font;
	if (!(font = calloc(1, sizeof *font))) {
		return NULL;
	}
	if (map_file(font, filename) < 0) {
		free(font);
		return NULL;
	}
	if (init_font(font) < 0) {
		sft_freefont(font);
		return NULL;
	}
	return font;
}

void
sft_freefont(SFT_Font *font)
{
	if (!font) return;
	/* Only unmap if we mapped it ourselves. */
	if (font->source == SrcMapping)
		unmap_file(font);
	free(font);
}

int
sft_lmetrics(const SFT *sft, SFT_LMetrics *metrics)
{
	double factor;
	uint_fast32_t hhea;
	memset(metrics, 0, sizeof *metrics);
	if (gettable(sft->font, "hhea", &hhea) < 0)
		return -1;
	if (!is_safe_offset(sft->font, hhea, 36))
		return -1;
	factor = sft->yScale / sft->font->unitsPerEm;
	metrics->ascender  = geti16(sft->font, hhea + 4) * factor;
	metrics->descender = geti16(sft->font, hhea + 6) * factor;
	metrics->lineGap   = geti16(sft->font, hhea + 8) * factor;
	return 0;
}

int
sft_lookup(const SFT *sft, SFT_UChar codepoint, SFT_Glyph *glyph)
{
	return glyph_id(sft->font, codepoint, glyph);
}

int
sft_gmetrics(const SFT *sft, SFT_Glyph glyph, SFT_GMetrics *metrics)
{
	int adv, lsb;
	double xScale = sft->xScale / sft->font->unitsPerEm;
	uint_fast32_t outline;
	int bbox[4];

	memset(metrics, 0, sizeof *metrics);

	if (hor_metrics(sft->font, glyph, &adv, &lsb) < 0)
		return -1;
	metrics->advanceWidth    = adv * xScale;
	metrics->leftSideBearing = lsb * xScale + sft->xOffset;

	if (outline_offset(sft->font, glyph, &outline) < 0)
		return -1;
	if (!outline)
		return 0;
	if (glyph_bbox(sft, outline, bbox) < 0)
		return -1;
	metrics->minWidth  = bbox[2] - bbox[0] + 1;
	metrics->minHeight = bbox[3] - bbox[1] + 1;
	metrics->yOffset   = sft->flags & SFT_DOWNWARD_Y ? -bbox[3] : bbox[1];

	return 0;
}

int
sft_kerning(const SFT *sft, SFT_Glyph leftGlyph, SFT_Glyph rightGlyph,
            SFT_Kerning *kerning)
{
	void *match;
	uint_fast32_t offset;
	unsigned int numTables, numPairs, length, format, flags;
	int value;
	uint8_t key[4];

	memset(kerning, 0, sizeof *kerning);

	if (gettable(sft->font, "kern", &offset) < 0)
		return 0;

	/* Read kern table header. */
	if (!is_safe_offset(sft->font, offset, 4))
		return -1;
	if (getu16(sft->font, offset) != 0)
		return 0;
	numTables = getu16(sft->font, offset + 2);
	offset += 4;

	while (numTables > 0) {
		/* Read subtable header. */
		if (!is_safe_offset(sft->font, offset, 6))
			return -1;
		length = getu16(sft->font, offset + 2);
		format = getu8 (sft->font, offset + 4);
		flags  = getu8 (sft->font, offset + 5);
		offset += 6;

		if (format == 0 && (flags & HORIZONTAL_KERNING) && !(flags & MINIMUM_KERNING)) {
			/* Read format 0 header. */
			if (!is_safe_offset(sft->font, offset, 8))
				return -1;
			numPairs = getu16(sft->font, offset);
			offset += 8;
			if (!is_safe_offset(sft->font, offset, (uint_fast32_t) numPairs * 6))
				return -1;
			/* Look up character code pair via binary search. */
			key[0] = (leftGlyph  >> 8) & 0xFF;
			key[1] =  leftGlyph  & 0xFF;
			key[2] = (rightGlyph >> 8) & 0xFF;
			key[3] =  rightGlyph & 0xFF;
			if ((match = bsearch(key, sft->font->memory + offset,
				numPairs, 6, cmpu32)) != NULL) {
				
				value = geti16(sft->font, (uint_fast32_t) ((uint8_t *) match - sft->font->memory + 4));
				if (flags & CROSS_STREAM_KERNING) {
					kerning->yShift += value;
				} else {
					kerning->xShift += value;
				}
			}

		}

		offset += length;
		--numTables;
	}

	kerning->xShift = kerning->xShift / sft->font->unitsPerEm * sft->xScale;
	kerning->yShift = kerning->yShift / sft->font->unitsPerEm * sft->yScale;

	return 0;
}

int
sft_render(const SFT *sft, SFT_Glyph glyph, SFT_Image image)
{
	uint_fast32_t outline;
	double transform[6];
	int bbox[4];
	Outline outl;

	if (outline_offset(sft->font, glyph, &outline) < 0)
		return -1;
	if (!outline)
		return 0;
	if (glyph_bbox(sft, outline, bbox) < 0)
		return -1;
	/* Set up the transformation matrix such that
	 * the transformed bounding boxes min corner lines
	 * up with the (0, 0) point. */
	transform[0] = sft->xScale / sft->font->unitsPerEm;
	transform[1] = 0.0;
	transform[2] = 0.0;
	transform[4] = sft->xOffset - bbox[0];
	if (sft->flags & SFT_DOWNWARD_Y) {
		transform[3] = -sft->yScale / sft->font->unitsPerEm;
		transform[5] = bbox[3] - sft->yOffset;
	} else {
		transform[3] = +sft->yScale / sft->font->unitsPerEm;
		transform[5] = sft->yOffset - bbox[1];
	}
	
	memset(&outl, 0, sizeof outl);
	if (init_outline(&outl) < 0)
		goto failure;

	if (decode_outline(sft->font, outline, 0, &outl) < 0)
		goto failure;
	if (render_outline(&outl, transform, image) < 0)
		goto failure;

	free_outline(&outl);
	return 0;

failure:
	free_outline(&outl);
	return -1;
}

/* This is sqrt(SIZE_MAX+1), as s1*s2 <= SIZE_MAX
 * if both s1 < MUL_NO_OVERFLOW and s2 < MUL_NO_OVERFLOW */
#define MUL_NO_OVERFLOW	((size_t)1 << (sizeof(size_t) * 4))

/* OpenBSD's reallocarray() standard libary function.
 * A wrapper for realloc() that takes two size args like calloc().
 * Useful because it eliminates common integer overflow bugs. */
static void *
reallocarray(void *optr, size_t nmemb, size_t size)
{
	if ((nmemb >= MUL_NO_OVERFLOW || size >= MUL_NO_OVERFLOW) &&
	    nmemb > 0 && SIZE_MAX / nmemb < size) {
		errno = ENOMEM;
		return NULL;
	}
	return realloc(optr, size * nmemb);
}

/* TODO maybe we should use long here instead of int. */
static inline int
fast_floor(double x)
{
	int i = (int) x;
	return i - (i > x);
}

static inline int
fast_ceil(double x)
{
	int i = (int) x;
	return i + (i < x);
}

#if defined(_WIN32)

static int
map_file(SFT_Font *font, const char *filename)
{
	HANDLE file;
	DWORD high, low;

	font->mapping = NULL;
	font->memory  = NULL;

	file = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		return -1;
	}

	low = GetFileSize(file, &high);
	if (low == INVALID_FILE_SIZE) {
		CloseHandle(file);
		return -1;
	}

	font->size = (size_t)high << (8 * sizeof(DWORD)) | low;

	font->mapping = CreateFileMapping(file, NULL, PAGE_READONLY, high, low, NULL);
	if (!font->mapping) {
		CloseHandle(file);
		return -1;
	}

	CloseHandle(file);

	font->memory = MapViewOfFile(font->mapping, FILE_MAP_READ, 0, 0, 0);
	if (!font->memory) {
		CloseHandle(font->mapping);
		font->mapping = NULL;
		return -1;
	}

	return 0;
}

static void
unmap_file(SFT_Font *font)
{
	if (font->memory) {
		UnmapViewOfFile(font->memory);
		font->memory = NULL;
	}
	if (font->mapping) {
		CloseHandle(font->mapping);
		font->mapping = NULL;
	}
}

#else

static int
map_file(SFT_Font *font, const char *filename)
{
	struct stat info;
	int fd;
	font->memory = MAP_FAILED;
	font->size   = 0;
	font->source = SrcMapping;
	if ((fd = open(filename, O_RDONLY)) < 0) {
		return -1;
	}
	if (fstat(fd, &info) < 0) {
		close(fd);
		return -1;
	}
	/* FIXME do some basic validation on info.st_size maybe - it is signed for example, so it *could* be negative .. */
	font->memory = mmap(NULL, (size_t) info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	font->size   = (uint_fast32_t) info.st_size;
	close(fd);
	return font->memory == MAP_FAILED ? -1 : 0;
}

static void
unmap_file(SFT_Font *font)
{
	assert(font->memory != MAP_FAILED);
	munmap((void *) font->memory, font->size);
}

#endif

static int
init_font(SFT_Font *font)
{
	uint_fast32_t scalerType, head, hhea;

	if (!is_safe_offset(font, 0, 12))
		return -1;
	/* Check for a compatible scalerType (magic number). */
	scalerType = getu32(font, 0);
	if (scalerType != FILE_MAGIC_ONE && scalerType != FILE_MAGIC_TWO)
		return -1;

	if (gettable(font, "head", &head) < 0)
		return -1;
	if (!is_safe_offset(font, head, 54))
		return -1;
	font->unitsPerEm = getu16(font, head + 18);
	font->locaFormat = geti16(font, head + 50);
	
	if (gettable(font, "hhea", &hhea) < 0)
		return -1;
	if (!is_safe_offset(font, hhea, 36))
		return -1;
	font->numLongHmtx = getu16(font, hhea + 34);

	return 0;
}

static Point
midpoint(Point a, Point b)
{
	return (Point) {
		0.5 * (a.x + b.x),
		0.5 * (a.y + b.y)
	};
}

/* Applies an affine linear transformation matrix to a set of points. */
static void
transform_points(unsigned int numPts, Point *points, double trf[6])
{
	Point pt;
	unsigned int i;
	for (i = 0; i < numPts; ++i) {
		pt = points[i];
		points[i] = (Point) {
			pt.x * trf[0] + pt.y * trf[2] + trf[4],
			pt.x * trf[1] + pt.y * trf[3] + trf[5]
		};
	}
}

static void
clip_points(unsigned int numPts, Point *points, int width, int height)
{
	Point pt;
	unsigned int i;

	for (i = 0; i < numPts; ++i) {
		pt = points[i];

		if (pt.x < 0.0) {
			points[i].x = 0.0;
		}
		if (pt.x >= width) {
			points[i].x = nextafter(width, 0.0);
		}
		if (pt.y < 0.0) {
			points[i].y = 0.0;
		}
		if (pt.y >= height) {
			points[i].y = nextafter(height, 0.0);
		}
	}
}

static int
init_outline(Outline *outl)
{
	/* TODO Smaller initial allocations */
	outl->numPoints = 0;
	outl->capPoints = 64;
	if (!(outl->points = malloc(outl->capPoints * sizeof *outl->points)))
		return -1;
	outl->numCurves = 0;
	outl->capCurves = 64;
	if (!(outl->curves = malloc(outl->capCurves * sizeof *outl->curves)))
		return -1;
	outl->numLines = 0;
	outl->capLines = 64;
	if (!(outl->lines = malloc(outl->capLines * sizeof *outl->lines)))
		return -1;
	return 0;
}

static void
free_outline(Outline *outl)
{
	free(outl->points);
	free(outl->curves);
	free(outl->lines);
}

static int
grow_points(Outline *outl)
{
	void *mem;
	uint_fast16_t cap;
	assert(outl->capPoints);
	/* Since we use uint_fast16_t for capacities, we have to be extra careful not to trigger integer overflow. */
	if (outl->capPoints > UINT16_MAX / 2)
		return -1;
	cap = (uint_fast16_t) (2U * outl->capPoints);
	if (!(mem = reallocarray(outl->points, cap, sizeof *outl->points)))
		return -1;
	outl->capPoints = (uint_least16_t) cap;
	outl->points    = mem;
	return 0;
}

static int
grow_curves(Outline *outl)
{
	void *mem;
	uint_fast16_t cap;
	assert(outl->capCurves);
	if (outl->capCurves > UINT16_MAX / 2)
		return -1;
	cap = (uint_fast16_t) (2U * outl->capCurves);
	if (!(mem = reallocarray(outl->curves, cap, sizeof *outl->curves)))
		return -1;
	outl->capCurves = (uint_least16_t) cap;
	outl->curves    = mem;
	return 0;
}

static int
grow_lines(Outline *outl)
{
	void *mem;
	uint_fast16_t cap;
	assert(outl->capLines);
	if (outl->capLines > UINT16_MAX / 2)
		return -1;
	cap = (uint_fast16_t) (2U * outl->capLines);
	if (!(mem = reallocarray(outl->lines, cap, sizeof *outl->lines)))
		return -1;
	outl->capLines = (uint_least16_t) cap;
	outl->lines    = mem;
	return 0;
}

static inline int
is_safe_offset(SFT_Font *font, uint_fast32_t offset, uint_fast32_t margin)
{
	if (offset > font->size) return 0;
	if (font->size - offset < margin) return 0;
	return 1;
}

/* Like bsearch(), but returns the next highest element if key could not be found. */
static void *
csearch(const void *key, const void *base,
	size_t nmemb, size_t size,
	int (*compar)(const void *, const void *))
{
	const uint8_t *bytes = base, *sample;
	size_t low = 0, high = nmemb - 1, mid;
	if (!nmemb) return NULL;
	while (low != high) {
		mid = low + (high - low) / 2;
		sample = bytes + mid * size;
		if (compar(key, sample) > 0) {
			low = mid + 1;
		} else {
			high = mid;
		}
	}
	return (uint8_t *) bytes + low * size;
}

/* Used as a comparison function for [bc]search(). */
static int
cmpu16(const void *a, const void *b)
{
	return memcmp(a, b, 2);
}

/* Used as a comparison function for [bc]search(). */
static int
cmpu32(const void *a, const void *b)
{
	return memcmp(a, b, 4);
}

static inline uint_least8_t
getu8(SFT_Font *font, uint_fast32_t offset)
{
	assert(offset + 1 <= font->size);
	return *(font->memory + offset);
}

static inline int_least8_t
geti8(SFT_Font *font, uint_fast32_t offset)
{
	return (int_least8_t) getu8(font, offset);
}

static inline uint_least16_t
getu16(SFT_Font *font, uint_fast32_t offset)
{
	assert(offset + 2 <= font->size);
	const uint8_t *base = font->memory + offset;
	uint_least16_t b1 = base[0], b0 = base[1]; 
	return (uint_least16_t) (b1 << 8 | b0);
}

static inline int16_t
geti16(SFT_Font *font, uint_fast32_t offset)
{
	return (int_least16_t) getu16(font, offset);
}

static inline uint32_t
getu32(SFT_Font *font, uint_fast32_t offset)
{
	assert(offset + 4 <= font->size);
	const uint8_t *base = font->memory + offset;
	uint_least32_t b3 = base[0], b2 = base[1], b1 = base[2], b0 = base[3]; 
	return (uint_least32_t) (b3 << 24 | b2 << 16 | b1 << 8 | b0);
}

static int
gettable(SFT_Font *font, char tag[4], uint_fast32_t *offset)
{
	void *match;
	unsigned int numTables;
	/* No need to bounds-check access to the first 12 bytes - this gets already checked by init_font(). */
	numTables = getu16(font, 4);
	if (!is_safe_offset(font, 12, (uint_fast32_t) numTables * 16))
		return -1;
	if (!(match = bsearch(tag, font->memory + 12, numTables, 16, cmpu32)))
		return -1;
	*offset = getu32(font, (uint_fast32_t) ((uint8_t *) match - font->memory + 8));
	return 0;
}

static int
cmap_fmt4(SFT_Font *font, uint_fast32_t table, SFT_UChar charCode, SFT_Glyph *glyph)
{
	const uint8_t *segPtr;
	uint_fast32_t segIdxX2;
	uint_fast32_t endCodes, startCodes, idDeltas, idRangeOffsets, idOffset;
	uint_fast16_t segCountX2, idRangeOffset, startCode, shortCode, idDelta, id;
	uint8_t key[2] = { (uint8_t) (charCode >> 8), (uint8_t) charCode };
	/* cmap format 4 only supports the Unicode BMP. */
	if (charCode > 0xFFFF) {
		*glyph = 0;
		return 0;
	}
	shortCode = (uint_fast16_t) charCode;
	if (!is_safe_offset(font, table, 8))
		return -1;
	segCountX2 = getu16(font, table);
	if ((segCountX2 & 1) || !segCountX2)
		return -1;
	/* Find starting positions of the relevant arrays. */
	endCodes       = table + 8;
	startCodes     = endCodes + segCountX2 + 2;
	idDeltas       = startCodes + segCountX2;
	idRangeOffsets = idDeltas + segCountX2;
	if (!is_safe_offset(font, idRangeOffsets, segCountX2))
		return -1;
	/* Find the segment that contains shortCode by binary searching over
	 * the highest codes in the segments. */
	segPtr = csearch(key, font->memory + endCodes, segCountX2 / 2, 2, cmpu16);
	segIdxX2 = (uint_fast32_t) (segPtr - (font->memory + endCodes));
	/* Look up segment info from the arrays & short circuit if the spec requires. */
	if ((startCode = getu16(font, startCodes + segIdxX2)) > shortCode)
		return 0;
	idDelta = getu16(font, idDeltas + segIdxX2);
	if (!(idRangeOffset = getu16(font, idRangeOffsets + segIdxX2))) {
		/* Intentional integer under- and overflow. */
		*glyph = (shortCode + idDelta) & 0xFFFF;
		return 0;
	}
	/* Calculate offset into glyph array and determine ultimate value. */
	idOffset = idRangeOffsets + segIdxX2 + idRangeOffset + 2U * (unsigned int) (shortCode - startCode);
	if (!is_safe_offset(font, idOffset, 2))
		return -1;
	id = getu16(font, idOffset);
	/* Intentional integer under- and overflow. */
	*glyph = id ? (id + idDelta) & 0xFFFF : 0;
	return 0;
}

static int
cmap_fmt6(SFT_Font *font, uint_fast32_t table, SFT_UChar charCode, SFT_Glyph *glyph)
{
	unsigned int firstCode, entryCount;
	/* cmap format 6 only supports the Unicode BMP. */
	if (charCode > 0xFFFF) {
		*glyph = 0;
		return 0;
	}
	if (!is_safe_offset(font, table, 4))
		return -1;
	firstCode  = getu16(font, table);
	entryCount = getu16(font, table + 2);
	if (!is_safe_offset(font, table, 4 + 2 * entryCount))
		return -1;
	if (charCode < firstCode)
		return -1;
	charCode -= firstCode;
	if (!(charCode < entryCount))
		return -1;
	*glyph = getu16(font, table + 4 + 2 * charCode);
	return 0;
}

static int
cmap_fmt12_13(SFT_Font *font, uint_fast32_t table, SFT_UChar charCode, SFT_Glyph *glyph, int which)
{
	uint32_t len, numEntries;
	uint_fast32_t i;

	*glyph = 0;

    /* check that the entire header is present */
	if (!is_safe_offset(font, table, 16))
		return -1;

	len = getu32(font, table + 4);

	/* A minimal header is 16 bytes */
	if (len < 16)
		return -1;

	if (!is_safe_offset(font, table, len))
		return -1;

	numEntries = getu32(font, table + 12);

	/* Ensure the declared number of groups fits within the subtable. */
	if (numEntries > (len - 16) / 12)
		return -1;

	for (i = 0; i < numEntries; ++i) {
		uint32_t firstCode, lastCode, glyphOffset;
		firstCode = getu32(font, table + (i * 12) + 16);
		lastCode = getu32(font, table + (i * 12) + 16 + 4);
		if (charCode < firstCode || charCode > lastCode)
			continue;
		glyphOffset = getu32(font, table + (i * 12) + 16 + 8);
		if (which == 12)
			*glyph = (charCode-firstCode) + glyphOffset;
		else
			*glyph = glyphOffset;
		return 0;
	}

	return 0;
}

/* Maps Unicode code points to glyph indices. */
static int
glyph_id(SFT_Font *font, SFT_UChar charCode, SFT_Glyph *glyph)
{
	uint_fast32_t cmap, entry, table;
	unsigned int idx, numEntries;
	int type, format;
	
	*glyph = 0;

	if (gettable(font, "cmap", &cmap) < 0)
		return -1;

	if (!is_safe_offset(font, cmap, 4))
		return -1;
	numEntries = getu16(font, cmap + 2);

	if (!is_safe_offset(font, cmap, 4 + numEntries * 8))
		return -1;

	/* First look for a 'full repertoire'/non-BMP map. */
	for (idx = 0; idx < numEntries; ++idx) {
		entry = cmap + 4 + idx * 8;
		type = getu16(font, entry) * 0100 + getu16(font, entry + 2);
		/* Complete unicode map */
		if (type == 0004 || type == 0312) {
			table = cmap + getu32(font, entry + 4);
			if (!is_safe_offset(font, table, 8))
				return -1;
			/* Dispatch based on cmap format. */
			format = getu16(font, table);
			switch (format) {
			case 12:
				return cmap_fmt12_13(font, table, charCode, glyph, 12);
			default:
				return -1;
			}
		}
	}

	/* If no 'full repertoire' cmap was found, try looking for a BMP map. */
	for (idx = 0; idx < numEntries; ++idx) {
		entry = cmap + 4 + idx * 8;
		type = getu16(font, entry) * 0100 + getu16(font, entry + 2);
		/* Unicode BMP */
		if (type == 0003 || type == 0301) {
			table = cmap + getu32(font, entry + 4);
			if (!is_safe_offset(font, table, 6))
				return -1;
			/* Dispatch based on cmap format. */
			switch (getu16(font, table)) {
			case 4:
				return cmap_fmt4(font, table + 6, charCode, glyph);
			case 6:
				return cmap_fmt6(font, table + 6, charCode, glyph);
			default:
				return -1;
			}
		}
	}

	return -1;
}

static int
hor_metrics(SFT_Font *font, SFT_Glyph glyph, int *advanceWidth, int *leftSideBearing)
{
	uint_fast32_t hmtx, offset, boundary;
	if (gettable(font, "hmtx", &hmtx) < 0)
		return -1;
	if (glyph < font->numLongHmtx) {
		/* glyph is inside long metrics segment. */
		offset = hmtx + 4 * glyph;
		if (!is_safe_offset(font, offset, 4))
			return -1;
		*advanceWidth = getu16(font, offset);
		*leftSideBearing = geti16(font, offset + 2);
		return 0;
	} else {
		/* glyph is inside short metrics segment. */
		boundary = hmtx + 4U * (uint_fast32_t) font->numLongHmtx;
		if (boundary < 4)
			return -1;
		
		offset = boundary - 4;
		if (!is_safe_offset(font, offset, 4))
			return -1;
		*advanceWidth = getu16(font, offset);
		
		offset = boundary + 2 * (glyph - font->numLongHmtx);
		if (!is_safe_offset(font, offset, 2))
			return -1;
		*leftSideBearing = geti16(font, offset);
		return 0;
	}
}

static int
glyph_bbox(const SFT *sft, uint_fast32_t outline, int box[4])
{
	double xScale, yScale;
	/* Read the bounding box from the font file verbatim. */
	if (!is_safe_offset(sft->font, outline, 10))
		return -1;
	box[0] = geti16(sft->font, outline + 2);
	box[1] = geti16(sft->font, outline + 4);
	box[2] = geti16(sft->font, outline + 6);
	box[3] = geti16(sft->font, outline + 8);
	if (box[2] <= box[0] || box[3] <= box[1])
		return -1;
	/* Transform the bounding box into SFT coordinate space. */
	xScale = sft->xScale / sft->font->unitsPerEm;
	yScale = sft->yScale / sft->font->unitsPerEm;
	box[0] = (int) floor(box[0] * xScale + sft->xOffset);
	box[1] = (int) floor(box[1] * yScale + sft->yOffset);
	box[2] = (int) ceil (box[2] * xScale + sft->xOffset);
	box[3] = (int) ceil (box[3] * yScale + sft->yOffset);
	return 0;
}

/* Returns the offset into the font that the glyph's outline is stored at. */
static int
outline_offset(SFT_Font *font, SFT_Glyph glyph, uint_fast32_t *offset)
{
	uint_fast32_t loca, glyf;
	uint_fast32_t base, this, next;

	if (gettable(font, "loca", &loca) < 0)
		return -1;
	if (gettable(font, "glyf", &glyf) < 0)
		return -1;

	if (font->locaFormat == 0) {
		base = loca + 2 * glyph;

		if (!is_safe_offset(font, base, 4))
			return -1;
		
		this = 2U * (uint_fast32_t) getu16(font, base);
		next = 2U * (uint_fast32_t) getu16(font, base + 2);
	} else {
		base = loca + 4 * glyph;

		if (!is_safe_offset(font, base, 8))
			return -1;

		this = getu32(font, base);
		next = getu32(font, base + 4);
	}

	*offset = this == next ? 0 : glyf + this;
	return 0;
}

/* For a 'simple' outline, determines each point of the outline with a set of flags. */
static int
simple_flags(SFT_Font *font, uint_fast32_t *offset, uint_fast16_t numPts, uint8_t *flags)
{
	uint_fast32_t off = *offset;
	uint_fast16_t i;
	uint8_t value = 0, repeat = 0;
	for (i = 0; i < numPts; ++i) {
		if (repeat) {
			--repeat;
		} else {
			if (!is_safe_offset(font, off, 1))
				return -1;
			value = getu8(font, off++);
			if (value & REPEAT_FLAG) {
				if (!is_safe_offset(font, off, 1))
					return -1;
				repeat = getu8(font, off++);
			}
		}
		flags[i] = value;
	}
	*offset = off;
	return 0;
}

/* For a 'simple' outline, decodes both X and Y coordinates for each point of the outline. */
static int
simple_points(SFT_Font *font, uint_fast32_t offset, uint_fast16_t numPts, uint8_t *flags, Point *points)
{
	long accum, value, bit;
	uint_fast16_t i;

	accum = 0L;
	for (i = 0; i < numPts; ++i) {
		if (flags[i] & X_CHANGE_IS_SMALL) {
			if (!is_safe_offset(font, offset, 1))
				return -1;
			value = (long) getu8(font, offset++);
			bit = !!(flags[i] & X_CHANGE_IS_POSITIVE);
			accum -= (value ^ -bit) + bit;
		} else if (!(flags[i] & X_CHANGE_IS_ZERO)) {
			if (!is_safe_offset(font, offset, 2))
				return -1;
			accum += geti16(font, offset);
			offset += 2;
		}
		points[i].x = (double) accum;
	}

	accum = 0L;
	for (i = 0; i < numPts; ++i) {
		if (flags[i] & Y_CHANGE_IS_SMALL) {
			if (!is_safe_offset(font, offset, 1))
				return -1;
			value = (long) getu8(font, offset++);
			bit = !!(flags[i] & Y_CHANGE_IS_POSITIVE);
			accum -= (value ^ -bit) + bit;
		} else if (!(flags[i] & Y_CHANGE_IS_ZERO)) {
			if (!is_safe_offset(font, offset, 2))
				return -1;
			accum += geti16(font, offset);
			offset += 2;
		}
		points[i].y = (double) accum;
	}

	return 0;
}

static int
decode_contour(uint8_t *flags, uint_fast16_t basePoint, uint_fast16_t count, Outline *outl)
{
	uint_fast16_t i;
	uint_least16_t looseEnd, beg, ctrl, center, cur;
	unsigned int gotCtrl;

	/* Skip contours with less than two points, since the following algorithm can't handle them and
	 * they should appear invisible either way (because they don't have any area). */
	if (count < 2) return 0;

	assert(basePoint <= UINT16_MAX - count);

	if (flags[0] & POINT_IS_ON_CURVE) {
		looseEnd = (uint_least16_t) basePoint++;
		++flags;
		--count;
	} else if (flags[count - 1] & POINT_IS_ON_CURVE) {
		looseEnd = (uint_least16_t) (basePoint + --count);
	} else {
		if (outl->numPoints >= outl->capPoints && grow_points(outl) < 0)
			return -1;

		looseEnd = outl->numPoints;
		outl->points[outl->numPoints++] = midpoint(
			outl->points[basePoint],
			outl->points[basePoint + count - 1]);
	}
	beg = looseEnd;
	gotCtrl = 0;
	for (i = 0; i < count; ++i) {
		/* cur can't overflow because we ensure that basePoint + count < 0xFFFF before calling decode_contour(). */
		cur = (uint_least16_t) (basePoint + i);
		/* NOTE clang-analyzer will often flag this and another piece of code because it thinks that flags and
		 * outl->points + basePoint don't always get properly initialized -- even when you explicitly loop over both
		 * and set every element to zero (but not when you use memset). This is a known clang-analyzer bug:
		 * http://clang-developers.42468.n3.nabble.com/StaticAnalyzer-False-positive-with-loop-handling-td4053875.html */
		if (flags[i] & POINT_IS_ON_CURVE) {
			if (gotCtrl) {
				if (outl->numCurves >= outl->capCurves && grow_curves(outl) < 0)
					return -1;
				outl->curves[outl->numCurves++] = (Curve) { beg, cur, ctrl };
			} else {
				if (outl->numLines >= outl->capLines && grow_lines(outl) < 0)
					return -1;
				outl->lines[outl->numLines++] = (Line) { beg, cur };
			}
			beg = cur;
			gotCtrl = 0;
		} else {
			if (gotCtrl) {
				center = outl->numPoints;
				if (outl->numPoints >= outl->capPoints && grow_points(outl) < 0)
					return -1;
				outl->points[center] = midpoint(outl->points[ctrl], outl->points[cur]);
				++outl->numPoints;

				if (outl->numCurves >= outl->capCurves && grow_curves(outl) < 0)
					return -1;
				outl->curves[outl->numCurves++] = (Curve) { beg, center, ctrl };

				beg = center;
			}
			ctrl = cur;
			gotCtrl = 1;
		}
	}
	if (gotCtrl) {
		if (outl->numCurves >= outl->capCurves && grow_curves(outl) < 0)
			return -1;
		outl->curves[outl->numCurves++] = (Curve) { beg, looseEnd, ctrl };
	} else {
		if (outl->numLines >= outl->capLines && grow_lines(outl) < 0)
			return -1;
		outl->lines[outl->numLines++] = (Line) { beg, looseEnd };
	}

	return 0;
}

static int
simple_outline(SFT_Font *font, uint_fast32_t offset, unsigned int numContours, Outline *outl)
{
	uint_fast16_t *endPts = NULL;
	uint8_t *flags = NULL;
	uint_fast16_t numPts;
	unsigned int i;

	assert(numContours > 0);

	uint_fast16_t basePoint = outl->numPoints;

	if (!is_safe_offset(font, offset, numContours * 2 + 2))
		goto failure;
	numPts = getu16(font, offset + (numContours - 1) * 2);
	if (numPts >= UINT16_MAX)
		goto failure;
	numPts++;
	if (outl->numPoints > UINT16_MAX - numPts)
		goto failure;

	while (outl->capPoints < basePoint + numPts) {
		if (grow_points(outl) < 0)
			goto failure;
	}
	
	STACK_ALLOC(endPts, uint_fast16_t, 16, numContours);
	if (endPts == NULL)
		goto failure;
	STACK_ALLOC(flags, uint8_t, 128, numPts);
	if (flags == NULL)
		goto failure;

	for (i = 0; i < numContours; ++i) {
		endPts[i] = getu16(font, offset);
		offset += 2;
	}
	/* Ensure that endPts are never falling.
	 * Falling endPts have no sensible interpretation and most likely only occur in malicious input.
	 * Therefore, we bail, should we ever encounter such input. */
	for (i = 0; i < numContours - 1; ++i) {
		if (endPts[i + 1] < endPts[i] + 1)
			goto failure;
	}
	offset += 2U + getu16(font, offset);

	if (simple_flags(font, &offset, numPts, flags) < 0)
		goto failure;
	if (simple_points(font, offset, numPts, flags, outl->points + basePoint) < 0)
		goto failure;
	outl->numPoints = (uint_least16_t) (outl->numPoints + numPts);

	uint_fast16_t beg = 0;
	for (i = 0; i < numContours; ++i) {
		uint_fast16_t count = endPts[i] - beg + 1;
		if (decode_contour(flags + beg, basePoint + beg, count, outl) < 0)
			goto failure;
		beg = endPts[i] + 1;
	}

	STACK_FREE(endPts);
	STACK_FREE(flags);
	return 0;
failure:
	STACK_FREE(endPts);
	STACK_FREE(flags);
	return -1;
}

static int
compound_outline(SFT_Font *font, uint_fast32_t offset, int recDepth, Outline *outl)
{
	double local[6];
	uint_fast32_t outline;
	unsigned int flags, glyph, basePoint;
	/* Guard against infinite recursion (compound glyphs that have themselves as component). */
	if (recDepth >= 4)
		return -1;
	do {
		memset(local, 0, sizeof local);
		if (!is_safe_offset(font, offset, 4))
			return -1;
		flags = getu16(font, offset);
		glyph = getu16(font, offset + 2);
		offset += 4;
		/* We don't implement point matching, and neither does stb_truetype for that matter. */
		if (!(flags & ACTUAL_XY_OFFSETS))
			return -1;
		/* Read additional X and Y offsets (in FUnits) of this component. */
		if (flags & OFFSETS_ARE_LARGE) {
			if (!is_safe_offset(font, offset, 4))
				return -1;
			local[4] = geti16(font, offset);
			local[5] = geti16(font, offset + 2);
			offset += 4;
		} else {
			if (!is_safe_offset(font, offset, 2))
				return -1;
			local[4] = geti8(font, offset);
			local[5] = geti8(font, offset + 1);
			offset += 2;
		}
		if (flags & GOT_A_SINGLE_SCALE) {
			if (!is_safe_offset(font, offset, 2))
				return -1;
			local[0] = geti16(font, offset) / 16384.0;
			local[3] = local[0];
			offset += 2;
		} else if (flags & GOT_AN_X_AND_Y_SCALE) {
			if (!is_safe_offset(font, offset, 4))
				return -1;
			local[0] = geti16(font, offset + 0) / 16384.0;
			local[3] = geti16(font, offset + 2) / 16384.0;
			offset += 4;
		} else if (flags & GOT_A_SCALE_MATRIX) {
			if (!is_safe_offset(font, offset, 8))
				return -1;
			local[0] = geti16(font, offset + 0) / 16384.0;
			local[1] = geti16(font, offset + 2) / 16384.0;
			local[2] = geti16(font, offset + 4) / 16384.0;
			local[3] = geti16(font, offset + 6) / 16384.0;
			offset += 8;
		} else {
			local[0] = 1.0;
			local[3] = 1.0;
		}
		/* At this point, Apple's spec more or less tells you to scale the matrix by its own L1 norm.
		 * But stb_truetype scales by the L2 norm. And FreeType2 doesn't scale at all.
		 * Furthermore, Microsoft's spec doesn't even mention anything like this.
		 * It's almost as if nobody ever uses this feature anyway. */
		if (outline_offset(font, glyph, &outline) < 0)
			return -1;
		if (outline) {
			basePoint = outl->numPoints;
			if (decode_outline(font, outline, recDepth + 1, outl) < 0)
				return -1;
			transform_points(outl->numPoints - basePoint, outl->points + basePoint, local);
		}
	} while (flags & THERE_ARE_MORE_COMPONENTS);

	return 0;
}

static int
decode_outline(SFT_Font *font, uint_fast32_t offset, int recDepth, Outline *outl)
{
	int numContours;
	if (!is_safe_offset(font, offset, 10))
		return -1;
	numContours = geti16(font, offset);
	if (numContours > 0) {
		/* Glyph has a 'simple' outline consisting of a number of contours. */
		return simple_outline(font, offset + 10, (unsigned int) numContours, outl);
	} else if (numContours < 0) {
		/* Glyph has a compound outline combined from mutiple other outlines. */
		return compound_outline(font, offset + 10, recDepth, outl);
	} else {
		return 0;
	}
}

/* A heuristic to tell whether a given curve can be approximated closely enough by a line. */
static int
is_flat(Outline *outl, Curve curve)
{
	const double maxArea2 = 2.0;
	Point a = outl->points[curve.beg];
	Point b = outl->points[curve.ctrl];
	Point c = outl->points[curve.end];
	Point g = { b.x-a.x, b.y-a.y };
	Point h = { c.x-a.x, c.y-a.y };
	double area2 = fabs(g.x*h.y-h.x*g.y);
	return area2 <= maxArea2;
}

static int
tesselate_curve(Curve curve, Outline *outl)
{
	/* From my tests I can conclude that this stack barely reaches a top height
	 * of 4 elements even for the largest font sizes I'm willing to support. And
	 * as space requirements should only grow logarithmically, I think 10 is
	 * more than enough. */
#define STACK_SIZE 10
	Curve stack[STACK_SIZE];
	unsigned int top = 0;
	for (;;) {
		if (is_flat(outl, curve) || top >= STACK_SIZE) {
			if (outl->numLines >= outl->capLines && grow_lines(outl) < 0)
				return -1;
			outl->lines[outl->numLines++] = (Line) { curve.beg, curve.end };
			if (top == 0) break;
			curve = stack[--top];
		} else {
			uint_least16_t ctrl0 = outl->numPoints;
			if (outl->numPoints >= outl->capPoints && grow_points(outl) < 0)
				return -1;
			outl->points[ctrl0] = midpoint(outl->points[curve.beg], outl->points[curve.ctrl]);
			++outl->numPoints;

			uint_least16_t ctrl1 = outl->numPoints;
			if (outl->numPoints >= outl->capPoints && grow_points(outl) < 0)
				return -1;
			outl->points[ctrl1] = midpoint(outl->points[curve.ctrl], outl->points[curve.end]);
			++outl->numPoints;

			uint_least16_t pivot = outl->numPoints;
			if (outl->numPoints >= outl->capPoints && grow_points(outl) < 0)
				return -1;
			outl->points[pivot] = midpoint(outl->points[ctrl0], outl->points[ctrl1]);
			++outl->numPoints;

			stack[top++] = (Curve) { curve.beg, pivot, ctrl0 };
			curve = (Curve) { pivot, curve.end, ctrl1 };
		}
	}
	return 0;
#undef STACK_SIZE
}

static int
tesselate_curves(Outline *outl)
{
	unsigned int i;
	for (i = 0; i < outl->numCurves; ++i) {
		if (tesselate_curve(outl->curves[i], outl) < 0)
			return -1;
	}
	return 0;
}

/* Draws a line into the buffer. Uses a custom 2D raycasting algorithm to do so. */
static void
sft_draw_line(Raster buf, Point origin, Point goal)
{
	Point delta;
	Point nextCrossing;
	Point crossingIncr;
	double halfDeltaX;
	double prevDistance = 0.0, nextDistance;
	double xAverage, yDifference;
	struct { int x, y; } pixel;
	struct { int x, y; } dir;
	int step, numSteps = 0;
	Cell *restrict cptr, cell;

	delta.x = goal.x - origin.x;
	delta.y = goal.y - origin.y;
	dir.x = SIGN(delta.x);
	dir.y = SIGN(delta.y);

	if (!dir.y) {
		return;
	}
	
	crossingIncr.x = dir.x ? fabs(1.0 / delta.x) : 1.0;
	crossingIncr.y = fabs(1.0 / delta.y);

	if (!dir.x) {
		pixel.x = fast_floor(origin.x);
		nextCrossing.x = 100.0;
	} else {
		if (dir.x > 0) {
			pixel.x = fast_floor(origin.x);
			nextCrossing.x = (origin.x - pixel.x) * crossingIncr.x;
			nextCrossing.x = crossingIncr.x - nextCrossing.x;
			numSteps += fast_ceil(goal.x) - fast_floor(origin.x) - 1;
		} else {
			pixel.x = fast_ceil(origin.x) - 1;
			nextCrossing.x = (origin.x - pixel.x) * crossingIncr.x;
			numSteps += fast_ceil(origin.x) - fast_floor(goal.x) - 1;
		}
	}

	if (dir.y > 0) {
		pixel.y = fast_floor(origin.y);
		nextCrossing.y = (origin.y - pixel.y) * crossingIncr.y;
		nextCrossing.y = crossingIncr.y - nextCrossing.y;
		numSteps += fast_ceil(goal.y) - fast_floor(origin.y) - 1;
	} else {
		pixel.y = fast_ceil(origin.y) - 1;
		nextCrossing.y = (origin.y - pixel.y) * crossingIncr.y;
		numSteps += fast_ceil(origin.y) - fast_floor(goal.y) - 1;
	}

	nextDistance = MIN(nextCrossing.x, nextCrossing.y);
	halfDeltaX = 0.5 * delta.x;

	for (step = 0; step < numSteps; ++step) {
		xAverage = origin.x + (prevDistance + nextDistance) * halfDeltaX;
		yDifference = (nextDistance - prevDistance) * delta.y;
		cptr = &buf.cells[pixel.y * buf.width + pixel.x];
		cell = *cptr;
		cell.cover += yDifference;
		xAverage -= (double) pixel.x;
		cell.area += (1.0 - xAverage) * yDifference;
		*cptr = cell;
		prevDistance = nextDistance;
		int alongX = nextCrossing.x < nextCrossing.y;
		pixel.x += alongX ? dir.x : 0;
		pixel.y += alongX ? 0 : dir.y;
		nextCrossing.x += alongX ? crossingIncr.x : 0.0;
		nextCrossing.y += alongX ? 0.0 : crossingIncr.y;
		nextDistance = MIN(nextCrossing.x, nextCrossing.y);
	}

	xAverage = origin.x + (prevDistance + 1.0) * halfDeltaX;
	yDifference = (1.0 - prevDistance) * delta.y;
	cptr = &buf.cells[pixel.y * buf.width + pixel.x];
	cell = *cptr;
	cell.cover += yDifference;
	xAverage -= (double) pixel.x;
	cell.area += (1.0 - xAverage) * yDifference;
	*cptr = cell;
}

static void
draw_lines(Outline *outl, Raster buf)
{
	unsigned int i;
	for (i = 0; i < outl->numLines; ++i) {
		Line  line   = outl->lines[i];
		Point origin = outl->points[line.beg];
		Point goal   = outl->points[line.end];
		sft_draw_line(buf, origin, goal);
	}
}

/* Integrate the values in the buffer to arrive at the final grayscale image. */
static void
post_process(Raster buf, uint8_t *image)
{
	Cell cell;
	double accum = 0.0, value;
	unsigned int i, num;
	num = (unsigned int) buf.width * (unsigned int) buf.height;
	for (i = 0; i < num; ++i) {
		cell     = buf.cells[i];
		value    = fabs(accum + cell.area);
		value    = MIN(value, 1.0);
		value    = value * 255.0 + 0.5;
		image[i] = (uint8_t) value;
		accum   += cell.cover;
	}
}

static int
render_outline(Outline *outl, double transform[6], SFT_Image image)
{
	Cell *cells = NULL;
	Raster buf;
	unsigned int numPixels;
	
	numPixels = (unsigned int) image.width * (unsigned int) image.height;

	STACK_ALLOC(cells, Cell, 128 * 128, numPixels);
	if (!cells) {
		return -1;
	}
	memset(cells, 0, numPixels * sizeof *cells);
	buf.cells  = cells;
	buf.width  = image.width;
	buf.height = image.height;

	transform_points(outl->numPoints, outl->points, transform);

	clip_points(outl->numPoints, outl->points, image.width, image.height);

	if (tesselate_curves(outl) < 0) {
		STACK_FREE(cells);
		return -1;
	}

	draw_lines(outl, buf);

	post_process(buf, image.pixels);

	STACK_FREE(cells);
	return 0;
}


/* Embedded font payloads: GNU assembler .incbin keeps the executable self-contained. */
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
__asm__(
    ".section .rodata\n"
    ".balign 16\n"
    ".global xserv_arial_ttf_start\n"
    "xserv_arial_ttf_start:\n"
    ".incbin \"arial.ttf\"\n"
    ".global xserv_arial_ttf_end\n"
    "xserv_arial_ttf_end:\n"
    ".balign 16\n"
    ".global xserv_console_ttf_start\n"
    "xserv_console_ttf_start:\n"
    ".incbin \"console.ttf\"\n"
    ".global xserv_console_ttf_end\n"
    "xserv_console_ttf_end:\n"
    ".previous\n"
);
#else
#error "xserv embedded .incbin font support currently requires GCC/Clang on x86"
#endif

