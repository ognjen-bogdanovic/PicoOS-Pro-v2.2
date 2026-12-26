/* Uses mathlib.dll both ways: import table and LoadLibrary/GetProcAddress. */
#include <windows.h>
#include <stdio.h>
__declspec(dllimport) int add_numbers(int, int);
__declspec(dllimport) const char *dll_greeting(void);
__declspec(dllimport) int dll_attached(void);
int main(void)
{
    printf("%s\n", dll_greeting());
    printf("DllMain ran: %s\n", dll_attached() ? "yes" : "no");
    printf("add_numbers(40, 2) = %d\n", add_numbers(40, 2));
    HMODULE m = LoadLibraryA("mathlib.dll");
    int (*add)(int, int) = (int (*)(int, int))GetProcAddress(m, "add_numbers");
    printf("Via GetProcAddress: 7 + 8 = %d\n", add ? add(7, 8) : -1);
    return 0;
}
