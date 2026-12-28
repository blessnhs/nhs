/**
 *  파일 : VNCViewer.c
 *
 *  전체 기능 : 원격 화면(VNC, RFB 규약) 보기: 다른 PC의 화면을 창에 보여 주고 마우스와 키보드를 보낸다
 *    연결: 버전 맞추기 → 보안(암호 없음만 된다) → 화면 크기 받기 → 픽셀 형식을 RGB565로 → 화면 달라고 부탁하기
 *    받은 화면은 pRemoteFB에 원래 크기로 두고, 창 크기에 맞춰 줄이거나 늘려 보여 준다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c
 */
#include "VNCViewer.h"
#include "Window.h"
#include "Graphics.h"
#include "Font.h"
#include "Keyboard.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "Synchronization.h"
#include "NETPROTOCOL/socket.h"
#include "NETPROTOCOL/fcntl.h"

#define VNC_WIN_W       860
#define VNC_WIN_H       620
#define VNC_TB_Y1       (WINDOW_TITLEBAR_HEIGHT + 4)
#define VNC_TB_H        30
#define VNC_VIEW_X      10
#define VNC_VIEW_Y      (WINDOW_TITLEBAR_HEIGHT + 40)
#define VNC_VIEW_W      840
#define VNC_VIEW_H      528
#define VNC_STATUS_Y    (VNC_WIN_H - 26)

#define VNC_MAX_FB_W    1920
#define VNC_MAX_FB_H    1200

// F_SETFL / F_GETFL constants matching NETPROTOCOL/tcp.c
#ifndef F_GETFL
#define F_GETFL 3
#endif
#ifndef F_SETFL
#define F_SETFL 4
#endif

static char gs_szPendingVNCHost[64] = "10.0.2.2";
static int  gs_iPendingVNCPort      = 5900;
static BOOL gs_bPendingAutoConnect  = FALSE;

typedef struct {
    QWORD   qwWinId;
    int     sock;
    BOOL    connected;
    char    host[64];
    char    portStr[12];
    int     port;
    int     focusField; // 0=none, 1=host, 2=port

    char    desktopName[64];
    char    statusMsg[128];

    int     fbW;
    int     fbH;
    COLOR*  pRemoteFB;
    COLOR*  pViewBuf;

    BYTE    mouseButtons;
    QWORD   lastReqTick;
    BOOL    waitingUpdate;

    // Non-blocking RFB FramebufferUpdate streaming state
    int     pendingRects;
    BOOL    inRawRect;
    int     rawRx, rawRy, rawRw, rawRh;
    int     rawCurX, rawCurY;
    BYTE    rawCarryByte;
    BOOL    hasCarryByte;
    BYTE*   pStreamBuf;

    RECT    rHostBox;
    RECT    rPortBox;
    RECT    rBtnConn;
    RECT    rBtnRefresh;
    RECT    rBtnCad;
    RECT    rViewport;
} VNC_STATE;

/**
 *  빅 엔디언 2바이트 읽기
 *
 *  입력   : p (const BYTE*) - 바이트 배열
 *  반환   : WORD - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_be16()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_be16()
 *  호출하는 곳 : vnc_connect(), vnc_poll_server()
 */
// [비트] 첫 바이트가 위 8비트다
static WORD rfb_be16(const BYTE* p) { return (WORD)(((WORD)p[0] << 8) | p[1]); }
/**
 *  빅 엔디언 4바이트 읽기
 *
 *  입력   : p (const BYTE*) - 바이트 배열
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_be32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_be32()
 *  호출하는 곳 : vnc_connect(), vnc_poll_server()
 */
// [비트] 첫 바이트가 가장 위 8비트다
static DWORD rfb_be32(const BYTE* p) { return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3]; }
/**
 *  빅 엔디언 2바이트 쓰기
 *
 *  입력   : v (WORD) - 값
 *  출력   : p (BYTE*) - 쓸 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_put_be16()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_put_be16()
 *  호출하는 곳 : vnc_send_fb_req(), vnc_send_pointer(), vnc_connect()
 */
// [비트] 위 8비트를 먼저 쓴다
static void rfb_put_be16(BYTE* p, WORD v) { p[0] = (BYTE)(v >> 8); p[1] = (BYTE)(v & 0xFF); }
/**
 *  빅 엔디언 4바이트 쓰기
 *
 *  입력   : v (DWORD) - 값
 *  출력   : p (BYTE*) - 쓸 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_put_be32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → rfb_put_be32()
 *  호출하는 곳 : vnc_send_key(), vnc_connect()
 */
// [비트] 가장 위 8비트부터 쓴다
static void rfb_put_be32(BYTE* p, DWORD v) { p[0] = (BYTE)(v >> 24); p[1] = (BYTE)(v >> 16); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)(v & 0xFF); }

/**
 *  정한 바이트 수를 모두 받을 때까지 기다리기
 *
 *  입력   : fd (int) - 소켓
 *           len (int) - 바이트 수
 *           timeoutMs (DWORD) - 이 시간(ms) 동안 아무것도 오지 않으면 그만둔다
 *  출력   : buf (BYTE*) - 받은 데이터
 *  반환   : BOOL - 모두 받았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → vnc_recv_exact()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → vnc_recv_exact()
 *  호출하는 곳 : vnc_connect(), vnc_poll_server()
 *  호출하는 함수 : GetTickCount(), recv(), Sleep()
 */
static BOOL vnc_recv_exact(int fd, BYTE* buf, int len, DWORD timeoutMs)
{
    int got = 0;
    QWORD start = GetTickCount();
    while (got < len)
    {
        int r = recv(fd, (char*)(buf + got), (size_t)(len - got), 0);
        if (r > 0)
        {
            got += r;
            start = GetTickCount();
        }
        else if (r < 0)
        {
            return FALSE;
        }
        else
        {
            if ((GetTickCount() - start) >= timeoutMs)
                return FALSE;
            Sleep(2);
        }
    }
    return TRUE;
}

