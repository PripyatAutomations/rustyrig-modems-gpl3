// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone, RX-only GNU Radio 3.10 worker. Nothing here opens a rig,
// transmitter, device, network connection, or Python interpreter.
#include "wire.hpp"
#include <gnuradio/analog/quadrature_demod_cf.h>
#include <gnuradio/blocks/complex_to_mag.h>
#include <gnuradio/blocks/complex_to_real.h>
#include <gnuradio/blocks/multiply_const.h>
#include <gnuradio/gr_complex.h>
#include <gnuradio/io_signature.h>
#include <gnuradio/sptr_magic.h>
#include <gnuradio/sync_block.h>
#include <gnuradio/top_block.h>
#include <algorithm>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>
#include <signal.h>

namespace {
constexpr size_t max_samples=8192;  // 171 ms at 48 kHz, max 64 KiB IQ input
using namespace std::chrono_literals;

// A GNU Radio source whose samples arrive via the host's bounded RRGR DATA
// frames. GNU Radio owns its scheduler thread, never the control pipe.
class rx_source final : public gr::sync_block {
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<gr_complex> samples_;
    bool stopping_=false;
public:
    rx_source():gr::sync_block("rrgr_cf32_ingress",
        gr::io_signature::make(0,0,0),
        gr::io_signature::make(1,1,sizeof(gr_complex))) {}
    void feed(const std::vector<gr_complex>& values) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(stopping_ || samples_.size()+values.size()>max_samples)
            throw std::runtime_error("IQ input queue overflow");
        samples_.insert(samples_.end(),values.begin(),values.end());
        cv_.notify_all();
    }
    void halt() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_=true;cv_.notify_all();
    }
    int work(int wanted, gr_vector_const_void_star&,
             gr_vector_void_star& outputs) override {
        std::unique_lock<std::mutex> lock(mutex_);
        if(samples_.empty() && !stopping_)
            cv_.wait_for(lock,25ms,[&]{return stopping_ || !samples_.empty();});
        if(stopping_) return -1; // WORK_DONE
        size_t n=std::min(samples_.size(),static_cast<size_t>(wanted));
        auto *out=static_cast<gr_complex*>(outputs[0]);
        for(size_t i=0;i<n;i++){out[i]=samples_.front();samples_.pop_front();}
        return static_cast<int>(n);
    }
};
class rx_sink final : public gr::sync_block {
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<float> samples_;
    bool stopping_=false;
public:
    rx_sink():gr::sync_block("rrgr_f32_egress",
        gr::io_signature::make(1,1,sizeof(float)),
        gr::io_signature::make(0,0,0)) {}
    void halt() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_=true;cv_.notify_all();
    }
    int work(int wanted, gr_vector_const_void_star& inputs,
             gr_vector_void_star&) override {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto *in=static_cast<const float*>(inputs[0]);
        if(samples_.size()+static_cast<size_t>(wanted)>max_samples*2)
            cv_.wait_for(lock,100ms,[&]{
                return stopping_ || samples_.size()+static_cast<size_t>(wanted)<=max_samples*2;
            });
        if(stopping_) return -1;
        if(samples_.size()+static_cast<size_t>(wanted)>max_samples*2) return 0;
        for(int i=0;i<wanted;i++) samples_.push_back(in[i]);
        cv_.notify_all();
        return wanted;
    }
    std::vector<float> collect(size_t count) {
        std::unique_lock<std::mutex> lock(mutex_);
        if(!cv_.wait_for(lock,2000ms,[&]{return stopping_ || samples_.size()>=count;}))
            throw std::runtime_error("GNU Radio flowgraph output timeout");
        if(stopping_) throw std::runtime_error("GNU Radio flowgraph stopped");
        std::vector<float> out;out.reserve(count);
        for(size_t i=0;i<count;i++){out.push_back(samples_.front());samples_.pop_front();}
        cv_.notify_all();
        return out;
    }
};
class pipeline {
    rrgr::chain definition_;
    gr::top_block_sptr top_;
    std::shared_ptr<rx_source> ingress_;
    std::shared_ptr<rx_sink> egress_;
    bool active_=false;
public:
    explicit pipeline(const rrgr::chain& def):definition_(def) {
        build();
    }
    ~pipeline(){shutdown();}
    void build() {
        top_=gr::make_top_block("rrgnuradio-rx");
        ingress_=gnuradio::make_block_sptr<rx_source>();
        egress_=gnuradio::make_block_sptr<rx_sink>();
        gr::basic_block_sptr previous=ingress_;
        for(const auto& name:definition_.plugins) {
            gr::basic_block_sptr block;
            if(name=="gr:complex_to_mag")
                block=gr::blocks::complex_to_mag::make(1);
            else if(name=="gr:complex_to_real")
                block=gr::blocks::complex_to_real::make(1);
            else if(name=="gr:quadrature_demod_cf")
                block=gr::analog::quadrature_demod_cf::make(1.0f);
            else if(name=="gr:multiply_const_ff")
                block=gr::blocks::multiply_const_ff::make(1.0f);
            else throw std::runtime_error("unknown GNU Radio block");
            top_->connect(previous,0,block,0);
            previous=std::move(block);
        }
        top_->connect(previous,0,egress_,0);
    }
    void start(){if(!active_){top_->start();active_=true;}}
    void shutdown() noexcept {
        if(ingress_) ingress_->halt();
        if(egress_) egress_->halt();
        if(active_){try{top_->stop();top_->wait();}catch(...){}active_=false;}
    }
    void reset() {
        shutdown();egress_.reset();ingress_.reset();top_.reset();
        build();start();
    }
    std::vector<float> process(const std::vector<gr_complex>& input) {
        if(!active_ || input.empty() || input.size()>max_samples)
            throw std::runtime_error("IQ samples require active bounded flowgraph");
        ingress_->feed(input);
        return egress_->collect(input.size());
    }
};

