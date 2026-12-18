TSReader 2026-12-18 R5 — modern MD-API plugin compatibility
==========================================================
Cumulative source overlay based on the working R4 archive supplied by Vitor.
Extract into the existing TSReader source directory and overwrite files.
No vendor or plugin binaries are bundled. All R4 tuner, DekTec, integrated
live mosaic and thumbnail code is retained. The app remains Win32/x86.

BUILD
-----
Use the same successful Visual Studio 2022 and DekTec SDK command as R4:
    powershell -ExecutionPolicy Bypass -File .\build-windows.ps1
Include your existing -DtapiRoot / -DtapiInclude / -DtapiLibrary arguments
if needed. The script creates dist\MDPlugins but does not install plugins
or change existing plugin files. StreamReader.dll stays beside the EXE.

Run the newly built dist\TSReaderPro.exe, not an older Program Files copy.

PLUGIN INSTALLATION
-------------------
Close TSReader. Copy 32-bit MDAPI DLLs into dist\MDPlugins. For VMA DVB Mosaic,
use VMADVBMosaic_MDAPI.dll (not the DVBViewer variant). Remove obsolete
duplicate versions of the same plugin. Only one DsmccExtract.dll is needed.
Existing plugin INI files may be preserved. Begin with monitoring/pass-through
mode in all stream-transforming plugins; a saved Replace mode can intentionally
suppress the original stream. Open a known clear multi-program file or RF
multiplex, then use the existing Plugins menu.

FIXES
-----
* Correctly accept and return the result of synchronous MDAPI WM_USER
  requests during On_Start, and afterward. The old host ignored requests
  during startup and returned zero even on successful registration.
* Preserve the classic 7-argument cdecl startup with the "TSR" version tag
  and the 48-byte x86 TSTART_FILTER record. Support 5-argument legacy
  callers through the same cdecl interface.
* 64 loaded plugins (formerly 5), 4096 independent subscriptions (formerly
  128 entries and only 8 callback slots per plugin), checked slot/owner/
  PID/handle bounds, duplicate detection and non-reused running IDs.
* Each EXTERN menu item is assigned a reserved host command ID and is routed
  only to its owning DLL with the original plugin command ID. Identical
  command IDs across DLLs no longer cause multiple plugins to react.
* Full stream callback: PID 0x9fff is writable (TSReader extension).
  0x2000 and 0xa000 are whole-stream observation aliases with a private copy.
  Includes all packets, not merely selected service video/audio/PAT/PMT.
  Legacy specific-PID full-packet and payload-only modes remain available.
* A writable callback must return its actual output byte count; 0 means no
  output. A malformed, oversized or non-aligned result is rejected and the
  previous block preserved. No writing beyond the host's TS buffer is
  accepted; 131-to-188 DSS expansion is accepted when it fits. Original
  capture timestamps are not reused for rewritten packets. Legacy void
  callbacks should use observation/PID-filter modes, not writable mode.
* Whole-stream replacement plugins form a chain in alphabetical DLL loading
  order, then filter registration order. For deliberate replacement chaining,
  arrange filenames in desired alphabetical order before launching. Plugins
  after a replacing plugin observe its resulting stream. Monitor-only plugins
  do not need any special order.
* Stop removes only the requested subscription; stale/invalid handles are
  rejected. Dispatch snapshots never hold the registry lock across plugin
  callbacks. A callback already in flight can finish after STOP_FILTER; host
  unload occurs after the parser has stopped. Source restart callbacks are
  sent to all started plugins that export Src_Restart. A plugin without
  On_Exit remains mapped until the host process exits.
* 128 registered MDAPI modeless dialog handles with duplicate/invalid handle
  handling, and correct message dispatch without changing VARIABLES' layout.
* EXE linked with /LARGEADDRESSAWARE: up to 4 GiB x86 virtual address space
  on 64-bit Windows, compared with the supplied R4 EXE's 2 GiB ceiling.
  This directly addresses the mosaic plugin's 384 MiB free-address-space
  decoder safeguard. It is not a guarantee of unlimited video decoding.
  All existing source and plugin DLLs remain x86. No licensing/CA functionality
  changes; no new decryption capability is added.

WINDOWS LAB VALIDATION
----------------------
1. Initially install just VMADVBMosaic_MDAPI.dll, PsiViewer.dll, TsAnalyser.dll,
   EpgViewer.dll, StreamOut.dll, and Scte35Logger.dll. Six different plugins
   exercise the old five-plugin cap. Confirm each has its own menu and only
   its requested command opens.
2. Select a known FTA mux with 7 or more services. Compare TSReader bitrate,
   active PIDs and program list with the external mosaic status. Allow time
   for the plugin's staggered decoder startup (roughly 1.2 s per service).
   Initially leave TSReader's integrated live mosaic closed to avoid a second
   set of simultaneous VLC decoder allocations.
3. Check Video PIDs and Players in the mosaic status. If all service PIDs
   have traffic but not all players start, the entire multiplex is reaching
   the splitter and the remaining problem is decoder/resource capacity.
   Send the newest %TEMP%\VMA-DVB-Mosaic-*.log and the status screenshot.
4. Add the remaining supplied MDAPI DLLs. Verify PSI, EPG, teletext, CA
   signalling analysis, SCTE-35 etc. using appropriate recorded streams.
   Retune, switch sources, close/reopen plugin windows, then exit TSReader.
5. For T2-MI, TS over IP and DSS, first verify monitor mode. Only then enable
   Replace with a known matching input and inspect the resulting stream.
   Raw DSS requires a source delivering 131-byte packets and output must fit
   the existing host packet buffer. Restore Monitor before changing streams.
6. Verify existing R4 integrated live mosaic, static thumbnails, TBS native
   input and DekTec input continue working.

Optional check of the new executable's PE Large Address Aware flag:
    $b=[IO.File]::ReadAllBytes((Resolve-Path .\dist\TSReaderPro.exe).Path)
    $pe=[BitConverter]::ToInt32($b,0x3c)
    (([BitConverter]::ToUInt16($b,$pe+22) -band 0x20) -ne 0)
Expected result: True.

DEVELOPMENT VALIDATION (not a Windows hardware test)
---------------------------------------------------
- Inspected all 17 distinct supplied newer plugin binaries: x86, EXTERN menu,
  On_Start, On_Exit, On_Menu_Select and On_Send_Dll_ID_Name exports. One
  representative binary's On_Start/filter code confirms it detects the TSR
  version string, immediately requests a whole stream and checks both
  nonzero SendMessage return and Running_ID. The actual mosaic source was
  inspected; its 384 MiB decoder reserve is confirmed.
- The final MDInterface.c compiled to an Intel i386 Windows COFF object with
  MinGW, including compile-time checks of the filter record offsets.
  TSReader.c and formatter.c passed Windows-target syntax checks with
  legacy MSVC-only syntax/warnings handled in the cross-check.
- Extensions/Tests/mdapi_router_test.c passed the portable regression test,
  including all 64 whole-TS observers, full 32-PID synthetic blocks,
  4096 filter slots, duplicate/invalid/stale handles, copy isolation and
  checked replacement behavior. ASan/UBSan also passed (leak checking
  disabled because the environment does not support LeakSanitizer).
- R4 decoder-RGB and StreamReader full-TS framing regression tests passed.
- Full MSVC link/build, executing the third-party DLLs, actual simultaneous
  mosaic playback and real tuner/ASI operation require the user's Windows
  test. The changes do not guarantee compatibility with arbitrary MDAPI
  variants or faulty in-process DLLs. All supplied newer plugins are classic
  MDAPI binaries, not DVBViewer EventMsg or native source modules.
