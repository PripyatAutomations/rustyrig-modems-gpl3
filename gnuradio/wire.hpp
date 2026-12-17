// SPDX-License-Identifier: GPL-3.0-or-later
// Independent RRGR v1 reader. This program intentionally does not link or
// include GPL-2-only librustyrig: its wire format is a published protocol.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>
#include <utility>

namespace rrgr {
constexpr uint32_t max_payload = 4u * 1024u * 1024u;
constexpr uint8_t hello=1, capabilities=2, prepare=3, prepared=4,
                  activate=5, stop=6, data=7, status=8, error=9, heartbeat=10;
constexpr uint8_t discontinuity=1;
constexpr uint32_t iq_cf32=7, real_f32=8;
struct frame {
    uint8_t kind=0, flags=0;
    uint32_t island=0, length=0, type=0, rate=0;
    uint64_t sequence=0;
};
inline uint16_t u16(const uint8_t *p) {
    return uint16_t(p[0]) | (uint16_t(p[1])<<8);
}
inline uint32_t u32(const uint8_t *p) {
    uint32_t n=0; for(unsigned i=0;i<4;i++) n|=uint32_t(p[i])<<(8*i);return n;
}
inline uint64_t u64(const uint8_t *p) {
    uint64_t n=0; for(unsigned i=0;i<8;i++) n|=uint64_t(p[i])<<(8*i);return n;
}
inline void put16(uint8_t *p,uint16_t n) {
    for(unsigned i=0;i<2;i++) p[i]=uint8_t(n>>(8*i));
}
inline void put32(uint8_t *p,uint32_t n) {
    for(unsigned i=0;i<4;i++) p[i]=uint8_t(n>>(8*i));
}
inline void put64(uint8_t *p,uint64_t n) {
    for(unsigned i=0;i<8;i++) p[i]=uint8_t(n>>(8*i));
}
inline bool valid(frame f) {
    if(f.kind<hello || f.kind>heartbeat || f.length>max_payload) return false;
    if(f.kind==data)
        return f.flags<=discontinuity && f.type && f.rate && f.length;
    if(f.flags || f.type || f.rate) return false;
    if((f.kind==hello || f.kind==activate || f.kind==stop ||
        f.kind==heartbeat) && f.length) return false;
    return f.kind!=prepare || f.length;
}
inline frame decode(const uint8_t *p,size_t n) {
    if(n<32 || memcmp(p,"RRGR",4) || u16(p+4)!=1)
        throw std::runtime_error("bad RRGR header or protocol version");
    frame f{p[6],p[7],u32(p+8),u32(p+12),u32(p+24),u32(p+28),u64(p+16)};
    if(!valid(f)) throw std::runtime_error("invalid RRGR frame");
    return f;
}
inline std::array<uint8_t,32> encode(frame f) {
    if(!valid(f)) throw std::runtime_error("invalid RRGR outgoing frame");
    std::array<uint8_t,32> p{};
    memcpy(p.data(),"RRGR",4);put16(p.data()+4,1);
    p[6]=f.kind;p[7]=f.flags;
    put32(p.data()+8,f.island);put32(p.data()+12,f.length);
    put64(p.data()+16,f.sequence);put32(p.data()+24,f.type);
    put32(p.data()+28,f.rate);
    return p;
}
struct node {std::string path,plugin;};
struct edge {std::string source,output,target,input;uint32_t type=0,rate=0;};
struct boundary {
    std::string inside,port,outside,other;uint32_t type=0,rate=0;
    bool input=false;
};
struct manifest {
    uint32_t island=0;
    std::vector<node> nodes;
    std::vector<edge> edges;
    std::vector<boundary> boundaries;
};
struct reader {
    const uint8_t *p;size_t left;
    explicit reader(const std::vector<uint8_t>& b):p(b.data()),left(b.size()) {}
    void require(size_t n) {
        if(n>left) throw std::runtime_error("truncated manifest");
    }
    const uint8_t *take(size_t n) {
        require(n);auto b=p;p+=n;left-=n;return b;
    }
    uint16_t n16(){return u16(take(2));}
    uint32_t n32(){return u32(take(4));}
    std::string name(size_t limit) {
        size_t n=n16();if(!n || n>=limit) throw std::runtime_error("invalid identifier length");
        const auto *b=take(n);
        for(size_t i=0;i<n;i++) if(b[i]<0x21 || b[i]>0x7e)
            throw std::runtime_error("invalid identifier character");
        return std::string(reinterpret_cast<const char*>(b),n);
    }
};
inline manifest parse(const std::vector<uint8_t>& b) {
    if(b.size()<20 || b.size()>max_payload) throw std::runtime_error("invalid manifest size");
    reader r(b);
    if(memcmp(r.take(4),"RRGI",4) || r.n16()!=1 || r.n16())
        throw std::runtime_error("unsupported manifest format");
    manifest m;m.island=r.n32();
    auto nodes=r.n16(),edges=r.n16(),boundaries=r.n16();
    if(r.n16() || !nodes || nodes>256 || edges>4096 || boundaries>4096)
        throw std::runtime_error("manifest counts or reserved bytes invalid");
    std::unordered_set<std::string> identities;
    for(unsigned i=0;i<nodes;i++){
        node n{r.name(384),r.name(160)};
        if(n.plugin.rfind("gr:",0)!=0 || !identities.insert(n.path).second)
            throw std::runtime_error("duplicate node or non-GNU-Radio plugin");
        m.nodes.push_back(std::move(n));
    }
    for(unsigned i=0;i<edges;i++){
        edge e{r.name(384),r.name(96),r.name(384),r.name(96),r.n32(),r.n32()};
        if(!e.type || !e.rate || !identities.count(e.source) || !identities.count(e.target))
            throw std::runtime_error("invalid typed internal edge");
        m.edges.push_back(std::move(e));
    }
    for(unsigned i=0;i<boundaries;i++){
        boundary e{r.name(384),r.name(96),r.name(384),r.name(96),r.n32(),r.n32()};
        auto flags=r.take(4);
        if(!e.type || !e.rate || !identities.count(e.inside) ||
           flags[0]>1 || flags[1] || flags[2] || flags[3])
            throw std::runtime_error("invalid island I/O boundary");
        e.input=flags[0]!=0;
        m.boundaries.push_back(std::move(e));
    }
    if(r.left) throw std::runtime_error("trailing island manifest data");
    return m;
}
// Initial backend: ONE 1:1-clock receive-only CF32 -> F32 chain. The
// compiler's island inventory may be more expressive than this backend.
struct chain {
    uint32_t id=0,rate=0,in_type=0,out_type=0;
    std::vector<std::string> plugins;
};
inline chain linear(const manifest& m) {
    const boundary *in=nullptr,*out=nullptr;
    for(const auto& b:m.boundaries) {
        if(b.input){if(in) throw std::runtime_error("multiple ingress streams unsupported");in=&b;}
        else {if(out) throw std::runtime_error("multiple egress streams unsupported");out=&b;}
    }
    if(!in || !out || in->type!=iq_cf32 || out->type!=real_f32 ||
       !in->rate || in->rate!=out->rate || in->rate>4000000)
        throw std::runtime_error("first worker requires CF32 IQ input and F32 REAL output, same clock");
    chain c;c.id=m.island;c.rate=in->rate;c.in_type=in->type;c.out_type=out->type;
    std::string current=in->inside;
    uint32_t current_type=iq_cf32;
    std::unordered_set<std::string> seen;
    for(;;) {
        if(!seen.insert(current).second) throw std::runtime_error("cycle in island");
        const node *n=nullptr;
        for(const auto& node:m.nodes) if(node.path==current) {n=&node;break;}
        if(!n) throw std::runtime_error("island node not found");
        if(n->plugin=="gr:complex_to_mag" || n->plugin=="gr:complex_to_real" ||
           n->plugin=="gr:quadrature_demod_cf") {
            if(current_type!=iq_cf32) throw std::runtime_error("expected IQ stream");
            current_type=real_f32;
        } else if(n->plugin=="gr:multiply_const_ff") {
            if(current_type!=real_f32) throw std::runtime_error("expected REAL stream");
        } else {
            throw std::runtime_error("GNU Radio primitive not in worker allowlist: "+n->plugin);
        }
        c.plugins.push_back(n->plugin);
        const edge *next=nullptr;
        for(const auto& e:m.edges) if(e.source==current) {
            if(next) throw std::runtime_error("fan-out unsupported");
            next=&e;
        }
        if(!next) {
            if(out->inside!=current || out->port!="out" ||
               out->type!=current_type) throw std::runtime_error("output binding mismatch");
            break;
        }
        if(next->output!="out" || next->input!="in" || next->rate!=c.rate ||
           next->type!=current_type)
            throw std::runtime_error("internal wire type/rate mismatch");
        current=next->target;
    }
    if(seen.size()!=m.nodes.size() || m.edges.size()+1!=m.nodes.size() ||
       in->port!="in") throw std::runtime_error("disconnected or malformed linear island");
    return c;
}
}
