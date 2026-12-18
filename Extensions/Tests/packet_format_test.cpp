#include "../ModernSources/packet_format.h"
#include <cassert>
#include <vector>
int main(){
    for(int stride:{188,204}){
        for(int count:{1,7,51}){
            std::vector<unsigned char> data(stride*count,0xff);
            for(int i=0;i<count;i++)data[i*stride]=0x47;
            assert(packet_stride(data.data(),(int)data.size())==stride);
            assert(packet_stride(data.data(),(int)data.size()-1)==0);
            data[(count-1)*stride]=0x00;
            assert(packet_stride(data.data(),(int)data.size())==0);
        }
    }
    assert(packet_stride(nullptr,188)==0);
    assert(packet_stride(nullptr,0)==0);
}
