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
    int   frame;            /* inside of wl_frame(page, frame - 1) */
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

/* Fonts. load gives the malloc'd content of a file of the folder Fonts; without it the built-in bitmap font is used.
 * Fonts of the page: next one to fetch (index or -1), its address as written; have: 1 if it is still here from another page */
void wl_fonts(unsigned char* (*load)(const char* name, unsigned* len));
int  wl_font_next(WL_PAGE* p);
const char* wl_font_url(WL_PAGE* p, int i);
int  wl_font_have(WL_PAGE* p, int i, const char* url);
void wl_font_set(WL_PAGE* p, int i, const char* url, const unsigned char* data, unsigned len);
void wl_font_retry(WL_PAGE* p, int i);
int  wl_fonts_loading(const WL_PAGE* p);

/* Lays the page out if anything changed; returns its height */
int  wl_layout(WL_PAGE* p, int width, int viewHeight);
void wl_paint(WL_PAGE* p, unsigned* px, int w, int h, int stride, int scrollY, int caretOn);
const char* wl_title(WL_PAGE* p);
const char* wl_base(WL_PAGE* p);

/* Page coordinates (scroll offset already added); viewY is the position in the window */
void wl_click(WL_PAGE* p, int x, int y, int viewY, WL_HIT* hit);
int  wl_hover_link(WL_PAGE* p, int x, int y, int viewY, char* out, int cap);
int  wl_anchor_y(WL_PAGE* p, const char* id);                   /* -1 if there is none */

/* Text control that has the focus. wl_edit_open gives the text before the caret for the input
 * helper to work on; wl_edit_close puts the rest back. */
char* wl_edit_open(WL_PAGE* p, int* cap);
void  wl_edit_close(WL_PAGE* p);
int   wl_can_type(int cp);                                       /* 1: text boxes can hold this character */
int   wl_edit_kind(const WL_PAGE* p);                           /* 0 none, 1 line, 2 text area, 3 other control */
int   wl_edit_selected(const WL_PAGE* p);
int   wl_edit_key(WL_PAGE* p, int key, int shift);              /* L R U D H E X(delete) B(ackspace) A(ll) */
void  wl_edit_insert(WL_PAGE* p, const char* text);
int   wl_edit_copy(WL_PAGE* p, char* out, int cap, int cut);
int   wl_focus_next(WL_PAGE* p, int dir);
void  wl_focus_clear(WL_PAGE* p);
int   wl_focus_control(const WL_PAGE* p);

/* Form data "a=1&b=2" of the form that control belongs to. enc encodes one value. */
int   wl_submit(WL_PAGE* p, int control, char* action, int actionCap, char* data, int dataCap,
                int* isPost, void (*enc)(const char* src, char* dst, int cap));

/* Finds text (case ignored); returns the page y of match number n (wraps), -1 if none */
int   wl_find(WL_PAGE* p, const char* utf8, int n, int* outCount);

/* Selecting text on the page */
void  wl_sel_start(WL_PAGE* p, int x, int y, int viewY, int word);
void  wl_sel_drag(WL_PAGE* p, int x, int y, int viewY);
void  wl_sel_all(WL_PAGE* p);
void  wl_sel_none(WL_PAGE* p);
int   wl_sel_text(WL_PAGE* p, char* out, int cap);              /* returns the length needed */

void  wl_zoom(WL_PAGE* p, int percent);
int   wl_hover(WL_PAGE* p, int x, int y, int viewY);            /* 1: has to be laid out again */
int   wl_wheel(WL_PAGE* p, int x, int y, int viewY, int dy);    /* 1: a box inside the page scrolled */
int   wl_image_at(WL_PAGE* p, int x, int y, int viewY, char* out, int cap);

/* Scripts. Nodes have numbers (handles) that stay valid as long as the page. See web_layout_dom.h. */
int   wl_dom(WL_PAGE* p, int op, int n, int m, const char* a, const char* b, char** out);
int   wl_dirty(const WL_PAGE* p);
int   wl_node_at(WL_PAGE* p, int x, int y, int viewY);
int   wl_control_node(WL_PAGE* p, int control);
int   wl_form_node(WL_PAGE* p, int control);
int   wl_control_in(WL_PAGE* p, int form);
int   wl_default_button(WL_PAGE* p, int control);     /* button that Enter presses, -1 none, -2 it is switched off */
int   wl_edit_secret(const WL_PAGE* p);               /* 1: the focus is in a password field */
#define WL_BY_SCRIPT 100000                           /* added to the control of wl_submit: form.submit(), no button */
void  wl_act(WL_PAGE* p, int node, int x, int y, WL_HIT* hit);
int   wl_activate(WL_PAGE* p, WL_HIT* hit);
int   wl_list_open(const WL_PAGE* p);
void  wl_list_step(WL_PAGE* p, int d);
int   wl_script(WL_PAGE* p, int i, const char** src, const char** type, const char** code);
void  wl_canvas(WL_PAGE* p, int node, const unsigned* px, int w, int h);       /* premultiplied */
int   wl_canvas_draw(WL_PAGE* p, unsigned* px, int w, int h, unsigned char** mask, int kind, const double* s, int ns, const double* path, int np, const char* text, const double* paint, int nq, const unsigned* src, int sw, int sh, double* out);   /* web_layout_canvas.h */
const unsigned* wl_picture(WL_PAGE* p, int node, int* w, int* h);     /* pixels of an <img>; 0 while it is not here */

/* Time for animations: 0 nothing changed, 1 paint, 2 layout changed. Finished ones: node numbers. */
int   wl_tick(WL_PAGE* p, unsigned ms);
int   wl_ended(WL_PAGE* p);
/* Pictures: address of any length; the pixels are premultiplied; draws an SVG file (malloc'd, premultiplied) */
const char* wl_image_url(WL_PAGE* p, int i);
int   wl_image_noref(WL_PAGE* p, int i);        /* referrerpolicy="no-referrer" */
void  wl_image_alpha(WL_PAGE* p, int i);
unsigned* wl_svg_image(const char* s, int len, int* w, int* h);
/* Pages in iframes: next address to load (index or -1), its text, the page (0: none), its address */
int   wl_frame_next(WL_PAGE* p, char* out, int cap);
void  wl_frame_set(WL_PAGE* p, int i, const char* html, unsigned len, const char* url);
WL_PAGE* wl_frame(WL_PAGE* p, int i, const char** url, int** sheet);
int   wl_frames(const WL_PAGE* p);

#endif
