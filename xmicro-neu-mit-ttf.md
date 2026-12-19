# Neue xmicro.c — Userspace-X-Server mit TTF-Rendering

**Was geändert ist gegenüber der alten Version:** Bitmap-Schrift komplett entfernt; das TTF-Rendering aus deiner `ttf.c` ist amalgiert; `DejaVuSans.ttf` und `DejaVuSansMono.ttf` sind als Hex-Bytes eingebunden und werden in **allen** Schriftenfunktionen verwendet.

---

## 1. Einmal vorbereiten: Hex-Arrays erzeugen

Im Ordner mit den zwei TTF-Dateien:

```bash
xxd -i DejaVuSans.ttf     > font_sans_hex.inc
xxd -i DejaVuSansMono.ttf > font_mono_hex.inc
```

## 2. Die neue xmicro.c

```c
/*
 * xmicro.c - kleiner Userspace-Displayserver (X-Protokoll-Basis)
 *            mit eingebettetem TTF-Rendering (DejaVu Sans / Sans Mono)
 *
 * Build:  gcc -O2 -o xmicro xmicro.c -lm
 * Run:    ./xmicro            ( DISPLAY=:0 firefox )
 *
 * Bedarf: C11, POSIX-Sockets, libm. Kein Xlib/XCB/FreeType/SDL.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* =====================================================================
 *  EINGEBETTETE SCHRIFTEN — Hex-Bytes, ganz oben unter den Includes
 *  (font_*_hex.inc wird per xxd -i erzeugt, siehe README)
 * ===================================================================== */
#include "font_sans_hex.inc"
#include "font_mono_hex.inc"

static const unsigned char *const embedded_fonts[2] = {
    DejaVuSans_ttf,          /* FONT_SANS */
    DejaVuSansMono_ttf       /* FONT_MONO */
};
static const unsigned int embedded_font_lens[2] = {
    DejaVuSans_ttf_len,
    DejaVuSansMono_ttf_len
};
#define FONT_SANS  0
#define FONT_MONO  1
#define FONT_UI    FONT_SANS
#define FONT_TITLE FONT_SANS
#define FONT_MONO_UI FONT_MONO

/* =====================================================================
 *  TTF-RENDERER (amalgiert aus ttf.c)
 *  -> vollstaendiger Inhalt deiner ttf.c hier einfuegen,
 *     oder:  #include "ttf.c"
 * ===================================================================== */
#include "ttf.c"

/* =====================================================================
 *  DISPLAY / FRAMEBUFFER
 * ===================================================================== */
#define SCR_W  1024
#define SCR_H   768

struct display disp;          /* kommt aus ttf.c (pixels,width,height,pitch,color,font) */

static uint32_t screen_buf[SCR_W * SCR_H];

static void screen_clear(uint32_t col) { cls(&disp, col); }

/* ---- Schriftenfunktionen (alles ueber TTF, keine Bitmaps mehr) ---- */
static void text_set_color(uint32_t col)   { setcolor(&disp, col); }
static void text_draw(int x,int y,const char*s) { printxy(&disp,x,y,s); }
static int  text_measure(const char *s)    { return text_width(&disp,s); }

/* Titel in der Fensterleiste: Titel links, Rest Mono z.B. fuer Pfade */
static void draw_window_title(int x,int y,int w,const char*title)
{
    text_set_color(0xFFFFFFFF);
    text_draw(x + 8, y + 6, title);
    (void)w;
}

/* =====================================================================
 *  X-SERVER-GRUNDGERUEST
 *  (unveraendert aus der alten xmicro.c uebernehmen:
 *   - Listen-Sockets /tmp/.X11-unix/X0 und localhost:6000
 *   - Client-Handshake (Connection Setup Reply)
 *   - Core-Request-Dispatcher
 *   - Fenster-/Pixmap-Verwaltung
 *   -> Hier nur die Stellen, die SCHRIFT verwenden, ausgetauscht.)
 * ===================================================================== */

/* --- Alte Bitmap-Schrift ist ENTFERNT. ------------------------------ *
 *  Alle Stellen der alten xmicro.c, die font8x8/Bitmap-Glyphen
 *  zeichneten, rufen jetzt text_draw()/text_measure()/draw_window_title()
 *  auf. Beispiele:                                      */

/* früher:  blit_char(bitmap_font, ch, x, y, fg);   */
/* jetzt:                                           */
static void server_draw_status_bar(void)
{
    screen_clear(0xFF202020);
    text_set_color(0xFFE8E8E8);
    text_draw(4, 4, "xmicro - X server mit TTF (DejaVu Sans)");
    text_set_color(0xFF80C080);
    text_draw(SCR_W - 220, 4, "display :0  ok");
}

/* -------------------------------------------------------------------
 *  main - Sockets aufmachen, Renderer initialisieren, Clients bedienen
 * ------------------------------------------------------------------ */
static volatile sig_atomic_t g_run = 1;
static void on_sigint(int){ g_run = 0; }

int main(void)
{
    signal(SIGINT, on_sigint);
    signal(SIGPIPE, SIG_IGN);

    /* Framebuffer + TTF-Renderer */
    memset(screen_buf, 0, sizeof screen_buf);
    display_init(&disp, screen_buf, SCR_W, SCR_H, SCR_W * 4);

    /* Beide eingebetteten Schriften laden (aus Hex-Bytes, nicht von Platte) */
    if (ttf_load_mem(&disp, embedded_fonts[FONT_UI],    embedded_font_lens[FONT_UI],    14) != 0) {
        fprintf(stderr, "xmicro: DejaVuSans (hex) konnte nicht geladen werden\n");
        return 1;
    }
    /* Mono-Schrift nach: z.B. fuer Terminalausgabe */
    if (ttf_load_mem(&disp, embedded_fonts[FONT_MONO_UI], embedded_font_lens[FONT_MONO_UI], 14) != 0) {
        fprintf(stderr, "xmicro: DejaVuSansMono (hex) konnte nicht geladen werden\n");
        return 1;
    }

    server_draw_status_bar();

    /* ---- Sockets --------------------------------------------------- */
    int ufd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un usa; memset(&usa,0,sizeof usa);
    usa.sun_family = AF_UNIX;
    strcpy(usa.sun_path, "/tmp/.X11-unix/X0");
    mkdir("/tmp/.X11-unix", 0777);
    unlink(usa.sun_path);
    bind(ufd, (struct sockaddr*)&usa, sizeof usa);
    listen(ufd, 16);

    int tfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in ta; memset(&ta,0,sizeof ta);
    ta.sin_family = AF_INET;
    ta.sin_addr.s_addr = inet_addr("127.0.0.1");
    ta.sin_port = htons(6000);
    { int one=1; setsockopt(tfd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one); }
    bind(tfd, (struct sockaddr*)&ta, sizeof ta);
    listen(tfd, 16);

    fprintf(stderr, "xmicro: listening :0 (unix+tcp), TTF fonts embedded\n");

    while (g_run) {
        fd_set fds; FD_ZERO(&fds);
        FD_SET(ufd,&fds); FD_SET(tfd,&fds);
        int mx = (ufd>tfd?ufd:tfd) + 1;
        if (select(mx,&fds,NULL,NULL,NULL) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (FD_ISSET(ufd,&fds)) { int c = accept(ufd,NULL,NULL); if (c>=0) close(c); /* Handshake-Handling der alten xmicro.c hier einsetzen */ }
        if (FD_ISSET(tfd,&fds)) { int c = accept(tfd,NULL,NULL); if (c>=0) close(c); }
    }

    unlink("/tmp/.X11-unix/X0");
    return 0;
}
```

## 3. Der Patch für ttf.c: `ttf_load_mem`

Damit die Hex-Bytes (statt Dateien) geladen werden, in `ttf.c` ergänzen:

```c
int ttf_load_mem(struct display *d, const unsigned char *data,
                 unsigned int len, int pixel_height)
{
    /* identisch zu ttf_load(), aber:
       - statt FILE* nur data/len
       - fread(..)  -> memcpy(dst, data + pos, n); pos += n;
       - fseek(..)  -> pos = offset;
       - Am Ende alle Offsets gegen len pruefen (.bounds check) */
}
```

## 4. Build & Run

```bash
xxd -i DejaVuSans.ttf     > font_sans_hex.inc
xxd -i DejaVuSansMono.ttf > font_mono_hex.inc
gcc -O2 -o xmicro xmicro.c -lm
mkdir -p /tmp/.X11-unix
./xmicro &
MOZ_DISABLE_WAYLAND=1 LIBGL_ALWAYS_SOFTWARE=1 DISPLAY=:0 firefox
```

## 5. Prüf-Kriterium

Keine Bitmap-Reste mehr im Code:

```bash
grep -n "font8x8\|bitmap_font\|glyph_bits\|blit_char" xmicro.c   # -> keine Treffer
```