/**
 *  모두 보내기
 *
 *  입력   : fd (int) - 소켓
 *           buf (const BYTE*) - 데이터
 *           len (int) - 바이트 수
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → vnc_send_all()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect() → vnc_send_all()
 *  호출하는 곳 : vnc_send_fb_req(), vnc_send_pointer(), vnc_send_key(), vnc_connect()
 *  호출하는 함수 : send()
 */
static BOOL vnc_send_all(int fd, const BYTE* buf, int len)
{
    int sent = 0;
    while (sent < len)
    {
        int r = send(fd, (char*)(buf + sent), (size_t)(len - sent), 0);
        if (r <= 0) return FALSE;
        sent += r;
    }
    return TRUE;
}

/**
 *  위쪽 막대 그리기: 주소와 포트 칸, 연결 버튼
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_toolbar()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_toolbar()
 *  호출하는 곳 : vnc_disconnect(), vnc_connect(), VNCViewerTask()
 *  호출하는 함수 : DrawRect(), DrawLine(), DrawText(), strlen(), DrawButton(), DrawCircle()
 */
static void vnc_draw_toolbar(VNC_STATE* st)
{
    QWORD wid = st->qwWinId;
    int ty = VNC_TB_Y1;

    DrawRect(wid, 2, WINDOW_TITLEBAR_HEIGHT, VNC_WIN_W - 3, VNC_VIEW_Y - 1, RGB(230, 236, 244), TRUE);
    DrawLine(wid, 2, VNC_VIEW_Y - 1, VNC_WIN_W - 3, VNC_VIEW_Y - 1, RGB(170, 180, 195));

    // Host label + input
    DrawText(wid, 12, ty + 7, RGB(24, 30, 40), RGB(230, 236, 244), "Host:", 5);
    DrawRect(wid, st->rHostBox.iX1, st->rHostBox.iY1, st->rHostBox.iX2, st->rHostBox.iY2, RGB(255, 255, 255), TRUE);
    DrawRect(wid, st->rHostBox.iX1, st->rHostBox.iY1, st->rHostBox.iX2, st->rHostBox.iY2,
             st->focusField == 1 ? RGB(0, 120, 215) : RGB(140, 150, 165), FALSE);
    DrawText(wid, st->rHostBox.iX1 + 6, ty + 6, RGB(15, 20, 28), RGB(255, 255, 255),
             st->host, (int)strlen(st->host));

    // Port label + input
    DrawText(wid, st->rHostBox.iX2 + 12, ty + 7, RGB(24, 30, 40), RGB(230, 236, 244), "Port:", 5);
    DrawRect(wid, st->rPortBox.iX1, st->rPortBox.iY1, st->rPortBox.iX2, st->rPortBox.iY2, RGB(255, 255, 255), TRUE);
    DrawRect(wid, st->rPortBox.iX1, st->rPortBox.iY1, st->rPortBox.iX2, st->rPortBox.iY2,
             st->focusField == 2 ? RGB(0, 120, 215) : RGB(140, 150, 165), FALSE);
    DrawText(wid, st->rPortBox.iX1 + 6, ty + 6, RGB(15, 20, 28), RGB(255, 255, 255),
             st->portStr, (int)strlen(st->portStr));

    // Buttons
    DrawButton(wid, &st->rBtnConn,
               st->connected ? RGB(205, 65, 65) : RGB(0, 120, 215),
               st->connected ? "Disconnect" : "Connect", RGB(255, 255, 255));
    DrawButton(wid, &st->rBtnRefresh, RGB(215, 224, 236), "Refresh", RGB(20, 26, 36));
    DrawButton(wid, &st->rBtnCad, RGB(215, 224, 236), "Ctrl+Alt+Del", RGB(20, 26, 36));

    // Connection badge
    COLOR badgeCol = st->connected ? RGB(34, 168, 84) : RGB(145, 155, 170);
    DrawCircle(wid, VNC_WIN_W - 24, ty + 14, 6, badgeCol, TRUE);
}

/**
 *  아래쪽 상태 줄 그리기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_status()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_status()
 *  호출하는 곳 : vnc_disconnect(), vnc_connect(), VNCViewerTask()
 *  호출하는 함수 : DrawRect(), DrawLine(), DrawText(), strlen()
 */
static void vnc_draw_status(VNC_STATE* st)
{
    QWORD wid = st->qwWinId;
    DrawRect(wid, 2, VNC_STATUS_Y, VNC_WIN_W - 3, VNC_WIN_H - 3, RGB(224, 230, 240), TRUE);
    DrawLine(wid, 2, VNC_STATUS_Y, VNC_WIN_W - 3, VNC_STATUS_Y, RGB(175, 184, 198));
    DrawText(wid, 12, VNC_STATUS_Y + 5, RGB(24, 32, 46), RGB(224, 230, 240),
             st->statusMsg, (int)strlen(st->statusMsg));
}

/**
 *  연결하지 않았을 때의 안내 그리기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_placeholder()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_draw_placeholder()
 *  호출하는 곳 : vnc_disconnect(), VNCViewerTask()
 *  호출하는 함수 : DrawRect(), strlen(), DrawText()
 */
