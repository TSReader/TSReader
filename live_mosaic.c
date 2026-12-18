/* Live mosaic for TSReader. GPL-3.0; see LICENSE. libVLC 3 is loaded at runtime. */
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "TSReader.h"
#include "resource.h"
#include "live_mosaic.h"

extern PVARIABLES v;
#define TILE_MAX MAX_PAT_ENTRIES
#define RING_BYTES (188u * 65536u)
#define TILE_ID 1100
#define TIMER_ID 1

typedef void VLC;
typedef int (__cdecl *OpenCb)(void*,void**,uint64_t*);
typedef ptrdiff_t (__cdecl *ReadCb)(void*,unsigned char*,size_t);
typedef int (__cdecl *SeekCb)(void*,uint64_t);
typedef void (__cdecl *CloseCb)(void*);
static struct {
    HMODULE dll;
    VLC* (__cdecl *new_instance)(int,const char*const*);
    void (__cdecl *release)(VLC*);
    VLC* (__cdecl *media_new_callbacks)(VLC*,OpenCb,ReadCb,SeekCb,CloseCb,void*);
    void (__cdecl *media_add_option)(VLC*,const char*);
    void (__cdecl *media_release)(VLC*);
    VLC* (__cdecl *player_new_from_media)(VLC*);
    void (__cdecl *player_release)(VLC*);
    void (__cdecl *player_set_hwnd)(VLC*,void*);
    void (__cdecl *player_stop)(VLC*);
    int (__cdecl *player_play)(VLC*);
    void (__cdecl *audio_set_mute)(VLC*,int);
    int (__cdecl *audio_set_volume)(VLC*,int);
    void (__cdecl *video_set_mouse_input)(VLC*,unsigned);
    void (__cdecl *video_set_key_input)(VLC*,unsigned);
} api;
static VLC *instance;
static HWND window;
static SRWLOCK ringLock = SRWLOCK_INIT;
static CONDITION_VARIABLE ringChanged = CONDITION_VARIABLE_INIT;
static BYTE ring[RING_BYTES];
static uint64_t head;
static LONG enabled;

typedef struct Tile {
    unsigned sid;
    HWND video, check;
    VLC* player;
    uint64_t cursor;
    LONG stopping;
} Tile;
static Tile tiles[TILE_MAX];

/* The transport parser never waits for a playback thread or performs I/O. */
void LiveMosaic_Feed(const BYTE *data, int bytes, int packet_size)
{
    size_t n, pos, first;
    if (!InterlockedCompareExchange(&enabled,0,0) || packet_size!=188 || bytes<=0 || !data || *data!=0x47) return;
    n=(size_t)(bytes/188)*188;
    if(n>RING_BYTES){data+=n-RING_BYTES;n=RING_BYTES;}
    AcquireSRWLockExclusive(&ringLock);
    if (enabled) {
        pos=(size_t)(head%RING_BYTES); first=min(n,RING_BYTES-pos);
        memcpy(ring+pos,data,first); memcpy(ring,data+first,n-first); head+=n;
        WakeAllConditionVariable(&ringChanged);
    }
    ReleaseSRWLockExclusive(&ringLock);
}
static int __cdecl open_stream(void *opaque,void **data,uint64_t *size)
{
    Tile *t=(Tile*)opaque;
    AcquireSRWLockExclusive(&ringLock);
    t->cursor=head>188u*2048u?head-188u*2048u:0;
    ReleaseSRWLockExclusive(&ringLock);
    *data=t; *size=UINT64_MAX; return 0;
}
static ptrdiff_t __cdecl read_stream(void *opaque,unsigned char *dst,size_t len)
{
    Tile *t=(Tile*)opaque; size_t n,pos,first;
    AcquireSRWLockExclusive(&ringLock);
    while (!t->stopping && enabled && t->cursor==head)
        SleepConditionVariableSRW(&ringChanged,&ringLock,100,0);
    if(t->stopping || !enabled){ReleaseSRWLockExclusive(&ringLock);return 0;}
    if(head-t->cursor>RING_BYTES)t->cursor=head-RING_BYTES;
    n=(size_t)min((uint64_t)len,head-t->cursor);
    pos=(size_t)(t->cursor%RING_BYTES);first=min(n,RING_BYTES-pos);
    memcpy(dst,ring+pos,first);memcpy(dst+first,ring,n-first);t->cursor+=n;
    ReleaseSRWLockExclusive(&ringLock);return (ptrdiff_t)n;
}
static void __cdecl close_stream(void *opaque){(void)opaque;}

