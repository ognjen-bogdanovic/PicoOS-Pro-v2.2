#include "picoapp.h"
double Sys_FloatTime(void) { return (double)api->ms() / 1000.0; }