void exact_read(void *dst,size_t length) {
    size_t got=0;
    while(got<length) {
        ssize_t n=::read(STDIN_FILENO,static_cast<uint8_t*>(dst)+got,length-got);
        if(n==0) throw std::runtime_error("input pipe closed");
        if(n<0){if(errno==EINTR)continue;throw std::runtime_error("input read failed");}
        got+=static_cast<size_t>(n);
    }
}
void exact_write(const void *src,size_t length) {
    size_t sent=0;
    while(sent<length) {
        ssize_t n=::write(STDOUT_FILENO,static_cast<const uint8_t*>(src)+sent,length-sent);
        if(n<0){if(errno==EINTR)continue;throw std::runtime_error("output write failed");}
        if(!n) throw std::runtime_error("output write returned zero");
        sent+=static_cast<size_t>(n);
    }
}
void reply(rrgr::frame f,const std::vector<uint8_t>& body={}) {
    f.length=static_cast<uint32_t>(body.size());
    auto header=rrgr::encode(f);
    exact_write(header.data(),header.size());
    if(!body.empty())exact_write(body.data(),body.size());
}
void notice(uint8_t kind,uint32_t island,uint64_t sequence,const std::string& msg) {
    std::string limited=msg.substr(0,512);
    std::vector<uint8_t> payload(limited.begin(),limited.end());
    rrgr::frame f{};f.kind=kind;f.island=island;f.sequence=sequence;
    reply(f,payload);
}
std::vector<gr_complex> parse_iq(const std::vector<uint8_t>& payload) {
    if(payload.empty() || payload.size()%8 ||
       payload.size()/8>max_samples) throw std::runtime_error("CF32 frame must be <=8192 IQ samples");
    std::vector<gr_complex> samples;samples.reserve(payload.size()/8);
    for(size_t i=0;i<payload.size();i+=8) {
        float re=std::bit_cast<float>(rrgr::u32(payload.data()+i));
        float im=std::bit_cast<float>(rrgr::u32(payload.data()+i+4));
        if(!std::isfinite(re) || !std::isfinite(im))
            throw std::runtime_error("non-finite IQ sample rejected");
        samples.emplace_back(re,im);
    }
    return samples;
}
std::vector<uint8_t> encode_real(const std::vector<float>& samples) {
    std::vector<uint8_t> payload(samples.size()*sizeof(float));
    for(size_t i=0;i<samples.size();i++) {
        if(!std::isfinite(samples[i]))
            throw std::runtime_error("non-finite GNU Radio output");
        rrgr::put32(payload.data()+i*4,std::bit_cast<uint32_t>(samples[i]));
    }
    return payload;
}
int serve() {
    ::signal(SIGPIPE,SIG_IGN);
    std::unique_ptr<pipeline> graph;
    rrgr::chain prepared{};
    uint64_t last_sequence=0;
    bool have_sequence=false;
    bool active=false;
    for(;;) {
        std::array<uint8_t,32> header{};
        // EOF at an RRGR boundary is a normal worker shutdown.
        ssize_t first=::read(STDIN_FILENO,header.data(),1);
        if(first==0) break;
        if(first<0){if(errno==EINTR)continue;throw std::runtime_error("input read failed");}
        exact_read(header.data()+1,31);
        const rrgr::frame f=rrgr::decode(header.data(),header.size());
        std::vector<uint8_t> body(f.length);
        if(f.length) exact_read(body.data(),body.size());
        try {
            if(f.kind==rrgr::hello) {
                notice(rrgr::capabilities,f.island,f.sequence,
                    "rrgnuradio/1 rx-only IQ=CF32LE:7 REAL=F32LE:8 "
                    "blocks=complex_to_mag,complex_to_real,quadrature_demod_cf,multiply_const_ff "
                    "max-samples=8192 linear-one-in-one-out");
            } else if(f.kind==rrgr::prepare) {
                if(active) throw std::runtime_error("STOP required before PREPARE");
                auto manifest=rrgr::parse(body);
                if(f.island!=manifest.island)
                    throw std::runtime_error("PREPARE island ID mismatch");
                auto candidate=rrgr::linear(manifest);
                auto replacement=std::make_unique<pipeline>(candidate);
                graph=std::move(replacement);
                prepared=std::move(candidate);
                have_sequence=false;
                rrgr::frame result{};result.kind=rrgr::prepared;
                result.island=f.island;result.sequence=f.sequence;
                reply(result);
            } else if(f.kind==rrgr::activate) {
                if(!graph || active || f.island!=prepared.id)
                    throw std::runtime_error("not prepared or already active");
                graph->start();active=true;
                notice(rrgr::status,f.island,f.sequence,"active");
            } else if(f.kind==rrgr::data) {
                if(!graph || !active || f.island!=prepared.id ||
                   f.type!=prepared.in_type || f.rate!=prepared.rate)
                    throw std::runtime_error("DATA island/type/rate mismatch");
                if(have_sequence && f.sequence<=last_sequence)
                    throw std::runtime_error("replayed or out-of-order IQ frame");
                const auto samples=parse_iq(body);
                if(f.flags&rrgr::discontinuity) graph->reset();
                auto encoded=encode_real(graph->process(samples));
                rrgr::frame result{};result.kind=rrgr::data;
                result.island=f.island;result.sequence=f.sequence;
                result.flags=f.flags;result.type=prepared.out_type;
                result.rate=prepared.rate;
                reply(result,encoded);
                last_sequence=f.sequence;have_sequence=true;
            } else if(f.kind==rrgr::stop) {
                if(graph)graph->shutdown();
                graph.reset();active=false;have_sequence=false;
                notice(rrgr::status,f.island,f.sequence,"stopped");
            } else if(f.kind==rrgr::heartbeat) {
                rrgr::frame result{};result.kind=rrgr::heartbeat;
                result.island=f.island;result.sequence=f.sequence;
                reply(result);
            } else {
                throw std::runtime_error("client supplied worker-only message kind");
            }
        } catch(const std::exception& ex) {
            // A failed active flowgraph must never remain half-running.
            if(active && f.kind==rrgr::data) {
                graph->shutdown();graph.reset();
                active=false;have_sequence=false;
            }
            notice(rrgr::error,f.island,f.sequence,ex.what());
        }
    }
    if(graph)graph->shutdown();
    return 0;
}
}
int main() {
    try{return serve();}
    catch(const std::exception& ex) {
        std::fprintf(stderr,"rrgnuradio: %s\n",ex.what());
        return 1;
    }
}
