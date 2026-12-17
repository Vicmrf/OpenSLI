#include "bench.hpp"
#include "report.hpp"
int number(string s,int lo,int hi){
    if(s.empty()||s.size()>6||s.find_first_not_of("0123456789")!=string::npos)throw runtime_error("Expected an integer");
    int x=stoi(s); if(x<lo||x>hi)throw runtime_error("Number out of range: "+s);return x;
}
int main(int argc,char** argv)try{
    U w=1280,h=720,n=60,spp=4;
    bool list=false,test=false,single=false,quick=false;
    int primary=-1,secondary=-1;
    cout<<fixed<<setprecision(3)<<unitbuf;
    for(int i=1;i<argc;i++){
        string arg=argv[i];
        auto next=[&](){if(++i>=argc)throw runtime_error("Missing value for "+arg);return string(argv[i]);};
        if(arg=="--list")list=true;
        else if(arg=="--primary")primary=number(next(),0,128);
        else if(arg=="--secondary")secondary=number(next(),0,128);
        else if(arg=="--single")single=true;
        else if(arg=="--self-test")test=true;
        else if(arg=="--quick")quick=true;
        else if(arg=="--samples")spp=number(next(),1,16);
        else if(arg=="--frames")n=number(next(),12,1000);
        else if(arg=="--height"){
            h=number(next(),720,2160);
            if(h!=720&&h!=1080&&h!=1440&&h!=2160)throw runtime_error("Choose 720, 1080, 1440 or 2160");
            w=h*16/9;
        }else if(arg=="--help"){
            cout<<"OpenSLI 0.1  |  Offscreen Vulkan benchmark\n"
                <<"  --list | --single | --self-test\n  --primary ID --secondary ID\n"
                <<"  --height 720|1080|1440|2160  --frames 12..1000  --samples 1..16\n  --quick (320x180, 12 frames, 1 sample)\n";
            return 0;
        }else throw runtime_error("Unknown option: "+arg);
    }
    if((test&&single)||((test||single)&&secondary>=0))throw runtime_error("Conflicting adapter options");
    if(quick||test){w=320;h=180;spp=1;n=12;}
    Instance inst;auto a=enumerate(inst.i);
    cout<<"\n  OpenSLI   /   0.1.0    +    Vulkan compute\n\n";
    for(size_t j=0;j<a.size();j++)cout<<"  ["<<j<<"] "<<a[j].name()<<"    "<<a[j].local/1048576<<" MiB local heap    API "<<VK_VERSION_MAJOR(a[j].prop.apiVersion)<<"."<<VK_VERSION_MINOR(a[j].prop.apiVersion)<<(a[j].gpu()?"":"   [non-hardware or virtual]")<<"\n";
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
    ifstream f("orbit.spv",ios::binary|ios::ate);
    if(!f||f.tellg()<20||f.tellg()>2000000||size_t(f.tellg())%4)throw runtime_error("Missing or damaged orbit.spv. Extract the whole folder first.");
    Pixels code(size_t(f.tellg())/4);f.seekg(0); f.read(reinterpret_cast<char*>(code.data()),code.size()*4);
    if(!f||code[0]!=0x07230203)throw runtime_error("Bad SPIR-V file");
    Results r{w,h,spp,n};r.test=test;r.a=a[primary].name();r.hardware=a[primary].gpu();
    if(secondary>=0){r.b=a[secondary].name();r.hardware=r.hardware&&a[secondary].gpu();}
    cout<<"\n  Primary    "<<r.a<<"\n  Secondary  "<<(r.b.empty()?"none":r.b)<<(test?"  [same adapter test]":"")<<"\n  Scene      "<<w<<" x "<<h<<"   "<<spp<<" samples per pixel\n";
    if(!r.hardware||test)cout<<"  Functional test only. No hardware speedup claim.\n";
    filesystem::create_directories("results");
    auto stamp=duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    string dir="results/run-"+to_string(stamp)+"/";
    if(!filesystem::create_directory(dir))throw runtime_error("Cannot create run directory");
    Device mainGPU(a[primary],w,h,spp);mainGPU.init(code);
    Run base(mainGPU,nullptr,0);
    cout<<"\n  Rendering reference and warming up...\n";
    base.sample(5,0);base.frame(0);auto ref=mainGPU.snapshot();
    if(any_of(ref.begin(),ref.end(),[](U v){return v>>24!=255;})||*min_element(ref.begin(),ref.end())==*max_element(ref.begin(),ref.end()))throw runtime_error("Empty or incomplete reference");
    bmp(dir+"reference.bmp",ref,w,h);
    r.solo=base.sample(n,20);
    cout<<"  Initial solo median   "<<r.solo.med()<<" ms\n";
    if(secondary>=0)try{
        Device guest(a[secondary],w,h,spp);guest.init(code);
        cout<<"\n  Checking host-staged transfer path...\n";
        for(auto bytes:vector<uint64_t>{4096,mainGPU.bytes/4,mainGPU.bytes}){
            auto link=transfer(mainGPU,guest,bytes,quick||test?5:17);r.links.push_back(link);
            cout<<"  "<<bytes<<" bytes    "<<link.t.med()<<" ms    "<<link.gb()<<" GB/s\n";
        }
        cout<<"\n  Calibrating secondary share...\n";
        double best=1e12;
        for(U k:{1u,2u,4u,6u,8u,10u}){
            Run mix(mainGPU,&guest,k);mix.sample(2,0);
            auto d=mix.check(ref,0);auto s=mix.sample(quick||test?3:9,3);
            cout<<"  "<<k*5<<"%    "<<s.med()<<" ms   "<<(d.ok()?"OK":"CHECK FAILED")<<"    "<<d.bad<<" outliers\n";
            r.trials.push_back({k,s,d});
            if(d.ok()&&s.med()<best){r.k=k;best=s.med();}
        }
        if(r.k){
            Run mix(mainGPU,&guest,r.k);
            for(U tick:{0u,37u,79u}){
                base.frame(tick);auto original=mainGPU.snapshot();
                r.checks.push_back(mix.check(original,tick));
                if(!tick)bmp(dir+"split.bmp",mainGPU.snapshot(),w,h);
            }
            cout<<"\n  Repeating matched trials at "<<r.k*5<<"% secondary...\n";
            Stats solo,dual;
            for(U start=0,block=0;start<n;start+=6,block++){
                auto take=[&](Run& run,Stats& timings){
                    run.frame(100+start);
                    auto s=run.sample(min(6u,n-start),100+start);
                    timings.ms.insert(timings.ms.end(),s.ms.begin(),s.ms.end());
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
    if(test&&(r.trials.size()!=6||any_of(r.trials.begin(),r.trials.end(),[](const Trial& t){return t.diff.peak!=0;})))return 3;
    return 0;
}catch(const exception& ex){cerr<<"OpenSLI: "<<ex.what()<<"\n";return 1;}
