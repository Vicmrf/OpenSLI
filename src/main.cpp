#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <wrl/client.h>
#include <dxgi1_4.h>
#include <d3d12.h>
#endif
#include "bench.hpp"
#include "report.hpp"
#include "player.hpp"
int number(string s,int lo,int hi){
    if(s.empty()||s.size()>6||s.find_first_not_of("0123456789")!=string::npos)throw runtime_error("Expected an integer");
    int x=stoi(s); if(x<lo||x>hi)throw runtime_error("Number out of range: "+s);return x;
}
int main(int argc,char** argv)try{
    Options viewer;
    U w=1280,h=720,n=60,spp=4;
    string policy="adaptive",transport="auto";
    bool audit=false,explicitFrames=false;
    bool list=false,test=false,single=false,quick=false;
    int primary=-1,secondary=-1;
    cout<<fixed<<setprecision(3)<<unitbuf;
    for(int i=1;i<argc;i++){
        string arg=argv[i];
        auto next=[&](){if(++i>=argc)throw runtime_error("Missing value for "+arg);return string(argv[i]);};
        if(arg=="--play"){
            viewer.mode=next();
            if(viewer.mode!="auto"&&viewer.mode!="sfr"&&viewer.mode!="afr"&&viewer.mode!="post"&&viewer.mode!="solo")
                throw runtime_error("Expected auto, sfr, afr, post or solo");
        }else if(arg=="--input"){
            viewer.inputW=number(next(),1,3840);
            viewer.inputH=number(next(),1,2160);
        }else if(arg=="--motion")viewer.motion=true;
        else if(arg=="--cut")viewer.cuts.push_back(number(next(),0,999999));
        else if(arg=="--present"){
            viewer.presenter=next();
            if(viewer.presenter!="primary"&&viewer.presenter!="secondary"&&viewer.presenter!="auto")
                throw runtime_error("Expected primary, secondary or auto");
        }else if(arg=="--scale")viewer.scale=number(next(),1,2);
        else if(arg=="--first")viewer.start=number(next(),0,999999);
        else if(arg=="--window")viewer.window=true;
        else if(arg=="--pipe")viewer.pipe=true;
        else if(arg=="--sharpen")viewer.flags|=1;
        else if(arg=="--denoise")viewer.flags|=2;
        else if(arg=="--temporal")viewer.flags|=4;
        else if(arg=="--contrast")viewer.flags|=16;
        else if(arg=="--blend")viewer.blend=true;
        else if(arg=="--transport"){
            transport=next();
            if(transport!="auto"&&transport!="staged"&&transport!="shared")throw runtime_error("Unknown transport");
        }
        else if(arg=="--adaptive")policy="adaptive";
        else if(arg=="--gvulkan")policy="gvulkan";
        else if(arg=="--link-columns")policy="link-columns";
        else if(arg=="--fixed-pixels")policy="fixed-pixels";
        else if(arg=="--strips")policy="strips";
        else if(arg=="--audit")audit=true;
        else if(arg=="--list")list=true;
        else if(arg=="--primary")primary=number(next(),0,128);
        else if(arg=="--secondary")secondary=number(next(),0,128);
        else if(arg=="--single")single=true;
        else if(arg=="--self-test")test=true;
        else if(arg=="--quick")quick=true;
        else if(arg=="--samples")spp=number(next(),1,16);
        else if(arg=="--frames"){n=number(next(),1,10000);explicitFrames=true;}
        else if(arg=="--height"){
            h=number(next(),720,2160);
            if(h!=720&&h!=1080&&h!=1440&&h!=2160)throw runtime_error("Choose 720, 1080, 1440 or 2160");
            w=h*16/9;
        }else if(arg=="--help"){
            cout<<"OpenSLI 0.3-preview |  Offscreen Vulkan benchmark\n"
                <<"  --gvulkan | --link-columns | --adaptive (default) | --fixed-pixels | --strips   [--audit]\n  --play auto|solo|sfr|afr|post [--window | --pipe] [--first N] [--frames 1..10000]\n  --scale 1|2 --sharpen --denoise --temporal --contrast --blend\n  --input W H [--motion] [--cut TICK]    --window [--present auto|primary|secondary]\n  --transport auto|staged|shared\n  --list | --single | --self-test\n  --primary ID --secondary ID\n"
                <<"  --height 720|1080|1440|2160  --frames 12..1000  --samples 1..16\n  --quick (320x180, 12 frames, 1 sample)\n";
            return 0;
        }else throw runtime_error("Unknown option: "+arg);
    }
    if(viewer.mode.empty()&&(viewer.window||viewer.pipe||viewer.effect()||viewer.start||n<12||n>1000))
        throw runtime_error("Playback options require --play. Benchmarks require 12..1000 frames");
    if(!viewer.mode.empty()&&(list||policy!="adaptive"))throw runtime_error("Use one playback mode without benchmark flags");
    if(viewer.presenter!=""&&!viewer.window)throw runtime_error("--present requires --window");
    if(viewer.window&&viewer.pipe)throw runtime_error("Choose --window or --pipe");
    if(viewer.mode.empty()&&!viewer.cuts.empty())throw runtime_error("--cut requires --play");
    if(viewer.motion&&(!viewer.inputW||!viewer.blend))throw runtime_error("--motion requires --input and --blend");
    if(viewer.inputW){
        if((viewer.mode!="solo"&&viewer.mode!="post")||quick)
            throw runtime_error("--input requires --play solo or post without --quick");
#ifdef _WIN32
        _setmode(_fileno(stdin),_O_BINARY);
#endif
    }
    if(viewer.pipe){
        cout.rdbuf(cerr.rdbuf());
#ifdef _WIN32
        _setmode(_fileno(stdout),_O_BINARY);
#endif
    }
    if((test&&single)||((test||single)&&secondary>=0))throw runtime_error("Conflicting adapter options");
    if(quick||test){w=320;h=180;spp=1;if(viewer.mode.empty()||!explicitFrames)n=12;}
    if(viewer.inputW){w=viewer.inputW;h=viewer.inputH;}
    Instance inst;auto a=enumerate(inst.i);
    cout<<"\n  OpenSLI   /   0.3-preview +    Vulkan compute\n\n";
    for(size_t j=0;j<a.size();j++)cout<<"  ["<<j<<"] "<<a[j].name()<<"    "<<a[j].local/1048576<<" MiB local heap    API "<<VK_VERSION_MAJOR(a[j].prop.apiVersion)<<"."<<VK_VERSION_MINOR(a[j].prop.apiVersion)<<(a[j].gpu()?"":"   [non-hardware or virtual]")<<"\n";
    if(list)for(size_t j=0;j<a.size();j++)
        cout<<"  ["<<j<<"] PCI "<<a[j].pci<<"   Vulkan group "<<a[j].group<<"   host import alignment "<<a[j].hostAlignment<<"   timestamp bits "<<a[j].timestampBits<<"\n";
#ifdef _WIN32
    if(list)for(size_t j=0;j<a.size();j++)
        cout<<"  ["<<j<<"] Desktop output "<<(desktopOutput(a[j])?"attached":"none detected")<<"\n";
#endif
    if(a.empty())throw runtime_error("No Vulkan compute adapters detected. Check graphics drivers.");
    if(list)return 0;
    if(max(primary,secondary)>=int(a.size()))throw runtime_error("Invalid adapter index. Try --list");
    auto choose=[&](int skip){
        int best=-1;
        for(int j=0;j<int(a.size());j++)if(j!=skip&&a[j].gpu()&&(best<0||a[j].score()>a[best].score()))best=j;
        return best;
    };
    if(primary<0){primary=choose(secondary);if(primary<0&&secondary<0)primary=0;}
    if(primary<0||primary==secondary)throw runtime_error("Choose distinct primary and secondary adapters");
    if(test)secondary=primary;
    else if(!single&&secondary<0)secondary=choose(primary);
    Pixels code=readProgram("orbit.spv");
    Results r{w,h,spp,n};r.test=test;r.policy=policy;r.audit=audit;r.a=a[primary].name();r.hardware=a[primary].gpu();
    if(secondary>=0){r.b=a[secondary].name();r.hardware=r.hardware&&a[secondary].gpu();}
    cout<<"\n  Primary    "<<r.a<<"\n  Secondary  "<<(r.b.empty()?"none":r.b)<<(test?"  [same adapter test]":"")<<"\n  Scene      "<<w<<" x "<<h<<"   "<<spp<<" samples per pixel\n";
    cout<<"  Policy     "<<policy<<"\n";
    if(!r.hardware||test||audit)cout<<"  Functional test only. No hardware speedup claim.\n";
    if(!viewer.pipe)filesystem::create_directories("results");
    auto stamp=duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    string dir="results/run-"+to_string(stamp)+"/";
    if(!viewer.pipe&&!filesystem::create_directory(dir))throw runtime_error("Cannot create run directory");
    Device mainGPU(a[primary],w,h,spp);mainGPU.init(code);
    if(!viewer.mode.empty()){
        play(viewer,r,mainGPU,secondary<0?nullptr:&a[secondary],code,dir,transport);
        return 0;
    }
    Run base(mainGPU,nullptr,0);
    cout<<"\n  Rendering reference and warming up...\n";
    base.sample(5,0);base.frame(0);auto ref=mainGPU.snapshot();
    if(any_of(ref.begin(),ref.end(),[](U v){return v>>24!=255;})||*min_element(ref.begin(),ref.end())==*max_element(ref.begin(),ref.end()))throw runtime_error("Empty or incomplete reference");
    bmp(dir+"reference.bmp",ref,w,h);
    r.solo=base.sample(n,20);
    cout<<"  Initial solo median   "<<r.solo.med()<<" ms\n";
    if(secondary>=0)try{
        Device guest(a[secondary],w,h,spp);guest.init(code);
        Bridge bridge(mainGPU,guest);
        r.routeNote=bridge.select(transport);
        r.transport=mainGPU.imported?"shared":"staged";
        cout<<"\n  Transport "<<r.transport<<"   "<<r.routeNote<<"\n";
        for(auto bytes:vector<uint64_t>{4096,mainGPU.bytes/4,mainGPU.bytes}){
            auto link=transfer(mainGPU,guest,bytes,quick||test?5:17);r.links.push_back(link);
            cout<<"  "<<bytes<<" bytes    "<<link.t.med()<<" ms    "<<link.gb()<<" GB/s\n";
        }
        cout<<"\n  Calibrating secondary share...\n";
        if(r.linear()){mainGPU.enableTiming();guest.enableTiming();}
        const U total=w*h;
        auto cut=[&](U k){return r.linear()?total*k/20:k;};
        double best=1e12;
        for(U k:{1u,2u,4u,6u,8u,10u}){
            Run mix(mainGPU,&guest,cut(k),r.linear());mix.sample(2,0);
            auto d=mix.check(ref,0);auto s=mix.sample(quick||test?3:9,3);
            cout<<"  "<<k*5<<"%    "<<s.med()<<" ms   "<<(d.ok()?"OK":"CHECK FAILED")<<"    "<<d.bad<<" outliers\n";
            r.trials.push_back({k,s,d});
            if(d.ok()&&(r.linear()!=Columns||k==10)&&s.med()<best){r.k=k;best=s.med();}
        }
        if(r.k){
            Run mix(mainGPU,&guest,cut(r.k),r.linear());
            Controller ctrl{total,mix.k};
            if(r.linear()==Columns){ctrl.width=w;ctrl.chargeCopies=policy=="link-columns";}
            r.log.reserve(n);
            for(U tick:{0u,37u,79u}){
                // Exercise non-row-aligned boundaries in the pixel modes.
                if(r.linear()==Columns)mix.k=ctrl.columnPixels(tick==0?64:tick==37?43:19);
                else if(r.linear())mix.k=tick==0?ctrl.pixels:tick==37?total/3+1:total/5-1;
                base.frame(tick);auto original=mainGPU.snapshot();
                r.checks.push_back(mix.check(original,tick));
                if(!tick)bmp(dir+"split.bmp",mainGPU.snapshot(),w,h);
            }
            mix.k=ctrl.pixels;
            cout<<"\n  Starting matched trials at "<<r.k*5<<"% secondary...\n";
            Stats solo,dual;
            for(U start=0,block=0;start<n;start+=6,block++){
                auto take=[&](Run& run,Stats& timings){
                    run.frame(99+start);
                    U count=min(6u,n-start);
                    for(U j=0;j<count;j++){
                        U tick=100+start+j, actual=run.k;
                        if(actual&&r.linear()){
                            r.log.emplace_back();
                            timings.ms.push_back(run.frame(tick,&r.log.back(),
                                policy=="fixed-pixels"?nullptr:&ctrl));
                        }else timings.ms.push_back(run.frame(tick));
                        if(actual&&(audit||j+1==count)){
                            auto p=mainGPU.snapshot();
                            r.liveErrors+=invalidTags(p,w,actual,r.linear(),tick);
                            r.liveChecks++;
                            if(audit){
                                base.frame(tick);
                                if(!compare(mainGPU.snapshot(),p,w,actual,r.linear(),tick).ok())
                                    throw runtime_error("Audit mismatch at tick "+to_string(tick));
                            }
                        }
                    }
                };
                if(block%2){take(mix,dual);take(base,solo);}
                else{take(base,solo);take(mix,dual);}
            }
            r.solo=solo;r.dual=dual;
            cout<<"  Solo  "<<solo.med()<<" ms    Split  "<<dual.med()<<" ms\n";
        }
    }catch(const exception& ex){
        r.warning=ex.what();r.k=0;cerr<<"  Secondary test stopped: "<<r.warning<<"\n";
    }
    writeReport(dir,r);
    ofstream latest("results/latest.html");
    latest.exceptions(ios::failbit|ios::badbit);
    string relative=dir.substr(8)+"report.html";
    latest<<"<!doctype html><meta charset='utf-8'><title>OpenSLI</title><meta http-equiv='refresh' content='0;url="<<relative<<"'><a href='"<<relative<<"'>Open report</a>";
    latest.close();
    cout<<"\n  "<<r.verdict()<<"\n  Report: "<<dir<<"report.html\n";
    if(!r.warning.empty()||(!r.b.empty()&&!r.passed()))return 2;
    if(test&&(r.trials.size()!=6||any_of(r.trials.begin(),r.trials.end(),[](const Trial& t){return !t.diff.ok()||t.diff.peak!=0;})))return 3;
    return 0;
}catch(const exception& ex){cerr<<"OpenSLI: "<<ex.what()<<"\n";return 1;}
