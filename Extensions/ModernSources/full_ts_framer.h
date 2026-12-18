#pragma once
/* The StreamReader callback is a byte stream, not a UDP datagram.
   Synchronize across callback boundaries; strip 204-byte RS tails. */
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <algorithm>
class FullTsFramer {
    static constexpr size_t Capacity=65536+3*204;
    unsigned char buffer_[Capacity];
    size_t used_=0;
    unsigned stride_=0;
    bool reportedLoss_=false;
    template<class Packet,class Loss> void consume(Packet& packet, Loss& loss) {
        size_t pos=0;
        while(pos<used_) {
            if(!stride_) {
                // Three sync bytes distinguish packet framing from payload.
                size_t found=used_;
                unsigned stride=0;
                for(size_t i=pos;i+2*188<used_;++i) {
                    if(buffer_[i]!=0x47) continue;
                    if(buffer_[i+188]==0x47 && buffer_[i+2*188]==0x47) {
                        found=i;stride=188;break;
                    }
                    if(i+2*204<used_ && buffer_[i+204]==0x47 && buffer_[i+2*204]==0x47) {
                        found=i;stride=204;break;
                    }
                }
                if(!stride) {
                    // Retain every possible start whose third sync is not yet
                    // available, including fragments of 204-byte packets.
                    if(used_-pos>2*204) {
                        pos=used_-2*204;
                        if(!reportedLoss_) {loss();reportedLoss_=true;}
                    }
                    break;
                }
                if(found!=pos && !reportedLoss_) loss();
                pos=found;stride_=stride;reportedLoss_=false;
            }
            if(used_-pos<stride_) break;
            if(buffer_[pos]!=0x47 ||
               (used_-pos>stride_ && buffer_[pos+stride_]!=0x47)) {
                if(!reportedLoss_) {loss();reportedLoss_=true;}
                stride_=0;++pos;continue;
            }
            packet(buffer_+pos);
            pos+=stride_;
        }
        if(pos) {
            used_-=pos;
            if(used_) std::memmove(buffer_,buffer_+pos,used_);
        }
    }
public:
    void reset(){used_=0;stride_=0;reportedLoss_=false;}
    template<class Packet,class Loss> void feed(const unsigned char* data,size_t n,Packet packet,Loss loss){
        if(!data || !n)return;
        while(n){
            const size_t count=(std::min)(n,Capacity-used_);
            if(!count){reset();loss();continue;} // defensive bounded recovery
            std::memcpy(buffer_+used_,data,count);used_+=count;
            data+=count;n-=count;
            consume(packet,loss);
        }
    }
};
