/*
 * web_layout.h - page engine for webbrowser.c: HTML tree, CSS cascade, box layout, painting.
 *
 * Independent of the window system. The host fetches style sheets and images and passes
 * them in; the engine paints into a top-down 32bpp BGRA buffer.
 * Strings are UTF-8, except form values and the title: two-byte Korean, as the input
 * helper produces it.
 */
#ifndef WEB_LAYOUT_H
#define WEB_LAYOUT_H

typedef struct WL_PAGE WL_PAGE;

enum { WL_HIT_NONE, WL_HIT_LINK, WL_HIT_CONTROL, WL_HIT_SUBMIT, WL_HIT_CHANGED };
typedef struct {
    int   type;             /* WL_HIT_* */
    int   control;          /* number of the form control */
    char  href[768];        /* WL_HIT_LINK: as written in the page */
} WL_HIT;

/* Copies the page. Afterwards style sheets and images can be asked for and delivered. */
WL_PAGE* wl_create(const char* html, unsigned len, int dark);
void     wl_destroy(WL_PAGE* p);

/* Style sheets in document order; returns 0 when i is past the last one, "" if it is in the page */
int  wl_sheet_url(WL_PAGE* p, int i, char* out, int cap);
void wl_sheet_set(WL_PAGE* p, int i, const char* css, unsigned len);

/* Images found by the last layout. wl_image_set takes over the malloc'd BGRA pixels (0: failed). */
int  wl_image_next(WL_PAGE* p, char* out, int cap);             /* index or -1 */
void wl_image_retry(WL_PAGE* p, int i);
void wl_image_set(WL_PAGE* p, int i, int w, int h, unsigned char* bgra);

/* Lays the page out if anything changed; returns its height */
int  wl_layout(WL_PAGE* p, int width, int viewHeight);
void wl_paint(WL_PAGE* p, unsigned* px, int w, int h, int stride, int scrollY, int caretOn);
const char* wl_title(WL_PAGE* p);
const char* wl_base(WL_PAGE* p);

/* Page coordinates (scroll offset already added); viewY is the position in the window */
void wl_click(WL_PAGE* p, int x, int y, int viewY, WL_HIT* hit);
int  wl_hover_link(WL_PAGE* p, int x, int y, int viewY, char* out, int cap);
int  wl_anchor_y(WL_PAGE* p, const char* id);                   /* -1 if there is none */

/* Text control that has the focus: edit buffer for the input helper, 0 if none */
char* wl_focus_buffer(WL_PAGE* p, int* cap);
void  wl_focus_clear(WL_PAGE* p);
int   wl_focus_control(const WL_PAGE* p);

/* Form data "a=1&b=2" of the form that control belongs to. enc encodes one value. */
int   wl_submit(WL_PAGE* p, int control, char* action, int actionCap, char* data, int dataCap,
                int* isPost, void (*enc)(const char* src, char* dst, int cap));

/* Finds text (case ignored); returns the page y of match number n (wraps), -1 if none */
int   wl_find(WL_PAGE* p, const char* utf8, int n, int* outCount);

#endif
