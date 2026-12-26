/* Note -- a small editable text document for PicoOS Pro 2.2.
 * Save writes Note.txt through the standard filesystem. Persistence depends
 * on the boot device; the application never claims a RAM-only save is durable. */
#include "picoapp.h"
#define CAP 262144
static char text[CAP];
static char fname[128] = "Note.txt";      /* the file being edited */
static char title[160], savedmsg[160];
static int len, pos, scroll, changed, anchor = -1;   /* selection: anchor..pos */
static const char *message = "Ctrl+S or Save to keep your changes";
static int W,H,cols,rows;

static void geometry(void) {
    cols=(W-32)/8; if(cols<1) cols=1;
    rows=(H-112)/16; if(rows<1) rows=1;
}
/* Character index to visual row/column. Explicit newlines and soft wraps. */
static void locate(int at,int *row,int *col) {
    int r=0,c=0;
    for(int i=0;i<at && i<len;i++) {
        if(text[i]=='\n') { r++; c=0; }
        else { if(c==cols) { r++; c=0; } c++; }
    }
    if(c==cols && at<len && text[at]!='\n') {r++;c=0;}
    *row=r; *col=c;
}
static int at_visual(int targetrow,int targetcol) {
    int best=0, r=0, c=0;
    for(int i=0;i<=len;i++) {
        if(c==cols && i<len && text[i]!='\n') {r++;c=0;}
        if(r>targetrow) break;
        if(r==targetrow && c<=targetcol) best=i;
        if(i==len) break;
        if(text[i]=='\n') {r++;c=0;} else c++;
    }
    return best;
}
static void keep_cursor(void) {
    int r,c; locate(pos,&r,&c); (void)c;
    if(r<scroll)scroll=r;
    if(r>=scroll+rows)scroll=r-rows+1;
    if(scroll<0)scroll=0;
}
static void save(void) {
    int n=api->fs_write(fname,text,(u32)len);
    if(n!=len) {message="Save failed; text is still in memory"; return;}
    changed=0;
    char status[128];
    if(api->persistence && api->persistence(status,sizeof status)>0)
        message=savedmsg;
    else message="Saved to memory; persistence may be unavailable";
}
static int sel_range(int *a,int *b);
static void render(void) {
    int cr,cc; locate(pos,&cr,&cc); keep_cursor();
    api->fill_rect(0,0,W,H,7);
    api->fill_rect(0,0,W,36,8);
    api->text(12,10,title,15,8);
    api->fill_rect(W-86,5,76,26,1);
    api->text(W-70,10,"Save",15,1);
    api->fill_rect(8,42,W-16,H-90,15);
    int row=0,col=0,sa=0,sb=0;
    if(!sel_range(&sa,&sb)) sa=sb=0;
    for(int i=0;i<len;i++) {
        char ch=text[i];
        if(ch=='\n') {row++;col=0;continue;}
        if(col==cols){row++;col=0;}
        if(row>=scroll && row<scroll+rows) {
            char s[2]={ch,0};
            int in=sa<sb && i>=sa && i<sb;
            api->text(16+col*8,50+(row-scroll)*16,s,in?15:0,in?9:15);
        }
        col++;
    }
    if(cr>=scroll && cr<scroll+rows)
        api->fill_rect(16+cc*8,50+(cr-scroll)*16,2,16,1);
    api->text(12,H-41,message,0,7);
    api->text(12,H-22,changed?"Unsaved changes":"Shift+arrows or drag selects  |  Ctrl+A all  |  Ctrl+C copy  |  Ctrl+X cut  |  Ctrl+V paste",0,7);
}
static int has_clip(void) { return api->version >= 33 && api->clip_set && api->clip_text; }
static int sel_range(int *a,int *b) {
    if(anchor<0 || anchor==pos) return 0;
    if(anchor>len) anchor=len;
    *a=anchor<pos?anchor:pos; *b=anchor<pos?pos:anchor; return 1;
}
static void remove_range(int a,int b) {
    if(b<=a) return;
    for(int i=b;i<=len;i++) text[a+i-b]=text[i];
    len-=b-a; text[len]=0; pos=a; anchor=-1; changed=1;
}
static int delete_sel(void) { int a,b; if(!sel_range(&a,&b)) return 0; remove_range(a,b); return 1; }
/* no selection: Ctrl+C / Ctrl+X take the whole line the cursor is on */
static void line_range(int *a,int *b) {
    int s0=pos; while(s0>0 && text[s0-1]!='\n') s0--;
    int e=pos; while(e<len && text[e]!='\n') e++;
    if(e<len) e++;            /* with its newline */
    *a=s0; *b=e;
}
static void copy_cut(int cut) {
    if(!has_clip()){message="Copy needs the newest PicoOS ISO";return;}
    int a,b,whole=0;
    if(!sel_range(&a,&b)){line_range(&a,&b);whole=1;}
    if(b<=a) return;
    api->clip_set(CLIP_TEXT,text+a,b-a);
    if(cut){remove_range(a,b);message=whole?"Line cut - Ctrl+V pastes it":"Cut - Ctrl+V pastes it";}
    else message=whole?"Line copied - Ctrl+V pastes it":"Copied - Ctrl+V pastes it";
}
static void paste(void) {
    if(!has_clip()){message="Paste needs the newest PicoOS ISO";return;}
    static char t[16384];
    int n=api->clip_text(t,sizeof t);
    if(n<=0){message="The clipboard is empty";return;}
    delete_sel();
    int put=0;
    for(int j=0;j<n;j++){
        char c=t[j];
        if(c=='\r') continue;
        if(c=='\t') c=' ';
        if(!((c>=32 && c<=126)||c=='\n')) continue;
        if(len>=CAP-1){message="Document full; save your work";break;}
        for(int i=len;i>pos;i--)text[i]=text[i-1];
        text[pos++]=c;text[++len]=0;put++;
    }
    if(put){changed=1;message="Pasted";}
}
static void edit_key(int k) {
    int shift=api->keydown(0x2A)||api->keydown(0x36);
    if(k==1){anchor=0;pos=len;message="All selected - Ctrl+C copies, Ctrl+X cuts";return;}   /* Ctrl+A */
    if(k==3){copy_cut(0);return;}                                                   /* Ctrl+C */
    if(k==24){copy_cut(1);return;}                                                  /* Ctrl+X */
    if(k==22){paste();return;}                                                      /* Ctrl+V */
    if(k==KEY_LEFT||k==KEY_RIGHT||k==KEY_UP||k==KEY_DOWN||k==KEY_HOME||k==KEY_END){
        if(shift){ if(anchor<0) anchor=pos; }
        else {
            int a,b;
            if(sel_range(&a,&b) && (k==KEY_LEFT||k==KEY_RIGHT)){ pos=k==KEY_LEFT?a:b; anchor=-1; return; }
            anchor=-1;
        }
    }
    if((k==8 || k==KEY_DEL) && delete_sel()){message="Ctrl+S or Save to keep your changes";return;}
    if(((k>=32 && k<=126)||k=='\n'||k=='\r') && anchor>=0) delete_sel();

    if(k==19){save();return;}
    if(k==KEY_LEFT){if(pos>0)pos--;return;}
    if(k==KEY_RIGHT){if(pos<len)pos++;return;}
    if(k==KEY_UP || k==KEY_DOWN){int r,c;locate(pos,&r,&c);if(k==KEY_UP && r>0)pos=at_visual(r-1,c);if(k==KEY_DOWN) {int endr,endc;locate(len,&endr,&endc);if(r<endr)pos=at_visual(r+1,c);}return;}
    if(k==KEY_HOME || k==KEY_END){int r,c;locate(pos,&r,&c);pos=at_visual(r,k==KEY_HOME?0:cols);return;}
    if(k==8 || k==KEY_DEL){int i;if(k==8){if(!pos)return;pos--;} else if(pos>=len)return;for(i=pos;i<len-1;i++)text[i]=text[i+1];text[--len]=0;changed=1;message="Ctrl+S or Save to keep your changes";return;}
    if(k=='\r')k='\n';
    if((k>=32 && k<=126)||k=='\n'){
        if(len>=CAP-1){message="Document full; save your work";return;}
        for(int i=len;i>pos;i--)text[i]=text[i-1];
        text[pos++]=(char)k;text[++len]=0;changed=1;message="Ctrl+S or Save to keep your changes";
    }
}
int app_main(int argc,char **argv) {
    /* "note.pico Documents/todo.txt" edits that file */
    if(argc>=2 && argv[1] && argv[1][0]) { int i=0; for(;argv[1][i] && i<127;i++) fname[i]=argv[1][i]; fname[i]=0; }
    { const char *b=fname; for(const char *p=fname;*p;p++) if(*p=='/') b=p+1;
      int t=0; const char *pre="Notepad  -  "; while(*pre) title[t++]=*pre++;
      while(*b && t<70) title[t++]=*b++; title[t]=0;
      t=0; pre="Saved "; while(*pre) savedmsg[t++]=*pre++;
      for(const char *p=fname;*p && t<150;p++) savedmsg[t++]=*p; savedmsg[t]=0; }
    if(!api->gfx_mode(1))return 1;
    api->gfx_size(&W,&H);api->cursor(0);geometry();
    int n=api->fs_read(fname,text,CAP-1);
    if(n>=0){ len=n; for(int i=0;i<len;i++) if(text[i]==0) text[i]=' '; text[len]=0; pos=0; message="Opened - Ctrl+S saves"; }
    else message="New file - Ctrl+S saves";
    int redraw=1,oldb=0,dragging=0;
    /* Ignore the key used to launch Note until Enter has actually been
     * released. A stuck USB repeat must not insert thousands of newlines. */
    int enter_blocked=1;
    u32 enter_guard=api->ms()+250;
    while(1) {
        int nw,nh; api->gfx_size(&nw,&nh);
        if(nw!=W || nh!=H) { W=nw; H=nh; geometry(); redraw=1; }
        if ((s32)(api->ms()-enter_guard)>=0 && !api->keydown(0x1c)) enter_blocked=0;
        int k, handled=0;
        /* Never let an endlessly repeating device starve redraw or desktop. */
        while(handled++ < 24 && (k=api->poll())) {
            if(k==27 || k==KEY_F4)goto done;
            if(k=='\n' || k=='\r') {
                if(enter_blocked) continue;
                enter_blocked=1;
            }
            edit_key(k);redraw=1;
        }
        int x=0,y=0,b=0;
        int have=api->mouse_px(&x,&y,&b);
        if(!have) b=0;
        if(have && (b&1) && !(oldb&1)) {
            if(y>=5 && y<31 && x>=W-86 && x<W-10) save();
            else if(x>=16 && x<W-16 && y>=50 && y<50+rows*16) {
                pos=at_visual(scroll+(y-50)/16,(x-16)/8);
                anchor=pos; dragging=1;
            }
            redraw=1;
        } else if(have && (b&1) && dragging) {          /* drag: select */
            int yy=y<50?50:y; if(yy>=50+rows*16) yy=50+rows*16-1;
            int xx=x<16?16:x;
            int np=at_visual(scroll+(yy-50)/16,(xx-16)/8);
            if(y<50 && scroll>0) scroll--;
            if(np!=pos){pos=np;redraw=1;}
        }
        if(!(b&1) && dragging){ dragging=0; if(anchor==pos) anchor=-1; redraw=1; }
        if(have && (b&2) && !(oldb&2)) {                /* right click: copy the selection, else paste */
            int a,c2; if(sel_range(&a,&c2)) copy_cut(0); else paste();
            redraw=1;
        }
        oldb=b;
        if(redraw){render();redraw=0;}
        api->sleep(25);
    }
done:
    api->cursor(1);api->gfx_mode(0);return 0;
}
