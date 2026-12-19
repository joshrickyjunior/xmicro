/* Uncomment to make the X11 demo the default build. */
/* #define X11_TEST */

#ifdef X11_TEST
# define _POSIX_C_SOURCE 200809L
#endif

/*
 * ttf.c - small, dependency-free TrueType renderer
 *
 * C11 + C standard library + libm only.
 * Supports TrueType-outline fonts (.ttf: cmap, head, hhea, hmtx,
 * maxp, loca, glyf; optional classic kern format 0).
 * Does not support CFF/OpenType outlines, hinting, color fonts or variation fonts.
 *
 * Framebuffer format: 32-bit 0xAARRGGBB pixels, normally opaque.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef X11_TEST
# include <X11/Xlib.h>
# include <X11/Xutil.h>
# include <X11/keysym.h>
# include <time.h>
# include <errno.h>
#endif
/* Public API is included here so this file is fully amalgamated. */
struct display {
    uint32_t *pixels;
    int width;
    int height;
    int pitch;
    uint32_t color;
    void *font;
};

int  display_init(struct display *d, uint32_t *pixels,
                  int width, int height, int pitch);
int  ttf_load(struct display *d, const char *filename, int pixel_height);
void printxy(struct display *d, int x, int y, const char *utf8_text);
void setcolor(struct display *d, uint32_t color);
void cls(struct display *d, uint32_t color);
int  text_width(struct display *d, const char *utf8_text);
void display_destroy(struct display *d);

#ifndef TTF_PI
#define TTF_PI 3.14159265358979323846
#endif

/* ---------------------------- TTF internals ---------------------------- */

typedef struct {
    uint32_t off, len;
} Table;

typedef struct {
    float x, y;
} Point;

typedef struct {
    Point *points;
    uint8_t *on_curve;
    uint32_t *ends;         /* absolute point indices, one per contour */
    size_t point_count, point_cap;
    size_t contour_count, contour_cap;
} Outline;

typedef struct {
    float x0, y0, x1, y1;
} Edge;

typedef struct {
    Edge *v;
    size_t count, cap;
} EdgeList;

typedef struct {
    float x;
    int winding;
} Hit;

typedef struct {
    uint8_t *pixels;
    int width, height;
    int left, top;          /* relative to pen x and baseline */
    int advance;
    int ready;
} GlyphCache;

typedef struct {
    unsigned char *data;
    size_t size;

    Table head, maxp, hhea, hmtx, loca, glyf, cmap, kern;
    uint16_t units_per_em;
    uint16_t num_glyphs;
    uint16_t num_hmetrics;
    int16_t ascender, descender, line_gap;
    int16_t loca_format;
    float scale;
    int ascent_px, line_height_px;

    uint32_t cmap4, cmap4_len;
    uint32_t cmap12, cmap12_len;

    GlyphCache *cache;
} TtfFont;

static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int16_t rds16(const unsigned char *p)
{
    return (int16_t)rd16(p);
}

static uint32_t rd32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static int range_ok(const TtfFont *f, uint32_t off, uint32_t len)
{
    return off <= f->size && (size_t)len <= f->size - off;
}

static Table find_table(const TtfFont *f, uint32_t tag)
{
    Table none = {0, 0};
    if (!range_ok(f, 0, 12)) return none;

    uint16_t n = rd16(f->data + 4);
    if (!range_ok(f, 12, (uint32_t)n * 16)) return none;

    for (uint16_t i = 0; i < n; ++i) {
        const unsigned char *r = f->data + 12 + (uint32_t)i * 16;
        if (rd32(r) == tag) {
            Table t = { rd32(r + 8), rd32(r + 12) };
            if (range_ok(f, t.off, t.len)) return t;
            return none;
        }
    }
    return none;
}

static void outline_free(Outline *o)
{
    free(o->points);
    free(o->on_curve);
    free(o->ends);
    memset(o, 0, sizeof(*o));
}

static int reserve_points(Outline *o, size_t needed)
{
    if (needed <= o->point_cap) return 1;
    if (needed > 1000000) return 0;
    size_t cap = o->point_cap ? o->point_cap : 32;
    while (cap < needed) {
        if (cap > 500000) { cap = needed; break; }
        cap *= 2;
    }
    Point *p = (Point *)realloc(o->points, cap * sizeof(*p));
    if (!p) return 0;
    o->points = p;
    uint8_t *on = (uint8_t *)realloc(o->on_curve, cap * sizeof(*on));
    if (!on) return 0;
    o->on_curve = on;
    o->point_cap = cap;
    return 1;
}

static int reserve_ends(Outline *o, size_t needed)
{
    if (needed <= o->contour_cap) return 1;
    if (needed > 100000) return 0;
    size_t cap = o->contour_cap ? o->contour_cap : 8;
    while (cap < needed) cap *= 2;
    uint32_t *p = (uint32_t *)realloc(o->ends, cap * sizeof(*p));
    if (!p) return 0;
    o->ends = p;
    o->contour_cap = cap;
    return 1;
}

static int edge_add(EdgeList *e, Point a, Point b)
{
    if (fabsf(a.x - b.x) < 0.00001f &&
        fabsf(a.y - b.y) < 0.00001f)
        return 1;

    if (e->count == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 64;
        if (cap > 2000000) return 0;
        Edge *p = (Edge *)realloc(e->v, cap * sizeof(*p));
        if (!p) return 0;
        e->v = p;
        e->cap = cap;
    }
    e->v[e->count++] = (Edge){a.x, a.y, b.x, b.y};
    return 1;
}

static Point midpoint(Point a, Point b)
{
    Point p = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
    return p;
}

static int flatten_quad(EdgeList *edges, Point a, Point c, Point b, int depth)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float cross = (c.x - a.x) * dy - (c.y - a.y) * dx;
    float len2 = dx * dx + dy * dy;

    /* About 0.20 pixel maximum deviation from the chord. */
    if (depth >= 10 ||
        (len2 > 0.0001f ? cross * cross <= 0.04f * len2
                        : (c.x-a.x)*(c.x-a.x) + (c.y-a.y)*(c.y-a.y) <= 0.04f))
        return edge_add(edges, a, b);

    Point ac = midpoint(a, c);
    Point cb = midpoint(c, b);
    Point m = midpoint(ac, cb);
    return flatten_quad(edges, a, ac, m, depth + 1) &&
           flatten_quad(edges, m, cb, b, depth + 1);
}

static Point scaled_point(const TtfFont *f, Point p)
{
    Point q = {p.x * f->scale, -p.y * f->scale};
    return q;
}

