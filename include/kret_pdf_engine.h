/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef KRET_PDF_ENGINE_H
#define KRET_PDF_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KRET_PDF_ENGINE_VERSION "0.1.0"

typedef struct bp_doc bp_doc;

typedef struct bp_page_box {
    double x0, y0, x1, y1;   /* CropBox (fallback MediaBox) in default PDF user units */
    double user_unit;        /* /UserUnit (default 1.0) */
    int rotate;              /* 0, 90, 180, 270 */
} bp_page_box;

typedef struct bp_render_opts {
    int num_threads;         /* 0 = auto (all available cores) */
    int use_viewport;        /* 0 = fit full page into wpx x hpx; 1 = render crop rect [vx0,vy0,vx1,vy1] in normalized [0..1] page coords */
    double vx0, vy0, vx1, vy1; /* Normalized viewport in rotated display coords (top-down y: 0=top, 1=bottom) */
    uint32_t bg_rgba;        /* Background RGBA8888 (default 0xFFFFFFFF white if 0) */
    const char *font_dir;    /* Optional directory containing fallback TTF fonts */
} bp_render_opts;

typedef struct bp_text_span {
    char *text;              /* UTF-8 string */
    double x0, y0, x1, y1;   /* Bounding box in rotated top-down normalized [0..1] page coords */
    double font_size;        /* Font size in points */
} bp_text_span;

typedef struct bp_search_hit {
    int page_idx;            /* 0-based page index */
    char snippet[256];       /* Context snippet around match */
    double x0, y0, x1, y1;   /* Normalized [0..1] match bbox */
} bp_search_hit;

typedef struct bp_outline_item {
    char *title;
    int page_idx;            /* 0-based target page, or -1 if unknown */
    int level;               /* Nesting depth (0 = top-level) */
} bp_outline_item;

typedef struct bp_annot {
    char *subtype;           /* Text, Highlight, Underline, StrikeOut, FreeText, etc. */
    char *author;            /* /T */
    char *contents;          /* /Contents */
    double x0, y0, x1, y1;   /* Normalized [0..1] top-down rect */
    float color[3];          /* RGB [0..1] */
} bp_annot;

/* Version string */
const char *bp_version(void);

/* Threads. Once open, a document can be used from several threads at once: any of the functions below may run on the same
 * bp_doc at the same time, on the same page or on different ones, including bp_trim_caches. Each call needs its own output
 * buffers. Results do not depend on the number of threads or on the order of the calls, with two exceptions: files that
 * exceed the engine's limits (per page, on decoded data, 2 GB or more, on painted text, on the work to build glyph outlines, to
 * decide which optional content is visible and to draw forms that inherit their colours; and, per document, on font programs,
 * glyph outlines and colour profiles) are drawn incomplete, and what is missing may depend on the other calls;
 * and bp_search_text has a time limit (below).
 * Different documents are independent. bp_close is the exception: it frees everything, so every other call on that
 * document must have returned, and none may start afterwards. When the calling thread has little stack left, the work is
 * done on a thread of the engine's own while the caller waits. */

/* Document lifecycle */
bp_doc *bp_open_file(const char *path, char *err_buf, size_t err_cap);
bp_doc *bp_open_memory(const uint8_t *data, size_t len, char *err_buf, size_t err_cap);
void bp_close(bp_doc *doc);

/* Page metadata */
int bp_page_count(const bp_doc *doc);
int bp_page_info(bp_doc *doc, int page_idx, bp_page_box *out);

/* Render page (0-based) into caller-allocated RGBA8888 buffer (wpx * hpx * 4 bytes).
 * Returns 0 on success, non-zero on error.
 * If memory runs out while drawing, the page is drawn again on a single thread. If part of the content still cannot be painted, the
 * call fails and the buffer holds everything that could be: a page with something missing, or what was in it before if not even
 * the canvas could be allocated. If everything was painted but something had to be done in a simpler way (a transparency group as
 * plain objects, a hard clip edge), it returns 0; the result is often identical, but not always. */
int bp_render_page(bp_doc *doc, int page_idx, int wpx, int hpx,
                   const bp_render_opts *opts, uint8_t *rgba_out);

