TSReader 2026-12-17 R4 — native x86 StreamReader tuner source
==========================================================
This cumulative patch is for the TSReader R1 source tree (also applies on top
of R3). Extract it into the TSReader source directory, allowing replacement.
Keep the working R3 installation as a backup. R3's static thumbnail fix, live
mosaic, and modern DekTec ASI source are retained unchanged.

1. Copy your supplied 32-bit StreamReader.dll to the source root, alongside
   build-windows.ps1 and CMakeLists.txt.
2. Run the same successful R3 build command, for example:
     powershell -ExecutionPolicy Bypass -File .\build-windows.ps1
   Use your existing -DtapiRoot / -DtapiInclude / -DtapiLibrary arguments
   if they were needed in R3. Alternatively specify the directory containing
   the 32-bit StreamReader.dll with -StreamReaderDirectory.
3. Check that the generated dist folder contains:
     dist\TSReaderPro.exe
     dist\StreamReader.dll                    (vendor x86 DLL)
     dist\Sources\TSReader_StreamReader.dll    (new native source module)
     dist\Sources\TSReader_DekTecModern.dll    (existing ASI source)
   The vendor DLL may also be copied manually beside TSReaderPro.exe after
   the build. Do not copy it into Sources. Preserve any vendor .ini or
   separately required device driver/runtime files.
4. Close CrazyScan, VMA Radio Lab and any other software using the tuner.
   Start the NEW dist\TSReaderPro.exe with Ctrl held down and select
   StreamReader.dll (TBS / StreamReader (native DLL; DVB-S/S2/T/T2/C/C2)).
5. Click List tuners. Select a known-free tuner and use a known working FTA
   signal:
     DVB-S/S2: frequency in kHz, SR in kSym/s, polarity, LNB values,
     and optional DiSEqC 1-4. E.g. 11500000 = 11500 MHz; 27500 = 27.5 MSym/s.
     These are units examples, not a verified transponder frequency.
     DVB-T/T2: frequency in kHz, bandwidth in kHz (e.g. 8000 for 8 MHz).
     DVB-C: frequency and bandwidth in kHz, symbol rate in kSym/s.
     For a hybrid card, use the driver's active delivery mode.
6. Verify "Locked; TS received", nonzero bitrate, PAT/PMT and active PIDs.
   Open View > Live Video Mosaic. Verify retune, source switching, cancel,
   close/reopen, then repeat with another known-free tuner.
   If a problem occurs, record the tuner model, mode, frequency/SR and exact
   error text. "Locked; waiting for TS" is different from "Not locked".

The R4 source calls CheckForDVBExEx, StartDVBEx, GetTunerType,
SetChannelExEx/SetChannel2ExEx and the complete-TS filter (PID 8192) directly.
Callback data is framed into 188-byte packets, with RS tails removed from
204-byte input. Driver calls use a dedicated COM thread; the filter is
deleted and the tuner shut down before the module is unloaded. The previous
CLI/TCP/UDP bridge, server startup, and port field are removed. A failed
StopDVB is reported and further tunes are refused until TSReader restarts.
No additional user features are included.

Verification:
- Supplied DLL confirmed PE32 x86; required API exports present.
- The final source and resource compiled into Intel i386 Windows COFF objects
  in this environment using GCC/MinGW -m32 (not a complete MSVC link/build).
- The x86 callback symbols carry the expected stdcall stack sizes (8/12).
- Full TS framing tests passed (188/204-byte, malformed, fragmented,
  large callback blocks, reset); existing R3 RGB regression also passed.
- R3 was hardware-tested by Vitor for mosaic, thumbnails and DTA-2174.
- R4 still requires a Visual Studio build and real tuner validation.
- Vendor DLL and header supplied by the user are not redistributed. The source
  includes minimal matching ABI declarations and needs no vendor import lib.
  S2X and supported delivery modes depend on the card, driver and DLL.