static void vnc_draw_placeholder(VNC_STATE* st)
{
    QWORD wid = st->qwWinId;
    DrawRect(wid, VNC_VIEW_X, VNC_VIEW_Y, VNC_VIEW_X + VNC_VIEW_W - 1, VNC_VIEW_Y + VNC_VIEW_H - 1,
             RGB(18, 24, 38), TRUE);
    DrawRect(wid, VNC_VIEW_X, VNC_VIEW_Y, VNC_VIEW_X + VNC_VIEW_W - 1, VNC_VIEW_Y + VNC_VIEW_H - 1,
             RGB(65, 85, 115), FALSE);

    const char* lines[] = {
        "JG OS Remote Desktop (RFB / VNC Client)",
        "",
        "Connect to Windows / Linux VNC Server to run MS Office, Chrome, VS Code, etc.",
        "1. Start TightVNC / TigerVNC / x11vnc on your Windows host PC (port 5900, No Auth)",
        "2. Enter Host IP (default 10.0.2.2 = QEMU Host PC) and click [Connect]",
        "3. Or launch from shell:  vnc 10.0.2.2 5900"
    };
    int i;
    for (i = 0; i < 6; i++)
    {
        int len = (int)strlen(lines[i]);
        if (len == 0) continue;
        COLOR fg = (i == 0) ? RGB(100, 195, 255) : RGB(210, 222, 238);
        DrawText(wid, VNC_VIEW_X + 60, VNC_VIEW_Y + 170 + i * 26, fg, RGB(18, 24, 38), lines[i], len);
    }
}

/**
 *  받은 화면을 창 크기에 맞춰 그리기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server() → vnc_blit_viewport()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server() → vnc_blit_viewport()
 *  호출하는 곳 : vnc_poll_server()
 *  호출하는 함수 : BitBlt(), UpdateScreenByWindowArea()
 */
static void vnc_blit_viewport(VNC_STATE* st)
{
    if (!st->pRemoteFB || !st->pViewBuf || st->fbW <= 0 || st->fbH <= 0)
        return;

    int dstW = VNC_VIEW_W;
    int dstH = VNC_VIEW_H;
    int srcW = st->fbW;
    int srcH = st->fbH;

    if (srcW == dstW && srcH == dstH)
    {
        BitBlt(st->qwWinId, VNC_VIEW_X, VNC_VIEW_Y, st->pRemoteFB, dstW, dstH);
    }
    else
    {
        // Fast fixed-point nearest-neighbor scaling into pViewBuf
        int y, x;
        // [비트] 한 칸에 옮겨 갈 거리를 16비트 소수로 계산한다 (위 16비트 = 정수, 아래 16비트 = 소수)
        int xStep = (srcW << 16) / dstW;
        int yStep = (srcH << 16) / dstH;
        for (y = 0; y < dstH; y++)
        {
            // [비트] 16비트를 밀어 정수 부분만 쓴다
            int sy = (y * yStep) >> 16;
            if (sy >= srcH) sy = srcH - 1;
            COLOR* srcRow = st->pRemoteFB + sy * srcW;
            COLOR* dstRow = st->pViewBuf + y * dstW;
            int sxFixed = 0;
            for (x = 0; x < dstW; x++)
            {
                // [비트] 16비트를 밀어 정수 부분만 쓴다
                int sx = sxFixed >> 16;
                if (sx >= srcW) sx = srcW - 1;
                dstRow[x] = srcRow[sx];
                sxFixed += xStep;
            }
        }
        BitBlt(st->qwWinId, VNC_VIEW_X, VNC_VIEW_Y, st->pViewBuf, dstW, dstH);
    }
    UpdateScreenByWindowArea(st->qwWinId, &st->rViewport);
}

/**
 *  연결을 끊고 화면 메모리를 돌려주기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *           reason (const char*) - 상태 줄에 보일 까닭
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_disconnect()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_disconnect()
 *  호출하는 곳 : vnc_send_fb_req(), vnc_connect(), vnc_poll_server(), VNCViewerTask()
 *  호출하는 함수 : sclose(), FreeMemory(), sprintf(), vnc_draw_toolbar(), vnc_draw_placeholder(), vnc_draw_status(), UpdateScreenByID()
 */
static void vnc_disconnect(VNC_STATE* st, const char* reason)
{
    if (st->sock >= 0)
    {
        sclose(st->sock);
        st->sock = -1;
    }
    st->connected = FALSE;
    st->waitingUpdate = FALSE;
    if (st->pRemoteFB)
    {
        FreeMemory(st->pRemoteFB);
        st->pRemoteFB = NULL;
    }
    st->fbW = 0;
    st->fbH = 0;
    sprintf(st->statusMsg, "%s", reason ? reason : "Disconnected.");
    vnc_draw_toolbar(st);
    vnc_draw_placeholder(st);
    vnc_draw_status(st);
    UpdateScreenByID(st->qwWinId);
}

/**
 *  화면을 달라고 부탁하기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *           incremental (BOOL) - TRUE면 바뀐 부분만
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_fb_req()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_fb_req()
 *  호출하는 곳 : vnc_connect(), vnc_poll_server(), VNCViewerTask()
 *  호출하는 함수 : rfb_put_be16(), vnc_send_all(), vnc_disconnect(), GetTickCount()
 */
static void vnc_send_fb_req(VNC_STATE* st, BOOL incremental)
{
    if (!st->connected || st->sock < 0) return;
    BYTE req[10];
    req[0] = 3; // FramebufferUpdateRequest
    req[1] = incremental ? 1 : 0;
    rfb_put_be16(req + 2, 0);
    rfb_put_be16(req + 4, 0);
    rfb_put_be16(req + 6, (WORD)st->fbW);
    rfb_put_be16(req + 8, (WORD)st->fbH);
    if (!vnc_send_all(st->sock, req, 10))
    {
        vnc_disconnect(st, "Connection lost while requesting frame.");
        return;
    }
    st->waitingUpdate = TRUE;
    st->lastReqTick = GetTickCount();
}

/**
 *  마우스 자리와 버튼 보내기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *           vx (int) - 창 안의 가로 위치
 *           vy (int) - 창 안의 세로 위치
 *           mask (BYTE) - 눌린 버튼 (비트 0 왼쪽, 비트 2 오른쪽)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_pointer()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_pointer()
 *  호출하는 곳 : VNCViewerTask()
 *  호출하는 함수 : rfb_put_be16(), vnc_send_all()
 */
