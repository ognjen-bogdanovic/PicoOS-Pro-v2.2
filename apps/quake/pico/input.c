/* Quake/PicoOS keyboard adapter. GPL-2.0-or-later, alongside quakegeneric. */
#include "picoapp.h"
#include "quakegeneric.h"
#define E0 0x100
struct keymap { int key, sc1, sc2; };
static const struct keymap map[] = {
    {K_ESCAPE,0x01,0}, {'1',0x02,0}, {'2',0x03,0}, {'3',0x04,0},
    {'4',0x05,0}, {'5',0x06,0}, {'6',0x07,0}, {'7',0x08,0},
    {'8',0x09,0}, {'9',0x0a,0}, {'0',0x0b,0}, {'-',0x0c,0}, {'=',0x0d,0},
    {K_BACKSPACE,0x0e,0}, {K_TAB,0x0f,0},
    {'q',0x10,0}, {'w',0x11,0}, {'e',0x12,0}, {'r',0x13,0},
    {'t',0x14,0}, {'y',0x15,0}, {'u',0x16,0}, {'i',0x17,0},
    {'o',0x18,0}, {'p',0x19,0}, {'[',0x1a,0}, {']',0x1b,0},
    {K_ENTER,0x1c,E0|0x1c}, {K_CTRL,0x1d,E0|0x1d},
    {'a',0x1e,0}, {'s',0x1f,0}, {'d',0x20,0}, {'f',0x21,0},
    {'g',0x22,0}, {'h',0x23,0}, {'j',0x24,0}, {'k',0x25,0},
    {'l',0x26,0}, {';',0x27,0}, {'\'',0x28,0}, {'`',0x29,0},
    {K_SHIFT,0x2a,0x36}, {'\\',0x2b,0}, {'z',0x2c,0},
    {'x',0x2d,0}, {'c',0x2e,0}, {'v',0x2f,0}, {'b',0x30,0},
    {'n',0x31,0}, {'m',0x32,0}, {',',0x33,0}, {'.',0x34,0}, {'/',0x35,0},
    {K_ALT,0x38,E0|0x38}, {K_SPACE,0x39,0},
    {K_F1,0x3b,0}, {K_F2,0x3c,0}, {K_F3,0x3d,0}, {K_F4,0x3e,0},
    {K_F5,0x3f,0}, {K_F6,0x40,0}, {K_F7,0x41,0}, {K_F8,0x42,0},
    {K_F9,0x43,0}, {K_F10,0x44,0}, {K_F11,0x57,0}, {K_F12,0x58,0},
    {K_UPARROW,E0|0x48,0}, {K_DOWNARROW,E0|0x50,0},
    {K_LEFTARROW,E0|0x4b,0}, {K_RIGHTARROW,E0|0x4d,0},
    {K_HOME,E0|0x47,0}, {K_END,E0|0x4f,0}, {K_PGUP,E0|0x49,0},
    {K_PGDN,E0|0x51,0}, {K_INS,E0|0x52,0}, {K_DEL,E0|0x53,0}
};
static unsigned char previous[sizeof(map)/sizeof(map[0])];
#define QE 256
static unsigned char queue_key[QE], queue_down[QE];
static unsigned head, tail;
static void push(int k,int down) {
    unsigned next=(head+1)%QE;
    if(next==tail) return;
    queue_key[head]=(unsigned char)k;queue_down[head]=(unsigned char)down;head=next;
}
static int translated(int p) {
    if(p >= 'A' && p <= 'Z') p += 'a'-'A';
    if(p == '\n' || p == '\r') return K_ENTER;
    if(p == '\b') return K_BACKSPACE;
    switch(p) {
    case KEY_UP: return K_UPARROW; case KEY_DOWN: return K_DOWNARROW;
    case KEY_LEFT: return K_LEFTARROW; case KEY_RIGHT: return K_RIGHTARROW;
    case KEY_HOME: return K_HOME; case KEY_END: return K_END;
    case KEY_PGUP: return K_PGUP; case KEY_PGDN: return K_PGDN;
    case KEY_DEL: return K_DEL; case KEY_INS: return K_INS;
    default: if(p>=KEY_F1 && p<=KEY_F10) return K_F1+(p-KEY_F1);
    }
    return p >= 1 && p <= 127 ? p : 0;
}
/* Physical state keeps movement continuous. The press queue fills gaps when
 * a quick tap starts and ends between two slow software-rendered frames. */
int QG_GetKey(int *down, int *key)
{
    if(head==tail) {
        unsigned char was[sizeof(map)/sizeof(map[0])];
        for(unsigned i=0;i<sizeof(map)/sizeof(map[0]);i++) {
            int now=api->keydown(map[i].sc1) || (map[i].sc2 && api->keydown(map[i].sc2));
            was[i]=previous[i];
            if(now!=previous[i]) {previous[i]=(unsigned char)now;push(map[i].key,now);}
        }
        if(api->poll) for(int count=0;count<128;count++) {
            int raw=api->poll(); if(!raw) break;
            int k=translated(raw); if(!k) continue;
            int found=-1;
            for(unsigned i=0;i<sizeof(map)/sizeof(map[0]);i++) if(map[i].key==k){found=(int)i;break;}
            if(found<0 || was[found] || previous[found]) continue;
            push(k,1);push(k,0);
        }
    }
    if(head==tail) return 0;
    *key=queue_key[tail];*down=queue_down[tail];tail=(tail+1)%QE;return 1;
}
