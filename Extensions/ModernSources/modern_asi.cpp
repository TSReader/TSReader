/* Native DTAPI ASI source for TSReader; GPL-3.0, see LICENSE. */
#include "packet_input.h"
#include <DTAPI.h>
#include <vector>
#include <cstdio>
#include <memory>
#include <algorithm>
using namespace Dtapi;
static PSOURCESTRUCT ss;
static HINSTANCE module;
static DtDevice device;
static DtInpChannel input;
struct Port { __int64 serial; int type,port,category; };
static std::vector<Port> ports;
static Port selected={};
static HANDLE thread;
static std::unique_ptr<PacketInput> packets;
static volatile LONG fifoOverruns,signalLocked;
static bool ready;
static char lastError[128];
static void failure(const char* operation,DTAPI_RESULT result){
    _snprintf_s(lastError,sizeof(lastError),_TRUNCATE,"%s: %s",operation,DtapiResult2Str(result));
    OutputDebugStringA(lastError);
}
static bool check(DTAPI_RESULT r,const char* operation){if(r==DTAPI_OK)return true;failure(operation,r);return false;}
static bool enumerate(){
    DtHwFuncDesc hw[512];int count=0;ports.clear();
    if(!check(DtapiHwFuncScan(512,count,hw),"Enumerate devices"))return false;
    for(int i=0;i<count && i<512;i++){
        auto &d=hw[i];
        if((d.m_Flags&DTAPI_CAP_ASI)==0 || (d.m_Flags&DTAPI_CAP_INPUT)==0 || d.m_Port<1)continue;
        if(d.m_DvcDesc.m_Category!=DTAPI_CAT_PCI && d.m_DvcDesc.m_Category!=DTAPI_CAT_USB)continue;
        Port p={d.m_DvcDesc.m_Serial,d.m_DvcDesc.m_TypeNumber,d.m_Port,d.m_DvcDesc.m_Category};
        bool duplicate=false;for(const auto &q:ports)if(p.serial==q.serial && p.port==q.port)duplicate=true;
        if(!duplicate)ports.push_back(p);
    }
    return !ports.empty();
}
static void detach(){ready=false;if(input.IsAttached()){input.SetRxControl(DTAPI_RXCTRL_IDLE);input.Detach(DTAPI_INSTANT_DETACH);}if(device.IsAttached())device.Detach();}
static void reap(){if(thread&&WaitForSingleObject(thread,0)==WAIT_OBJECT_0){CloseHandle(thread);thread=NULL;}}
static BOOL attach(){
    reap();detach();
    if(!selected.serial && !selected.port)return FALSE;
    if(!check(device.AttachToSerial(selected.serial),"Attach device"))return FALSE;
    int direction=-1,standard=-1;
    // Select only the requested physical port; never touch another port.
    DtIoConfig cfg[2];int count=0;
    if(device.GetIoConfig(selected.port,DTAPI_IOCONFIG_IODIR,direction)==DTAPI_OK && direction!=DTAPI_IOCONFIG_INPUT)
        cfg[count++]=DtIoConfig(selected.port,DTAPI_IOCONFIG_IODIR,DTAPI_IOCONFIG_INPUT);
    if(device.GetIoConfig(selected.port,DTAPI_IOCONFIG_IOSTD,standard)==DTAPI_OK && standard!=DTAPI_IOCONFIG_ASI)
        cfg[count++]=DtIoConfig(selected.port,DTAPI_IOCONFIG_IOSTD,DTAPI_IOCONFIG_ASI);
    if(count && !check(device.SetIoConfig(cfg,count),"Configure selected port for ASI input")){detach();return FALSE;}
    if(!check(input.AttachToPort(&device,selected.port),"Attach ASI input") ||
       !check(input.SetRxControl(DTAPI_RXCTRL_IDLE),"Stop receiver") ||
       !check(input.SetRxMode(DTAPI_RXMODE_ST188),"Select 188-byte output") ||
       !check(input.ClearFifo(),"Clear receiver FIFO")){detach();return FALSE;}
    ready=true;return TRUE;
}
static INT_PTR CALLBACK dialog(HWND hwnd,UINT msg,WPARAM wp,LPARAM){
    if(msg==WM_INITDIALOG){
        HWND combo=GetDlgItem(hwnd,1001);int sel=0;
        for(size_t i=0;i<ports.size();i++){
            char label[128];auto &p=ports[i];
            _snprintf_s(label,sizeof(label),_TRUNCATE,"%s-%d / serial %lld / port %d",p.category==DTAPI_CAT_USB?"DTU":"DTA",p.type,(long long)p.serial,p.port);
            SendMessageA(combo,CB_ADDSTRING,0,(LPARAM)label);
            if(p.serial==selected.serial && p.port==selected.port)sel=(int)i;
        }
        SendMessage(combo,CB_SETCURSEL,sel,0);return TRUE;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==IDOK){
        LRESULT idx=SendDlgItemMessage(hwnd,1001,CB_GETCURSEL,0,0);
        if(idx>=0 && (size_t)idx<ports.size()){selected=ports[idx];ss->nSourceIndex=(int)idx;EndDialog(hwnd,IDOK);}return TRUE;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==IDCANCEL){EndDialog(hwnd,IDCANCEL);return TRUE;}return FALSE;
}
static DWORD WINAPI receiver(LPVOID){
    BYTE buffer[188*697];DWORD last=0;
    if(!check(input.SetRxControl(DTAPI_RXCTRL_RCV),"Start ASI reception")){packets->finish();return 0;}
    while(!ss->fTerminateReadThread){
        int load=0;DTAPI_RESULT r=input.GetFifoLoad(load);
        if(r!=DTAPI_OK){failure("Read FIFO load",r);Sleep(100);continue;}
        int bytes=std::min(load/188*188,(int)sizeof(buffer));
        if(bytes>0){r=input.Read((char*)buffer,bytes,100);if(r==DTAPI_OK)packets->push(buffer,bytes);else {packets->loss();Sleep(5);}}
        else Sleep(5);
        if(GetTickCount()-last>=250){
            int flags=0,latched=0,size=0,inversions=0,clock=0,lock=0,rate=0,inverted=0;
            if(input.GetFlags(flags,latched)==DTAPI_OK && (latched&DTAPI_RX_FIFO_OVF)){InterlockedIncrement(&fifoOverruns);input.ClearFlags(DTAPI_RX_FIFO_OVF);}
            if(input.GetStatus(size,inversions,clock,lock,rate,inverted)==DTAPI_OK)InterlockedExchange(&signalLocked,lock?1:0);
            last=GetTickCount();
        }
    }
    input.SetRxControl(DTAPI_RXCTRL_IDLE);packets->finish();return 0;
}
extern "C" {
BOOL WINAPI DllMain(HINSTANCE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)module=h;return TRUE;}
BOOL TSReader_Init(PSOURCESTRUCT p){ss=p;packets.reset(new PacketInput(p));return TRUE;}
BOOL TSReader_Stop(){if(thread){ss->fTerminateReadThread=TRUE;WaitForSingleObject(thread,INFINITE);CloseHandle(thread);thread=NULL;}else if(ss)ss->fReadThreadTerminated=TRUE;return TRUE;}
BOOL TSReader_DeInit(){TSReader_Stop();detach();packets.reset();ss=NULL;return TRUE;}
BOOL TSReader_TuneDialog(HWND parent){
    if(!enumerate()){MessageBoxA(parent,"No DekTec ASI-capable input found. Check the device driver and DTAPI version.","DekTec ASI",MB_ICONWARNING);return FALSE;}
    if(!selected.port){int i=ss->nSourceIndex;if(i<0 || (size_t)i>=ports.size())i=0;selected=ports[i];}
    return DialogBoxParamA(module,MAKEINTRESOURCEA(101),parent,dialog,0)==IDOK;
}
BOOL TSReader_Tune(){
    if(!selected.port){if(!enumerate())return FALSE;int i=ss->nSourceIndex;if(i<0 || (size_t)i>=ports.size())return FALSE;selected=ports[i];}
    if(attach())return TRUE;
    if(!ss->fQuietMode)MessageBoxA(ss->hWndTSReader,lastError,"DekTec ASI",MB_ICONWARNING);return FALSE;
}
BOOL TSReader_Start(){reap();if(!ready||thread){ss->fReadThreadTerminated=TRUE;return FALSE;}
    ss->fTerminateReadThread=FALSE;ss->fReadThreadTerminated=FALSE;packets->reset();fifoOverruns=signalLocked=0;
    thread=CreateThread(NULL,0,receiver,NULL,0,NULL);if(!thread){packets->finish();return FALSE;}ss->hReadDataThread=thread;return TRUE;}
