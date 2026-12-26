#include "fuya/graph.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace fuya::studio;
namespace {
void require(bool ok,const char* what){
    if(!ok)throw std::runtime_error(what);
}
void smoke(){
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
}
int main(){
    try{
        smoke();custom();storage();
        std::cout<<"Graph tests passed: execution, edits, branches, cycles, persistence and malformed data\n";
        return 0;
    }catch(const std::exception& ex){
        std::cerr<<ex.what()<<'\n';return 1;
    }
}
