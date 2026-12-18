# TSReader — three requested extensions + MDAPI compatibility (2026-12-18, R5)

Base: TSReader/TSReader at commit `a98cc41dc5da55c3f8a83bd5951c8dbc05911f01` (GPL-3.0). This is a separate source variant, not an official TSReader release. R1–R4 cover the three original functions; R5 improves the existing MDAPI plugin host and its build settings.

## Build on Windows

1. Install Visual Studio 2022 with **Desktop development with C++**, including the Windows SDK, and CMake (the original repository recommends Visual Studio 2022/2026).
2. Install the DekTec Windows SDK and suitable device drivers from https://www.dektec.com/downloads/SDK/. Select the **32-bit Release /MT** `DTAPIMT.lib` and its matching `DTAPI.h`. The 2022.12 SDK family supports the API used by this extension; a compatible newer SDK with Win32 libraries should also work. The old VC6 SDK in `TSReader_Dektec/` is deliberately not used for this new module.
3. Install **32-bit VLC 3.x**, including its plugins, from https://www.videolan.org/vlc/ (needed at runtime, not for compilation). If VLC is elsewhere, set `TSREADER_VLC_DIR` to the directory containing `libvlc.dll`, `libvlccore.dll` and `plugins/`.
4. Install the TBS device drivers. Copy the supplied **32-bit `StreamReader.dll`** (API 3.3) into the source root or beside the built `dist\TSReaderPro.exe`. No VMA StreamReader CLI or server is required.
5. From a PowerShell prompt in the extracted source directory:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-windows.ps1 -DtapiRoot 'C:\path\to\DekTec SDK' -StreamReaderDirectory 'C:\path\to\32-bit StreamReader DLL folder'
```

If the SDK is installed under a conventional `Program Files\DekTec` location, the script can discover it without `-DtapiRoot`. If discovery is ambiguous, specify the header directory and library explicitly:

```powershell
.\build-windows.ps1 -DtapiInclude 'C:\SDK\DTAPI\Include' -DtapiLibrary 'C:\SDK\DTAPI\Lib\DTAPIMT.lib'
```

The header and library must be from the same SDK version. For Visual Studio 2026 pass `-Generator 'Visual Studio 18 2026'`. To build without the new DekTec source, use `-WithoutDekTec` (the mosaic, TBS plugin and original sources still build). To compile without staging, use `-BuildOnly`.

Run `dist\TSReaderPro.exe`. The script flattens the upstream `Sources_Archive` DLLs into `dist\Sources` and preserves the existing source modules and supporting files. `TSReader_StreamReader.dll` and `TSReader_DekTecModern.dll` are staged there, not in the application root. The CMake option `TSREADER_MODERN_DEKTEC` is off by default for SDK-free builds, but the PowerShell script enables it by default and fails explicitly if the SDK cannot be found.

**Upstream edition caveat:** the repository describes its executable as Pro, but its CMake default is `TSREADER_PRO=OFF`; `PRO=ON` reaches old proprietary HASP SDK/licensing code while the included HASP header is only a stub. This extension preserves the published default build and does not change any licensing checks or attempt to unlock Pro functionality. The new live mosaic is intentionally available in the default build as well as a legitimately buildable Pro configuration. The original thumbnail mosaic is unchanged wherever it was available before.

## 1. Live video mosaic

Open a stream (file, network, tuner or ASI). Select **View > Live Video Mosaic**. It uses the incoming MPEG-TS packets already received by the analyser, without opening the RF tuner or ASI input twice. As video PMTs are discovered, one VLC playback instance per service is created. VLC selects the actual program number, decodes continuous video (MPEG-2, H.264 and HEVC through the installed VLC codecs), and uses available hardware acceleration (`avcodec-hw=any`). Each tile has an independent audio checkbox, initially unchecked. Several services can be audible simultaneously. Grid layout adapts to window size and number of services. Video may initially take a second or more to start while VLC waits for PSI and a decodable frame.

The decoder receives live data through an in-process bounded shared TS ring with independent readers; no new external server or UDP port is needed for the mosaic. The parser does not wait on a decoder or perform network I/O. In the event of a slow decoder, old ring data is overwritten rather than slowing TSReader. Ordinary thumbnail mosaic and existing playback commands remain intact. Closing the window or changing the input closes the playback sessions; reopen the mosaic after a retune. Playback is for decodable services; no new access-control or decryption functionality is provided. Practical capacity depends on CPU/GPU, stream codecs, mux bitrate and x86 process memory. Multi-tile decoding and audio mixing must be tested on Windows.

## 2. DekTec ASI

Select source **DekTecModern.dll** (description: `DekTec ASI (modern DTAPI)`). The tune dialog lists ASI-capable input ports reported by DTAPI, including physical port number, model and serial number. Select the applicable port; only that port is configured for ASI reception. The source sets `DTAPI_RXMODE_ST188` so 188-byte TS packets are passed to TSReader, including 204-byte RS streams when the board/driver supports this conversion. It reports ASI lock and FIFO overruns, and uses the existing TSReader buffer ABI without modifying it.

Target devices include DTA-2144, DTA-2144B, DTA-2154, DTA-2174, DTA-2174B and DTA-2115 where the installed SDK/firmware and port capabilities report ASI input; other supported PCIe and USB devices are enumerated by capability, not hardcoded model numbers. The selected port may be reconfigured from another direction/standard to ASI input. Do not select a port currently used for transmission by another application. If a hardware/firmware combination does not advertise an ASI input, configure appropriate firmware/I/O mode with the official DekTec tools first. All legacy DekTec source DLLs remain available.

## 3. TBS / StreamReader

Select **StreamReader.dll** in the source list (description: `TBS / StreamReader (native DLL; DVB-S/S2/T/T2/C/C2)`). The TSReader source module is `dist\Sources\TSReader_StreamReader.dll`; the vendor library is a separate file named `dist\StreamReader.dll`. The latter must be 32-bit. The source loads it at runtime from the directory of TSReaderPro.exe and resolves the API directly; there is no subprocess or TCP/UDP bridge.

Click **List tuners**, select the physical tuner and its active delivery mode, and enter the channel parameters in kHz and kSym/s. DVB-S/S2 uses `SetChannelExEx`, with automatic modulation and FEC and optional committed DiSEqC switching. DVB-T/T2 uses `SetChannel2ExEx` with automatic delivery standard; DVB-C/C2 uses the selected mode. A full-stream PID 8192 callback passes MPEG-TS packets directly into TSReader's existing buffer ABI, handling fragmented input and 188/204-byte framing. Tuner operations are serialized on a single COM thread; stop removes the filter and releases the device. Only one selected tuner is used per TSReader process.

Target examples: TBS 6903, 6903X, 6905, 6908, 5927, 5580 and 6508. S2X operation and multistandard modes depend on the device, driver, firmware and StreamReader DLL. The native source enumerates compatible tuner devices rather than using a hardcoded model list. Other archived sources are unchanged. Close other software using the same tuner first.

## 4. MDAPI plugin compatibility (R5)

R5 retains the three original extensions and modernizes the existing Plugins
host. Use the classic x86 MDAPI DLLs under `dist\MDPlugins` (for VMA DVB Mosaic,
use the MDAPI variant). The host supports up to 64 plugins and 4096 concurrent
filter subscriptions, correctly handles registration during startup, returns
the requested MDAPI result, independently routes each plugin's menu commands,
and forwards complete transport streams. The EXE remains x86, with Large
Address Aware enabled for more address space on 64-bit Windows. See
`R5_README.txt` for the detailed API behavior, installation and lab test steps.
No separate plugin executable or DLL modification is required.

## Verification and limitations

Historical R1 verification (before replacing the CLI source):

- Downloaded and inspected the exact upstream repository and existing source module ABI.
- Compiled the StreamReader source to a 32-bit Windows COFF DLL using LLVM-MinGW and inspected all 15 named exports at ordinals 2–16. Compiled its resource.
- Compiled the new DekTec module to a 32-bit Windows COFF object against the genuine DekTec DTAPI 5.51.10 header from the 2022.12 SDK family; compiled the dialog resource. The proprietary MSVC static library was not available as an extracted Windows SDK installation, so linking the DekTec DLL remains a Windows build step.
- Compiled the new live mosaic to a 32-bit Windows COFF object against the original TSReader header and Windows API headers. Also checked its source under the Pro preprocessor configuration. No libVLC link library is needed because loading is dynamic.
- Executed the portable packet-format test on Linux, covering 188/204-byte datagrams and damaged/partial packets.
- Inspected the CMake, resource, source-export, install and staging integration. No Windows GUI, live broadcast stream, VLC runtime, or real DekTec/TBS hardware was available. The full Visual Studio build was **not run** here. Treat this as R1 for Windows compilation and laboratory validation, not a verified production release.

### Suggested first laboratory tests

1. Run the file source with a known multi-program FTA TS; open the live mosaic. Verify each tile has continuous motion, distinct SID, and independent sound controls. Resize, close/reopen, retune, and exit.
2. Connect a known DVB-ASI stream to each requested DTA model and each physical input port. Verify correct port selection, bitrate/packet continuity and re-acquisition after disconnect/reconnect. Test both 188 and 204 byte signals if available.
3. With the native DLL installed next to TSReaderPro.exe, test each tuner and mode with a known transponder/channel. Verify polarity/LO/DiSEqC on satellite, no LNB commands on terrestrial/cable, and real TS arrival. Verify restart/close releases the tuner. Test original BDA sources separately to confirm no regression.

R4 verification: the supplied DLL was inspected and confirmed PE32/x86 with all required exports. The native full-TS packet-framing and existing RGB-orientation regression tests are included (see R4_README.txt for results). R4's full Windows build and TBS hardware operation require user validation. R3 mosaic, static thumbnails, and DekTec DTA-2174 hardware were confirmed by Vítor.

No unrelated UI, analyser, recording, networking, spectrum, measurement or monitoring features were added. The new external SDK, driver, VLC and StreamReader dependencies must be supplied separately; no new copies of them are bundled. The original repository contains historical binaries and vendor libraries; retain their respective licenses. This archive excludes obsolete top-level TSReader installer/host EXEs and generated debug/build artifacts (not source/build inputs) to reduce its size. All tracked source code and required upstream runtime/build inputs are retained.
