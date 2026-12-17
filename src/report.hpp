#pragma once
#include "bench.hpp"
string esc(string s){
    string r;
    for(char c:s)r+=c=='&'?"&amp;":c=='<'?"&lt;":c=='>'?"&gt;":string(1,c);
    return r;
}
string val(double x,int digits=2){
    ostringstream os;os<<fixed<<setprecision(digits)<<x;return os.str();
}
void writeReport(const string& dir,const Results& r){
    ofstream csv(dir+"frames.csv"),f(dir+"report.html"),txt(dir+"summary.txt");
    for(auto out:{&csv,&f,&txt})out->exceptions(ios::failbit|ios::badbit);
    csv<<"scene_tick,solo_ms,split_ms,secondary_percent,policy,secondary_pixels,target_pixels,next_pixels,primary_gpu_ms,secondary_gpu_ms,download_gpu_ms,memcpy_ms,upload_wall_ms,return_bytes\n"<<fixed<<setprecision(6);
    U total=r.w*r.h, changes=0;
    Stats shares;
    for(size_t j=0;j<r.solo.ms.size();j++){
        csv<<(r.k?100:20)+j<<","<<r.solo.ms[j]<<",";
        if(r.k)csv<<r.dual.ms.at(j);
        bool measured=r.k&&r.linear();
        U pixels=measured?r.log.at(j).pixels:total*r.k/20;
        shares.ms.push_back(100.*pixels/total);
        csv<<","<<shares.ms.back()<<","<<(r.k?r.policy:"solo")<<","<<pixels;
        if(measured){
            auto& o=r.log[j];
            changes+=o.next!=o.pixels;
            csv<<","<<o.target<<","<<o.next<<","<<o.primary<<","<<o.secondary<<","<<o.download<<","<<o.host<<","<<o.upload;
        }else csv<<",,,,,,,";
        csv<<","<<4ull*pixels<<"\n";
    }
    txt<<"OpenSLI 0.3.0-preview | Orbit | offscreen Vulkan compute\n"<<r.verdict()
       <<"\nTransport: "<<r.transport<<" | "<<r.routeNote
       <<"\nPrimary: "<<r.a<<"\nSecondary: "<<(r.b.empty()?"none":r.b)
       <<"\nSelf test: "<<(r.test?"yes":"no")<<"\nHardware-class adapters: "<<(r.hardware?"yes":"no")
       <<"\n"<<r.w<<" x "<<r.h<<", "<<r.spp<<" samples, "<<r.n<<" measured frames per mode"
       <<"\nSolo median / p95 ms: "<<r.solo.med()<<" / "<<r.solo.tail()<<"\n";
    if(r.k)txt<<"Split median / p95 ms: "<<r.dual.med()<<" / "<<r.dual.tail()
        <<"\nInitial secondary share: "<<r.k*5<<"%\nThree-frame validation: "<<(r.passed()?"pass":"fail")<<"\n";
    if(r.k)txt<<"Policy: "<<r.policy<<" | audit: "<<r.audit<<" | median share: "<<shares.med()
        <<"% | decisions to change: "<<changes<<" | live frames checked: "<<r.liveChecks
        <<" | invalid live tags: "<<r.liveErrors<<"\n";
    if(r.k&&r.hardware&&!r.test&&!r.audit&&r.passed())txt<<"Median throughput change: "<<val(r.gain())<<"%\n";
    for(auto& t:r.trials)txt<<"Calibration "<<t.k*5<<"%: "<<t.time.med()<<" ms, "<<t.diff.invalid<<" invalid tags, "<<t.diff.bad<<" outlier pixels\n";
    for(auto& t:r.links)txt<<r.transport<<" "<<t.bytes<<" bytes: "<<t.t.med()<<" ms, "<<t.gb()<<" GB/s\n";
    for(auto& c:r.checks)txt<<"Check: "<<c.invalid<<" invalid tags, "<<c.bad<<" outliers, mean absolute RGB error "<<c.mean<<", peak "<<c.peak<<"\n";
    if(!r.warning.empty())txt<<"Error: "<<r.warning<<"\n";
    f<<R"HTML(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>OpenSLI / Orbit benchmark</title>
<style>
*{box-sizing:border-box}body{margin:0 auto;padding:36px 22px 60px;max-width:1040px;background:#0c1019;color:#edf1fe;font:15px/1.55 system-ui,sans-serif}
header,.row,nav,.bars{display:flex;align-items:center;gap:18px;justify-content:space-between}header{padding-bottom:18px;border-bottom:1px solid #303748}
header strong{font-size:21px;letter-spacing:-1px}i{color:#62e3d6;font-style:normal}
small,nav,.bar,td,th,.tag,.value{font:13px/1.55 ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums}
small,.tag{color:#9daac4;letter-spacing:.07em;text-transform:uppercase}h1{font-size:clamp(29px,4.2vw,46px);line-height:1.12;margin:12px 0;letter-spacing:-.04em}
h2{font-size:21px;letter-spacing:-.03em;margin:30px 0 12px}p{color:#abb9d2;margin:10px 0}a{color:#83e9df;text-decoration:underline;text-underline-offset:3px}
section{border-top:1px solid #303748;margin-top:28px}main{padding:32px 0 12px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:20px}figure{margin:0}img{width:100%;display:block;border-radius:12px;border:1px solid #353f58}
.card{background:#151d2d;border-radius:12px;padding:20px;display:flex;flex-direction:column;justify-content:center}
.value{font-size:clamp(22px,3vw,32px);letter-spacing:-.05em;color:#fcfcff}nav{justify-content:flex-start;flex-wrap:wrap}
.row{gap:10px;padding:5px 0}.track{flex:1;background:#222e45;border-radius:4px;height:11px;overflow:hidden}.track b{display:block;height:100%;background:#7c8caf}.row.best .track b{background:#62e3d6}.bar{white-space:nowrap}.bar:first-child{width:54px}
table{border-collapse:collapse;width:100%}td,th{text-align:right;padding:9px 4px;border-bottom:1px solid #273147}th{color:#a5b4d4}th:first-child,td:first-child{text-align:left}
.warn{color:#ffc995}summary{cursor:pointer;color:#87e6da}details{margin-top:24px}footer{margin-top:36px}
@media(max-width:680px){.grid{grid-template-columns:1fr;gap:10px}body{padding:20px 15px}td,th{font-size:12px}header small{font-size:10px}}
</style>
<header><strong><i>◩</i> OpenSLI</strong><small>Orbit &nbsp;/&nbsp; 0.3.0-preview</small></header><main>
<div class="tag">Offscreen compute &nbsp;·&nbsp; Vulkan</div><h1>)HTML"<<r.verdict()<<"</h1><p>"
     <<r.w<<" × "<<r.h<<" &nbsp; / &nbsp; "<<r.spp<<" samples per pixel &nbsp; / &nbsp; "<<r.n<<" frames per mode</p></main>";
    if(r.test||!r.hardware||r.audit)f<<"<p class=warn>Diagnostic run. These timings cannot establish a two-card speedup.</p>";
    if(!r.warning.empty())f<<"<p class=warn>Secondary test stopped. "<<esc(r.warning)<<"</p>";
    f<<"<div class=grid><figure><a href='reference.bmp'><img alt='Reference frame with six reflective spheres' src='reference.bmp'></a></figure><div class=card><small>Primary only · median</small><div class=value>"<<val(r.solo.med(),3)<<" ms</div>";
    if(r.k){
        f<<"<small>Split · median</small><div class=value>"<<val(r.dual.med(),3)<<" ms</div>";
        if(r.hardware&&!r.test&&!r.audit&&r.passed())f<<"<p>"<<(r.gain()>0?"+":"")<<val(r.gain(),1)<<"% median throughput change</p>";
        f<<"<p>"<<r.policy<<" &nbsp; / &nbsp; "<<val(shares.med())<<"% median secondary share</p>";
    }else f<<"<p>"<<(r.b.empty()?"No second adapter used. Run again with a second Vulkan GPU to compare.":"A valid split was unavailable. Inspect the checks below.")<<"</p>";
    f<<"</div></div><p><i>01</i> &nbsp;"<<esc(r.a)<<"<br><i>02</i> &nbsp;"<<(r.b.empty()?"Unused":esc(r.b))<<(r.test?" (second logical device on the same adapter)":"")<<"</p>";
    f<<"<section><h2>Frame time</h2><table><tr><th>Mode</th><th>Median</th><th>95th percentile</th></tr>";
    auto line=[&](string label,const Stats& s){f<<"<tr><td>"<<label<<"</td><td>"<<val(s.med(),3)<<" ms</td><td>"<<val(s.tail(),3)<<" ms</td></tr>";};
    line("Primary",r.solo);if(r.k)line("Split",r.dual);
    f<<"</table><p>Lower is better. Times include submission, waiting and pixel transfers into the primary GPU buffer. Display, game simulation and validation readbacks are excluded.</p></section>";
    if(r.k&&r.linear()){
        f<<"<section><h2>Secondary workload</h2><p>"<<r.k*5<<"% seed &nbsp; / &nbsp; "
         <<val(shares.percentile(0))<<"–"<<val(shares.percentile(1))<<"% observed &nbsp; / &nbsp; "
         <<changes<<" decisions to adjust</p>";
        f<<"<svg viewBox='0 0 800 130' role='img' aria-label='Secondary share by frame from zero to one hundred percent' style='width:100%;background:#151d2d;border-radius:10px'>";
        f<<"<path d='M12 65H788' stroke='#384764'/><polyline stroke='#62e3d6' stroke-width='3' fill='none' points='";
        for(size_t j=0;j<shares.ms.size();j++)f<<val(12.+776.*j/(shares.ms.size()-1))<<","<<val(115.-shares.ms[j])<<" ";
        f<<"'/></svg><p>Measured frames in order. The center line is 50%. <a href='frames.csv'>Download per-frame timings and proposals</a>.</p></section>";
    }
    if(!r.trials.empty()){
        f<<"<section><h2>Choosing a split</h2><p>Each bar shows median time at a different secondary share. Shorter bars finish sooner. "<<(r.linear()==Columns?"Both column policies start at 50% to match the research setup.":"The fastest valid share starts the matched trial.")<<"</p>";
        double longest=.000001;for(auto& v:r.trials)longest=max(longest,v.time.med());
        for(auto& v:r.trials)f<<"<div class='row "<<(v.k==r.k?"best":"")<<"'><span class=bar>"<<v.k*5<<"%</span><div class=track><b style='width:"<<val(100*v.time.med()/longest)<<"%'></b></div><span class=bar>"<<val(v.time.med(),3)<<" ms"<<(!v.diff.ok()?" ×":v.k==r.k?" ✓":"")<<"</span></div>";
        f<<"</section>";
    }
    if(r.k){
        f<<"<section><h2>Image agreement &nbsp; <i>"<<(r.passed()?"Pass":"Fail")<<"</i></h2><table><tr><th>Tick</th><th>Outliers</th><th>Mean error</th><th>Peak</th></tr>";
        int ticks[]={0,37,79};int j=0;
        for(auto& v:r.checks)f<<"<tr><td>"<<ticks[j++]<<"</td><td>"<<v.bad<<(v.invalid?" + tag error":"")<<"</td><td>"<<val(v.mean,5)<<"</td><td>"<<v.peak<<"</td></tr>";
        f<<"</table><p>Checked "<<r.liveChecks<<" live split frames with "<<r.liveErrors<<" invalid tags. "<<(r.audit?"Full RGB audit enabled. ":"")<<"Every checked pixel must carry the expected tick and device tag. At most 0.1% of pixels may differ by more than 3 levels in any RGB channel. Mean absolute channel error must stay at or below 0.25 on a 0–255 scale.</p><details><summary>View the assembled frame</summary><img src='split.bmp' alt='Assembled split frame'></details></section>";
    }
    if(!r.links.empty()){
        f<<"<section><h2>Transport · "<<esc(r.transport)<<"</h2><p>"<<esc(r.routeNote)<<"</p></section>";
        f<<"<section><h2>Transfer through system memory</h2><table><tr><th>Payload</th><th>Median</th><th>Effective rate</th></tr>";
        for(auto& v:r.links)f<<"<tr><td>"<<v.bytes<<" B</td><td>"<<val(v.t.med(),3)<<" ms</td><td>"<<val(v.gb(),2)<<" GB/s</td></tr>";
        f<<"</table><p>End-to-end transfer from the secondary to the primary, including staging and synchronization. The rate includes software overhead.</p></section>";
    }
    f<<"<footer><nav><a href='summary.txt'>Text summary</a><a href='frames.csv'>Frame data</a><a href='reference.bmp'>Reference image</a></nav>"
      <<"<p>A win requires at least 60 measured frames per mode, at least 5% higher median throughput, no increase in 95th-percentile frame time and passing all image and tag checks. Repeat on your hardware before drawing conclusions. This test only covers Orbit.</p></footer></html>";
    csv.close();txt.close();f.close();
}
