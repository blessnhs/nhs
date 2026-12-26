#include "Win32API.h"
#include "../UserSettings.h"
#include "PELoader.h"
#include "WoW64.h"
#include "../GPU/i915_kbl.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Window.h"
#include "../Graphics.h"
#include "../Font.h"
#include "../Task.h"
#include "../Keyboard.h"
#include "../HangulIME.h"
#include "../FS/vfs.h"
#include "../AUDIO/hda.h"
#include "../AUDIO/ac97.h"
#include "../USB/usb_audio.h"
#include "../Synchronization.h"
#include "../Notify.h"
#include "../../../../WinApps/utf8_euckr.h"

#define H_HWND_BASE     0x2000ULL
#define H_HDC_BASE      0x3000ULL
#define H_GDI_BASE      0x4000ULL
#define H_STOCK_BASE    0x5000ULL

static int g_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int g_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = g_tolower((unsigned char)*a) - g_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return g_tolower((unsigned char)*a) - g_tolower((unsigned char)*b);
}

static void g_strncpy(char* dst, const char* src, int maxLen)
{
    if (!dst || maxLen <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < maxLen - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/* The window manager draws two-byte Korean only, apps may pass UTF-8. Same rule as TextOutA:
 * a valid three-byte sequence is UTF-8, any other byte pair is Korean already. */
static const char* w32_to_kr(const char* src, char* dst, int cap)
{
    int o = 0;
    for (const unsigned char* p = (const unsigned char*)(src ? src : ""); *p; )
    {
        char out[4] = { (char)p[0], (char)p[1] };
        int used = (p[0] < 0x80 || !p[1]) ? 1 : 2, n = used;
        if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
            n = jg_utf8_step_to_euckr((const char*)p, 3, out, sizeof(out), &used);
        if (o + n >= cap) break;
        for (int i = 0; i < n; i++) dst[o++] = out[i];
        p += used;
    }
    dst[o] = '\0';
    return dst;
}

const char* Win32_Utf8ToKr(const char* src, char* dst, int cap) { return w32_to_kr(src, dst, cap); }

/* CreateWindow always copies WINDOW_TITLEMAXLENGTH bytes, so the buffer must not be shorter */
#define W32_TITLE_BUF 128

static int hwnd_to_idx(W32_HWND h)
{
    QWORD v = (QWORD)h;
    if (v >= H_HWND_BASE && v < H_HWND_BASE + WIN32_MAX_WINDOWS)
        return (int)(v - H_HWND_BASE);
    return -1;
}

static W32_HWND idx_to_hwnd(int idx) { return (W32_HWND)(H_HWND_BASE + (QWORD)idx); }

static int hdc_to_idx(W32_HDC h)
{
    QWORD v = (QWORD)h;
    if (v >= H_HDC_BASE && v < H_HDC_BASE + WIN32_MAX_DCS)
        return (int)(v - H_HDC_BASE);
    return -1;
}

static BYTE jg_key_to_vk(BYTE ch)
{
    if (ch == KEY_BACKSPACE) return W32_VK_BACK;
    if (ch == KEY_TAB)       return W32_VK_TAB;
    if (ch == KEY_ENTER)     return W32_VK_RETURN;
    if (ch == KEY_ESC)       return W32_VK_ESCAPE;
    if (ch == KEY_CTRL)      return W32_VK_CONTROL;
    if (ch == KEY_LSHIFT || ch == KEY_RSHIFT) return W32_VK_SHIFT;
    if (ch == KEY_LALT)      return W32_VK_MENU;
    if (ch == KEY_LEFT)      return W32_VK_LEFT;
    if (ch == KEY_UP)        return W32_VK_UP;
    if (ch == KEY_RIGHT)     return W32_VK_RIGHT;
    if (ch == KEY_DOWN)      return W32_VK_DOWN;
    if (ch == KEY_DEL)       return W32_VK_DELETE;
    if (ch == '.')           return 0xBE; // VK_OEM_PERIOD (must not collide with VK_DELETE=0x2E)
    if (ch == '%')           return '5';  // must not collide with VK_LEFT=0x25
    if (ch == '&')           return '7';  // must not collide with VK_UP=0x26
    if (ch == '\'')          return 0xDE; // VK_OEM_7 (must not collide with VK_RIGHT=0x27)
    if (ch == '(')           return '9';  // must not collide with VK_DOWN=0x28
    if (ch == '!')           return '1';  // must not collide with VK_PRIOR=0x21
    if (ch == '"')           return 0xDE; // must not collide with VK_NEXT=0x22
    if (ch == '#')           return '3';  // must not collide with VK_END=0x23
    if (ch == '$')           return '4';  // must not collide with VK_HOME=0x24
    if (ch >= KEY_F1 && ch <= KEY_F10) return (BYTE)(W32_VK_F1 + (ch - KEY_F1));
    if (ch == KEY_F11)       return W32_VK_F1 + 10;
    if (ch == KEY_F12)       return W32_VK_F1 + 11;
    if (ch >= 'a' && ch <= 'z') return (BYTE)(ch - 32);
    return ch;
}

WIN32_WINDOW* Win32_GetWindowByHwnd(WIN32_PROCESS* pProc, W32_HWND hwnd)
{
    if (!pProc) return NULL;
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !pProc->windows[wi].used) return NULL;
    return &pProc->windows[wi];
}

static BOOL resize_top_window(WIN32_WINDOW* pWin, int x, int y, int w, int h)
{
    if (!ResizeWindow(pWin->jgWinId, x, y, w, h))
        return FALSE;
    pWin->x = x; pWin->y = y;
    pWin->w = w; pWin->h = h;
    pWin->clientW = w - 4; pWin->clientH = h - WINDOW_TITLEBAR_HEIGHT - 2;
    char title[W32_TITLE_BUF];
    DrawWindowTitle(pWin->jgWinId, w32_to_kr(pWin->title, title, sizeof(title)), TRUE);
    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, w - 3, h - 3, RGB(0, 0, 0), TRUE);
    ShowWindow(pWin->jgWinId, TRUE);
    return TRUE;
}

BOOL Win32_ResizeWindowClient(WIN32_PROCESS* pProc, W32_HWND hwnd, int clientW, int clientH)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return FALSE;
    int newW = clientW + 4;
    int newH = clientH + WINDOW_TITLEBAR_HEIGHT + 2;
    RECT stScreen;
    GetScreenArea(&stScreen);
    int sw = GetRectangleWidth(&stScreen);
    int sh = GetRectangleHeight(&stScreen);
    int nx = (sw - newW) / 2;
    int ny = (sh - newH) / 2;
    if (nx < 8) nx = 8;
    if (ny < 8) ny = 8;
    return resize_top_window(pWin, nx, ny, newW, newH);
}

// The window becomes the screen of a program that changed the display mode: the program sees
// w x h pixels, the window shows them enlarged by a whole number.
void Win32_SetFullScreen(WIN32_PROCESS* pProc, W32_HWND hwnd, int w, int h)
{
    WIN32_WINDOW* pWin;
    if (!pProc) return;
    if (!hwnd)
    {
        if (!pProc->fsW) return;
        pWin = Win32_GetWindowByHwnd(pProc, pProc->fsHwnd);
        pProc->fsW = 0;
        if (pWin && pWin->jgWinId != WINDOW_INVALIDID)
            resize_top_window(pWin, pProc->fsSaveX, pProc->fsSaveY, pProc->fsSaveW, pProc->fsSaveH);
        pProc->fsHwnd = NULL;
        return;
    }
    pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return;
    RECT stScreen;
    GetScreenArea(&stScreen);
    int scale = (GetRectangleWidth(&stScreen) - 4) / w;
    int scaleY = (GetRectangleHeight(&stScreen) - WINDOW_TITLEBAR_HEIGHT - 2) / h;
    if (scaleY < scale) scale = scaleY;
    if (scale < 1) scale = 1;
    if (!pProc->fsW)
    {
        pProc->fsSaveX = pWin->x; pProc->fsSaveY = pWin->y;
        pProc->fsSaveW = pWin->w; pProc->fsSaveH = pWin->h;
    }
    pProc->fsW = 0;
    if (!Win32_ResizeWindowClient(pProc, hwnd, w * scale, h * scale)) return;
    pWin->visible = TRUE;
    pProc->fsHwnd = hwnd;
    pProc->fsH = h;
    pProc->fsScale = scale;
    pProc->fsLastX = pProc->fsLastY = -1;
    pProc->cursorX = w / 2; pProc->cursorY = h / 2;
    pProc->fsW = w;
}

// Position of the mouse on the screen of the program. Outside of the window it stays at the edge.
static void fs_mouse(WIN32_PROCESS* pProc, int* px, int* py)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, pProc->fsHwnd);
    RECT a;
    int x = 0, y = 0;
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID || GetTopWindowID() != pWin->jgWinId ||
        !GetWindowArea(pWin->jgWinId, &a))
    {
        *px = pProc->cursorX; *py = pProc->cursorY;
        return;
    }
    GetCursorPosition(&x, &y);
    x = (x < a.iX1 + 2) ? 0 : (x - a.iX1 - 2) / pProc->fsScale;
    y = (y < a.iY1 + WINDOW_TITLEBAR_HEIGHT) ? 0 : (y - a.iY1 - WINDOW_TITLEBAR_HEIGHT) / pProc->fsScale;
    if (x >= pProc->fsW) x = pProc->fsW - 1;
    if (y >= pProc->fsH) y = pProc->fsH - 1;
    pProc->cursorX = *px = x;
    pProc->cursorY = *py = y;
}

// ============================================================================
// Unified Pixel / Primitive Rendering onto either Window DC or Memory Bitmap DC
// ============================================================================
static void dc_put_pixel(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y, COLOR col)
{
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        if (x >= 0 && x < bm->w && y >= 0 && y < bm->h)
            bm->pixels[y * bm->w + x] = col;
    }
    else
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return;
        DrawPixel(pWin->jgWinId, x, WINDOW_TITLEBAR_HEIGHT + y, col);
    }
}

static COLOR dc_get_pixel(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y)
{
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return 0;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return 0;
        if (x >= 0 && x < bm->w && y >= 0 && y < bm->h)
            return bm->pixels[y * bm->w + x];
    }
    return 0;
}

static void dc_fill_rect(WIN32_PROCESS* pProc, WIN32_DC* dc, int x1, int y1, int x2, int y2, COLOR col)
{
    if (x2 < x1 || y2 < y1) return;
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 >= bm->w) x2 = bm->w - 1;
        if (y2 >= bm->h) y2 = bm->h - 1;
        if (x1 > x2 || y1 > y2) return;
        if (I915_KBL_API_FillRect32(bm->pixels, (DWORD)bm->w * 4U,
                                    (WORD)x1, (WORD)y1,
                                    (WORD)(x2 - x1 + 1), (WORD)(y2 - y1 + 1), col))
            return;
        int y, x;
        for (y = y1; y <= y2; y++)
        {
            DWORD* row = bm->pixels + y * bm->w;
            for (x = x1; x <= x2; x++)
                row[x] = col;
        }
    }
    else
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return;
        int oy = WINDOW_TITLEBAR_HEIGHT;
        DrawRect(pWin->jgWinId, x1, oy + y1, x2, oy + y2, col, TRUE);
    }
}

static void dc_draw_line(WIN32_PROCESS* pProc, WIN32_DC* dc, int x0, int y0, int x1, int y1, COLOR col, int width)
{
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    int r = (width > 1) ? (width / 2) : 0;

    while (1)
    {
        if (r == 0)
            dc_put_pixel(pProc, dc, x0, y0, col);
        else
            dc_fill_rect(pProc, dc, x0 - r, y0 - r, x0 + r, y0 + r, col);

        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

extern const unsigned char g_vucEnglishFontAA[];
extern unsigned short g_vusHangulFont[];

static inline COLOR w32_blend_aa(COLOR bg, COLOR fg, BYTE a)
{
    if (a == 0) return bg;
    if (a == 255) return fg;
    DWORD inv = 255U - (DWORD)a;
    DWORD r = ((((fg >> 16) & 0xFFU) * (DWORD)a) + (((bg >> 16) & 0xFFU) * inv) + 127U) >> 8;
    DWORD g = ((((fg >> 8)  & 0xFFU) * (DWORD)a) + (((bg >> 8)  & 0xFFU) * inv) + 127U) >> 8;
    DWORD b = (((fg         & 0xFFU) * (DWORD)a) + ((bg         & 0xFFU) * inv) + 127U) >> 8;
    return (COLOR)((r << 16) | (g << 8) | b);
}

static void dc_draw_text(WIN32_PROCESS* pProc, WIN32_DC* dc, int x, int y, const char* str, int c)
{
    if (!str || c <= 0) return;
    COLOR fg = Win32_ColorRefToJG(dc->textColor);
    COLOR bg = Win32_ColorRefToJG(dc->bkColor);
    BOOL transp = (dc->bkMode == W32_TRANSPARENT);

    if (!dc->isMemDC && !transp)
    {
        if (dc->winIdx < 0) return;
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (pWin->used && pWin->jgWinId != WINDOW_INVALIDID)
            DrawText(pWin->jgWinId, x, WINDOW_TITLEBAR_HEIGHT + y, fg, bg, str, c);
        return;
    }

    /* Fast direct-buffer Anti-Aliased path for Memory Bitmap DCs (webbrowser, explorer, wifimgr, devmgr, display) */
    if (dc->isMemDC)
    {
        if (dc->bitmapIdx < 0 || dc->bitmapIdx >= WIN32_MAX_BITMAPS) return;
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return;
        int bw = bm->w, bh = bm->h;
        int penX = x;
        for (int i = 0; i < c; i++)
        {
            unsigned char ch = (unsigned char)str[i];
            int cx = penX;
            if (cx >= bw) break;

            if (ch >= 0x20 && ch <= 0x7E)
            {
                if (cx + FONT_ENGLISHWIDTH > 0)
                {
                    const unsigned char* glyph = &g_vucEnglishFontAA[(int)(ch - 0x20) * 128];
                    for (int row = 0; row < FONT_ENGLISHHEIGHT; row++)
                    {
                        int py = y + row;
                        if (py < 0 || py >= bh) continue;
                        COLOR* dstRow = &bm->pixels[py * bw];
                        const unsigned char* gRow = glyph + row * FONT_ENGLISHWIDTH;
                        for (int col = 0; col < FONT_ENGLISHWIDTH; col++)
                        {
                            int px = cx + col;
                            if (px < 0 || px >= bw) continue;
                            BYTE a = gRow[col];
                            if (a == 255) dstRow[px] = fg;
                            else if (a > 0) dstRow[px] = w32_blend_aa(transp ? dstRow[px] : bg, fg, a);
                            else if (!transp) dstRow[px] = bg;
                        }
                    }
                }
                penX += FONT_ENGLISHWIDTH;
                continue;
            }

            WORD wHangul = 0;
            int advanceBytes = 0;
            if ((ch & 0xF0u) == 0xE0u && i + 2 < c &&
                ((BYTE)str[i + 1] & 0xC0u) == 0x80u &&
                ((BYTE)str[i + 2] & 0xC0u) == 0x80u)
            {
                DWORD cpVal = ((DWORD)(ch & 0x0Fu) << 12) |
                              ((DWORD)((BYTE)str[i + 1] & 0x3Fu) << 6) |
                              (DWORD)((BYTE)str[i + 2] & 0x3Fu);
                wHangul = jg_ucs_to_euckr(cpVal);
                advanceBytes = 2;
            }
            else if (ch >= 0x80 && i + 1 < c)
            {
                wHangul = ((WORD)ch << 8) | (BYTE)str[i + 1];
                advanceBytes = 1;
            }

            int hIdx = -1;
            if (wHangul >= 0xB0A1 && wHangul <= 0xC8FE)
                hIdx = (int)((((wHangul - 0xB0A1) >> 8) & 0xFF) * 94 + ((wHangul - 0xB0A1) & 0xFF) + 51);
            else if (wHangul >= 0xA4A1 && wHangul <= 0xA4D3)
                hIdx = (int)(wHangul - 0xA4A1);

            if (hIdx >= 0 && hIdx < 2401)
            {
                if (cx + FONT_HANGULWIDTH > 0)
                {
                    const unsigned short* hg = &g_vusHangulFont[hIdx * FONT_HANGULHEIGHT];
                    for (int row = 0; row < FONT_HANGULHEIGHT; row++)
                    {
                        int py = y + row;
                        if (py < 0 || py >= bh) continue;
                        COLOR* dstRow = &bm->pixels[py * bw];
                        WORD bits = hg[row];
                        for (int col = 0; col < FONT_HANGULWIDTH; col++)
                        {
                            int px = cx + col;
                            if (px < 0 || px >= bw) continue;
                            if (bits & (0x8000U >> col)) dstRow[px] = fg;
                            else if (!transp) dstRow[px] = bg;
                        }
                    }
                }
                i += advanceBytes;
                penX += FONT_HANGULWIDTH;
                continue;
            }

            if ((ch & 0xF0u) == 0xE0u && i + 2 < c) i += 2;
            else if ((ch & 0xE0u) == 0xC0u && i + 1 < c) i += 1;

            if (cx + FONT_ENGLISHWIDTH > 0)
            {
                int baseIdx = (int)'?' * FONT_ENGLISHHEIGHT;
                for (int row = 0; row < FONT_ENGLISHHEIGHT; row++)
                {
                    int py = y + row;
                    if (py < 0 || py >= bh) continue;
                    COLOR* dstRow = &bm->pixels[py * bw];
                    unsigned char bits = g_vucEnglishFont[baseIdx + row];
                    for (int col = 0; col < FONT_ENGLISHWIDTH; col++)
                    {
                        int px = cx + col;
                        if (px < 0 || px >= bw) continue;
                        if (bits & (0x80 >> col)) dstRow[px] = fg;
                        else if (!transp) dstRow[px] = bg;
                    }
                }
            }
            penX += FONT_ENGLISHWIDTH;
        }
        return;
    }

    int i, row, col;
    for (i = 0; i < c; i++)
    {
        unsigned char ch = (unsigned char)str[i];
        int cx = x + i * FONT_ENGLISHWIDTH;
        if (ch >= 0x20 && ch <= 0x7E)
        {
            const unsigned char* glyph = &g_vucEnglishFontAA[(int)(ch - 0x20) * 128];
            for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
            {
                const unsigned char* gRow = glyph + row * FONT_ENGLISHWIDTH;
                for (col = 0; col < FONT_ENGLISHWIDTH; col++)
                {
                    BYTE a = gRow[col];
                    if (a == 255) dc_put_pixel(pProc, dc, cx + col, y + row, fg);
                    else if (a > 0)
                    {
                        COLOR dst = transp ? dc_get_pixel(pProc, dc, cx + col, y + row) : bg;
                        dc_put_pixel(pProc, dc, cx + col, y + row, w32_blend_aa(dst, fg, a));
                    }
                    else if (!transp) dc_put_pixel(pProc, dc, cx + col, y + row, bg);
                }
            }
        }
        else
        {
            int baseIdx = (int)ch * FONT_ENGLISHHEIGHT;
            for (row = 0; row < FONT_ENGLISHHEIGHT; row++)
            {
                unsigned char bits = g_vucEnglishFont[baseIdx + row];
                for (col = 0; col < FONT_ENGLISHWIDTH; col++)
                {
                    if (bits & (0x80 >> col))
                        dc_put_pixel(pProc, dc, cx + col, y + row, fg);
                    else if (!transp)
                        dc_put_pixel(pProc, dc, cx + col, y + row, bg);
                }
            }
        }
    }
}

static DWORD resolve_brush_color(WIN32_PROCESS* pProc, W32_HBRUSH hbr, DWORD fallback)
{
    QWORD v = (QWORD)hbr;
    if (v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
        return pProc->gdiObjs[(int)(v - H_GDI_BASE)].colorRef;
    if (v == H_STOCK_BASE + W32_WHITE_BRUSH)  return 0x00FFFFFF;
    if (v == H_STOCK_BASE + W32_LTGRAY_BRUSH) return 0x00C0C0C0;
    if (v == H_STOCK_BASE + W32_GRAY_BRUSH)   return 0x00808080;
    if (v == H_STOCK_BASE + W32_DKGRAY_BRUSH) return 0x00404040;
    if (v == H_STOCK_BASE + W32_BLACK_BRUSH)  return 0x00000000;
    return fallback;
}

// ============================================================================
// Child Controls Rendering (BUTTON, STATIC, single/multi-line EDIT, LISTBOX)
// ============================================================================
void Win32_DrawWindowControls(WIN32_PROCESS* pProc, int winIdx)
{
    char kr[256];
    if (!pProc || winIdx < 0 || winIdx >= WIN32_MAX_WINDOWS) return;
    WIN32_WINDOW* pWin = &pProc->windows[winIdx];
    if (!pWin->used || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return;

    int oy = WINDOW_TITLEBAR_HEIGHT;
    int i;
    for (i = 0; i < WIN32_MAX_CONTROLS; i++)
    {
        WIN32_CONTROL* c = &pProc->controls[i];
        if (!c->used || c->parentIdx != winIdx) continue;

        int x1 = c->x;
        int y1 = oy + c->y;
        int x2 = x1 + c->w - 1;
        int y2 = y1 + c->h - 1;

        if (c->ctrlType == 1) // BUTTON (Modern Fluent style)
        {
            RECT r;
            r.iX1 = x1; r.iY1 = y1; r.iX2 = x2; r.iY2 = y2;
            COLOR bg = c->disabled ? RGB(204, 210, 220) : (c->pressed ? RGB(42, 118, 214) : RGB(236, 242, 250));
            COLOR fg = c->disabled ? RGB(130, 138, 148) : (c->pressed ? RGB(255, 255, 255) : RGB(18, 26, 40));
            DrawButton(pWin->jgWinId, &r, bg, w32_to_kr(c->text, kr, sizeof(kr)), fg);
        }
        else if (c->ctrlType == 2) // STATIC
        {
            COLOR bg = Win32_ColorRefToJG(pWin->bgColor);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, bg, TRUE);
            DrawText(pWin->jgWinId, x1 + 2, y1 + (c->h - FONT_ENGLISHHEIGHT) / 2,
                     RGB(20, 24, 32), COLOR_TRANSPARENT, kr, (int)strlen(w32_to_kr(c->text, kr, sizeof(kr))));
        }
        else if (c->ctrlType == 3) // EDIT (Single-line or Multi-line!)
        {
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(255, 255, 255), TRUE);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2,
                     c->focused ? RGB(56, 152, 248) : RGB(148, 163, 184), FALSE);
            if (c->focused)
                DrawLine(pWin->jgWinId, x1 + 1, y2 - 1, x2 - 1, y2 - 1, RGB(56, 152, 248));

            if ((c->style & W32_ES_MULTILINE) && c->multiText)
            {
                int maxCols = (c->w - 14) / FONT_ENGLISHWIDTH;
                int maxRows = (c->h - 12) / (FONT_ENGLISHHEIGHT + 2);
                if (maxCols < 4) maxCols = 4;
                if (maxRows < 1) maxRows = 1;

                // Count total lines and render visible window
                const char* src = c->multiText;
                int lineStarts[256];
                int lineLens[256];
                int nLines = 0;
                int idx = 0;
                lineStarts[0] = 0;
                while (src[idx] && nLines < 255)
                {
                    int col = 0;
                    int start = idx;
                    while (src[idx] && src[idx] != '\n' && col < maxCols)
                    {
                        if (src[idx] != '\r') col++;
                        idx++;
                    }
                    lineStarts[nLines] = start;
                    lineLens[nLines] = idx - start;
                    if (src[idx] == '\n') idx++;
                    nLines++;
                }
                if (nLines == 0 || (idx > 0 && src[idx - 1] == '\n'))
                {
                    if (nLines < 255)
                    {
                        lineStarts[nLines] = idx;
                        lineLens[nLines] = 0;
                        nLines++;
                    }
                }
                int startLine = (nLines > maxRows) ? (nLines - maxRows) : 0;
                int r;
                for (r = 0; r < maxRows && (startLine + r) < nLines; r++)
                {
                    char lineBuf[128];
                    int sOff = lineStarts[startLine + r];
                    int lLen = lineLens[startLine + r];
                    int outLen = 0, k;
                    for (k = 0; k < lLen && outLen < 126; k++)
                    {
                        char ch = src[sOff + k];
                        if (ch != '\r') lineBuf[outLen++] = ch;
                    }
                    lineBuf[outLen] = '\0';
                    int ly = y1 + 6 + r * (FONT_ENGLISHHEIGHT + 2);
                    if (outLen > 0)
                        DrawText(pWin->jgWinId, x1 + 6, ly, RGB(15, 18, 24), RGB(255, 255, 255), lineBuf, outLen);
                    // Draw blinking-style caret at end of last line when focused
                    if (c->focused && (startLine + r) == (nLines - 1))
                    {
                        int cx = x1 + 6 + outLen * FONT_ENGLISHWIDTH;
                        if (cx < x2 - 4)
                            DrawRect(pWin->jgWinId, cx, ly, cx + 1, ly + FONT_ENGLISHHEIGHT - 1, RGB(0, 120, 215), TRUE);
                    }
                }
            }
            else
            {
                DrawText(pWin->jgWinId, x1 + 6, y1 + (c->h - FONT_ENGLISHHEIGHT) / 2,
                         RGB(15, 18, 24), RGB(255, 255, 255), c->text, (int)strlen(c->text));
            }
        }
        else if (c->ctrlType == 4) // LISTBOX
        {
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(255, 255, 255), TRUE);
            DrawRect(pWin->jgWinId, x1, y1, x2, y2, RGB(130, 140, 155), FALSE);
            int rowH = 20;
            int maxRows = (c->h - 4) / rowH;
            int r;
            for (r = 0; r < c->lbCount && r < maxRows; r++)
            {
                int ry1 = y1 + 2 + r * rowH;
                int ry2 = ry1 + rowH - 1;
                BOOL sel = (r == c->lbSelected);
                COLOR bg = sel ? RGB(0, 120, 215) : RGB(255, 255, 255);
                COLOR fg = sel ? RGB(255, 255, 255) : RGB(20, 24, 32);
                DrawRect(pWin->jgWinId, x1 + 2, ry1, x2 - 2, ry2, bg, TRUE);
                int len = (int)strlen(w32_to_kr(c->lbItems[r], kr, sizeof(kr)));
                if (len > (c->w - 8) / FONT_ENGLISHWIDTH) len = (c->w - 8) / FONT_ENGLISHWIDTH;
                DrawText(pWin->jgWinId, x1 + 6, ry1 + 2, fg, bg, kr, len);
            }
        }
    }
}

