#pragma once
#include "bridge.hpp"
#include "display.hpp"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

struct Options {
    string mode,presenter;
    U inputW=0,inputH=0;
    bool motion=false;
    vector<U> cuts;
    U scale=1,flags=0,start=0;
    bool blend=false,window=false,pipe=false;
    bool effect()const{return flags||blend||scale>1||mode=="post";}
};
inline Pixels readProgram(const string& path){
    ifstream file(path,ios::binary|ios::ate);
    if(!file||file.tellg()<20||file.tellg()>2000000||size_t(file.tellg())%4)
        throw runtime_error("Missing or damaged "+path);
    Pixels code(size_t(file.tellg())/4);file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()),code.size()*4);
    if(!file||code[0]!=0x07230203)throw runtime_error("Bad shader "+path);
    return code;
}
struct FrameSink {
    Options opt;
    Display viewer;
    ofstream timeline;
    string folder;
    U width,height,next;
    bool hasPrior=false,midpoint=false;
    Clock::time_point last=Clock::now();
    FrameSink(Options o,string dir,Device& main,const Adapter* second):opt(o),folder(dir),width(main.w*o.scale),
        height(main.h*o.scale),next(o.start){
        if(opt.window){
            const bool helper=second&&desktopOutput(*second);
            if(opt.presenter=="secondary"&&!helper)
                throw runtime_error("No desktop display attached to secondary");
            const auto& target=helper&&opt.presenter!="primary"?*second:main.a;
            cerr<<"D3D12 presenter "<<target.name()<<" (host upload)\n";
            viewer.open(width,height,target);
        }
        if(!opt.pipe){
            timeline.exceptions(ios::badbit|ios::failbit);
            timeline.open(dir+"timeline.csv");
            timeline<<"tick,kind,source,submit_to_output_ms,output_interval_ms,secondary_pixels\n";
        }
    }
    bool output(Pixels img,U tick,bool mid,string owner,Clock::time_point start,U guest){
        if(tick!=next||img.size()!=size_t(width)*height||(mid&&midpoint)||
           (mid&&(!hasPrior||!opt.blend)))throw runtime_error("Frame order violation");
        for(auto& v:img)v|=0xff000000u;
        if(opt.pipe){
            if(fwrite(img.data(),4,img.size(),stdout)!=img.size())throw runtime_error("Stream closed");
        }else if(!hasPrior)bmp(folder+"first.bmp",img,width,height);
        if(opt.window&&!viewer.show(img))return false;
        if(!opt.pipe)timeline<<tick<<","<<(mid?"blend":"native")<<","<<owner<<","
            <<elapsed(start)<<","<<(hasPrior?elapsed(last):0.)<<","<<guest<<"\n";
        last=Clock::now();
        if(mid)midpoint=true;
        else{hasPrior=true;midpoint=false;next++;}
        return true;
    }

};

struct Filter {
    Device gpu;
    U scale;
    Filter(const Adapter& adapter,U w,U h,U s,bool motion):gpu(adapter,w*s,h*s,1),scale(s){
        gpu.historyBytes=(motion?12ull:8ull)*w*h;
        if(motion)gpu.extraStage=4ull*w*h;
        gpu.init(readProgram("post.spv"));
    }
    Pixels run(const Pixels& frame,U tick,U flags,bool first,const Pixels& vectors){
        gpu.post(frame,scale,flags,tick,first,vectors);
        auto result=gpu.collect();
        U tag=1+tick%127+((flags&8)?127:0);
        for(auto& p:result){
            if((p>>24)!=tag)throw runtime_error("Post identity error");
            p|=0xff000000u;
        }
        return result;
    }
};

