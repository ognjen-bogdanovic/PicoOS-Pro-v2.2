/* Natural-colour and neutral-grey regression for the real Browser converter. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser_color.h"
#include "browser_palette.h"

static const unsigned char cga[16][3] = {
    {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},
    {170,85,0},{170,170,170},{85,85,85},{85,85,255},{85,255,85},
    {85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}
};
static unsigned char pal[768];

static void init_palette(void)
{
    memset(pal, 0, sizeof pal);
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pal[i*3+k] = cga[i][k];
    browser_shared_palette(pal);
}
static int dist(int r, int g, int b, int i, int weighted)
{
    int dr=r-pal[i*3], dg=g-pal[i*3+1], db=b-pal[i*3+2];
    int d=dr*dr+dg*dg+db*db;
    if (weighted) d += (dr-dg)*(dr-dg) + (db-dg)*(db-dg);
    return d;
}
static int nearest(int r, int g, int b, int legacy)
{
    int best=15, bd=0x7fffffff;
    if (!legacy && r==g && g==b) {
        static const unsigned char grey[4]={0,7,8,15};
        for (int n=0;n<28;n++) {
            int i=n<4?grey[n]:176+n-4, d=dist(r,g,b,i,1);
            if (d<bd) { bd=d; best=i; }
        }
        return best;
    }
    for (int i=0;i<256;i++) {
        if (i>=16 && i<80) continue;
        if (i>=200 && i<216) continue;
        if (legacy && i>=80 && i<216) continue;
        int d=dist(r,g,b,i,!legacy);
        if (d<bd) { bd=d; best=i; }
    }
    return best;
}
static int unique(const unsigned char *p, int n)
{
    int seen[256]={0}, total=0;
    for (int i=0;i<n;i++) if (!seen[p[i]]++) total++;
    return total;
}
static void region_mean(const unsigned char *pix, int w, int x0, int y0, int x1, int y1, int mean[3])
{
    int count=0; mean[0]=mean[1]=mean[2]=0;
    for (int y=y0;y<y1;y++) for (int x=x0;x<x1;x++) {
        int i=pix[y*w+x]; for (int k=0;k<3;k++) mean[k]+=pal[i*3+k]; count++;
    }
    for (int k=0;k<3;k++) mean[k]/=count;
}
static void dump(const char *path, const unsigned char *rgb, int w, int h)
{
    FILE *f=fopen(path,"wb"); if (!f) return;
    fprintf(f,"P6\n%d %d\n255\n",w,h); fwrite(rgb,1,(size_t)w*h*3,f); fclose(f);
}
int main(void)
{
    init_palette();
    /* Independently check that solid CSS colours really search all 176 entries. */
    unsigned state=1;
    for (int n=0;n<500;n++) {
        state=state*1664525u+1013904223u; int r=(state>>16)&255;
        state=state*1664525u+1013904223u; int g=(state>>16)&255;
        state=state*1664525u+1013904223u; int b=(state>>16)&255;
        int got=browser_color_index(r,g,b), want=nearest(r,g,b,0);
        if (got!=want) { fprintf(stderr,"FAIL full palette %d,%d,%d: %d != %d\n",r,g,b,got,want); return 1; }
    }
    enum { W=128,H=64,N=W*H };
    unsigned char *rgb=malloc(N*3), *now=malloc(N), *old=malloc(N), *shown=malloc(N*3);
    if (!rgb||!now||!old||!shown) return 2;
    for (int y=0;y<H;y++) for (int x=0;x<W;x++) {
        int r,g,b;
        if (y<24) { r=75+x/5; g=145+y; b=225-y/3; }
        else if (y<35) { r=35+x/8; g=115+y; b=170+(x%9); }
        else { r=55+(x%17); g=135+(y-35)*3; b=48+(x%11); }
        int dx=x-92,dy=y-45;
        if (dx*dx+dy*dy<95) { r=195; g=48+(x%8); b=38; }
        if (x>=29&&x<=37&&y>=27&&y<=56) { r=112; g=72; b=40; }
        int at=(y*W+x)*3; rgb[at]=r; rgb[at+1]=g; rgb[at+2]=b;
    }
    browser_color_quantize(rgb,W,H,now);
    for (int i=0;i<N;i++) old[i]=nearest(rgb[i*3],rgb[i*3+1],rgb[i*3+2],1);
    for (int i=0;i<N;i++) for (int k=0;k<3;k++) shown[i*3+k]=pal[now[i]*3+k];
    int un=unique(now,N), uo=unique(old,N);
    int mean[3];
    region_mean(now,W,2,2,70,20,mean);
    if (!(mean[2]>mean[0]+45 && mean[2]>mean[1]+25)) { fprintf(stderr,"FAIL sky %d,%d,%d\n",mean[0],mean[1],mean[2]); return 1; }
    region_mean(now,W,50,40,78,62,mean);
    if (!(mean[1]>mean[0]+35 && mean[1]>mean[2]+45)) { fprintf(stderr,"FAIL foliage %d,%d,%d\n",mean[0],mean[1],mean[2]); return 1; }
    region_mean(now,W,87,40,98,50,mean);
    if (!(mean[0]>mean[1]+60 && mean[0]>mean[2]+65)) { fprintf(stderr,"FAIL flower %d,%d,%d\n",mean[0],mean[1],mean[2]); return 1; }
    if (un<=uo || un<20) { fprintf(stderr,"FAIL natural colour variety new=%d old=%d\n",un,uo); return 1; }
    unsigned char grey_rgb[16*16*3],grey[16*16];
    for (int i=0;i<256;i++) grey_rgb[i*3]=grey_rgb[i*3+1]=grey_rgb[i*3+2]=(unsigned char)i;
    browser_color_quantize(grey_rgb,16,16,grey);
    for (int i=0;i<256;i++) {
        int at=grey[i]*3;
        if (pal[at]!=pal[at+1] || pal[at+1]!=pal[at+2]) { fprintf(stderr,"FAIL neutral grey at %d index %d\n",i,grey[i]); return 1; }
    }
    dump("tools/hosttest/out/natural-colour-original.ppm",rgb,W,H);
    dump("tools/hosttest/out/natural-colour-quantized.ppm",shown,W,H);
    printf("PASS: 500 full-palette CSS matches; natural colours %d -> %d; sky/foliage/flower chroma and 256 neutral greys\n",uo,un);
    free(rgb);free(now);free(old);free(shown);return 0;
}