// ============================================================================
// GDI32.DLL Implementations (Full Offscreen Bitmap / Memory DC + Shapes)
// ============================================================================
static W32_HGDIOBJ WIN32_ABI w32_GetStockObject(int i)
{
    return (W32_HGDIOBJ)(H_STOCK_BASE + (QWORD)(i & 0xFF));
}

static W32_HBRUSH WIN32_ABI w32_CreateSolidBrush(W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++)
    {
        if (!pProc->gdiObjs[i].used)
        {
            pProc->gdiObjs[i].used = TRUE;
            pProc->gdiObjs[i].objType = 1;
            pProc->gdiObjs[i].colorRef = color;
            return (W32_HBRUSH)(H_GDI_BASE + (QWORD)i);
        }
    }
    return NULL;
}

static W32_HGDIOBJ WIN32_ABI w32_CreatePen(int iStyle, int cWidth, W32_COLORREF color)
{
    (void)iStyle;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++)
    {
        if (!pProc->gdiObjs[i].used)
        {
            pProc->gdiObjs[i].used = TRUE;
            pProc->gdiObjs[i].objType = 2;
            pProc->gdiObjs[i].colorRef = color;
            pProc->gdiObjs[i].penWidth = (cWidth > 0) ? cWidth : 1;
            return (W32_HGDIOBJ)(H_GDI_BASE + (QWORD)i);
        }
    }
    return NULL;
}

static W32_HGDIOBJ WIN32_ABI w32_CreateFontA(int h, int w, int esc, int ori, int wt,
                                             DWORD it, DWORD ul, DWORD so, DWORD cs,
                                             DWORD op, DWORD cp, DWORD q, DWORD paf, const char* face)
{
    (void)h;(void)w;(void)esc;(void)ori;(void)wt;(void)it;(void)ul;(void)so;
    (void)cs;(void)op;(void)cp;(void)q;(void)paf;(void)face;
    return (W32_HGDIOBJ)(H_STOCK_BASE + 16);
}

static W32_HDC WIN32_ABI w32_CreateCompatibleDC(W32_HDC hdc)
{
    (void)hdc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_DCS; i++)
    {
        if (!pProc->dcs[i].used)
        {
            MemSet(&pProc->dcs[i], 0, sizeof(WIN32_DC));
            pProc->dcs[i].used = TRUE;
            pProc->dcs[i].isMemDC = TRUE;
            pProc->dcs[i].winIdx = -1;
            pProc->dcs[i].bitmapIdx = -1;
            pProc->dcs[i].textColor = 0x00000000;
            pProc->dcs[i].bkColor = 0x00FFFFFF;
            pProc->dcs[i].bkMode = W32_OPAQUE;
            pProc->dcs[i].brushColor = 0x00FFFFFF;
            pProc->dcs[i].penColor = 0x00000000;
            pProc->dcs[i].penWidth = 1;
            return (W32_HDC)(H_HDC_BASE + (QWORD)i);
        }
    }
    return NULL;
}

static W32_BOOL WIN32_ABI w32_DeleteDC(W32_HDC hdc)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (pProc && dci >= 0) pProc->dcs[dci].used = FALSE;
    return 1;
}

static W32_HBITMAP WIN32_ABI w32_CreateCompatibleBitmap(W32_HDC hdc, int cx, int cy)
{
    (void)hdc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || cx <= 0 || cy <= 0 || cx > 8192 || cy > 8192 || cx * cy > 4096 * 2160) return NULL;

    int bi = -1, gi = -1, i;
    for (i = 0; i < WIN32_MAX_BITMAPS; i++) if (!pProc->bitmaps[i].used) { bi = i; break; }
    for (i = 0; i < WIN32_MAX_GDIOBJS; i++) if (!pProc->gdiObjs[i].used) { gi = i; break; }
    if (bi < 0 || gi < 0) return NULL;

    DWORD* px = (DWORD*)AllocateMemory((QWORD)cx * (QWORD)cy * 4ULL);
    if (!px) return NULL;
    MemSet(px, 0xFF, cx * cy * 4);

    pProc->bitmaps[bi].used = TRUE;
    pProc->bitmaps[bi].w = cx;
    pProc->bitmaps[bi].h = cy;
    pProc->bitmaps[bi].pixels = px;

    pProc->gdiObjs[gi].used = TRUE;
    pProc->gdiObjs[gi].objType = 3;
    pProc->gdiObjs[gi].bitmapIdx = bi;
    return (W32_HBITMAP)(H_GDI_BASE + (QWORD)gi);
}

static W32_HBITMAP WIN32_ABI w32_CreateDIBSection(W32_HDC hdc, const W32_BITMAPINFO* pbmi,
                                                  W32_UINT usage, void** ppvBits,
                                                  W32_HANDLE hSec, DWORD off)
{
    (void)usage; (void)hSec; (void)off;
    if (!pbmi) return NULL;
    int w = pbmi->bmiHeader.biWidth;
    int h = pbmi->bmiHeader.biHeight;
    if (h < 0) h = -h;
    W32_HBITMAP hbm = w32_CreateCompatibleBitmap(hdc, w, h);
    if (hbm && ppvBits)
    {
        WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
        int gi = (int)((QWORD)hbm - H_GDI_BASE);
        *ppvBits = pProc->bitmaps[pProc->gdiObjs[gi].bitmapIdx].pixels;
    }
    return hbm;
}

static W32_HGDIOBJ WIN32_ABI w32_SelectObject(W32_HDC hdc, W32_HGDIOBJ hObj)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !pProc->dcs[dci].used) return NULL;
    WIN32_DC* dc = &pProc->dcs[dci];

    QWORD v = (QWORD)hObj;
    if (v >= H_STOCK_BASE && v < H_STOCK_BASE + 32)
    {
        int stock = (int)(v - H_STOCK_BASE);
        if (stock == W32_WHITE_BRUSH)      { dc->brushColor = 0x00FFFFFF; dc->hasNullBrush = FALSE; }
        else if (stock == W32_LTGRAY_BRUSH){ dc->brushColor = 0x00C0C0C0; dc->hasNullBrush = FALSE; }
        else if (stock == W32_GRAY_BRUSH)  { dc->brushColor = 0x00808080; dc->hasNullBrush = FALSE; }
        else if (stock == W32_DKGRAY_BRUSH){ dc->brushColor = 0x00404040; dc->hasNullBrush = FALSE; }
        else if (stock == W32_BLACK_BRUSH) { dc->brushColor = 0x00000000; dc->hasNullBrush = FALSE; }
        else if (stock == W32_NULL_BRUSH)  { dc->hasNullBrush = TRUE; }
        else if (stock == W32_WHITE_PEN)   { dc->penColor = 0x00FFFFFF; dc->hasNullPen = FALSE; }
        else if (stock == W32_BLACK_PEN)   { dc->penColor = 0x00000000; dc->hasNullPen = FALSE; }
        return hObj;
    }
    if (v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
    {
        int gi = (int)(v - H_GDI_BASE);
        if (pProc->gdiObjs[gi].used)
        {
            if (pProc->gdiObjs[gi].objType == 1)
            {
                dc->brushColor = pProc->gdiObjs[gi].colorRef;
                dc->hasNullBrush = FALSE;
            }
            else if (pProc->gdiObjs[gi].objType == 2)
            {
                dc->penColor = pProc->gdiObjs[gi].colorRef;
                dc->penWidth = pProc->gdiObjs[gi].penWidth;
                dc->hasNullPen = FALSE;
            }
            else if (pProc->gdiObjs[gi].objType == 3)
            {
                dc->bitmapIdx = pProc->gdiObjs[gi].bitmapIdx;
            }
        }
    }
    return hObj;
}

static W32_BOOL WIN32_ABI w32_DeleteObject(W32_HGDIOBJ hObj)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    QWORD v = (QWORD)hObj;
    if (pProc && v >= H_GDI_BASE && v < H_GDI_BASE + WIN32_MAX_GDIOBJS)
    {
        int gi = (int)(v - H_GDI_BASE);
        if (pProc->gdiObjs[gi].used && pProc->gdiObjs[gi].objType == 3)
        {
            int bi = pProc->gdiObjs[gi].bitmapIdx;
            if (bi >= 0 && bi < WIN32_MAX_BITMAPS && pProc->bitmaps[bi].used)
            {
                if (pProc->bitmaps[bi].pixels) FreeMemory(pProc->bitmaps[bi].pixels);
                pProc->bitmaps[bi].pixels = NULL;
                pProc->bitmaps[bi].used = FALSE;
            }
        }
        pProc->gdiObjs[gi].used = FALSE;
    }
    return 1;
}

static int gs_lastSubBltDci = -1;

static W32_BOOL WIN32_ABI w32_BitBlt(W32_HDC hdcDst, int x, int y, int cx, int cy,
                                     W32_HDC hdcSrc, int x1, int y1, DWORD rop)
{
    (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dDst = hdc_to_idx(hdcDst);
    int dSrc = hdc_to_idx(hdcSrc);
    if (!pProc || dDst < 0 || dSrc < 0) return 0;
    WIN32_DC* dst = &pProc->dcs[dDst];
    WIN32_DC* src = &pProc->dcs[dSrc];
    if (!src->used || !dst->used || (!dst->isMemDC && dst->winIdx < 0)) return 0;
    if (!src->isMemDC && src->winIdx < 0)
    {
        if ((rop & ~0x40000000U) != 0x00CC0020U || !dst->isMemDC ||
            dst->bitmapIdx < 0 || dst->bitmapIdx >= WIN32_MAX_BITMAPS) return 0;
        WIN32_BITMAP* bm = &pProc->bitmaps[dst->bitmapIdx];
        if (!bm->used || !bm->pixels || x < 0 || y < 0 || cx <= 0 || cy <= 0 ||
            x >= bm->w || y >= bm->h || cx > bm->w - x || cy > bm->h - y) return 0;
        return CopyScreenRectangle(bm->pixels + (QWORD)y * bm->w + x, bm->w, x1, y1, cx, cy);
    }
    if (!src->isMemDC || src->bitmapIdx < 0) return 0;
    WIN32_BITMAP* sbm = &pProc->bitmaps[src->bitmapIdx];
    if (!sbm->used || !sbm->pixels) return 0;

    if (!dst->isMemDC)
    {
        WIN32_WINDOW* pWin = &pProc->windows[dst->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return 0;
        if (x1 == 0 && y1 == 0 && cx == sbm->w && cy == sbm->h)
        {
            BitBlt(pWin->jgWinId, x, WINDOW_TITLEBAR_HEIGHT + y, (COLOR*)sbm->pixels, cx, cy);
        }
        else
        {
            WINDOW* pstWindow = GetWindowWithWindowLock(pWin->jgWinId);
            if (pstWindow)
            {
                int winW = pstWindow->stArea.iX2 - pstWindow->stArea.iX1 + 1;
                int winH = pstWindow->stArea.iY2 - pstWindow->stArea.iY1 + 1;
                for (int row = 0; row < cy; row++)
                {
                    int sy = y1 + row;
                    int dy = WINDOW_TITLEBAR_HEIGHT + y + row;
                    if (sy < 0 || sy >= sbm->h || dy < 0 || dy >= winH) continue;
                    int sx = x1, dx = x, w = cx;
                    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
                    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
                    if (sx + w > sbm->w) w = sbm->w - sx;
                    if (dx + w > winW)   w = winW - dx;
                    if (w > 0)
                    {
                        MemCpy(pstWindow->pstWindowBuffer + (QWORD)dy * (QWORD)winW + dx,
                               sbm->pixels + (QWORD)sy * (QWORD)sbm->w + sx,
                               (QWORD)w * sizeof(COLOR));
                    }
                }
                Unlock(&pstWindow->stLock);
                RECT dirtyArea;
                dirtyArea.iX1 = x;
                dirtyArea.iY1 = WINDOW_TITLEBAR_HEIGHT + y;
                dirtyArea.iX2 = x + cx - 1;
                dirtyArea.iY2 = WINDOW_TITLEBAR_HEIGHT + y + cy - 1;
                UpdateScreenByWindowArea(pWin->jgWinId, &dirtyArea);
                gs_lastSubBltDci = dDst;
            }
        }
        return 1;
    }
    else if (dst->bitmapIdx >= 0)
    {
        WIN32_BITMAP* dbm = &pProc->bitmaps[dst->bitmapIdx];
        if (!dbm->used || !dbm->pixels) return 0;
        int sx = x1, sy = y1, dx = x, dy = y, w = cx, h = cy;
        if (sx < 0) { w += sx; dx -= sx; sx = 0; }
        if (dx < 0) { w += dx; sx -= dx; dx = 0; }
        if (sy < 0) { h += sy; dy -= sy; sy = 0; }
        if (dy < 0) { h += dy; sy -= dy; dy = 0; }
        if (sx + w > sbm->w) w = sbm->w - sx;
        if (dx + w > dbm->w) w = dbm->w - dx;
        if (sy + h > sbm->h) h = sbm->h - sy;
        if (dy + h > dbm->h) h = dbm->h - dy;
        if (w > 0 && h > 0)
        {
            I915_KBL_API_CopyRect32(dbm->pixels, (DWORD)dbm->w * 4U, (WORD)dx, (WORD)dy,
                                    sbm->pixels, (DWORD)sbm->w * 4U, (WORD)sx, (WORD)sy,
                                    (WORD)w, (WORD)h);
        }
        return 1;
    }
    return 0;
}

static W32_BOOL WIN32_ABI w32_StretchBlt(W32_HDC hdcDst, int dx, int dy, int dw, int dh,
                                         W32_HDC hdcSrc, int sx, int sy, int sw, int sh, DWORD rop)
{
    (void)rop;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0;
    if (dw == sw && dh == sh) return w32_BitBlt(hdcDst, dx, dy, dw, dh, hdcSrc, sx, sy, rop);
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dDst = hdc_to_idx(hdcDst), dSrc = hdc_to_idx(hdcSrc);
    if (!pProc || dDst < 0 || dSrc < 0) return 0;
    WIN32_DC* dst = &pProc->dcs[dDst];
    WIN32_DC* src = &pProc->dcs[dSrc];
    if (!src->isMemDC || src->bitmapIdx < 0) return 0;
    WIN32_BITMAP* sbm = &pProc->bitmaps[src->bitmapIdx];
    int r, c;
    for (r = 0; r < dh; r++)
    {
        int py = sy + (r * sh) / dh;
        if (py < 0 || py >= sbm->h) continue;
        for (c = 0; c < dw; c++)
        {
            int px = sx + (c * sw) / dw;
            if (px < 0 || px >= sbm->w) continue;
            dc_put_pixel(pProc, dst, dx + c, dy + r, sbm->pixels[py * sbm->w + px]);
        }
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_PatBlt(W32_HDC hdc, int x, int y, int w, int h, DWORD rop)
{
    (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    dc_fill_rect(pProc, &pProc->dcs[dci], x, y, x + w - 1, y + h - 1,
                 Win32_ColorRefToJG(pProc->dcs[dci].brushColor));
    return 1;
}

static W32_COLORREF WIN32_ABI w32_SetTextColor(W32_HDC hdc, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    W32_COLORREF prev = pProc->dcs[dci].textColor;
    pProc->dcs[dci].textColor = color;
    return prev;
}

static W32_COLORREF WIN32_ABI w32_SetBkColor(W32_HDC hdc, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    W32_COLORREF prev = pProc->dcs[dci].bkColor;
    pProc->dcs[dci].bkColor = color;
    return prev;
}

static int WIN32_ABI w32_SetBkMode(W32_HDC hdc, int mode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return W32_OPAQUE;
    int prev = pProc->dcs[dci].bkMode;
    pProc->dcs[dci].bkMode = mode;
    return prev;
}

static W32_BOOL WIN32_ABI w32_TextOutA(W32_HDC hdc, int x, int y, const char* lpStr, int c)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lpStr || c <= 0) return 0;
    dc_draw_text(pProc, &pProc->dcs[dci], x, y, lpStr, c);
    return 1;
}

static int dc_measure_text_width(const char* str, int len)
{
    if (!str || len <= 0) return 0;
    int px = 0;
    for (int i = 0; i < len && str[i]; i++)
    {
        unsigned char ch = (unsigned char)str[i];
        if (ch < 0x80u)
        {
            px += FONT_ENGLISHWIDTH;
        }
        else if ((ch & 0xF0u) == 0xE0u && i + 2 < len &&
                 ((BYTE)str[i + 1] & 0xC0u) == 0x80u &&
                 ((BYTE)str[i + 2] & 0xC0u) == 0x80u)
        {
            DWORD cpVal = ((DWORD)(ch & 0x0Fu) << 12) |
                          ((DWORD)((BYTE)str[i + 1] & 0x3Fu) << 6) |
                          (DWORD)((BYTE)str[i + 2] & 0x3Fu);
            px += jg_ucs_to_euckr(cpVal) ? FONT_HANGULWIDTH : FONT_ENGLISHWIDTH;
            i += 2;
        }
        else if ((ch & 0xE0u) == 0xC0u && i + 1 < len)
        {
            px += FONT_ENGLISHWIDTH;
            i += 1;
        }
        else if (ch >= 0xA4 && ch <= 0xC8 && i + 1 < len)
        {
            px += FONT_HANGULWIDTH;
            i += 1;
        }
        else
        {
            px += FONT_ENGLISHWIDTH;
        }
    }
    return px;
}

static W32_BOOL WIN32_ABI w32_TextOutW(W32_HDC hdc, int x, int y, const W32_WCHAR* lpStr, int c)
{
    if (!lpStr) return 0;
    W32_WCHAR tmpW[512];
    int len = 0;
    if (c < 0) { while (lpStr[len]) len++; } else len = c;
    int n = (len < 511) ? len : 511;
    for (int i = 0; i < n; i++) tmpW[i] = lpStr[i];
    tmpW[n] = 0;
    char buf[1024];
    Win32_WideToAscii(tmpW, buf, sizeof(buf));
    return w32_TextOutA(hdc, x, y, buf, (int)strlen(buf));
}

static W32_BOOL WIN32_ABI w32_GetTextExtentPoint32A(W32_HDC hdc, const char* lpStr, int c, W32_SIZE* psizl)
{
    (void)hdc;
    if (!psizl) return 0;
    int len = (c >= 0) ? c : (lpStr ? (int)strlen(lpStr) : 0);
    psizl->cx = dc_measure_text_width(lpStr, len);
    psizl->cy = FONT_ENGLISHHEIGHT;
    return 1;
}

static W32_BOOL WIN32_ABI w32_Rectangle(W32_HDC hdc, int left, int top, int right, int bottom)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    if (!dc->hasNullBrush)
        dc_fill_rect(pProc, dc, left, top, right - 1, bottom - 1, Win32_ColorRefToJG(dc->brushColor));
    if (!dc->hasNullPen)
    {
        COLOR pc = Win32_ColorRefToJG(dc->penColor);
        dc_draw_line(pProc, dc, left, top, right - 1, top, pc, 1);
        dc_draw_line(pProc, dc, right - 1, top, right - 1, bottom - 1, pc, 1);
        dc_draw_line(pProc, dc, right - 1, bottom - 1, left, bottom - 1, pc, 1);
        dc_draw_line(pProc, dc, left, bottom - 1, left, top, pc, 1);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_RoundRect(W32_HDC hdc, int l, int t, int r, int b, int rw, int rh)
{
    (void)rw; (void)rh;
    return w32_Rectangle(hdc, l, t, r, b);
}

static W32_BOOL WIN32_ABI w32_Ellipse(W32_HDC hdc, int left, int top, int right, int bottom)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    int cx = (left + right) / 2;
    int cy = (top + bottom) / 2;
    int rx = (right - left) / 2;
    int ry = (bottom - top) / 2;
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
    COLOR bc = Win32_ColorRefToJG(dc->brushColor);
    COLOR pc = Win32_ColorRefToJG(dc->penColor);
    int y, x;
    long long rx2 = (long long)rx * rx;
    long long ry2 = (long long)ry * ry;
    long long lim = rx2 * ry2;
    for (y = -ry; y <= ry; y++)
    {
        for (x = -rx; x <= rx; x++)
        {
            long long d = (long long)x * x * ry2 + (long long)y * y * rx2;
            if (d <= lim)
            {
                if (!dc->hasNullBrush)
                    dc_put_pixel(pProc, dc, cx + x, cy + y, bc);
                if (!dc->hasNullPen && d >= (lim * 7) / 10)
                    dc_put_pixel(pProc, dc, cx + x, cy + y, pc);
            }
        }
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_MoveToEx(W32_HDC hdc, int x, int y, W32_POINT* lpPrev)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    if (lpPrev) { lpPrev->x = pProc->dcs[dci].penX; lpPrev->y = pProc->dcs[dci].penY; }
    pProc->dcs[dci].penX = x;
    pProc->dcs[dci].penY = y;
    return 1;
}

static W32_BOOL WIN32_ABI w32_LineTo(W32_HDC hdc, int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    dc_draw_line(pProc, dc, dc->penX, dc->penY, x, y, Win32_ColorRefToJG(dc->penColor), dc->penWidth);
    dc->penX = x;
    dc->penY = y;
    return 1;
}

static W32_BOOL WIN32_ABI w32_Polyline(W32_HDC hdc, const W32_POINT* apt, int cpt)
{
    if (!apt || cpt < 2) return 0;
    w32_MoveToEx(hdc, apt[0].x, apt[0].y, NULL);
    int i;
    for (i = 1; i < cpt; i++) w32_LineTo(hdc, apt[i].x, apt[i].y);
    return 1;
}

static W32_BOOL WIN32_ABI w32_Polygon(W32_HDC hdc, const W32_POINT* apt, int cpt)
{
    if (!apt || cpt < 3) return 0;
    w32_Polyline(hdc, apt, cpt);
    w32_LineTo(hdc, apt[0].x, apt[0].y);
    return 1;
}

static W32_COLORREF WIN32_ABI w32_SetPixel(W32_HDC hdc, int x, int y, W32_COLORREF color)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return color;
    dc_put_pixel(pProc, &pProc->dcs[dci], x, y, Win32_ColorRefToJG(color));
    return color;
}

static W32_COLORREF WIN32_ABI w32_GetPixel(W32_HDC hdc, int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0) return 0;
    COLOR c = dc_get_pixel(pProc, &pProc->dcs[dci], x, y);
    BYTE r = (BYTE)((c >> 16) & 0xFF), g = (BYTE)((c >> 8) & 0xFF), b = (BYTE)(c & 0xFF);
    return (DWORD)r | ((DWORD)g << 8) | ((DWORD)b << 16);
}

// ============================================================================
// USER32.DLL Implementations (Full Controls, Unicode *W, Capture, Keyboard)
// ============================================================================
static WORD WIN32_ABI w32_RegisterClassA(const W32_WNDCLASSA* lpWC)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpWC || !lpWC->lpszClassName) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_CLASSES; i++)
    {
        if (!pProc->classes[i].used)
        {
            pProc->classes[i].used = TRUE;
            g_strncpy(pProc->classes[i].className, lpWC->lpszClassName, 64);
            pProc->classes[i].lpfnWndProc = lpWC->lpfnWndProc;
            pProc->classes[i].hbrBackground = lpWC->hbrBackground;
            return (WORD)(i + 1);
        }
    }
    return 0;
}