inline void play(Options o,Results& r,Device& main,const Adapter* second,const Pixels& code,
                 const string& dir,const string& route){
    if(o.mode=="auto"&&!second)o.mode="solo";
    if(o.mode!="solo"&&!second)throw runtime_error("Select a second device or use --self-test");
    if(o.mode=="post"&&!o.flags&&!o.blend&&o.scale==1)o.flags=1;
    if(o.scale==2&&(r.h>1080||r.w>1920))throw runtime_error("Scaled output limited to 4K");
    if(!o.pipe)filesystem::create_directories(dir);
    FrameSink sink(o,dir,main,second);
    unique_ptr<Device> other;
    unique_ptr<Bridge> bridge;
    if(o.mode=="sfr"||o.mode=="afr"||o.mode=="auto"){
        other=make_unique<Device>(*second,r.w,r.h,r.spp);other->init(code);
    }
    U total=r.w*r.h;
    Controller ctrl{total,total/5};
    Run mix(main,other.get(),ctrl.pixels,Raster),base(main,nullptr,0);
    if(o.mode=="sfr"||o.mode=="auto"){
        try{
            bridge=make_unique<Bridge>(main,*other);
            auto reason=bridge->select(route);
            cerr<<"Transport "<<(main.imported?"shared":"staged")<<" | "<<reason<<"\n";
            main.enableTiming();other->enableTiming();
            base.frame(0);
            if(!mix.check(main.snapshot(),0).ok())throw runtime_error("SFR preflight failed");
        }catch(const exception& ex){
            if(o.mode!="auto"||route=="shared")throw;
            cerr<<"SFR unavailable. "<<ex.what()<<"\n";
            o.mode="solo";
        }
    }
    if(o.mode=="auto"){
        Stats a,b;
        for(U j=0;j<24;j++){
            Observation obs;
            auto solo=[&]{a.ms.push_back(base.frame(j));};
            auto split=[&]{b.ms.push_back(mix.frame(j,&obs,&ctrl));};
            if(j%2){split();solo();}else{solo();split();}
        }
        o.mode=a.med()>=1.05*b.med()&&b.tail()<=a.tail()?"sfr":"solo";
        cerr<<"Pilot only. Solo "<<a.med()<<" ms, SFR "<<b.med()<<" ms\n";
    }
    bool post=o.mode=="post";
    unique_ptr<Filter> filter,reference;
    if(o.effect()){
        filter=make_unique<Filter>(post?*second:main.a,r.w,r.h,o.scale,o.motion);
        if(r.audit)reference=make_unique<Filter>(main.a,r.w,r.h,o.scale,o.motion);
    }
    cerr<<"Player "<<o.mode<<" | "<<sink.width<<" x "<<sink.height<<" | "
        <<(post?"helper post":"primary output")<<" | "<<(r.audit?"audited":"tags only")<<"\n";
    U blends=0;
    Pixels vectors(o.motion?total:0);
    auto emit=[&](Pixels frame,U tick,string owner,Clock::time_point start,U secondaryPixels=0){
        if(o.window&&!sink.viewer.poll())return false;
        const bool changed=o.window&&sink.viewer.resetHistory();
        const bool first=tick==o.start||changed||find(o.cuts.begin(),o.cuts.end(),tick)!=o.cuts.end();
        Pixels expected;
        if(r.audit){
            if(o.inputW)expected=frame;else{base.frame(tick);expected=main.snapshot();}
            if(!compare(expected,frame).ok())throw runtime_error("RGB mismatch at "+to_string(tick));
        }
        if(filter){
            auto process=[&](bool mid){
                U flags=o.flags|(mid?8u:0u)|(o.motion?32u:0u);
                auto out=filter->run(frame,tick,flags,first,vectors);
                if(r.audit){
                    auto ref=reference->run(expected,tick,flags,first,vectors);
                    if(!compare(ref,out).ok())throw runtime_error("Post mismatch at "+to_string(tick));
                }
                return sink.output(std::move(out),tick,mid,owner,start,secondaryPixels);
            };
            if(o.blend&&!first){
                if(!process(true))return false;
                blends++;
            }
            return process(false);
        }
        return sink.output(std::move(frame),tick,false,owner,start,secondaryPixels);
    };
    // Keep a single chronological history. Both independent AFR frames are in
    // flight before waiting on either, and a completed guest cannot overtake.
    auto readFrame=[&](Device& d,U tick){
        d.wait();auto frame=d.snapshot();
        for(auto& v:frame){
            if((v>>24)!=1+tick%127)throw runtime_error("Stale native frame");
            v|=0xff000000u;
        }
        return frame;
    };
    auto began=Clock::now();
    if(o.inputW){
        auto readPlane=[](Pixels& pixels){
            if(fread(pixels.data(),4,pixels.size(),stdin)!=pixels.size())
                throw runtime_error("Incomplete input plane");
        };
        for(U i=0;i<r.n;i++){
            Pixels frame(total);
            readPlane(frame);
            if(o.motion)readPlane(vectors);
            for(auto& px:frame)px|=0xff000000u;
            if(!emit(std::move(frame),o.start+i,post?"input-helper":"input-primary",
                     Clock::now(),post?total:0))break;
        }
    }else if(o.mode=="afr"){
        for(U i=0;i<r.n;i+=2){
            U tick=o.start+i;
            auto t=Clock::now();
            main.render(0,false,tick,Raster);
            if(i+1<r.n)other->render(0,false,tick+1,Raster);
            if(!emit(readFrame(main,tick),tick,"primary",t))break;
            if(i+1<r.n&&!emit(readFrame(*other,tick+1),tick+1,"helper",t,total))break;
        }
    }else if(o.mode=="sfr"){
        for(U i=0;i<r.n;i++){
            U tick=o.start+i,k=mix.k;
            auto t=Clock::now();
            Observation obs;mix.frame(tick,&obs,&ctrl);
            auto frame=main.snapshot();
            if(invalidTags(frame,r.w,k,Raster,tick))throw runtime_error("SFR identity error");
            for(auto& v:frame)v|=0xff000000u;
            if(!emit(std::move(frame),tick,"split",t,k))break;
        }
    }else{
        auto t=Clock::now();
        main.render(0,false,o.start,Raster);
        for(U i=0;i<r.n;i++){
            U tick=o.start+i;
            auto img=readFrame(main,tick);
            auto next=Clock::now();
            bool more=i+1<r.n;
            // Readback completes before primary storage can be reused. The
            // next independent render overlaps post work and presentation.
            if(more&&!r.audit)main.render(0,false,tick+1,Raster);
            if(!emit(std::move(img),tick,post?"helper-post":"primary",t,post?total:0))break;
            if(more&&r.audit){next=Clock::now();main.render(0,false,tick+1,Raster);}
            t=next;
        }
    }
    if(o.pipe&&fflush(stdout))throw runtime_error("Stream write failed");
    cerr<<"Completed "<<sink.next-o.start<<" native, "<<blends<<" blended in "<<elapsed(began)<<" ms\n";
    if(!o.pipe)cerr<<"Timeline "<<dir<<"timeline.csv\n";
}