BOOL TSReader_GetDescription(char* d,char* c,BOOL* stop,int* n,DWORD* caps){if(d)lstrcpyA(d,"DekTec ASI (modern DTAPI)");if(c)lstrcpyA(c,"[device/port index]");if(stop)*stop=FALSE;if(n)*n=8192;if(caps)*caps=0;return TRUE;}
BOOL TSReader_ParseCommandLine(PSOURCESTRUCT p,char* c,BOOL){if(!c||!*c)return TRUE;int i=-1;if(sscanf_s(c,"%d",&i)!=1||i<0)return FALSE;p->nSourceIndex=i;selected={};return TRUE;}
BOOL TSReader_PIDManagement(BOOL,int,BOOL){return TRUE;} BOOL TSReader_IsPIDActive(int){return TRUE;} BOOL TSReader_SetChannel(int){return FALSE;}
BOOL TSReader_GetSignalString(char* s){wsprintfA(s,"ASI %s; FIFO overruns: %ld",signalLocked?"locked":"no lock",fifoOverruns);return TRUE;}
BOOL TSReader_GetTunerString(char* s){wsprintfA(s,"DekTec %d, port %d",selected.type,selected.port);return TRUE;}
BOOL TSReader_SendDiSEqC(BYTE*,int){return FALSE;} int TSReader_GetSyncLossCount(BOOL r){return packets?packets->losses(r!=FALSE):0;}
}
