#ifndef NOMINMAX
#define NOMINMAX
#endif
/* Native StreamReaderEx tuner source for TSReader, GPL-3.0; see LICENSE.
   All vendor calls (enumeration, tune, filter, stop) use one dedicated COM
   thread. The vendor owns its callback thread; it never calls the tuner API. */
#include "packet_input.h"
#include "streamreader_api.h"
#include "full_ts_framer.h"
#include <objbase.h>
#include <cstdio>
#include <string>
#include <vector>
#include <memory>
#include <new>
#include <algorithm>

static_assert(sizeof(void*)==4,"StreamReader requires the original x86 ABI");
static PSOURCESTRUCT ss;
static HINSTANCE module;
static std::unique_ptr<PacketInput> packets;
static sr::Api api;
struct Tuner {int id,kind;std::string name;};
static std::vector<Tuner> tuners;
struct Settings {
    unsigned freq=11500000,sr=27500,bw=8000,lo1=9750000,lo2=10600000,sw=11700000;
    int id=-1,kind=-1,pol=0,diseqc=0;
    std::string name;
};
static Settings settings;
static std::string error;
static bool attached=false,filterInstalled=false,running=false,poisoned=false;
static DWORD filterId=0;
static HANDLE worker=nullptr,requestEvent=nullptr,doneEvent=nullptr;
enum class Command {Enumerate,Tune,Start,Stop,Quit};
static Command command;
static bool result;
static SRWLOCK commandLock=SRWLOCK_INIT,callbackLock=SRWLOCK_INIT;
static volatile LONG accepting=0,locked=0,received=0,lastTsTick=0;
static FullTsFramer framer;
static BYTE batch[188*697];
static int batchUsed=0;

