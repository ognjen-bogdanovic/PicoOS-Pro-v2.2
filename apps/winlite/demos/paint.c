/* GUI demo: window class, message loop, WM_PAINT with GDI, mouse drawing. */
#include <windows.h>
static POINT pts[4096]; static int npts;
static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT rc; GetClientRect(w, &rc);
        HBRUSH b = CreateSolidBrush(RGB(255, 255, 230)); FillRect(dc, &rc, b); DeleteObject(b);
        HBRUSH r = CreateSolidBrush(RGB(220, 40, 40)); HGDIOBJ o = SelectObject(dc, r);
        Ellipse(dc, 20, 20, 120, 120); SelectObject(dc, o); DeleteObject(r);
        HPEN pen = CreatePen(PS_SOLID, 3, RGB(0, 80, 200)); o = SelectObject(dc, pen);
        Rectangle(dc, 140, 20, 260, 120);
        MoveToEx(dc, 280, 20, NULL); LineTo(dc, 380, 120); LineTo(dc, 280, 120); LineTo(dc, 280, 20);
        SelectObject(dc, o); DeleteObject(pen);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0, 100, 0));
        TextOutA(dc, 20, 140, "Draw with the mouse! (WinLite GDI demo)", 39);
        for (int i = 1; i < npts; i++) if (pts[i].x >= 0 && pts[i-1].x >= 0) { MoveToEx(dc, pts[i-1].x, pts[i-1].y, NULL); LineTo(dc, pts[i].x, pts[i].y); }
        EndPaint(w, &ps); return 0; }
    case WM_LBUTTONDOWN: if (npts < 4095) { pts[npts].x = -1; npts++; } /* fall through */
    case WM_MOUSEMOVE:
        if ((wp & MK_LBUTTON) && npts < 4096) { pts[npts].x = (short)LOWORD(lp); pts[npts].y = (short)HIWORD(lp); npts++; InvalidateRect(w, NULL, FALSE); }
        return 0;
    case WM_KEYDOWN: if (wp == VK_ESCAPE) DestroyWindow(w); if (wp == 'C') { npts = 0; InvalidateRect(w, NULL, TRUE); } return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR cmd, int show)
{
    WNDCLASSA wc = {0}; wc.lpfnWndProc = WndProc; wc.hInstance = h; wc.lpszClassName = "PaintDemo";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    HWND w = CreateWindowExA(0, "PaintDemo", "Paint demo", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 420, 300, NULL, NULL, h, NULL);
    ShowWindow(w, show); UpdateWindow(w);
    MSG msg; while (GetMessageA(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    return (int)msg.wParam;
}
