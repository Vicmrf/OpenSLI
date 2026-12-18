#include "bench.hpp"
#include <cstdlib>
void check(bool ok){if(!ok)throw runtime_error("Test failed");}
int main(){
    check(tickDelta(0xffffffffu,2,32)==3&&tickDelta(UINT64_MAX-1,1,64)==3);
    Observation o{500,0,0,1.,1.,0.,0.,0.};
    check(proposal(1000,o)==500);
    o.download=1;o.host=.5;o.upload=.5;
    check(proposal(1000,o)==250);
    Controller c{1000,500};
    c.observe(o);c.observe(o);check(c.pixels==500);
    o.primary=3;c.observe(o);check(c.streak==0);
    o.primary=1;c.observe(o);c.observe(o);c.observe(o);check(c.pixels==450);
    for(int step=0;step<30;step++){
        Observation t{c.pixels,0,0,(1000-c.pixels)*.01,c.pixels*.03};
        c.observe(t);
    }
    check(c.pixels==250);
    for(int step=0;step<30;step++){
        Observation t{c.pixels,0,0,(1000-c.pixels)*.01,c.pixels*.01};
        c.observe(t);
    }
    check(c.pixels==500);
    o.primary=0;check(proposal(1000,o)==o.pixels);
    o.primary=1;o.upload=1e9;check(proposal(1000,o)==1);
    Controller grid{1280*720,640*720};
    grid.width=1280;
    Observation g{grid.pixels,0,0,1.,1.,1.,0.,0.};
    grid.observe(g);check(grid.units==64);
    grid.chargeCopies=true;grid.observe(g);
    check(grid.units==42&&g.next==420*720);
    for(U w:{320u,1280u,1920u,2560u,3840u}){
        U h=w*9/16;
        Controller q{w*h,w*h/2};q.width=w;
        for(U k=1;k<128;k++){
            U pixels=q.columnPixels(k);
            check(pixels>0&&pixels<w*h&&pixels%h==0);
            U edge=w-pixels/h;
            check(expectedTag(edge-1,w,pixels,Columns,0,h)==1);
            check(expectedTag(edge,w,pixels,Columns,0,h)==128);
        }
    }
    // Exercise a blank patch small enough to pass the old aggregate budget.
    Pixels clean(1280*720,0xff101010),fault=clean;
    for(U y=0;y<20;y++)fill_n(fault.begin()+y*1280,20,0u);
    auto patch=compare(clean,fault);
    check(!patch.ok()&&patch.invalid==400&&patch.mean<=.25&&patch.bad*1000<=patch.total);
    for(Layout linear:{Raster,Strips}){
        U split=linear?46081:1;
        for(U i=0;i<fault.size();i++)fault[i]=0x101010|(expectedTag(i,1280,split,linear,37)<<24);
        check(compare(clean,fault,1280,split,linear,37).ok());
        fault[0]-=1u<<24;
        check(!compare(clean,fault,1280,split,linear,37).ok());
    }
    cout<<"PASS: latency model, response, clock wrap, corruption and frame identity\n";
    // Verify compact guest offsets and primary coverage at every resolution.
    for(U h:{180u,720u,1080u,1440u,2160u})for(U k=1;k<=10;k++){
        U w=h*16/9;
        vector<int> count(h);
        for(U j=0;j<h/20*(20-k);j++)count.at(j/(20-k)*20+j%(20-k)+k)++;
        uint64_t offset=0;
        for(auto p:strips(w,h,k)){
            check(p.srcOffset==offset&&p.size==4*w*k);offset+=p.size;
            for(U j=0;j<k;j++)count.at(p.dstOffset/(4*w)+j)++;
        }
        check(offset==4ull*w*h*k/20&&all_of(count.begin(),count.end(),[](int c){return c==1;}));
    }
    Stats s{{3,2,4,1}};check(s.med()==2.5&&abs(s.tail()-3.85)<1.e-8);
    Pixels a(10000,0xff112233),b=a;
    check(compare(a,b).ok());b[0]^=1;check(compare(a,b).ok());
    fill(b.begin(),b.begin()+100,0u);check(!compare(a,b).ok());
    Results r{1280,720,4,60};r.k=4;r.hardware=true;
    r.checks.assign(3,compare(a,a));r.solo.ms={10,10,10};r.dual.ms={9,9,9};
    check(r.wins());r.dual.ms[2]=13;check(!r.wins());
    r.dual.ms[2]=9;r.test=true;check(!r.wins());r.test=false;
    r.n=12;check(!r.wins());r.n=60;r.checks[2]=compare(a,b);check(!r.wins());
    cout<<"PASS: 50 layouts, percentiles, corruption and decision rules\n";
}