static WORD WIN32_ABI w32_RegisterClassW(const W32_WNDCLASSW* lpWC)
{
    if (!lpWC || !lpWC->lpszClassName) return 0;
    char cls[64];
    Win32_WideToAscii(lpWC->lpszClassName, cls, sizeof(cls));
    W32_WNDCLASSA a;
    MemSet(&a, 0, sizeof(a));
    a.style = lpWC->style; a.lpfnWndProc = lpWC->lpfnWndProc;
    a.hInstance = lpWC->hInstance; a.hbrBackground = lpWC->hbrBackground;
    a.lpszClassName = cls;
    return w32_RegisterClassA(&a);
}

static WORD WIN32_ABI w32_RegisterClassExA(const W32_WNDCLASSEXA* lpWC)
{
    if (!lpWC) return 0;
    W32_WNDCLASSA wc;
    MemSet(&wc, 0, sizeof(wc));
    wc.style = lpWC->style; wc.lpfnWndProc = lpWC->lpfnWndProc;
    wc.hInstance = lpWC->hInstance; wc.hbrBackground = lpWC->hbrBackground;
    wc.lpszClassName = lpWC->lpszClassName;
    return w32_RegisterClassA(&wc);
}

static WORD WIN32_ABI w32_RegisterClassExW(const W32_WNDCLASSEXW* lpWC)
{
    if (!lpWC || !lpWC->lpszClassName) return 0;
    char cls[64];
    Win32_WideToAscii(lpWC->lpszClassName, cls, sizeof(cls));
    W32_WNDCLASSA wc;
    MemSet(&wc, 0, sizeof(wc));
    wc.style = lpWC->style; wc.lpfnWndProc = lpWC->lpfnWndProc;
    wc.hInstance = lpWC->hInstance; wc.hbrBackground = lpWC->hbrBackground;
    wc.lpszClassName = cls;
    return w32_RegisterClassA(&wc);
}

static W32_LRESULT WIN32_ABI w32_DefWindowProcA(W32_HWND hwnd, W32_UINT msg,
                                                W32_WPARAM wParam, W32_LPARAM lParam);

static W32_LRESULT invoke_wndproc(WIN32_PROCESS* pProc, W32_WNDPROC fn, W32_HWND hwnd,
                                  W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam)
{
    if (!fn) return 0;
    if (pProc && pProc->isPE32 && fn != w32_DefWindowProcA)
        return WoW64_CallWndProc32((DWORD)(QWORD)fn, hwnd, msg, wParam, lParam);
    return fn(hwnd, msg, wParam, lParam);
}

static W32_LRESULT WIN32_ABI w32_DefWindowProcA(W32_HWND hwnd, W32_UINT msg,
                                                W32_WPARAM wParam, W32_LPARAM lParam)
{
    (void)wParam; (void)lParam;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;

    if (msg == W32_WM_CLOSE)
    {
        WIN32_WINDOW* pWin = &pProc->windows[wi];
        if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_DESTROY, 0, 0);
        if (!pWin->isChild && pWin->jgWinId != WINDOW_INVALIDID)
        {
            DeleteWindow(pWin->jgWinId);
            pWin->jgWinId = WINDOW_INVALIDID;
        }
        pWin->used = FALSE;
        return 0;
    }
    return 0;
}

// Smallest window for PPSSPP: twice the PSP picture (480x272) and the two bars of the program
#define PSP_MIN_W   (960 + 16 + 4)
#define PSP_MIN_H   (544 + 72 + WINDOW_TITLEBAR_HEIGHT + 2)

static W32_HWND WIN32_ABI w32_CreateWindowExA(DWORD dwExStyle, const char* lpClassName,
                                              const char* lpWindowName, DWORD dwStyle,
                                              int x, int y, int w, int h,
                                              W32_HWND hParent, W32_HMENU hMenu,
                                              W32_HINSTANCE hInst, void* lpParam)
{
    (void)dwExStyle; (void)hInst;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpClassName) return NULL;

    int wi = -1, i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++) if (!pProc->windows[i].used) { wi = i; break; }
    if (wi < 0) return NULL;

    int ctrlType = 0;
    if (g_stricmp(lpClassName, "BUTTON") == 0)       ctrlType = 1;
    else if (g_stricmp(lpClassName, "STATIC") == 0)  ctrlType = 2;
    else if (g_stricmp(lpClassName, "EDIT") == 0)    ctrlType = 3;
    else if (g_stricmp(lpClassName, "LISTBOX") == 0) ctrlType = 4;

    if (ctrlType != 0 && hParent != NULL)
    {
        int pi = hwnd_to_idx(hParent);
        if (pi < 0 || !pProc->windows[pi].used) return NULL;

        int ci = -1;
        for (i = 0; i < WIN32_MAX_CONTROLS; i++) if (!pProc->controls[i].used) { ci = i; break; }
        if (ci < 0) return NULL;

        WIN32_CONTROL* c = &pProc->controls[ci];
        MemSet(c, 0, sizeof(WIN32_CONTROL));
        c->used = TRUE;
        c->ctrlType = ctrlType;
        c->ctrlId = (int)(QWORD)hMenu;
        c->style = dwStyle;
        c->x = x; c->y = y; c->w = w; c->h = h;
        c->parentIdx = pi;
        c->lbSelected = -1;
        g_strncpy(c->text, lpWindowName ? lpWindowName : "", sizeof(c->text));

        if (ctrlType == 3 && (dwStyle & W32_ES_MULTILINE))
        {
            c->multiText = (char*)AllocateMemory(WIN32_EDIT_MAX_BYTES);
            if (c->multiText)
            {
                MemSet(c->multiText, 0, WIN32_EDIT_MAX_BYTES);
                if (lpWindowName) g_strncpy(c->multiText, lpWindowName, WIN32_EDIT_MAX_BYTES);
            }
            c->focused = TRUE; // auto-focus primary multiline editor (like Notepad!)
        }

        WIN32_WINDOW* pW = &pProc->windows[wi];
        MemSet(pW, 0, sizeof(WIN32_WINDOW));
        pW->used = TRUE; pW->isChild = TRUE; pW->ctrlIdx = ci; pW->jgWinId = WINDOW_INVALIDID;
        pProc->windows[pi].needsPaint = TRUE;
        return idx_to_hwnd(wi);
    }

    W32_WNDPROC wndProc = w32_DefWindowProcA;
    DWORD bgCol = 0x00F4F2F0;
    for (i = 0; i < WIN32_MAX_CLASSES; i++)
    {
        if (pProc->classes[i].used && g_stricmp(pProc->classes[i].className, lpClassName) == 0)
        {
            if (pProc->classes[i].lpfnWndProc) wndProc = pProc->classes[i].lpfnWndProc;
            bgCol = resolve_brush_color(pProc, pProc->classes[i].hbrBackground, bgCol);
            break;
        }
    }

    RECT stScreen;
    GetScreenArea(&stScreen);
    int sw = GetRectangleWidth(&stScreen), sh = GetRectangleHeight(&stScreen);
    if (w == W32_CW_USEDEFAULT || w <= 0) w = 520;
    if (h == W32_CW_USEDEFAULT || h <= 0) h = 380;
    if (x == W32_CW_USEDEFAULT) x = (sw - w) / 2;
    if (y == W32_CW_USEDEFAULT) y = (sh - h) / 2;
    if (lpWindowName && strncmp(lpWindowName, "JG PPSSPP", 9) == 0 && w < PSP_MIN_W && h < PSP_MIN_H &&
        sw >= PSP_MIN_W + 40 && sh >= PSP_MIN_H + 60)
    {
        w = PSP_MIN_W; h = PSP_MIN_H;
        x = (sw - w) / 2; y = (sh - h - 32) / 2;
    }
    if (x < 10) x = 10;
    if (y < 10) y = 10;

    WIN32_WINDOW* pWin = &pProc->windows[wi];
    MemSet(pWin, 0, sizeof(WIN32_WINDOW));
    pWin->used = TRUE; pWin->isChild = FALSE; pWin->wndProc = wndProc;
    pWin->x = x; pWin->y = y; pWin->w = w; pWin->h = h;
    pWin->clientW = w - 4; pWin->clientH = h - WINDOW_TITLEBAR_HEIGHT - 2;
    pWin->bgColor = bgCol;
    pWin->style = dwStyle;
    pWin->visible = (dwStyle & W32_WS_VISIBLE) ? TRUE : FALSE;
    pWin->needsPaint = TRUE;
    g_strncpy(pWin->title, lpWindowName ? lpWindowName : "Win32 Application", sizeof(pWin->title));

    char title[W32_TITLE_BUF];
    pWin->jgWinId = CreateWindow(x, y, w, h, WINDOW_FLAGS_DEFAULT, w32_to_kr(pWin->title, title, sizeof(title)));
    if (pWin->jgWinId == WINDOW_INVALIDID) { pWin->used = FALSE; return NULL; }

    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, w - 3, h - 3, Win32_ColorRefToJG(pWin->bgColor), TRUE);
    W32_HWND hwnd = idx_to_hwnd(wi);
    pProc->activeHwnd = hwnd;
    if (pWin->wndProc && pProc->isPE32)
    {
        // lpParam is the CREATESTRUCT of the 32-bit program (WoW64Gui.c)
        W32_LRESULT made = invoke_wndproc(pProc, pWin->wndProc, hwnd, 0x81, 0, (W32_LPARAM)lpParam);
        if (made && pWin->used) made = invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_CREATE, 0, (W32_LPARAM)lpParam) != -1;
        if (!pWin->used) return NULL;
        if (!made)
        {
            DeleteWindow(pWin->jgWinId);
            pWin->used = FALSE;
            return NULL;
        }
        // Windows are created hidden unless WS_VISIBLE is given
        if (!pWin->visible) return hwnd;
    }
    else if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_CREATE, 0, 0);
    Win32_DrawWindowControls(pProc, wi);
    ShowWindow(pWin->jgWinId, TRUE);
    return hwnd;
}

static W32_HWND WIN32_ABI w32_CreateWindowExW(DWORD ex, const W32_WCHAR* clsW, const W32_WCHAR* nameW,
                                              DWORD style, int x, int y, int w, int h,
                                              W32_HWND par, W32_HMENU menu, W32_HINSTANCE inst, void* param)
{
    char cls[64], name[128];
    Win32_WideToAscii(clsW, cls, sizeof(cls));
    Win32_WideToAscii(nameW, name, sizeof(name));
    return w32_CreateWindowExA(ex, cls, name, style, x, y, w, h, par, menu, inst, param);
}

static W32_BOOL WIN32_ABI w32_ShowWindow(W32_HWND hwnd, int nCmdShow)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (!pWin->isChild && pWin->jgWinId != WINDOW_INVALIDID)
    {
        pWin->visible = (nCmdShow != 0);
        pWin->needsPaint = TRUE;
        ShowWindow(pWin->jgWinId, pWin->visible);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_UpdateWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (!pWin->isChild && pWin->needsPaint && pWin->wndProc)
    {
        pWin->needsPaint = FALSE;
        invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_PAINT, 0, 0);
        Win32_DrawWindowControls(pProc, wi);
        if (pWin->jgWinId != WINDOW_INVALIDID) UpdateScreenByID(pWin->jgWinId);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_DestroyWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->wndProc) invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_DESTROY, 0, 0);
    if (!pWin->isChild && pWin->jgWinId != WINDOW_INVALIDID)
    {
        DeleteWindow(pWin->jgWinId);
        pWin->jgWinId = WINDOW_INVALIDID;
    }
    pWin->used = FALSE;
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetWindowTextA(W32_HWND hwnd, const char* lpText)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        if (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText)
            g_strncpy(c->multiText, lpText ? lpText : "", WIN32_EDIT_MAX_BYTES);
        else
            g_strncpy(c->text, lpText ? lpText : "", sizeof(c->text));
        if (c->parentIdx >= 0 && c->parentIdx < WIN32_MAX_WINDOWS &&
            pProc->windows[c->parentIdx].used &&
            pProc->windows[c->parentIdx].jgWinId != WINDOW_INVALIDID)
        {
            Win32_DrawWindowControls(pProc, c->parentIdx);
            UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
        }
    }
    else
    {
        char title[W32_TITLE_BUF];
        g_strncpy(pWin->title, lpText ? lpText : "", sizeof(pWin->title));
        DrawWindowTitle(pWin->jgWinId, w32_to_kr(pWin->title, title, sizeof(title)), TRUE);
        UpdateScreenByID(pWin->jgWinId);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetWindowTextW(W32_HWND hwnd, const W32_WCHAR* lpText)
{
    char buf[256];
    Win32_WideToAscii(lpText, buf, sizeof(buf));
    return w32_SetWindowTextA(hwnd, buf);
}

static int WIN32_ABI w32_GetWindowTextA(W32_HWND hwnd, char* lpBuf, int nMax)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpBuf || nMax <= 0) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    const char* src;
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        src = (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText) ? c->multiText : c->text;
    }
    else src = pWin->title;
    g_strncpy(lpBuf, src, nMax);
    return (int)strlen(lpBuf);
}

static int WIN32_ABI w32_GetWindowTextW(W32_HWND hwnd, W32_WCHAR* lpBuf, int nMax)
{
    char tmp[256];
    int n = w32_GetWindowTextA(hwnd, tmp, sizeof(tmp));
    Win32_AsciiToWide(tmp, lpBuf, nMax);
    return (n < nMax) ? n : (nMax - 1);
}

static int WIN32_ABI w32_GetWindowTextLengthA(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        const char* s = (c->ctrlType == 3 && (c->style & W32_ES_MULTILINE) && c->multiText) ? c->multiText : c->text;
        return (int)strlen(s);
    }
    return (int)strlen(pWin->title);
}

static W32_HWND WIN32_ABI w32_GetDlgItem(W32_HWND hDlg, int nID)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int pi = hwnd_to_idx(hDlg);
    if (!pProc || pi < 0) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
    {
        if (pProc->windows[i].used && pProc->windows[i].isChild)
        {
            WIN32_CONTROL* c = &pProc->controls[pProc->windows[i].ctrlIdx];
            if (c->parentIdx == pi && c->ctrlId == nID)
                return idx_to_hwnd(i);
        }
    }
    return NULL;
}

static W32_BOOL WIN32_ABI w32_SetDlgItemTextA(W32_HWND hDlg, int nID, const char* lpText)
{
    return w32_SetWindowTextA(w32_GetDlgItem(hDlg, nID), lpText);
}

static W32_UINT WIN32_ABI w32_GetDlgItemTextA(W32_HWND hDlg, int nID, char* lpBuf, int nMax)
{
    return (W32_UINT)w32_GetWindowTextA(w32_GetDlgItem(hDlg, nID), lpBuf, nMax);
}

static W32_BOOL WIN32_ABI w32_EnableWindow(W32_HWND hwnd, W32_BOOL bEnable)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    if (pProc->windows[wi].isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pProc->windows[wi].ctrlIdx];
        c->disabled = !bEnable;
        Win32_DrawWindowControls(pProc, c->parentIdx);
        UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_MoveWindow(W32_HWND hwnd, int x, int y, int w, int h, W32_BOOL bRepaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        c->x = x; c->y = y; c->w = w; c->h = h;
        if (bRepaint)
        {
            Win32_DrawWindowControls(pProc, c->parentIdx);
            UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
        }
    }
    else if (w > 4 && h > WINDOW_TITLEBAR_HEIGHT + 2 && (w != pWin->w || h != pWin->h))
    {
        if (!resize_top_window(pWin, x, y, w, h)) return 0;
        if (pWin->wndProc)
            invoke_wndproc(pProc, pWin->wndProc, hwnd, W32_WM_SIZE, 0,
                           (W32_LPARAM)(((pWin->clientH & 0xFFFF) << 16) | (pWin->clientW & 0xFFFF)));
        if (bRepaint) pWin->needsPaint = TRUE;
    }
    else
    {
        pWin->x = x; pWin->y = y;
        MoveWindow(pWin->jgWinId, x, y);
    }
    return 1;
}

// The user may change the size of this window (title buttons, lower right corner). The program gets WM_SIZE.
static W32_BOOL WIN32_ABI w32_JG_SetResizable(W32_HWND hwnd, int minClientW, int minClientH)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(Win32_GetCurrentProcess(), hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    SetWindowResizable(pWin->jgWinId, minClientW + 4, minClientH + WINDOW_TITLEBAR_HEIGHT + 2);
    UpdateScreenByID(pWin->jgWinId);
    return 1;
}

// A message in the corner of the screen. A click brings the window to the front.
static W32_BOOL WIN32_ABI w32_JG_Notify(W32_HWND hwnd, const char* title, const char* text)
{
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(Win32_GetCurrentProcess(), hwnd);
    if (!title || !text) return 0;
    Notify_Post(title, text, NULL, pWin && !pWin->isChild ? pWin->jgWinId : WINDOW_INVALIDID);
    return 1;
}

static W32_BOOL WIN32_ABI w32_GetClientRect(W32_HWND hwnd, W32_RECT* lpRect)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpRect) return 0;
    lpRect->left = 0; lpRect->top = 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) { lpRect->right = pProc->fsW; lpRect->bottom = pProc->fsH; return 1; }
    lpRect->right = pProc->windows[wi].clientW;
    lpRect->bottom = pProc->windows[wi].clientH;
    return 1;
}

static W32_BOOL WIN32_ABI w32_GetWindowRect(W32_HWND hwnd, W32_RECT* lpRect)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpRect) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd)
    {
        lpRect->left = 0; lpRect->top = 0; lpRect->right = pProc->fsW; lpRect->bottom = pProc->fsH;
        return 1;
    }
    lpRect->left = pProc->windows[wi].x;
    lpRect->top = pProc->windows[wi].y;
    lpRect->right = pProc->windows[wi].x + pProc->windows[wi].w;
    lpRect->bottom = pProc->windows[wi].y + pProc->windows[wi].h;
    return 1;
}

static W32_BOOL WIN32_ABI w32_InvalidateRect(W32_HWND hwnd, const W32_RECT* lpRect, W32_BOOL bErase)
{
    (void)lpRect; (void)bErase;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (pProc && wi >= 0 && pProc->windows[wi].used)
        pProc->windows[wi].needsPaint = TRUE;
    return 1;
}

static W32_HWND WIN32_ABI w32_SetFocus(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    W32_HWND prev = pProc->focusHwnd;
    pProc->focusHwnd = hwnd;
    int wi = hwnd_to_idx(hwnd);
    if (wi >= 0 && pProc->windows[wi].used && pProc->windows[wi].isChild)
    {
        int ci = pProc->windows[wi].ctrlIdx;
        int pi = pProc->controls[ci].parentIdx;
        int i;
        for (i = 0; i < WIN32_MAX_CONTROLS; i++)
            if (pProc->controls[i].used && pProc->controls[i].parentIdx == pi)
                pProc->controls[i].focused = (i == ci);
        Win32_DrawWindowControls(pProc, pi);
        UpdateScreenByID(pProc->windows[pi].jgWinId);
    }
    return prev;
}

static W32_HWND WIN32_ABI w32_GetFocus(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->focusHwnd : NULL;
}

static W32_HWND WIN32_ABI w32_SetCapture(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return NULL;
    W32_HWND prev = pProc->captureHwnd;
    pProc->captureHwnd = hwnd;
    return prev;
}

