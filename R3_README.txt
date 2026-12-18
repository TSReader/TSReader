TSReader VMA - R3 cumulative patch (2026-12-17)

PATCH INSTALLATION
1. Close TSReader. Extract this ZIP directly into the root of your existing
   TSReader R1 or R2 source directory, preserving relative paths and overwriting
   the replacement files. This is a patch, not a complete source archive.
2. Run your normal build-windows.ps1 build command (with the same SDK and
   StreamReader arguments as before). Do not use -WithoutDekTec for the ASI test.
3. Launch dist\TSReaderPro.exe, which contains the matching helper DLL and
   Sources directory. Do not copy only the executable into an older install.

R3 THUMBNAIL FIX
The original video decoders deliver packed, top-down RGB24. The in-repo
ImgSource replacement stores packed, bottom-up BGR24 for Win32 GDI. R1/R2
passed the decoder buffer directly to the wrong resize and JPEG routines,
producing vertically mirrored images and incorrect red/blue channel order.
R3 fixes that at the shared GenerateSizedThumbnail() decoder boundary for
MPEG-2, H.264, MPEG-4 and VC-1, resizing/cropping before converting into the
existing bitmap convention. Full-size decoder JPEG saves use native RGB order.
Previously converted UI bitmaps, text overlays, thumbnail-size JPEG exports
and the new VLC live mosaic are unchanged. R2 build/startup corrections
are included as well.

DTA-2174 ASI LOOPBACK TEST
1. Open DekTec DtInfo. Confirm the DTA-2174 is recognized by the Dta driver.
   Configure port 1 as DVB-ASI OUTPUT, port 2 as DVB-ASI INPUT.
   Use actual numbered signal connectors, not the genlock connector.
2. Connect those two ports using the card's DIN 1.0/2.3-to-BNC adapters
   and a short 75-ohm BNC coax. Alternatively use any known-good ASI source.
3. Use a known, clear 188-byte transport-stream recording. Output it on
   port 1 with StreamXpress or the free DtPlay utility. Example syntax:
       DtPlay.exe "C:\Test\multiplex.ts" -t 2174 -n 1 -i 1 -l 0 -m 188 -r 31668408
   Replace the device number, filename and bitrate (in bps) as appropriate.
   31668408 is only an example and must match the test recording's TS rate.
   Check the installed version's -? help. The utility must remain running.
4. Verify the new dist\Sources\TSReader_DekTecModern.dll exists.
   Hold Ctrl while launching the new dist\TSReaderPro.exe or use File >
   Select Source. Select DekTecModern.dll (DekTec ASI (modern DTAPI)).
   In the tune dialog choose the correct serial number and port 2.
5. Expect a nonzero mux bitrate, ASI locked, PAT/PMT/SDT and active PID
   counters. Use View > Live Video Mosaic to test moving video as well.
   Check stable packet counters/FIFO overruns over a minute. Disconnect
   and reconnect the cable; verify recovery, then test other free ports
   individually. Do not repurpose ports used by other applications.
6. If no ports are listed, check installed driver, firmware and port mode
   using DtInfo. If lock is missing, verify port direction, signal source,
   cabling and the actual ASI standard. If no TS packets with lock, compare
   with DtRecord/StreamXpert using the same port (close TSReader first).
   Report the DLL name, selected serial/port and full error text if failing.

Utilities: https://www.dektec.com/downloads/utilities/
Drivers and SDK: https://www.dektec.com/downloads/SDK/

VALIDATION
The included portable regression test (Extensions/Tests/decoder_rgb_test.c)
passed in the development environment. It checks row order, RGB/BGR
component order, resize, and a crop excluding bottom decoder padding.
Windows/Visual Studio compilation, display, and actual DTA card reception
still need laboratory validation. No new unrelated functionality is included.
