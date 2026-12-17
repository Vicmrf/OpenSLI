#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

// Independent two-device implementation of Gu et al., USENIX ATC 2024,
// section 3.4, equations 3-5. All inputs are durations, never clock epochs.
enum Layout : uint32_t { Strips=0, Raster=1, Columns=2 };
struct Observation {
    uint32_t pixels=0, target=0, next=0;
    double primary=0, secondary=0, download=0, host=0, upload=0;
};
inline uint32_t proposal(uint32_t total,const Observation& o){
    if(!o.pixels||o.pixels>=total)throw std::invalid_argument("Empty partition");
    double a=o.primary/(total-o.pixels);
    double b=(o.secondary+o.download+o.host+o.upload)/o.pixels;
    if(!(a>0&&b>0&&std::isfinite(a+b)))return o.pixels;
    // (1/b) / (1/a + 1/b). Clip only to keep both devices active.
    return std::clamp(uint32_t(std::llround(total*(a/(a+b)))),1u,total-1);
}
struct Controller {
    uint32_t total, pixels;
    int streak=0;
    uint32_t width=0, units=64;
    bool chargeCopies=false;
    // The public multithreadDynamic experiment uses 128 horizontal units.
    // Round the boundary once. Give all leftover columns to the primary.
    uint32_t columnPixels(uint32_t share)const{
        return (width*share/128)*(total/width);
    }
    void columns(Observation& o){
        o.next=o.target=pixels;
        double a=o.primary/(128-units);
        double b=(o.secondary+(chargeCopies?o.download+o.host+o.upload:0.0))/units;
        if(!(a>0&&b>0&&std::isfinite(a+b)))return;
        int guest=int(128*(a/(a+b))), main=int(128*(b/(a+b)));
        uint32_t proposed=uint32_t(std::clamp(guest,1,127));
        o.target=columnPixels(proposed);
        if(std::abs(guest-int(units))>3 || std::abs(main-(128-int(units)))>3){
            units=proposed;
            pixels=o.next=o.target;
        }
    }
    void observe(Observation& o){
        if(width){columns(o);return;}
        o.target=proposal(total,o);
        int delta=int(o.target)-int(pixels);
        // OpenSLI policy: two percentage points, three consecutive same-side
        // observations, at most five percentage points of movement per update.
        int side=std::abs(delta)<=int(total/50)?0:(delta>0?1:-1);
        streak=side*streak>0?streak+side:side;
        if(std::abs(streak)>=3){
            int step=std::max(1,int(total/20));
            pixels=uint32_t(int(pixels)+std::clamp(delta,-step,step));
            streak=0;
        }
        o.next=pixels;
    }
};
inline uint64_t tickDelta(uint64_t from,uint64_t to,uint32_t bits){
    return (to-from)&(bits==64?UINT64_MAX:((uint64_t(1)<<bits)-1));
}