static W32_BOOL WIN32_ABI w32_ReleaseCapture(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc) pProc->captureHwnd = NULL;
    return 1;
}

static short WIN32_ABI w32_GetAsyncKeyState(int vKey)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || vKey < 0 || vKey >= 256) return 0;
    return pProc->keyState[vKey] ? (short)0x8001 : 0;
}

static W32_HDC WIN32_ABI w32_GetDC(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || (hwnd && (wi < 0 || !pProc->windows[wi].used))) return NULL;
    int i;
    for (i = 0; i < WIN32_MAX_DCS; i++)
    {
        if (!pProc->dcs[i].used)
        {
            MemSet(&pProc->dcs[i], 0, sizeof(WIN32_DC));
            pProc->dcs[i].used = TRUE;
            pProc->dcs[i].isMemDC = FALSE;
            pProc->dcs[i].winIdx = wi;
            pProc->dcs[i].bitmapIdx = -1;
            pProc->dcs[i].textColor = 0x00141820;
            pProc->dcs[i].bkColor = wi < 0 ? 0 : pProc->windows[wi].bgColor;
            pProc->dcs[i].bkMode = W32_OPAQUE;
            pProc->dcs[i].brushColor = 0x00FFFFFF;
            pProc->dcs[i].penColor = 0x00000000;
            pProc->dcs[i].penWidth = 1;
            return (W32_HDC)(H_HDC_BASE + (QWORD)i);
        }
    }
    return NULL;
}

static int WIN32_ABI w32_ReleaseDC(W32_HWND hwnd, W32_HDC hdc)
{
    (void)hwnd;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (pProc && dci >= 0 && pProc->dcs[dci].used)
    {
        if (!pProc->dcs[dci].isMemDC)
        {
            if (gs_lastSubBltDci == dci)
            {
                gs_lastSubBltDci = -1;
            }
            else
            {
                int wi = pProc->dcs[dci].winIdx;
                if (wi >= 0 && pProc->windows[wi].used && pProc->windows[wi].jgWinId != WINDOW_INVALIDID)
                    UpdateScreenByID(pProc->windows[wi].jgWinId);
            }
        }
        pProc->dcs[dci].used = FALSE;
    }
    return 1;
}

static W32_HDC WIN32_ABI w32_BeginPaint(W32_HWND hwnd, W32_PAINTSTRUCT* lpPaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used || !lpPaint) return NULL;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    MemSet(lpPaint, 0, sizeof(W32_PAINTSTRUCT));
    lpPaint->hdc = w32_GetDC(hwnd);
    lpPaint->fErase = 1;
    lpPaint->rcPaint.left = 0; lpPaint->rcPaint.top = 0;
    lpPaint->rcPaint.right = pWin->clientW; lpPaint->rcPaint.bottom = pWin->clientH;
    if (pProc->fsW && pProc->fsHwnd == hwnd)
    {
        lpPaint->fErase = 0;
        lpPaint->rcPaint.right = pProc->fsW; lpPaint->rcPaint.bottom = pProc->fsH;
        return lpPaint->hdc;
    }
    DrawRect(pWin->jgWinId, 2, WINDOW_TITLEBAR_HEIGHT, pWin->w - 3, pWin->h - 3,
             Win32_ColorRefToJG(pWin->bgColor), TRUE);
    return lpPaint->hdc;
}

static W32_BOOL WIN32_ABI w32_EndPaint(W32_HWND hwnd, const W32_PAINTSTRUCT* lpPaint)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (pProc && wi >= 0 && pProc->windows[wi].used)
    {
        Win32_DrawWindowControls(pProc, wi);
        if (lpPaint && lpPaint->hdc) w32_ReleaseDC(hwnd, lpPaint->hdc);
        else if (pProc->windows[wi].jgWinId != WINDOW_INVALIDID)
            UpdateScreenByID(pProc->windows[wi].jgWinId);
    }
    return 1;
}

static int WIN32_ABI w32_FillRect(W32_HDC hdc, const W32_RECT* lprc, W32_HBRUSH hbr)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lprc) return 0;
    DWORD colRef = resolve_brush_color(pProc, hbr, pProc->dcs[dci].brushColor);
    dc_fill_rect(pProc, &pProc->dcs[dci], lprc->left, lprc->top, lprc->right - 1, lprc->bottom - 1,
                 Win32_ColorRefToJG(colRef));
    return 1;
}

static int WIN32_ABI w32_DrawTextA(W32_HDC hdc, const char* lpStr, int cch,
                                   W32_RECT* lprc, W32_UINT format)
{
    if (!lpStr || !lprc) return 0;
    int len = (cch < 0) ? (int)strlen(lpStr) : cch;
    int y = lprc->top, maxW = 0, lines = 0, pos = 0;
    while (pos < len || lines == 0)
    {
        int end = pos;
        while (end < len && ((format & W32_DT_SINGLELINE) || (lpStr[end] != '\n' && lpStr[end] != '\r'))) end++;
        int textW = dc_measure_text_width(lpStr + pos, end - pos);
        if (textW > maxW) maxW = textW;
        if (!(format & W32_DT_CALCRECT))
        {
            int x = lprc->left;
            if (format & W32_DT_CENTER) x = lprc->left + ((lprc->right - lprc->left) - textW) / 2;
            else if (format & W32_DT_RIGHT) x = lprc->right - textW;
            if ((format & W32_DT_VCENTER) && lines == 0 && end >= len)
                y = lprc->top + ((lprc->bottom - lprc->top) - FONT_ENGLISHHEIGHT) / 2;
            w32_TextOutA(hdc, x, y, lpStr + pos, end - pos);
        }
        y += FONT_ENGLISHHEIGHT;
        lines++;
        pos = end + 1;
        if (pos < len && lpStr[end] == '\r' && lpStr[pos] == '\n') pos++;
    }
    if (format & W32_DT_CALCRECT)
    {
        lprc->right = lprc->left + maxW;
        lprc->bottom = y;
    }
    return lines * FONT_ENGLISHHEIGHT;
}

static int WIN32_ABI w32_DrawTextW(W32_HDC hdc, const W32_WCHAR* lpStr, int cch,
                                   W32_RECT* lprc, W32_UINT format)
{
    if (!lpStr || !lprc) return 0;
    W32_WCHAR tmpW[512];
    int len = 0;
    if (cch < 0) { while (lpStr[len]) len++; } else len = cch;
    int n = (len < 511) ? len : 511;
    for (int i = 0; i < n; i++) tmpW[i] = lpStr[i];
    tmpW[n] = 0;
    char buf[1024];
    Win32_WideToAscii(tmpW, buf, sizeof(buf));
    return w32_DrawTextA(hdc, buf, -1, lprc, format);
}

static void WIN32_ABI w32_PostQuitMessage(int nExitCode)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return;
    W32_MSG m;
    MemSet(&m, 0, sizeof(m));
    m.message = W32_WM_QUIT; m.wParam = (W32_WPARAM)nExitCode;
    Win32_PostQueueMsg(pProc, &m);
}

static W32_BOOL WIN32_ABI w32_PostMessageA(W32_HWND hwnd, W32_UINT msg,
                                           W32_WPARAM wParam, W32_LPARAM lParam)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    W32_MSG m;
    MemSet(&m, 0, sizeof(m));
    m.hwnd = hwnd; m.message = msg; m.wParam = wParam; m.lParam = lParam;
    m.time = (DWORD)GetTickCount();
    Win32_PostQueueMsg(pProc, &m);
    return 1;
}

static W32_LRESULT WIN32_ABI w32_SendMessageA(W32_HWND hwnd, W32_UINT msg,
                                              W32_WPARAM wParam, W32_LPARAM lParam)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int wi = hwnd_to_idx(hwnd);
    if (!pProc || wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];

    // Handle standard control messages directly (EDIT / LISTBOX)
    if (pWin->isChild)
    {
        WIN32_CONTROL* c = &pProc->controls[pWin->ctrlIdx];
        if (msg == W32_WM_SETTEXT) return w32_SetWindowTextA(hwnd, (const char*)lParam);
        if (msg == W32_WM_GETTEXT) return w32_GetWindowTextA(hwnd, (char*)lParam, (int)wParam);
        if (msg == W32_WM_GETTEXTLENGTH) return w32_GetWindowTextLengthA(hwnd);
        if (c->ctrlType == 4) // LISTBOX
        {
            BOOL validPar = (c->parentIdx >= 0 && c->parentIdx < WIN32_MAX_WINDOWS &&
                             pProc->windows[c->parentIdx].used &&
                             pProc->windows[c->parentIdx].jgWinId != WINDOW_INVALIDID) ? TRUE : FALSE;
            if (msg == W32_LB_ADDSTRING && lParam && c->lbCount < WIN32_MAX_LB_ITEMS)
            {
                g_strncpy(c->lbItems[c->lbCount], (const char*)lParam, WIN32_MAX_LB_TEXT);
                int idx = c->lbCount++;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return idx;
            }
            if (msg == W32_LB_RESETCONTENT)
            {
                c->lbCount = 0; c->lbSelected = -1;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return 0;
            }
            if (msg == W32_LB_GETCURSEL) return c->lbSelected;
            if (msg == W32_LB_SETCURSEL)
            {
                int idx = (int)wParam;
                c->lbSelected = (idx >= 0 && idx < c->lbCount) ? idx : -1;
                if (validPar)
                {
                    Win32_DrawWindowControls(pProc, c->parentIdx);
                    UpdateScreenByID(pProc->windows[c->parentIdx].jgWinId);
                }
                return c->lbSelected;
            }
            if (msg == W32_LB_GETCOUNT) return c->lbCount;
            if (msg == W32_LB_GETTEXT && lParam)
            {
                int idx = (int)wParam;
                if (idx >= 0 && idx < c->lbCount)
                {
                    strcpy((char*)lParam, c->lbItems[idx]);
                    return (W32_LRESULT)strlen(c->lbItems[idx]);
                }
                return -1;
            }
        }
        return 0;
    }

    if (pWin->wndProc) return invoke_wndproc(pProc, pWin->wndProc, hwnd, msg, wParam, lParam);
    return 0;
}

static QWORD WIN32_ABI w32_SetTimer(W32_HWND hwnd, QWORD nIDEvent, W32_UINT uElapse, void* lpTimerFunc)
{
    (void)lpTimerFunc;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (!pProc->timers[i].used || (pProc->timers[i].hwnd == hwnd && pProc->timers[i].idEvent == nIDEvent))
        {
            pProc->timers[i].used = TRUE;
            pProc->timers[i].hwnd = hwnd;
            pProc->timers[i].idEvent = nIDEvent ? nIDEvent : (QWORD)(i + 1);
            pProc->timers[i].elapseMs = uElapse ? uElapse : 20;
            pProc->timers[i].lastTick = GetTickCount();
            return pProc->timers[i].idEvent;
        }
    }
    return 0;
}

static W32_BOOL WIN32_ABI w32_KillTimer(W32_HWND hwnd, QWORD nIDEvent)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    int i;
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (pProc->timers[i].used && pProc->timers[i].hwnd == hwnd && pProc->timers[i].idEvent == nIDEvent)
        {
            pProc->timers[i].used = FALSE;
            return 1;
        }
    }
    return 0;
}

static BOOL w32_poll_jg_events(WIN32_PROCESS* pProc, W32_MSG* outMsg, BOOL bRemove)
{
    if (Win32_PeekQueueMsg(pProc, outMsg, bRemove))
        return TRUE;

    QWORD now = GetTickCount();
    int i;

    /* Drain real user input & window events FIRST so heavy WM_TIMER work can NEVER starve clicks/keys/close! */
    for (i = 0; i < WIN32_MAX_WINDOWS; i++)
    {
        WIN32_WINDOW* pWin = &pProc->windows[i];
        if (!pWin->used || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID)
            continue;

        EVENT ev;
        BOOL full = (pProc->fsW && pProc->fsHwnd == idx_to_hwnd(i)) ? TRUE : FALSE;
        BOOL got = ReceiveEventFromWindowQueue(pWin->jgWinId, &ev);
        if (full)
        {
            while (got && ev.qwType == EVENT_MOUSE_MOVE) got = ReceiveEventFromWindowQueue(pWin->jgWinId, &ev);
            int fx, fy;
            fs_mouse(pProc, &fx, &fy);
            // A button that was released outside of the window
            BOOL up = !got && pProc->keyState[W32_VK_LBUTTON] && !(GetWindowManager()->bPreviousButtonStatus & 1);
            if (!got && (up || fx != pProc->fsLastX || fy != pProc->fsLastY))
            {
                if (up) pProc->keyState[W32_VK_LBUTTON] = 0;
                pProc->fsLastX = fx; pProc->fsLastY = fy;
                MemSet(outMsg, 0, sizeof(W32_MSG));
                outMsg->hwnd = idx_to_hwnd(i);
                outMsg->message = up ? W32_WM_LBUTTONUP : W32_WM_MOUSEMOVE;
                outMsg->time = (DWORD)now;
                outMsg->wParam = (pProc->keyState[W32_VK_LBUTTON] ? W32_MK_LBUTTON : 0) | (pProc->keyState[W32_VK_RBUTTON] ? W32_MK_RBUTTON : 0) |
                                 (pProc->keyState[W32_VK_SHIFT] ? W32_MK_SHIFT : 0) | (pProc->keyState[W32_VK_CONTROL] ? W32_MK_CONTROL : 0);
                outMsg->lParam = (W32_LPARAM)((fy << 16) | fx);
                outMsg->pt.x = fx; outMsg->pt.y = fy;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
        }
        if (got)
        {
            MemSet(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = idx_to_hwnd(i);
            outMsg->time = (DWORD)now;

            if (ev.qwType == EVENT_WINDOW_CLOSE)
            {
                outMsg->message = W32_WM_CLOSE;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_WINDOW_RESIZE)
            {
                // The user changed the size: the window manager has done it already
                WINDOW* pstWindow = GetWindow(pWin->jgWinId);
                RECT area;
                if (full || !pstWindow || !GetWindowArea(pWin->jgWinId, &area)) continue;
                pWin->x = area.iX1; pWin->y = area.iY1;
                pWin->w = GetRectangleWidth(&area); pWin->h = GetRectangleHeight(&area);
                pWin->clientW = pWin->w - 4; pWin->clientH = pWin->h - WINDOW_TITLEBAR_HEIGHT - 2;
                pWin->needsPaint = TRUE;
                outMsg->message = W32_WM_SIZE;
                outMsg->wParam = (pstWindow->dwFlags & WINDOW_FLAGS_MAXIMIZED) ? 2 : 0;
                outMsg->lParam = (W32_LPARAM)(((pWin->clientH & 0xFFFF) << 16) | (pWin->clientW & 0xFFFF));
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_MOUSE_WHEEL)
            {
                int cx = ev.stMouseEvent.stPoint.iX - 2;
                int cy = ev.stMouseEvent.stPoint.iY - WINDOW_TITLEBAR_HEIGHT;
                if (cx < 0) cx = 0;
                if (cy < 0) cy = 0;
                int delta = ev.stMouseEvent.iWheelDelta * 120;
                if (delta > 3600) delta = 3600;
                if (delta < -3600) delta = -3600;
                outMsg->message = W32_WM_MOUSEWHEEL;
                outMsg->wParam = ((W32_WPARAM)(WORD)(short)delta) << 16;
                outMsg->lParam = (W32_LPARAM)(((cy & 0xFFFF) << 16) | (cx & 0xFFFF));
                outMsg->pt.x = cx; outMsg->pt.y = cy;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN || ev.qwType == EVENT_MOUSE_LBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_RBUTTONDOWN || ev.qwType == EVENT_MOUSE_RBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_MOVE)
            {
                int cx = ev.stMouseEvent.stPoint.iX - 2;
                int cy = ev.stMouseEvent.stPoint.iY - WINDOW_TITLEBAR_HEIGHT;
                if (cx < 0) cx = 0;
                if (cy < 0) cy = 0;
                if (full)
                {
                    cx /= pProc->fsScale; cy /= pProc->fsScale;
                    if (cx >= pProc->fsW) cx = pProc->fsW - 1;
                    if (cy >= pProc->fsH) cy = pProc->fsH - 1;
                    pProc->cursorX = pProc->fsLastX = cx;
                    pProc->cursorY = pProc->fsLastY = cy;
                }
                else
                {
                    pProc->cursorX = pWin->x + 2 + cx;
                    pProc->cursorY = pWin->y + WINDOW_TITLEBAR_HEIGHT + cy;
                }
                BYTE bstat = ev.stMouseEvent.bButtonStatus;
                pProc->keyState[W32_VK_LBUTTON] = (bstat & 1) ? 1 : 0;
                pProc->keyState[W32_VK_RBUTTON] = (bstat & 2) ? 1 : 0;
                W32_WPARAM mk = 0;
                if (bstat & 1) mk |= W32_MK_LBUTTON;
                if (bstat & 2) mk |= W32_MK_RBUTTON;
                if (pProc->keyState[W32_VK_SHIFT])   mk |= W32_MK_SHIFT;
                if (pProc->keyState[W32_VK_CONTROL]) mk |= W32_MK_CONTROL;
                outMsg->lParam = (W32_LPARAM)(((cy & 0xFFFF) << 16) | (cx & 0xFFFF));
                outMsg->wParam = mk;
                outMsg->pt.x = cx; outMsg->pt.y = cy;

                if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN || ev.qwType == EVENT_MOUSE_LBUTTONUP)
                {
                    int ci;
                    for (ci = 0; ci < WIN32_MAX_CONTROLS; ci++)
                    {
                        WIN32_CONTROL* c = &pProc->controls[ci];
                        if (!c->used || c->parentIdx != i || c->disabled) continue;
                        BOOL inside = (cx >= c->x && cx < c->x + c->w && cy >= c->y && cy < c->y + c->h);
                        if (c->ctrlType == 1) // BUTTON
                        {
                            if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN && inside)
                            {
                                c->pressed = TRUE;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                            }
                            else if (ev.qwType == EVENT_MOUSE_LBUTTONUP && c->pressed)
                            {
                                c->pressed = FALSE;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                                if (inside)
                                {
                                    outMsg->message = W32_WM_COMMAND;
                                    outMsg->wParam = (W32_WPARAM)(c->ctrlId & 0xFFFF);
                                    if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                                    return TRUE;
                                }
                            }
                        }
                        else if (c->ctrlType == 3 && ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
                        {
                            c->focused = inside;
                            Win32_DrawWindowControls(pProc, i);
                            UpdateScreenByID(pWin->jgWinId);
                        }
                        else if (c->ctrlType == 4 && ev.qwType == EVENT_MOUSE_LBUTTONDOWN && inside)
                        {
                            int row = (cy - c->y - 2) / 20;
                            if (row >= 0 && row < c->lbCount)
                            {
                                c->lbSelected = row;
                                Win32_DrawWindowControls(pProc, i);
                                UpdateScreenByID(pWin->jgWinId);
                                outMsg->message = W32_WM_COMMAND;
                                outMsg->wParam = (W32_WPARAM)((1 << 16) | (c->ctrlId & 0xFFFF)); // LBN_SELCHANGE
                                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                                return TRUE;
                            }
                        }
                    }
                }

                if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN) outMsg->message = W32_WM_LBUTTONDOWN;
                else if (ev.qwType == EVENT_MOUSE_LBUTTONUP) outMsg->message = W32_WM_LBUTTONUP;
                else if (ev.qwType == EVENT_MOUSE_RBUTTONDOWN) outMsg->message = W32_WM_RBUTTONDOWN;
                else if (ev.qwType == EVENT_MOUSE_RBUTTONUP) outMsg->message = W32_WM_RBUTTONUP;
                else outMsg->message = W32_WM_MOUSEMOVE;
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
            else if (ev.qwType == EVENT_KEY_DOWN || ev.qwType == EVENT_KEY_UP)
            {
                BYTE ch = ev.stKeyEvent.bASCIICode;
                BYTE vk = jg_key_to_vk(ch);
                pProc->keyState[vk] = (ev.qwType == EVENT_KEY_DOWN) ? 1 : 0;

                if (ev.qwType == EVENT_KEY_DOWN)
                {
                    int ci;
                    for (ci = 0; ci < WIN32_MAX_CONTROLS; ci++)
                    {
                        WIN32_CONTROL* c = &pProc->controls[ci];
                        if (c->used && c->parentIdx == i && c->ctrlType == 3 && c->focused && !(c->style & W32_ES_READONLY))
                        {
                            BOOL isMulti = (c->style & W32_ES_MULTILINE) && c->multiText;
                            char* buf = isMulti ? c->multiText : c->text;
                            int cap = isMulti ? (WIN32_EDIT_MAX_BYTES - 1) : ((int)sizeof(c->text) - 1);
                            int len = (int)strlen(buf);
                            if (ch == KEY_BACKSPACE && len > 0)
                            {
                                buf[len - 1] = '\0';
                            }
                            else if (ch == KEY_ENTER && isMulti && len < cap)
                            {
                                buf[len] = '\n'; buf[len + 1] = '\0';
                            }
                            else if (ch == KEY_TAB && isMulti && len + 4 < cap)
                            {
                                buf[len] = ' '; buf[len+1] = ' '; buf[len+2] = ' '; buf[len+3] = ' '; buf[len+4] = '\0';
                            }
                            else if (ch >= 0x20 && ch < 0x7F && len < cap)
                            {
                                buf[len] = (char)ch; buf[len + 1] = '\0';
                            }
                            Win32_DrawWindowControls(pProc, i);
                            UpdateScreenByID(pWin->jgWinId);
                            break;
                        }
                    }
                    outMsg->message = W32_WM_KEYDOWN;
                    outMsg->wParam = (W32_WPARAM)vk;
                    outMsg->lParam = (W32_LPARAM)(((QWORD)(ev.stKeyEvent.bScanCode & 0x7FU) << 16) | 1ULL);
                    if (ch >= 0x20 && ch < 0x7F)
                    {
                        W32_MSG cm = *outMsg;
                        cm.message = W32_WM_CHAR;
                        cm.wParam = (W32_WPARAM)ch;
                        Win32_PostQueueMsg(pProc, &cm);
                    }
                }
                else
                {
                    outMsg->message = W32_WM_KEYUP;
                    outMsg->wParam = (W32_WPARAM)vk;
                    outMsg->lParam = (W32_LPARAM)(0xC0000001ULL | ((QWORD)(ev.stKeyEvent.bScanCode & 0x7FU) << 16));
                }
                if (!bRemove) Win32_PostQueueMsg(pProc, outMsg);
                return TRUE;
            }
        }

        if (pWin->needsPaint)
        {
            if (bRemove) pWin->needsPaint = FALSE;
            MemSet(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = idx_to_hwnd(i);
            outMsg->message = W32_WM_PAINT;
            outMsg->time = (DWORD)now;
            return TRUE;
        }
    }

    /* Low-priority WM_TIMER dispatch (matches real Windows message priority: never starves UI input) */
    for (i = 0; i < WIN32_MAX_TIMERS; i++)
    {
        if (pProc->timers[i].used && (now - pProc->timers[i].lastTick) >= pProc->timers[i].elapseMs)
        {
            if (bRemove) pProc->timers[i].lastTick = now;
            MemSet(outMsg, 0, sizeof(W32_MSG));
            outMsg->hwnd = pProc->timers[i].hwnd;
            outMsg->message = W32_WM_TIMER;
            outMsg->wParam = pProc->timers[i].idEvent;
            outMsg->time = (DWORD)now;
            return TRUE;
        }
    }
    return FALSE;
}

static W32_BOOL WIN32_ABI w32_GetMessageA(W32_MSG* lpMsg, W32_HWND hwnd, W32_UINT minF, W32_UINT maxF)
{
    (void)hwnd; (void)minF; (void)maxF;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    while (1)
    {
        if (w32_poll_jg_events(pProc, lpMsg, TRUE))
            return (lpMsg->message == W32_WM_QUIT) ? 0 : 1;
        // If all top-level windows were already created and closed, avoid spinning forever.
        if (pProc->activeHwnd != NULL)
        {
            BOOL hasTopWin = FALSE;
            int i;
            for (i = 0; i < WIN32_MAX_WINDOWS; i++)
            {
                if (pProc->windows[i].used && !pProc->windows[i].isChild &&
                    pProc->windows[i].jgWinId != WINDOW_INVALIDID)
                {
                    hasTopWin = TRUE;
                    break;
                }
            }
            if (!hasTopWin)
            {
                MemSet(lpMsg, 0, sizeof(W32_MSG));
                lpMsg->message = W32_WM_QUIT;
                return 0;
            }
        }
        Sleep(4);
    }
}

static W32_BOOL WIN32_ABI w32_PeekMessageA(W32_MSG* lpMsg, W32_HWND hwnd, W32_UINT minF,
                                           W32_UINT maxF, W32_UINT wRemove)
{
    (void)hwnd; (void)minF; (void)maxF;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    return w32_poll_jg_events(pProc, lpMsg, (wRemove & 1) ? TRUE : FALSE) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_TranslateMessage(const W32_MSG* lpMsg) { (void)lpMsg; return 1; }

static W32_LRESULT WIN32_ABI w32_DispatchMessageA(const W32_MSG* lpMsg)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpMsg) return 0;
    int wi = hwnd_to_idx(lpMsg->hwnd);
    if (wi < 0 || !pProc->windows[wi].used) return 0;
    WIN32_WINDOW* pWin = &pProc->windows[wi];
    if (pWin->wndProc) return invoke_wndproc(pProc, pWin->wndProc, lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
    return w32_DefWindowProcA(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
}

static int WIN32_ABI w32_MessageBoxA(W32_HWND hwnd, const char* lpText,
                                     const char* lpCaption, W32_UINT uType)
{
    (void)hwnd;
    char title[W32_TITLE_BUF], text[512];
    w32_to_kr(lpCaption ? lpCaption : "Message", title, sizeof(title));
    w32_to_kr(lpText, text, sizeof(text));

    int winW = 420, winH = 175;
    RECT stScreen;
    GetScreenArea(&stScreen);
    int x = (GetRectangleWidth(&stScreen) - winW) / 2;
    int y = (GetRectangleHeight(&stScreen) - winH) / 2;

    QWORD wid = CreateWindow(x, y, winW, winH, WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_MODAL, title);
    if (wid == WINDOW_INVALIDID) return W32_IDOK;

    DrawRect(wid, 2, WINDOW_TITLEBAR_HEIGHT, winW - 3, winH - 3, RGB(246, 248, 252), TRUE);
    DrawRect(wid, 2, winH - 48, winW - 3, winH - 3, RGB(232, 236, 242), TRUE);
    DrawLine(wid, 2, winH - 48, winW - 3, winH - 48, RGB(200, 208, 220));
    DrawCircle(wid, 36, WINDOW_TITLEBAR_HEIGHT + 38, 16, RGB(0, 120, 215), TRUE);
    DrawText(wid, 32, WINDOW_TITLEBAR_HEIGHT + 30, RGB(255, 255, 255), RGB(0, 120, 215), "i", 1);

    int line = 0;
    const char* p = text;
    while (*p && line < 4)
    {
        char lbuf[48]; int n = 0;
        while (*p && *p != '\n' && n < 42)
        {
            int k = ((unsigned char)p[0] >= 0x80 && p[1]) ? 2 : 1;  /* never half a character */
            if (n + k > 42) break;
            while (k--) lbuf[n++] = *p++;
        }
        if (*p == '\n') p++;
        lbuf[n] = '\0';
        DrawText(wid, 66, WINDOW_TITLEBAR_HEIGHT + 20 + line * 18,
                 RGB(20, 24, 32), RGB(246, 248, 252), lbuf, n);
        line++;
    }

    W32_UINT btnType = uType & 0x0F;
    RECT rBtn1, rBtn2;
    BOOL hasBtn2 = FALSE;
    int ret1 = W32_IDOK, ret2 = W32_IDCANCEL;
    if (btnType == W32_MB_YESNO || btnType == W32_MB_YESNOCANCEL)
    {
        SetRectangleData(winW - 196, winH - 38, winW - 110, winH - 12, &rBtn1);
        SetRectangleData(winW - 100, winH - 38, winW - 14,  winH - 12, &rBtn2);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "Yes", RGB(255, 255, 255));
        DrawButton(wid, &rBtn2, RGB(220, 226, 236), "No", RGB(20, 24, 32));
        hasBtn2 = TRUE; ret1 = W32_IDYES; ret2 = W32_IDNO;
    }
    else if (btnType == W32_MB_OKCANCEL)
    {
        SetRectangleData(winW - 196, winH - 38, winW - 110, winH - 12, &rBtn1);
        SetRectangleData(winW - 100, winH - 38, winW - 14,  winH - 12, &rBtn2);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "OK", RGB(255, 255, 255));
        DrawButton(wid, &rBtn2, RGB(220, 226, 236), "Cancel", RGB(20, 24, 32));
        hasBtn2 = TRUE; ret1 = W32_IDOK; ret2 = W32_IDCANCEL;
    }
    else
    {
        SetRectangleData(winW - 110, winH - 38, winW - 16, winH - 12, &rBtn1);
        DrawButton(wid, &rBtn1, RGB(0, 120, 215), "OK", RGB(255, 255, 255));
    }
    ShowWindow(wid, TRUE);

    int result = ret1;
    EVENT ev;
    while (1)
    {
        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(8); continue; }
        if (ev.qwType == EVENT_WINDOW_CLOSE) { result = hasBtn2 ? ret2 : ret1; break; }
        if (ev.qwType == EVENT_KEY_DOWN)
        {
            if (ev.stKeyEvent.bASCIICode == KEY_ENTER || ev.stKeyEvent.bASCIICode == ' ') { result = ret1; break; }
            if (ev.stKeyEvent.bASCIICode == KEY_ESC) { result = hasBtn2 ? ret2 : ret1; break; }
        }
        if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            if (IsInRectangle(&rBtn1, ev.stMouseEvent.stPoint.iX, ev.stMouseEvent.stPoint.iY)) { result = ret1; break; }
            if (hasBtn2 && IsInRectangle(&rBtn2, ev.stMouseEvent.stPoint.iX, ev.stMouseEvent.stPoint.iY)) { result = ret2; break; }
        }
    }
    DeleteWindow(wid);
    return result;
}

