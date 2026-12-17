#include "bench.hpp"
#include <cstdlib>
void check(bool ok){if(!ok)throw runtime_error("Test failed");}
int main(){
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
