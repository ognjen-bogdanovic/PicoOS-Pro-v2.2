#include <stdio.h>
#define app_main calendar_app_main
#include "../../store_apps/calendar.c"
picoapi_t *api;
int main(void){if(weekday(2026,11,8)!=6||weekday(2000,1,1)!=5||weekday(2024,2,29)!=3||days(1900,2)!=28||days(2000,2)!=29||days(2024,2)!=29)return 1;year=2024;month=2;day=29;shift_day(1);if(year!=2024||month!=3||day!=1)return 2;shift_day(-1);shift_month(12);if(year!=2025||month!=2||day!=28)return 3;init();typed('a');if(event_index(datekey())!=0||!valid(&data))return 4;typed(8);if(data.count)return 5;puts("PASS: Gregorian weekdays, leap years, transitions and dated-note editing");return 0;}
