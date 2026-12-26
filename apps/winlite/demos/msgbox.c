/* GUI demo: a plain MessageBox. */
#include <windows.h>
int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR cmd, int show)
{
    int r = MessageBoxA(NULL, "Hello from Windows!\nThis MessageBox comes from a real .exe.", "WinLite", MB_YESNO | MB_ICONINFORMATION);
    MessageBoxA(NULL, r == IDYES ? "You clicked Yes." : "You clicked No.", "Result", MB_OK);
    return 0;
}
