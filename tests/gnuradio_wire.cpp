// SPDX-License-Identifier: GPL-3.0-or-later
// No GNU Radio dependency: validates independent GPLv3 wire reader.
#include "../gnuradio/wire.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
#include <string>
#include <cmath>

static void text(std::vector<uint8_t>& out,const std::string& s) {
    assert(!s.empty() && s.size()<96);
    size_t pos=out.size();out.resize(pos+2+s.size());
    rrgr::put16(out.data()+pos,static_cast<uint16_t>(s.size()));
    std::memcpy(out.data()+pos+2,s.data(),s.size());
}
static void number(std::vector<uint8_t>& out,uint32_t v) {
    size_t pos=out.size();out.resize(pos+4);
    rrgr::put32(out.data()+pos,v);
}
static void boundary(std::vector<uint8_t>& out,bool input,
                     const char *inside,const char *port,
                     const char *outside,const char *other,uint32_t type) {
    text(out,inside);text(out,port);text(out,outside);text(out,other);
    number(out,type);number(out,48000);
    number(out,input?1:0);
}
static std::vector<uint8_t> manifest() {
    std::vector<uint8_t> b(20);
    std::memcpy(b.data(),"RRGI",4);
    rrgr::put16(b.data()+4,1);
    rrgr::put32(b.data()+8,1234);
    rrgr::put16(b.data()+12,1);
    rrgr::put16(b.data()+14,0);
    rrgr::put16(b.data()+16,2);
    text(b,"demod");text(b,"gr:complex_to_mag");
    boundary(b,true,"demod","in","sdr","out",rrgr::iq_cf32);
    boundary(b,false,"demod","out","sink","in",rrgr::real_f32);
    return b;
}
int main() {
    auto packet=rrgr::encode({rrgr::data,rrgr::discontinuity,1234,128,
                              rrgr::iq_cf32,48000,999});
    auto f=rrgr::decode(packet.data(),packet.size());
    assert(f.kind==rrgr::data && f.island==1234 && f.sequence==999);
    packet[4]=2;
    try{(void)rrgr::decode(packet.data(),packet.size());assert(false);}
    catch(const std::runtime_error&) {}
    auto payload=manifest();
    auto g=rrgr::parse(payload);
    auto c=rrgr::linear(g);
    assert(c.id==1234 && c.rate==48000 && c.plugins.size()==1 &&
           c.plugins[0]=="gr:complex_to_mag");
    payload[6]=1;
    try{(void)rrgr::parse(payload);assert(false);}
    catch(const std::runtime_error&) {}
    payload=manifest();
    payload.pop_back();
    try{(void)rrgr::parse(payload);assert(false);}
    catch(const std::runtime_error&) {}
    payload=manifest();
    payload.push_back(0);
    try{(void)rrgr::parse(payload);assert(false);}
    catch(const std::runtime_error&) {}
    std::puts("PASS: standalone GNU Radio RRGR framing and RRGI manifest validation");
}
