#pragma once
#include <windows.h>
void LiveMosaic_Show(HWND owner);
void LiveMosaic_Close(void);
void LiveMosaic_Feed(const BYTE *data, int bytes, int packet_size);
