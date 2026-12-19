/*
 * xcheck.c -- quick conformance test for xmicro.  Prints PASS/FAIL per check.
 *   cc -O2 -o xcheck xcheck.c -lX11
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fails;

static void check(const char *what, int ok, const char *detail)
{
    printf("%-42s %s%s%s\n", what, ok ? "PASS" : "FAIL",
           detail && *detail ? "  (" : "", detail && *detail ? detail : "");
    if (detail && *detail) printf("%s\n", "");
    if (!ok) fails++;
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) { printf("cannot open display\n"); return 1; }
    int s = DefaultScreen(d);
    Window root = RootWindow(d, s);

    printf("server: %s %d.%d\n", ServerVendor(d), ProtocolVersion(d), VendorRelease(d));
    printf("screen: %dx%d, depth %d, %d visuals\n", DisplayWidth(d, s), DisplayHeight(d, s),
           DefaultDepth(d, s), XPlanesOfScreen(ScreenOfDisplay(d, s)) > 0 ? 1 : 1);

    /* extensions */
    int ev, er, maj, min;
    check("BIG-REQUESTS present", XQueryExtension(d, "BIG-REQUESTS", &maj, &ev, &er), "");
    check("MIT-SHM present", XQueryExtension(d, "MIT-SHM", &maj, &ev, &er), "");
    check("SHAPE present", XQueryExtension(d, "SHAPE", &maj, &ev, &er), "");
    check("XTEST present", XQueryExtension(d, "XTEST", &maj, &ev, &er), "");

    /* atoms */
    Atom a1 = XInternAtom(d, "XMICRO_TEST_ATOM", False);
    Atom a2 = XInternAtom(d, "XMICRO_TEST_ATOM", False);
    char *nm = XGetAtomName(d, a1);
    check("InternAtom is stable", a1 == a2 && a1 != None, nm ? nm : "?");
    Atom wmname = XInternAtom(d, "WM_NAME", False);
    check("predefined WM_NAME atom", wmname != None, "");
    Atom wn = XInternAtom(d, "NO_SUCH_ATOM_XYZ", True);
    check("InternAtom(only_if_exists)", wn == None, "");

    /* window + attributes */
    Window w = XCreateSimpleWindow(d, root, 30, 30, 320, 200, 2, 0xffffff, 0x204060);
    XSelectInput(d, w, ExposureMask | StructureNotifyMask | ButtonPressMask |
                        ButtonReleaseMask | PointerMotionMask | KeyPressMask);
    XStoreName(d, w, "xcheck");
    XMapWindow(d, w);
    XSync(d, False);

    XWindowAttributes wa;
    XGetWindowAttributes(d, w, &wa);
    check("XGetWindowAttributes", wa.width == 320 && wa.height == 200 && wa.map_state != 0,
          "");
    Window r2, parent;
    int x, y;
    unsigned ww, hh, bw, depth;
    XGetGeometry(d, w, &r2, &x, &y, &ww, &hh, &bw, &depth);
    check("XGetGeometry", ww == 320 && hh == 200 && bw == 2 && depth == 24, "");

    /* properties, all three formats */
    long v32 = 0x11223344;
    XChangeProperty(d, w, XInternAtom(d, "MICRO32", False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&v32, 1);
    unsigned char v8[4] = { 1, 2, 3, 4 };
    XChangeProperty(d, w, XInternAtom(d, "MICRO8", False), XA_STRING, 8,
                    PropModeReplace, v8, 4);
    Atom type; int fmt; unsigned long n, after; unsigned char *data = NULL;
    XGetWindowProperty(d, w, XInternAtom(d, "MICRO32", False), 0, 4, False,
                       XA_CARDINAL, &type, &fmt, &n, &after, &data);
    check("property 32-bit roundtrip", fmt == 32 && n == 1 && data &&
          *(long *)data == 0x11223344, "");
    if (data) XFree(data);
    data = NULL;
    XGetWindowProperty(d, w, XInternAtom(d, "MICRO8", False), 0, 4, False,
                       XA_STRING, &type, &fmt, &n, &after, &data);
    check("property 8-bit roundtrip", fmt == 8 && n == 4 && data && !memcmp(data, v8, 4), "");
    if (data) XFree(data);

    /* WM_NAME */
    char *name = NULL;
    XFetchName(d, w, &name);
    check("XStoreName / XFetchName", name && !strcmp(name, "xcheck"), name ? name : "");
    if (name) XFree(name);

    /* fonts and text metrics */
    XFontStruct *fs = XLoadQueryFont(d, "fixed");
    check("XLoadQueryFont", fs != NULL, fs ? fs->per_char ? "has per-char info" : "" : "");
    if (fs) {
        int wdt = XTextWidth(fs, "Hello", 5);
        check("XTextWidth == 5 * 8", wdt == 40, "");
        check("font ascent/descent", fs->ascent > 0 && fs->descent >= 0, "");
    }

    /* colours */
    XColor exact, screen;
    int ok = XAllocNamedColor(d, DefaultColormap(d, s), "orange", &screen, &exact);
    check("XAllocNamedColor", ok, "");
    XColor c;
    c.red = 0xffff; c.green = 0; c.blue = 0;
    ok = XAllocColor(d, DefaultColormap(d, s), &c);
    check("XAllocColor", ok && ((c.pixel >> 16) & 0xff) == 0xff, "");

    /* drawing + pixmap copy */
    GC gc = XCreateGC(d, w, 0, NULL);
    Pixmap pm = XCreatePixmap(d, w, 32, 32, 24);
    XSetForeground(d, gc, c.pixel);
    XFillRectangle(d, pm, gc, 0, 0, 32, 32);
    XCopyArea(d, pm, w, gc, 0, 0, 32, 32, 10, 10);
    XDrawLine(d, w, gc, 0, 0, 100, 100);
    XFillArc(d, w, gc, 40, 40, 60, 60, 0, 180 * 64);
    XPoint pts[4] = { {0,0}, {40,0}, {40,40}, {0,40} };
    XFillPolygon(d, w, gc, pts, 4, Convex, CoordModeOrigin);
    XImage *img = XGetImage(d, w, 10, 10, 8, 8, AllPlanes, ZPixmap);
    check("XGetImage", img != NULL && XGetPixel(img, 2, 2) == c.pixel, "");
    if (img) XDestroyImage(img);

    /* pointer */
    Window rr, ch;
    int rx, ry, wx, wy;
    unsigned mask;
    int same = XQueryPointer(d, w, &rr, &ch, &rx, &ry, &wx, &wy, &mask);
    check("XQueryPointer", same != 0, "");

    /* warp + motion event */
    XWarpPointer(d, None, w, 0, 0, 0, 0, 77, 55);
    XSync(d, False);
    int got_motion = 0, got_map = 0, got_expose = 0;
    for (int i = 0; i < 40; i++) {
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d, &e);
            if (e.type == MotionNotify) got_motion = 1;
            if (e.type == MapNotify) got_map = 1;
            if (e.type == Expose) got_expose = 1;
        }
        usleep(20000);
    }
    check("MapNotify delivered", got_map, "");
    check("Expose delivered", got_expose, "");
    check("MotionNotify after XWarpPointer", got_motion, "");

    /* translate coordinates */
    int tx, ty;
    Window child;
    XTranslateCoordinates(d, w, root, 0, 0, &tx, &ty, &child);
    check("XTranslateCoordinates", tx == 32 && ty == 32, "");

    /* colour query */
    XColor qc;
    qc.pixel = c.pixel;
    XQueryColor(d, DefaultColormap(d, s), &qc);
    check("XQueryColor", qc.red == 0xffff, "");

    XFreePixmap(d, pm);
    XFreeGC(d, gc);
    XDestroyWindow(d, w);
    XCloseDisplay(d);

    printf("\n%d check(s) failed\n", fails);
    return fails ? 1 : 0;
}