static void vnc_send_pointer(VNC_STATE* st, int vx, int vy, BYTE mask)
{
    if (!st->connected || st->sock < 0 || st->fbW <= 0 || st->fbH <= 0) return;
    int rx = (vx * st->fbW) / VNC_VIEW_W;
    int ry = (vy * st->fbH) / VNC_VIEW_H;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    if (rx >= st->fbW) rx = st->fbW - 1;
    if (ry >= st->fbH) ry = st->fbH - 1;

    BYTE msg[6];
    msg[0] = 5; // PointerEvent
    msg[1] = mask;
    rfb_put_be16(msg + 2, (WORD)rx);
    rfb_put_be16(msg + 4, (WORD)ry);
    vnc_send_all(st->sock, msg, 6);
}

/**
 *  키 보내기
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *           keysym (DWORD) - 키 번호 (X11 방식)
 *           down (BOOL) - TRUE면 누름, FALSE면 뗌
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_key()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_send_key()
 *  호출하는 곳 : VNCViewerTask()
 *  호출하는 함수 : rfb_put_be32(), vnc_send_all()
 */
static void vnc_send_key(VNC_STATE* st, DWORD keysym, BOOL down)
{
    if (!st->connected || st->sock < 0) return;
    BYTE msg[8];
    msg[0] = 4; // KeyEvent
    msg[1] = down ? 1 : 0;
    msg[2] = 0; msg[3] = 0;
    rfb_put_be32(msg + 4, keysym);
    vnc_send_all(st->sock, msg, 8);
}

/**
 *  이 OS의 키 번호를 X11 방식으로 바꾸기
 *
 *  입력   : ch (BYTE) - 키
 *  반환   : DWORD - X11 키 번호, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_ascii_to_keysym()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_ascii_to_keysym()
 *  호출하는 곳 : VNCViewerTask()
 */
static DWORD vnc_ascii_to_keysym(BYTE ch)
{
    if (ch == KEY_ENTER)     return 0xFF0D;
    if (ch == KEY_BACKSPACE) return 0xFF08;
    if (ch == KEY_TAB)       return 0xFF09;
    if (ch == KEY_ESC)       return 0xFF1B;
    if (ch == KEY_UP)        return 0xFF52;
    if (ch == KEY_DOWN)      return 0xFF54;
    if (ch == KEY_LEFT)      return 0xFF51;
    if (ch == KEY_RIGHT)     return 0xFF53;
    if (ch == KEY_DEL)       return 0xFFFF;
    if (ch >= 0x20 && ch < 0x7F) return (DWORD)ch;
    return 0;
}

/**
 *  서버에 연결하기 (주소 찾기 → TCP → RFB 약속 → 첫 화면 부탁)
 *
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : BOOL - 성공이면 TRUE. 까닭은 상태 줄에 쓴다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_connect()
 *  호출하는 곳 : VNCViewerTask()
 *  호출하는 함수 : vnc_disconnect(), atoi(), sprintf(), vnc_draw_status(), UpdateScreenByID(), inet_pton(), gethostbyname(), memcpy(), socket(), memset() 외 14개
 */
