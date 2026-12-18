#ifndef NOMINMAX
#define NOMINMAX
#endif
#pragma once
/* Common bounded, aligned delivery to TSReader's existing x86 source ABI. */
#include <windows.h>
#include <cstring>
#include "sources.h"
class PacketInput {
    PSOURCESTRUCT ss_;
    int index_=0;
    volatile LONG loss_=0;
public:
    explicit PacketInput(PSOURCESTRUCT ss):ss_(ss){}
    void reset(){index_=0;InterlockedExchange(&loss_,0);}
    void loss(){InterlockedIncrement(&loss_);}
    int losses(bool reset){return reset?InterlockedExchange(&loss_,0):InterlockedCompareExchange(&loss_,0,0);}
    bool push(const BYTE* data,int len){
        if(len<=0 || len>=TS_BUFFER_SIZE || len%188 || !data)return false;
        for(int i=0;i<len;i+=188)if(data[i]!=0x47){loss();return false;}
        EnterCriticalSection(&ss_->csTSBuffersInUse);
        // Consumer decrements before reading; leave a spare slot.
        if(ss_->nTSBuffersInUse<0 || ss_->nTSBuffersInUse>=MAX_TS_BUFFERS-2){
            LeaveCriticalSection(&ss_->csTSBuffersInUse);loss();return false;
        }
        memcpy(ss_->tsb[index_].pData,data,len);
        ss_->tsb[index_].nSize=len;
        index_=(index_+1)%MAX_TS_BUFFERS;
        ss_->nTSBuffersInUse++;
        LeaveCriticalSection(&ss_->csTSBuffersInUse);
        EnterCriticalSection(&ss_->csPIDCounter);ss_->nLastSecondByteCounter+=len;LeaveCriticalSection(&ss_->csPIDCounter);
        return true;
    }
    void finish(){
        EnterCriticalSection(&ss_->csTSBuffersInUse);ss_->nTSBuffersInUse=-1000;LeaveCriticalSection(&ss_->csTSBuffersInUse);
        ss_->fReadThreadTerminated=TRUE;
    }
};
