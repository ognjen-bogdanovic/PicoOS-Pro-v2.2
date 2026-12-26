/* DLL demo: exports used by dlltest.exe (load-time import) and via LoadLibrary. */
#include <windows.h>
__declspec(dllexport) int add_numbers(int a, int b) { return a + b; }
__declspec(dllexport) const char *dll_greeting(void) { return "Hello from mathlib.dll"; }
static int attached;
__declspec(dllexport) int dll_attached(void) { return attached; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { if (reason == DLL_PROCESS_ATTACH) attached = 1; return TRUE; }