static int outline_to_edges(const TtfFont *f, const Outline *o, EdgeList *edges)
{
    size_t first = 0;
    for (size_t ci = 0; ci < o->contour_count; ++ci) {
        size_t last = o->ends[ci];
        if (last < first || last >= o->point_count) return 0;

        Point p_first = o->points[first];
        Point p_last  = o->points[last];
        Point start;
        size_t i;

        if (o->on_curve[first]) {
            start = p_first;
            i = first + 1;
        } else if (o->on_curve[last]) {
            start = p_last;
            i = first;
        } else {
            start = midpoint(p_last, p_first);
            i = first;
        }

        Point current = start;
        while (i <= last) {
            Point p = o->points[i];
            if (o->on_curve[i]) {
                if (!edge_add(edges, scaled_point(f, current),
                              scaled_point(f, p))) return 0;
                current = p;
                ++i;
            } else {
                if (i == last) {
                    if (!flatten_quad(edges,
                            scaled_point(f, current),
                            scaled_point(f, p),
                            scaled_point(f, start), 0)) return 0;
                    current = start;
                    ++i;
                } else {
                    Point next = o->points[i + 1];
                    if (o->on_curve[i + 1]) {
                        if (!flatten_quad(edges,
                                scaled_point(f, current),
                                scaled_point(f, p),
                                scaled_point(f, next), 0)) return 0;
                        current = next;
                        i += 2;
                    } else {
                        Point implied = midpoint(p, next);
                        if (!flatten_quad(edges,
                                scaled_point(f, current),
                                scaled_point(f, p),
                                scaled_point(f, implied), 0)) return 0;
                        current = implied;
                        ++i;
                    }
                }
            }
        }

        if (fabsf(current.x - start.x) > 0.00001f ||
            fabsf(current.y - start.y) > 0.00001f) {
            if (!edge_add(edges, scaled_point(f, current),
                          scaled_point(f, start))) return 0;
        }
        first = last + 1;
    }
    return 1;
}

/* --------------------------- glyf / loca ------------------------------- */

static int glyph_range(const TtfFont *f, uint16_t glyph,
                       uint32_t *start, uint32_t *end)
{
    if (glyph >= f->num_glyphs || !f->loca.len || !f->glyf.len)
        return 0;

    uint32_t a, b;
    if (f->loca_format == 0) {
        uint32_t pos = f->loca.off + (uint32_t)glyph * 2;
        if (!range_ok(f, pos, 4)) return 0;
        a = (uint32_t)rd16(f->data + pos) * 2;
        b = (uint32_t)rd16(f->data + pos + 2) * 2;
    } else {
        uint32_t pos = f->loca.off + (uint32_t)glyph * 4;
        if (!range_ok(f, pos, 8)) return 0;
        a = rd32(f->data + pos);
        b = rd32(f->data + pos + 4);
    }
    if (a > b || b > f->glyf.len) return 0;
    *start = f->glyf.off + a;
    *end = f->glyf.off + b;
    return range_ok(f, *start, b - a);
}

static int load_outline(TtfFont *f, uint16_t glyph, Outline *out, int depth)
{
    if (depth > 16) return 0;

    uint32_t begin, end;
    if (!glyph_range(f, glyph, &begin, &end)) return 0;
    if (begin == end) return 1; /* empty glyph */
    if (end - begin < 10) return 0;

    const unsigned char *g = f->data + begin;
    int16_t contours = rds16(g);
    size_t pos = 10;

    if (contours >= 0) {
        if (contours > 4096 || !range_ok(f, begin, (uint32_t)(10 + contours * 2 + 2)))
            return 0;

        uint16_t *ends = NULL;
        if (contours) {
            ends = (uint16_t *)malloc((size_t)contours * sizeof(*ends));
            if (!ends) return 0;
            for (int i = 0; i < contours; ++i) {
                if (begin + pos + 2 > end) { free(ends); return 0; }
                ends[i] = rd16(f->data + begin + pos);
                pos += 2;
                if (i && ends[i] <= ends[i-1]) { free(ends); return 0; }
            }
        }

        if (begin + pos + 2 > end) { free(ends); return 0; }
        uint16_t instruction_len = rd16(f->data + begin + pos);
        pos += 2;
        if (begin + pos + instruction_len > end) { free(ends); return 0; }
        pos += instruction_len;

        size_t npoints = contours ? (size_t)ends[contours - 1] + 1 : 0;
        if (npoints > 100000 || !reserve_points(out, out->point_count + npoints) ||
            !reserve_ends(out, out->contour_count + (size_t)contours)) {
            free(ends); return 0;
        }

        uint8_t *flags = npoints ? (uint8_t *)malloc(npoints) : NULL;
        if (npoints && !flags) { free(ends); return 0; }

        size_t fp = 0;
        while (fp < npoints) {
            if (begin + pos >= end) { free(flags); free(ends); return 0; }
            uint8_t flag = f->data[begin + pos++];
            flags[fp++] = flag;
            if (flag & 0x08) {
                if (begin + pos >= end) { free(flags); free(ends); return 0; }
                uint8_t repeat = f->data[begin + pos++];
                if (fp + repeat > npoints) { free(flags); free(ends); return 0; }
                while (repeat--) flags[fp++] = flag;
            }
        }

        size_t base = out->point_count;
        int32_t coord = 0;
        for (size_t i = 0; i < npoints; ++i) {
            int32_t delta;
            uint8_t flag = flags[i];
            if (flag & 0x02) {
                if (begin + pos >= end) { free(flags); free(ends); return 0; }
                delta = f->data[begin + pos++];
                if (!(flag & 0x10)) delta = -delta;
            } else if (flag & 0x10) {
                delta = 0;
            } else {
                if (begin + pos + 2 > end) { free(flags); free(ends); return 0; }
                delta = rds16(f->data + begin + pos);
                pos += 2;
            }
            coord += delta;
            out->points[base + i].x = (float)coord;
            out->on_curve[base + i] = (uint8_t)(flag & 1);
        }

        coord = 0;
        for (size_t i = 0; i < npoints; ++i) {
            int32_t delta;
            uint8_t flag = flags[i];
            if (flag & 0x04) {
                if (begin + pos >= end) { free(flags); free(ends); return 0; }
                delta = f->data[begin + pos++];
                if (!(flag & 0x20)) delta = -delta;
            } else if (flag & 0x20) {
                delta = 0;
            } else {
                if (begin + pos + 2 > end) { free(flags); free(ends); return 0; }
                delta = rds16(f->data + begin + pos);
                pos += 2;
            }
            coord += delta;
            out->points[base + i].y = (float)coord;
        }

        for (int i = 0; i < contours; ++i)
            out->ends[out->contour_count++] = (uint32_t)(base + ends[i]);
        out->point_count += npoints;
        free(flags);
        free(ends);
        return 1;
    }

    /* Composite glyph. Components are recursively expanded into one outline. */
    {
        uint16_t flags = 0;
        do {
            if (begin + pos + 4 > end) return 0;
            flags = rd16(f->data + begin + pos);
            uint16_t component_glyph = rd16(f->data + begin + pos + 2);
            pos += 4;

            int arg1, arg2;
            if (flags & 0x0001) { /* ARG_1_AND_2_ARE_WORDS */
                if (begin + pos + 4 > end) return 0;
                if (flags & 0x0002) {
                    arg1 = rds16(f->data + begin + pos);
                    arg2 = rds16(f->data + begin + pos + 2);
                } else {
                    arg1 = rd16(f->data + begin + pos);
                    arg2 = rd16(f->data + begin + pos + 2);
                }
                pos += 4;
            } else {
                if (begin + pos + 2 > end) return 0;
                if (flags & 0x0002) {
                    arg1 = (int8_t)f->data[begin + pos];
                    arg2 = (int8_t)f->data[begin + pos + 1];
                } else {
                    arg1 = f->data[begin + pos];
                    arg2 = f->data[begin + pos + 1];
                }
                pos += 2;
            }

            float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f;
            if (flags & 0x0008) {
                if (begin + pos + 2 > end) return 0;
                a = d = (float)rds16(f->data + begin + pos) / 16384.0f;
                pos += 2;
            } else if (flags & 0x0040) {
                if (begin + pos + 4 > end) return 0;
                a = (float)rds16(f->data + begin + pos) / 16384.0f;
                d = (float)rds16(f->data + begin + pos + 2) / 16384.0f;
                pos += 4;
            } else if (flags & 0x0080) {
                if (begin + pos + 8 > end) return 0;
                a = (float)rds16(f->data + begin + pos) / 16384.0f;
                b = (float)rds16(f->data + begin + pos + 2) / 16384.0f;
                c = (float)rds16(f->data + begin + pos + 4) / 16384.0f;
                d = (float)rds16(f->data + begin + pos + 6) / 16384.0f;
                pos += 8;
            }

            Outline part = {0};
            if (!load_outline(f, component_glyph, &part, depth + 1)) {
                outline_free(&part);
                return 0;
            }

            size_t base = out->point_count;
            if (!reserve_points(out, base + part.point_count) ||
                !reserve_ends(out, out->contour_count + part.contour_count)) {
                outline_free(&part);
                return 0;
            }

            for (size_t i = 0; i < part.point_count; ++i) {
                float x = part.points[i].x;
                float y = part.points[i].y;
                out->points[base + i].x = a * x + c * y;
                out->points[base + i].y = b * x + d * y;
                out->on_curve[base + i] = part.on_curve[i];
            }

            float tx = 0.0f, ty = 0.0f;
            if (flags & 0x0002) { /* arguments are XY offsets */
                tx = (float)arg1;
                ty = (float)arg2;
                if (flags & 0x0800) { /* SCALED_COMPONENT_OFFSET */
                    float ox = tx;
                    float oy = ty;
                    tx = a * ox + c * oy;
                    ty = b * ox + d * oy;
                }
                if (flags & 0x0004) { /* ROUND_XY_TO_GRID */
                    tx = roundf(tx);
                    ty = roundf(ty);
                }
            } else {
                /* Point-to-point attachment. */
                if ((size_t)arg1 >= base || (size_t)arg2 >= part.point_count) {
                    outline_free(&part);
                    return 0;
                }
                tx = out->points[arg1].x - out->points[base + (size_t)arg2].x;
                ty = out->points[arg1].y - out->points[base + (size_t)arg2].y;
            }

            for (size_t i = 0; i < part.point_count; ++i) {
                out->points[base + i].x += tx;
                out->points[base + i].y += ty;
            }
            for (size_t i = 0; i < part.contour_count; ++i)
                out->ends[out->contour_count++] = (uint32_t)(base + part.ends[i]);
            out->point_count += part.point_count;
            outline_free(&part);

        } while (flags & 0x0020); /* MORE_COMPONENTS */

        if (flags & 0x0100) { /* WE_HAVE_INSTRUCTIONS */
            if (begin + pos + 2 > end) return 0;
            uint16_t n = rd16(f->data + begin + pos);
            pos += 2;
            if (begin + pos + n > end) return 0;
        }
    }
    return 1;
}

