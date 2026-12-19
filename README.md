# xmicro – X11-Server in einer einzigen C-Datei

Ein von Grund auf geschriebener X11-Server: **ein** `xmicro.c`, ca. 3.950 Zeilen,
keine Build-Abhängigkeiten außer libc/libm (libX11 nur optional für den
Nested-Backend). Er spricht das X11-Kernprotokoll so weit, dass echte
Xlib/XCB-Clients (xcheck, xdpyinfo, eigene Demo) laufen und ihr Bild auf dem
Bildschirm erscheinen lassen.

## Bauen

```sh
cc -O2 -Wall -Wextra -o xmicro    xmicro.c -lm                  # headless / framebuffer
cc -O2 -Wall -Wextra -o xmicro_x  xmicro.c -lm -lX11 -DHAVE_XLIB # + Nested-Backend
```

## Starten

```sh
./xmicro :79 -ppm /tmp/screen.ppm     # headless: schreibt laufend einen PPM-Snapshot
./xmicro :79 -fb /dev/fb0             # direkt auf den Linux-Framebuffer
./xmicro_x :79 -nested :99            # gesamter Bildschirm in einem Fenster auf :99
./xmicro :79 -screen 1280x1024 -nolisten tcp
XMICRO_DEBUG=1 ./xmicro :79 ...       # Request-Tracing auf stderr
```

Clients verbinden sich ganz normal: `DISPLAY=:79 ./xclientdemo`.

## Backends

| Backend | Schalter | Beschreibung |
|---|---|---|
| PPM | `-ppm DATEI` | Headless, Snapshot höchstens alle 200 ms + beim Beenden |
| Framebuffer | `-fb PFAD` | fbdev-mmap, 32 bpp, zeilenweise Blit der Damage-Rects |
| Nested | `-nested [DISPLAY]` | Xlib-Fenster auf einem anderen Server; Maus/Tastatur werden per `XLookupKeysym` → eigener Keymap in den Server injiziert |

## Was implementiert ist

**Kernprotokoll:** Setup/Handshake, Auth-akzeptierend, Resource-IDs im
Xorg-Schema (`0x00400000 + i*0x00200000`, Maske `0x001fffff`), Sequence-Nummern
pro Client, Fehler- und Event-Versand (32-Byte-Events), Grab-Freigabe.

Fenster & Struktur: `CreateWindow`, `ChangeWindowAttributes`, `DestroyWindow`,
`MapWindow`/`MapSubwindows`, `UnmapWindow`, `ConfigureWindow`, `CirculateWindow`,
`GetGeometry`, `QueryTree`, `InternAtom`, `GetAtomName`, Properties
(`Change`/`Delete`/`Get`/`ListProperties`, Format 8/16/32), Selection
(`SetSelectionOwner`, `GetSelectionOwner`, `ConvertSelection`, `SelectionClear`/
`SelectionRequest`/`SelectionNotify`), `SendEvent`, Zeiger/Tastatur
(`QueryPointer`, `WarpPointer`, `SetInputFocus`, `GetInputFocus`, `QueryKeymap`,
`GetKeyboardMapping`, `Get/SetModifierMapping`, `GetMotionEvents`),
`TranslateCoordinates`.

Zeichnen: `CreatePixmap`, `FreePixmap`, `CreateGC`, `ChangeGC`, `CopyGC`,
`FreeGC`, `SetClipRectangles`, `ClearArea`, `CopyArea`, `CopyPlane`,
`PolyPoint`, `PolyLine`, `PolySegment`, `PolyRectangle`, `PolyArc`,
`FillPoly`, `PolyFillRectangle`, `PolyFillArc`, `PutImage`, `GetImage`,
`PolyText8/16`, `ImageText8/16` – inklusive aller 16 GX-Funktionen,
Bresenham-Linien (dick via gestempelter Kreise), Even-Odd-Scanline-Füllung,
X11-Arcs (64stel Grad, gegen den Uhrzeigersinn) und einer eingebetteten
8×13-Bitmap-Schrift (95 Zeichen, aus DejaVu Sans Mono gerastert).

