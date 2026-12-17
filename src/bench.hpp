#pragma once
#include "gpu.hpp"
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
    size_t bad=0,total=0;double mean=0;int peak=0;
    bool ok()const{return total && bad*1000<=total && mean<=.25;}
};
Diff compare(const Pixels& a,const Pixels& b){
    if(a.size()!=b.size())throw runtime_error("Frame size mismatch");
    Diff r; r.total=a.size();
    for(size_t i=0;i<a.size();i++){
        int d=0;
        for(int j=0;j<24;j+=8){
            int delta=abs(int((a[i]>>j)&255)-int((b[i]>>j)&255));
            d=max(delta,d);r.mean+=delta;
        }
        r.peak=max(r.peak,d);
        if(d>3 || (b[i]>>24)!=255)r.bad++;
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
    Run(Device& a,Device* b,U share):main(a),aux(b),k(share),parts(strips(a.w,a.h,k)){}
    // Both submissions are in flight before the first wait. The CPU copies
    // the guest rows while the main GPU can still be working.
    double frame(U tick){
        auto start=Clock::now();
        if(k)aux->render(k,true,tick);
        main.render(k,false,tick);
        if(k){
            aux->wait();
            memcpy(main.stage.ptr,aux->stage.ptr,main.bytes*k/20);
        }
        main.wait();
        if(k)main.upload(parts);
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
        frame(tick);return compare(ref,main.snapshot());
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
    aux.clear(0xffbc5371);main.clear(0);
    for(U j=0;j<count+2;j++){
        auto start=Clock::now();
        aux.begin();aux.download(size);aux.submit();aux.wait();
        memcpy(main.stage.ptr,aux.stage.ptr,size);
        main.upload(copy);
        if(j>=2)r.t.ms.push_back(elapsed(start));
    }
    auto p=main.snapshot();
    for(size_t j=0;j<p.size();j++)
        if(p[j]!=(j<size/4?0xffbc5371u:0u))throw runtime_error("Transfer integrity failure");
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
    string warning;
    double gain()const{return 100*(solo.med()/dual.med()-1);}
    bool passed()const{return checks.size()==3 && all_of(checks.begin(),checks.end(),[](Diff d){return d.ok();});}
    bool wins()const{return n>=60&&k&&hardware&&!test&&passed()&&gain()>=5.&&dual.tail()<=solo.tail();}
    string verdict()const{
        if(test||!hardware)return "Functional test only";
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
