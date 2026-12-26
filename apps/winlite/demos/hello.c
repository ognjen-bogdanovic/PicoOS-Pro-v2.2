/* Console demo for WinLite: printf, scanf, files, malloc, time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
int main(int argc, char **argv)
{
    char name[64];
    printf("Hello from a real Windows .exe running on PicoOS!\n");
    printf("argc=%d argv[0]=%s\n", argc, argv[0]);
    SYSTEM_INFO si; GetSystemInfo(&si);
    printf("CPUs: %lu, page size: %lu, tick: %lu ms\n", si.dwNumberOfProcessors, si.dwPageSize, GetTickCount());
    FILE *f = fopen("winlite-test.txt", "w");
    if (f) { fprintf(f, "Written by hello.exe, pi=%.4f\n", 3.14159265); fclose(f); }
    f = fopen("winlite-test.txt", "r");
    if (f) { char line[80]; if (fgets(line, sizeof line, f)) printf("File says: %s", line); fclose(f); }
    int *a = malloc(1000 * sizeof(int)); long sum = 0;
    for (int i = 0; i < 1000; i++) { a[i] = i * i; sum += a[i]; }
    free(a);
    printf("Sum of squares 0..999 = %ld\n", sum);
    printf("What is your name? ");
    if (scanf("%63s", name) == 1) printf("Nice to meet you, %s!\n", name);
    printf("Press Enter to quit...");
    getchar(); getchar();
    return 0;
}