static int WIN32_ABI w32_MessageBoxW(W32_HWND hwnd, const W32_WCHAR* txtW, const W32_WCHAR* capW, W32_UINT type)
{
    char txt[256], cap[128];
    Win32_WideToAscii(txtW, txt, sizeof(txt));
    Win32_WideToAscii(capW, cap, sizeof(cap));
    return w32_MessageBoxA(hwnd, txt, cap, type);
}

static int WIN32_ABI w32_GetSystemMetrics(int nIndex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->fsW && nIndex == 0) return pProc->fsW;
    if (pProc && pProc->fsW && nIndex == 1) return pProc->fsH;
    RECT r; GetScreenArea(&r);
    if (nIndex == 0) return GetRectangleWidth(&r);
    if (nIndex == 1) return GetRectangleHeight(&r);
    return 0;
}

static W32_HCURSOR WIN32_ABI w32_LoadCursorA(W32_HINSTANCE h, const char* name) { (void)h; (void)name; return (W32_HCURSOR)1; }
static W32_HICON   WIN32_ABI w32_LoadIconA(W32_HINSTANCE h, const char* name)   { (void)h; (void)name; return (W32_HICON)1; }
static W32_BOOL    WIN32_ABI w32_MessageBeep(W32_UINT u)
{
    (void)u;
    if (HDA_IsAvailable()) HDA_PlayTone(800, 70);
    else if (AC97_IsAvailable()) AC97_PlayTone(800, 70);
    else if (USB_Audio_IsAvailable()) USB_Audio_PlayTone(800, 70);
    return 1;
}

// ============================================================================
// COMDLG32.DLL — Interactive VFS File Open / Save Dialogs!
// ============================================================================
// Text of the window manager (two-byte Korean) as UTF-8
static void w32_from_kr(const char* s, char* out, int cap)
{
    int o = 0;
    while (*s && o + 4 < cap)
    {
        BYTE c = (BYTE)*s++;
        WORD u = c;
        if (c >= 0x80)
        {
            u = *s ? jg_euckr_to_ucs((WORD)(c << 8 | (BYTE)*s++)) : 0;
            if (!u) u = '_';
        }
        if (u < 0x80) out[o++] = (char)u;
        else
        {
            if (u >= 0x800) { out[o++] = (char)(0xE0 | u >> 12); out[o++] = (char)(0x80 | (u >> 6 & 63)); }
            else out[o++] = (char)(0xC0 | u >> 6);
            out[o++] = (char)(0x80 | (u & 63));
        }
    }
    out[o] = '\0';
}

// Korean text cut to `width` pixels
static void dlg_text(QWORD wid, int x, int y, int width, COLOR fg, COLOR bg, const char* utf8)
{
    char kr[VFS_MAX_PATH + 64];
    w32_to_kr(utf8, kr, sizeof(kr));
    int n = (int)strlen(kr);
    if (n > width / 8) n = jg_euckr_safe_len(kr, width / 8);
    DrawText(wid, x, y, fg, bg, kr, n);
}

static int dlg_name_cmp(const VFS_DIRENTRY* a, const VFS_DIRENTRY* b)
{
    if (a->isDir != b->isDir) return a->isDir ? -1 : 1;
    const BYTE *p = (const BYTE*)a->name, *q = (const BYTE*)b->name;
    for (;; p++, q++)
    {
        int x = (*p >= 'A' && *p <= 'Z') ? *p + 32 : *p, y = (*q >= 'A' && *q <= 'Z') ? *q + 32 : *q;
        if (x != y || !x) return x - y;
    }
}

// Folders first, then by name (heap sort: folders can hold thousands of files). `order` holds indices.
static void dlg_sort(const VFS_DIRENTRY* e, int* order, int n)
{
    int start = n / 2, end = n;
    while (end > 1)
    {
        int root, child;
        if (start > 0) root = --start;
        else { int t = order[--end]; order[end] = order[0]; order[0] = t; root = 0; }
        while ((child = root * 2 + 1) < end)
        {
            if (child + 1 < end && dlg_name_cmp(&e[order[child]], &e[order[child + 1]]) < 0) child++;
            if (dlg_name_cmp(&e[order[root]], &e[order[child]]) >= 0) break;
            int t = order[root]; order[root] = order[child]; order[child] = t;
            root = child;
        }
    }
}

typedef struct { VFS_DIRENTRY* ents; int* order; int count, top, sel; char dir[VFS_MAX_PATH]; } DLG_LIST;

static void dlg_open_dir(DLG_LIST* l, const char* dir)
{
    if (l->ents) FreeMemory(l->ents);
    if (l->order) FreeMemory(l->order);
    if (dir != l->dir) g_strncpy(l->dir, dir, sizeof(l->dir));
    l->count = l->top = 0; l->sel = -1; l->order = NULL;
    l->ents = VFS_ListDirAll(l->dir, &l->count);
    if (l->ents) l->order = (int*)AllocateMemory((QWORD)(l->count + 1) * sizeof(int));
    if (!l->order) { l->count = 0; return; }
    for (int i = 0; i < l->count; i++) l->order[i] = i;
    dlg_sort(l->ents, l->order, l->count);
}

static W32_BOOL w32_run_file_dialog(W32_OPENFILENAMEA* ofn, BOOL isSave)
{
    if (!ofn || !ofn->lpstrFile || ofn->nMaxFile < 16) return 0;

    enum { ROW = 20, MAX_DRIVES = 12 };
    const int winW = 640, winH = 470, listY = WINDOW_TITLEBAR_HEIGHT + 66, listH = 270, rows = (listH - 4) / ROW;
    const COLOR back = RGB(242, 245, 250), dark = RGB(18, 24, 34), blue = RGB(0, 120, 215), white = RGB(255, 255, 255);
    RECT scr; GetScreenArea(&scr);
    char title[W32_TITLE_BUF];
    QWORD wid = CreateWindow((GetRectangleWidth(&scr) - winW) / 2, (GetRectangleHeight(&scr) - winH) / 2, winW, winH, WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_MODAL,
                             w32_to_kr((ofn->lpstrTitle && ofn->lpstrTitle[0]) ? ofn->lpstrTitle : (isSave ? "Save File" : "Open File"), title, sizeof(title)));
    if (wid == WINDOW_INVALIDID) return 0;

    // Where to start: the folder of the name that was given, or the folder that was asked for
    DLG_LIST* list = (DLG_LIST*)AllocateMemory(sizeof(DLG_LIST));
    if (!list) { DeleteWindow(wid); return 0; }
    MemSet(list, 0, sizeof(*list));
    char start[VFS_MAX_PATH], picked[VFS_MAX_PATH], name[VFS_MAX_PATH], result[VFS_MAX_PATH] = "";
    int nameLen, split = -1, i;
    Win32_NormalizePath((ofn->lpstrInitialDir && ofn->lpstrInitialDir[0]) ? ofn->lpstrInitialDir : "C:/", start, sizeof(start) - 1);
    g_strncpy(picked, ofn->lpstrFile, sizeof(picked));
    for (i = 0; picked[i]; i++) if (picked[i] == '/' || picked[i] == '\\') split = i;
    if (split >= 0)
    {
        char keep = picked[split + 1];
        picked[split + 1] = '\0';
        Win32_NormalizePath(picked, start, sizeof(start) - 1);
        picked[split + 1] = keep;
        for (i = 0; (picked[i] = picked[split + 1 + i]) != 0; i++) {}
    }
    i = (int)strlen(start);
    if (i > 0 && start[i - 1] != '/') { start[i] = '/'; start[i + 1] = '\0'; }
    dlg_open_dir(list, start);
    // `picked` is the exact name of the file in the list; typing makes a new one from what is in the field
    w32_to_kr(picked, name, sizeof(name));
    nameLen = (int)strlen(name);

    VFS_VOLUME_INFO vols[VFS_MAX_VOLUMES];
    int drives = VFS_CopyVolumeSnapshot(vols);
    if (drives > MAX_DRIVES) drives = MAX_DRIVES;
    RECT rDrive[MAX_DRIVES], rUp, rList, rEdit, rOk, rCancel;
    for (i = 0; i < drives; i++) SetRectangleData(14 + i * 46, WINDOW_TITLEBAR_HEIGHT + 8, 54 + i * 46, WINDOW_TITLEBAR_HEIGHT + 30, &rDrive[i]);
    SetRectangleData(winW - 64, WINDOW_TITLEBAR_HEIGHT + 8, winW - 14, WINDOW_TITLEBAR_HEIGHT + 30, &rUp);
    SetRectangleData(14, listY, winW - 14, listY + listH, &rList);
    SetRectangleData(68, winH - 80, winW - 14, winH - 54, &rEdit);
    SetRectangleData(winW - 196, winH - 40, winW - 110, winH - 12, &rOk);
    SetRectangleData(winW - 100, winH - 40, winW - 14, winH - 12, &rCancel);

    HANGUL_IME_STATE ime;
    HangulIME_Init(&ime);
    const char* note = "";
    W32_BOOL accepted = 0;
    BOOL needRedraw = TRUE, whole = (nameLen > 0);       // the whole name is selected: typing replaces it
    QWORD lastClick = 0;
    EVENT ev;
    while (!accepted)
    {
        if (needRedraw)
        {
            needRedraw = FALSE;
            DrawRect(wid, 2, WINDOW_TITLEBAR_HEIGHT, winW - 3, winH - 3, back, TRUE);
            for (i = 0; i < drives; i++)
            {
                char label[4] = { vols[i].letter, ':', '\0' };
                BOOL here = (list->dir[0] == vols[i].letter);
                DrawButton(wid, &rDrive[i], here ? blue : RGB(218, 228, 242), label, here ? white : dark);
            }
            DrawButton(wid, &rUp, RGB(218, 228, 242), "Up", dark);
            dlg_text(wid, 16, WINDOW_TITLEBAR_HEIGHT + 40, winW - 32, RGB(40, 56, 80), back, list->dir);

            DrawRect(wid, rList.iX1, rList.iY1, rList.iX2, rList.iY2, white, TRUE);
            DrawRect(wid, rList.iX1, rList.iY1, rList.iX2, rList.iY2, RGB(150, 160, 175), FALSE);
            if (list->top > list->count - rows) list->top = list->count - rows;
            if (list->top < 0) list->top = 0;
            for (i = 0; i < rows && list->top + i < list->count; i++)
            {
                const VFS_DIRENTRY* e = &list->ents[list->order[list->top + i]];
                int y = rList.iY1 + 2 + i * ROW;
                BOOL sel = (list->top + i == list->sel);
                COLOR bg = sel ? blue : white, fg = sel ? white : (e->isDir ? RGB(18, 92, 180) : RGB(20, 24, 32));
                if (sel) DrawRect(wid, rList.iX1 + 2, y, rList.iX2 - 14, y + ROW - 1, bg, TRUE);
                char size[24] = "[DIR]";
                if (!e->isDir)
                {
                    if (e->size < 10240) SPrintf(size, "%d B", (int)e->size);
                    else if (e->size < (10240ULL << 10)) SPrintf(size, "%d KB", (int)(e->size >> 10));
                    else SPrintf(size, "%d MB", (int)(e->size >> 20));
                }
                dlg_text(wid, rList.iX1 + 8, y + 2, winW - 160, fg, bg, e->name);
                DrawText(wid, rList.iX2 - 90, y + 2, fg, bg, size, (int)strlen(size));
            }
            if (list->count > rows)
            {
                int h = listH - 4, barH = h * rows / list->count + 8, y = rList.iY1 + 2 + (int)((long long)(h - barH) * list->top / (list->count - rows));
                DrawRect(wid, rList.iX2 - 11, y, rList.iX2 - 3, y + barH, RGB(150, 160, 175), TRUE);
            }

            DrawText(wid, 14, rEdit.iY1 + 5, dark, back, "File:", 5);
            DrawRect(wid, rEdit.iX1, rEdit.iY1, rEdit.iX2, rEdit.iY2, white, TRUE);
            DrawRect(wid, rEdit.iX1, rEdit.iY1, rEdit.iX2, rEdit.iY2, blue, FALSE);
            int room = (rEdit.iX2 - rEdit.iX1 - 16) / 8, from = 0;
            while (nameLen - from > room) from += ((BYTE)name[from] >= 0x80 && name[from + 1]) ? 2 : 1;     // the end is shown
            DrawText(wid, rEdit.iX1 + 6, rEdit.iY1 + 5, whole ? white : dark, whole ? blue : white, name + from, nameLen - from);
            DrawRect(wid, rEdit.iX1 + 7 + (nameLen - from) * 8, rEdit.iY1 + 5, rEdit.iX1 + 8 + (nameLen - from) * 8, rEdit.iY1 + 20, blue, TRUE);
            DrawText(wid, 16, winH - 34, RGB(200, 30, 30), back, note, (int)strlen(note));
            DrawButton(wid, &rOk, blue, isSave ? "Save" : "Open", white);
            DrawButton(wid, &rCancel, RGB(220, 226, 236), "Cancel", dark);
            ShowWindow(wid, TRUE);
        }

        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(8); continue; }
        if (ev.qwType == EVENT_WINDOW_CLOSE) break;
        BOOL go = FALSE, up = FALSE;
        int choose = -1;
        if (ev.qwType == EVENT_KEY_DOWN)
        {
            BYTE ch = ev.stKeyEvent.bASCIICode;
            if (ch == KEY_ESC) break;
            if (ch == KEY_ENTER) go = TRUE;
            else if (ch == KEY_UP && list->sel > 0) choose = list->sel - 1;
            else if (ch == KEY_DOWN && list->sel + 1 < list->count) choose = list->sel + 1;
            else if (ch == KEY_PAGEUP) { list->top -= rows; needRedraw = TRUE; }
            else if (ch == KEY_PAGEDOWN) { list->top += rows; needRedraw = TRUE; }
            else if (ch == KEY_BACKSPACE || (ch >= 0x20 && ch < 0x7F))
            {
                if (whole) { HangulIME_Commit(&ime); nameLen = 0; name[0] = '\0'; whole = FALSE; }
                HangulIME_EditBuffer(&ime, name, 200, &nameLen, ch == KEY_BACKSPACE ? 0x08 : ch);
                name[nameLen] = '\0';
                w32_from_kr(name, picked, sizeof(picked));
                list->sel = -1; note = ""; needRedraw = TRUE;
            }
        }
        else if (ev.qwType == EVENT_MOUSE_WHEEL) { list->top -= ev.stMouseEvent.iWheelDelta * 3; needRedraw = TRUE; }
        else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            int mx = ev.stMouseEvent.stPoint.iX, my = ev.stMouseEvent.stPoint.iY;
            for (i = 0; i < drives; i++)
                if (IsInRectangle(&rDrive[i], mx, my)) { char d[4] = { vols[i].letter, ':', '/', '\0' }; dlg_open_dir(list, d); needRedraw = TRUE; }
            if (IsInRectangle(&rEdit, mx, my) && whole) { whole = FALSE; needRedraw = TRUE; }
            else if (IsInRectangle(&rUp, mx, my)) up = TRUE;
            else if (IsInRectangle(&rOk, mx, my)) go = TRUE;
            else if (IsInRectangle(&rCancel, mx, my)) break;
            else if (IsInRectangle(&rList, mx, my) && my >= rList.iY1 + 2)
            {
                int row = list->top + (my - rList.iY1 - 2) / ROW;
                if (mx >= rList.iX2 - 14)
                {
                    list->top = (int)((long long)(my - rList.iY1) * list->count / listH) - rows / 2;
                    needRedraw = TRUE;
                }
                else if (row < list->count && row < list->top + rows)
                {
                    const VFS_DIRENTRY* e = &list->ents[list->order[row]];
                    if (e->isDir)
                    {
                        if (strlen(list->dir) + strlen(e->name) + 2 < sizeof(start))
                        {
                            SPrintf(start, "%s%s/", list->dir, e->name);
                            dlg_open_dir(list, start);
                            needRedraw = TRUE;
                        }
                    }
                    else
                    {
                        if (row == list->sel && GetTickCount() - lastClick < (QWORD)g_stUserSettings.iDoubleClickMs) go = TRUE;
                        choose = row;
                        lastClick = GetTickCount();
                    }
                }
            }
        }
        if (choose >= 0)
        {
            const VFS_DIRENTRY* e = &list->ents[list->order[choose]];
            list->sel = choose;
            if (choose < list->top) list->top = choose;
            if (choose >= list->top + rows) list->top = choose - rows + 1;
            if (!e->isDir)
            {
                HangulIME_Commit(&ime);
                g_strncpy(picked, e->name, sizeof(picked));
                w32_to_kr(picked, name, sizeof(name));
                nameLen = (int)strlen(name);
                whole = TRUE;
            }
            note = "";
            needRedraw = TRUE;
        }
        if (go && list->sel >= 0 && list->ents[list->order[list->sel]].isDir)       // Enter on a folder
        {
            const VFS_DIRENTRY* e = &list->ents[list->order[list->sel]];
            if (strlen(list->dir) + strlen(e->name) + 2 < sizeof(start)) { SPrintf(start, "%s%s/", list->dir, e->name); dlg_open_dir(list, start); }
            needRedraw = TRUE;
            continue;
        }
        if (up)
        {
            i = (int)strlen(list->dir) - 1;
            while (i > 3 && list->dir[i - 1] != '/') i--;
            if (i >= 3) { list->dir[i] = '\0'; dlg_open_dir(list, list->dir); }
            needRedraw = TRUE;
        }
        if (!go || !picked[0]) continue;

        // A whole path, or a name in the folder that is shown
        VFS_DIRENTRY st;
        if (picked[1] == ':' || picked[0] == '/' || picked[0] == '\\') Win32_NormalizePath(picked, result, sizeof(result));
        else if (strlen(list->dir) + strlen(picked) < sizeof(result)) SPrintf(result, "%s%s", list->dir, picked);
        else { note = "The path is too long."; needRedraw = TRUE; continue; }
        i = (int)strlen(result);
        if (i > 3 && result[i - 1] == '/') result[--i] = '\0';
        BOOL there = (i <= 3) ? VFS_IsDirectory(result) : VFS_Stat(result, &st);
        if (there && (i <= 3 || st.isDir))
        {
            g_strncpy(start, result, sizeof(start) - 1);
            if (start[i - 1] != '/') { start[i] = '/'; start[i + 1] = '\0'; }
            dlg_open_dir(list, start);
            picked[0] = name[0] = '\0'; nameLen = 0;
            HangulIME_Commit(&ime);
            needRedraw = TRUE;
        }
        else if (!isSave && !there) { note = "There is no such file."; needRedraw = TRUE; }
        else if ((DWORD)i >= ofn->nMaxFile) { note = "The path is too long."; needRedraw = TRUE; }
        else accepted = 1;
    }

    if (accepted)
    {
        g_strncpy(ofn->lpstrFile, result, (int)ofn->nMaxFile);
        split = 0;
        for (i = 0; result[i]; i++) if (result[i] == '/') split = i + 1;
        if (ofn->lpstrFileTitle && ofn->nMaxFileTitle) g_strncpy(ofn->lpstrFileTitle, result + split, (int)ofn->nMaxFileTitle);
        ofn->nFileOffset = (WORD)split;
    }
    if (list->ents) FreeMemory(list->ents);
    if (list->order) FreeMemory(list->order);
    FreeMemory(list);
    DeleteWindow(wid);
    return accepted;
}

