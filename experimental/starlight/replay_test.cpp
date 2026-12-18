#include "lighting_replay.hpp"
#include <iostream>
#include <limits>
using namespace lighting_replay;

static int checks=0;
#define CHECK(x) do { ++checks; if (!(x)) {std::cerr<<"Failed line "<<__LINE__<<": "<<#x<<'\n';return 1;} } while(false)

static void warm(Replay& r, int count=20) {
    for (int i=0;i<count;++i) r.observe_fixture(0.5,1,0.5);
}
static Request make_request(const Replay& r,int id) {
    Request q{};
    q.scene=7; q.epoch=r.epoch(); q.frame=id; q.count=2;
    q.entries[0]={23,{0,0,0},{0,1,0}};
    q.entries[1]={42,{2,0,0},{0,1,0}};
    return q;
}
// Analytic test scene. One visibility ray per point along the normal.
// A unit sphere centered at (0, 2, 0) hides the sky from the first query.
static Reply sky(const Request& q) {
    Reply b{};
    b.frame=q.frame; b.epoch=q.epoch; b.scene=q.scene; b.count=q.count;
    for (std::size_t i=0;i<q.count;++i) {
        auto o=q.entries[i].position;
        o[1]-=2;
        double m=0,d=0;
        for (int k=0;k<3;++k) {
            m+=o[k]*q.entries[i].normal[k];
            d+=o[k]*o[k];
        }
        const float L=(m<0 && m*m>=d-1)?0.f:1.f;
        b.entries[i]={q.entries[i].key,{L,L,L},1,q.scene};
    }
    return b;
}
int main() {
    Replay r; r.reset(7);
    auto q=make_request(r,0);
    warm(r,19);
    CHECK(!r.submit(q,0,10,5));
    warm(r,1);
    q.frame=1;
    CHECK(!r.submit(q,0,10,3.14)); // estimate 3, must beat by 5 percent
    q.frame=2;
    CHECK(!r.submit(q,0,2.99,5));
    q.frame=3;
    CHECK(!r.submit(q,0,10,5,{95,100,200}));
    CHECK(!r.submit(q,0,10,5,{100,95,200}));
    CHECK(!r.submit(q,0,10,5,{100,100,191}));
    auto bad=q;
    bad.count=capacity+1; CHECK(!r.submit(bad,0,10,5));
    bad.count=0; CHECK(!r.submit(bad,0,10,5));
    bad=q; bad.entries[1].key=23; CHECK(!r.submit(bad,0,10,5));
    bad=q; bad.entries[0].normal={}; CHECK(!r.submit(bad,0,10,5));
    CHECK(r.submit(q,0,10,5,{96,96,192}));
    CHECK(!r.submit(make_request(r,4),0,10,5));
    auto b=sky(q), other=b;
    other.frame=4; CHECK(r.receive(other,4,1)==Outcome::Ignore && r.pending());
    other=b; other.scene=6; CHECK(r.receive(other,4,1)==Outcome::Ignore && r.pending());
    CHECK(r.receive(b,4,3)==Outcome::Ready);
    CHECK(r.receive(b,4,3)==Outcome::Ignore);
    CHECK(!r.submit(q,4,10,5));
    CHECK(!r.lookup(23,3) && r.lookup(23,4) && r.lookup(23,4)->rgb[0]==0);
    CHECK(r.lookup(42,5) && r.lookup(42,5)->rgb[0]==1 && !r.lookup(42,6));
    q=make_request(r,4); CHECK(r.submit(q,4,10,5));
    other=sky(q); other.entries[0].rgb[0]=7; other.entries[1].confidence=0;
    CHECK(r.receive(other,5,8)==Outcome::Local);
    CHECK(r.lookup(23,5) && r.lookup(23,5)->rgb[0]==0); // no partial update
    CHECK(r.cancel()==Outcome::Ignore);
    q=make_request(r,5); CHECK(r.submit(q,8,12,5));
    r.reset(7); CHECK(!r.pending() && !r.lookup(23,5));
    CHECK(!r.submit(q,8,12,5));
    auto fresh=make_request(r,5); CHECK(!r.submit(fresh,8,12,5));
    warm(r); fresh.frame=6; CHECK(r.submit(fresh,8,12,5));
    other=sky(fresh); other.epoch=q.epoch;
    CHECK(r.receive(other,7,11)==Outcome::Ignore && r.pending());
    CHECK(r.receive(sky(fresh),7,12.1)==Outcome::Local);
    CHECK(!r.pending() && !r.lookup(23,7));
    for(int i=0;i<11;++i) {
        const int id=7+i;
        q=make_request(r,id); CHECK(r.submit(q,20+10*i,25+10*i,5));
        b=sky(q);
        const double t=23+10*i;
        int consumer=id+1;
        if(i==0) b.entries[0].rgb[2]=std::numeric_limits<float>::quiet_NaN();
        if(i==1) b.entries[0].rgb[0]=-1;
        if(i==2) b.entries[1].revision=33;
        if(i==3) b.entries[1].key=23;
        if(i==4) b.count=999;
        if(i==5) consumer=id+3;
        if(i==6) consumer=id;
        if(i==7) b.entries[0].confidence=1.1f;
        auto status=i==8?r.cancel():i==9?r.poll(consumer,t+3):
          r.receive(b,consumer,i==10?std::numeric_limits<double>::infinity():t);
        CHECK(status==Outcome::Local && !r.pending() && !r.lookup(23,consumer));
        CHECK(r.receive(b,consumer,t)==Outcome::Ignore);
    }
    q=make_request(r,18); q.count=capacity;
    for(std::size_t i=0;i<capacity;++i) q.entries[i]={i+1,{2,0,0},{0,1,0}};
    CHECK(r.submit(q,200,205,5));
    CHECK(r.receive(sky(q),20,205)==Outcome::Ready);
    CHECK(r.lookup(capacity,20) && !r.lookup(capacity,21));
    std::cout<<"PASS "<<checks<<" CPU checks, "<<bytes(capacity)<<" logical bytes each way. Synthetic only.\n";
}
