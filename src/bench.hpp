#pragma once
#include "gpu.hpp"
#include "transport/probe.hpp"
#include <cmath>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <memory>
#include <filesystem>
using namespace std::chrono;
using Clock=steady_clock;
double elapsed(Clock::time_point start){return duration<double,milli>(Clock::now()-start).count();}
struct Stats {
    vector<double> ms;
    double percentile(double q)const{
        auto v=ms;sort(v.begin(),v.end());
        double i=q*(v.size()-1);
        return v[size_t(i)]+(v[size_t(ceil(i))]-v[size_t(i)])*(i-floor(i));
    }
    double med()const{return percentile(.5);}
    double tail()const{return percentile(.95);}
};
struct Diff {
    size_t bad=0,total=0,invalid=0;double mean=0;int peak=0;
    bool ok()const{return total && !invalid && bad*1000<=total && mean<=.25;}
};
// check tags independently of the tolerance for different floating point results
U expectedTag(U i,U w,U cut,Layout linear,U tick,U height=1){
    if(!cut)return 255;
    bool guest=linear==Columns?i%w>=w-cut/height:linear?i<cut:(i/w)%20<cut;
    return 1+tick%127+127*U(guest);
}
size_t invalidTags(const Pixels& p,U w,U cut,Layout linear,U tick){
    size_t bad=0;
    for(U i=0;i<p.size();i++)bad+=(p[i]>>24)!=expectedTag(i,w,cut,linear,tick,U(p.size()/w));
    return bad;
}
Diff compare(const Pixels& a,const Pixels& b,U w=1,U cut=0,Layout linear=Strips,U tick=0){
    if(a.size()!=b.size())throw runtime_error("Frame size mismatch");
    Diff r; r.total=a.size();
    for(size_t i=0;i<a.size();i++){
        int d=0;
        for(int j=0;j<24;j+=8){
            int delta=abs(int((a[i]>>j)&255)-int((b[i]>>j)&255));
            d=max(delta,d);r.mean+=delta;
        }
        r.peak=max(r.peak,d);
        if(d>3)r.bad++;
        if((b[i]>>24)!=expectedTag(U(i),w,cut,linear,tick,U(b.size()/w)))r.invalid++;
    }
    r.mean/=3.*r.total;
    return r;
}
vector<VkBufferCopy> strips(U w,U h,U k){
    vector<VkBufferCopy> v;
    for(U y=0;y<h/20;y++)v.push_back({4ull*w*y*k,4ull*w*y*20,4ull*w*k});
    return v;
}
struct Run {
    Device& main;
    Device* aux;
    U k;
    vector<VkBufferCopy> parts;
    Layout linear;
    Run(Device& a,Device* b,U share,Layout pixels=Strips):main(a),aux(b),k(share),linear(pixels){
        if(linear==Columns)parts.resize(a.h);
        else if(linear)parts={{0,0,4ull*k}};
        else parts=strips(a.w,a.h,k);
    }
    // Separate timers per device. Host assembly overlaps primary rendering.
    double frame(U tick,Observation* obs=nullptr,Controller* ctrl=nullptr){
        auto start=Clock::now();
        if(linear==Columns){
            U width=k/main.h;
            if(!width||width>=main.w||width*main.h!=k)throw runtime_error("Bad column cut");
            if(parts[0].size!=4ull*width)
                for(U y=0;y<main.h;y++)
                    parts[y]={4ull*y*width,4ull*((y+1)*main.w-width),4ull*width};
        }else if(linear)parts[0].size=4ull*k;
        if(k)aux->render(k,true,tick,linear);
        main.render(k,false,tick,linear);
        if(k){
            aux->wait();
            auto t=Clock::now();
            if(!main.imported)memcpy(main.stage.ptr,aux->stage.ptr,linear?4ull*k:main.bytes*k/20);
            if(obs)obs->host=main.imported?0.:elapsed(t);
        }
        main.wait();
        if(k){
            auto t=Clock::now();
            main.upload(parts);
            if(obs){
                obs->upload=elapsed(t);
                obs->primary=main.timings();
                obs->secondary=aux->timings(&obs->download);
                obs->pixels=k;
                if(ctrl){ctrl->observe(*obs);k=ctrl->pixels;}
                else {obs->target=proposal(main.w*main.h,*obs);obs->next=k;}
            }
        }
        return elapsed(start);
    }
    Stats sample(U n,U tick){
        Stats s;
        for(U j=0;j<n;j++) s.ms.push_back(frame(j+tick));
        return s;
    }
    Diff check(const Pixels& ref,U tick){
        // Poison both targets, so missing rows cannot inherit a good frame.
        main.clear(0);
        if(k)aux->clear(0);
        frame(tick);return compare(ref,main.snapshot(),main.w,k,linear,tick);
    }
};
struct Link {
    uint64_t bytes;
    Stats t;
    double gb()const{return bytes/(1e6*t.med());}
};
Link transfer(Device& main,Device& aux,uint64_t size,U count){
    // Device local -> coherent host mapping -> memcpy -> main device local.
    vector<VkBufferCopy> copy{{0,0,size}};
    Link r{size,{}};
    main.clear(0);
    r.t.ms.reserve(count);
    for(U j=0;j<count+2;j++){
        // Rotate the payload between trials so a stale copy cannot pass.
        const U pattern=opensli::kTransportPattern ^ j;
        aux.clear(pattern);
        auto start=Clock::now();
        aux.begin();aux.download(size,true);aux.submit();aux.wait();
        if(!main.imported)memcpy(main.stage.ptr,aux.stage.ptr,size);
        main.upload(copy);
        const double ms=elapsed(start);
        const auto p=main.snapshot();
        if(!opensli::copied_words_match(p.data(),p.size(),size,pattern))
            throw runtime_error("Transfer integrity failure");
        if(j>=2)r.t.ms.push_back(ms);
    }
    return r;
}
struct Trial {U k;Stats time;Diff diff;};
struct Results {
    U w,h,spp,n,k=0;
    string a,b;
    bool test=false,hardware=false;
    vector<Link> links;
    vector<Trial> trials;
    Stats solo,dual;
    vector<Diff> checks;
    string transport="staged",routeNote;
    string warning,policy="adaptive";
    vector<Observation> log;
    size_t liveChecks=0,liveErrors=0;
    bool audit=false;
    Layout linear()const{
        if(policy=="gvulkan"||policy=="link-columns")return Columns;
        return policy=="strips"?Strips:Raster;
    }
    double gain()const{return 100*(solo.med()/dual.med()-1);}
    bool passed()const{return !liveErrors && checks.size()==3 && all_of(checks.begin(),checks.end(),[](Diff d){return d.ok();});}
    bool wins()const{return !audit&&n>=60&&k&&hardware&&!test&&passed()&&gain()>=5.&&dual.tail()<=solo.tail();}
    string verdict()const{
        if(test||!hardware||audit)return "Functional test only";
        if(!k)return b.empty()?"Single GPU baseline":"No valid split";
        if(!passed())return "Image check failed";
        if(n<60)return "Short trial only";
        return wins()?"Split rendering leads in this scene":"Keep the primary GPU alone";
    }
};
void bmp(string path,const Pixels& p,U w,U h){
    ofstream f(path,ios::binary);
    f.exceptions(ios::failbit|ios::badbit);
    auto word=[&](U value,int n=4){for(int i=0;i<n;i++)f.put(char(value>>(i*8)));};
    f<<"BM";word(54+w*h*4);word(0);word(54);word(40);word(w);word(h);
    word(1,2);word(32,2);word(0);word(w*h*4);for(int i=0;i<4;i++)word(0);
    for(U y=h;y-->0;)for(U x=0;x<w;x++){
        U v=p[y*w+x];f.put(char(v>>16));f.put(char(v>>8));f.put(char(v));f.put(char(255));
    }
    f.close();
}