static W32_BOOL WIN32_ABI w32_GetOpenFileNameA(W32_OPENFILENAMEA* ofn) { return w32_run_file_dialog(ofn, FALSE); }
static W32_BOOL WIN32_ABI w32_GetSaveFileNameA(W32_OPENFILENAMEA* ofn) { return w32_run_file_dialog(ofn, TRUE); }

// ============================================================================
// Game Input & Window Management Extensions (StarCraft / DirectDraw Games)
// ============================================================================
static W32_BOOL WIN32_ABI w32_GetCursorPos(W32_POINT* lpPt)
{
    if (!lpPt) return 0;
    int mx = 0, my = 0;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (pProc && pProc->fsW) fs_mouse(pProc, &mx, &my);
    else GetCursorPosition(&mx, &my);
    lpPt->x = mx;
    lpPt->y = my;
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetCursorPos(int x, int y)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = (pProc && pProc->fsW) ? Win32_GetWindowByHwnd(pProc, pProc->fsHwnd) : NULL;
    RECT a;
    if (pWin && pWin->jgWinId != WINDOW_INVALIDID)
    {
        if (GetTopWindowID() != pWin->jgWinId || !GetWindowArea(pWin->jgWinId, &a)) return 1;
        x = a.iX1 + 2 + x * pProc->fsScale;
        y = a.iY1 + WINDOW_TITLEBAR_HEIGHT + y * pProc->fsScale;
    }
    MoveCursor(x, y);
    return 1;
}

static W32_BOOL WIN32_ABI w32_ScreenToClient(W32_HWND hwnd, W32_POINT* lpPt)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || !lpPt) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) return 1;
    RECT stArea;
    if (pWin->jgWinId != WINDOW_INVALIDID && GetWindowArea(pWin->jgWinId, &stArea))
    {
        lpPt->x -= (stArea.iX1 + 2);
        lpPt->y -= (stArea.iY1 + WINDOW_TITLEBAR_HEIGHT);
    }
    else
    {
        lpPt->x -= (pWin->x + 2);
        lpPt->y -= (pWin->y + WINDOW_TITLEBAR_HEIGHT);
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_ClientToScreen(W32_HWND hwnd, W32_POINT* lpPt)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || !lpPt) return 0;
    if (pProc->fsW && pProc->fsHwnd == hwnd) return 1;
    RECT stArea;
    if (pWin->jgWinId != WINDOW_INVALIDID && GetWindowArea(pWin->jgWinId, &stArea))
    {
        lpPt->x += (stArea.iX1 + 2);
        lpPt->y += (stArea.iY1 + WINDOW_TITLEBAR_HEIGHT);
    }
    else
    {
        lpPt->x += (pWin->x + 2);
        lpPt->y += (pWin->y + WINDOW_TITLEBAR_HEIGHT);
    }
    return 1;
}

static int WIN32_ABI w32_ShowCursor(W32_BOOL bShow)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc) return 0;
    pProc->cursorShowCount += bShow ? 1 : -1;
    return pProc->cursorShowCount;
}

static W32_BOOL WIN32_ABI w32_ClipCursor(const W32_RECT* lpRect) { (void)lpRect; return 1; }
static W32_HCURSOR WIN32_ABI w32_SetCursor(W32_HCURSOR hCur) { return hCur; }

static W32_BOOL WIN32_ABI w32_AdjustWindowRect(W32_RECT* lpRect, DWORD dwStyle, W32_BOOL bMenu)
{
    (void)dwStyle; (void)bMenu;
    if (!lpRect) return 0;
    lpRect->left -= 2;
    lpRect->right += 2;
    lpRect->top -= WINDOW_TITLEBAR_HEIGHT;
    lpRect->bottom += 2;
    return 1;
}

static W32_BOOL WIN32_ABI w32_AdjustWindowRectEx(W32_RECT* lpRect, DWORD dwStyle, W32_BOOL bMenu, DWORD dwExStyle)
{ (void)dwExStyle; return w32_AdjustWindowRect(lpRect, dwStyle, bMenu); }

static long long WIN32_ABI w32_GetWindowLongPtrA(W32_HWND hwnd, int nIndex)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin) return 0;
    if (nIndex == -21) return (long long)pWin->userData; // GWLP_USERDATA
    if (nIndex == -16) return (long long)pWin->style;    // GWL_STYLE
    return 0;
}

static long long WIN32_ABI w32_SetWindowLongPtrA(W32_HWND hwnd, int nIndex, long long dwNew)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin) return 0;
    long long prev = 0;
    if (nIndex == -21) { prev = (long long)pWin->userData; pWin->userData = (QWORD)dwNew; }
    else if (nIndex == -16) { prev = (long long)pWin->style; pWin->style = (DWORD)dwNew; }
    return prev;
}

static W32_HWND WIN32_ABI w32_GetActiveWindow(void)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return pProc ? pProc->activeHwnd : NULL;
}

static W32_BOOL WIN32_ABI w32_SetForegroundWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    MoveWindowToTop(pWin->jgWinId);
    pProc->activeHwnd = hwnd;
    return 1;
}

static W32_BOOL WIN32_ABI w32_SetWindowPos(W32_HWND hwnd, W32_HWND hAfter, int x, int y, int cx, int cy, W32_UINT flags)
{
    (void)hAfter;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->isChild || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    if (!(flags & 0x0002)) MoveWindow(pWin->jgWinId, x, y); // SWP_NOMOVE
    if (!(flags & 0x0001) && cx > 4 && cy > WINDOW_TITLEBAR_HEIGHT + 2)
        Win32_ResizeWindowClient(pProc, hwnd, cx - 4, cy - WINDOW_TITLEBAR_HEIGHT - 2);
    return 1;
}

static W32_HWND WIN32_ABI w32_GetDesktopWindow(void) { return NULL; }

static W32_BOOL WIN32_ABI w32_GetKeyboardState(BYTE* lpKeyState)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    if (!pProc || !lpKeyState) return 0;
    int i;
    for (i = 0; i < 256; i++) lpKeyState[i] = pProc->keyState[i] ? 0x80 : 0x00;
    return 1;
}

static W32_UINT WIN32_ABI w32_MapVirtualKeyA(W32_UINT uCode, W32_UINT uMapType)
{ (void)uMapType; return uCode; }

static W32_BOOL WIN32_ABI w32_InvalidateRgn(W32_HWND hwnd, void* hRgn, W32_BOOL bErase)
{ (void)hRgn; return w32_InvalidateRect(hwnd, NULL, bErase); }

// ============================================================================
// Phase 3 Extensions: Clipboard, Menus, Scrollbars, StretchDIBits & GDI/User32
// ============================================================================

// --- Global Kernel Clipboard (CF_TEXT=1, CF_UNICODETEXT=13) ---
#define W32_CF_TEXT         1
#define W32_CF_UNICODETEXT  13
#define W32_CLIP_MAX_BYTES  16384

static char*     gs_pcClipText = NULL;
static W32_WCHAR* gs_pwClipUni = NULL;
static BOOL      gs_bClipHasData = FALSE;
static BOOL      gs_bClipLockInit = FALSE;
static MUTEX     gs_stClipLock;

static void clip_ensure_init(void)
{
    if (!gs_bClipLockInit)
    {
        InitializeMutex(&gs_stClipLock);
        gs_bClipLockInit = TRUE;
    }
}

static W32_BOOL WIN32_ABI w32_OpenClipboard(W32_HWND hwnd)
{
    (void)hwnd;
    clip_ensure_init();
    return 1;
}
static W32_BOOL WIN32_ABI w32_CloseClipboard(void) { return 1; }
static W32_BOOL WIN32_ABI w32_EmptyClipboard(void)
{
    clip_ensure_init();
    Lock(&gs_stClipLock);
    gs_bClipHasData = FALSE;
    if (gs_pcClipText) gs_pcClipText[0] = '\0';
    if (gs_pwClipUni)  gs_pwClipUni[0] = 0;
    Unlock(&gs_stClipLock);
    return 1;
}
static W32_HANDLE WIN32_ABI w32_SetClipboardData(W32_UINT uFormat, W32_HANDLE hMem)
{
    clip_ensure_init();
    if (!hMem) return NULL;
    Lock(&gs_stClipLock);
    if (!gs_pcClipText) gs_pcClipText = (char*)AllocateMemory(W32_CLIP_MAX_BYTES);
    if (!gs_pwClipUni)  gs_pwClipUni  = (W32_WCHAR*)AllocateMemory(W32_CLIP_MAX_BYTES * 2);
    if (gs_pcClipText && gs_pwClipUni)
    {
        if (uFormat == W32_CF_TEXT)
        {
            g_strncpy(gs_pcClipText, (const char*)hMem, W32_CLIP_MAX_BYTES);
            Win32_AsciiToWide(gs_pcClipText, gs_pwClipUni, W32_CLIP_MAX_BYTES);
            gs_bClipHasData = TRUE;
        }
        else if (uFormat == W32_CF_UNICODETEXT)
        {
            Win32_WideToAscii((const W32_WCHAR*)hMem, gs_pcClipText, W32_CLIP_MAX_BYTES);
            Win32_AsciiToWide(gs_pcClipText, gs_pwClipUni, W32_CLIP_MAX_BYTES);
            gs_bClipHasData = TRUE;
        }
    }
    Unlock(&gs_stClipLock);
    return hMem;
}
static W32_HANDLE WIN32_ABI w32_GetClipboardData(W32_UINT uFormat)
{
    clip_ensure_init();
    if (!gs_bClipHasData) return NULL;
    if (uFormat == W32_CF_TEXT) return (W32_HANDLE)gs_pcClipText;
    if (uFormat == W32_CF_UNICODETEXT) return (W32_HANDLE)gs_pwClipUni;
    return NULL;
}
static W32_BOOL WIN32_ABI w32_IsClipboardFormatAvailable(W32_UINT uFormat)
{
    if (!gs_bClipHasData) return 0;
    return (uFormat == W32_CF_TEXT || uFormat == W32_CF_UNICODETEXT) ? 1 : 0;
}
static W32_UINT WIN32_ABI w32_EnumClipboardFormats(W32_UINT uFormat)
{
    if (!gs_bClipHasData) return 0;
    if (uFormat == 0) return W32_CF_TEXT;
    if (uFormat == W32_CF_TEXT) return W32_CF_UNICODETEXT;
    return 0;
}

// --- Win32 Menus (CreateMenu, CreatePopupMenu, AppendMenu, TrackPopupMenu) ---
#define W32_MAX_MENUS       32
#define W32_MAX_MENU_ITEMS  16
#define H_MENU_BASE         0x7000ULL

typedef struct {
    BOOL  used;
    DWORD flags;
    QWORD idOrSubMenu;
    char  text[48];
} W32_MENU_ITEM;

typedef struct {
    BOOL used;
    BOOL isPopup;
    int  itemCount;
    W32_MENU_ITEM items[W32_MAX_MENU_ITEMS];
} W32_MENU_OBJ;

static W32_MENU_OBJ* gs_pMenuPool = NULL;
static QWORD gs_vWinMenuHandle[WIN32_MAX_WINDOWS];

static W32_MENU_OBJ* menu_pool(void)
{
    if (!gs_pMenuPool)
    {
        gs_pMenuPool = (W32_MENU_OBJ*)AllocateMemory(sizeof(W32_MENU_OBJ) * W32_MAX_MENUS);
        if (gs_pMenuPool) MemSet(gs_pMenuPool, 0, sizeof(W32_MENU_OBJ) * W32_MAX_MENUS);
    }
    return gs_pMenuPool;
}

static int hmenu_to_idx(W32_HANDLE hMenu)
{
    QWORD v = (QWORD)hMenu;
    if (v >= H_MENU_BASE && v < H_MENU_BASE + W32_MAX_MENUS)
        return (int)(v - H_MENU_BASE);
    return -1;
}

static W32_HANDLE menu_alloc(BOOL isPopup)
{
    W32_MENU_OBJ* pool = menu_pool();
    if (!pool) return NULL;
    for (int i = 0; i < W32_MAX_MENUS; i++)
    {
        if (!pool[i].used)
        {
            MemSet(&pool[i], 0, sizeof(W32_MENU_OBJ));
            pool[i].used = TRUE;
            pool[i].isPopup = isPopup;
            return (W32_HANDLE)(H_MENU_BASE + (QWORD)i);
        }
    }
    return NULL;
}

static W32_HANDLE WIN32_ABI w32_CreateMenu(void)      { return menu_alloc(FALSE); }
static W32_HANDLE WIN32_ABI w32_CreatePopupMenu(void) { return menu_alloc(TRUE); }
static W32_BOOL WIN32_ABI w32_DestroyMenu(W32_HANDLE hMenu)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0;
    pool[idx].used = FALSE;
    return 1;
}
static W32_BOOL WIN32_ABI w32_AppendMenuA(W32_HANDLE hMenu, W32_UINT uFlags, QWORD uIDNewItem, const char* lpNewItem)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || pool[idx].itemCount >= W32_MAX_MENU_ITEMS) return 0;
    W32_MENU_ITEM* it = &pool[idx].items[pool[idx].itemCount++];
    it->used = TRUE;
    it->flags = uFlags;
    it->idOrSubMenu = uIDNewItem;
    if (lpNewItem && !(uFlags & 0x0800)) // !MF_SEPARATOR
        g_strncpy(it->text, lpNewItem, sizeof(it->text));
    else
        strcpy(it->text, "---");
    return 1;
}
static W32_BOOL WIN32_ABI w32_AppendMenuW(W32_HANDLE hMenu, W32_UINT uFlags, QWORD uIDNewItem, const W32_WCHAR* lpNewItemW)
{
    char tmp[48];
    tmp[0] = '\0';
    if (lpNewItemW && !(uFlags & 0x0800)) Win32_WideToAscii(lpNewItemW, tmp, sizeof(tmp));
    return w32_AppendMenuA(hMenu, uFlags, uIDNewItem, tmp[0] ? tmp : NULL);
}
static W32_BOOL WIN32_ABI w32_InsertMenuA(W32_HANDLE hMenu, W32_UINT uPos, W32_UINT uFlags, QWORD uIDNewItem, const char* lpNewItem)
{
    (void)uPos;
    return w32_AppendMenuA(hMenu, uFlags, uIDNewItem, lpNewItem);
}
static W32_BOOL WIN32_ABI w32_SetMenu(W32_HWND hwnd, W32_HANDLE hMenu)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0) return 0;
    gs_vWinMenuHandle[wi] = (QWORD)hMenu;
    return 1;
}
static W32_HANDLE WIN32_ABI w32_GetMenu(W32_HWND hwnd)
{
    int wi = hwnd_to_idx(hwnd);
    return (wi >= 0) ? (W32_HANDLE)gs_vWinMenuHandle[wi] : NULL;
}
static W32_BOOL WIN32_ABI w32_DrawMenuBar(W32_HWND hwnd) { (void)hwnd; return 1; }
static W32_HANDLE WIN32_ABI w32_GetSubMenu(W32_HANDLE hMenu, int nPos)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || nPos < 0 || nPos >= pool[idx].itemCount) return NULL;
    return (W32_HANDLE)pool[idx].items[nPos].idOrSubMenu;
}
static W32_BOOL WIN32_ABI w32_EnableMenuItem(W32_HANDLE hMenu, W32_UINT uID, W32_UINT uEnable)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0;
    for (int i = 0; i < pool[idx].itemCount; i++)
    {
        if (pool[idx].items[i].idOrSubMenu == uID)
        {
            if (uEnable & 0x0003) pool[idx].items[i].flags |= 0x0001; // MF_GRAYED
            else pool[idx].items[i].flags &= ~0x0003U;
            return 1;
        }
    }
    return 0;
}
static DWORD WIN32_ABI w32_CheckMenuItem(W32_HANDLE hMenu, W32_UINT uID, W32_UINT uCheck)
{
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used) return 0xFFFFFFFFU;
    for (int i = 0; i < pool[idx].itemCount; i++)
    {
        if (pool[idx].items[i].idOrSubMenu == uID)
        {
            DWORD prev = pool[idx].items[i].flags & 0x0008;
            if (uCheck & 0x0008) pool[idx].items[i].flags |= 0x0008;
            else pool[idx].items[i].flags &= ~0x0008U;
            return prev;
        }
    }
    return 0xFFFFFFFFU;
}
static W32_BOOL WIN32_ABI w32_TrackPopupMenu(W32_HANDLE hMenu, W32_UINT uFlags, int x, int y,
                                             int nReserved, W32_HWND hWnd, const W32_RECT* prcRect)
{
    (void)nReserved; (void)prcRect;
    W32_MENU_OBJ* pool = menu_pool();
    int idx = hmenu_to_idx(hMenu);
    if (!pool || idx < 0 || !pool[idx].used || pool[idx].itemCount <= 0) return 0;

    int count = pool[idx].itemCount;
    int itemH = 22;
    int popW = 180;
    int popH = count * itemH + 6;
    RECT scr; GetScreenArea(&scr);
    if (x + popW > scr.iX2) x = scr.iX2 - popW - 4;
    if (y + popH > scr.iY2 - 32) y = scr.iY2 - 32 - popH;
    if (x < 2) x = 2;
    if (y < 2) y = 2;

    QWORD wid = CreateWindow(x, y, popW, popH, WINDOW_FLAGS_SHOW, "SYS_W32MENU");
    if (wid == WINDOW_INVALIDID) return 0;

    int hover = -1;
    DWORD chosenId = 0;
    BOOL redraw = TRUE;
    EVENT ev;
    while (1)
    {
        if (redraw)
        {
            redraw = FALSE;
            DrawRect(wid, 0, 0, popW - 1, popH - 1, RGB(244, 246, 250), TRUE);
            DrawRect(wid, 0, 0, popW - 1, popH - 1, RGB(110, 126, 150), FALSE);
            for (int i = 0; i < count; i++)
            {
                int iy = 3 + i * itemH;
                W32_MENU_ITEM* it = &pool[idx].items[i];
                if (it->flags & 0x0800)
                {
                    DrawLine(wid, 8, iy + itemH / 2, popW - 9, iy + itemH / 2, RGB(190, 198, 210));
                    continue;
                }
                COLOR bg = (i == hover) ? RGB(0, 120, 215) : RGB(244, 246, 250);
                COLOR fg = (it->flags & 0x0001) ? RGB(140, 148, 160) :
                           ((i == hover) ? RGB(255, 255, 255) : RGB(20, 26, 36));
                DrawRect(wid, 2, iy, popW - 3, iy + itemH - 1, bg, TRUE);
                char disp[52];
                SPrintf(disp, "%s%s", (it->flags & 0x0008) ? "* " : "  ", it->text);
                DrawText(wid, 6, iy + 3, fg, bg, disp, (int)strlen(disp));
            }
            UpdateScreenByID(wid);
        }
        if (!ReceiveEventFromWindowQueue(wid, &ev)) { Sleep(6); continue; }
        if (ev.qwType == EVENT_WINDOW_DESELECT || ev.qwType == EVENT_WINDOW_CLOSE) break;
        if (ev.qwType == EVENT_KEY_DOWN && ev.stKeyEvent.bASCIICode == KEY_ESC) break;
        if (ev.qwType == EVENT_MOUSE_MOVE)
        {
            int nh = (ev.stMouseEvent.stPoint.iY - 3) / itemH;
            if (nh < 0 || nh >= count) nh = -1;
            if (nh != hover) { hover = nh; redraw = TRUE; }
        }
        else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
        {
            int ci = (ev.stMouseEvent.stPoint.iY - 3) / itemH;
            if (ci >= 0 && ci < count)
            {
                W32_MENU_ITEM* it = &pool[idx].items[ci];
                if (!(it->flags & (0x0800 | 0x0001)))
                {
                    chosenId = (DWORD)it->idOrSubMenu;
                    break;
                }
            }
        }
    }
    DeleteWindow(wid);
    if (chosenId != 0)
    {
        if (uFlags & 0x0100) return (W32_BOOL)chosenId; // TPM_RETURNCMD
        if (hWnd) w32_PostMessageA(hWnd, W32_WM_COMMAND, (W32_WPARAM)chosenId, 0);
        return 1;
    }
    return 0;
}

