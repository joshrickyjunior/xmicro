/*
 * xclientdemo.c -- a small X11 client used to exercise xmicro.
 *
 *   cc -O2 -o xclientdemo xclientdemo.c -lX11
 *   DISPLAY=:99 ./xclientdemo
 *
 * Draws rectangles, lines, arcs, polygons, points, off-screen pixmaps and
 * text, so that every drawing primitive of the server is used at least once.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>

int main(int argc, char **argv)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "cannot open display\n"); return 1; }

    int scr = DefaultScreen(dpy);
    int W = 820, H = 620;
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 60, 50,
                                     (unsigned)W, (unsigned)H, 3,
                                     BlackPixel(dpy, scr), 0x101820);
    XStoreName(dpy, win, "xmicro demo");
    XSelectInput(dpy, win, ExposureMask | StructureNotifyMask | KeyPressMask);

    XSizeHints *hints = XAllocSizeHints();
    hints->flags = PSize | PMinSize;
    hints->width = W; hints->height = H;
    hints->min_width = 200; hints->min_height = 150;
    XSetWMNormalHints(dpy, win, hints);
    XFree(hints);

    XMapWindow(dpy, win);

    GC gc = XCreateGC(dpy, win, 0, NULL);
    XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);

    unsigned long hdr, txt, c1, c2, c3;
    Colormap cmap = DefaultColormap(dpy, scr);
    XColor col;
    XParseColor(dpy, cmap, "#12203a", &col); XAllocColor(dpy, cmap, &col); hdr = col.pixel;
    XParseColor(dpy, cmap, "#7fd4ff", &col); XAllocColor(dpy, cmap, &col); txt = col.pixel;
    XParseColor(dpy, cmap, "#ff7043", &col); XAllocColor(dpy, cmap, &col); c1 = col.pixel;
    XParseColor(dpy, cmap, "#66bb6a", &col); XAllocColor(dpy, cmap, &col); c2 = col.pixel;
    XParseColor(dpy, cmap, "#ab47bc", &col); XAllocColor(dpy, cmap, &col); c3 = col.pixel;

    /* an off-screen pixmap, later blitted with XCopyArea */
    Pixmap pm = XCreatePixmap(dpy, win, 120, 90, (unsigned)DefaultDepth(dpy, scr));
    GC pgc = XCreateGC(dpy, pm, 0, NULL);
    XSetForeground(dpy, pgc, c3);
    XFillRectangle(dpy, pm, pgc, 0, 0, 120, 90);
    XSetForeground(dpy, pgc, 0xffffff);
    XDrawRectangle(dpy, pm, pgc, 2, 2, 116, 86);
    XDrawLine(dpy, pm, pgc, 0, 0, 120, 90);
    XDrawLine(dpy, pm, pgc, 120, 0, 0, 90);

    int quit = 0;
    for (int frame = 0; frame < 3 && !quit; frame++) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == MapNotify)
                printf("got MapNotify for 0x%lx\n", ev.xmap.window);
            if (ev.type == ConfigureNotify)
                printf("got ConfigureNotify %dx%d\n", ev.xconfigure.width, ev.xconfigure.height);
            if (ev.type == KeyPress) quit = 1;
        }

        /* header */
        XSetForeground(dpy, gc, hdr);
        XFillRectangle(dpy, win, gc, 0, 0, W, 46);
        XSetForeground(dpy, gc, txt);
        XDrawString(dpy, win, gc, 16, 30, "xmicro: X11 server, one C file", 30);
        XDrawString(dpy, win, gc, W - 190, 30, "DISPLAY :79", 11);

        /* colour field */
        for (int i = 0; i < 24; i++) {
            XSetForeground(dpy, gc, (unsigned long)((i * 10 + frame * 5) << 16 |
                                                    (200 - i * 6) << 8 | (80 + i * 5)));
            XFillRectangle(dpy, win, gc, 20 + i * 32, 70, 30, 60);
        }

        /* sine wave */
        XSetForeground(dpy, gc, 0x66ff99);
        for (int x = 0; x < 760; x += 2) {
            int y1 = 200 + (int)(60 * sin((x + frame * 8) * 0.025));
            int y2 = 200 + (int)(60 * sin((x + 2 + frame * 8) * 0.025));
            XDrawLine(dpy, win, gc, 20 + x, y1, 22 + x, y2);
        }

        /* pie slices */
        XSetForeground(dpy, gc, c1);
        XFillArc(dpy, win, gc, 40, 290, 180, 180, 0, 360 * 64 / 3);
        XSetForeground(dpy, gc, c2);
        XFillArc(dpy, win, gc, 40, 290, 180, 180, 120 * 64, 120 * 64);
        XSetForeground(dpy, gc, 0xffd54f);
        XFillArc(dpy, win, gc, 40, 290, 180, 180, 240 * 64, 120 * 64);
        XSetForeground(dpy, gc, 0xffffff);
        XDrawArc(dpy, win, gc, 40, 290, 180, 180, 0, 360 * 64);

        /* star polygon */
        {
            XPoint star[10];
            for (int i = 0; i < 10; i++) {
                double a = -M_PI / 2 + i * M_PI / 5;
                double r = (i & 1) ? 35 : 85;
                star[i].x = (short)(620 + r * cos(a));
                star[i].y = (short)(375 + r * sin(a));
            }
            XSetForeground(dpy, gc, 0xffcc00);
            XFillPolygon(dpy, win, gc, star, 10, Complex, CoordModeOrigin);
        }

        /* pixmap blit */
        XCopyArea(dpy, pm, win, gc, 0, 0, 120, 90, 280, 480);

        /* text block */
        XSetForeground(dpy, gc, 0xe0e0e0);
        const char *lines[] = {
            "PolyLine, PolyPoint, PolyArc, FillPoly",
            "PutImage, CopyArea, Pixmap, Colormap",
            "Properties, Atoms, Events, Selection",
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789",
            "abcdefghijklmnopqrstuvwxyz .,;:!?()[]{}"
        };
        for (int i = 0; i < 5; i++)
            XDrawString(dpy, win, gc, 430, 470 + i * 18, lines[i], (int)strlen(lines[i]));

        /* points */
        XSetForeground(dpy, gc, 0x00ffcc);
        for (int i = 0; i < 400; i++) {
            int x = 20 + (i * 37) % 390;
            int y = 462 + (i * 13) % 130;
            XDrawPoint(dpy, win, gc, x, y);
        }

        XFlush(dpy);
        usleep(250000);
    }

    /* keep the window on screen for a moment so it can be photographed */
    XFlush(dpy);
    usleep(1200000);
    printf("demo: done, closing\n");
    XFreeGC(dpy, pgc);
    XFreePixmap(dpy, pm);
    XFreeGC(dpy, gc);
    XCloseDisplay(dpy);
    return 0;
}
