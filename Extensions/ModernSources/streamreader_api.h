#pragma once
/* Minimal runtime ABI declarations derived from the supplied StreamReaderEx
   API 3.3 header (DVinGena / CrazyCat). No import library or vendor SDK needed.
   Exported functions are cdecl; the enumeration and data callbacks are stdcall
   on x86. Keep prototypes in sync with the vendor's StreamReader.h. */
#include <windows.h>
#include <cstddef>
namespace sr {
enum Standard { Auto=0, Dvbs=1, Dvbs2=2, Dvbt=6, Dvbt2=7, Dvbc=8, Dvbc2=9 };
constexpr WORD WholeTS=8192;
constexpr DWORD StdcallCallback=2, BlockMode=2, AutoParam=0;
using EnumCallback=void (__stdcall *)(int,const char*,int);
using DataCallback=void (__stdcall *)(PBYTE,size_t);
using CheckFn=BOOL (__cdecl *)(EnumCallback);
using StartFn=BOOL (__cdecl *)(INT);
using StopFn=BOOL (__cdecl *)();
using TypeFn=BOOL (__cdecl *)(PINT);
using SatelliteFn=BOOL (__cdecl *)(DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD);
using TerrestrialFn=BOOL (__cdecl *)(DWORD,DWORD,DWORD,DWORD,LONG);
using PolFn=BOOL (__cdecl *)(DWORD);
using DiseqcFn=BOOL (__cdecl *)(DWORD,BYTE);
using FilterFn=BOOL (__cdecl *)(WORD,PVOID,DWORD,DWORD,PDWORD);
using DeleteFn=BOOL (__cdecl *)(DWORD);
using SignalFn=BOOL (__cdecl *)(PBOOL,PBOOL,PINT,PFLOAT,PFLOAT);
struct Api {
    HMODULE dll=nullptr;
    CheckFn check=nullptr;
    StartFn start=nullptr;
    StopFn stop=nullptr;
    TypeFn type=nullptr;
    SatelliteFn satellite=nullptr;
    TerrestrialFn terrestrial=nullptr;
    PolFn pol=nullptr;
    DiseqcFn diseqc=nullptr;
    FilterFn filter=nullptr;
    DeleteFn del=nullptr;
    SignalFn signal=nullptr;
};
}