// --- Win32 Scrollbars ---
typedef struct {
    DWORD cbSize;
    DWORD fMask;
    int   nMin;
    int   nMax;
    DWORD nPage;
    int   nPos;
    int   nTrackPos;
} W32_SCROLLINFO;

static W32_SCROLLINFO gs_vWinScroll[WIN32_MAX_WINDOWS][2]; // 0=SB_HORZ, 1=SB_VERT

static int WIN32_ABI w32_SetScrollInfo(W32_HWND hwnd, int nBar, const W32_SCROLLINFO* lpsi, W32_BOOL redraw)
{
    (void)redraw;
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !lpsi || (nBar != 0 && nBar != 1)) return 0;
    W32_SCROLLINFO* s = &gs_vWinScroll[wi][nBar];
    if (lpsi->fMask & 0x0001) { s->nMin = lpsi->nMin; s->nMax = lpsi->nMax; }
    if (lpsi->fMask & 0x0002) { s->nPage = lpsi->nPage; }
    if (lpsi->fMask & 0x0004) { s->nPos = lpsi->nPos; s->nTrackPos = lpsi->nPos; }
    if (s->nPos < s->nMin) s->nPos = s->nMin;
    if (s->nMax > s->nMin && s->nPos > s->nMax) s->nPos = s->nMax;
    return s->nPos;
}
static W32_BOOL WIN32_ABI w32_GetScrollInfo(W32_HWND hwnd, int nBar, W32_SCROLLINFO* lpsi)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || !lpsi || (nBar != 0 && nBar != 1)) return 0;
    W32_SCROLLINFO* s = &gs_vWinScroll[wi][nBar];
    if (lpsi->fMask & 0x0001) { lpsi->nMin = s->nMin; lpsi->nMax = s->nMax; }
    if (lpsi->fMask & 0x0002) { lpsi->nPage = s->nPage; }
    if (lpsi->fMask & 0x0004) { lpsi->nPos = s->nPos; }
    if (lpsi->fMask & 0x0010) { lpsi->nTrackPos = s->nTrackPos; }
    return 1;
}
static W32_BOOL WIN32_ABI w32_SetScrollRange(W32_HWND hwnd, int nBar, int nMin, int nMax, W32_BOOL bRedraw)
{
    W32_SCROLLINFO si; MemSet(&si, 0, sizeof(si));
    si.cbSize = sizeof(si); si.fMask = 0x0001; si.nMin = nMin; si.nMax = nMax;
    w32_SetScrollInfo(hwnd, nBar, &si, bRedraw);
    return 1;
}
static W32_BOOL WIN32_ABI w32_GetScrollRange(W32_HWND hwnd, int nBar, int* lpMin, int* lpMax)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    if (lpMin) *lpMin = gs_vWinScroll[wi][nBar].nMin;
    if (lpMax) *lpMax = gs_vWinScroll[wi][nBar].nMax;
    return 1;
}
static int WIN32_ABI w32_SetScrollPos(W32_HWND hwnd, int nBar, int nPos, W32_BOOL bRedraw)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    int old = gs_vWinScroll[wi][nBar].nPos;
    W32_SCROLLINFO si; MemSet(&si, 0, sizeof(si));
    si.cbSize = sizeof(si); si.fMask = 0x0004; si.nPos = nPos;
    w32_SetScrollInfo(hwnd, nBar, &si, bRedraw);
    return old;
}
static int WIN32_ABI w32_GetScrollPos(W32_HWND hwnd, int nBar)
{
    int wi = hwnd_to_idx(hwnd);
    if (wi < 0 || (nBar != 0 && nBar != 1)) return 0;
    return gs_vWinScroll[wi][nBar].nPos;
}
static W32_BOOL WIN32_ABI w32_ShowScrollBar(W32_HWND hwnd, int wBar, W32_BOOL bShow)
{ (void)hwnd; (void)wBar; (void)bShow; return 1; }

// --- GDI DIB & Frame / Metrics Additions ---
static inline DWORD w32_avg2_swar(DWORD a, DWORD b)
{
    return ((a & 0x00FEFEFEU) >> 1) + ((b & 0x00FEFEFEU) >> 1) + (a & b & 0x00010101U);
}

static inline DWORD w32_lerp_swar(DWORD c0, DWORD c1, DWORD f)
{
    DWORD inv = 256U - f;
    DWORD rb = ((((c0 & 0x00FF00FFU) * inv) + ((c1 & 0x00FF00FFU) * f) + 0x00800080U) >> 8) & 0x00FF00FFU;
    DWORD g  = ((((c0 & 0x0000FF00U) * inv) + ((c1 & 0x0000FF00U) * f) + 0x00008000U) >> 8) & 0x0000FF00U;
    return rb | g;
}

static int WIN32_ABI w32_StretchDIBits(W32_HDC hdc, int xDest, int yDest, int dstW, int dstH,
                                       int xSrc, int ySrc, int srcW, int srcH,
                                       const void* lpBits, const W32_BITMAPINFO* lpbmi,
                                       W32_UINT iUsage, DWORD rop)
{
    (void)iUsage; (void)rop;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lpBits || !lpbmi || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];

    int bmW = lpbmi->bmiHeader.biWidth;
    int bmH = lpbmi->bmiHeader.biHeight;
    BOOL topDown = (bmH < 0);
    if (bmH < 0) bmH = -bmH;
    int bpp = lpbmi->bmiHeader.biBitCount;
    if (bmW <= 0 || bmH <= 0 || (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return 0;

    int stride = ((bmW * bpp + 31) / 32) * 4;
    const BYTE* bits = (const BYTE*)lpBits;
    const DWORD* pal = (const DWORD*)((const BYTE*)lpbmi + lpbmi->bmiHeader.biSize);
    BOOL isRgb565 = (bpp == 16 && lpbmi->bmiHeader.biCompression == 3 && pal[0] == 0xF800);

    /* High-quality 32-bit BGRA -> MemDC direct row blit:
     * 1) 1:1 exact pixel copy when src == dst
     * 2) 4-tap SWAR supersampled box filter when downscaling >= 1.5x (crisp, zero grass/edge aliasing)
     * 3) Centered 2x2 SWAR bilinear interpolation for mild downscale / upscale */
    if (dc->isMemDC && bpp == 32 && dc->bitmapIdx >= 0 && dc->bitmapIdx < WIN32_MAX_BITMAPS)
    {
        WIN32_BITMAP* bm = &pProc->bitmaps[dc->bitmapIdx];
        if (!bm->used || !bm->pixels) return 0;
        int dyStart = (yDest < 0) ? -yDest : 0;
        int dyEnd = (yDest + dstH > bm->h) ? (bm->h - yDest) : dstH;
        int dxStart = (xDest < 0) ? -xDest : 0;
        int dxEnd = (xDest + dstW > bm->w) ? (bm->w - xDest) : dstW;
        if (dyStart >= dyEnd || dxStart >= dxEnd) return srcH;

        int maxSx = bmW - 1;
        int maxSy = bmH - 1;

        if (dstW == srcW && dstH == srcH)
        {
            for (int dy = dyStart; dy < dyEnd; dy++)
            {
                int sy = ySrc + dy;
                if ((unsigned)sy >= (unsigned)bmH) continue;
                int rowIdx = topDown ? sy : (bmH - 1 - sy);
                const DWORD* srcRow = (const DWORD*)(bits + (QWORD)rowIdx * (QWORD)stride);
                COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;
                if (xSrc + dxStart >= 0 && xSrc + dxEnd <= bmW)
                {
                    MemCpy(dstRow + xDest + dxStart, srcRow + xSrc + dxStart, (QWORD)(dxEnd - dxStart) * 4);
                }
                else
                {
                    for (int dx = dxStart; dx < dxEnd; dx++)
                    {
                        int sx = xSrc + dx;
                        if ((unsigned)sx < (unsigned)bmW)
                            dstRow[xDest + dx] = srcRow[sx] & 0x00FFFFFFU;
                    }
                }
            }
            return srcH;
        }

        if (srcW * 2 >= dstW * 3 || srcH * 2 >= dstH * 3)
        {
            /* 4-tap supersampled box downscaler (samples at 0.25 and 0.75 of each dst pixel's src footprint) */
            QWORD xStep = ((QWORD)srcW << 16) / (QWORD)dstW;
            QWORD yStep = ((QWORD)srcH << 16) / (QWORD)dstH;
            QWORD xQ1 = xStep >> 2;
            QWORD xQ3 = xQ1 + (xStep >> 1);
            QWORD yQ1 = yStep >> 2;
            QWORD yQ3 = yQ1 + (yStep >> 1);
            QWORD uBaseStart = (QWORD)dxStart * xStep;

            for (int dy = dyStart; dy < dyEnd; dy++)
            {
                QWORD vBase = (QWORD)dy * yStep;
                int sy0 = ySrc + (int)((vBase + yQ1) >> 16);
                int sy1 = ySrc + (int)((vBase + yQ3) >> 16);
                if (sy0 < 0) sy0 = 0;
                else if (sy0 > maxSy) sy0 = maxSy;
                if (sy1 < 0) sy1 = 0;
                else if (sy1 > maxSy) sy1 = maxSy;

                int r0 = topDown ? sy0 : (bmH - 1 - sy0);
                int r1 = topDown ? sy1 : (bmH - 1 - sy1);
                const DWORD* srcRow0 = (const DWORD*)(bits + (QWORD)r0 * (QWORD)stride);
                const DWORD* srcRow1 = (const DWORD*)(bits + (QWORD)r1 * (QWORD)stride);
                COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;

                QWORD uBase = uBaseStart;
                for (int dx = dxStart; dx < dxEnd; dx++)
                {
                    int sx0 = xSrc + (int)((uBase + xQ1) >> 16);
                    int sx1 = xSrc + (int)((uBase + xQ3) >> 16);
                    uBase += xStep;
                    if (sx0 < 0) sx0 = 0;
                    else if (sx0 > maxSx) sx0 = maxSx;
                    if (sx1 < 0) sx1 = 0;
                    else if (sx1 > maxSx) sx1 = maxSx;

                    DWORD topAvg = w32_avg2_swar(srcRow0[sx0] & 0x00FFFFFFU, srcRow0[sx1] & 0x00FFFFFFU);
                    DWORD botAvg = w32_avg2_swar(srcRow1[sx0] & 0x00FFFFFFU, srcRow1[sx1] & 0x00FFFFFFU);
                    dstRow[xDest + dx] = w32_avg2_swar(topAvg, botAvg);
                }
            }
            return srcH;
        }

        /* Centered-pixel 2x2 SWAR Bilinear Filter for smooth scaling (branchless interior 32-bit fixed point) */
        long long xStep = ((long long)srcW << 16) / (long long)dstW;
        long long yStep = ((long long)srcH << 16) / (long long)dstH;
        long long uStart = ((long long)dxStart * xStep) + (xStep >> 1) - 32768LL;

        int dxLeftEnd = dxStart;
        {
            long long uT = uStart;
            while (dxLeftEnd < dxEnd && (xSrc + (int)(uT >> 16)) < 0)
            {
                uT += xStep;
                dxLeftEnd++;
            }
        }
        int dxFastEnd = dxEnd;
        while (dxFastEnd > dxLeftEnd)
        {
            long long uLast = uStart + (long long)(dxFastEnd - 1 - dxStart) * xStep;
            if ((xSrc + (int)(uLast >> 16)) < maxSx) break;
            dxFastEnd--;
        }

        for (int dy = dyStart; dy < dyEnd; dy++)
        {
            long long vPos = ((long long)dy * yStep) + (yStep >> 1) - 32768LL;
            int sy0 = ySrc + (int)(vPos >> 16);
            DWORD fy = (DWORD)((vPos >> 8) & 0xFF);
            if (vPos < 0) { sy0 = ySrc; fy = 0; }
            int sy1 = sy0 + 1;
            if (sy0 < 0) { sy0 = 0; fy = 0; }
            else if (sy0 >= maxSy) { sy0 = maxSy; sy1 = maxSy; fy = 0; }
            if (sy1 > maxSy) sy1 = maxSy;

            int r0 = topDown ? sy0 : (bmH - 1 - sy0);
            int r1 = topDown ? sy1 : (bmH - 1 - sy1);
            const DWORD* srcRow0 = (const DWORD*)(bits + (QWORD)r0 * (QWORD)stride);
            const DWORD* srcRow1 = (const DWORD*)(bits + (QWORD)r1 * (QWORD)stride);
            COLOR* dstRow = bm->pixels + (QWORD)(yDest + dy) * (QWORD)bm->w;

            long long uPos = uStart;
            int dx = dxStart;
            for (; dx < dxLeftEnd; dx++)
            {
                uPos += xStep;
                DWORD c0 = srcRow0[0] & 0x00FFFFFFU;
                DWORD c1 = srcRow1[0] & 0x00FFFFFFU;
                dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy);
            }
            if (dx < dxFastEnd && xSrc >= 0 && uPos >= 0)
            {
                DWORD u32 = (DWORD)uPos + ((DWORD)xSrc << 16);
                DWORD xS32 = (DWORD)xStep;
                for (; dx < dxFastEnd; dx++)
                {
                    int sx0 = (int)(u32 >> 16);
                    DWORD fx = (u32 >> 8) & 0xFFU;
                    u32 += xS32;
                    DWORD p00 = srcRow0[sx0], p01 = srcRow0[sx0 + 1];
                    DWORD p10 = srcRow1[sx0], p11 = srcRow1[sx0 + 1];
                    DWORD c0 = w32_lerp_swar(p00, p01, fx);
                    DWORD c1 = w32_lerp_swar(p10, p11, fx);
                    dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy) & 0x00FFFFFFU;
                }
                uPos = (long long)u32 - ((long long)xSrc << 16);
            }
            for (; dx < dxEnd; dx++)
            {
                int sx0 = xSrc + (int)(uPos >> 16);
                DWORD fx = (DWORD)((uPos >> 8) & 0xFF);
                uPos += xStep;
                if (sx0 < 0) { sx0 = 0; fx = 0; }
                int sx1 = sx0 + 1;
                if (sx0 >= maxSx) { sx0 = maxSx; sx1 = maxSx; fx = 0; }
                if (sx1 > maxSx) sx1 = maxSx;

                DWORD c0 = w32_lerp_swar(srcRow0[sx0] & 0x00FFFFFFU, srcRow0[sx1] & 0x00FFFFFFU, fx);
                DWORD c1 = w32_lerp_swar(srcRow1[sx0] & 0x00FFFFFFU, srcRow1[sx1] & 0x00FFFFFFU, fx);
                dstRow[xDest + dx] = w32_lerp_swar(c0, c1, fy);
            }
        }
        return srcH;
    }

    /* Fast direct-to-window 32-bit BGRA StretchDIBits: lock window ONCE per frame,
     * reuse scaled rows vertically when sy == prevSy, and step interior pixels with
     * 32-bit 16.16 fixed-point math (no per-pixel lock/divide/bounds check!). */
    if (!dc->isMemDC && bpp == 32 && dc->winIdx >= 0 && dc->winIdx < WIN32_MAX_WINDOWS)
    {
        WIN32_WINDOW* pWin = &pProc->windows[dc->winIdx];
        if (!pWin->used || pWin->jgWinId == WINDOW_INVALIDID) return 0;
        WINDOW* pstWindow = GetWindowWithWindowLock(pWin->jgWinId);
        if (pstWindow && pstWindow->pstWindowBuffer)
        {
            int winW = pstWindow->stArea.iX2 - pstWindow->stArea.iX1 + 1;
            int winH = pstWindow->stArea.iY2 - pstWindow->stArea.iY1 + 1;
            int baseY = WINDOW_TITLEBAR_HEIGHT + yDest;
            int dyStart = (baseY < 0) ? -baseY : 0;
            int dyEnd = (baseY + dstH > winH) ? (winH - baseY) : dstH;
            int dxStart = (xDest < 0) ? -xDest : 0;
            int dxEnd = (xDest + dstW > winW) ? (winW - xDest) : dstW;
            if (dyStart < dyEnd && dxStart < dxEnd)
            {
                QWORD xStep64 = ((QWORD)srcW << 16) / (QWORD)dstW;
                QWORD yStep64 = ((QWORD)srcH << 16) / (QWORD)dstH;
                QWORD v = (QWORD)dyStart * yStep64;
                QWORD uStart64 = (QWORD)dxStart * xStep64;
                QWORD uEnd64 = (QWORD)dxEnd * xStep64;
                BOOL exact1to1 = (dstW == srcW && xSrc + dxStart >= 0 && xSrc + dxEnd <= bmW);
                BOOL fastX = (!exact1to1 && srcW > 0 && dstW > 0 &&
                              xSrc >= 0 &&
                              xSrc + (int)(((QWORD)(dxEnd - 1) * xStep64) >> 16) < bmW &&
                              xStep64 < 0x10000000ULL &&
                              uStart64 < 0x80000000ULL &&
                              uEnd64 < 0xF0000000ULL);
                DWORD xStep32 = (DWORD)xStep64;
                DWORD uStart32 = (DWORD)uStart64;
                int prevSy = -1;
                const COLOR* prevDstRow = NULL;
                int copyBytes = (dxEnd - dxStart) * 4;
                for (int dy = dyStart; dy < dyEnd; dy++)
                {
                    int sy = ySrc + (int)(v >> 16);
                    v += yStep64;
                    if ((unsigned)sy >= (unsigned)bmH) continue;
                    COLOR* dstRow = pstWindow->pstWindowBuffer + (QWORD)(baseY + dy) * (QWORD)winW + xDest;
                    if (sy == prevSy && prevDstRow)
                    {
                        MemCpy(dstRow + dxStart, prevDstRow + dxStart, copyBytes);
                        continue;
                    }
                    int rowIdx = topDown ? sy : (bmH - 1 - sy);
                    const DWORD* srcRow = (const DWORD*)(bits + (QWORD)rowIdx * (QWORD)stride);
                    if (exact1to1)
                    {
                        MemCpy(dstRow + dxStart, srcRow + xSrc + dxStart, copyBytes);
                        prevSy = sy;
                        prevDstRow = dstRow;
                    }
                    else if (fastX)
                    {
                        const DWORD* srcBase = srcRow + xSrc;
                        DWORD u = uStart32;
                        int dx = dxStart;
                        /* Align first pixel if odd, then write 2 pixels per 64-bit store */
                        if (dx < dxEnd && (((QWORD)(dstRow + dx)) & 7ULL))
                        {
                            dstRow[dx++] = srcBase[u >> 16] & 0x00FFFFFFU;
                            u += xStep32;
                        }
                        QWORD* dstQ = (QWORD*)(dstRow + dx);
                        int pairs = (dxEnd - dx) >> 1;
                        for (int p = 0; p < pairs; p++)
                        {
                            QWORD p0 = (QWORD)(srcBase[u >> 16] & 0x00FFFFFFU);
                            u += xStep32;
                            QWORD p1 = (QWORD)(srcBase[u >> 16] & 0x00FFFFFFU);
                            u += xStep32;
                            dstQ[p] = p0 | (p1 << 32);
                        }
                        dx += pairs << 1;
                        if (dx < dxEnd)
                            dstRow[dx] = srcBase[u >> 16] & 0x00FFFFFFU;
                        prevSy = sy;
                        prevDstRow = dstRow;
                    }
                    else
                    {
                        QWORD u = uStart64;
                        for (int dx = dxStart; dx < dxEnd; dx++)
                        {
                            int sx = xSrc + (int)(u >> 16);
                            u += xStep64;
                            if ((unsigned)sx < (unsigned)bmW)
                                dstRow[dx] = srcRow[sx] & 0x00FFFFFFU;
                        }
                    }
                }
                Unlock(&pstWindow->stLock);
                RECT dirtyArea;
                dirtyArea.iX1 = xDest + dxStart;
                dirtyArea.iY1 = baseY + dyStart;
                dirtyArea.iX2 = xDest + dxEnd - 1;
                dirtyArea.iY2 = baseY + dyEnd - 1;
                UpdateScreenByWindowArea(pWin->jgWinId, &dirtyArea);
                return srcH;
            }
            Unlock(&pstWindow->stLock);
            return srcH;
        }
        if (pstWindow) Unlock(&pstWindow->stLock);
    }

    for (int dy = 0; dy < dstH; dy++)
    {
        int sy = ySrc + (dy * srcH) / dstH;
        if (sy < 0 || sy >= bmH) continue;
        int rowIdx = topDown ? sy : (bmH - 1 - sy);
        const BYTE* row = bits + (QWORD)rowIdx * (QWORD)stride;
        for (int dx = 0; dx < dstW; dx++)
        {
            int sx = xSrc + (dx * srcW) / dstW;
            if (sx < 0 || sx >= bmW) continue;
            COLOR col = 0;
            if (bpp == 32)
            {
                const BYTE* p = row + sx * 4;
                col = RGB(p[2], p[1], p[0]);
            }
            else if (bpp == 24)
            {
                const BYTE* p = row + sx * 3;
                col = RGB(p[2], p[1], p[0]);
            }
            else if (bpp == 16)
            {
                WORD px = ((const WORD*)row)[sx];
                if (isRgb565)
                {
                    BYTE r5 = (BYTE)((px >> 11) & 0x1F);
                    BYTE g6 = (BYTE)((px >> 5)  & 0x3F);
                    BYTE b5 = (BYTE)(px & 0x1F);
                    col = RGB((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2));
                }
                else
                {
                    BYTE r5 = (BYTE)((px >> 10) & 0x1F);
                    BYTE g5 = (BYTE)((px >> 5)  & 0x1F);
                    BYTE b5 = (BYTE)(px & 0x1F);
                    col = RGB((r5 << 3) | (r5 >> 2), (g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2));
                }
            }
            else if (bpp == 8)
            {
                DWORD pe = pal[row[sx]];
                col = RGB((pe >> 16) & 0xFF, (pe >> 8) & 0xFF, pe & 0xFF);
            }
            dc_put_pixel(pProc, dc, xDest + dx, yDest + dy, col);
        }
    }
    return srcH;
}

static int WIN32_ABI w32_SetDIBitsToDevice(W32_HDC hdc, int xDest, int yDest, DWORD w, DWORD h,
                                           int xSrc, int ySrc, W32_UINT startScan, W32_UINT cLines,
                                           const void* lpvBits, const W32_BITMAPINFO* lpbmi, W32_UINT colUse)
{
    (void)startScan; (void)cLines;
    return w32_StretchDIBits(hdc, xDest, yDest, (int)w, (int)h, xSrc, ySrc, (int)w, (int)h, lpvBits, lpbmi, colUse, 0);
}

