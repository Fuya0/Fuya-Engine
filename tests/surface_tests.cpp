#include "fuya/surface_bake.hpp"
#include "fuya/canvas.hpp"
#include <bit>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <source_location>
#include <string>
using namespace fuya::studio;

namespace {
struct Packet {
    std::vector<unsigned> data;
    size_t cursor{};
    void word(unsigned x){data.push_back(x);}
    void blob(const std::string& s){word(unsigned(s.size()));for(unsigned char c:s)word(c);}
    std::string blob(unsigned limit){std::string s(count(limit),' ');for(auto& c:s)c=char(count(255));return s;}
    void real(float x){word(std::bit_cast<unsigned>(x));}
    unsigned count(unsigned max){
        unsigned x=data.at(cursor++);
        if(x>max)throw std::runtime_error("limit");
        return x;
    }
    int integer(){return int(count(0x7fffffff));}
    float real(){return std::bit_cast<float>(data.at(cursor++));}
};
void check(bool ok,const std::source_location& location=std::source_location::current()){
    if(!ok)throw std::runtime_error("surface graph invariant failed on line "+std::to_string(location.line()));
}

// Alternate two phases of the animated wave material. Sample the color,
// normal, occlusion and emission outputs of the CPU preview rasterizer.
void benchmarkSurface(){
    using Clock=std::chrono::steady_clock;
    const SurfaceProgram program(surfacePreset(3));
    std::array<double,120> samples{};
    unsigned checksum=0;
    for(unsigned round=0;round<samples.size()+10;++round){
        double sum=0;
        unsigned pixels=0;
        const auto start=Clock::now();
        program.raster(128,[&](int,int,SurfaceRGB base,SurfaceRGB normal,SurfaceRGB orm,SurfaceRGB light){
            ++pixels;
            sum+=double(base[1])+normal[2]+orm[0]+light[1];
        },(round%2)*.5f);
        const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        // Reference sums at 0 and 0.5 seconds are 45247.08 and 46783.32.
        // Quantize to tolerate differences in libm and FMA contraction.
        check(pixels==16384&&std::isfinite(sum));
        const auto digest=std::lround(sum/16);
        check(digest==(round%2?2924:2828));
        if(round>=10){
            samples[round-10]=ms;
            checksum+=unsigned(digest);
        }
    }
    const auto t=fuya::summarizeFrames(samples);
    check(t.count==samples.size());
    std::cout<<"1,surface,16384,"<<t.count<<','<<checksum<<','<<t.p50<<','<<t.p95<<','<<t.p99<<','<<t.peak<<'\n';
}
}
int main(int argc,char** argv)try{
    if(argc==2&&std::string_view(argv[1])=="--benchmark"){benchmarkSurface();return 0;}
    {
        {
            fuya::RenderLoad load;
            fuya::GpuTiming g{};
            g.status=fuya::GpuStatus::Valid;g.passes=1;
            g.totalMs=18;g.occlusionMs=.65f;g.solidMs=9;
            for(unsigned i=1;i<=9;++i){g.frame=i;load.update({&g,1});}
            load.update({&g,1});
            check(!load.saturated&&load.asyncThreshold(false)==1024);
            g.frame=10;load.update({&g,1});
            check(load.saturated&&load.heavyOpaque&&load.asyncThreshold(false)==768);
            g.totalMs=13;g.occlusionMs=.1f;g.solidMs=2;
            for(unsigned i=11;i<=20;++i){g.frame=i;load.update({&g,1});}
            check(!load.saturated&&!load.heavyOpaque&&load.asyncThreshold(true)==2048);
            for(unsigned i=21;i<=32;++i){g.frame=i;g.totalMs=25;load.update({&g,1});}
            check(load.saturated);
            for(int i=0;i<12;++i)load.update({});
            check(!load.saturated);
        }
        using Rate=fuya::SkyRate;
        check(!Rate::mode(0,2,true)&&!Rate::mode(2,0,true)&&!Rate::mode(2,3,false));
        check(Rate::mode(1,2,true)==1&&Rate::mode(2,3,true)==2&&Rate::mode(2,1,false)==1);
        check(!Rate::coarse(0,0,16,7,8)&&!Rate::coarse(15,8,16,961,541));
        check(Rate::coarse(14,8,16,961,541)&&Rate::coarse(60,33,16,961,541));
        check(!Rate::coarse(45,20,16,961,541)&&Rate::coarse(46,20,16,961,541));
        // Same gate while the host pumps messages. Never recycle a slot on
        // timeout, a stale event or the device-removal sentinel.
        using Status=fuya::FenceStatus;
        using Coverage=fuya::FramePacing;
        check(Coverage::covers(1440,810,0,0,1440,810,1,1,0,0,0,0));
        check(Coverage::covers(1440,810,0,0,960,540,1.5f,1.5f,0,0,0,0));
        check(!Coverage::covers(1440,810,0,0,960,540,1.5f,1.5f,0,0,1,0));
        check(!Coverage::covers(1440,810,0,0,720,810,1,1,0,0,0,0));
        check(!Coverage::covers(1440,810,0,0,1440,810,1,1,.01f,0,0,0));
        check(!Coverage::covers(1440,810,0,0,1440,810,-1,1,0,0,1440,0));
        check(!Coverage::covers(0,0,0,0,0,0,1,1,0,0,0,0));
        // A native image alone does not imply native execution. A late
        // compatibility HUD or an explicit bridge flush must fail this gate.
        {
            Coverage frame;
            check(!frame.nativeOnly());
            frame.nativePresent=frame.nativeTiming=frame.nativeDraws=1;
            frame.nativeHudDraws=1;
            frame.gpuSegments=4;
            check(frame.nativeOnly());
            // Startup readiness applies only to the first substantial
            // native asset upload. Recurring scene streams remain asynchronous.
            constexpr std::uint64_t large=8u*1024*1024;
            frame.copyBytes=large;
            constexpr std::uint64_t mib=1024*1024;
            check(!frame.warmBytes(0,0));
            check(!frame.warmBytes(100*mib,101*mib));
            check(!frame.warmBytes(200*mib,73*mib));
            check(frame.warmBytes(300*mib,172*mib)==16*mib);
            check(frame.warmBytes(4096*mib,0)==32*mib);
            --frame.copyBytes;check(!frame.warmBytes(4096*mib,0));++frame.copyBytes;
            frame.limit=frame.depth=2;
            frame.fenceMs=7;
            check(frame.beforeInputMs(0,2,0)==2.5);
            check(Coverage::swapCount(0,false,0,256*mib,1440,810)==3);
            check(Coverage::swapCount(1,false,0,256*mib,1440,810)==2);
            check(Coverage::swapCount(-1,false,0,256*mib,1440,810)==2);
            check(Coverage::swapCount(0,true,0,256*mib,1440,810)==2);
            check(Coverage::swapCount(0,false,1,256*mib,1440,810)==2);
            check(Coverage::swapCount(0,false,0,32*mib,1440,810)==2);
            check(Coverage::swapCount(0,false,0,256*mib,8192,8192)==2);
            fuya::FrameWake wake;
            check(wake.plan(frame,2,0)==2.5);
            wake.observe(2.5,2.9,true);
            check(wake.plan(frame,2,0)<2.5);
            wake.observe(2,8,true);
            for(int retry=0;retry<8;++retry)check(wake.plan(frame,2,0)==0);
            check(wake.plan(frame,2,0)>0);
            wake.observe(2,.1,false);
            check(wake.plan(frame,2,1)==0);
            check(!fuya::RenderLoad::needsMaps(true,false,false));
            check(fuya::RenderLoad::needsMaps(true,true,false));
            check(fuya::RenderLoad::needsMaps(true,false,true));
            check(fuya::RenderLoad::needsMaps(false,false,false));
            frame.fenceMs=3;
            check(frame.beforeInputMs(2,2,0)==2);
            check(frame.beforeInputMs(2,4,0)==0);
            check(frame.beforeInputMs(2,2,1)==0);
            frame.sharedGpu=true;check(frame.beforeInputMs(2,2,0)==0);
            frame.sharedGpu=false;frame.depth=1;check(frame.beforeInputMs(2,2,0)==0);
            frame.depth=2;frame.fenceMs=12;check(frame.beforeInputMs(2,2,0)==0);
            frame.fenceMs=2;check(frame.beforeInputMs(2,2,0)==0);
            frame.copyBatches=1;
            check(!frame.needsStartup(false));
            frame.nativeTextureUploads=1;
            check(frame.needsStartup(false));
            check(!frame.needsStartup(true));
            frame.nativeTextureUploads=0;frame.nativeMeshUploads=1;
            check(frame.needsStartup(false));
            frame.copyBytes=large-1;check(!frame.needsStartup(false));
            frame.copyBytes=large;frame.copyBatches=0;check(!frame.needsStartup(false));
            frame.copyBatches=1;
            frame.bridgeTargets=1;
            check(!frame.needsStartup(false));
            check(!frame.nativeOnly());
            frame.bridgeTargets=0;frame.bridgeFlushes=1;
            check(!frame.nativeOnly());
            frame.bridgeFlushes=0;frame.bridgeLists=1;
            check(!frame.nativeOnly());
            frame.bridgeLists=0;frame.bridgeScopes=1;
            check(!frame.nativeOnly());
            frame.bridgeScopes=0;frame.nativePresent=0;
            check(!frame.nativeOnly());
        }
        {
            using Clock=fuya::GpuClockSample;
            const Clock invalid{};
            check(invalid.toQpc(1)==0);
            // Keep integer precision at large GPU epochs. Map both sides
            // of the anchor and discard unreliable or stale pairs.
            constexpr std::uint64_t tick=(1ull<<58)+7;
            const Clock stamp{tick,100000000u,25000000u,10000000u};
            check(stamp.toQpc(tick+25)==100000010);
            check(stamp.toQpc(tick-125)==99999950);
            check(stamp.toQpc(tick+25000000u*3)==0);
            check(Clock{100,1,10,1000}.toQpc(99)==0);
            check(Clock{100,~0ull-1,1000,1000}.toQpc(102)==0);
        }
        fuya::FramePacing wait;
        wait.planFence(52,108084,48,108083,48);
        check(wait.fenceTarget==52&&wait.fenceFrame==108084&&wait.fenceReason==1);
        check(wait.observeFence(48,16)==Status::Blocked);
        check(wait.observeFence(49,26)==Status::Blocked);
        for(int i=1;i<=480;++i)check(wait.observeFence(49,26+16*i)==Status::Blocked);
        check(wait.observeFence(52,7801)==Status::Reached);
        check(wait.fenceMaxGapMs==7775&&wait.fenceProgress==2&&wait.fenceAfter==52);
        wait={};wait.planFence(8,2,11,3,9);
        check(wait.fenceReason==2&&wait.fenceTarget==11&&wait.fenceFrame==3);
        check(wait.observeFence(10,1)==Status::Blocked);
        check(wait.observeFence(std::numeric_limits<std::uint64_t>::max(),4)==Status::Removed);
        check(wait.fenceAfter==10);
        wait={};wait.planFence(12,4,12,4,8);
        check(wait.fenceReason==3&&wait.observeFence(11,2)==Status::Blocked);
        wait.drainFence(17,6);
        check(wait.fenceReason==7&&wait.fenceTarget==17&&wait.fenceFrame==6);
        check(wait.observeFence(12,4)==Status::Blocked&&wait.observeFence(17,6)==Status::Reached);
        wait={};wait.planFence(10,3,6,1,10);
        check(!wait.fenceReason&&wait.observeFence(11,2)==Status::Reached&&!wait.fenceMaxGapMs);
        check(fuya::FramePacing::slice(0)==0&&fuya::FramePacing::slice(3)==3&&
              fuya::FramePacing::slice(5000)==16);
        wait={};wait.planFence(7,12,6,11,4);
        // Minimized/background gaps remain visible, but do not by
        // themselves trip the no-progress watchdog.
        check(wait.observeFence(4,60000)==Status::Blocked);
        for(int i=1;i<90;++i)check(wait.observeFence(4,60000+100*i)==Status::Blocked);
        check(wait.observeFence(5,69000)==Status::Blocked);
        for(int i=1;i<100;++i)check(wait.observeFence(5,69000+100*i)==Status::Blocked);
        check(wait.observeFence(5,79000)==Status::Timeout);
        check(wait.observeFence(7,79001)==Status::Reached&&wait.fenceMs==79001);
        fuya::FrameAdmission q;
        for(int i=0;i<48;++i)q.update(12,2,1);
        check(q.limit==3&&q.changes==1);
        check(q.update(24,13,3)==2);
        check(q.update(80,40,2)==2);
        check(q.update(85,55,2)==2);
        check(q.update(85,55,1)==2);
        // Replay the sustained backlog and verify that it never requests
        // a drain and never grows into a third queued frame.
        for(int i=0;i<1000;++i)check(q.update(39,34,2)==2&&q.changes==2);
        for(int i=0;i<60;++i)check(q.update(9,1,1)==2);
        for(int i=0;i<48;++i)q.update(9,1,1);
        check(q.limit==3&&q.update(9,2,3)==2);
        check(q.update(1000,0,0)==2&&q.intervalMs==0);
        for(int i=0;i<12;++i)check(q.update(92,1,0)==2);
        for(unsigned limit=1;limit<=3;++limit){
            for(unsigned head=0;head<3;++head){
                check(q.update(9,0,0,limit)==limit);
                check((q.barrierIndex(head)+limit)%3==head);
            }
        }
        fuya::GpuTiming sample;
        check(!sample.health.sample&&sample.health.busyPct<0&&sample.health.clockMHz<0);
    }
    {
        fuya::GpuCompetition g;
        fuya::GpuHealth h;
        h.sample=1;h.busyPct=99;h.processBusyPct=28;h.ageMs=50;
        for(unsigned n=0;n<120;++n)g.update(h);
        check(!g.shared&&g.samples==1);
        ++h.sample;g.update(h);++h.sample;g.update(h);
        check(g.shared&&g.foreignPct==71);
        h.processBusyPct=92; ++h.sample; g.update(h);
        check(g.shared);
        for(unsigned n=0;n<4;++n){++h.sample;g.update(h);}
        check(!g.shared);
        h.ageMs=1501; ++h.sample;g.update(h);
        check(!g.shared&&g.foreignPct<0);
        h.ageMs=0;h.processBusyPct=-1;
        for(unsigned n=0;n<40;++n){++h.sample;g.update(h);}
        check(!g.shared&&g.foreignPct<0);
        // A busy video processor must not drive the graphics policy.
        h.windowEnd=1000;h.nodeBusyPct=25;h.nodeProcessPct=18;h.processBusyPct=0;
        for(unsigned i=0;i<6;++i){++h.sample;g.update(h);}
        check(!g.shared&&g.foreignPct==7);
        check(fuya::RenderLoad::directField(false,65536));
        check(fuya::RenderLoad::directField(false,65536));
        check(!fuya::RenderLoad::directField(true,4096));
        check(!fuya::RenderLoad::directField(false,0));
        check(!fuya::RenderLoad::directField(false,65537));
        check(!fuya::RenderLoad::directField(true,128));
        check(!fuya::RenderLoad::directField(false,65537));
    }
    {
        fuya::ResolutionController g;
        g.range(800,864);
        fuya::GpuTiming sample;
        sample.status=fuya::GpuStatus::Valid;sample.passes=1;
        auto feed=[&](float ms){
            sample.totalMs=ms;sample.spatialMs=ms*.96f;sample.opaqueMs=ms*.8f;
            ++sample.frame;
            return g.update(sample.frame+1,{&sample,1},ms,1440);
        };
        for(int i=0;i<180;++i)check(feed(10.f)==864);
        feed(356.f);
        for(int i=0;i<24;++i)check(feed(13.f)==864);
        for(int i=0;i<64;++i)feed(22.f);
        check(g.width==800&&g.changes==1);
        for(int i=0;i<80;++i)feed(22.f);
        check(g.width==864&&g.ineffective==1);
        for(int i=0;i<100;++i)check(feed(22.f)==864);
        g.range(800,864);
        for(int i=0;i<32;++i)feed(20.f);
        for(int i=0;i<80;++i)feed(16.f);
        check(g.width==800&&g.ineffective==0);
        for(int i=0;i<160;++i)feed(10.f);
        check(g.width==864);
        fuya::ViewRequest v{1440,810,1,4,800,false,true,true,true,true,true,true};
        fuya::SpatialOptions o;
        o.reconstructionBase=864;
        auto plan=fuya::planView(v,o);
        check(plan.width==800&&plan.outputWidth==1248&&plan.outputHeight==704);
    }
    {
        // The same plan drives the real renderer on Windows and portable CI.
        using Controller=fuya::ResolutionController;
        Controller g;
        std::uint64_t serial=0;
        auto feed=[&](double ms,double opaque,double cpu=16.,unsigned viewport=1440,unsigned passes=1){
            fuya::GpuTiming sample;
            sample.frame=serial;sample.status=fuya::GpuStatus::Valid;
            sample.passes=passes;sample.totalMs=float(ms);sample.spatialMs=float(ms*.9);
            sample.opaqueMs=float(opaque);
            return g.update(++serial,{&sample,1},cpu,viewport);
        };
        for(int i=0;i<96;++i)check(feed(i%20==7?112.:15.,9.)==1056);
        check(g.changes==0&&g.predictedMs==15.);
        for(int i=0;i<18;++i)feed(26.,14.);
        check(g.changes==1&&g.width==960);
        for(int i=0;i<36;++i)check(feed(24.,14.)==960);
        check(g.pressure==Controller::AtFloor);
        for(int i=0;i<40;++i)check(feed(10.,6.)==960);
        for(int i=0;i<24;++i)feed(10.,6.);
        check(g.width>960&&g.width<=1056&&g.changes==2);
        g.reset(864);
        for(int i=0;i<90;++i)feed(27.,16.);
        check(g.width==864&&g.changes==2);
        g.reset(1280);
        for(int i=0;i<120;++i)check(feed(26.,17.)==1280);
        g.reset();
        for(int i=0;i<90;++i)check(feed(12.,7.,39.)==1056);
        for(int i=0;i<90;++i)check(feed(29.,2.)==1056);
        for(int i=0;i<90;++i)check(feed(29.,20.,16.,720)==1056);
        g.suspend();
        for(int i=0;i<24;++i)check(feed(29.,19.,16.,1440,2)==1056);
        check(g.predictedMs<0&&g.pressure==Controller::NoPixelPressure);
        for(int i=0;i<24;++i)check(g.update(++serial,{},40.,1440)==1056);
        check(g.update(++serial,{},500.,1440)==1056&&g.pressure==Controller::Off);
        for(int i=0;i<12;++i)check(feed(i==5?std::numeric_limits<double>::infinity():15.,7.)==1056);
        check(g.predictedMs==15.);
        fuya::GpuTiming stale;
        stale.status=fuya::GpuStatus::Valid;stale.passes=1;
        stale.frame=serial-1;stale.totalMs=65;stale.spatialMs=50;stale.opaqueMs=38;
        for(int i=0;i<18;++i)check(g.update(++serial,{&stale,1},60.,1440)==1056);
        check(g.predictedMs<0);
    }
    {
        using Options=fuya::SpatialOptions;
        fuya::ViewRequest v{1440,810,1,4,0,false,true,true,true,true,true,true};
        auto court=fuya::planView(v);
        check(court.width==864&&court.height==512&&court.outputWidth==1248&&court.outputHeight==704);
        check(court.samples==1&&court.taa&&court.resolve&&court.post&&court.ao&&court.glow);
        check(court.targetBytes()==864ull*512*9+1248ull*704*20+312ull*176*8);
        Options opt;opt.matchViewport=true;opt.aa=Options::AA::Off;
        auto raw=fuya::planView(v,opt);
        check(raw.height==486&&!raw.resolve&&!raw.ao&&raw.outputWidth==raw.width);
        opt.ao=Options::AO::High;
        auto ao=fuya::planView(v,opt);
        check(ao.resolve&&!ao.taa&&ao.ao&&ao.samples==1&&ao.outputWidth==864);
        v.software=true;v.edgeLimit=2048;
        check(fuya::planView(v).outputWidth==768);
        v={800,600,1,4};
        auto msaa=fuya::planView(v);
        check(msaa.samples==4&&!msaa.resolve&&!msaa.post&&msaa.targetBytes()==msaa.width*msaa.height*36u);
        v={1,100000,1,1};check(fuya::planView(v).width==32);
        v.scale=std::numeric_limits<float>::infinity();
        bool rejected=false;
        try{(void)fuya::planView(v);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected);
    }
    {
        using fuya::HiZPlan;
        constexpr auto odd=HiZPlan::choose(129,97,293);
        static_assert(odd.width==33&&odd.rows==25&&odd.columns16==9&&odd.rows16==7);
        static_assert(odd.height()==32&&odd.texels()==888);
        static_assert(!HiZPlan::choose(129,97,191).texels()); // sparse
        static_assert(!HiZPlan::choose(2048,2048,640).texels()); // fill bound
        static_assert(!HiZPlan::choose(0,100,256).texels());
        static_assert(!HiZPlan::choose(16385,1,256).texels());
        constexpr auto wide=HiZPlan::choose(864,486,640);
        static_assert(wide.width==216&&wide.rows==122&&wide.columns16==54&&wide.rows16==31);
        using fuya::ScreenLod;
        struct Row{float x,y,z;};
        struct Matrix{Row x,y,z;};
        const Matrix rotated{{0,-3,0},{2,0,0},{0,0,1}};
        check(ScreenLod::stretch(rotated)==3);
        const Matrix shear{{1,2,0},{0,1,0},{0,0,1}};
        const float bound=ScreenLod::stretch(shear);
        check(bound>=1+std::sqrt(2.f));
        const float far=ScreenLod::error(520,32,2,.015f);
        check(ScreenLod::reduce(far,false));
        check(!ScreenLod::reduce(ScreenLod::error(520,12,2,.015f),true));
        check(!ScreenLod::reduce(ScreenLod::error(1040,32,2,.015f),true));
        check(!ScreenLod::reduce(ScreenLod::error(520,32,60,.015f),true));
        check(!ScreenLod::reduce(.34f,false)&&ScreenLod::reduce(.34f,true));
        check(!ScreenLod::reduce(ScreenLod::error(520,.01f,1,.01f),true));
        check(!ScreenLod::reduce(ScreenLod::error(520,-1,2,.02f),true));
        check(!ScreenLod::reduce(ScreenLod::error(520,2,1,std::numeric_limits<float>::quiet_NaN()),true));
        check(!ScreenLod::budget(520,.06f,1,1,true));
        check(!ScreenLod::budget(520,16,1,0,true));
        check(!ScreenLod::budget(520,16,1,std::numeric_limits<float>::quiet_NaN(),true));
        check(!ScreenLod::budget(520,std::numeric_limits<float>::infinity(),0,1,true));
        for(float z:{1.f,12.f,40.f})for(float radial:{0.f,1.f,24.f})
            for(float scale:{.125f,1.f,3.f})for(bool previous:{false,true}){
                float allowed=ScreenLod::budget(520,z,radial,scale,previous);
                check(allowed>0);
                check(ScreenLod::reduce(ScreenLod::error(520,z,radial,allowed*.999f*scale),previous));
                check(!ScreenLod::reduce(ScreenLod::error(520,z,radial,allowed*1.001f*scale),previous));
            }
        // Compare the bound against actual projected point motion including
        // changes along the view axis and a strongly off-axis silhouette.
        for(float depth:{1.f,8.f,32.f})for(float radius:{0.f,2.f,6.f}){
            float limit=ScreenLod::error(520,depth,radius,.06f);
            for(int k=0;k<256;++k){
                const float a=.025f*k;
                const float x=radius+.06f*std::cos(a),z=depth+.06f*std::sin(a);
                check(520*std::abs(x/z-radius/depth)<=limit+.001f);
            }
        }
    }
    {
        using namespace fuya;
        struct Point{ float x,y,z; };
        struct Box{ Point lo,hi; };
        ClipVolume eye;
        eye.planes={{{1,0,0,1},{-1,0,0,1},{0,1,0,1},{0,-1,0,1},{0,0,1,0},{0,0,-1,1}}};
        check(eye.classify(Box{{-.5f,-.5f,.2f},{.5f,.5f,.7f}})==0);
        check(eye.classify(Box{{-2,0,0},{-1.1f,0,0}})==ClipVolume::outside);
        check(eye.sees(Box{{-1,0,0},{-1,0,0}}));
        ClipVolume sun=eye;sun.planes[1].w=4;
        Box caster{{2,0,0},{3,0,.3f}};
        check(!eye.sees(caster)&&sun.sees(caster));
        // Spatial blocks may arrive in any order. Hierarchical and scalar
        // visibility must agree, including near-plane and grazing contacts.
        TaskPool workers(3,8);
        std::vector<unsigned> masks(8192);
        workers.parallelFor(masks.size(),32,[&](size_t begin,size_t end){
            float x=float(begin%151)/21.f-3,y=float(begin%17)*.11f-1;
            Box group{{x,y,-.1f},{x+1,y+.35f,1.5f}};
            auto active=eye.classify(group);
            for(auto i=begin;i<end;++i){
                float z=float(i-begin)*.04f-.1f;
                Box child{{x+.2f,y+.1f,z},{x+.51f,y+.2f,z+.02f}};
                masks[i]=eye.sees(child,active)==eye.sees(child)?1u:0u;
            }
        });
        check(std::all_of(masks.begin(),masks.end(),[](unsigned v){return v==1;}));
        std::vector<IndexRun> runs;
        for(auto r:{IndexRun{0,3},{3,3},{7,0},{9,3}})appendIndexRun(runs,r);
        check(runs.size()==2&&runs[0].count==6);
        const unsigned source[]={0,2,1,1,2,3,4,5,6,9,8,7};
        std::vector<unsigned> compact;
        gatherIndices(source,runs,compact);
        check(compact==std::vector<unsigned>({0,2,1,1,2,3,9,8,7}));
        std::array<unsigned,11> upload{};
        unsigned reservations=0;
        auto reserve=[&](unsigned bytes){
            check(bytes==compact.size()*sizeof(unsigned));
            ++reservations;
            return reinterpret_cast<unsigned char*>(upload.data()+1);
        };
        check(streamIndices(source,runs,reserve)==compact.size());
        check(std::equal(compact.begin(),compact.end(),upload.begin()+1));
        check(reservations==1&&!upload.front()&&!upload.back());
        check(!streamIndices(source,{},reserve)&&reservations==1);
        bool bad=false;
        try{runs.push_back({11,3});streamIndices(source,runs,reserve);}
        catch(const std::out_of_range&){bad=true;}
        check(bad&&reservations==1);
        bad=false;
        try{gatherIndices(source,runs,compact);}
        catch(const std::out_of_range&){bad=true;}
        check(bad);
    }
    std::vector<SurfaceGraph> graphs;
    for(int i=0;i<3;++i){
        auto& g=graphs.emplace_back(surfacePreset(i));check(validSurface(g));
        SurfaceProgram program(g);
        float low=1,high=0;
        for(int k=0;k<20;++k){
            const float t=float(k)/20;
            auto a=program.sample(t,0),b=program.sample(t,1);
            check(std::abs(a.height-b.height)<.0001f);
            check(std::abs(program.sample(0,t).height-program.sample(1,t).height)<.0001f);
        }
        int count{};
        program.raster(128,[&](int,int,SurfaceRGB c,SurfaceRGB n,SurfaceRGB orm){
            for(auto rgb:{c,n,orm})for(float v:rgb)check(v>=0&&v<=1);
            const float x=n[0]*2-1,y=n[1]*2-1,z=n[2]*2-1;
            check(std::abs(x*x+y*y+z*z-1)<.0001f);
            low=std::min(low,c[0]);high=std::max(high,c[0]);
            ++count;
        });
        check(count==128*128&&high-low>.18f);
    }
    // Format 10 contained five input pins per node and no emission factor.
    Packet legacy;
    legacy.word(unsigned(graphs.size()));
    for(const auto& old:graphs){
        legacy.real(old.depth);legacy.real(old.rough);legacy.real(old.metal);legacy.real(old.repeat);
        legacy.word(old.resolution);legacy.word(unsigned(old.nodes.size()));
        for(const auto& n:old.nodes){
            legacy.word(unsigned(n.op));legacy.real(n.x);legacy.real(n.y);
            for(int i=0;i<5;++i)legacy.word(n.links[i]);
            for(auto v:n.rgb)legacy.real(v);
            legacy.real(n.value);legacy.word(n.frequency);
        }
    }
    std::vector<SurfaceGraph> migrated;
    readSurfaces(legacy,migrated,10);
    check(migrated.size()==graphs.size()&&legacy.cursor==legacy.data.size());
    check(migrated[0].name=="材质 01"&&migrated[2].name=="材质 03");
    for(unsigned i=0;i<migrated.size();++i){
        migrated[i].name=graphs[i].name;
        check(migrated[i]==graphs[i]);
    }
    for(int i=3;i<=4;++i){
        auto& live=graphs.emplace_back(surfacePreset(i));check(validSurface(live));
        auto program=compileSurface(live);
        check(program.extra[2]==7&&program.extra[1]&&program.fallback[3]>1);
        for(unsigned pc=0;pc<program.extra[2];++pc){
            const auto& ins=program.instructions[pc];
            check((ins[0]&255)<unsigned(SurfaceOp::Count)&&ins[1]<=pc&&ins[2]<=pc&&ins[3]<=pc);
        }
        SurfaceProgram cpu(live);
        const auto a=cpu.sample(.161f,.591f,0),b=cpu.sample(.161f,.591f,1.5f);
        check(a.base!=b.base&&a.emissive!=b.emissive);
        const auto shifted=cpu.evaluate(.161f,.591f,0,{1.4f,2.7f,-5},.2f);
        check((shifted.base==a.base)==(i==4));
        auto variant=live;
        variant.nodes[5].x+=10;variant.nodes.push_back({SurfaceOp::Rim});
        check(compileSurface(variant)==program); // layout and disconnected nodes are editor-only
        check(linkSurface(variant,8,0,5)&&compileSurface(variant)!=program);
        check(!linkSurface(variant,6,5,2)); // reject a cycle through the warp input
        check(linkSurface(variant,0,5,1));
        SurfaceProgram frozen(variant);
        check(frozen.sample(.26f,.73f,0).base==frozen.sample(.26f,.73f,11).base);
        variant.emission=8.1f;check(!validSurface(variant));
    }
    SurfaceGraph full;
    full.nodes.resize(surfaceNodeLimit);
    full.nodes[0].links[5]=surfaceNodeLimit-1;
    for(unsigned id=1;id<surfaceNodeLimit;++id){
        full.nodes[id].op=SurfaceOp::Invert;full.nodes[id].links[0]=id-1;
    }
    check(compileSurface(full).extra[2]==surfaceNodeLimit-1);
    graphs[3].name="水镜神殿 · 北门";
    auto invalid=graphs[4];invalid.name=std::string(97,'x');check(!validSurface(invalid));
    Packet pack;
    writeSurfaces(pack,graphs);
    std::vector<SurfaceGraph> read;
    readSurfaces(pack,read);check(read==graphs&&pack.cursor==pack.data.size());
    SurfaceGraph g=graphs[0];
    check(!linkSurface(g,4,4,0)&&g==graphs[0]);
    check(linkSurface(g,5,4,2));
    check(!linkSurface(g,4,5,0)&&g.nodes[5].links[0]==3);
    check(!linkSurface(g,99,4,2)&&!linkSurface(g,1,3,0));
    check(linkSurface(g,1,0,0));
    check(SurfaceProgram(g).sample(.2f,.6f).base==g.nodes[1].rgb);
    eraseSurfaceNode(g,2);
    check(g.nodes[3].links[1]==0&&g.nodes[3].links[2]==4&&validSurface(g));
    g.nodes[3].links[0]=3;check(!validSurface(g)); // cycle outside active branch
    g=graphs[0];g.nodes[0].x=std::numeric_limits<float>::quiet_NaN();check(!validSurface(g));
    g=graphs[1];g.resolution=1024;check(!validSurface(g));
    g=graphs[2];g.nodes.resize(surfaceNodeLimit+1);check(!validSurface(g));
    pack.data[0]=surfaceLimit+1;pack.cursor=0;
    bool rejected=false;
    try{readSurfaces(pack,read);}catch(const std::runtime_error&){rejected=true;}
    check(rejected);
    std::cout<<"Surface graph v10 migration, GPU packet, time, coordinates, bake, links and bounds passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