static LONG read_atomic(volatile LONG* p){return InterlockedCompareExchange(p,0,0);}
static bool host_terminate(){return ss && read_atomic(reinterpret_cast<volatile LONG*>(&ss->fTerminateReadThread))!=0;}
static bool satellite(int t){return t==sr::Dvbs || t==sr::Dvbs2;}
static bool terrestrial(int t){return t==sr::Dvbt || t==sr::Dvbt2;}
static bool cable(int t){return t==sr::Dvbc || t==sr::Dvbc2;}
static bool supported(int t){return satellite(t)||terrestrial(t)||cable(t);}
static const char* type_name(int t){
    switch(t){case sr::Dvbs:return "DVB-S";case sr::Dvbs2:return "DVB-S2/S2X";
    case sr::Dvbt:return "DVB-T";case sr::Dvbt2:return "DVB-T2";
    case sr::Dvbc:return "DVB-C";case sr::Dvbc2:return "DVB-C2";default:return "Unknown";}
}
static void set_error(const char* operation){
    error=operation;OutputDebugStringA(("TSReader StreamReader: "+error+"\n").c_str());
}
static void set_win_error(const char* operation,DWORD code){
    char msg[512];_snprintf_s(msg,sizeof(msg),_TRUNCATE,"%s (Windows error %lu).",operation,(unsigned long)code);
    set_error(msg);
}
template<class F> static bool required(F& f,const char* name){
    f=reinterpret_cast<F>(GetProcAddress(api.dll,name));
    if(f)return true;
    set_error((std::string("StreamReader.dll does not export ")+name+". Use API 3.3 x86.").c_str());
    return false;
}
static bool load_api(){
    if(poisoned){set_error("Previous StreamReader shutdown failed. Restart TSReader before retrying.");return false;}
    if(api.dll)return true;
    char path[MAX_PATH]={};DWORD n=GetModuleFileNameA(nullptr,path,MAX_PATH);
    if(!n||n>=MAX_PATH){set_error("Cannot determine the TSReader executable directory.");return false;}
    char* slash=strrchr(path,'\\');
    if(!slash){set_error("Cannot determine the TSReader executable directory.");return false;}
    slash[1]='\0';
    if(strcat_s(path,sizeof(path),"StreamReader.dll")){set_error("StreamReader.dll path too long.");return false;}
    // An explicit absolute path avoids accidentally loading an unrelated DLL
    // from the current directory or a previous CLI installation.
    api.dll=LoadLibraryExA(path,nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!api.dll){
        DWORD code=GetLastError();
        set_win_error("Cannot load 32-bit StreamReader.dll next to TSReaderPro.exe. Copy the native DLL there; check its dependencies",code);
        return false;
    }
    if(!required(api.check,"CheckForDVBExEx")||!required(api.start,"StartDVBEx")||
       !required(api.stop,"StopDVB")||!required(api.type,"GetTunerType")||
       !required(api.satellite,"SetChannelExEx")||!required(api.terrestrial,"SetChannel2ExEx")||
       !required(api.pol,"SetPol")||!required(api.diseqc,"SendDiSEqC")||!required(api.filter,"SetFilter")||
       !required(api.del,"DelFilter")){
        FreeLibrary(api.dll);api=sr::Api{};return false;
    }
    api.signal=reinterpret_cast<sr::SignalFn>(GetProcAddress(api.dll,"GetSignalExEx"));
    return true;
}
static void __stdcall enum_callback(int id,const char* name,int kind){
    if(id<0||!supported(kind)||tuners.size()>=512)return;
    try {
        for(const auto& t:tuners)if(t.id==id && t.kind==kind)return;
        tuners.push_back({id,kind,name?name:"Unnamed tuner"});
    } catch(...) { /* exceptions must never cross the vendor callback ABI */ }
}
static bool enumerate(){
    tuners.clear();
    if(!load_api())return false;
    if(!api.check(&enum_callback)){
        set_error("CheckForDVBExEx failed. Check the TBS/BDA driver and close other tuner applications.");return false;
    }
    if(tuners.empty()){
        set_error("No supported DVB-S/S2, DVB-T/T2 or DVB-C/C2 tuners were reported. Check driver delivery mode.");return false;
    }
    return true;
}
static bool valid(const Settings& s){
    if(s.id<0||!supported(s.kind))return false;
    if(satellite(s.kind)){
        if(s.freq<3000000||s.freq>13000000||s.sr<100||s.sr>100000||
           s.lo1<100000||s.lo2<100000||s.lo1>13000000||s.lo2>13000000||
           s.sw>13000000||s.pol<0||s.pol>1||s.diseqc<0||s.diseqc>4)return false;
        unsigned lo=s.freq>=s.sw?s.lo2:s.lo1;unsigned iff=s.freq>lo?s.freq-lo:lo-s.freq;
        return iff>=50000&&iff<=3000000;
    }
    return s.freq>=30000&&s.freq<=1200000&&s.bw>=1000&&s.bw<=10000&&
           (s.kind!=sr::Dvbc||(s.sr>=1000&&s.sr<=12000));
}
static void flush_batch(){
    if(batchUsed){
        if(packets->push(batch,batchUsed)){
            InterlockedExchange(&received,1);
            InterlockedExchange(&lastTsTick,(LONG)GetTickCount());
        }
        batchUsed=0;
    }
}
static void __stdcall ts_callback(PBYTE data,size_t len){
    if(!data||!len||!read_atomic(&accepting))return;
    AcquireSRWLockExclusive(&callbackLock);
    if(read_atomic(&accepting) && packets){
        framer.feed(data,len,[](const unsigned char* packet){
            memcpy(batch+batchUsed,packet,188);batchUsed+=188;
            // Small buffers give PAT/PMT quickly; still batch callback traffic.
            if(batchUsed>=188*128)flush_batch();
        },[]{packets->loss();});
    }
    ReleaseSRWLockExclusive(&callbackLock);
}
static void finish_read(){
    if(packets)packets->finish();
    else if(ss)ss->fReadThreadTerminated=TRUE;
}
static bool stop_native(){
    const bool wasRunning=running;
    InterlockedExchange(&accepting,0);
    // Never hold callbackLock during DelFilter/StopDVB: the API might wait
    // for an in-flight callback to finish.
    bool deleted=true,stopped=true;
    if(filterInstalled){deleted=api.del(filterId)!=FALSE;filterInstalled=false;}
    if(attached){stopped=api.stop()!=FALSE;attached=false;}
    AcquireSRWLockExclusive(&callbackLock);
    batchUsed=0;framer.reset();
    ReleaseSRWLockExclusive(&callbackLock);
    running=false;InterlockedExchange(&locked,0);InterlockedExchange(&received,0);
    if(wasRunning)finish_read();
    if(!stopped){
        // A failed driver shutdown may leave a vendor callback alive. Keep
        // both modules mapped and reject new tunes until process restart.
        HMODULE pinned;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCSTR>(&ts_callback),&pinned);
        if(api.dll)GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCSTR>(api.dll),&pinned);
        poisoned=true;
        set_error("StopDVB failed. Restart TSReader before reusing this tuner.");return false;
    }
    if(!deleted)OutputDebugStringA("TSReader StreamReader: DelFilter failed; StopDVB succeeded.\n");
    return true;
}
static bool tune_native(){
    if(!stop_native()||!valid(settings)){
        if(!poisoned)set_error("Select a valid tuner and tuning parameters.");
        return false;
    }
    // A fresh device scan and StartDVBEx happen on the SAME owner thread.
    // Reject a changed index instead of accidentally tuning another card.
    if(!enumerate())return false;
    auto match=std::find_if(tuners.begin(),tuners.end(),[](const Tuner& t){
        return t.id==settings.id && t.kind==settings.kind && t.name==settings.name;
    });
    if(match==tuners.end()){set_error("The tuner list changed. Select the device again.");return false;}
    if(!api.start(settings.id)){
        char msg[256];_snprintf_s(msg,sizeof(msg),_TRUNCATE,
          "StartDVBEx(%d) failed. Close CrazyScan, VMA Radio Lab and other apps using this tuner; check the selected BDA device.",settings.id);
        set_error(msg);return false;
    }
    attached=true;
    int actual=sr::Auto;
    if(!api.type(&actual)){set_error("GetTunerType failed after opening the device.");stop_native();return false;}
    if(actual==sr::Auto)actual=settings.kind;
    if(!(actual==settings.kind||(satellite(actual)&&satellite(settings.kind))||
         (terrestrial(actual)&&terrestrial(settings.kind))||(cable(actual)&&cable(settings.kind)))){
        set_error("The delivery mode changed after opening the tuner. Select it again.");stop_native();return false;
    }
    BOOL ok=FALSE;
    if(satellite(actual)){
        if(settings.diseqc){
            // Power/polarization before sending the switch command.
            if(!api.pol((DWORD)settings.pol)){
                set_error("SetPol failed for the satellite tuner.");stop_native();return false;
            }
            // Committed DiSEqC switch data, including polarization and band.
            BYTE bits=(BYTE)(0xf0|((settings.diseqc-1)<<2)|(settings.pol==0?2:0)|(settings.freq>=settings.sw?1:0));
            if(!api.diseqc(2,bits)){
                set_error("SendDiSEqC failed for the selected satellite tuner.");stop_native();return false;
            }
            Sleep(100);
        }
        // Native API symbol rate is symbols/s (UI displays kSym/s).
        ok=api.satellite(settings.freq,settings.sr*1000u,(DWORD)settings.pol,sr::AutoParam,
            settings.lo1,settings.lo2,settings.sw,sr::AutoParam,sr::AutoParam,sr::AutoParam,sr::AutoParam);
    }else{
        // DVB-T and T2 use automatic standard selection on hybrid tuners.
        // Cable needs the selected delivery standard and symbol rate.
        DWORD stdType=terrestrial(actual)?(DWORD)sr::Auto:(DWORD)settings.kind;
        DWORD symbolRate=settings.kind==sr::Dvbc?settings.sr*1000u:0;
        ok=api.terrestrial(settings.freq,settings.bw,symbolRate,stdType,0);
    }
    if(!ok){set_error("The tuner did not lock. Check the frequency, symbol rate/bandwidth, LNB and signal.");stop_native();return false;}
    InterlockedExchange(&locked,1);return true;
}
static bool start_native(){
    if(!attached || running || poisoned){set_error("The StreamReader tuner is not ready.");finish_read();return false;}
    AcquireSRWLockExclusive(&callbackLock);
    packets->reset();framer.reset();batchUsed=0;
    InterlockedExchange(&received,0);InterlockedExchange(&lastTsTick,0);
    InterlockedExchange(&accepting,1);
    ReleaseSRWLockExclusive(&callbackLock);
    // MPID=8192, stdcall callback, documented block mode.
    // Register the filter only once TSReader has started its parser.
    DWORD id=0;
    if(!api.filter(sr::WholeTS,reinterpret_cast<PVOID>(&ts_callback),sr::StdcallCallback,sr::BlockMode,&id)){
        set_error("SetFilter(8192) failed: cannot register a full transport-stream callback.");
        stop_native();finish_read();return false;
    }
    filterId=id;filterInstalled=true;running=true;
    return true;
}
static DWORD WINAPI owner_thread(LPVOID){
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(hr)){
        set_win_error("Cannot initialize COM for the tuner thread",(DWORD)hr);return 1;
    }
    DWORD lastPoll=GetTickCount();bool quit=false;
    while(!quit){
        DWORD wait=MsgWaitForMultipleObjects(1,&requestEvent,FALSE,20,QS_ALLINPUT);
        if(wait==WAIT_OBJECT_0){
            switch(command){
            case Command::Enumerate: result=stop_native()&&enumerate();break;
            case Command::Tune: result=tune_native();break;
            case Command::Start: result=start_native();break;
            case Command::Stop: result=stop_native();break;
            case Command::Quit: result=stop_native();quit=true;break;
            }
            SetEvent(doneEvent);
        }else if(wait==WAIT_OBJECT_0+1){
            MSG msg;while(PeekMessageA(&msg,nullptr,0,0,PM_REMOVE)){
                if(msg.message!=WM_QUIT){TranslateMessage(&msg);DispatchMessageA(&msg);}
            }
        }else if(wait==WAIT_FAILED){set_win_error("StreamReader owner thread wait failed",GetLastError());break;}
        if(running && host_terminate()){stop_native();continue;}
        if(running){
            AcquireSRWLockExclusive(&callbackLock);flush_batch();ReleaseSRWLockExclusive(&callbackLock);
            DWORD now=GetTickCount();
            if(api.signal && now-lastPoll>=1000){
                BOOL present=FALSE,lock=FALSE;INT rf=0;FLOAT snr=0,ber=0;
                if(api.signal(&present,&lock,&rf,&snr,&ber))InterlockedExchange(&locked,lock?1:0);
                lastPoll=now;
            }
        }
    }
    stop_native();
    if(api.dll && !poisoned){FreeLibrary(api.dll);api=sr::Api{};}
    CoUninitialize();return 0;
}
static bool ensure_worker(){
    if(worker)return true;
    if(poisoned){set_error("Restart TSReader after the failed tuner shutdown.");return false;}
    requestEvent=CreateEventA(nullptr,FALSE,FALSE,nullptr);
    doneEvent=CreateEventA(nullptr,FALSE,FALSE,nullptr);
    if(requestEvent&&doneEvent)worker=CreateThread(nullptr,0,owner_thread,nullptr,0,nullptr);
    if(!worker){
        DWORD code=GetLastError();if(requestEvent)CloseHandle(requestEvent);if(doneEvent)CloseHandle(doneEvent);
        requestEvent=doneEvent=nullptr;set_win_error("Cannot create StreamReader owner thread",code);return false;
    }
    return true;
}
static bool invoke(Command c){
    AcquireSRWLockExclusive(&commandLock);
    bool ok=false;
    if(ensure_worker()){
        command=c;ResetEvent(doneEvent);SetEvent(requestEvent);
        HANDLE handles[]={doneEvent,worker};
        DWORD wait=WaitForMultipleObjects(2,handles,FALSE,INFINITE);
        if(wait==WAIT_OBJECT_0)ok=result;
        else if(error.empty())set_error("StreamReader owner thread terminated unexpectedly.");
    }
    ReleaseSRWLockExclusive(&commandLock);return ok;
}
static void destroy_worker(){
    if(!worker)return;
    invoke(Command::Quit);
    WaitForSingleObject(worker,INFINITE);
    CloseHandle(worker);CloseHandle(requestEvent);CloseHandle(doneEvent);
    worker=requestEvent=doneEvent=nullptr;
}
static void set_controls(HWND h){
    int i=(int)SendDlgItemMessageA(h,1012,CB_GETCURSEL,0,0);
    int kind=(i>=0&&(size_t)i<tuners.size())?tuners[i].kind:settings.kind;
    bool sat=satellite(kind);for(int id=1016;id<=1020;id++)EnableWindow(GetDlgItem(h,id),sat);
    EnableWindow(GetDlgItem(h,1014),sat||kind==sr::Dvbc);
    EnableWindow(GetDlgItem(h,1015),!sat);
}
static bool refresh_list(HWND h,bool show){
    SendDlgItemMessageA(h,1012,CB_RESETCONTENT,0,0);
    EnableWindow(GetDlgItem(h,IDOK),FALSE);
    if(!invoke(Command::Enumerate)){
        if(show)MessageBoxA(h,error.c_str(),"StreamReader",MB_ICONWARNING);
        set_controls(h);return false;
    }
    int selected=0;
    for(size_t i=0;i<tuners.size();i++){
        const Tuner& t=tuners[i];
        std::string label=std::to_string(t.id)+" - "+t.name+" ("+type_name(t.kind)+")";
        SendDlgItemMessageA(h,1012,CB_ADDSTRING,0,(LPARAM)label.c_str());
        if(t.id==settings.id && t.kind==settings.kind && t.name==settings.name)selected=(int)i;
    }
    SendDlgItemMessageA(h,1012,CB_SETCURSEL,selected,0);
    EnableWindow(GetDlgItem(h,IDOK),TRUE);
    SendMessageA(h,WM_COMMAND,MAKEWPARAM(1012,CBN_SELCHANGE),0);return true;
}
static INT_PTR CALLBACK dialog(HWND h,UINT msg,WPARAM wp,LPARAM){
    if(msg==WM_INITDIALOG){
        SetDlgItemInt(h,1013,settings.freq,FALSE);SetDlgItemInt(h,1014,settings.sr,FALSE);SetDlgItemInt(h,1015,settings.bw,FALSE);
        SetDlgItemInt(h,1018,settings.lo1,FALSE);SetDlgItemInt(h,1019,settings.lo2,FALSE);SetDlgItemInt(h,1020,settings.sw,FALSE);
        SendDlgItemMessageA(h,1016,CB_ADDSTRING,0,(LPARAM)"H / 18 V");SendDlgItemMessageA(h,1016,CB_ADDSTRING,0,(LPARAM)"V / 13 V");
        SendDlgItemMessageA(h,1016,CB_SETCURSEL,settings.pol,0);
        const char* ports[]={"None","1 / AA","2 / AB","3 / BA","4 / BB"};for(auto p:ports)SendDlgItemMessageA(h,1017,CB_ADDSTRING,0,(LPARAM)p);
        SendDlgItemMessageA(h,1017,CB_SETCURSEL,settings.diseqc,0);
        refresh_list(h,true);return TRUE;
    }
    if(msg==WM_COMMAND){
        if(LOWORD(wp)==1011){refresh_list(h,true);return TRUE;}
        if(LOWORD(wp)==1012&&HIWORD(wp)==CBN_SELCHANGE){
            int i=(int)SendDlgItemMessageA(h,1012,CB_GETCURSEL,0,0);
            if(i>=0&&(size_t)i<tuners.size()){
                unsigned f=GetDlgItemInt(h,1013,nullptr,FALSE);
                if(!satellite(tuners[i].kind)&&f>1200000){SetDlgItemInt(h,1013,650000,FALSE);SetDlgItemInt(h,1014,6900,FALSE);}
                if(satellite(tuners[i].kind)&&f<3000000){SetDlgItemInt(h,1013,11500000,FALSE);SetDlgItemInt(h,1014,27500,FALSE);}
            }
            set_controls(h);return TRUE;
        }
        if(LOWORD(wp)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
        if(LOWORD(wp)==IDOK){
            int i=(int)SendDlgItemMessageA(h,1012,CB_GETCURSEL,0,0);
            if(i<0||(size_t)i>=tuners.size()){MessageBoxA(h,"Select a tuner first.","StreamReader",MB_ICONWARNING);return TRUE;}
            Settings s=settings;s.id=tuners[i].id;s.kind=tuners[i].kind;s.name=tuners[i].name;
            s.freq=GetDlgItemInt(h,1013,nullptr,FALSE);s.sr=GetDlgItemInt(h,1014,nullptr,FALSE);s.bw=GetDlgItemInt(h,1015,nullptr,FALSE);
            s.lo1=GetDlgItemInt(h,1018,nullptr,FALSE);s.lo2=GetDlgItemInt(h,1019,nullptr,FALSE);s.sw=GetDlgItemInt(h,1020,nullptr,FALSE);
            s.pol=(int)SendDlgItemMessageA(h,1016,CB_GETCURSEL,0,0);s.diseqc=(int)SendDlgItemMessageA(h,1017,CB_GETCURSEL,0,0);
            if(!valid(s)){MessageBoxA(h,"Check frequency, symbol rate, bandwidth and LNB parameters (all frequencies in kHz).","StreamReader",MB_ICONWARNING);return TRUE;}
            settings=s;ss->nSourceIndex=s.id;ss->nFrequency=satellite(s.kind)?s.freq/1000:s.freq;
            ss->nSymbolRate=s.sr;ss->nPolarity=s.pol==0?1:0;ss->nLNBFrequency=(s.freq>=s.sw?s.lo2:s.lo1)/1000;
            ss->nDiSEqCInput=s.diseqc;ss->n22KHz=s.freq>=s.sw;ss->nBandwidth=(s.bw>=6000&&s.bw<=8000)?(int)(s.bw/1000-6):2;
            EndDialog(h,IDOK);return TRUE;
        }
    }return FALSE;
}
extern "C" {
BOOL WINAPI DllMain(HINSTANCE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)module=h;return TRUE;}
BOOL TSReader_Init(PSOURCESTRUCT p){
    ss=p;packets.reset(new(std::nothrow) PacketInput(p));return p&&packets?TRUE:FALSE;
}
BOOL TSReader_Stop(){
    if(ss){InterlockedExchange(reinterpret_cast<volatile LONG*>(&ss->fTerminateReadThread),TRUE);}
    bool ok=!worker||invoke(Command::Stop);
    if(ss){ss->hReadDataThread=nullptr;ss->fReadThreadTerminated=TRUE;}
    return ok?TRUE:FALSE;
}
BOOL TSReader_DeInit(){
    TSReader_Stop();destroy_worker();
    AcquireSRWLockExclusive(&callbackLock);packets.reset();ss=nullptr;ReleaseSRWLockExclusive(&callbackLock);
    return TRUE;
}
BOOL TSReader_TuneDialog(HWND h){
    BOOL ok=DialogBoxParamA(module,MAKEINTRESOURCEA(102),h,dialog,0)==IDOK;
    // TSReader may unload this source immediately when the user cancels.
    if(!ok)destroy_worker();
    return ok;
}
BOOL TSReader_Tune(){
    if(invoke(Command::Tune))return TRUE;
    destroy_worker();
    if(ss&&!ss->fQuietMode)MessageBoxA(ss->hWndTSReader,error.c_str(),"StreamReader",MB_ICONWARNING);
    return FALSE;
}
BOOL TSReader_Start(){
    if(!ss||!packets)return FALSE;
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&ss->fTerminateReadThread),FALSE);
    ss->fReadThreadTerminated=FALSE;
    if(!invoke(Command::Start)){
        destroy_worker();
        finish_read();
        if(!ss->fQuietMode)MessageBoxA(ss->hWndTSReader,error.c_str(),"StreamReader",MB_ICONWARNING);
        return FALSE;
    }
    ss->hReadDataThread=worker;return TRUE;
}
BOOL TSReader_GetDescription(char* d,char* c,BOOL* stop,int* n,DWORD* caps){
    if(d)lstrcpyA(d,"TBS / StreamReader (native DLL; DVB-S/S2/T/T2/C/C2)");
    if(c)lstrcpyA(c,"Use tune dialog");
    if(stop)*stop=FALSE;
    if(n)*n=8192;
    if(caps)*caps=0;
    return TRUE;
}
BOOL TSReader_ParseCommandLine(PSOURCESTRUCT,char* c,BOOL){return !c||!*c;}
BOOL TSReader_PIDManagement(BOOL,int,BOOL){return TRUE;}
BOOL TSReader_IsPIDActive(int){return TRUE;}
BOOL TSReader_SetChannel(int){return FALSE;}
BOOL TSReader_GetSignalString(char* s){
    bool recent=read_atomic(&received) && (DWORD)(GetTickCount()-(DWORD)read_atomic(&lastTsTick))<2000;
    lstrcpyA(s,!read_atomic(&locked)?"Not locked":recent?"Locked; TS received":"Locked; waiting for TS");return TRUE;
}
BOOL TSReader_GetTunerString(char* s){wsprintfA(s,"StreamReader tuner %d / %u kHz",settings.id,settings.freq);return TRUE;}
BOOL TSReader_SendDiSEqC(BYTE*,int){return FALSE;}
int TSReader_GetSyncLossCount(BOOL r){return packets?packets->losses(r!=FALSE):0;}
}
