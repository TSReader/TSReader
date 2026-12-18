/* g++ -std=c++14 -O2 Extensions/Tests/full_ts_framer_test.cpp -o framer_test && ./framer_test */
#include "../ModernSources/full_ts_framer.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <array>
using Packet = std::array<unsigned char,188>;
static Packet make_packet(unsigned int index){
    Packet p;
    for(size_t i=0;i<p.size();++i)p[i]=(unsigned char)((i+index*17)%65+0x80);
    p[0]=0x47;p[1]=(unsigned char)(index>>8);p[2]=(unsigned char)index;
    return p;
}
static std::vector<unsigned char> encode(const std::vector<Packet>& packets,unsigned stride){
    std::vector<unsigned char> data;
    for(const auto& p:packets){
        data.insert(data.end(),p.begin(),p.end());
        if(stride==204)data.insert(data.end(),16,0x55);
    }
    return data;
}
static void check(unsigned stride,const std::vector<size_t>& pieces,bool prefix){
    std::vector<Packet> expected,output;
    for(unsigned i=0;i<1000;++i)expected.push_back(make_packet(i));
    auto data=encode(expected,stride);
    if(prefix)data.insert(data.begin(),77,0x13);
    FullTsFramer f;unsigned lost=0;
    auto accept=[&](const unsigned char* p){Packet item;std::memcpy(item.data(),p,188);output.push_back(item);};
    for(size_t pos=0,i=0;pos<data.size();++i){
        size_t n=(std::min)(pieces[i%pieces.size()],data.size()-pos);
        f.feed(data.data()+pos,n,accept,[&]{++lost;});pos+=n;
    }
    assert(output==expected);
    assert(prefix?lost==1:lost==0);
}
int main(){
    for(unsigned stride:{188u,204u}){
        check(stride,{1},false);check(stride,{4096,7,111,205,65535},false);
        check(stride,{300000},true);check(stride,{1,123,128,19},true);
    }
    std::vector<Packet> a,b,output;
    for(unsigned i=0;i<20;++i)a.push_back(make_packet(i));
    for(unsigned i=20;i<40;++i)b.push_back(make_packet(i));
    auto data=encode(a,188);auto next=encode(b,204);
    data.insert(data.end(),59,0x13);data.insert(data.end(),next.begin(),next.end());
    FullTsFramer f;unsigned lost=0;
    auto accept=[&](const unsigned char* p){Packet item;std::memcpy(item.data(),p,188);output.push_back(item);};
    f.feed(data.data(),data.size(),accept,[&]{++lost;});
    assert(lost>0);assert(output.size()>=38);assert(output.back()==b.back());
    f.reset();output.clear();lost=0;
    f.feed(next.data(),next.size(),accept,[&]{++lost;});assert(output==b&&lost==0);
    puts("Full TS framing tests passed (188/204 bytes, fragmented/large callbacks, resync/reset).");
}