static BOOL load_vlc(void)
{
    char dir[MAX_PATH],path[MAX_PATH]; DWORD n;
    n=GetEnvironmentVariableA("TSREADER_VLC_DIR",dir,MAX_PATH);
    if(n==0 || n>=MAX_PATH){
        n=GetEnvironmentVariableA("ProgramFiles(x86)",dir,MAX_PATH);
        if(n==0 || n>=MAX_PATH)n=GetEnvironmentVariableA("ProgramFiles",dir,MAX_PATH);
        if(n && n<MAX_PATH)strcat_s(dir,sizeof(dir),"\\VideoLAN\\VLC"); else dir[0]=0;
    }
    if(dir[0] && _snprintf_s(path,sizeof(path),_TRUNCATE,"%s\\libvlc.dll",dir)>0)
        api.dll=LoadLibraryExA(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!api.dll)return FALSE;
#define LOAD(member,symbol) do{ *(FARPROC*)&api.member=GetProcAddress(api.dll,"libvlc_" #symbol); if(!api.member)goto fail; }while(0)
    LOAD(new_instance,new); LOAD(release,release); LOAD(media_new_callbacks,media_new_callbacks);
    LOAD(media_add_option,media_add_option); LOAD(media_release,media_release);
    LOAD(player_new_from_media,media_player_new_from_media); LOAD(player_release,media_player_release);
    LOAD(player_set_hwnd,media_player_set_hwnd); LOAD(player_stop,media_player_stop); LOAD(player_play,media_player_play);
    LOAD(audio_set_mute,audio_set_mute); LOAD(audio_set_volume,audio_set_volume);
    LOAD(video_set_mouse_input,video_set_mouse_input); LOAD(video_set_key_input,video_set_key_input);
#undef LOAD
    { const char *args[]={"--no-video-title-show","--no-osd","--avcodec-hw=any","--quiet"};
      instance=api.new_instance(4,args); }
    if(instance)return TRUE;
fail:
    FreeLibrary(api.dll);ZeroMemory(&api,sizeof(api));return FALSE;
}
static void stop_tile(Tile *t)
{
    AcquireSRWLockExclusive(&ringLock);t->stopping=1;WakeAllConditionVariable(&ringChanged);ReleaseSRWLockExclusive(&ringLock);
    if(t->player){api.player_stop(t->player);api.player_release(t->player);}
    if(t->video)DestroyWindow(t->video);if(t->check)DestroyWindow(t->check);
    ZeroMemory(t,sizeof(*t));
}
static void start_tile(HWND hwnd,int index,unsigned sid)
{
    Tile *t=&tiles[index]; VLC *media; char option[64],label[128];
    if(!sid)return;
    t->sid=sid; _snprintf_s(label,sizeof(label),_TRUNCATE,"Audio - Service %u",sid);
    t->video=CreateWindowExA(0,"STATIC","",WS_CHILD|WS_VISIBLE|SS_BLACKRECT,0,0,10,10,hwnd,NULL,v->hInstance,NULL);
    t->check=CreateWindowExA(0,"BUTTON",label,WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX|WS_TABSTOP,0,0,10,10,hwnd,(HMENU)(INT_PTR)(TILE_ID+index),v->hInstance,NULL);
    if(!t->video || !t->check)goto fail;
    media=api.media_new_callbacks(instance,open_stream,read_stream,NULL,close_stream,t);
    if(!media)goto fail;
    _snprintf_s(option,sizeof(option),_TRUNCATE,":program=%u",sid);
    api.media_add_option(media,option);api.media_add_option(media,":demux=ts");api.media_add_option(media,":live-caching=400");
    api.media_add_option(media,":volume=0");
    t->player=api.player_new_from_media(media);api.media_release(media);
    if(!t->player)goto fail;
    api.player_set_hwnd(t->player,t->video);api.video_set_mouse_input(t->player,0);api.video_set_key_input(t->player,0);
    api.audio_set_mute(t->player,1);api.audio_set_volume(t->player,0);
    if(api.player_play(t->player)!=0)goto fail;
    api.audio_set_mute(t->player,1);api.audio_set_volume(t->player,0);return;
fail:
    stop_tile(t);
}
static void layout(HWND hwnd)
{
    RECT r;int n=0,i,j=0,c=1,rows=1,w,h,x,y,vh,best=0;GetClientRect(hwnd,&r);
    for(i=0;i<TILE_MAX;i++)if(tiles[i].sid)n++;
    if(!n){InvalidateRect(hwnd,NULL,TRUE);return;}
    for(i=1;i<=n;i++){
        int rr=(n+i-1)/i,tw=r.right/i,th=max(0,r.bottom/rr-23);
        int score=min(tw,th*16/9);if(score>best){best=score;c=i;rows=rr;}
    }
    w=max(1,r.right/c);h=max(1,r.bottom/rows);vh=max(1,h-23);
    for(i=0;i<TILE_MAX;i++)if(tiles[i].sid){
        x=(j%c)*w;y=(j/c)*h;j++;
        MoveWindow(tiles[i].video,x+1,y+1,max(1,w-2),max(1,vh-2),TRUE);
        MoveWindow(tiles[i].check,x+3,y+vh,max(1,w-6),22,TRUE);
    }
    InvalidateRect(hwnd,NULL,TRUE);
}
static void update_label(Tile *t)
{
    char title[128],treeText[96]; int i; TVITEMA item;
    for(i=0;i<MAX_PAT_ENTRIES;i++)if((unsigned)v->pat.pmt[i].nProgramNumber==t->sid)break;
    if(i==MAX_PAT_ENTRIES)return;
    ZeroMemory(&item,sizeof(item));item.mask=TVIF_TEXT;item.hItem=v->pat.pmt[i].hPMTTreeItem;
    item.pszText=treeText;item.cchTextMax=sizeof(treeText);treeText[0]=0;
    if(item.hItem && SendMessageA(GetDlgItem(v->hDlgSIParser,IDC_SI_TREE),TVM_GETITEMA,0,(LPARAM)&item) && treeText[0])
        _snprintf_s(title,sizeof(title),_TRUNCATE,"Audio - %s",treeText);
    else _snprintf_s(title,sizeof(title),_TRUNCATE,"Audio - Service %u",t->sid);
    SetWindowTextA(t->check,title);
}
static int video_type(int t){return t==1||t==2||t==0x10||t==0x1b||t==0x24||t==0x42||t==0xea;}
static void refresh(HWND hwnd)
{
    unsigned wanted[TILE_MAX];int n=0,i,k,j,changed=0;
    /* Only scalar PAT/PMT fields; no parser-owned pointers are retained. */
    for(i=0;i<MAX_PAT_ENTRIES;i++){
        unsigned sid=(unsigned)v->pat.pmt[i].nProgramNumber;
        if(!sid || sid>65535 || !v->pat.pmt[i].nPMTPID || !v->pat.pmt[i].fCompleted)continue;
        for(k=0;k<MAX_ESLIST_ENTRIES;k++){
            if(!v->pat.pmt[i].es[k].nESPID)break;
            if(video_type(v->pat.pmt[i].es[k].nStreamType)){for(j=0;j<n && wanted[j]!=sid;j++);if(j==n)wanted[n++]=sid;break;}
        }
    }
    for(i=0;i<TILE_MAX;i++)if(tiles[i].sid){
        for(j=0;j<n && wanted[j]!=tiles[i].sid;j++);if(j==n){stop_tile(&tiles[i]);changed=1;}
    }
    for(j=0;j<n;j++){
        for(i=0;i<TILE_MAX && tiles[i].sid!=wanted[j];i++);if(i<TILE_MAX)continue;
        for(i=0;i<TILE_MAX && tiles[i].sid;i++);if(i<TILE_MAX){start_tile(hwnd,i,wanted[j]);changed=1;}
    }
    if(changed)layout(hwnd);
    /* VLC may create audio output asynchronously: maintain checkbox state. */
    for(i=0;i<TILE_MAX;i++)if(tiles[i].player){update_label(&tiles[i]);int on=(SendMessage(tiles[i].check,BM_GETCHECK,0,0)==BST_CHECKED);api.audio_set_mute(tiles[i].player,!on);api.audio_set_volume(tiles[i].player,on?100:0);}
}
static LRESULT CALLBACK wndproc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg){
    case WM_TIMER: if(wp==TIMER_ID)refresh(hwnd);return 0;
    case WM_SIZE:layout(hwnd);return 0;
    case WM_COMMAND:if(LOWORD(wp)>=TILE_ID && LOWORD(wp)<TILE_ID+TILE_MAX && HIWORD(wp)==BN_CLICKED){
        Tile *t=&tiles[LOWORD(wp)-TILE_ID];if(t->player){int on=SendMessage(t->check,BM_GETCHECK,0,0)==BST_CHECKED;api.audio_set_mute(t->player,!on);api.audio_set_volume(t->player,on?100:0);}return 0;}break;
    case WM_PAINT:{PAINTSTRUCT ps;RECT r;HDC dc=BeginPaint(hwnd,&ps);int i;GetClientRect(hwnd,&r);FillRect(dc,&r,(HBRUSH)GetStockObject(BLACK_BRUSH));
        for(i=0;i<TILE_MAX && !tiles[i].sid;i++);if(i==TILE_MAX){SetTextColor(dc,RGB(230,230,230));SetBkMode(dc,TRANSPARENT);DrawTextA(dc,"Waiting for video services...",-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}EndPaint(hwnd,&ps);return 0;}
    case WM_CLOSE:DestroyWindow(hwnd);return 0;
    case WM_DESTROY:{int i;KillTimer(hwnd,TIMER_ID);AcquireSRWLockExclusive(&ringLock);InterlockedExchange(&enabled,0);WakeAllConditionVariable(&ringChanged);ReleaseSRWLockExclusive(&ringLock);
        for(i=0;i<TILE_MAX;i++)if(tiles[i].sid)stop_tile(&tiles[i]);if(instance){api.release(instance);instance=NULL;}if(api.dll){FreeLibrary(api.dll);ZeroMemory(&api,sizeof(api));}window=NULL;return 0;}
    }
    return DefWindowProcA(hwnd,msg,wp,lp);
}
void LiveMosaic_Close(void){if(window)DestroyWindow(window);}
void LiveMosaic_Show(HWND owner)
{
    WNDCLASSA wc;
    if(window){ShowWindow(window,SW_RESTORE);SetForegroundWindow(window);return;}
    if(!load_vlc()){MessageBoxA(owner,"Install 32-bit VLC 3, or set TSREADER_VLC_DIR to its directory. Live mosaic requires libvlc.dll and the VLC plugins.","Live Mosaic",MB_OK|MB_ICONWARNING);return;}
    ZeroMemory(&wc,sizeof(wc));wc.hInstance=v->hInstance;wc.lpfnWndProc=wndproc;wc.lpszClassName="TSReaderLiveMosaic";wc.hCursor=LoadCursor(NULL,IDC_ARROW);wc.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);RegisterClassA(&wc);
    AcquireSRWLockExclusive(&ringLock);head=0;InterlockedExchange(&enabled,1);ReleaseSRWLockExclusive(&ringLock);
    window=CreateWindowExA(0,wc.lpszClassName,"TSReader - Live Mosaic",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,960,600,NULL,NULL,v->hInstance,NULL);
    if(!window){InterlockedExchange(&enabled,0);if(instance)api.release(instance);instance=NULL;FreeLibrary(api.dll);ZeroMemory(&api,sizeof(api));return;}
    ShowWindow(window,SW_SHOW);SetTimer(window,TIMER_ID,500,NULL);refresh(window);
}
