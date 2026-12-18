#include <windows.h>
#include <commctrl.h>
#include <time.h>
#include "TSReader.h"
#include "softcsa.h"
#include "MDInterface.h"
#include "resource.h"
#include <stddef.h>
#include <stdlib.h>
#include "Extensions/MDAPI/mdapi_router.h"

#include "Md\MultiDec\Globals.h"

extern PVARIABLES v;

void IPDVBModeOn(HWND hDlg);
void IPDVBModeOff(HWND hDlg);

Extern_IPData ipdata[MD_MAX_PLUGINS];
Extern_Descriptor_Decode DescriptorDecode[MD_MAX_PLUGINS];

CRITICAL_SECTION csDecrypt;
BYTE * pKeys;
static BYTE bZeroKeys[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
BYTE bCurrentKeys[16];
csakey csaCurrent;

#define MD_MENU_FIRST 52000
#define MD_MENU_COUNT 8000

 struct TProgrammNummer {
	 int RealNummer;
	 int VirtNummer;
 };
 
 struct TTPCatio {
	 int TPCatAnzahl;
	 struct TTPCat TPCat[32];
 };
 
 struct TOSD_DRAW {
	 unsigned short x;
	 unsigned short y;
	 unsigned short Sizex;
	 unsigned short Sizey;
	 unsigned short Color;
 };
 
 struct TOSD_SETFONT {
	 unsigned short Typ;
	 unsigned short Fg_Color;
	 unsigned short Bg_Color;
 };
 
 struct TOSD_SETEXT {
	 unsigned short x;
	 unsigned short y;
	 char szTemp[128];
 };
 
 struct TSTART_FILTER {
	 unsigned short DLL_ID;
	 unsigned short Filter_ID;
	 unsigned short Pid;
	 unsigned char Name[32];
	 unsigned int Irq_Call_Adresse;
	 int Running_ID;
 };
 
 struct TDVB_COMMAND{
	 unsigned short Cmd_laenge;
	 unsigned short Cmd_Buffer[32];
 };

/* The Win32 TSTART_FILTER layout is shared with the plugins. */
typedef char md_filter_size_check[sizeof(struct TSTART_FILTER)==48?1:-1];
typedef char md_filter_callback_check[offsetof(struct TSTART_FILTER,Irq_Call_Adresse)==40?1:-1];
typedef char md_filter_handle_check[offsetof(struct TSTART_FILTER,Running_ID)==44?1:-1];

struct TProgrammNummer TPNr;
struct TTransponder TPtp;
struct TProgramm TPtg;
struct TTPCatio TPc;
struct TOSD_DRAW osd_draw;
struct TOSD_SETFONT osd_font;
struct TOSD_SETEXT osd_text;
struct TDVB_COMMAND dvb_com;

static MD_ROUTE_TABLE routes;
static SRWLOCK routeLock=SRWLOCK_INIT;
static BOOL pluginStarted[MD_MAX_PLUGINS];
static BOOL pluginClosing[MD_MAX_PLUGINS];
static BOOL decryptInitialized;
static HWND pluginDialogs[MD_MAX_DIALOGS];
static HMENU pluginMenu;
static struct { int owner; UINT original; } menuRoutes[MD_MENU_COUNT];
static unsigned menuCount;

/* Snapshots are used only by the single TS parser thread. Never hold a
   host lock across plugin code: a callback can send a synchronous message
   to the UI (including STOP_FILTER). Modules remain loaded until parsing
   has stopped, so an already-dispatched callback may finish safely. */
static BOOL route_current(const MD_ROUTE *r)
{
    BOOL active;
    AcquireSRWLockShared(&routeLock);
    active=md_route_current(&routes,r);
    ReleaseSRWLockShared(&routeLock);
    return active;
}
static int route_active_adapter(const MD_ROUTE *r,void *unused)
{
    (void)unused;
    return route_current(r);
}
static void report_bad_output(const MD_ROUTE *r,int size,void *unused)
{
    static unsigned reports;
    char message[160];
    (void)unused;
    if(reports++<10){
        _snprintf_s(message,sizeof message,_TRUNCATE,
            "MDAPI rejected invalid whole-TS output (plugin %u, filter %u, size %d)",
            r->owner,r->id,size);
        OutputDebugStringA(message);OutputDebugStringA("\n");
    }
}
static int snapshot_routes(MD_ROUTE *out)
{
    int n;
    AcquireSRWLockShared(&routeLock);
    n=md_route_snapshot(&routes,out);
    ReleaseSRWLockShared(&routeLock);
    return n;
}
static int compare_route_order(const void *a,const void *b)
{
    const MD_ROUTE *x=(const MD_ROUTE*)a,*y=(const MD_ROUTE*)b;
    /* Stable plugin load order for replacement chains; then subscription order. */
    if(x->owner!=y->owner)return x->owner<y->owner?-1:1;
    return x->handle<y->handle?-1:x->handle>y->handle;
}

void Write_Log(const char * szMessage)
{
	char szNewMessage[1024];
	_snprintf_s(szNewMessage,sizeof szNewMessage,_TRUNCATE,"TSReader: %s\n",szMessage);
	OutputDebugString(szNewMessage);
}

static void remove_owner_routes(int owner)
{
    int i;
    AcquireSRWLockExclusive(&routeLock);
    for(i=0;i<MD_FILTER_CAPACITY;i++)
        if(routes.entries[i].handle && routes.entries[i].owner==owner)
            memset(&routes.entries[i],0,sizeof routes.entries[i]);
    ReleaseSRWLockExclusive(&routeLock);
}

void MD__Shutdown(void)
{
    AcquireSRWLockExclusive(&routeLock);
    memset(&routes,0,sizeof routes);
    ReleaseSRWLockExclusive(&routeLock);
    memset(pluginDialogs,0,sizeof pluginDialogs);
    if(decryptInitialized){DeleteCriticalSection(&csDecrypt);decryptInitialized=FALSE;}
    menuCount=0;pluginMenu=NULL;External_Dll_Count=0;
}

void MD__Unload_External_Dll(int owner)
{
    int i;
    HMODULE dll;
    BOOL canUnload;
    if(owner<0||owner>=MD_MAX_PLUGINS||!Ext_Dll[owner].Externe_DLL)return;
    pluginClosing[owner]=TRUE;
    /* The caller has stopped the parser. On_Exit can still unregister. */
    canUnload=!pluginStarted[owner] || Ext_Dll[owner].Extern_Exit!=NULL;
    if(pluginStarted[owner] && Ext_Dll[owner].Extern_Exit)
        Ext_Dll[owner].Extern_Exit();
    else if(!canUnload && Ext_Dll[owner].Extern_Filter_Close){
        /* Historical modules without On_Exit are left mapped until process
           exit. Notify their remaining filters by the original filter ID. */
        for(i=0;i<MD_FILTER_CAPACITY;i++){
            int filterId=-1;
            AcquireSRWLockShared(&routeLock);
            if(routes.entries[i].handle && routes.entries[i].owner==owner)
                filterId=routes.entries[i].id;
            ReleaseSRWLockShared(&routeLock);
            if(filterId>=0)Ext_Dll[owner].Extern_Filter_Close(filterId);
        }
    }
    remove_owner_routes(owner);
    if(Ext_Dll[owner].Extern_Menu){
        if(pluginMenu){
            for(i=GetMenuItemCount(pluginMenu)-1;i>=0;i--)
                if(GetSubMenu(pluginMenu,i)==Ext_Dll[owner].Extern_Menu)
                    RemoveMenu(pluginMenu,i,MF_BYPOSITION);
        }
        DestroyMenu(Ext_Dll[owner].Extern_Menu);
    }
    for(i=0;i<(int)menuCount;i++)if(menuRoutes[i].owner==owner)menuRoutes[i].owner=-1;
    dll=Ext_Dll[owner].Externe_DLL;
    memset(&Ext_Dll[owner],0,sizeof Ext_Dll[owner]);
    ipdata[owner]=NULL;DescriptorDecode[owner]=NULL;
    pluginStarted[owner]=FALSE;
    if(canUnload)FreeLibrary(dll);
}

BOOL MD__Send_External_DLL_Menu_Cmd(unsigned int messageId)
{
    unsigned i;
    int owner;
    if(messageId<MD_MENU_FIRST || messageId>=MD_MENU_FIRST+menuCount)return FALSE;
    i=messageId-MD_MENU_FIRST;owner=menuRoutes[i].owner;
    if(owner>=0 && owner<MD_MAX_PLUGINS && pluginStarted[owner] &&
       !pluginClosing[owner] && Ext_Dll[owner].Extern_Menu_Cmd)
        Ext_Dll[owner].Extern_Menu_Cmd(menuRoutes[i].original);
    return TRUE; /* reserved IDs never become built-in host commands */
}

static BOOL route_menu(HMENU menu,int owner)
{
    int i,count=GetMenuItemCount(menu);
    for(i=0;i<count;i++){
        MENUITEMINFOA info;
        memset(&info,0,sizeof info);info.cbSize=sizeof info;
        info.fMask=MIIM_FTYPE|MIIM_SUBMENU|MIIM_ID;
        if(!GetMenuItemInfoA(menu,i,TRUE,&info))return FALSE;
        if(info.hSubMenu){if(!route_menu(info.hSubMenu,owner))return FALSE;continue;}
        if(info.fType&MFT_SEPARATOR)continue;
        if(menuCount>=MD_MENU_COUNT)return FALSE;
        menuRoutes[menuCount].owner=owner;
        menuRoutes[menuCount].original=info.wID;
        info.fMask=MIIM_ID;info.wID=MD_MENU_FIRST+menuCount;
        if(!SetMenuItemInfoA(menu,i,TRUE,&info))return FALSE;
        ++menuCount;
    }
    return TRUE;
}

static int compare_plugin_names(const void *a,const void *b)
{
    return _stricmp((const char*)a,(const char*)b);
}
int MD__Load_External_Dll(HINSTANCE hInstance)
{
    HANDLE find;
    WIN32_FIND_DATAA fd;
    char directory[MAX_PATH],pattern[MAX_PATH],path[MAX_PATH];
    char *slash;
    char (*files)[MAX_PATH]=NULL;
    size_t listed=0,allocated=0,k;
    DWORD length=GetModuleFileNameA(hInstance,directory,MAX_PATH);
    if(!length||length>=MAX_PATH)return 0;
    slash=strrchr(directory,'\\');if(!slash)return 0;*slash=0;
    if(_snprintf_s(pattern,sizeof pattern,_TRUNCATE,"%s\\MDPlugins\\*.dll",directory)<0)return 0;
    find=FindFirstFileA(pattern,&fd);
    if(find==INVALID_HANDLE_VALUE)return 0;
    External_Dll_Count=0;
    do{
        if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        if(listed==allocated){
            size_t newCapacity=allocated?allocated*2:32;
            void *grown;
            if(newCapacity>4096){Write_Log("MDAPI directory scan capacity reached");break;}
            grown=realloc(files,newCapacity*sizeof *files);
            if(!grown){Write_Log("MDAPI directory scan allocation failed");break;}
            files=grown;allocated=newCapacity;
        }
        lstrcpynA(files[listed++],fd.cFileName,MAX_PATH);
    }while(FindNextFileA(find,&fd));
    FindClose(find);
    if(listed>1)qsort(files,listed,sizeof *files,compare_plugin_names);
    for(k=0;k<listed && External_Dll_Count<MD_MAX_PLUGINS;k++){
        int i=External_Dll_Count;
        struct External_Stream_Dll *entry=&Ext_Dll[i];
        HMODULE dll;
        if(_snprintf_s(path,sizeof path,_TRUNCATE,"%s\\MDPlugins\\%s",directory,files[k])<0)continue;
        dll=LoadLibraryExA(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
        if(!dll)continue;
        memset(entry,0,sizeof *entry);
        entry->Extern_Init=(Extern_INIT_DLL)GetProcAddress(dll,"On_Start");
        if(!entry->Extern_Init){FreeLibrary(dll);continue;}
        entry->Externe_DLL=dll;
        lstrcpynA((char*)entry->Name,path,sizeof entry->Name);
        entry->Extern_Menu=LoadMenuA(dll,"EXTERN");
        entry->Extern_Exit=(Extern_EXIT_DLL)GetProcAddress(dll,"On_Exit");
        entry->Extern_Channel_Change=(Extern_Channel_Change_DLL)GetProcAddress(dll,"On_Channel_Change");
        entry->Extern_Hot_Key=(Extern_Hot_Key_DLL)GetProcAddress(dll,"On_Hot_Key");
        entry->Extern_OSD_Key=(Extern_OSD_Key_DLL)GetProcAddress(dll,"On_Osd_Key");
        entry->Extern_Menu_Cmd=(Extern_Menu_Cmd_DLL)GetProcAddress(dll,"On_Menu_Select");
        entry->Extern_Send_Dll_ID_Name=(Extern_Send_Dll_ID_Name_DLL)GetProcAddress(dll,"On_Send_Dll_ID_Name");
        entry->Extern_Filter_Close=(Extern_Filter_Close_DLL)GetProcAddress(dll,"On_Filter_Close");
        entry->Extern_RecPlay=(Extern_Extern_RecPlay_DLL)GetProcAddress(dll,"On_Rec_Play");
        entry->Extern_Src_Restart_Function=(Extern_Src_Restart)GetProcAddress(dll,"Src_Restart");
        ipdata[i]=(Extern_IPData)GetProcAddress(dll,"On_IP_Data_Receive");
        DescriptorDecode[i]=(Extern_Descriptor_Decode)GetProcAddress(dll,"On_Descriptor_Decode");
        pluginClosing[i]=FALSE;
        ++External_Dll_Count;
        OutputDebugStringA("TSReader MDAPI loaded: ");OutputDebugStringA(path);OutputDebugStringA("\n");
    }
    free(files);
    if(External_Dll_Count==MD_MAX_PLUGINS)Write_Log("MDAPI plugin capacity reached (64)");
    return External_Dll_Count;
}

void MD__StartPluginsRunning(HINSTANCE hInst,HWND hWnd)
{
    int i;
    int menuIndex=5;
#ifdef PRO
    menuIndex=6;
#endif
    pluginMenu=GetSubMenu(GetMenu(hWnd),menuIndex);
    {
        HMENU top=GetMenu(hWnd);
        for(i=0;i<GetMenuItemCount(top);i++){
            HMENU candidate=GetSubMenu(top,i);
            if(candidate && GetMenuState(candidate,ID_PLUGINS_SOMETHING,MF_BYCOMMAND)!=(UINT)-1){
                pluginMenu=candidate;break;
            }
        }
    }
    /* Initialize before any On_Start call; several plugins immediately
       register the stream and their modeless windows via SendMessage. */
    if(!decryptInitialized){InitializeCriticalSection(&csDecrypt);decryptInitialized=TRUE;}
    memset(MD_API_Version,0,32);
    lstrcpy(MD_API_Version,"MD-API Version 01.02 - 1.06 TSR");
    for(i=0;i<External_Dll_Count;i++){
        struct External_Stream_Dll *entry=&Ext_Dll[i];
        int keep=1;
        char name[1024]={0};
        unsigned oldMenuCount=menuCount;
        if(!entry->Extern_Init)continue;
        pluginStarted[i]=TRUE;
        /* Preserve the legacy 7-argument cdecl interface and TSR version tag.
           Old five-argument plugins ignore the extra arguments. */
        entry->Extern_Init(hInst,hWnd,TRUE,i,&entry->HotKey,MD_API_Version,&keep);
        /* KeepRunning has conflicting historical meanings; R4 ignored it.
           Preserve that behavior rather than unloading valid modern plugins. */
        if(entry->Extern_Menu && entry->Extern_Menu_Cmd && pluginMenu){
            if(entry->Extern_Send_Dll_ID_Name)entry->Extern_Send_Dll_ID_Name(name);
            else _snprintf_s(name,sizeof name,_TRUNCATE,"Plugin %d",i+1);
            name[sizeof name-1]=0;
            if(!route_menu(entry->Extern_Menu,i) ||
               !AppendMenuA(pluginMenu,MF_POPUP|MF_ENABLED,(UINT_PTR)entry->Extern_Menu,name)){
                menuCount=oldMenuCount;
                DestroyMenu(entry->Extern_Menu);entry->Extern_Menu=NULL;
                Write_Log("MDAPI could not attach plugin menu");
            }
        }
    }
    if(pluginMenu)DeleteMenu(pluginMenu,ID_PLUGINS_SOMETHING,MF_BYCOMMAND);
    DrawMenuBar(hWnd);
}

BOOL MD__StartFilter(LPARAM lParam)
{
    struct TSTART_FILTER *f=(struct TSTART_FILTER*)lParam;
    int handle;
    if(!f)return FALSE;
    f->Running_ID=0;
    if(f->DLL_ID>=MD_MAX_PLUGINS || !pluginStarted[f->DLL_ID] || pluginClosing[f->DLL_ID] ||
       !f->Irq_Call_Adresse)return FALSE;
#ifdef LITE
    if(md_whole_pid(f->Pid))return FALSE;
#endif
    AcquireSRWLockExclusive(&routeLock);
    handle=md_route_add(&routes,f->DLL_ID,MD_MAX_PLUGINS,f->Filter_ID,f->Pid,
                       (MD_STREAM_CALLBACK)(UINT_PTR)f->Irq_Call_Adresse);
    ReleaseSRWLockExclusive(&routeLock);
    f->Running_ID=handle;
    if(!handle){Write_Log("MDAPI filter registration rejected (invalid request or table full)");return FALSE;}
    {
        char log[160];
        _snprintf_s(log,sizeof log,_TRUNCATE,"MDAPI START_FILTER plugin=%u id=%u PID=0x%04x handle=%d",
                    f->DLL_ID,f->Filter_ID,f->Pid,handle);
        Write_Log(log);
    }
    return TRUE;
}

BOOL MD__StopFilter(LPARAM lParam)
{
    BOOL removed;
    if(lParam<=0)return FALSE;
    AcquireSRWLockExclusive(&routeLock);
    removed=md_route_remove(&routes,(int)lParam);
    ReleaseSRWLockExclusive(&routeLock);
    return removed;
}

void MD__SourceRestart(void)
{
    int i;
    for(i=0;i<MD_MAX_PLUGINS;i++)
        if(pluginStarted[i]&&!pluginClosing[i]&&Ext_Dll[i].Extern_Src_Restart_Function)
            Ext_Dll[i].Extern_Src_Restart_Function();
}
BOOL MD__TranslateDialogMessage(MSG *msg)
{
    int i;
    if(!msg)return FALSE;
    for(i=0;i<MD_MAX_DIALOGS;i++){
        HWND dlg=pluginDialogs[i];
        if(!dlg)continue;
        if(!IsWindow(dlg)){pluginDialogs[i]=NULL;continue;}
        if((msg->hwnd==dlg||IsChild(dlg,msg->hwnd))&&IsDialogMessage(dlg,msg))return TRUE;
    }
    return FALSE;
}

BOOL MD__ExternCommandDispatch(HWND hWnd, UINT message, UINT wParam, LONG lParam)
{
	 unsigned int Irq_Proc_Id = 0;
	 char szTemp[128];
	 	 	 
	 switch(wParam)
	 {
	 default:
		 wsprintf(szTemp, "MDAPI unknown - wParam 0x%08x lParam 0x%08x", wParam, lParam);
		 Write_Log(szTemp);
		 break;
	 case MDAPI_GET_PROGRAMM_NUMMER:
		 wsprintf(szTemp,"MDAPI_GET_PROGRAMM_NUMMER ");
		 Write_Log(szTemp);
		 TPNr.VirtNummer=Programm[0].Link_SID;
		 TPNr.RealNummer=Programm[0].Link_SID;
		 if ( lParam != 0 )
			 memcpy((struct TProgrammNummer *)lParam, &TPNr.RealNummer, 8);
		 return(TRUE);
	 case MDAPI_GET_VERSION:
		 wsprintf(szTemp,"MDAPI_GET_VERSION");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy((unsigned char *)lParam,&MD_API_Version[0],32);
		 return(TRUE);
	 case MDAPI_SET_PROGRAMM_NUMMER:
		 wsprintf(szTemp,"MDAPI_SET_PROGRAMM_NUMMER %d",lParam);
		 Write_Log(szTemp);
		 //wsprintf(ChannelString,"%d",lParam);
		 //SetTimer(hWnd,99,1000,NULL);
		 return(TRUE);
	 case MDAPI_GET_TRANSPONDER:
		 wsprintf(szTemp,"MDAPI_GET_TRANSPONDER");
		 Write_Log(szTemp);
		 memset(&TPtp,0x00,sizeof(struct TTransponder));
		 //TPtp.fec=Programm[CurrentProgramm].fec;
		 //TPtp.diseqc=Programm[CurrentProgramm].diseqc;
		 //TPtp.freq=Programm[CurrentProgramm].freq;
		 //TPtp.qam=Programm[CurrentProgramm].qam;
		 //TPtp.srate=Programm[CurrentProgramm].srate;
		 //TPtp.volt=Programm[CurrentProgramm].volt;
		 //TPtp.sync=dvb_front.sync;
		 //TPtp.ts_id=Programm[CurrentProgramm].tp_id;
		 if ( lParam != 0 )
			 memcpy((struct TTransponder *)lParam,&TPtp,sizeof(struct TTransponder));
		 return(TRUE);
	 case MDAPI_SET_TRANSPONDER:
		 wsprintf(szTemp,"MDAPI_SET_TRANSPONDER");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy(&TPtp,(struct TTransponder *)lParam,sizeof(struct TTransponder));
		 //Set_Transponder(&TPtp);
		 return(TRUE);
	 case MDAPI_SET_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_SET_PROGRAMM");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			memcpy(&Programm[0],(struct TProgramm *)lParam,sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_GET_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_GET_PROGRAMM");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy((struct TProgramm *)lParam,&Programm[0],sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_RESCAN_PROGRAMM:
		 if ( lParam == 0 ) return(FALSE);
		 memcpy(&TPtg,(struct TProgramm *)lParam,sizeof(struct TProgramm));
		 wsprintf(szTemp,"MDAPI_RESCAN_PROGRAMM");
		 Write_Log(szTemp);
		 //Load_All_Parameters(&TPtg);
		 memcpy((struct TProgramm *)lParam,&TPtg,sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_SAVE_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_SAVE_PROGRAMM");
		 Write_Log(szTemp);
		 //Write_Programm_List();
		 return(TRUE);
	 case MDAPI_SCAN_CURRENT_TP:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_SCAN_CURRENT_TP");
		 Write_Log(szTemp);
		 //Scan_TP( NULL );
		 memcpy((struct TProgramm *)lParam,&ProgrammNeu[0],sizeof(struct TProgramm)*NEUSIZE);
		 return(TRUE);
	 case MDAPI_SCAN_CURRENT_CAT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_SCAN_CURRENT_CAT");
		 Write_Log(szTemp);
		 //Get_CAT();
		 //memcpy(TPc.TPCat,TPCat,sizeof( struct TTPCat)*32);	
		 //TPc.TPCatAnzahl = TPCatAnzahl;
		 memcpy((struct TTPCatio *)lParam,&TPc,sizeof(struct TTPCatio));
		 return(TRUE);
	 case MDAPI_START_OSD:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_START_OSD");
		 Write_Log(szTemp);
		 memcpy(&DLL_OSD_Call,(struct TOSD_START *)lParam,sizeof(struct TOSD_START));
		 
		 //if ( DLL_OSD_Created == NULL ) 
		//	 DLL_OSD_Created=CreateEvent(NULL,FALSE,FALSE,NULL);
		 //Create_Osd_Thread((LPTHREAD_START_ROUTINE)Run_OSD_DLL_Call);
		 //WaitForSingleObject(DLL_OSD_Created, 4000 );
		 //CloseHandle(DLL_OSD_Created);
		 //DLL_OSD_Created=NULL;
		 
		 return(TRUE);
	 case MDAPI_OSD_DRAWBLOCK:
		 if ( lParam == 0 ) 
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_DRAWBLOCK");
		 Write_Log(szTemp);
		 memcpy(&osd_draw,(struct TOSD_DRAW *)lParam,sizeof(struct TOSD_DRAW));
		 //DrawBlock(1, osd_draw.x, osd_draw.y,osd_draw.Sizex, osd_draw.Sizey,osd_draw.Color);
		 return(TRUE);
	 case MDAPI_OSD_SETFONT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_SETFONT");
		 Write_Log(szTemp);
		 memcpy(&osd_font,(struct TOSD_SETFONT *)lParam,sizeof(struct TOSD_SETFONT));
		 //SetFont(1, osd_font.Typ, osd_font.Fg_Color, osd_font.Bg_Color);
		 return(TRUE);
	 case MDAPI_OSD_TEXT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_TEXT: ");
		 memcpy(&osd_text,(struct TOSD_SETEXT *)lParam,sizeof(struct TOSD_SETEXT));
		 lstrcat(szTemp, osd_text.szTemp);
		 Write_Log(szTemp);
		 //WriteText( 1, osd_text.x,osd_text.y,osd_text.szTemp);
		 return(TRUE);
	 case MDAPI_SEND_OSD_KEY:
		 wsprintf(szTemp,"MDAPI_SEND_OSD_KEY");
		 Write_Log(szTemp);
		 //OSD_Key_Value=(unsigned char)lParam;
		 //if ( OSD_KEY_EVENT != NULL )
		//	 SetEvent(OSD_KEY_EVENT);
		 return(TRUE);
	 case MDAPI_STOP_OSD:
		 wsprintf(szTemp,"MDAPI_STOP_OSD");
		 Write_Log(szTemp);
		 //OSD_Key_Value=0;
		 //if ( OSD_KEY_EVENT != NULL )
		//	 SetEvent(OSD_KEY_EVENT);
		 return(TRUE);
	 case MDAPI_START_FILTER:
		 return MD__StartFilter(lParam);
	 case MDAPI_STOP_FILTER:
		 return MD__StopFilter(lParam);
	 case MDAPI_DVB_COMMAND:
		 {
			 int i;

			 if ( lParam == 0 )
				 return(FALSE);
			 
			 if (v->nGotKeys == GOT_DISABLE)
				 return FALSE;

			 memcpy(&dvb_com,(struct TDVB_COMMAND *)lParam,sizeof(struct TDVB_COMMAND));
			 
			 wsprintf(szTemp,"MDAPI_DVB_COMMAND: ");
			 for (i = 0; i < dvb_com.Cmd_laenge; i++)
			 {
				 char szTemp2[10];
				 wsprintf(szTemp2, "%04x ", dvb_com.Cmd_Buffer[i]);
				 lstrcat(szTemp, szTemp2);
			 }
			 Write_Log(szTemp);
			 
			 if (dvb_com.Cmd_Buffer[0] == 0x0110 || dvb_com.Cmd_Buffer[0] == 0x0410)
			 {
				 if (dvb_com.Cmd_Buffer[1] == 0x0005)
				 {
					 BYTE * pSource = (BYTE *)&dvb_com.Cmd_Buffer[3];

					 // Key from CA module
					 EnterCriticalSection(&csDecrypt);
					 if (v->fWarnAboutCSA)
					 {
						 v->fWarnAboutCSA = FALSE;
						 PostMessage(v->hWndMainWindow, WM_USER + 13, 0, 0);
					 }

					 switch(dvb_com.Cmd_Buffer[2])
					 {
					 case 0:	// even key
						 v->cwkey[0] = pSource[1]; v->cwkey[1] = pSource[0];
						 v->cwkey[2] = pSource[3]; v->cwkey[3] = pSource[2];
						 v->cwkey[4] = pSource[5]; v->cwkey[5] = pSource[4];
						 v->cwkey[6] = pSource[7]; v->cwkey[7] = pSource[6];
						 v->nGotKeys |= GOT_EVEN_KEY;
						 break;
					 case 1:	// odd key
						 v->cwkey[8 + 0] = pSource[1]; v->cwkey[8 + 1] = pSource[0];
						 v->cwkey[8 + 2] = pSource[3]; v->cwkey[8 + 3] = pSource[2];
						 v->cwkey[8 + 4] = pSource[5]; v->cwkey[8 + 5] = pSource[4];
						 v->cwkey[8 + 6] = pSource[7]; v->cwkey[8 + 7] = pSource[6];
						 v->nGotKeys |= GOT_ODD_KEY;
						 break;
					 }
					 if (v->nGotKeys == GOT_BOTH_KEYS)
					 {
						if (v->hFFCSA == NULL)
						{
							 if (ptr_set_cws != NULL)
								ptr_set_cws(v->cwkey, &v->key);
						}
					 }
					 LeaveCriticalSection(&csDecrypt);
				 }
			 }
		 }
		 return(TRUE);
#ifndef LITE
	 case TSREADER_MDAPI_GET_PIDS:
		 {
			int nPID;
			BYTE * bDataPointer = (BYTE *)lParam;
			if (!bDataPointer) return FALSE;
			
			for (nPID = 0; nPID < 8192; nPID++)
			{
				if (v->lnPIDCounter[nPID])
				{
					if (v->fPIDScrambled[nPID])
						bDataPointer[nPID] = 2;
					else
						bDataPointer[nPID] = 1;
				}
				else
					bDataPointer[nPID] = 0;
			}
		 }
		 return TRUE;
	 case TSREADER_MDAPI_SWITCH_IP_MODE:
		 {
			int * nEnable = (int *)lParam;
			if (!nEnable) return FALSE;
			
			if (nEnable[0] == 0x1fff)
			{
				IPDVBModeOff(v->hDlgSIParser);
			}
			else
			{
				int nOffset = 0;
				memset(&v->nIPMonitorPID[0], -1, sizeof(v->nIPMonitorPID[0]) * 8192);
				while (nOffset < MAX_RECORD_BUFFERS && nEnable[nOffset] != 0x1fff)
				{
					if (nEnable[nOffset] < 0 || nEnable[nOffset] >= 8192) return FALSE;
					v->nIPMonitorPID[nEnable[nOffset]] = nOffset;
					nOffset++;
				}
				IPDVBModeOn(v->hDlgSIParser);
			}
		 }
		 return TRUE;
     case TSREADER_MDAPI_DIALOG_MESSAGE_ENABLE:
         {
             HWND dlg=(HWND)lParam;
             int i,freeSlot=-1;
             if(!IsWindow(dlg))return FALSE;
             for(i=0;i<MD_MAX_DIALOGS;i++){
                 if(pluginDialogs[i]==dlg)return TRUE;
                 if(freeSlot<0 && (!pluginDialogs[i]||!IsWindow(pluginDialogs[i])))freeSlot=i;
             }
             if(freeSlot<0)return FALSE;
             pluginDialogs[freeSlot]=dlg;
             return TRUE;
         }
     case TSREADER_MDAPI_DIALOG_MESSAGE_DISABLE:
         {
             HWND dlg=(HWND)lParam;
             int i;
             for(i=0;i<MD_MAX_DIALOGS;i++)
                 if(pluginDialogs[i]==dlg){pluginDialogs[i]=NULL;return TRUE;}
             return FALSE;
         }
#endif LITE
	 }
	 
	 return (FALSE);
}

void MD__ChannelChange(int nProgramNumber,
					   int nVideoPID, int nAudioPID, int nTeletextPID, int nPCRPID,
					   int nPMTPID, int nECMPID, struct TCA_System * CA,
					   char * szChannelName)
{
	int i;
	int nCACount = 0;

/*
	char              Name[30];
	char              Anbieter[30];
	char              Land[30];
    unsigned long     freq;
    unsigned char     Typ;
	unsigned char     volt;              
	unsigned char     afc;
	unsigned char     diseqc;            
	unsigned int      srate;         
	unsigned char     qam;               
	unsigned char     fec;   
	unsigned char     norm;
*	unsigned short    tp_id;        
*	unsigned short    Video_pid;        
*	unsigned short    Audio_pid;
*   unsigned short    TeleText_pid;          // Teletext PID 
*	unsigned short    PMT_pid;
*   unsigned short    PCR_pid;
	unsigned short    ECM_PID;
*	unsigned short    SID_pid;
*	unsigned short    AC3_pid;
*	unsigned char     TVType; //  == 00 PAL ; 11 == NTSC    
*	unsigned char     ServiceTyp;
    unsigned char     CA_ID;
	unsigned short    Temp_Audio;
	unsigned short    Filteranzahl;
    struct PIDFilters Filters[MAX_PID_IDS];
	unsigned short    CA_Anzahl;
    struct TCA_System CA_System[MAX_CA_SYSTEMS];
    char    CA_Land[5];
    unsigned char Merker;
    unsigned short Link_TP;
    unsigned short Link_SID;
    unsigned char Dynamisch;

    char Extern_Buffer[16];

*/
	v->nGotKeys = GOT_NO_KEYS;
	memset(bCurrentKeys, 0, 16);
	memset(&csaCurrent.odd_ck[0], 0, 8);
	memset(&csaCurrent.even_ck[0], 0, 8);

	memset(&Programm[0], 0, sizeof(Programm[0]));
	Programm[0].Link_SID = Programm[0].SID_pid = nProgramNumber;
	Programm[0].tp_id = v->pat.nTransportStreamID;
	Programm[0].freq = v->ss.nFrequency;
	Programm[0].Link_TP = 0x00;
	Programm[0].PMT_pid = nPMTPID;
	Programm[0].Video_pid = nVideoPID;
	Programm[0].PCR_pid = nPCRPID;
	Programm[0].Audio_pid = nAudioPID;
	Programm[0].TeleText_pid = nTeletextPID;
	Programm[0].AC3_pid = 0x1fff;
	//Programm[0].AC3_pid = 0;
	Programm[0].ECM_PID = nECMPID;
	//Programm[0].TVType = 0x03;		// 11 = NTSC
	Programm[0].TVType = 0x00;
	Programm[0].Typ = 'D';		// D is for "digital"!
	//Programm[0].Typ = 0;
	Programm[0].ServiceTyp = 1;	// digital video
	//Programm[0].ServiceTyp = 0;
	Programm[0].CA_ID = 0;	
//	if (v->fUsePreferedCAID)
//		Programm[0].CA_ID = v->nPrefereredCAID;	
	lstrcpynA(Programm[0].Name, szChannelName ? szChannelName : "", sizeof Programm[0].Name);

	for (i = 0; i < MAX_CA_SYSTEMS; i++)
	{
		if (CA[i].CA_Typ != 0)
		{
			memcpy(&Programm[0].CA_System[nCACount], &CA[i], sizeof(struct TCA_System));
			nCACount++;
		}
	}
	Programm[0].CA_Anzahl = nCACount;	
	//Programm[0].CA_Anzahl = MAX_CA_SYSTEMS;	
	for ( i = 0 ; i < MD_MAX_PLUGINS ; i++ )
	{
		if ( Ext_Dll[i].Extern_Channel_Change != NULL )
			(Ext_Dll[i].Extern_Channel_Change)(Programm[0]);
	}
}

void PotentiallyDecrypt(BYTE * pData, int nPID, int nPacketCounter)
{
	int j;

	EnterCriticalSection(&csDecrypt);
	if (v->nGotKeys == GOT_BOTH_KEYS)
	{
		for (j = 0; j < v->nDecryptPIDCounter; j++)
		{
			if (v->nDecryptPIDs[j] == nPID)
			{
				if ((pData[3] & 0x80))
				{
					if (v->hFFCSA == NULL)
					{
						// Standard CSA - descramble for now
						if (v->hCSA != NULL)
							ptr_decrypt(&v->key, pData);
					}
					else
					{
						// Fast CSA - copy keys for now - decrypt comes later
						memcpy(&pKeys[nPacketCounter * 16], v->cwkey, 16);
					}
					break;
				}
			}
		}
	}
	LeaveCriticalSection(&csDecrypt);
}

void FFDecrypt(BYTE ** pClusters, int nClusterCount)
{
	int nOffset = 0;
	int nOriginalClusterCount = nClusterCount;
	BYTE ** pCopyClusters = LocalAlloc(LPTR, sizeof(BYTE *) * (nClusterCount * 2 + 2));

	memcpy(pCopyClusters, pClusters, sizeof(BYTE *) * (nOriginalClusterCount * 2 + 2));
	while (nClusterCount)
	{
		int nDecrypted = decrypt_packets(&pClusters[nOffset], v->pFFKeySpace);
		if (nDecrypted == 0)
		{
			OutputDebugString("MDAPI: FFCSA decrypt error - 0 packets decrypted\n");
			break;		// oops
		}
		nOffset += nDecrypted * 2;
		nClusterCount -= nDecrypted;
		if (nClusterCount)
			memcpy(pClusters, pCopyClusters, sizeof(BYTE *) * (nOriginalClusterCount * 2 + 2));
	}

	LocalFree(pCopyClusters);
}

BOOL NullKey(BYTE * pKeys)
{
	int i;

	if (pKeys == NULL)
		return FALSE;

	for (i = 0; i < 16; i++)
	{
		if (pKeys[i] != 0x00)
			return FALSE;
	}
	return TRUE;
}

BOOL MD__DataToFilters(BYTE *pData,int *nSize,int *nPacketLength)
{
    /* Parser-owned scratch preserves the original block on invalid plugin
       output and allows DSS expansion to be checked before copying back. */
    static BYTE scratch[TS_BUFFER_SIZE*2];
    MD_ROUTE snapshot[MD_FILTER_CAPACITY];
    int heads[MD_PID_COUNT],next[MD_FILTER_CAPACITY];
    int i,j,n,sourceStride,nPacketCounter=0;
    BOOL transformed=FALSE;
    BYTE *pOriginalData=pData;
    if(!pData||!nSize||!nPacketLength)return FALSE;
    if(*nSize<=0||*nSize>TS_BUFFER_SIZE){*nSize=0;return FALSE;}
    sourceStride=*nPacketLength;
    if(pData[0]==0x1d && *nSize%131==0 && !v->fNoDSSSupport)sourceStride=131;
    else if(pData[0]==0x47 && *nSize%188==0)sourceStride=188;
    if(sourceStride!=131 && sourceStride!=188){*nSize=0;return FALSE;}
    *nSize-=*nSize%sourceStride;
    if(!*nSize)return FALSE;
    n=snapshot_routes(snapshot);
    if(n>1)qsort(snapshot,n,sizeof snapshot[0],compare_route_order);
#ifndef LITE
    /* 0x9fff: writable TSReader extension. 0x2000/0xa000: whole stream
       observation (a copy, never let an observer change the host's data).
       Each plugin gets the entire multiplex, not selected PMT/PID data. */
    transformed=md_process_whole(snapshot,n,pOriginalData,nSize,&sourceStride,
                                 TS_BUFFER_SIZE,scratch,sizeof scratch,
                                 route_active_adapter,report_bad_output,NULL);
    if(!*nSize)return transformed;

#endif
    if(sourceStride!=*nPacketLength){
        *nPacketLength=sourceStride;
        v->nNullPID=sourceStride==188?0x1fff:0;
        v->nMuxRatePID=0;
        if(sourceStride==188)PostMessage(v->hWndMainWindow,WM_COMMAND,ID_HELP_RESETALL,0);
    }
    /* Legacy PID filters keep their per-packet header/payload callback
       contract, but each subscription owns its own function pointer. Index
       the snapshot by PID instead of scanning thousands of slots per packet. */
    md_pid_heads(snapshot,n,heads,next);
    if (v->hFFCSA != NULL){
        pKeys=LocalAlloc(LPTR,(*nSize / *nPacketLength)*16);
        if(!pKeys)return transformed;
    }
    for(i=0;i<*nSize;i+=*nPacketLength){
        int nPID=((pData[1]<<8)|pData[2])&(*nPacketLength==188?0x1fff:0x0fff);
        for(j=heads[nPID];j>=0;j=next[j]){
            MD_ROUTE *r=&snapshot[j];
            if(route_current(r)){
                BYTE packet[188];
                int skip=(r->pid&0x8000)?0:4;
                memcpy(packet,pData+skip,*nPacketLength-skip);
                r->callback(r->id,*nPacketLength-skip,packet);
            }
        }
        if(nPID!=v->nNullPID)PotentiallyDecrypt(pData,nPID,nPacketCounter);
        pData+=*nPacketLength;
        ++nPacketCounter;
    }

	if (v->hFFCSA != NULL)
	{
		int nClusterCount = 0;
		int nClusterPointer = 0;
		int nPacketCount = 0;
		int nPackets = *nSize / *nPacketLength;
		BYTE ** pClusters = LocalAlloc(LPTR, sizeof(BYTE *) * ((v->nFFCSAPackets * 2) + 2)); // move to v->
		if (!pClusters) { LocalFree(pKeys); pKeys=NULL; return transformed; }

		for (nPacketCount = 0; nPacketCount < nPackets; nPacketCount++)
		{
			if (NullKey(&pKeys[nPacketCount * 16]) == FALSE)
			{
				// Key present - check for first time
				if (NullKey(bCurrentKeys) == TRUE)
				{
					memcpy(bCurrentKeys, &pKeys[nPacketCount * 16], 16);
					set_control_words(&bCurrentKeys[0], &bCurrentKeys[8], v->pFFKeySpace);
				}

				// Key changed?
				if (memcmp(bCurrentKeys, &pKeys[nPacketCount * 16], 16) != 0)
				{
					// yes, decrypt existing packets scrambled
					// with the prior key
					if (nClusterCount)
					{
						pClusters[nClusterPointer] = NULL;
						FFDecrypt(pClusters, nClusterCount);
					}

					// update to the current key
					memcpy(bCurrentKeys, &pKeys[nPacketCount * 16], 16);
					set_control_words(&bCurrentKeys[0], &bCurrentKeys[8], v->pFFKeySpace);
					nClusterPointer = 0;
					nClusterCount = 0;
				}

				// Add to current cluster
				pClusters[nClusterPointer] = &pOriginalData[nPacketCount * *nPacketLength];
				if (pClusters[nClusterPointer] == NULL)
				{
					OutputDebugString("NULL pClusters[nClusterPointer] #1\n");
				}
				nClusterPointer++;
				pClusters[nClusterPointer] = &pOriginalData[(nPacketCount * *nPacketLength) + *nPacketLength];
				if (pClusters[nClusterPointer] == NULL)
				{
					OutputDebugString("NULL pClusters[nClusterPointer] #2\n");
				}
				nClusterPointer++;
				nClusterCount++;
				if (nClusterCount == v->nFFCSAPackets)
				{
					pClusters[nClusterPointer] = NULL;
					FFDecrypt(pClusters, nClusterCount);
					nClusterPointer = 0;
					nClusterCount = 0;
				}
			}
		}
		if (nClusterCount)
		{
			pClusters[nClusterPointer] = NULL;
			FFDecrypt(pClusters, nClusterCount);
		}

		LocalFree(pClusters);
		LocalFree(pKeys);
	}
    return transformed;
}

void MD__IPDataToFilters(int nPID, BYTE * pData, PMPEIPPACKET pmpeippacket)
{
	int i;

	for (i = 0; i < MD_MAX_PLUGINS; i++)
	{
		if (ipdata[i] != NULL)
			ipdata[i](nPID, pData, pmpeippacket);
	}
}