static BOOL vnc_connect(VNC_STATE* st)
{
    if (st->connected)
        vnc_disconnect(st, "Reconnecting...");

    st->port = atoi(st->portStr);
    if (st->port <= 0 || st->port > 65535) st->port = 5900;

    sprintf(st->statusMsg, "Connecting to %s:%d ...", st->host, st->port);
    vnc_draw_status(st);
    UpdateScreenByID(st->qwWinId);

    net_ipv4 ip4 = 0;
    if (inet_pton(AF_INET, st->host, &ip4) != 1)
    {
        hostent* he = gethostbyname(st->host);
        if (!he || he->h_addrtype != AF_INET)
        {
            sprintf(st->statusMsg, "DNS / IP resolve failed for: %s", st->host);
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
        memcpy(&ip4, he->h_addr, 4);
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        sprintf(st->statusMsg, "Socket creation failed.");
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((WORD)st->port);
    sa.sin_addr = ip4;

    if (connect(fd, (sockaddr*)&sa, sizeof(sa)) != 0)
    {
        sclose(fd);
        sprintf(st->statusMsg, "TCP connect failed: %s:%d (check VNC server)", st->host, st->port);
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    // 1. RFB ProtocolVersion handshake (12 bytes: "RFB 003.008\n")
    BYTE ver[13];
    memset(ver, 0, sizeof(ver));
    if (!vnc_recv_exact(fd, ver, 12, 3000) || strncmp((char*)ver, "RFB ", 4) != 0)
    {
        sclose(fd);
        sprintf(st->statusMsg, "Invalid RFB server banner.");
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    BOOL is38 = (ver[10] >= '8');
    const char* cliVer = is38 ? "RFB 003.008\n" : "RFB 003.003\n";
    if (!vnc_send_all(fd, (const BYTE*)cliVer, 12))
    {
        sclose(fd);
        sprintf(st->statusMsg, "Failed sending RFB version.");
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    // 2. Security handshake (supports Security Type 1 = None)
    if (is38)
    {
        BYTE nTypes = 0;
        if (!vnc_recv_exact(fd, &nTypes, 1, 3000) || nTypes == 0)
        {
            sclose(fd);
            sprintf(st->statusMsg, "RFB security negotiation rejected.");
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
        BYTE types[32];
        if (nTypes > 32) nTypes = 32;
        if (!vnc_recv_exact(fd, types, nTypes, 3000))
        {
            sclose(fd);
            sprintf(st->statusMsg, "RFB security types read error.");
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
        BOOL hasNone = FALSE;
        int i;
        for (i = 0; i < nTypes; i++)
            if (types[i] == 1) hasNone = TRUE;
        if (!hasNone)
        {
            sclose(fd);
            sprintf(st->statusMsg, "Server requires password auth (enable No-Auth VNC).");
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
        BYTE chosen = 1;
        vnc_send_all(fd, &chosen, 1);

        BYTE secRes[4];
        if (!vnc_recv_exact(fd, secRes, 4, 3000) || rfb_be32(secRes) != 0)
        {
            sclose(fd);
            sprintf(st->statusMsg, "RFB SecurityResult failed.");
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
    }
    else
    {
        BYTE secType[4];
        if (!vnc_recv_exact(fd, secType, 4, 3000) || rfb_be32(secType) != 1)
        {
            sclose(fd);
            sprintf(st->statusMsg, "RFB 3.3 server requires auth (use No-Auth mode).");
            vnc_draw_status(st);
            UpdateScreenByID(st->qwWinId);
            return FALSE;
        }
    }

    // 3. ClientInit (shared = 1)
    BYTE sharedFlag = 1;
    if (!vnc_send_all(fd, &sharedFlag, 1))
    {
        sclose(fd);
        return FALSE;
    }

    // 4. ServerInit (24 bytes header + desktop name)
    BYTE sinit[24];
    if (!vnc_recv_exact(fd, sinit, 24, 3000))
    {
        sclose(fd);
        sprintf(st->statusMsg, "RFB ServerInit read failed.");
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    int fbW = (int)rfb_be16(sinit + 0);
    int fbH = (int)rfb_be16(sinit + 2);
    DWORD nameLen = rfb_be32(sinit + 20);
    memset(st->desktopName, 0, sizeof(st->desktopName));
    if (nameLen > 0)
    {
        DWORD toSave = (nameLen < sizeof(st->desktopName) - 1) ? nameLen : (sizeof(st->desktopName) - 1);
        if (toSave > 0)
            vnc_recv_exact(fd, (BYTE*)st->desktopName, (int)toSave, 2000);
        DWORD rem = nameLen - toSave;
        BYTE trash[64];
        while (rem > 0)
        {
            int chunk = (rem > 64) ? 64 : (int)rem;
            if (!vnc_recv_exact(fd, trash, chunk, 1000)) break;
            rem -= (DWORD)chunk;
        }
    }

    if (fbW <= 0 || fbH <= 0 || fbW > VNC_MAX_FB_W || fbH > VNC_MAX_FB_H)
    {
        sclose(fd);
        sprintf(st->statusMsg, "Unsupported remote resolution: %dx%d", fbW, fbH);
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }

    st->pRemoteFB = (COLOR*)AllocateMemory((QWORD)fbW * (QWORD)fbH * sizeof(COLOR));
    if (!st->pRemoteFB)
    {
        sclose(fd);
        sprintf(st->statusMsg, "Out of memory for %dx%d remote framebuffer.", fbW, fbH);
        vnc_draw_status(st);
        UpdateScreenByID(st->qwWinId);
        return FALSE;
    }
    memset(st->pRemoteFB, 0, fbW * fbH * (int)sizeof(COLOR));
    st->fbW = fbW;
    st->fbH = fbH;

    // 5. SetPixelFormat -> fast 16-bit RGB565 little-endian (half TCP bandwidth, universal RFB support)
    BYTE spf[20];
    memset(spf, 0, sizeof(spf));
    spf[0]  = 0;   // SetPixelFormat
    spf[4]  = 16;  // bits-per-pixel
    spf[5]  = 16;  // depth
    spf[6]  = 0;   // big-endian-flag = 0 (little-endian)
    spf[7]  = 1;   // true-colour-flag = 1
    rfb_put_be16(spf + 8,  31); // red-max (5 bits)
    rfb_put_be16(spf + 10, 63); // green-max (6 bits)
    rfb_put_be16(spf + 12, 31); // blue-max (5 bits)
    spf[14] = 11;  // red-shift
    spf[15] = 5;   // green-shift
    spf[16] = 0;   // blue-shift
    vnc_send_all(fd, spf, 20);

    // 6. SetEncodings -> CopyRect (1) + Raw (0)
    BYTE enc[12];
    enc[0] = 2; enc[1] = 0;
    rfb_put_be16(enc + 2, 2);
    rfb_put_be32(enc + 4, 1); // CopyRect
    rfb_put_be32(enc + 8, 0); // Raw
    vnc_send_all(fd, enc, 12);

    // Switch TCP socket to non-blocking so GUI loop never stalls!
    sfcntl(fd, F_SETFL, O_NONBLOCK);

    st->sock = fd;
    st->connected = TRUE;
    st->pendingRects = 0;
    st->inRawRect = FALSE;
    st->hasCarryByte = FALSE;
    sprintf(st->statusMsg, "Connected: %s (%dx%d) @ %s:%d",
            st->desktopName[0] ? st->desktopName : "Remote Desktop",
            st->fbW, st->fbH, st->host, st->port);
    vnc_draw_toolbar(st);
    vnc_draw_status(st);
    UpdateScreenByID(st->qwWinId);

    // Request initial full framebuffer
    vnc_send_fb_req(st, FALSE);
    return TRUE;
}

/**
 *  16비트 색(RGB565)을 32비트 색으로
 *
 *  입력   : p (WORD) - 16비트 색
 *  반환   : COLOR - 색
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server() → vnc_rgb565_to_color()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server() → vnc_rgb565_to_color()
 *  호출하는 곳 : vnc_poll_server()
 */
static inline COLOR vnc_rgb565_to_color(WORD p)
{
    // [비트] 비트 15~11 = 빨강(0~31), 10~5 = 초록(0~63), 4~0 = 파랑(0~31). 0~255로 늘린다
    BYTE r = (BYTE)(((p >> 11) & 0x1F) * 255 / 31);
    BYTE g = (BYTE)(((p >> 5)  & 0x3F) * 255 / 63);
    BYTE b = (BYTE)((p & 0x1F) * 255 / 31);
    return RGB(r, g, b);
}

/**
 *  서버가 보낸 것을 조금씩 받아 처리하기 (창이 멈추지 않게 한 번에 조금만)
 *
 *  기능   : 네모마다 그대로 온 픽셀(Raw) 또는 화면 안의 다른 곳을 복사하라는 명령(CopyRect)이다
 *  입력   : st (VNC_STATE*) - 창과 연결의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask() → vnc_poll_server()
 *  호출하는 곳 : VNCViewerTask()
 *  호출하는 함수 : recv(), vnc_disconnect(), vnc_rgb565_to_color(), vnc_blit_viewport(), vnc_send_fb_req(), vnc_recv_exact(), rfb_be16(), rfb_be32(), AllocateMemory(), memcpy() 외 2개
 */
static void vnc_poll_server(VNC_STATE* st)
{
    if (!st->connected || st->sock < 0) return;

    // 1. Continue streaming an in-progress Raw 16-bit rectangle without blocking GUI!
    if (st->inRawRect)
    {
        int loops = 0;
        while (st->inRawRect && loops < 16)
        {
            loops++;
            int pixelsLeft = (st->rawRh - st->rawCurY) * st->rawRw - st->rawCurX;
            int bytesNeed = pixelsLeft * 2 - (st->hasCarryByte ? 1 : 0);
            if (bytesNeed <= 0)
            {
                st->inRawRect = FALSE;
                break;
            }
            int want = (bytesNeed > 16384) ? 16384 : bytesNeed;
            int r = recv(st->sock, (char*)st->pStreamBuf, (size_t)want, 0);
            if (r < 0)
            {
                vnc_disconnect(st, "Server disconnected during frame.");
                return;
            }
            if (r == 0)
                return; // yield back to GUI loop immediately!

            int idx = 0;
            while (idx < r && st->inRawRect)
            {
                WORD px;
                if (st->hasCarryByte)
                {
                    // [비트] 앞에서 남은 한 바이트가 아래 8비트, 새로 온 바이트가 위 8비트다 (리틀 엔디언)
                    px = (WORD)st->rawCarryByte | ((WORD)st->pStreamBuf[idx++] << 8);
                    st->hasCarryByte = FALSE;
                }
                else if (idx + 1 < r)
                {
                    // [비트] 먼저 온 바이트가 아래 8비트다 (리틀 엔디언)
                    px = (WORD)st->pStreamBuf[idx] | ((WORD)st->pStreamBuf[idx + 1] << 8);
                    idx += 2;
                }
                else
                {
                    st->rawCarryByte = st->pStreamBuf[idx++];
                    st->hasCarryByte = TRUE;
                    break;
                }

                int dx = st->rawRx + st->rawCurX;
                int dy = st->rawRy + st->rawCurY;
                if (dx >= 0 && dx < st->fbW && dy >= 0 && dy < st->fbH)
                    st->pRemoteFB[dy * st->fbW + dx] = vnc_rgb565_to_color(px);

                st->rawCurX++;
                if (st->rawCurX >= st->rawRw)
                {
                    st->rawCurX = 0;
                    st->rawCurY++;
                    if (st->rawCurY >= st->rawRh)
                    {
                        st->inRawRect = FALSE;
                        st->pendingRects--;
                        if (st->pendingRects <= 0)
                        {
                            st->pendingRects = 0;
                            st->waitingUpdate = FALSE;
                            vnc_blit_viewport(st);
                            vnc_send_fb_req(st, TRUE);
                        }
                    }
                }
            }
        }
        return;
    }

    // 2. Continue reading next rectangle header if multi-rect FramebufferUpdate is active
    if (st->pendingRects > 0)
    {
        BYTE rh[12];
        if (!vnc_recv_exact(st->sock, rh, 12, 1500))
        {
            vnc_disconnect(st, "Timeout reading rectangle header.");
            return;
        }
        int rx = (int)rfb_be16(rh + 0);
        int ry = (int)rfb_be16(rh + 2);
        int rw = (int)rfb_be16(rh + 4);
        int rhgt = (int)rfb_be16(rh + 6);
        int encoding = (int)rfb_be32(rh + 8);

        if (encoding == 0) // Raw 16-bit RGB565
        {
            if (rw > 0 && rhgt > 0)
            {
                st->inRawRect = TRUE;
                st->rawRx = rx; st->rawRy = ry; st->rawRw = rw; st->rawRh = rhgt;
                st->rawCurX = 0; st->rawCurY = 0;
                st->hasCarryByte = FALSE;
            }
            else
            {
                st->pendingRects--;
            }
        }
        else if (encoding == 1) // CopyRect
        {
            BYTE cr[4];
            if (!vnc_recv_exact(st->sock, cr, 4, 1500)) return;
            int sx = (int)rfb_be16(cr + 0);
            int sy = (int)rfb_be16(cr + 2);
            COLOR* tmp = (COLOR*)AllocateMemory((QWORD)rw * (QWORD)rhgt * 4);
            if (tmp)
            {
                int y;
                for (y = 0; y < rhgt; y++)
                    if (sy + y >= 0 && sy + y < st->fbH && sx >= 0 && sx + rw <= st->fbW)
                        memcpy(tmp + y * rw, st->pRemoteFB + (sy + y) * st->fbW + sx, rw * 4);
                for (y = 0; y < rhgt; y++)
                    if (ry + y >= 0 && ry + y < st->fbH && rx >= 0 && rx + rw <= st->fbW)
                        memcpy(st->pRemoteFB + (ry + y) * st->fbW + rx, tmp + y * rw, rw * 4);
                FreeMemory(tmp);
            }
            st->pendingRects--;
            if (st->pendingRects <= 0)
            {
                st->waitingUpdate = FALSE;
                vnc_blit_viewport(st);
                vnc_send_fb_req(st, TRUE);
            }
        }
        else
        {
            st->pendingRects--;
        }
        return;
    }

    // 3. Idle: check for next RFB server message byte
    BYTE msgType = 0;
    int r = recv(st->sock, (char*)&msgType, 1, 0);
    if (r < 0)
    {
        vnc_disconnect(st, "Server closed connection.");
        return;
    }
    if (r == 0)
    {
        if (!st->waitingUpdate && (GetTickCount() - st->lastReqTick) >= 120)
        {
            vnc_send_fb_req(st, TRUE);
        }
        return;
    }

    if (msgType == 0) // FramebufferUpdate
    {
        BYTE hdr[3];
        if (!vnc_recv_exact(st->sock, hdr, 3, 1500))
        {
            vnc_disconnect(st, "Timeout reading FramebufferUpdate header.");
            return;
        }
        st->pendingRects = (int)rfb_be16(hdr + 1);
        if (st->pendingRects <= 0)
        {
            st->waitingUpdate = FALSE;
            vnc_send_fb_req(st, TRUE);
        }
    }
    else if (msgType == 1) // SetColourMapEntries
    {
        BYTE hdr[5];
        if (!vnc_recv_exact(st->sock, hdr, 5, 1000)) return;
        int n = (int)rfb_be16(hdr + 3) * 6;
        BYTE trash[64];
        while (n > 0)
        {
            int c = (n > 64) ? 64 : n;
            if (!vnc_recv_exact(st->sock, trash, c, 1000)) break;
            n -= c;
        }
    }
    else if (msgType == 2) // Bell
    {
        // ignore
    }
    else if (msgType == 3) // ServerCutText
    {
        BYTE hdr[7];
        if (!vnc_recv_exact(st->sock, hdr, 7, 1000)) return;
        DWORD n = rfb_be32(hdr + 3);
        BYTE trash[64];
        while (n > 0)
        {
            int c = (n > 64) ? 64 : (int)n;
            if (!vnc_recv_exact(st->sock, trash, c, 1000)) break;
            n -= (DWORD)c;
        }
    }
}

/**
 *  원격 화면 창 열기
 *
 *  입력   : szHost (const char*) - 연결할 주소. NULL이거나 비어 있으면 연결하지 않고 창만 연다
 *           iPort (int) - 포트. 0 이하면 5900
 *  반환   : BOOL - 태스크를 만들었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VncCmd() → LaunchVNCViewer()
 *  호출하는 곳 : VncCmd()
 *  호출하는 함수 : strlen(), memcpy(), CreateTask(), VNCViewerTask()(주소를 넘김)
 */
BOOL LaunchVNCViewer(const char* szHost, int iPort)
{
    if (szHost && szHost[0])
    {
        int len = (int)strlen(szHost);
        if (len >= (int)sizeof(gs_szPendingVNCHost)) len = (int)sizeof(gs_szPendingVNCHost) - 1;
        memcpy(gs_szPendingVNCHost, szHost, len);
        gs_szPendingVNCHost[len] = '\0';
        gs_iPendingVNCPort = (iPort > 0) ? iPort : 5900;
        gs_bPendingAutoConnect = TRUE;
    }
    else
    {
        gs_bPendingAutoConnect = FALSE;
    }
    // [비트] 스레드로 만들고, 우선순위는 낮게 한다
    return (CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                       (QWORD)VNCViewerTask, TASK_LOADBALANCINGID) != NULL) ? TRUE : FALSE;
}

/**
 *  원격 화면 창 태스크: 창을 만들고, 닫을 때까지 서버와 마우스, 키를 처리한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] VNCViewerTask()
 *  등록된 표 : gs_vstPrograms
 *  호출하는 곳 : LaunchVNCViewer()(주소를 넘김)
 *  호출하는 함수 : IsGraphicMode(), AllocateMemory(), memset(), strcpy(), sprintf(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), CreateWindow(), FreeMemory() 외 19개
 */
void VNCViewerTask(void)
{
    if (IsGraphicMode() == FALSE)
        return;

    VNC_STATE* st = (VNC_STATE*)AllocateMemory(sizeof(VNC_STATE));
    if (!st) return;
    memset(st, 0, sizeof(VNC_STATE));
    st->sock = -1;
    st->pViewBuf = (COLOR*)AllocateMemory((QWORD)VNC_VIEW_W * (QWORD)VNC_VIEW_H * sizeof(COLOR));
    st->pStreamBuf = (BYTE*)AllocateMemory(16384);

    strcpy(st->host, gs_szPendingVNCHost);
    st->port = gs_iPendingVNCPort;
    sprintf(st->portStr, "%d", st->port);
    BOOL autoConn = gs_bPendingAutoConnect;
    gs_bPendingAutoConnect = FALSE;

    RECT scr;
    GetScreenArea(&scr);
    int wx = (GetRectangleWidth(&scr) - VNC_WIN_W) / 2;
    int wy = (GetRectangleHeight(&scr) - VNC_WIN_H) / 2;
    if (wx < 10) wx = 10;
    if (wy < 10) wy = 10;

    st->qwWinId = CreateWindow(wx, wy, VNC_WIN_W, VNC_WIN_H,
                               WINDOW_FLAGS_DEFAULT, "Remote Desktop (VNC Client)");
    if (st->qwWinId == WINDOW_INVALIDID)
    {
        if (st->pViewBuf) FreeMemory(st->pViewBuf);
        FreeMemory(st);
        return;
    }

    int ty = VNC_TB_Y1;
    SetRectangleData(58, ty + 2, 238, ty + 26, &st->rHostBox);
    SetRectangleData(292, ty + 2, 366, ty + 26, &st->rPortBox);
    SetRectangleData(380, ty + 2, 486, ty + 26, &st->rBtnConn);
    SetRectangleData(496, ty + 2, 586, ty + 26, &st->rBtnRefresh);
    SetRectangleData(596, ty + 2, 720, ty + 26, &st->rBtnCad);
    SetRectangleData(VNC_VIEW_X, VNC_VIEW_Y,
                     VNC_VIEW_X + VNC_VIEW_W - 1, VNC_VIEW_Y + VNC_VIEW_H - 1,
                     &st->rViewport);

    sprintf(st->statusMsg, "Ready. Enter Host IP (10.0.2.2 = QEMU Host) and click [Connect].");
    vnc_draw_toolbar(st);
    vnc_draw_placeholder(st);
    vnc_draw_status(st);
    ShowWindow(st->qwWinId, TRUE);

    if (autoConn)
        vnc_connect(st);

    EVENT ev;
    while (1)
    {
        BOOL handled = FALSE;
        while (ReceiveEventFromWindowQueue(st->qwWinId, &ev))
        {
            handled = TRUE;
            if (ev.qwType == EVENT_WINDOW_CLOSE)
            {
                if (st->sock >= 0) sclose(st->sock);
                if (st->pRemoteFB) FreeMemory(st->pRemoteFB);
                if (st->pViewBuf) FreeMemory(st->pViewBuf);
                if (st->pStreamBuf) FreeMemory(st->pStreamBuf);
                DeleteWindow(st->qwWinId);
                FreeMemory(st);
                return;
            }
            else if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN || ev.qwType == EVENT_MOUSE_LBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_RBUTTONDOWN || ev.qwType == EVENT_MOUSE_RBUTTONUP ||
                     ev.qwType == EVENT_MOUSE_MOVE)
            {
                int mx = ev.stMouseEvent.stPoint.iX;
                int my = ev.stMouseEvent.stPoint.iY;

                if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)
                {
                    if (IsInRectangle(&st->rHostBox, mx, my))
                    {
                        st->focusField = 1;
                        vnc_draw_toolbar(st);
                        UpdateScreenByID(st->qwWinId);
                        continue;
                    }
                    else if (IsInRectangle(&st->rPortBox, mx, my))
                    {
                        st->focusField = 2;
                        vnc_draw_toolbar(st);
                        UpdateScreenByID(st->qwWinId);
                        continue;
                    }
                    else if (IsInRectangle(&st->rBtnConn, mx, my))
                    {
                        st->focusField = 0;
                        if (st->connected) vnc_disconnect(st, "Disconnected by user.");
                        else vnc_connect(st);
                        continue;
                    }
                    else if (IsInRectangle(&st->rBtnRefresh, mx, my))
                    {
                        if (st->connected) vnc_send_fb_req(st, FALSE);
                        continue;
                    }
                    else if (IsInRectangle(&st->rBtnCad, mx, my))
                    {
                        if (st->connected)
                        {
                            vnc_send_key(st, 0xFFE3, TRUE);  // Ctrl_L
                            vnc_send_key(st, 0xFFE9, TRUE);  // Alt_L
                            vnc_send_key(st, 0xFFFF, TRUE);  // Delete
                            vnc_send_key(st, 0xFFFF, FALSE);
                            vnc_send_key(st, 0xFFE9, FALSE);
                            vnc_send_key(st, 0xFFE3, FALSE);
                        }
                        continue;
                    }
                    else
                    {
                        if (st->focusField != 0)
                        {
                            st->focusField = 0;
                            vnc_draw_toolbar(st);
                            UpdateScreenByID(st->qwWinId);
                        }
                    }
                }

                // Forward mouse events inside remote viewport
                if (st->connected && IsInRectangle(&st->rViewport, mx, my))
                {
                    // [비트] 눌린 버튼을 비트로 기억한다: 비트 0 = 왼쪽, 비트 2 = 오른쪽
                    if (ev.qwType == EVENT_MOUSE_LBUTTONDOWN)      st->mouseButtons |= 1;
                    else if (ev.qwType == EVENT_MOUSE_LBUTTONUP)   st->mouseButtons &= ~1;
                    else if (ev.qwType == EVENT_MOUSE_RBUTTONDOWN) st->mouseButtons |= 4;
                    else if (ev.qwType == EVENT_MOUSE_RBUTTONUP)   st->mouseButtons &= ~4;
                    vnc_send_pointer(st, mx - VNC_VIEW_X, my - VNC_VIEW_Y, st->mouseButtons);
                }
            }
            else if (ev.qwType == EVENT_KEY_DOWN)
            {
                BYTE ch = ev.stKeyEvent.bASCIICode;
                if (st->focusField == 1 || st->focusField == 2)
                {
                    char* target = (st->focusField == 1) ? st->host : st->portStr;
                    int maxLen = (st->focusField == 1) ? 60 : 6;
                    int len = (int)strlen(target);
                    if (ch == KEY_ENTER)
                    {
                        st->focusField = 0;
                        vnc_connect(st);
                    }
                    else if (ch == KEY_BACKSPACE && len > 0)
                    {
                        target[len - 1] = '\0';
                        vnc_draw_toolbar(st);
                        UpdateScreenByID(st->qwWinId);
                    }
                    else if (ch >= 0x20 && ch < 0x7F && len < maxLen)
                    {
                        target[len] = (char)ch;
                        target[len + 1] = '\0';
                        vnc_draw_toolbar(st);
                        UpdateScreenByID(st->qwWinId);
                    }
                }
                else if (st->connected)
                {
                    DWORD ks = vnc_ascii_to_keysym(ch);
                    if (ks != 0)
                    {
                        vnc_send_key(st, ks, TRUE);
                        vnc_send_key(st, ks, FALSE);
                    }
                }
            }
        }

        if (st->connected)
            vnc_poll_server(st);

        if (!handled)
            Sleep((st->inRawRect || st->pendingRects > 0) ? 1 : (st->connected ? 6 : 15));
    }
}