Colormap & Fonts: `CreateColormap`, `FreeColormap`, `AllocColor`,
`AllocNamedColor`, `QueryColors`, `LookupColor`,
`ListInstalledColormaps`, `OpenFont`/`CloseFont`, `QueryFont` (echte
`XCharInfo`-Tabelle), `QueryTextExtents`, `ListFonts`,
`ListFontsWithInfo`, `GetFontPath`, `QueryBestSize`, `ListHosts`,
`GetKeyboardControl`, `GetPointerControl`, `GetScreenSaver`,
`ListExtensions`, `QueryExtension`.

**Erweiterungen:** BIG-REQUESTS, MIT-SHM (nur `ShmPutImage`/`ShmQueryVersion`,
Bild kommt als Kopie an), SHAPE (Bounding + Clip-Rechtecke), XC-MISC, XTEST
(`FakeInput` für Maus/Tastatur).

## Was fehlt – und warum Firefox hier nicht startet

Das ist der ehrliche Teil: **Firefox läuft auf diesem Server nicht.** Nicht weil
Bugs drin sind, sondern weil jede moderne Toolkit-Zeichenkette (GTK, Qt,
Skia/WebRender) praktisch ausschließlich über **XRender** zeichnet und dafür
eine Kette von Erweiterungen braucht, die ein Kernprotokoll-Server nicht hat
(`xdpyinfo` listet bei xmicro genau fünf Erweiterungen, Firefox verlangt allein
für den Start RENDER, Composite, XFixes, XKB und XInput2):

- **RENDER** (PictFormat, Picture, Trapezoides, Glyphs, Filter) – ohne das malt
  kein modernes Toolkit ein einziges Pixel; ein Chromium-Testlauf gegen xmicro
  endet nach wenigen hundert Requests ohne Fensterinhalt.
- **Composite/Damage/XFixes** – Redirect, Schattenpuffer, Cursor, Regions.
- **XKB**, **XInput2** – Tastaturbelegung, Geräte, Touch/Scroll.
- **GLX/EGL/DRI**, **Present**, **SYNC** – Hardwarebeschleunigung, vsync.
- **MIT-SHM-Pixmaps**, **XSHM-FD**, **DRI3** – Shared Memory über Pixmaps.

Ein vollständiger Firefox-fähiger Server ist kein Einzeldatei-Projekt: X.Org
Server plus Treiber sind ~1 Mio. Zeilen, Xvfb allein mehrere zehntausend. Der
realistische Weg, Firefox „auf dem Bildschirm" zu haben, sind fertige Server:

```sh
Xvfb :99 -screen 0 1280x800x24 &      # virtueller Bildschirm (im VM-Image vorhanden)
DISPLAY=:99 firefox &
DISPLAY=:99 import -window root shot.png   # Screenshot
```

Alternativ ein echter X.Org-Server auf der Hardware oder **Xwayland** unter
Wayland (`DISPLAY=:0 firefox` läuft dort unverändert).

Was xmicro stattdessen zeigt: das komplette Kernprotokoll-Rendering –
Rechtecke, Linien, Bögen, Polygone, Pixmaps, Bilder, Text, Properties, Events,
Selections – verifiziert mit echten Xlib-Clients.

## Dateien

| Datei | Zweck |
|---|---|
| `xmicro.c` | der Server, single file, amalgamiert |
| `xclientdemo.c` | Demo-Client (820×620): Farbleisten, Sinus, Torten, Stern, Pixmap-Blit, Text, Punkte |
| `xcheck.c` | Konformitätstest: 24 Checks (Atome, Properties, Fonts, GetImage, Events, Warp, Translate, Farben) |
| `font.inc` | generierte 8×13-Schrifttabelle (im Server inlinet) |

## Getestet

```
$ cc -O2 -Wall -Wextra -o xmicro xmicro.c -lm && DISPLAY=:79 ./xcheck
0 check(s) failed          # headless und nested
$ DISPLAY=:79 xdpyinfo | head -3
name of display:    :79
version number:    11.0
vendor string:     xmicro 1.0
```

Nebenbei gefundene und behobene Protokollfallen (dokumentiert im Quelltext):
12-Byte-Setup-Präfix, Event-Sequence-Nummern pro Client, Resource-ID-Maske,
`TEXTITEM`-Padding bei `PolyText8/16`, 60-Byte-Kopf von `QueryFont`/
`ListFontsWithInfo` inkl. `nCharInfos`, Namens-Offset 32 bei
`ListExtensions`, `PutImage`-Offsets 16/18, SHAPE-Rechteckfeld-Layout.

> (Note: Contains AI-generated content from Doubao.)