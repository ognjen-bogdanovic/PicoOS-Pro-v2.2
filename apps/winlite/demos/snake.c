/* Game demo: Snake with SetTimer, keyboard, double-buffered GDI (memory DC + BitBlt). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#define CW 20
#define CH 15
#define SZ 20
static int sx[CW*CH], sy[CW*CH], len, dir, fx, fy, dead, score;
static void reset(void) { len = 4; dir = 1; dead = 0; score = 0; for (int i = 0; i < len; i++) { sx[i] = 5 - i; sy[i] = 7; } fx = 12; fy = 7; }
static void food(void) { for (;;) { fx = rand() % CW; fy = rand() % CH; int ok = 1; for (int i = 0; i < len; i++) if (sx[i] == fx && sy[i] == fy) ok = 0; if (ok) return; } }
static void step(void)
{
    if (dead) return;
    int nx = sx[0] + (dir == 1) - (dir == 3), ny = sy[0] + (dir == 2) - (dir == 0);
    if (nx < 0 || ny < 0 || nx >= CW || ny >= CH) { dead = 1; return; }
    for (int i = 0; i < len; i++) if (sx[i] == nx && sy[i] == ny) { dead = 1; return; }
    for (int i = len; i > 0; i--) { sx[i] = sx[i-1]; sy[i] = sy[i-1]; }
    sx[0] = nx; sy[0] = ny;
    if (nx == fx && ny == fy) { len++; score += 10; food(); }
}
static void draw(HDC dc)
{
    RECT rc = {0, 0, CW*SZ, CH*SZ + 30};
    HBRUSH bg = CreateSolidBrush(RGB(20, 30, 40)); FillRect(dc, &rc, bg); DeleteObject(bg);
    HBRUSH g = CreateSolidBrush(RGB(60, 220, 90)), r = CreateSolidBrush(RGB(240, 60, 50));
    for (int i = 0; i < len; i++) { RECT c = {sx[i]*SZ+1, sy[i]*SZ+1, sx[i]*SZ+SZ-1, sy[i]*SZ+SZ-1}; FillRect(dc, &c, g); }
    RECT f = {fx*SZ+3, fy*SZ+3, fx*SZ+SZ-3, fy*SZ+SZ-3}; FillRect(dc, &f, r);
    DeleteObject(g); DeleteObject(r);
    char t[64]; sprintf(t, dead ? "Game over! Score %d - press Space" : "Score: %d", score);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255)); TextOutA(dc, 6, CH*SZ + 6, t, (int)strlen(t));
}
static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE: SetTimer(w, 1, 120, NULL); return 0;
    case WM_TIMER: step(); InvalidateRect(w, NULL, FALSE); return 0;
    case WM_KEYDOWN:
        if (wp == VK_UP && dir != 2) dir = 0; else if (wp == VK_RIGHT && dir != 3) dir = 1;
        else if (wp == VK_DOWN && dir != 0) dir = 2; else if (wp == VK_LEFT && dir != 1) dir = 3;
        else if (wp == VK_SPACE && dead) reset(); else if (wp == VK_ESCAPE) DestroyWindow(w);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps);
        HDC mem = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, CW*SZ, CH*SZ + 30);
        HGDIOBJ o = SelectObject(mem, bm); draw(mem);
        BitBlt(dc, 0, 0, CW*SZ, CH*SZ + 30, mem, 0, 0, SRCCOPY);
        SelectObject(mem, o); DeleteObject(bm); DeleteDC(mem);
        EndPaint(w, &ps); return 0; }
    case WM_DESTROY: KillTimer(w, 1); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR cmd, int show)
{
    srand(GetTickCount()); reset();
    WNDCLASSA wc = {0}; wc.lpfnWndProc = WndProc; wc.hInstance = h; wc.lpszClassName = "Snake";
    RegisterClassA(&wc);
    RECT r = {0, 0, CW*SZ, CH*SZ + 30}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowExA(0, "Snake", "Snake (Windows game)", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, h, NULL);
    ShowWindow(w, show);
    MSG msg; while (GetMessageA(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    return 0;
}
