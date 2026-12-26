#include <stdio.h>
#include <string.h>
#define app_main weather_app_main
#include "../../store_apps/weather.c"
picoapi_t *api;
int main(void){const char*a="{\"current_units\":{},\"current\":{\"time\":\"2026-11-08T20:45\",\"temperature_2m\":-6.7,\"relative_humidity_2m\":90,\"weather_code\":2,\"wind_speed_10m\":10.4}}";if(!parse(a)||temperature!=-67||humidity!=90||weather_code!=2||wind!=104||strcmp(obs,"2026-11-08T20:45"))return 1;if(parse("{\"current\":{\"temperature_2m\":null}}"))return 2;puts("PASS: parse valid model response, signed tenths, null and missing data");return 0;}
