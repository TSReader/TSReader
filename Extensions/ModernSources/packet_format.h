#pragma once
/* MPEG-TS UDP datagrams, regular 188 or RS-extended 204 bytes. */
inline int packet_stride(const unsigned char* data,int bytes){
    if(!data || bytes<=0)return 0;
    const int strides[]={188,204};
    for(int stride:strides){
        if(bytes%stride)continue;
        bool valid=true;
        for(int i=0;i<bytes;i+=stride)if(data[i]!=0x47){valid=false;break;}
        if(valid)return stride;
    }
    return 0;
}
