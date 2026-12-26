#include "fuya/graph.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace fuya::studio {
namespace {
// The format is little-endian, length prefixed and independent of compiler ABI.
constexpr int idLimit=1'000'000;
constexpr int textLimit=255;
bool validText(std::string_view s){
    if(s.size()>textLimit)return false;
    for(std::size_t i=0;i<s.size();){
        const auto c=static_cast<unsigned char>(s[i++]);
        if(c<32||c==127)return false;
        if(c<128)continue;
        if(c<0xc2||c>0xf4)return false;
        int count=c<0xe0?1:c<0xf0?2:3;
        unsigned code=c&((1u<<(6-count))-1u);
        for(int j=0;j<count;++j){
            if(i>=s.size())return false;
            unsigned byte=static_cast<unsigned char>(s[i++]);
            if((byte&0xc0)!=0x80)return false;
            code=(code<<6)|(byte&63);
        }
        if((count==2&&code<2048)||(count==3&&code<65536)||
           (code>=0xd800&&code<=0xdfff)||code>0x10ffff)return false;
    }
    return true;
}
bool wav(std::string_view name){
    if(name.empty())return true; // Unbound editor node.
    if(name.size()<5||name.find_first_of("/\\:*?\"<>|")!=name.npos)return false;
    auto s=name.substr(name.size()-4);
    return s[0]=='.'&&(s[1]=='W'||s[1]=='w')&&(s[2]=='A'||s[2]=='a')&&(s[3]=='V'||s[3]=='v');
}
struct Reader {
    std::string_view bytes;
    std::uint32_t word(){
        if(bytes.size()<4)throw std::invalid_argument("节点数据不完整");
        std::uint32_t value{};
        for(int i=0;i<4;++i)value|=std::uint32_t(static_cast<unsigned char>(bytes[i]))<<(i*8);
        bytes.remove_prefix(4);
        return value;
    }
    int bounded(int max){
        auto value=word();
        if(value>static_cast<unsigned>(max))throw std::invalid_argument("节点数据超出范围");
        return int(value);
    }
    float number(){return std::bit_cast<float>(word());}
    std::string text(){
        auto len=static_cast<std::size_t>(bounded(textLimit));
        if(len>bytes.size())throw std::invalid_argument("节点文本不完整");
        std::string out(bytes.substr(0,len));bytes.remove_prefix(len);return out;
    }
};
int addClamped(int a,int b,int lower){
    return int(std::clamp<long long>(static_cast<long long>(a)+b,lower,std::numeric_limits<int>::max()));
}
} // namespace

const GraphNode* Graph::find(int id)const{
    for(auto& node:nodes)if(node.id==id)return &node;
    return nullptr;
}
GraphNode* Graph::find(int id){
    for(auto& node:nodes)if(node.id==id)return &node;
    return nullptr;
}

bool validateGraph(const Graph& graph,std::string& error){
    error.clear();
    auto fail=[&](std::string why){error=std::move(why);return false;};
    if(graph.nodes.size()>maxGraphNodes)return fail("一个场景最多有 128 个逻辑节点");
    std::map<int,std::size_t> ids;
    std::array<bool,5> sources{};
    for(std::size_t i=0;i<graph.nodes.size();++i){
        auto& n=graph.nodes[i];
        if(n.id<1||n.id>idLimit||!ids.emplace(n.id,i).second)return fail("节点编号无效或重复");
        if(n.op<GraphOp::Enter||n.op>=GraphOp::Count)return fail("未知节点类型");
        if(graphSource(n.op)&&std::exchange(sources[int(n.op)],true))return fail("同一事件只能有一个入口");
        if(!std::isfinite(n.x)||!std::isfinite(n.y)||std::abs(n.x)>8192||std::abs(n.y)>8192)
            return fail("节点坐标超出画布范围");
        if(!std::isfinite(n.value)||std::abs(n.value)>1000000)return fail("节点数值超出范围");
        if(n.op==GraphOp::Impulse&&(n.value<.1f||n.value>60.f))return fail("跳跃速度范围为 0.1 至 60");
        if(n.op!=GraphOp::Impulse&&std::trunc(n.value)!=n.value)return fail("分数与计数器只支持整数");
        if(!validText(n.text))return fail("节点文本需为单行 UTF-8，最多 255 字节");
        if(n.op==GraphOp::Sound&&!wav(n.text))return fail("请选择项目中的 WAV 音效");
        if(graphTerminal(n.op)&&(n.next||n.other))return fail("结算节点不能继续连线");
        if(n.other&&!graphBranch(n.op))return fail("只有判断节点支持第二个出口");
    }
    // Kahn's algorithm covers all components, including disconnected fragments
    // that an author might later attach to an event.
    std::array<unsigned,maxGraphNodes> incoming{};
    std::array<std::size_t,maxGraphNodes> queue{};
    std::size_t count=0;
    for(auto& n:graph.nodes)for(int out:{n.next,n.other}){
        if(!out)continue;
        auto it=ids.find(out);
        if(it==ids.end())return fail("连线引用的目标已被移除");
        if(graphSource(graph.nodes[it->second].op))return fail("事件节点没有输入端口");
        ++incoming[it->second];
    }
    for(std::size_t i=0;i<graph.nodes.size();++i)if(!incoming[i])queue[count++]=i;
    for(std::size_t i=0;i<count;++i){
        auto& n=graph.nodes[queue[i]];
        for(int out:{n.next,n.other})if(out){
            auto index=ids.at(out);
            if(--incoming[index]==0)queue[count++]=index;
        }
    }
    if(count!=graph.nodes.size())return fail("连线形成循环，已保留原始逻辑");
    return true;
}