/* ------------------------------ cmap ----------------------------------- */

static int setup_cmap(TtfFont *f)
{
    if (!f->cmap.len || f->cmap.len < 4) return 0;
    const unsigned char *p = f->data + f->cmap.off;
    uint16_t n = rd16(p + 2);
    if (4u + (uint32_t)n * 8u > f->cmap.len) return 0;

    /* First suitable Unicode format 12, then keep format 4 as fallback. */
    for (uint16_t i = 0; i < n; ++i) {
        const unsigned char *r = p + 4 + (uint32_t)i * 8;
        uint16_t platform = rd16(r);
        uint16_t encoding = rd16(r + 2);
        uint32_t rel = rd32(r + 4);
        if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10)))
            continue;
        if (rel > f->cmap.len - 2) continue;

        uint32_t sub = f->cmap.off + rel;
        uint16_t format = rd16(f->data + sub);
        if (format == 12 && !f->cmap12 && range_ok(f, sub, 16)) {
            uint32_t len = rd32(f->data + sub + 4);
            if (len >= 16 && range_ok(f, sub, len)) {
                uint32_t groups = rd32(f->data + sub + 12);
                if (groups <= (len - 16) / 12) {
                    f->cmap12 = sub;
                    f->cmap12_len = len;
                }
            }
        } else if (format == 4 && !f->cmap4 && range_ok(f, sub, 8)) {
            uint16_t len = rd16(f->data + sub + 2);
            if (len >= 16 && range_ok(f, sub, len)) {
                uint16_t seg_count_x2 = rd16(f->data + sub + 6);
                uint32_t seg_count = seg_count_x2 / 2;
                /* endCode, reservedPad, startCode, idDelta, idRangeOffset */
                if (seg_count && 16u + seg_count * 8u <= len) {
                    f->cmap4 = sub;
                    f->cmap4_len = len;
                }
            }
        }
    }
    return f->cmap12 || f->cmap4;
}

static uint16_t cmap_lookup(const TtfFont *f, uint32_t cp)
{
    if (f->cmap12 && cp <= 0x10FFFF) {
        const unsigned char *p = f->data + f->cmap12;
        uint32_t n = rd32(p + 12);
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            const unsigned char *g = p + 16 + mid * 12;
            uint32_t first = rd32(g);
            uint32_t last = rd32(g + 4);
            if (cp < first) hi = mid;
            else if (cp > last) lo = mid + 1;
            else {
                uint32_t id = rd32(g + 8) + (cp - first);
                return id < f->num_glyphs ? (uint16_t)id : 0;
            }
        }
    }

    if (f->cmap4 && cp <= 0xFFFF) {
        const unsigned char *p = f->data + f->cmap4;
        uint16_t seg_count = rd16(p + 6) / 2;
        if (!seg_count) return 0;
        uint32_t end_pos = f->cmap4 + 14;
        uint32_t start_pos = end_pos + (uint32_t)seg_count * 2 + 2;
        uint32_t delta_pos = start_pos + (uint32_t)seg_count * 2;
        uint32_t range_pos = delta_pos + (uint32_t)seg_count * 2;
        for (uint16_t i = 0; i < seg_count; ++i) {
            uint16_t end = rd16(f->data + end_pos + (uint32_t)i * 2);
            if (cp > end) continue;
            uint16_t start = rd16(f->data + start_pos + (uint32_t)i * 2);
            if (cp < start) return 0;
            int16_t delta = rds16(f->data + delta_pos + (uint32_t)i * 2);
            uint16_t ro = rd16(f->data + range_pos + (uint32_t)i * 2);
            uint16_t id;
            if (!ro) {
                id = (uint16_t)(cp + delta);
            } else {
                uint32_t word = range_pos + (uint32_t)i * 2;
                uint32_t at = word + ro + 2u * (cp - start);
                if (at + 2 > f->cmap4 + f->cmap4_len) return 0;
                id = rd16(f->data + at);
                if (id) id = (uint16_t)(id + delta);
            }
            return id < f->num_glyphs ? id : 0;
        }
    }
    return 0;
}

/* ------------------------- metrics and kerning ------------------------- */

static int glyph_advance(const TtfFont *f, uint16_t glyph)
{
    if (glyph >= f->num_glyphs || !f->num_hmetrics) return 0;
    uint32_t pos;
    if (glyph < f->num_hmetrics) {
        pos = f->hmtx.off + (uint32_t)glyph * 4;
    } else {
        pos = f->hmtx.off + (uint32_t)(f->num_hmetrics - 1) * 4;
    }
    if (!range_ok(f, pos, 2)) return 0;
    return (int)floorf((float)rd16(f->data + pos) * f->scale + 0.5f);
}