/* Form fields without an appearance (no /AP /N). By default (hide = 0) the engine draws them: background, border, and the value of text
 * and choice fields or the mark of check boxes and radio buttons. With hide != 0 it leaves the values and marks out, for programs that
 * draw them on top of the page themselves. It never changes FreeText annotations, the captions of push buttons, or fields that do have
 * an appearance. It applies to the pages rendered from then on; it can be called at any time, and a page being rendered meanwhile may
 * come out either way. */
void bp_hide_field_values(bp_doc *doc, int hide);

/* Letters for the fonts of East Asia that a document names but does not carry. The engine looks for a face among those each system is known to
 * have; an application that can find others, or has its own, sets a source, which is asked for one character at a time: when no face for that
 * script was found, and when the ones found do not have the character. By default there is none, and nothing changes.
 * style: BP_FONT_SERIF and BP_FONT_BOLD, added. It returns 1 and fills `out` with an OpenType or TrueType font that has the character in its
 * Unicode cmap (the path of a file, or its bytes, which the engine copies before calling again; face, its number in a collection); 0 if there
 * is none, and it is not asked again in that document; or -1 if there is none yet: the character is left out of this page, and asked for again
 * the next time it is drawn. It can be called from several threads at once, and must not call the engine.
 * Set it before opening any document. */
enum { BP_SCRIPT_JAPANESE = 0, BP_SCRIPT_CHINESE_SIMPLIFIED = 1, BP_SCRIPT_CHINESE_TRADITIONAL = 2, BP_SCRIPT_KOREAN = 3 };
enum { BP_FONT_BOLD = 1, BP_FONT_SERIF = 4 };
typedef struct bp_font_source {
    char path[1024];     /* UTF-8; empty if it is in data */
    const uint8_t *data;
    size_t len;
    int face;
    int owned;           /* 1 if data came from malloc and is for the engine to free */
} bp_font_source;
typedef int (*bp_font_source_fn)(void *ctx, int script, int style, uint32_t character, bp_font_source *out);
void bp_set_font_source(bp_font_source_fn fn, void *ctx);
/* The scripts (1 << BP_SCRIPT_…) of the characters that have been left out of the pages rendered so far because no face has them. Those a
 * source is still to bring do not count. */
unsigned bp_missing_scripts(bp_doc *doc);

/* 1 if the last bp_render_page of the calling thread ran out of memory and its page may not be as it should, whether it returned
 * 0 or an error, or if a mesh shading (types 4, 6 and 7) went over the engine's limits and part of it is missing; 0 otherwise. After
 * running out of memory, drawing the page again later, with more, may give a better result. */
int bp_render_incomplete(void);

/* Text extraction & search */
/* One span per run of shown text (or more, if it is long), in the order of the page contents, as UTF-8. U+FFFD stands for a code whose
 * character the file does not tell. The work on one page is limited: past the limit, the rest of its text is missing. */
int bp_extract_text(bp_doc *doc, int page_idx, bp_text_span **out_spans, int *out_count);
void bp_free_text_spans(bp_text_span *spans, int count);

/* Looks at the first 5000 pages, in order, and stops after about 2.5 s: it then returns 0 and the hits found so far.
 * Without memory for the search or its hits it returns -1 and no hits; a page whose text cannot be read is skipped. */
int bp_search_text(bp_doc *doc, const char *query, bp_search_hit **out_hits,
                   int *out_count, int max_hits);
void bp_free_search_hits(bp_search_hit *hits);

/* Outlines & Annotations */
int bp_get_outlines(bp_doc *doc, bp_outline_item **out_items, int *out_count, int max_items);
void bp_free_outlines(bp_outline_item *items, int count);

int bp_get_annotations(bp_doc *doc, int page_idx, bp_annot **out_annots, int *out_count);
void bp_free_annotations(bp_annot *annots, int count);

/* Release all non-essential internal render/font/ObjStm caches and trim heap back to OS */
void bp_trim_caches(bp_doc *doc);

#ifdef __cplusplus
}
#endif

#endif /* KRET_PDF_ENGINE_H */