bool connectGraph(Graph& graph,int source,bool alternate,int target,std::string& error){
    auto* node=graph.find(source);
    if(!node||graphTerminal(node->op)||(alternate&&!graphBranch(node->op))){
        error="无效的输出端口";return false;
    }
    auto& dest=alternate?node->other:node->next;
    int before=std::exchange(dest,target);
    if(validateGraph(graph,error))return true;
    dest=before;return false;
}
void eraseGraphNode(Graph& graph,int id){
    std::erase_if(graph.nodes,[id](auto& n){return n.id==id;});
    for(auto& n:graph.nodes){
        if(n.next==id)n.next=0;
        if(n.other==id)n.other=0;
    }
}
std::vector<std::string> graphSounds(const Graph& graph){
    std::vector<std::string> names;
    for(auto& n:graph.nodes)if(n.op==GraphOp::Sound&&!n.text.empty()&&
        std::find(names.begin(),names.end(),n.text)==names.end())names.push_back(n.text);
    return names;
}

GraphResult runGraph(const Graph& graph,GraphState& state,GraphEvent event,int score,int goal){
    GraphResult result;
    result.score=score;
    if(event<GraphEvent::Enter||event>GraphEvent::Danger)return result;
    const GraphNode* source=nullptr;
    for(auto& node:graph.nodes)if(int(node.op)==int(event)){source=&node;break;}
    if(!source||!source->next)return result;
    std::string error;
    if(!validateGraph(graph,error))return result;
    result.handled=true;
    state.path.clear();
    state.last=event;++state.sequence;
    // A validated acyclic graph follows one branch per condition. Every
    // reachable action can execute at most once per event dispatch.
    for(auto* n=source;n&&state.path.size()<maxGraphNodes;){
        state.path.push_back(n->id);
        bool yes=true;
        switch(n->op){
        case GraphOp::AddScore:result.score=addClamped(result.score,int(n->value),0);break;
        case GraphOp::SetScore:result.score=std::max(0,int(n->value));break;
        case GraphOp::Goal:yes=result.score>=goal;break;
        case GraphOp::Compare:yes=result.score>=int(n->value);break;
        case GraphOp::AddCounter:state.counter=addClamped(state.counter,int(n->value),std::numeric_limits<int>::min());break;
        case GraphOp::CounterTest:yes=state.counter>=int(n->value);break;
        case GraphOp::Impulse:result.jump=n->value;break;
        case GraphOp::Sound:if(!n->text.empty())result.sounds.push_back(n->text);break;
        case GraphOp::Message:if(!n->text.empty())result.messages.push_back(n->text);break;
        case GraphOp::Win:result.win=true;return result;
        case GraphOp::Lose:result.lose=true;return result;
        default:break;
        }
        auto next=yes?n->next:n->other;
        n=next?graph.find(next):nullptr;
    }
    return result;
}

std::string encodeGraph(const Graph& graph){
    std::string error;
    if(!validateGraph(graph,error))throw std::invalid_argument(error);
    std::string bytes="FVG1";
    auto write=[&](std::uint32_t v){
        for(int i=0;i<4;++i)bytes.push_back(char((v>>(8*i))&255u));
    };
    write(std::uint32_t(graph.nodes.size()));
    for(auto& n:graph.nodes){
        write(n.id);write(unsigned(n.op));
        for(float v:{n.x,n.y,n.value})write(std::bit_cast<std::uint32_t>(v));
        write(n.next);write(n.other);write(std::uint32_t(n.text.size()));bytes+=n.text;
    }
    return bytes;
}

bool decodeGraph(std::string_view bytes,Graph& graph,std::string& error){
    if(bytes.size()>65536||!bytes.starts_with("FVG1")){
        error="未知或过大的逻辑图数据";return false;
    }
    try{
        Reader reader{bytes.substr(4)};
        const int count=reader.bounded(maxGraphNodes);
        Graph temp;
        for(int i=0;i<count;++i){
            GraphNode n;
            n.id=reader.bounded(idLimit);n.op=GraphOp(reader.bounded(int(GraphOp::Count)-1));
            n.x=reader.number();n.y=reader.number();n.value=reader.number();
            n.next=reader.bounded(idLimit);n.other=reader.bounded(idLimit);n.text=reader.text();
            temp.nodes.push_back(std::move(n));
        }
        if(!reader.bytes.empty()){error="逻辑图包含多余的数据";return false;}
        if(!validateGraph(temp,error))return false;
        graph=std::move(temp);return true;
    }catch(const std::invalid_argument& e){error=e.what();return false;}
}

Graph gameGraph(){
    using enum GraphOp;
    return {{
        {1,Pickup,0,0,0,"",2},
        {2,AddScore,196,0,1,"",3},
        {3,Sound,392,0,0,"crystal.wav",4},
        {4,Goal,588,0,0,"",5},
        {5,Message,784,0,0,"传送门已解锁"},
        {6,Portal,0,102,0,"",7},
        {7,Goal,196,102,0,"",8,10},
        {8,Sound,392,102,0,"portal.wav",9},
        {9,Win,588,102,0,""},
        {10,Message,392,204,0,"还需要更多水晶"},
        {11,Enter,588,204,0,"",12},
        {12,Message,784,204,0,"收集水晶，开启传送门"},
        {13,Jump,0,306,0,"",14},
        {14,Impulse,196,306,10.5f,"",15},
        {15,Sound,392,306,0,"jump.wav"},
        {16,Danger,588,306,0,"",17},
        {17,Sound,784,306,0,"fall.wav",18},
        {18,Lose,980,306,0,""}
    }};
}

} // namespace fuya::studio