static int kern_value(const TtfFont *f, uint16_t left, uint16_t right)
{
    if (!f->kern.len || f->kern.len < 4) return 0;
    const unsigned char *base = f->data + f->kern.off;
    uint16_t tables = rd16(base + 2);
    uint32_t pos = 4;

    for (uint16_t t = 0; t < tables; ++t) {
        if (pos + 6 > f->kern.len) break;
        const unsigned char *s = base + pos;
        uint16_t length = rd16(s + 2);
        uint16_t coverage = rd16(s + 4);
        if (length < 6 || pos + length > f->kern.len) break;

        if ((coverage >> 8) == 0 && (coverage & 1) && length >= 14) {
            uint16_t pairs = rd16(s + 6);
            uint32_t pair_pos = pos + 14;
            if (pair_pos + (uint32_t)pairs * 6 <= pos + length) {
                uint32_t key = ((uint32_t)left << 16) | right;
                uint32_t lo = 0, hi = pairs;
                while (lo < hi) {
                    uint32_t mid = lo + (hi - lo) / 2;
                    const unsigned char *r = base + pair_pos + mid * 6;
                    uint32_t k = ((uint32_t)rd16(r) << 16) | rd16(r + 2);
                    if (key < k) hi = mid;
                    else if (key > k) lo = mid + 1;
                    else return (int)floorf((float)rds16(r + 4) * f->scale + 0.5f);
                }
            }
        }
        pos += length;
    }
    return 0;
}

/* -------------------------- glyph rasterizer --------------------------- */

static int hit_compare(const void *a, const void *b)
{
    float x = ((const Hit *)a)->x;
    float y = ((const Hit *)b)->x;
    return (x > y) - (x < y);
}

static void fill_span(uint8_t *coverage, int width, float x0, float x1)
{
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    int first = (int)ceilf(x0 * 4.0f - 0.5f);
    int last  = (int)ceilf(x1 * 4.0f - 0.5f); /* exclusive */
    if (first < 0) first = 0;
    if (last > width * 4) last = width * 4;
    for (int k = first; k < last; ++k)
        ++coverage[k / 4];
}

static int rasterize_edges(const EdgeList *edges,
                           uint8_t **out_pixels,
                           int *out_w, int *out_h,
                           int *out_left, int *out_top)
{
    *out_pixels = NULL;
    *out_w = *out_h = *out_left = *out_top = 0;
    if (!edges->count) return 1;

    float minx = edges->v[0].x0, maxx = minx;
    float miny = edges->v[0].y0, maxy = miny;
    for (size_t i = 0; i < edges->count; ++i) {
        const Edge *e = &edges->v[i];
        if (e->x0 < minx) minx = e->x0;
        if (e->x1 < minx) minx = e->x1;
        if (e->x0 > maxx) maxx = e->x0;
        if (e->x1 > maxx) maxx = e->x1;
        if (e->y0 < miny) miny = e->y0;
        if (e->y1 < miny) miny = e->y1;
        if (e->y0 > maxy) maxy = e->y0;
        if (e->y1 > maxy) maxy = e->y1;
    }

    int left = (int)floorf(minx);
    int top = (int)floorf(miny);
    int right = (int)ceilf(maxx);
    int bottom = (int)ceilf(maxy);
    int width = right - left;
    int height = bottom - top;
    if (width <= 0 || height <= 0) return 1;
    if (width > 2048 || height > 2048 ||
        (size_t)width > SIZE_MAX / (size_t)height)
        return 0;

    uint8_t *bitmap = (uint8_t *)calloc((size_t)width * height, 1);
    uint8_t *coverage = (uint8_t *)malloc((size_t)width);
    Hit *hits = (Hit *)malloc(edges->count * sizeof(*hits));
    if (!bitmap || !coverage || !hits) {
        free(bitmap); free(coverage); free(hits);
        return 0;
    }

    for (int y = 0; y < height; ++y) {
        memset(coverage, 0, (size_t)width);

        for (int sy = 0; sy < 4; ++sy) {
            float scan_y = (float)(top + y) + ((float)sy + 0.5f) * 0.25f;
            size_t n = 0;

            for (size_t i = 0; i < edges->count; ++i) {
                const Edge *e = &edges->v[i];
                int up = (e->y0 <= scan_y && e->y1 > scan_y);
                int down = (e->y1 <= scan_y && e->y0 > scan_y);
                if (!up && !down) continue;
                float x = e->x0 + (scan_y - e->y0) *
                          (e->x1 - e->x0) / (e->y1 - e->y0);
                hits[n++] = (Hit){x - (float)left, up ? 1 : -1};
            }

            qsort(hits, n, sizeof(*hits), hit_compare);
            int winding = 0;
            float previous_x = 0.0f;
            size_t i = 0;
            while (i < n) {
                float x = hits[i].x;
                if (winding != 0)
                    fill_span(coverage, width, previous_x, x);
                int delta = 0;
                do { delta += hits[i++].winding; }
                while (i < n && fabsf(hits[i].x - x) < 0.0001f);
                winding += delta;
                previous_x = x;
            }
        }

        for (int x = 0; x < width; ++x)
            bitmap[(size_t)y * width + x] =
                (uint8_t)(((unsigned int)coverage[x] * 255u + 8u) / 16u);
    }

    free(coverage);
    free(hits);
    *out_pixels = bitmap;
    *out_w = width;
    *out_h = height;
    *out_left = left;
    *out_top = top;
    return 1;
}

static GlyphCache *get_glyph(TtfFont *f, uint16_t glyph)
{
    if (glyph >= f->num_glyphs) glyph = 0;
    GlyphCache *cache = &f->cache[glyph];
    if (cache->ready) return cache;

    cache->advance = glyph_advance(f, glyph);

    Outline outline = {0};
    EdgeList edges = {0};
    int ok = load_outline(f, glyph, &outline, 0) &&
             outline_to_edges(f, &outline, &edges) &&
             rasterize_edges(&edges, &cache->pixels,
                             &cache->width, &cache->height,
                             &cache->left, &cache->top);

    outline_free(&outline);
    free(edges.v);
    if (!ok) {
        free(cache->pixels);
        memset(cache, 0, sizeof(*cache));
        return NULL;
    }
    cache->ready = 1;
    return cache;
}

/* --------------------------- UTF-8 decoder ----------------------------- */

