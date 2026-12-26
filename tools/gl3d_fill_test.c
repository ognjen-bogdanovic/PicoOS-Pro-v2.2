#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef unsigned char u8;
static int W=480,H=270; static u8 *fb,*fb2; static short *zb,*zb2;

static void old_fill(u8*fb,short*zb,int ax, int ay, int az, int bx, int by, int bz, int cx, int cy, int cz, int col, int ylo, int yhi)
{
    int area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area <= 0) return;
    int minx = ax < bx ? ax : bx; if (cx < minx) minx = cx;
    int maxx = ax > bx ? ax : bx; if (cx > maxx) maxx = cx;
    int miny = ay < by ? ay : by; if (cy < miny) miny = cy;
    int maxy = ay > by ? ay : by; if (cy > maxy) maxy = cy;
    if (minx < 0) minx = 0; if (miny < 0) miny = 0;
    if (maxx > W - 1) maxx = W - 1; if (maxy > H - 1) maxy = H - 1;
    if (miny < ylo) miny = ylo; if (maxy > yhi) maxy = yhi;
    if (minx > maxx || miny > maxy) return;
    int dzdx = ((bz - az) * (cy - ay) - (cz - az) * (by - ay)) * 1024 / area;
    int dzdy = ((cz - az) * (bx - ax) - (bz - az) * (cx - ax)) * 1024 / area;
    int e0x = -(cy - by), e0y = (cx - bx);
    int e1x = -(ay - cy), e1y = (ax - cx);
    int e2x = -(by - ay), e2y = (bx - ax);
    for (int y = miny; y <= maxy; y++) {
        int e0 = e0x * (minx - bx) + e0y * (y - by);
        int e1 = e1x * (minx - cx) + e1y * (y - cy);
        int e2 = e2x * (minx - ax) + e2y * (y - ay);
        int z = az * 1024 + dzdx * (minx - ax) + dzdy * (y - ay);
        u8 *row = fb + y * W; short *zr = zb + y * W;
        for (int x = minx; x <= maxx; x++) {
            if ((e0 | e1 | e2) >= 0) { int zz = z >> 4; if (zz < zr[x]) { zr[x] = (short)zz; row[x] = (u8)col; } }
            e0 += e0x; e1 += e1x; e2 += e2x; z += dzdx;
        }
    }
}

/* floor(n/d) and ceil(n/d) for d > 0 */
static inline int fdiv(int n, int d) { int q = n / d; return (n % d != 0 && n < 0) ? q - 1 : q; }
static inline int cdiv(int n, int d) { int q = n / d; return (n % d != 0 && n > 0) ? q + 1 : q; }

static void new_fill(u8*fb,short*zb,int ax, int ay, int az, int bx, int by, int bz, int cx, int cy, int cz, int col, int ylo, int yhi)
{
    int area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area <= 0) return;
    int minx = ax < bx ? ax : bx; if (cx < minx) minx = cx;
    int maxx = ax > bx ? ax : bx; if (cx > maxx) maxx = cx;
    int miny = ay < by ? ay : by; if (cy < miny) miny = cy;
    int maxy = ay > by ? ay : by; if (cy > maxy) maxy = cy;
    if (minx < 0) minx = 0; if (miny < 0) miny = 0;
    if (maxx > W - 1) maxx = W - 1; if (maxy > H - 1) maxy = H - 1;
    if (miny < ylo) miny = ylo; if (maxy > yhi) maxy = yhi;
    if (minx > maxx || miny > maxy) return;
    int dzdx = ((bz - az) * (cy - ay) - (cz - az) * (by - ay)) * 1024 / area;
    int dzdy = ((cz - az) * (bx - ax) - (bz - az) * (cx - ax)) * 1024 / area;
    int e0x = -(cy - by), e0y = (cx - bx);
    int e1x = -(ay - cy), e1y = (ax - cx);
    int e2x = -(by - ay), e2y = (bx - ax);
    for (int y = miny; y <= maxy; y++) {
        int e0 = e0x * (minx - bx) + e0y * (y - by);
        int e1 = e1x * (minx - cx) + e1y * (y - cy);
        int e2 = e2x * (minx - ax) + e2y * (y - ay);
        /* the span where e0,e1,e2 >= 0 (e_k(x) = e_k + ekx * (x - minx)) */
        int lo = 0, hi = maxx - minx;
        if (e0x > 0) { int t = cdiv(-e0, e0x); if (t > lo) lo = t; } else if (e0x < 0) { int t = fdiv(e0, -e0x); if (t < hi) hi = t; } else if (e0 < 0) continue;
        if (e1x > 0) { int t = cdiv(-e1, e1x); if (t > lo) lo = t; } else if (e1x < 0) { int t = fdiv(e1, -e1x); if (t < hi) hi = t; } else if (e1 < 0) continue;
        if (e2x > 0) { int t = cdiv(-e2, e2x); if (t > lo) lo = t; } else if (e2x < 0) { int t = fdiv(e2, -e2x); if (t < hi) hi = t; } else if (e2 < 0) continue;
        if (lo > hi) continue;
        int z = az * 1024 + dzdx * (minx + lo - ax) + dzdy * (y - ay);
        u8 *row = fb + y * W + minx + lo;
        short *zr = zb + y * W + minx + lo;
        for (int n = hi - lo + 1; n > 0; n--, row++, zr++, z += dzdx) {
            int zz = z >> 4;
            if (zz < *zr) { *zr = (short)zz; *row = (u8)col; }
        }
    }
}

int main(void)
{
    fb=malloc(W*H); fb2=malloc(W*H); zb=malloc(W*H*2); zb2=malloc(W*H*2);
    srand(1); int bad=0, n=0;
    for (int it=0; it<200000; it++) {
        if (it%50==0) { memset(fb,0,W*H); memset(fb2,0,W*H); for(int i=0;i<W*H;i++) zb[i]=zb2[i]=0x7FFF; }
        int v[9]; for(int k=0;k<9;k+=3){ v[k]=rand()%(W+200)-100; v[k+1]=rand()%(H+200)-100; v[k+2]=rand()%1024; }
        int ylo=(rand()%2)?0:rand()%H, yhi=(rand()%2)?H-1:ylo+rand()%(H-ylo);
        int col=1+rand()%255;
        old_fill(fb,zb,v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8],col,ylo,yhi);
        new_fill(fb2,zb2,v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8],col,ylo,yhi);
        n++;
        if (memcmp(fb,fb2,W*H)||memcmp(zb,zb2,W*H*2)) { bad++; if(bad<4) printf("MISMATCH at it %d\n",it); memcpy(fb2,fb,W*H); memcpy(zb2,zb,W*H*2);} }
    printf("triangles %d mismatches %d\n",n,bad);
    /* speed: big triangles */
    struct timespec a,b; memset(fb,0,W*H);
    for(int pass=0;pass<2;pass++){
        for(int i=0;i<W*H;i++) zb[i]=0x7FFF;
        clock_gettime(CLOCK_MONOTONIC,&a);
        for(int r=0;r<3000;r++){ int s=r%40; (pass?new_fill:old_fill)(fb,zb,40+s,20,300,440-s,60,500,200,250-s,200,5,0,H-1); for(int i=0;i<1;i++); if(r%4==0) for(int i=0;i<W*H;i++) zb[i]=0x7FFF; }
        clock_gettime(CLOCK_MONOTONIC,&b);
        printf("%s: %.1f ms\n", pass?"new":"old", (b.tv_sec-a.tv_sec)*1e3+(b.tv_nsec-a.tv_nsec)/1e6);
    }
    return 0;
}
