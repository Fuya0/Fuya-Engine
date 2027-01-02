#include "fuya/graph.hpp"
#include "fuya/core.hpp"
#include <array>
#include <chrono>

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace fuya::studio;
namespace {
void require(bool ok,const char* what){
    if(!ok)throw std::runtime_error(what);
}
void catalogContract(){
    // These positions are the serialized v20 IDs. An addition may append, but
    // changing an existing command's key or ID is a compatibility break.
    constexpr std::string_view oldKinds[]{"script","body","drive","spin","logic","label","joint","collider","vehicle"};
    constexpr std::string_view oldOps[]{"start","contact","leave","key","every","after","receive",
        "score","ifscore","add","compare","send","hide","show","color","move","velocity",
        "impulse","hint","sound","win","lose","scene","tag","set",
        "entry","call","return","ifarg","ifresult","torque","angular","motor","release","gravity","point","winch","powertrain"};
    require(componentCatalog().size()==size_t(ComponentKind::Count)&&logicCatalog().size()==size_t(LogicOp::Count),
            "incomplete catalogs");
    for(size_t i=0;i<std::size(oldKinds);++i)
        require(findComponent(oldKinds[i])&&size_t(findComponent(oldKinds[i])->kind)==i,"legacy component ID");
    for(size_t i=0;i<std::size(oldOps);++i)
        require(findLogic(oldOps[i])&&size_t(findLogic(oldOps[i])->op)==i,"legacy command ID");
    require(!describeComponent(ComponentKind(-1))&&!describeComponent(ComponentKind::Count)&&!findComponent("")&&
            !findComponent("Body")&&!findLogic("unknown")&&!describeLogic(LogicOp(-1))&&!describeLogic(LogicOp::Count),
            "invalid descriptor lookup");
    std::string why;
    for(auto& spec:logicCatalog()){
        require(findLogic(spec.key)==&spec&&describeLogic(spec.op)==&spec&&*spec.label&&*spec.help&&
                spec.group<LogicGroup::Count,"node lookup and metadata");
        auto node=makeLogicNode(spec.op,1,0,0);
        if(spec.op==LogicOp::Sound)node.text="sound.wav";
        require(node.op==spec.op&&validateLogic(LogicGraph{{node}},why),"node factory does not validate");
    }
    using enum ComponentKind;
    using enum ComponentSpace;
    for(auto& spec:componentCatalog()){
        require(findComponent(spec.key)==&spec&&describeComponent(spec.kind)==&spec&&*spec.label,
                "component lookup and metadata");
        require(!spec.supports(ComponentSpace(1)),"invalid space supported");
        for(auto space:{Planar,Spatial}){
            std::vector<Component> parts;
            auto add=[&](){return attachComponent(parts,spec.kind,space,why,spec.kind==Script?"move.lua":"");};
            const bool accepted=add();
            require(accepted==spec.supports(space),"factory bypassed supported space");
            if(!accepted){require(parts.empty()&&!why.empty(),"failed attachment mutated owner");continue;}
            require(parts.size()==1+size_t(spec.needsBody)&&parts.back().kind==spec.kind&&
                    (!spec.needsBody||parts.front().kind==Body)&&why.empty()&&
                    validateComponents(parts,why,int(space)),"attachment or dependency invalid");
            auto first=parts;
            const auto* data=parts.data();
            if(spec.singleton){
                require(!add()&&parts.data()==data&&parts==first&&!why.empty(),"singleton rollback");
                first.push_back(parts.back());first.back().enabled=false;
                require(!validateComponents(first,why,int(space)),"disabled singleton duplication");
            }else require(add()&&parts.size()==first.size()+1,"repeatable component rejected or second body added");
        }
    }
    auto body=makeComponent(Body,true);
    auto vehicle=makeComponent(Vehicle,true);
    require(!vehicle.value("drivetrain")&&!validateComponents({vehicle},why,2),"legacy vehicle defaults");
    std::vector<Component> rig;
    require(attachComponent(rig,Vehicle,Spatial,why)&&rig[0].value("mass")==1200&&
            rig[1].value("drivetrain")==1,"vehicle authoring defaults");
    body.params["mass"]=44;
    std::vector<Component> customBody{body};
    require(attachComponent(customBody,Drive,Planar,why)&&customBody[0]==body&&
            customBody[1].value("speed")==240,"user body or planar defaults overwritten");
    std::vector<Component> full(maxComponents-1,makeComponent(Spin,true));
    const auto original=full;
    require(!attachComponent(full,Vehicle,Spatial,why)&&full==original,"body dependency exceeds capacity");
    require(!attachComponent(full,Script,Spatial,why)&&full==original,"empty script path accepted");
    require(!attachComponent(full,Count,Spatial,why)&&full==original,"unknown kind accepted");
    require(attachComponent(full,Body,Spatial,why)&&full.size()==maxComponents,"last slot unavailable");
}

void smoke(){
    {
    LogicGraph links;
    using enum LogicOp;
    for(auto op:{OnTouch,IfScore,AddScore,Win,Lose})
        links.nodes.push_back(makeLogicNode(op,int(links.nodes.size())+1,20,20));
    std::string why;
    require(connectLogic(links,1,false,2,why)&&connectLogic(links,2,true,3,why)&&
            connectLogic(links,2,false,4,why)&&connectLogic(links,3,false,5,why),"connect flow");
    require(!connectLogic(links,3,false,2,why)&&links.find(3)->next==5,"cycle changed flow");
    require(!connectLogic(links,2,false,1,why)&&!connectLogic(links,4,false,3,why),"invalid sockets");
    eraseLogicNode(links,3);
    require(links.find(2)->other==0&&validateLogic(links,why),"dangling condition");
    auto body=makeComponent(ComponentKind::Body,true);
    require(!validateComponents({body,body},why),"duplicate body");
    body.params["mass"]=0;
    require(!validateComponents({body},why),"invalid mass");
    }
    GraphState state;
    auto graph=gameGraph();
    std::string error;
    require(validateGraph(graph,error),"starter graph");
    require(graphSounds(graph).size()==4,"audio references");
    auto step=[&](GraphEvent e,int score=0){return runGraph(graph,state,e,score,3);};
    auto enter=step(GraphEvent::Enter);
    require(enter.handled&&enter.messages.size()==1&&state.sequence==1,"entry event");
    auto jump=step(GraphEvent::Jump);
    require(jump.handled&&jump.jump==10.5f&&jump.sounds.at(0)=="jump.wav","jump");
    auto pickup=step(GraphEvent::Pickup);
    require(pickup.score==1&&pickup.messages.empty()&&pickup.sounds.at(0)=="crystal.wav","pickup");
    auto lock=step(GraphEvent::Portal,1);
    require(lock.handled&&!lock.win&&!lock.lose&&lock.messages.size()==1&&state.path.back()==10,"locked exit");
    auto unlock=step(GraphEvent::Pickup,2);
    require(unlock.score==3&&unlock.messages.size()==1&&state.path.back()==5,"unlock");
    auto finish=step(GraphEvent::Portal,3);
    require(finish.win&&!finish.lose&&finish.sounds.at(0)=="portal.wav","victory");
    auto death=step(GraphEvent::Danger,3);
    require(!death.win&&death.lose&&death.sounds.at(0)=="fall.wav","failure");
    require(state.last==GraphEvent::Danger&&state.sequence==7,"trace");
    graph.find(2)->value=-500;
    require(step(GraphEvent::Pickup,1).score==0,"score floor");
    graph.find(2)->value=500;
    require(step(GraphEvent::Pickup,std::numeric_limits<int>::max()-1).score==std::numeric_limits<int>::max(),"score limit");
    graph.find(14)->value=6.25f;
    require(step(GraphEvent::Jump).jump==6.25f,"editing changes behavior");
    eraseGraphNode(graph,14);
    require(!step(GraphEvent::Jump).handled&&state.path.back()==15,"disconnected event leaves last trace");
}
void custom(){
    using enum GraphOp;
    Graph simple{{
        {1,Pickup,10,90,0,"",2},
        {2,AddCounter,20,30,1,"",3},
        {3,CounterTest,10,30,2,"",4,5},
        {4,SetScore,-50,44,15,"",6},
        {5,Message,-4,44,0,"first"},
        {6,Compare,3,16,15,"",7,8},
        {7,Win,2,88,0,""},
        {8,Lose,2,77,0,""}
    }};
    GraphState state;
    auto trigger=[&](){return runGraph(simple,state,GraphEvent::Pickup,0,0);};
    auto first=trigger();
    require(state.counter==1&&first.messages.size()==1&&!first.win,"counter test false");
    auto second=trigger();
    require(state.counter==2&&second.score==15&&second.win,"counter test true");
    simple.find(6)->value=17;
    require(trigger().lose,"alternate branch");
    auto before=simple;
    std::string err;
    require(!connectGraph(simple,6,true,2,err)&&simple==before&&!err.empty(),"cycle rollback");
    require(!connectGraph(simple,2,false,1,err),"event cannot receive wire");
    require(!connectGraph(simple,7,false,2,err),"terminal cannot send wire");
    require(!connectGraph(simple,2,true,5,err),"bad alternate");
    require(connectGraph(simple,6,true,0,err)&&!trigger().lose,"unplug");
    require(connectGraph(simple,6,true,7,err)&&trigger().win,"reroute");
    eraseGraphNode(simple,7);
    require(!simple.find(6)->next&&!simple.find(6)->other,"delete and remove wires");
    simple.find(5)->next=5;
    require(!validateGraph(simple,err),"self loop");
    auto oldSeq=state.sequence;
    auto invalid=runGraph(simple,state,GraphEvent::Pickup,77,0);
    require(!invalid.handled&&invalid.score==77&&state.sequence==oldSeq,"invalid graphs are inert");
}
void storage(){
    std::string error;
    auto original=gameGraph();
    auto blob=encodeGraph(original);
    Graph restored;
    require(decodeGraph(blob,restored,error)&&original==restored,"binary round trip");
    for(std::size_t n=0;n<blob.size();++n)
        require(!decodeGraph(std::string_view(blob).substr(0,n),restored,error)&&restored==original,"truncation rollback");
    require(!decodeGraph(blob+"x",restored,error),"trailing bytes");
    require(!decodeGraph("unknown",restored,error),"unknown version");
    require(decodeGraph(encodeGraph({}),restored,error)&&restored.nodes.empty(),"empty graph");
    auto reject=[&](auto modify){
        auto graph=original;modify(graph);
        require(!validateGraph(graph,error)&&!error.empty(),"malformed graph accepted");
        bool threw=false;try{encodeGraph(graph);}catch(const std::invalid_argument&){threw=true;}
        require(threw,"encode invalid graph");
    };
    reject([](Graph& g){g.nodes.push_back(g.nodes.back());});
    reject([](Graph& g){g.find(13)->op=GraphOp::Enter;});
    reject([](Graph& g){g.find(1)->next=99;});
    reject([](Graph& g){g.find(2)->x=std::numeric_limits<float>::infinity();});
    reject([](Graph& g){g.find(2)->value=std::numeric_limits<float>::quiet_NaN();});
    reject([](Graph& g){g.find(14)->value=-3;});
    reject([](Graph& g){g.find(3)->text="../unsafe.wav";});
    reject([](Graph& g){g.find(10)->text.assign(256,'x');});
    reject([](Graph& g){g.find(10)->text="\xf0\x80\x80\x80";});
    reject([](Graph& g){g.find(10)->text="\xed\xaf\x80";});
    reject([](Graph& g){g.nodes.resize(maxGraphNodes+1);});
}

// Measure a fixed save, load and play cycle independently of process startup.
void benchmarkGraph(){
    using Clock=std::chrono::steady_clock;
    const auto original=gameGraph();
    std::array<double,120> samples{};
    std::string error;
    unsigned checksum=0;
    for(unsigned round=0;round<samples.size()+10;++round){
        checksum=0;
        const auto start=Clock::now();
        for(unsigned i=0;i<128;++i){
            Graph graph;
            GraphState state;
            require(decodeGraph(encodeGraph(original),graph,error)&&graph==original,"graph round trip");
            const auto pickup=runGraph(graph,state,GraphEvent::Pickup,2,3);
            const auto portal=runGraph(graph,state,GraphEvent::Portal,pickup.score,3);
            require(pickup.score==3&&portal.win&&state.sequence==2,"graph execution changed");
            checksum+=unsigned(pickup.score)+unsigned(portal.win);
        }
        const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        if(round>=10)samples[round-10]=ms;
    }
    const auto t=fuya::summarizeFrames(samples);
    require(t.count==samples.size(),"missing graph timing");
    std::cout<<"1,graph,128,"<<t.count<<','<<checksum<<','<<t.p50<<','<<t.p95<<','<<t.p99<<','<<t.peak<<'\n';
}
}
int main(int argc,char** argv){
    try{
        if(argc==2&&std::string_view(argv[1])=="--benchmark"){benchmarkGraph();return 0;}
        catalogContract();smoke();custom();storage();
        std::cout<<"Graph tests passed: catalogs, atomic attachment, execution, edits, branches, cycles, persistence and malformed data\n";
        return 0;
    }catch(const std::exception& ex){
        std::cerr<<ex.what()<<'\n';return 1;
    }
}