static const unsigned char *utf8_next(const unsigned char *s, uint32_t *cp)
{
    unsigned char a = s[0];
    if (a < 0x80) { *cp = a; return s + 1; }

    if (a >= 0xC2 && a <= 0xDF && s[1] && (s[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(a & 0x1F) << 6) | (s[1] & 0x3F);
        return s + 2;
    }
    if (a >= 0xE0 && a <= 0xEF && s[1] && s[2] &&
        (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t v = ((uint32_t)(a & 0x0F) << 12) |
                     ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) {
            *cp = v; return s + 3;
        }
    }
    if (a >= 0xF0 && a <= 0xF4 && s[1] && s[2] && s[3] &&
        (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
        (s[3] & 0xC0) == 0x80) {
        uint32_t v = ((uint32_t)(a & 7) << 18) |
                     ((uint32_t)(s[1] & 0x3F) << 12) |
                     ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        if (v >= 0x10000 && v <= 0x10FFFF) {
            *cp = v; return s + 4;
        }
    }
    *cp = '?';
    return s + 1;
}

/* ---------------------------- public API ------------------------------- */

static void font_free(TtfFont *f)
{
    if (!f) return;
    if (f->cache) {
        for (uint16_t i = 0; i < f->num_glyphs; ++i)
            free(f->cache[i].pixels);
    }
    free(f->cache);
    free(f->data);
    free(f);
}

int display_init(struct display *d, uint32_t *pixels,
                 int width, int height, int pitch)
{
    if (!d || !pixels || width <= 0 || height <= 0 ||
        width > INT32_MAX / 4 || pitch < width * 4)
        return -1;

    memset(d, 0, sizeof(*d));
    d->pixels = pixels;
    d->width = width;
    d->height = height;
    d->pitch = pitch;
    d->color = 0xFFFFFFFFu;
    return 0;
}

int ttf_load(struct display *d, const char *filename, int pixel_height)
{
    if (!d || !filename || pixel_height <= 0 || pixel_height > 512)
        return -1;

    FILE *fp = fopen(filename, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    long file_size = ftell(fp);
    if (file_size < 12 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp); return -1;
    }

    TtfFont *f = (TtfFont *)calloc(1, sizeof(*f));
    if (!f) { fclose(fp); return -1; }
    f->size = (size_t)file_size;
    f->data = (unsigned char *)malloc(f->size);
    if (!f->data || fread(f->data, 1, f->size, fp) != f->size) {
        fclose(fp); font_free(f); return -1;
    }
    fclose(fp);

    /* TrueType scaler type 0x00010000 or legacy 'true'. */
    uint32_t scaler = rd32(f->data);
    if (scaler != 0x00010000u && scaler != 0x74727565u) {
        font_free(f); return -1;
    }

    f->head = find_table(f, 0x68656164u); /* head */
    f->maxp = find_table(f, 0x6D617870u); /* maxp */
    f->hhea = find_table(f, 0x68686561u); /* hhea */
    f->hmtx = find_table(f, 0x686D7478u); /* hmtx */
    f->loca = find_table(f, 0x6C6F6361u); /* loca */
    f->glyf = find_table(f, 0x676C7966u); /* glyf */
    f->cmap = find_table(f, 0x636D6170u); /* cmap */
    f->kern = find_table(f, 0x6B65726Eu); /* kern, optional */

    if (f->head.len < 54 || f->maxp.len < 6 || f->hhea.len < 36 ||
        !f->hmtx.len || !f->loca.len || !f->glyf.len || !f->cmap.len) {
        font_free(f); return -1;
    }

    f->units_per_em = rd16(f->data + f->head.off + 18);
    f->loca_format = rds16(f->data + f->head.off + 50);
    f->num_glyphs = rd16(f->data + f->maxp.off + 4);
    f->ascender = rds16(f->data + f->hhea.off + 4);
    f->descender = rds16(f->data + f->hhea.off + 6);
    f->line_gap = rds16(f->data + f->hhea.off + 8);
    f->num_hmetrics = rd16(f->data + f->hhea.off + 34);

    if (!f->units_per_em || !f->num_glyphs || !f->num_hmetrics ||
        f->num_hmetrics > f->num_glyphs ||
        (f->loca_format != 0 && f->loca_format != 1) ||
        f->loca.len < (uint32_t)(f->num_glyphs + 1) *
                      (f->loca_format ? 4u : 2u) ||
        f->hmtx.len < (uint32_t)f->num_hmetrics * 4u) {
        font_free(f); return -1;
    }

    f->scale = (float)pixel_height / (float)f->units_per_em;
    f->ascent_px = (int)ceilf((float)f->ascender * f->scale);
    f->line_height_px = (int)ceilf(
        ((float)f->ascender - (float)f->descender + (float)f->line_gap) * f->scale);
    if (f->line_height_px <= 0) f->line_height_px = pixel_height;

    if (!setup_cmap(f)) { font_free(f); return -1; }

    f->cache = (GlyphCache *)calloc(f->num_glyphs, sizeof(*f->cache));
    if (!f->cache) { font_free(f); return -1; }

    TtfFont *old = (TtfFont *)d->font;
    d->font = f;
    font_free(old);
    return 0;
}

void setcolor(struct display *d, uint32_t color)
{
    if (d) d->color = color;
}

void cls(struct display *d, uint32_t color)
{
    if (!d || !d->pixels) return;
    for (int y = 0; y < d->height; ++y) {
        uint32_t *row = (uint32_t *)((unsigned char *)d->pixels +
                                     (size_t)y * (size_t)d->pitch);
        for (int x = 0; x < d->width; ++x) row[x] = color;
    }
}

static void blend_pixel(struct display *d, int x, int y, uint8_t coverage)
{
    if (!coverage || x < 0 || y < 0 || x >= d->width || y >= d->height)
        return;

    uint32_t *dst = (uint32_t *)((unsigned char *)d->pixels +
                       (size_t)y * (size_t)d->pitch) + x;
    uint32_t src = d->color;
    unsigned int sa = ((src >> 24) & 255u) * coverage / 255u;
    unsigned int inv = 255u - sa;
    unsigned int dr = (*dst >> 16) & 255u;
    unsigned int dg = (*dst >> 8) & 255u;
    unsigned int db = *dst & 255u;
    unsigned int sr = (src >> 16) & 255u;
    unsigned int sg = (src >> 8) & 255u;
    unsigned int sb = src & 255u;
    unsigned int r = (sr * sa + dr * inv + 127u) / 255u;
    unsigned int g = (sg * sa + dg * inv + 127u) / 255u;
    unsigned int b = (sb * sa + db * inv + 127u) / 255u;
    *dst = 0xFF000000u | (r << 16) | (g << 8) | b;
}

void printxy(struct display *d, int x, int y, const char *text)
{
    if (!d || !d->font || !d->pixels || !text) return;
    TtfFont *f = (TtfFont *)d->font;
    int pen_x = x;
    int baseline = y + f->ascent_px;
    uint16_t previous = 0;

    const unsigned char *s = (const unsigned char *)text;
    while (*s) {
        uint32_t cp;
        s = utf8_next(s, &cp);

        if (cp == '\r') continue;
        if (cp == '\n') {
            pen_x = x;
            baseline += f->line_height_px;
            previous = 0;
            continue;
        }
        if (cp == '\t') {
            uint16_t space = cmap_lookup(f, ' ');
            GlyphCache *sp = get_glyph(f, space);
            pen_x += sp ? sp->advance * 4 : 16;
            previous = 0;
            continue;
        }

        uint16_t glyph = cmap_lookup(f, cp);
        if (!glyph && cp != 0) glyph = cmap_lookup(f, '?');
        GlyphCache *g = get_glyph(f, glyph);
        if (!g) continue;

        if (previous && glyph)
            pen_x += kern_value(f, previous, glyph);

        for (int gy = 0; gy < g->height; ++gy) {
            int dst_y = baseline + g->top + gy;
            if (dst_y < 0 || dst_y >= d->height) continue;
            const uint8_t *row = g->pixels + (size_t)gy * g->width;
            for (int gx = 0; gx < g->width; ++gx) {
                int dst_x = pen_x + g->left + gx;
                if (dst_x >= 0 && dst_x < d->width)
                    blend_pixel(d, dst_x, dst_y, row[gx]);
            }
        }

        pen_x += g->advance;
        previous = glyph;
    }
}

void display_destroy(struct display *d)
{
    if (!d) return;
    font_free((TtfFont *)d->font);
    d->font = NULL;
}

/* Optional convenience: return the width of a UTF-8 string in pixels. */
int text_width(struct display *d, const char *text)
{
    if (!d || !d->font || !text) return 0;
    TtfFont *f = (TtfFont *)d->font;
    int width = 0, line_width = 0;
    uint16_t previous = 0;
    const unsigned char *s = (const unsigned char *)text;
    while (*s) {
        uint32_t cp;
        s = utf8_next(s, &cp);
        if (cp == '\n') {
            if (line_width > width) width = line_width;
            line_width = 0;
            previous = 0;
            continue;
        }
        uint16_t glyph = cmap_lookup(f, cp);
        if (!glyph && cp != 0) glyph = cmap_lookup(f, '?');
        GlyphCache *g = get_glyph(f, glyph);
        if (!g) continue;
        if (previous && glyph) line_width += kern_value(f, previous, glyph);
        line_width += g->advance;
        previous = glyph;
    }
    return line_width > width ? line_width : width;
}


#ifndef X11_TEST

/* ----------------------------- BMP output ------------------------------ */

static void write_u16le(FILE *fp, uint16_t value)
{
    fputc((int)(value & 0xFFu), fp);
    fputc((int)((value >> 8) & 0xFFu), fp);
}

static void write_u32le(FILE *fp, uint32_t value)
{
    write_u16le(fp, (uint16_t)(value & 0xFFFFu));
    write_u16le(fp, (uint16_t)(value >> 16));
}

/* Write an opaque 0xAARRGGBB framebuffer as an uncompressed 24-bit BMP. */
static int save_bmp24(const char *filename, const struct display *d)
{
    if (!filename || !d || !d->pixels || d->width <= 0 || d->height <= 0)
        return 0;

    const uint32_t row_bytes = (uint32_t)d->width * 3u;
    const uint32_t stride = (row_bytes + 3u) & ~3u;
    const uint64_t image_bytes_64 = (uint64_t)stride * (uint32_t)d->height;
    const uint64_t file_bytes_64 = 54u + image_bytes_64;

    if (image_bytes_64 > UINT32_MAX || file_bytes_64 > UINT32_MAX)
        return 0;

    FILE *fp = fopen(filename, "wb");
    if (!fp) return 0;

    /* BITMAPFILEHEADER (14 bytes) + BITMAPINFOHEADER (40 bytes). */
    fputc('B', fp);
    fputc('M', fp);
    write_u32le(fp, (uint32_t)file_bytes_64);
    write_u16le(fp, 0);
    write_u16le(fp, 0);
    write_u32le(fp, 54);

    write_u32le(fp, 40);
    write_u32le(fp, (uint32_t)d->width);
    write_u32le(fp, (uint32_t)d->height);
    write_u16le(fp, 1);
    write_u16le(fp, 24);
    write_u32le(fp, 0); /* BI_RGB */
    write_u32le(fp, (uint32_t)image_bytes_64);
    write_u32le(fp, 3780); /* 96 DPI */
    write_u32le(fp, 3780);
    write_u32le(fp, 0);
    write_u32le(fp, 0);

    unsigned char *row = (unsigned char *)calloc(stride, 1);
    if (!row) {
        fclose(fp);
        return 0;
    }

    int ok = 1;
    for (int y = d->height - 1; y >= 0; --y) {
        const uint32_t *src = (const uint32_t *)
            ((const unsigned char *)d->pixels + (size_t)y * (size_t)d->pitch);

        for (int x = 0; x < d->width; ++x) {
            uint32_t pixel = src[x];
            row[(size_t)x * 3u + 0u] = (unsigned char)(pixel & 0xFFu);         /* B */
            row[(size_t)x * 3u + 1u] = (unsigned char)((pixel >> 8) & 0xFFu);  /* G */
            row[(size_t)x * 3u + 2u] = (unsigned char)((pixel >> 16) & 0xFFu); /* R */
        }

        if (fwrite(row, 1, stride, fp) != stride) {
            ok = 0;
            break;
        }
    }

    free(row);
    if (fclose(fp) != 0) ok = 0;
    return ok;
}

/* ------------------------------- Demo ---------------------------------- */

int main(int argc, char **argv)
{
    static const char *const sentences[] = {
        "Pack my box with five dozen liquor jugs.",
        "Sphinx of black quartz, judge my vow.",
        "How vexingly quick daft zebras jump!",
        "Jived fox nymph grabs quick waltz.",
        "Bright vixens jump; dozy fowl quack.",
        "The quick brown fox jumps over the lazy dog."
    };
    static const char alphabet_and_digits[] =
        " | 0123456789 | ABCDEFGHIJKLMNOPQRSTUVWXYZ";

    const char *font_path = (argc > 1)
        ? argv[1]
        : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    const char *bmp_path = (argc > 2) ? argv[2] : "ttf.bmp";

    enum { FONT_HEIGHT_PX = 19, LEFT_MARGIN = 24, TOP_MARGIN = 18,
           LINE_GAP = 12, BOTTOM_MARGIN = 20 };
    const int line_count = (int)(sizeof(sentences) / sizeof(sentences[0]));

    struct display d;
    memset(&d, 0, sizeof(d));

    /* 14 typographic points at 96 DPI = 18.67 px; use 19 px. */
    /* A temporary 1x1 framebuffer is sufficient while loading/measuring. */
    uint32_t dummy_pixel = 0xFFFFFFFFu;
    if (display_init(&d, &dummy_pixel, 1, 1, 4) != 0) {
        fprintf(stderr, "error: display initialization failed\\n");
        return EXIT_FAILURE;
    }

    if (ttf_load(&d, font_path, FONT_HEIGHT_PX) != 0) {
        fprintf(stderr, "error: cannot load TrueType font: %s\\n", font_path);
        display_destroy(&d);
        return EXIT_FAILURE;
    }

    int max_width = 0;
    for (int i = 0; i < line_count; ++i) {
        size_t a = strlen(sentences[i]);
        size_t b = strlen(alphabet_and_digits);
        if (a + b + 1u > 4096u) {
            fprintf(stderr, "error: test sentence is too long\\n");
            display_destroy(&d);
            return EXIT_FAILURE;
        }

        char line[4096];
        memcpy(line, sentences[i], a);
        memcpy(line + a, alphabet_and_digits, b + 1u);

        int width = text_width(&d, line);
        if (width > max_width) max_width = width;
    }

    int width = max_width + LEFT_MARGIN * 2;
    int height = TOP_MARGIN + line_count * (FONT_HEIGHT_PX + LINE_GAP)
               + BOTTOM_MARGIN;
    if (width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / (size_t)height / sizeof(uint32_t)) {
        fprintf(stderr, "error: invalid bitmap dimensions\\n");
        display_destroy(&d);
        return EXIT_FAILURE;
    }

    uint32_t *framebuffer = (uint32_t *)malloc(
        (size_t)width * (size_t)height * sizeof(uint32_t));
    if (!framebuffer) {
        fprintf(stderr, "error: cannot allocate framebuffer\\n");
        display_destroy(&d);
        return EXIT_FAILURE;
    }

    d.pixels = framebuffer;
    d.width = width;
    d.height = height;
    d.pitch = width * 4;

    cls(&d, 0xFFFFFFFFu);

    for (int i = 0; i < line_count; ++i) {
        char line[4096];
        size_t a = strlen(sentences[i]);
        size_t b = strlen(alphabet_and_digits);
        memcpy(line, sentences[i], a);
        memcpy(line + a, alphabet_and_digits, b + 1u);

        /* Alternating dark colors make each test line easy to distinguish. */
        static const uint32_t colors[] = {
            0xFF182A45u, 0xFF245B45u, 0xFF663344u,
            0xFF414B76u, 0xFF765020u, 0xFF263238u
        };
        setcolor(&d, colors[i % (int)(sizeof(colors) / sizeof(colors[0]))]);
        printxy(&d, LEFT_MARGIN,
                TOP_MARGIN + i * (FONT_HEIGHT_PX + LINE_GAP), line);
    }

    if (!save_bmp24(bmp_path, &d)) {
        fprintf(stderr, "error: could not write BMP file: %s\\n", bmp_path);
        free(framebuffer);
        display_destroy(&d);
        return EXIT_FAILURE;
    }

    printf("Wrote %s (%d x %d, 14 pt at 96 DPI, %d test lines)\\n",
           bmp_path, width, height, line_count);

    free(framebuffer);
    display_destroy(&d);
    return EXIT_SUCCESS;
}

#else /* X11_TEST */

/* ---------------------------- X11 live demo ----------------------------- */

#define X11_WIDTH       800
#define X11_HEIGHT      600
#define X11_HEADER_H     54
#define X11_TEXT_PX      16  /* 12 pt at 96 DPI */
#define X11_FPS_PX       40  /* 30 pt at 96 DPI */
#define X11_LINE_PX      20
#define X11_SCROLL_PPS  22.0
#define X11_TARGET_FPS  60.0

static double monotonic_seconds(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

static char *read_entire_file(const char *filename, size_t *length_out)
{
    FILE *fp;
    long file_length;
    char *data;

    if (!filename || !length_out)
        return NULL;

    fp = fopen(filename, "rb");
    if (!fp)
        return NULL;

    if (fseek(fp, 0, SEEK_END) != 0 ||
        (file_length = ftell(fp)) < 0 ||
        fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }

    if ((unsigned long)file_length > (unsigned long)(SIZE_MAX - 1u)) {
        fclose(fp);
        return NULL;
    }

    data = (char *)malloc((size_t)file_length + 1u);
    if (!data) {
        fclose(fp);
        return NULL;
    }

    if (fread(data, 1, (size_t)file_length, fp) != (size_t)file_length) {
        free(data);
        fclose(fp);
        return NULL;
    }

    fclose(fp);
    data[file_length] = '\0';
    *length_out = (size_t)file_length;
    return data;
}

/* Split in-place; the returned strings live in the owned source buffer. */
static char **split_source_lines(char *source, size_t length,
                                 size_t *line_count_out)
{
    size_t count = 1;
    size_t i;
    size_t index = 1;
    char **lines;

    if (!source || !line_count_out)
        return NULL;

    for (i = 0; i < length; ++i)
        if (source[i] == '\n')
            ++count;

    if (count > SIZE_MAX / sizeof(*lines))
        return NULL;

    lines = (char **)malloc(count * sizeof(*lines));
    if (!lines)
        return NULL;

    lines[0] = source;
    for (i = 0; i < length; ++i) {
        if (source[i] == '\n') {
            source[i] = '\0';
            if (i > 0 && source[i - 1] == '\r')
                source[i - 1] = '\0';
            lines[index++] = source + i + 1;
        } else if (source[i] == '\r') {
            source[i] = '\0';
        }
    }

    *line_count_out = count;
    return lines;
}

static unsigned long scale_to_mask(unsigned int value, unsigned long mask)
{
    unsigned int shift = 0;
    unsigned long range;

    if (!mask)
        return 0;

    while (((mask >> shift) & 1ul) == 0ul && shift < sizeof(mask) * 8u - 1u)
        ++shift;

    range = mask >> shift;
    return ((((unsigned long)value * range + 127ul) / 255ul) << shift) & mask;
}

static unsigned long x11_pack_rgb(const Visual *visual, uint32_t argb)
{
    unsigned int r = (argb >> 16) & 255u;
    unsigned int g = (argb >> 8) & 255u;
    unsigned int b = argb & 255u;

    return scale_to_mask(r, visual->red_mask) |
           scale_to_mask(g, visual->green_mask) |
           scale_to_mask(b, visual->blue_mask);
}

static void copy_framebuffer_to_ximage(const struct display *d,
                                       XImage *image,
                                       const Visual *visual)
{
    int x, y;
    const int bytes_per_pixel = (image->bits_per_pixel + 7) / 8;
    const int fast_bgra =
        image->bits_per_pixel == 32 &&
        image->byte_order == LSBFirst &&
        visual->red_mask == 0x00ff0000ul &&
        visual->green_mask == 0x0000ff00ul &&
        visual->blue_mask == 0x000000fful;

    if (fast_bgra) {
        for (y = 0; y < d->height; ++y) {
            const unsigned char *src =
                (const unsigned char *)d->pixels + (size_t)y * (size_t)d->pitch;
            unsigned char *dst =
                (unsigned char *)image->data + (size_t)y * (size_t)image->bytes_per_line;
            memcpy(dst, src, (size_t)d->width * 4u);
        }
        return;
    }

    for (y = 0; y < d->height; ++y) {
        const uint32_t *src = (const uint32_t *)
            ((const unsigned char *)d->pixels + (size_t)y * (size_t)d->pitch);
        unsigned char *dst = (unsigned char *)image->data +
                             (size_t)y * (size_t)image->bytes_per_line;

        for (x = 0; x < d->width; ++x) {
            unsigned long pixel = x11_pack_rgb(visual, src[x]);
            unsigned char *out = dst + (size_t)x * (size_t)bytes_per_pixel;
            int byte;

            for (byte = 0; byte < bytes_per_pixel; ++byte) {
                int shift = image->byte_order == LSBFirst
                          ? byte * 8
                          : (bytes_per_pixel - 1 - byte) * 8;
                out[byte] = (unsigned char)((pixel >> shift) & 255ul);
            }
        }
    }
}

static void sleep_until_next_frame(double frame_start)
{
    const double frame_period = 1.0 / X11_TARGET_FPS;
    double remaining = frame_period - (monotonic_seconds() - frame_start);

    if (remaining > 0.001) {
        struct timespec request;
        request.tv_sec = (time_t)remaining;
        request.tv_nsec = (long)((remaining - (double)request.tv_sec) * 1000000000.0);
        while (nanosleep(&request, &request) != 0 && errno == EINTR) {
            /* Resume the remaining sleep after a signal. */
        }
    }
}

int main(int argc, char **argv)
{
    static const char *const font_path =
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
    const char *source_path = argc > 1 ? argv[1] : "ttf.c";
    const uint32_t background = 0xff101820u;
    const uint32_t source_color = 0xffd7e0e8u;
    const uint32_t fps_color = 0xff70e090u;
    const uint32_t separator_color = 0xff344653u;
    const int source_line_height = X11_LINE_PX;

    size_t source_length = 0;
    size_t line_count = 0;
    char *source = read_entire_file(source_path, &source_length);
    char **lines = NULL;
    uint32_t *framebuffer = NULL;
    struct display source_display;
    struct display fps_display;
    Display *xdisplay = NULL;
    Window window;
    GC gc;
    XImage *image = NULL;
    XEvent event;
    Atom wm_delete;
    int running = 1;
    int result = EXIT_FAILURE;
    double scroll_pixels = 0.0;
    double previous_time;
    double fps_window_start;
    unsigned long frames_in_window = 0;
    double displayed_fps = 0.0;
    char fps_text[64] = "FPS: --.-";
    int y;

    memset(&source_display, 0, sizeof(source_display));
    memset(&fps_display, 0, sizeof(fps_display));

    if (!source) {
        fprintf(stderr, "error: cannot read source file '%s'\n", source_path);
        fprintf(stderr, "usage: %s [path/to/ttf.c]\n", argv[0]);
        goto cleanup;
    }

    lines = split_source_lines(source, source_length, &line_count);
    if (!lines || line_count == 0) {
        fprintf(stderr, "error: cannot split source file into lines\n");
        goto cleanup;
    }

    framebuffer = (uint32_t *)malloc(
        (size_t)X11_WIDTH * (size_t)X11_HEIGHT * sizeof(*framebuffer));
    if (!framebuffer) {
        fprintf(stderr, "error: cannot allocate X11 framebuffer\n");
        goto cleanup;
    }

    if (display_init(&source_display, framebuffer,
                     X11_WIDTH, X11_HEIGHT, X11_WIDTH * 4) != 0 ||
        display_init(&fps_display, framebuffer,
                     X11_WIDTH, X11_HEIGHT, X11_WIDTH * 4) != 0) {
        fprintf(stderr, "error: display initialization failed\n");
        goto cleanup;
    }

    if (ttf_load(&source_display, font_path, X11_TEXT_PX) != 0) {
        fprintf(stderr, "error: cannot load 12 pt font: %s\n", font_path);
        goto cleanup;
    }
    if (ttf_load(&fps_display, font_path, X11_FPS_PX) != 0) {
        fprintf(stderr, "error: cannot load 30 pt FPS font: %s\n", font_path);
        goto cleanup;
    }

    xdisplay = XOpenDisplay(NULL);
    if (!xdisplay) {
        fprintf(stderr, "error: cannot open X display\n");
        goto cleanup;
    }

    {
        int screen = DefaultScreen(xdisplay);
        Visual *visual = DefaultVisual(xdisplay, screen);
        int depth = DefaultDepth(xdisplay, screen);
        XSizeHints hints;

        window = XCreateSimpleWindow(
            xdisplay,
            RootWindow(xdisplay, screen),
            40, 40,
            X11_WIDTH, X11_HEIGHT,
            1,
            BlackPixel(xdisplay, screen),
            BlackPixel(xdisplay, screen));

        XStoreName(xdisplay, window, "TTF renderer - X11 source scroll");
        XSelectInput(xdisplay, window,
                     ExposureMask | KeyPressMask | StructureNotifyMask);

        hints.flags = PMinSize | PMaxSize;
        hints.min_width = hints.max_width = X11_WIDTH;
        hints.min_height = hints.max_height = X11_HEIGHT;
        XSetWMNormalHints(xdisplay, window, &hints);

        wm_delete = XInternAtom(xdisplay, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(xdisplay, window, &wm_delete, 1);

        gc = XCreateGC(xdisplay, window, 0, NULL);
        if (!gc) {
            fprintf(stderr, "error: cannot create X11 graphics context\n");
            goto cleanup;
        }

        image = XCreateImage(xdisplay, visual, (unsigned int)depth,
                             ZPixmap, 0, NULL,
                             X11_WIDTH, X11_HEIGHT, 32, 0);
        if (!image) {
            fprintf(stderr, "error: cannot create X11 image\n");
            XFreeGC(xdisplay, gc);
            goto cleanup;
        }

        if (image->bytes_per_line <= 0 || image->bits_per_pixel <= 0) {
            fprintf(stderr, "error: unsupported X11 image layout\n");
            XFreeGC(xdisplay, gc);
            goto cleanup;
        }

        image->data = (char *)calloc(
            (size_t)image->bytes_per_line, (size_t)X11_HEIGHT);
        if (!image->data) {
            fprintf(stderr, "error: cannot allocate X11 image storage\n");
            XFreeGC(xdisplay, gc);
            goto cleanup;
        }

        XMapWindow(xdisplay, window);
        XFlush(xdisplay);

        previous_time = monotonic_seconds();
        fps_window_start = previous_time;

        while (running) {
            double frame_start = monotonic_seconds();
            double dt;
            size_t first_line;
            double line_offset;
            size_t visible;

            while (XPending(xdisplay) > 0) {
                XNextEvent(xdisplay, &event);
                if (event.type == ClientMessage &&
                    (Atom)event.xclient.data.l[0] == wm_delete) {
                    running = 0;
                } else if (event.type == KeyPress) {
                    KeySym key = XLookupKeysym(&event.xkey, 0);
                    if (key == XK_Escape || key == XK_q || key == XK_Q)
                        running = 0;
                }
            }

            if (!running)
                break;

            dt = frame_start - previous_time;
            previous_time = frame_start;
            if (dt < 0.0) dt = 0.0;
            if (dt > 0.25) dt = 0.25;
            scroll_pixels += dt * X11_SCROLL_PPS;
            {
                double cycle = (double)line_count * (double)source_line_height;
                if (cycle > 0.0)
                    scroll_pixels = fmod(scroll_pixels, cycle);
            }

            cls(&source_display, background);

            /* Fixed-height status bar; the FPS text is 30 pt (40 px). */
            setcolor(&fps_display, fps_color);
            printxy(&fps_display, 12, 3, fps_text);

            for (y = 0; y < 2; ++y) {
                int x;
                for (x = 0; x < X11_WIDTH; ++x)
                    framebuffer[(size_t)(X11_HEADER_H - 2 + y) * X11_WIDTH + x]
                        = separator_color;
            }

            first_line = (size_t)(scroll_pixels / (double)source_line_height);
            line_offset = scroll_pixels -
                          (double)first_line * (double)source_line_height;

            setcolor(&source_display, source_color);
            for (visible = 0; visible <=
                 (size_t)((X11_HEIGHT - X11_HEADER_H) / source_line_height) + 1u;
                 ++visible) {
                size_t line_index = (first_line + visible) % line_count;
                int line_y = X11_HEADER_H - (int)line_offset +
                             (int)visible * source_line_height;
                if (line_y >= X11_HEIGHT)
                    break;
                printxy(&source_display, 10, line_y, lines[line_index]);
            }

            /* Update the FPS counter once per second. */
            ++frames_in_window;
            {
                double now = monotonic_seconds();
                double elapsed = now - fps_window_start;
                if (elapsed >= 1.0) {
                    displayed_fps = (double)frames_in_window / elapsed;
                    (void)snprintf(fps_text, sizeof(fps_text),
                                   "FPS: %5.1f", displayed_fps);
                    frames_in_window = 0;
                    fps_window_start = now;
                }
            }

            copy_framebuffer_to_ximage(&source_display, image, visual);
            XPutImage(xdisplay, window, gc, image,
                      0, 0, 0, 0, X11_WIDTH, X11_HEIGHT);
            XFlush(xdisplay);

            sleep_until_next_frame(frame_start);
        }

        XFreeGC(xdisplay, gc);
    }

    result = EXIT_SUCCESS;

cleanup:
    if (image)
        XDestroyImage(image);
    if (xdisplay)
        XCloseDisplay(xdisplay);
    display_destroy(&source_display);
    display_destroy(&fps_display);
    free(framebuffer);
    free(lines);
    free(source);
    return result;
}

#endif /* X11_TEST */