static int WIN32_ABI w32_FrameRect(W32_HDC hdc, const W32_RECT* lprc, W32_HBRUSH hbr)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !lprc) return 0;
    COLOR col = Win32_ColorRefToJG(resolve_brush_color(pProc, hbr, pProc->dcs[dci].brushColor));
    WIN32_DC* dc = &pProc->dcs[dci];
    dc_draw_line(pProc, dc, lprc->left, lprc->top, lprc->right - 1, lprc->top, col, 1);
    dc_draw_line(pProc, dc, lprc->left, lprc->bottom - 1, lprc->right - 1, lprc->bottom - 1, col, 1);
    dc_draw_line(pProc, dc, lprc->left, lprc->top, lprc->left, lprc->bottom - 1, col, 1);
    dc_draw_line(pProc, dc, lprc->right - 1, lprc->top, lprc->right - 1, lprc->bottom - 1, col, 1);
    return 1;
}

static W32_BOOL WIN32_ABI w32_DrawEdge(W32_HDC hdc, W32_RECT* qrc, W32_UINT edge, W32_UINT grfFlags)
{
    (void)grfFlags;
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    int dci = hdc_to_idx(hdc);
    if (!pProc || dci < 0 || !qrc) return 0;
    WIN32_DC* dc = &pProc->dcs[dci];
    BOOL sunken = (edge & 0x000A) ? TRUE : FALSE;
    COLOR tl = sunken ? RGB(100, 108, 120) : RGB(242, 246, 252);
    COLOR br = sunken ? RGB(242, 246, 252) : RGB(100, 108, 120);
    dc_draw_line(pProc, dc, qrc->left, qrc->top, qrc->right - 1, qrc->top, tl, 1);
    dc_draw_line(pProc, dc, qrc->left, qrc->top, qrc->left, qrc->bottom - 1, tl, 1);
    dc_draw_line(pProc, dc, qrc->left, qrc->bottom - 1, qrc->right - 1, qrc->bottom - 1, br, 1);
    dc_draw_line(pProc, dc, qrc->right - 1, qrc->top, qrc->right - 1, qrc->bottom - 1, br, 1);
    return 1;
}

static W32_BOOL WIN32_ABI w32_DrawFocusRect(W32_HDC hdc, const W32_RECT* lprc)
{
    return w32_FrameRect(hdc, lprc, (W32_HBRUSH)(H_STOCK_BASE + W32_GRAY_BRUSH)) ? 1 : 0;
}

static W32_BOOL WIN32_ABI w32_InvertRect(W32_HDC hdc, const W32_RECT* lprc)
{
    return w32_FillRect(hdc, lprc, (W32_HBRUSH)(H_STOCK_BASE + W32_GRAY_BRUSH)) ? 1 : 0;
}

static int WIN32_ABI w32_SetStretchBltMode(W32_HDC hdc, int mode) { (void)hdc; return mode; }

static int WIN32_ABI w32_GetDeviceCaps(W32_HDC hdc, int index)
{
    (void)hdc;
    RECT r; GetScreenArea(&r);
    if (index == 8)  return GetRectangleWidth(&r);  // HORZRES
    if (index == 10) return GetRectangleHeight(&r); // VERTRES
    if (index == 12) return 32;                     // BITSPIXEL
    if (index == 14) return 1;                      // PLANES
    if (index == 88 || index == 90) return 96;      // LOGPIXELSX / Y
    return 0;
}

typedef struct {
    int tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading;
    int tmAveCharWidth, tmMaxCharWidth, tmWeight, tmOverhang;
    int tmDigitizedAspectX, tmDigitizedAspectY;
    BYTE tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar;
    BYTE tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} W32_TEXTMETRICA;

static W32_BOOL WIN32_ABI w32_GetTextMetricsA(W32_HDC hdc, W32_TEXTMETRICA* lptm)
{
    (void)hdc;
    if (!lptm) return 0;
    MemSet(lptm, 0, sizeof(W32_TEXTMETRICA));
    lptm->tmHeight = FONT_ENGLISHHEIGHT;
    lptm->tmAscent = 13;
    lptm->tmDescent = 3;
    lptm->tmAveCharWidth = FONT_ENGLISHWIDTH;
    lptm->tmMaxCharWidth = FONT_ENGLISHWIDTH;
    lptm->tmWeight = 400;
    lptm->tmFirstChar = 32;
    lptm->tmLastChar = 126;
    return 1;
}

static W32_BOOL WIN32_ABI w32_IsWindow(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    return Win32_GetWindowByHwnd(pProc, hwnd) ? 1 : 0;
}
static W32_BOOL WIN32_ABI w32_IsWindowVisible(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    return (pWin && pWin->used) ? 1 : 0;
}
static W32_BOOL WIN32_ABI w32_IsIconic(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    WINDOW* w = GetWindow(pWin->jgWinId);
    return (w && (w->dwFlags & WINDOW_FLAGS_MINIMIZED)) ? 1 : 0;
}
static W32_BOOL WIN32_ABI w32_IsZoomed(W32_HWND hwnd)
{
    WIN32_PROCESS* pProc = Win32_GetCurrentProcess();
    WIN32_WINDOW* pWin = Win32_GetWindowByHwnd(pProc, hwnd);
    if (!pWin || pWin->jgWinId == WINDOW_INVALIDID) return 0;
    WINDOW* w = GetWindow(pWin->jgWinId);
    return (w && (w->dwFlags & WINDOW_FLAGS_MAXIMIZED)) ? 1 : 0;
}
static W32_BOOL WIN32_ABI w32_BringWindowToTop(W32_HWND hwnd) { return w32_SetForegroundWindow(hwnd); }
static DWORD WIN32_ABI w32_GetDoubleClickTime(void) { return (DWORD)g_stUserSettings.iDoubleClickMs; }
static DWORD WIN32_ABI w32_GetSysColor(int nIndex)
{
    if (nIndex == 5)  return 0x00FFFFFF; // COLOR_WINDOW
    if (nIndex == 8)  return 0x00000000; // COLOR_WINDOWTEXT
    if (nIndex == 15) return 0x00F0F0F0; // COLOR_BTNFACE
    if (nIndex == 13) return 0x00D77800; // COLOR_HIGHLIGHT
    if (nIndex == 14) return 0x00FFFFFF; // COLOR_HIGHLIGHTTEXT
    return 0x00E0E0E0;
}
static W32_HBRUSH WIN32_ABI w32_GetSysColorBrush(int nIndex)
{
    if (nIndex == 5) return (W32_HBRUSH)(H_STOCK_BASE + W32_WHITE_BRUSH);
    return (W32_HBRUSH)(H_STOCK_BASE + W32_LTGRAY_BRUSH);
}
static W32_BOOL WIN32_ABI w32_SystemParametersInfoA(W32_UINT uiAction, W32_UINT uiParam, void* pvParam, W32_UINT fWinIni)
{
    (void)uiParam; (void)fWinIni;
    if (uiAction == 48 && pvParam) // SPI_GETWORKAREA
    {
        RECT r; GetScreenArea(&r);
        W32_RECT* wr = (W32_RECT*)pvParam;
        wr->left = 0; wr->top = 0;
        wr->right = GetRectangleWidth(&r);
        wr->bottom = GetRectangleHeight(&r) - 31;
        return 1;
    }
    return 1;
}

static W32_BOOL WIN32_ABI w32_UnregisterClassA(const char* cls, W32_HINSTANCE inst)
{ (void)cls; (void)inst; return 1; }
static W32_BOOL WIN32_ABI w32_UnregisterClassW(const W32_WCHAR* clsW, W32_HINSTANCE inst)
{ (void)clsW; (void)inst; return 1; }
static int WIN32_ABI w32_DrawTextExW(W32_HDC hdc, W32_WCHAR* txtW, int cch, W32_RECT* rc, W32_UINT fmt, void* dtp)
{ (void)dtp; return w32_DrawTextW(hdc, txtW, cch, rc, fmt); }
static W32_HANDLE WIN32_ABI w32_MonitorFromWindow(W32_HWND hwnd, DWORD flags)
{ (void)hwnd; (void)flags; return (W32_HANDLE)0x1001ULL; }
static int WIN32_ABI w32_AddFontResourceExW(const W32_WCHAR* p, DWORD fl, void* res)
{ (void)p; (void)fl; (void)res; return 1; }
static W32_BOOL WIN32_ABI w32_RemoveFontResourceExW(const W32_WCHAR* p, DWORD fl, void* res)
{ (void)p; (void)fl; (void)res; return 1; }
static int WIN32_ABI w32_SetMapMode(W32_HDC hdc, int mode)
{ (void)hdc; (void)mode; return 1; }
static W32_UINT WIN32_ABI w32_SetTextAlign(W32_HDC hdc, W32_UINT align)
{ (void)hdc; (void)align; return 0; }
static W32_BOOL WIN32_ABI w32_GetTextExtentPoint32W(W32_HDC hdc, const W32_WCHAR* sW, int len, W32_SIZE* lpSz)
{
    (void)hdc;
    if (!lpSz) return 0;
    lpSz->cx = 0;
    for (int i = 0; sW && ((len < 0) ? sW[i] != 0 : i < len); i++)
        lpSz->cx += (sW[i] >= 0x80 && jg_ucs_to_euckr(sW[i])) ? FONT_HANGULWIDTH : FONT_ENGLISHWIDTH;
    lpSz->cy = FONT_ENGLISHHEIGHT;
    return 1;
}
static W32_HGDIOBJ WIN32_ABI w32_GetCurrentObject(W32_HDC hdc, W32_UINT objType)
{
    (void)hdc;
    if (objType == 1) return (W32_HGDIOBJ)(H_STOCK_BASE + W32_BLACK_PEN);
    if (objType == 2) return (W32_HGDIOBJ)(H_STOCK_BASE + W32_WHITE_BRUSH);
    return (W32_HGDIOBJ)(H_STOCK_BASE + 17);
}
static W32_BOOL WIN32_ABI w32_SwapBuffers(W32_HDC hdc) { (void)hdc; return 1; }
static int WIN32_ABI w32_ChoosePixelFormat(W32_HDC hdc, const void* ppfd) { (void)hdc; (void)ppfd; return 1; }
static W32_BOOL WIN32_ABI w32_SetPixelFormat(W32_HDC hdc, int fmt, const void* ppfd) { (void)hdc; (void)fmt; (void)ppfd; return 1; }

// ============================================================================
// GUI / GDI / ComDlg32 Export Lookup Table
// ============================================================================
typedef struct { const char* name; void* func; } WIN32_GUI_EXPORT;

static const WIN32_GUI_EXPORT gs_vGuiExports[] = {
    // user32.dll
    { "RegisterClassA",         (void*)w32_RegisterClassA },
    { "RegisterClassW",         (void*)w32_RegisterClassW },
    { "RegisterClassExA",       (void*)w32_RegisterClassExA },
    { "RegisterClassExW",       (void*)w32_RegisterClassExW },
    { "UnregisterClassA",       (void*)w32_UnregisterClassA },
    { "UnregisterClassW",       (void*)w32_UnregisterClassW },
    { "CreateWindowExA",        (void*)w32_CreateWindowExA },
    { "CreateWindowExW",        (void*)w32_CreateWindowExW },
    { "ShowWindow",             (void*)w32_ShowWindow },
    { "UpdateWindow",           (void*)w32_UpdateWindow },
    { "DestroyWindow",          (void*)w32_DestroyWindow },
    { "SetWindowTextA",         (void*)w32_SetWindowTextA },
    { "SetWindowTextW",         (void*)w32_SetWindowTextW },
    { "GetWindowTextA",         (void*)w32_GetWindowTextA },
    { "GetWindowTextW",         (void*)w32_GetWindowTextW },
    { "GetWindowTextLengthA",   (void*)w32_GetWindowTextLengthA },
    { "GetWindowTextLengthW",   (void*)w32_GetWindowTextLengthA },
    { "GetDlgItem",             (void*)w32_GetDlgItem },
    { "SetDlgItemTextA",        (void*)w32_SetDlgItemTextA },
    { "GetDlgItemTextA",        (void*)w32_GetDlgItemTextA },
    { "EnableWindow",           (void*)w32_EnableWindow },
    { "MoveWindow",             (void*)w32_MoveWindow },
    { "GetClientRect",          (void*)w32_GetClientRect },
    { "GetWindowRect",          (void*)w32_GetWindowRect },
    { "JG_SetResizable",        (void*)w32_JG_SetResizable },
    { "JG_Notify",              (void*)w32_JG_Notify },
    { "InvalidateRect",         (void*)w32_InvalidateRect },
    { "SetFocus",               (void*)w32_SetFocus },
    { "GetFocus",               (void*)w32_GetFocus },
    { "SetCapture",             (void*)w32_SetCapture },
    { "ReleaseCapture",         (void*)w32_ReleaseCapture },
    { "GetAsyncKeyState",       (void*)w32_GetAsyncKeyState },
    { "GetKeyState",            (void*)w32_GetAsyncKeyState },
    { "GetDC",                  (void*)w32_GetDC },
    { "ReleaseDC",              (void*)w32_ReleaseDC },
    { "BeginPaint",             (void*)w32_BeginPaint },
    { "EndPaint",               (void*)w32_EndPaint },
    { "FillRect",               (void*)w32_FillRect },
    { "DrawTextA",              (void*)w32_DrawTextA },
    { "DrawTextW",              (void*)w32_DrawTextW },
    { "DrawTextExW",            (void*)w32_DrawTextExW },
    { "MonitorFromWindow",      (void*)w32_MonitorFromWindow },
    { "GetMessageA",            (void*)w32_GetMessageA },
    { "GetMessageW",            (void*)w32_GetMessageA },
    { "PeekMessageA",           (void*)w32_PeekMessageA },
    { "PeekMessageW",           (void*)w32_PeekMessageA },
    { "TranslateMessage",       (void*)w32_TranslateMessage },
    { "DispatchMessageA",       (void*)w32_DispatchMessageA },
    { "DispatchMessageW",       (void*)w32_DispatchMessageA },
    { "DefWindowProcA",         (void*)w32_DefWindowProcA },
    { "DefWindowProcW",         (void*)w32_DefWindowProcA },
    { "PostMessageA",           (void*)w32_PostMessageA },
    { "PostMessageW",           (void*)w32_PostMessageA },
    { "SendMessageA",           (void*)w32_SendMessageA },
    { "SendMessageW",           (void*)w32_SendMessageA },
    { "PostQuitMessage",        (void*)w32_PostQuitMessage },
    { "MessageBoxA",            (void*)w32_MessageBoxA },
    { "MessageBoxW",            (void*)w32_MessageBoxW },
    { "SetTimer",               (void*)w32_SetTimer },
    { "KillTimer",              (void*)w32_KillTimer },
    { "GetSystemMetrics",       (void*)w32_GetSystemMetrics },
    { "LoadCursorA",            (void*)w32_LoadCursorA },
    { "LoadCursorW",            (void*)w32_LoadCursorA },
    { "LoadIconA",              (void*)w32_LoadIconA },
    { "LoadIconW",              (void*)w32_LoadIconA },
    { "MessageBeep",            (void*)w32_MessageBeep },
    { "GetCursorPos",           (void*)w32_GetCursorPos },
    { "SetCursorPos",           (void*)w32_SetCursorPos },
    { "ScreenToClient",         (void*)w32_ScreenToClient },
    { "ClientToScreen",         (void*)w32_ClientToScreen },
    { "ShowCursor",             (void*)w32_ShowCursor },
    { "ClipCursor",             (void*)w32_ClipCursor },
    { "SetCursor",              (void*)w32_SetCursor },
    { "AdjustWindowRect",       (void*)w32_AdjustWindowRect },
    { "AdjustWindowRectEx",     (void*)w32_AdjustWindowRectEx },
    { "GetWindowLongA",         (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongA",         (void*)w32_SetWindowLongPtrA },
    { "GetWindowLongPtrA",      (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongPtrA",      (void*)w32_SetWindowLongPtrA },
    { "GetActiveWindow",        (void*)w32_GetActiveWindow },
    { "GetForegroundWindow",    (void*)w32_GetActiveWindow },
    { "SetForegroundWindow",    (void*)w32_SetForegroundWindow },
    { "SetWindowPos",           (void*)w32_SetWindowPos },
    { "GetDesktopWindow",       (void*)w32_GetDesktopWindow },
    { "GetKeyboardState",       (void*)w32_GetKeyboardState },
    { "MapVirtualKeyA",         (void*)w32_MapVirtualKeyA },
    { "InvalidateRgn",          (void*)w32_InvalidateRgn },
    // Clipboard
    { "OpenClipboard",          (void*)w32_OpenClipboard },
    { "CloseClipboard",         (void*)w32_CloseClipboard },
    { "EmptyClipboard",         (void*)w32_EmptyClipboard },
    { "SetClipboardData",       (void*)w32_SetClipboardData },
    { "GetClipboardData",       (void*)w32_GetClipboardData },
    { "IsClipboardFormatAvailable", (void*)w32_IsClipboardFormatAvailable },
    { "EnumClipboardFormats",   (void*)w32_EnumClipboardFormats },
    // Menus
    { "CreateMenu",             (void*)w32_CreateMenu },
    { "CreatePopupMenu",        (void*)w32_CreatePopupMenu },
    { "DestroyMenu",            (void*)w32_DestroyMenu },
    { "AppendMenuA",            (void*)w32_AppendMenuA },
    { "AppendMenuW",            (void*)w32_AppendMenuW },
    { "InsertMenuA",            (void*)w32_InsertMenuA },
    { "SetMenu",                (void*)w32_SetMenu },
    { "GetMenu",                (void*)w32_GetMenu },
    { "DrawMenuBar",            (void*)w32_DrawMenuBar },
    { "GetSubMenu",             (void*)w32_GetSubMenu },
    { "EnableMenuItem",         (void*)w32_EnableMenuItem },
    { "CheckMenuItem",          (void*)w32_CheckMenuItem },
    { "TrackPopupMenu",         (void*)w32_TrackPopupMenu },
    // Scrollbars
    { "SetScrollInfo",          (void*)w32_SetScrollInfo },
    { "GetScrollInfo",          (void*)w32_GetScrollInfo },
    { "SetScrollRange",         (void*)w32_SetScrollRange },
    { "GetScrollRange",         (void*)w32_GetScrollRange },
    { "SetScrollPos",           (void*)w32_SetScrollPos },
    { "GetScrollPos",           (void*)w32_GetScrollPos },
    { "ShowScrollBar",          (void*)w32_ShowScrollBar },
    // Window query / UI helpers
    { "FrameRect",              (void*)w32_FrameRect },
    { "DrawEdge",               (void*)w32_DrawEdge },
    { "DrawFocusRect",          (void*)w32_DrawFocusRect },
    { "InvertRect",             (void*)w32_InvertRect },
    { "IsWindow",               (void*)w32_IsWindow },
    { "IsWindowVisible",        (void*)w32_IsWindowVisible },
    { "IsIconic",               (void*)w32_IsIconic },
    { "IsZoomed",               (void*)w32_IsZoomed },
    { "BringWindowToTop",       (void*)w32_BringWindowToTop },
    { "GetDoubleClickTime",     (void*)w32_GetDoubleClickTime },
    { "GetSysColor",            (void*)w32_GetSysColor },
    { "GetSysColorBrush",       (void*)w32_GetSysColorBrush },
    { "SystemParametersInfoA",  (void*)w32_SystemParametersInfoA },
    { "GetWindowLongW",         (void*)w32_GetWindowLongPtrA },
    { "SetWindowLongW",         (void*)w32_SetWindowLongPtrA },

    // gdi32.dll
    { "GetStockObject",         (void*)w32_GetStockObject },
    { "CreateSolidBrush",       (void*)w32_CreateSolidBrush },
    { "CreatePen",              (void*)w32_CreatePen },
    { "CreateFontA",            (void*)w32_CreateFontA },
    { "CreateFontW",            (void*)w32_CreateFontA },
    { "CreateCompatibleDC",     (void*)w32_CreateCompatibleDC },
    { "DeleteDC",               (void*)w32_DeleteDC },
    { "CreateCompatibleBitmap", (void*)w32_CreateCompatibleBitmap },
    { "CreateDIBSection",       (void*)w32_CreateDIBSection },
    { "SelectObject",           (void*)w32_SelectObject },
    { "DeleteObject",           (void*)w32_DeleteObject },
    { "BitBlt",                 (void*)w32_BitBlt },
    { "StretchBlt",             (void*)w32_StretchBlt },
    { "StretchDIBits",          (void*)w32_StretchDIBits },
    { "SetDIBitsToDevice",      (void*)w32_SetDIBitsToDevice },
    { "SetStretchBltMode",      (void*)w32_SetStretchBltMode },
    { "GetDeviceCaps",          (void*)w32_GetDeviceCaps },
    { "GetTextMetricsA",        (void*)w32_GetTextMetricsA },
    { "PatBlt",                 (void*)w32_PatBlt },
    { "SetTextColor",           (void*)w32_SetTextColor },
    { "SetBkColor",             (void*)w32_SetBkColor },
    { "SetBkMode",              (void*)w32_SetBkMode },
    { "TextOutA",               (void*)w32_TextOutA },
    { "TextOutW",               (void*)w32_TextOutW },
    { "GetTextExtentPoint32A",  (void*)w32_GetTextExtentPoint32A },
    { "GetTextExtentPoint32W",  (void*)w32_GetTextExtentPoint32W },
    { "AddFontResourceExW",     (void*)w32_AddFontResourceExW },
    { "RemoveFontResourceExW",  (void*)w32_RemoveFontResourceExW },
    { "SetMapMode",             (void*)w32_SetMapMode },
    { "SetTextAlign",           (void*)w32_SetTextAlign },
    { "GetCurrentObject",       (void*)w32_GetCurrentObject },
    { "SwapBuffers",            (void*)w32_SwapBuffers },
    { "ChoosePixelFormat",      (void*)w32_ChoosePixelFormat },
    { "SetPixelFormat",         (void*)w32_SetPixelFormat },
    { "Rectangle",              (void*)w32_Rectangle },
    { "RoundRect",              (void*)w32_RoundRect },
    { "Ellipse",                (void*)w32_Ellipse },
    { "MoveToEx",               (void*)w32_MoveToEx },
    { "LineTo",                 (void*)w32_LineTo },
    { "Polyline",               (void*)w32_Polyline },
    { "Polygon",                (void*)w32_Polygon },
    { "SetPixel",               (void*)w32_SetPixel },
    { "GetPixel",               (void*)w32_GetPixel },

    // comdlg32.dll
    { "GetOpenFileNameA",       (void*)w32_GetOpenFileNameA },
    { "GetSaveFileNameA",       (void*)w32_GetSaveFileNameA },
    { NULL, NULL }
};

void* Win32_ResolveGUIImport(const char* szFuncName)
{
    if (!szFuncName) return NULL;
    int i;
    for (i = 0; gs_vGuiExports[i].name != NULL; i++)
    {
        if (strcmp(gs_vGuiExports[i].name, szFuncName) == 0)
            return gs_vGuiExports[i].func;
    }
    return NULL;
}
