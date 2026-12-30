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

LogicNode* LogicGraph::find(int id){for(auto& n:nodes)if(n.id==id)return &n;return nullptr;}
const LogicNode* LogicGraph::find(int id) const{for(auto& n:nodes)if(n.id==id)return &n;return nullptr;}

namespace {
// Catalog order follows the component palette. The serialized enum order is
// independent, so UI reordering cannot reassign on-disk types.
constexpr ComponentDescriptor componentsByPalette[]{
    {ComponentKind::Body,    "body",    "物理体",   true, false,false},
    {ComponentKind::Collider,"collider","子碰撞体", false,true, false},
    {ComponentKind::Joint,   "joint",   "关节",     false,true, false},
    {ComponentKind::Vehicle, "vehicle", "车辆",     true, true, true},
    {ComponentKind::Drive,   "drive",   "移动控制", true, true, false},
    {ComponentKind::Spin,    "spin",    "旋转",     false,false,false},
    {ComponentKind::Logic,   "logic",   "逻辑图",   false,false,false},
    {ComponentKind::Label,   "label",   "界面文字", false,false,false},
    {ComponentKind::Script,  "script",  "Lua 脚本", false,false,false}
};
constexpr LogicDescriptor commands[]{
    {LogicOp::OnStart,"start","场景开始",LogicGroup::Event,"进入场景时执行一次。"},
    {LogicOp::OnTouch,"contact","接触开始",LogicGroup::Event,"物理体开始接触时执行，可按对方标签过滤。"},
    {LogicOp::OnLeave,"leave","接触结束",LogicGroup::Event,"两个物理体分离时执行。"},
    {LogicOp::OnKey,"key","按下按键",LogicGroup::Event,"从松开变为按下时执行一次。"},
    {LogicOp::Every,"every","重复计时",LogicGroup::Event,"按指定秒数重复触发。"},
    {LogicOp::After,"after","延时触发",LogicGroup::Event,"进入场景后等待指定秒数，触发一次。"},
    {LogicOp::OnSignal,"receive","收到信号",LogicGroup::Event,"在当前场景监听同名信号。"},
    {LogicOp::AddScore,"score","增加分数",LogicGroup::Data,"给场景分数加上一个整数。"},
    {LogicOp::IfScore,"ifscore","比较分数",LogicGroup::Condition,"分数达到阈值时走“是”，否则走“否”。"},
    {LogicOp::AddValue,"add","累加变量",LogicGroup::Data,"为同名共享变量增加数值。"},
    {LogicOp::IfValue,"compare","比较变量",LogicGroup::Condition,"变量达到阈值时走“是”，否则走“否”。"},
    {LogicOp::Send,"send","发送信号",LogicGroup::Data,"通知监听同一主题的所有组件。"},
    {LogicOp::Hide,"hide","隐藏对象",LogicGroup::Object,"隐藏选中的目标对象。"},
    {LogicOp::Show,"show","显示对象",LogicGroup::Object,"让目标对象重新显示。"},
    {LogicOp::Tint,"color","设置颜色",LogicGroup::Object,"设置目标颜色。"},
    {LogicOp::MoveTo,"move","设置位置",LogicGroup::Object,"将目标放到指定坐标。"},
    {LogicOp::Velocity,"velocity","设置速度",LogicGroup::Object,"直接改变物理体的速度。"},
    {LogicOp::Impulse,"impulse","施加冲量",LogicGroup::Object,"向物理体施加瞬时冲量。"},
    {LogicOp::Hint,"hint","显示提示",LogicGroup::Flow,"在游戏画面上显示一段时间的文字。"},
    {LogicOp::Sound,"sound","播放音效",LogicGroup::Flow,"播放已导入的 WAV 音效。"},
    {LogicOp::Win,"win","胜利",LogicGroup::Flow,"本局胜利。"},
    {LogicOp::Lose,"lose","失败",LogicGroup::Flow,"本局失败。"},
    {LogicOp::SwitchScene,"scene","切换场景",LogicGroup::Flow,"打开另一个场景。"},
    {LogicOp::IfTag,"tag","检查标签",LogicGroup::Condition,"比较目标物理体的标签，按结果选择分支。"},
    {LogicOp::SetValue,"set","设置变量",LogicGroup::Data,"用指定数值覆盖同名共享变量。"},
    {LogicOp::Function,"entry","函数入口",LogicGroup::Function,"从调用节点进入函数，读取本次传入的参数。"},
    {LogicOp::Call,"call","调用函数",LogicGroup::Function,"调用本组件内的函数，从返回节点接收结果。"},
    {LogicOp::Return,"return","返回数值",LogicGroup::Function,"将数值交还调用者，随后从调用节点的输出继续。"},
    {LogicOp::IfArg,"ifarg","比较参数",LogicGroup::Function,"本次传入参数达到阈值时走“是”。"},
    {LogicOp::IfResult,"ifresult","比较返回值",LogicGroup::Function,"最近的返回值达到阈值时走“是”。"},
    {LogicOp::Torque,"torque","角冲量",LogicGroup::Joint,"对物理体施加一次旋转冲量。"},
    {LogicOp::AngularVelocity,"angular","设置角速度",LogicGroup::Joint,"设置角速度，单位为度每秒。"},
    {LogicOp::Motor,"motor","驱动电机",LogicGroup::Joint,"设置关节电机的速度和最大力矩。"},
    {LogicOp::ReleaseJoint,"release","断开关节",LogicGroup::Joint,"释放目标物体的关节。"},
    {LogicOp::Gravity,"gravity","重力倍率",LogicGroup::Joint,"修改目标物体受重力影响的比例。"},
    {LogicOp::PointImpulse,"point","定点冲量",LogicGroup::Joint,"在指定世界坐标施加冲量。"},
    {LogicOp::Winch,"winch","控制绞盘",LogicGroup::Joint,"操作目标的绞盘，可挂钩、收线、停止、放线或脱钩。"},
    {LogicOp::Powertrain,"powertrain","传动与维修",LogicGroup::Joint,"控制车辆的差速锁、分动箱或修复部件。"},
};

template<class Row,size_t N,class Id>
consteval auto catalogIndex(const Row (&rows)[N],Id Row::* member){
    static_assert(N==size_t(Id::Count),"Every serialized type requires one descriptor");
    std::array<const Row*,N> index{};
    for(size_t i=0;i<N;++i){
        const auto n=size_t(rows[i].*member);
        if(n>=N||index[n]||rows[i].key.empty()||!*rows[i].label)throw "Invalid catalog entry";
        for(size_t j=0;j<i;++j)if(rows[i].key==rows[j].key)throw "Duplicate catalog key";
        index[n]=&rows[i];
    }
    return index;
}
constexpr auto componentById=catalogIndex(componentsByPalette,&ComponentDescriptor::kind);
constexpr auto logicById=catalogIndex(commands,&LogicDescriptor::op);
}
std::span<const ComponentDescriptor> componentCatalog() noexcept{return componentsByPalette;}
const ComponentDescriptor* describeComponent(ComponentKind kind) noexcept{
    return size_t(kind)<componentById.size()?componentById[size_t(kind)]:nullptr;
}
const ComponentDescriptor* findComponent(std::string_view key) noexcept{
    for(auto& spec:componentsByPalette)if(spec.key==key)return &spec;
    return nullptr;
}
std::span<const LogicDescriptor> logicCatalog() noexcept{return commands;}
const LogicDescriptor* describeLogic(LogicOp op) noexcept{
    return size_t(op)<logicById.size()?logicById[size_t(op)]:nullptr;
}
const LogicDescriptor* findLogic(std::string_view key) noexcept{
    for(auto& spec:commands)if(spec.key==key)return &spec;
    return nullptr;
}

Component makeComponent(ComponentKind kind,bool spatial){
    Component c;c.kind=kind;
    switch(kind){
    case ComponentKind::Body:
        c.params={{"mode",0},{"shape",0},{"mass",1},{"gravity",0},{"bounce",.1},{"friction",.2},
                  {"vx",0},{"vy",0},{"vz",0},{"rotate",1},{"angularDrag",.05},{"ccd",1},
                  {"wx",0},{"wy",0},{"wz",0},{"surface",0},{"gripScale",1},{"drag",0},{"water",0},{"waterDrag",1.5},{"buoyancy",.45}};break;
    case ComponentKind::Collider:
        c.params={{"shape",0},{"x",0},{"y",0},{"z",0},{"sx",1},{"sy",1},{"sz",1},{"rx",0},{"ry",0},{"rz",0}};
        break;
    case ComponentKind::Vehicle:
        c.params={{"track",1.78},{"wheelbase",2.56},{"radius",.39},{"rest",.53},{"travel",.36},{"spring",36000},
                  {"damping",4400},{"grip",1.18},{"steer",30},{"accel",10},{"brake",16},{"speed",14},
                  {"reverse",6},{"follow",1},{"shell",1},{"wheelWidth",.32},{"fullWheel",0},{"towCamera",0},
                  {"drivetrain",0},{"layout",0},{"engineTorque",420},{"finalDrive",4.1},{"lowRatio",2.6},
                  {"diffLock",0},{"low",0},{"damage",0},{"fragility",1},{"shiftKeys",1}};
        break;
    case ComponentKind::Joint:
        c.params={{"kind",0},{"target",0},{"axis",2},{"ax",0},{"ay",0},{"az",0},{"bx",0},{"by",0},{"bz",0},
                  {"length",0},{"stiffness",60},{"damping",6},{"rod",spatial?.1:0.},{"limit",0},{"min",-90},{"max",90},{"motor",0},{"torque",0},{"collide",0},
                  {"wrap",0},{"winch",0},{"attached",1},{"auto",0},{"minLength",.1},{"maxLength",100},{"reel",2},{"pull",0}};break;
    case ComponentKind::Drive:
        c.params={{"speed",spatial?6.:240.},{"accel",spatial?40.:1600.},{"jump",0}};break;
    case ComponentKind::Spin:c.params={{"speed",60},{"axis",spatial?1.:2.}};break;
    case ComponentKind::Label:
        c.channel="得分  {score}";
        c.params={{"x",24},{"y",24},{"w",230},{"h",48},{"size",20},{"color",0xffffff},{"panel",1},{"align",1}};
        break;
    default:break;
    }
    return c;
}

void configureVehicleBody(Component& body){
    if(body.kind!=ComponentKind::Body)throw std::invalid_argument("Expected Body component");
    body.enabled=true;
    body.params["mode"]=1;body.params["shape"]=0;body.params["mass"]=1200;
    body.params["gravity"]=-18;body.params["rotate"]=1;body.params["angularDrag"]=.9;
    body.params["bounce"]=.02;body.params["friction"]=.4;
}

bool attachComponent(std::vector<Component>& list,ComponentKind kind,ComponentSpace space,
                     std::string& error,std::string_view script){
    const auto* spec=describeComponent(kind);
    if(!spec){error="未知组件类型";return false;}
    if(!spec->supports(space)){error="此组件不支持当前场景维度";return false;}
    if((kind==ComponentKind::Script)!=!script.empty()||script.find('\0')!=script.npos){
        error="请检查组件引用的 Lua 文件";return false;
    }
    const bool createBody=spec->needsBody&&std::none_of(list.begin(),list.end(),
        [](const auto& part){return part.kind==ComponentKind::Body;});
    if(list.size()+size_t(createBody)>=maxComponents){error="每个对象最多 16 个组件";return false;}
    const bool spatial=space==ComponentSpace::Spatial;
    auto next=list;
    if(createBody){
        auto& body=next.emplace_back(makeComponent(ComponentKind::Body,spatial));
        if(kind==ComponentKind::Vehicle)configureVehicleBody(body);
        else if(kind!=ComponentKind::Collider)body.params["mode"]=1;
    }
    auto& part=next.emplace_back(makeComponent(kind,spatial));
    if(kind==ComponentKind::Vehicle)
        for(auto key:{"fullWheel","towCamera","drivetrain","damage"})part.params[key]=1;
    if(kind==ComponentKind::Script)part.script=script;
    if(!validateComponents(next,error,int(space)))return false;
    list.swap(next);
    return true;
}

LogicNode makeLogicNode(LogicOp op,int id,float x,float y){
    LogicNode n;n.id=id;n.op=op;n.x=x;n.y=y;
    using enum LogicOp;
    switch(op){
    case OnKey:n.text="action";break;
    case OnSignal:case Send:n.text="signal";n.value=1;break;
    case Every:case After:case AddScore:case IfScore:n.value=1;break;
    case AddValue:case SetValue:case IfValue:n.text="count";n.value=1;break;
    case Hint:n.text="完成";n.value=2;break;
    case Tint:n.value=0x47e5bb;break;
    case Impulse:case Velocity:case PointImpulse:n.b=5;break;
    case Torque:n.c=10;break;
    case AngularVelocity:n.c=90;break;
    case Gravity:n.value=-9.81f;break;
    case Winch:case Powertrain:n.value=1;break;
    case Motor:n.a=500;n.value=90;break;
    case Return:n.input="$arg";break;
    default:break;
    }
    return n;
}

bool validateLogic(const LogicGraph& graph,std::string& error){
    error.clear();
    auto fail=[&](const char* why){error=why;return false;};
    if(graph.nodes.size()>maxGraphNodes)return fail("单张逻辑图最多 128 个节点");
    std::map<int,size_t> index;
    for(size_t i=0;i<graph.nodes.size();++i){
        const auto& n=graph.nodes[i];
        if(n.id<=0||n.id>idLimit||!index.emplace(n.id,i).second)return fail("无效或重复的节点编号");
        if(!describeLogic(n.op)||n.target< -1)return fail("无效的逻辑节点类型或目标");
        if(!validText(n.text)||!validText(n.input))return fail("请使用不含控制字符、长度不超过 255 字节的文字");
        if(n.op==LogicOp::Sound&&!wav(n.text))return fail("请选择项目内的 WAV 音效");
        for(float f:{n.x,n.y,n.a,n.b,n.c,n.px,n.py,n.pz})if(!std::isfinite(f)||std::abs(f)>1e6f)return fail("节点位置或向量越界");
        if(!std::isfinite(n.value)||std::abs(n.value)>16777215.f)return fail("节点数值越界");
        if(n.op==LogicOp::Powertrain&&n.input.empty()&&(n.value<0||n.value>4||std::trunc(n.value)!=n.value))
            return fail("请选择传动或维修操作");
        if(n.op==LogicOp::Winch&&n.input.empty()&&(n.value< -2||n.value>2||std::trunc(n.value)!=n.value))
            return fail("请选择绞盘操作");
        if(n.op==LogicOp::Tint&&n.value<0)return fail("颜色超出范围");
        if((n.op==LogicOp::After||n.op==LogicOp::Every)&&n.value<.01f)return fail("计时至少 0.01 秒");
        if((logicTerminal(n.op)&&n.next)||(!logicBranch(n.op)&&n.other))return fail("无效的输出端口");
    }
    std::vector<unsigned char> visited(graph.nodes.size());
    auto visit=[&](auto& self,size_t i)->bool{
        if(visited[i]==1)return fail("连线形成循环，请改用计时事件");
        if(visited[i]==2)return true;
        visited[i]=1;
        auto& n=graph.nodes[i];
        for(int dest:{n.next,n.other}){
            if(!dest)continue;
            auto it=index.find(dest);
            if(it==index.end()||logicSource(graph.nodes[it->second].op))return fail("请选择动作或条件的输入端口");
            if(!self(self,it->second))return false;
        }
        visited[i]=2;
        return true;
    };
    for(size_t i=0;i<graph.nodes.size();++i)if(!visit(visit,i))return false;
    return true;
}

namespace {
// Rank test for the projected (2D) or full (3D) support set. Empty = wedge.
bool spansVolume(const std::vector<HullPoint>& points,int dimension){
    if(points.empty())return true;
    if(points.size()>24||points.size()<3)return false;
    auto delta=[&](const HullPoint& p){
        return HullPoint{p.x-points[0].x,p.y-points[0].y,dimension==2?0.f:p.z-points[0].z};
    };
    for(auto& point:points)for(float v:{point.x,point.y,point.z})
        if(!std::isfinite(v)||std::abs(v)>100)return false;
    for(auto& p:points){
        auto a=delta(p);
        if(a.x*a.x+a.y*a.y+a.z*a.z<1e-12f)continue;
        for(auto& q:points){
            auto b=delta(q);
            HullPoint n{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
            if(n.x*n.x+n.y*n.y+n.z*n.z<1.e-14f)continue;
            if(dimension!=3)return true;
            for(auto& r:points){
                auto d=delta(r);
                if(std::abs(n.x*d.x+n.y*d.y+n.z*d.z)>1e-8f)return true;
            }
            return false;
        }
        return false;
    }
    return false;
}
}
bool validateComponents(const std::vector<Component>& components,std::string& error,int dimension){
    auto fail=[&](const char* why){error=why;return false;};
    error.clear();
    if(components.size()>maxComponents)return fail("每个对象最多 16 个组件");
    if(dimension!=0&&dimension!=2&&dimension!=3)return fail("无效的组件维度");
    std::array<bool,size_t(ComponentKind::Count)> seen{};
    using enum ComponentKind;
    for(auto& c:components){
        const auto* spec=describeComponent(c.kind);
        if(!spec)return fail("未知组件类型");
        if(dimension&&!spec->supports(ComponentSpace(dimension)))return fail("此组件不支持当前场景维度");
        if(spec->singleton&&std::exchange(seen[size_t(c.kind)],true)){
            error=std::string("每个对象只能添加一个")+spec->label;
            return false;
        }
        if((c.kind==Script)!=!c.script.empty())return fail("请检查组件引用的 Lua 文件");
        if(c.kind!=Logic&&(!c.logic.nodes.empty()||!c.functions.empty()))return fail("请把节点添加到逻辑图");
        if(c.kind==Logic){
            if(c.functions.size()>16)return fail("每个组件最多 16 个子图");
            std::map<std::string,size_t> names;
            for(size_t i=0;i<c.functions.size();++i){
                const auto& name=c.functions[i].name;
                if(name.empty()||!validText(name)||!names.emplace(name,i+1).second)return fail("请给每张子图设置不同的名称");
            }
            std::vector<unsigned char> mark(c.functions.size()+1);
            auto check=[&](auto& self,size_t index)->bool{
                if(mark[index]==1)return fail("函数不能递归调用，请检查子图");
                if(mark[index]==2)return true;
                mark[index]=1;
                const auto& graph=index?c.functions[index-1].graph:c.logic;
                if(!validateLogic(graph,error))return false;
                int entries=0;
                for(auto& n:graph.nodes){
                    if(n.op==LogicOp::Function)++entries;
                    else if(index&&logicSource(n.op))return fail("事件入口只能放在主图");
                    if(!index&&n.op==LogicOp::Return)return fail("请在子图内使用返回节点");
                    if(n.op==LogicOp::Call){
                        auto it=names.find(n.text);
                        if(it==names.end())return fail("请选择要调用的函数");
                        if(!self(self,it->second))return false;
                    }
                }
                if(entries!=(index?1:0))return fail("每张子图需要一个函数入口，主图使用事件入口");
                mark[index]=2;return true;
            };
            for(size_t i=0;i<mark.size();++i)if(!check(check,i))return false;
        }
        if(c.channel.size()>256||c.channel.find('\0')!=std::string::npos)return fail("标签或界面文字过长");
        if(c.params.size()>32)return fail("每个组件最多 32 个参数");
        for(auto& [key,v]:c.params){
            if(key.empty()||key.size()>40||!std::isfinite(v)||
                std::abs(v)>(c.kind==Label&&key=="color"?16777215.:1e6))return fail("组件参数越界");
        }
        auto option=[&](const char* key,int last){
            double x=c.value(key);return x>=0&&x<=last&&x==std::floor(x);
        };
        if(c.kind==Body){
            if(!option("water",1)||c.value("buoyancy",.45)<0||c.value("buoyancy",.45)>2||
               c.value("waterDrag",1.5)<0||c.value("waterDrag",1.5)>10)return fail("请检查水体浮力和阻力");
            if(!option("surface",4)||c.value("gripScale",1)<0||c.value("gripScale",1)>4||c.value("drag")<0||c.value("drag")>30)
                return fail("请检查路面类型、抓地倍率和滚动阻力");
            if(!option("mode",2)||!option("shape",1)||c.value("mass",1)<.001||
               c.value("bounce")<0||c.value("bounce")>1||c.value("friction")<0||c.value("friction")>1)
                return fail("请检查质量、弹性和摩擦系数");
        }
        if(c.kind==Joint){
            if(!option("winch",1)||!option("wrap",1)||!option("attached",1)||std::abs(c.value("auto"))>1||
               std::trunc(c.value("auto"))!=c.value("auto")||c.value("reel",2)<0||c.value("pull")<0||
               c.value("minLength",.1)<.01||c.value("maxLength",100)<c.value("minLength",.1))
                return fail("请检查绞盘方向、拉力和绳长范围");
            if(c.value("stiffness")<0||c.value("damping")<0||c.value("rod")<0)return fail("刚度、阻尼和直径不能为负");
            if(!option("kind",5)||!option("target",idLimit)||!option("axis",2)||c.value("length")<0||
               !option("limit",1)||!option("collide",1)||c.value("min",-90)>c.value("max",90)||c.value("torque")<0)
                return fail("请检查关节类型、目标、角度和力矩");
        }
        if(c.kind!=Collider&&!c.hull.empty())return fail("只有子碰撞体可以定义凸包");
        if(c.kind==Collider){
            if(!option("shape",2)||c.value("sx",1)<.001||c.value("sy",1)<.001||c.value("sz",1)<.001)
                return fail("请检查子碰撞体的形状和尺寸");
            if(!spansVolume(c.hull,dimension))return fail("凸包需要非共线的平面点或非共面的空间点，最多 24 点");
        }
        if(c.kind==Vehicle){
            if(!option("drivetrain",1)||!option("layout",2)||!option("diffLock",1)||!option("low",1)||
               !option("damage",1)||!option("shiftKeys",1)||c.value("engineTorque",420)>5000||
               c.value("finalDrive",4.1)<.1||c.value("finalDrive",4.1)>20||c.value("lowRatio",2.6)<1||
               c.value("lowRatio",2.6)>10||c.value("fragility",1)>10)
                return fail("请检查传动比、引擎扭矩和损伤倍率");
            if(!option("towCamera",1)||!option("fullWheel",1)||!option("follow",1)||!option("shell",1)||c.value("travel",.36)>c.value("rest",.53))return fail("请检查车辆悬挂行程");
            for(auto key:{"radius","rest","track","wheelbase","travel","wheelWidth"})
                if(c.value(key,1)<.01)return fail("车轮与悬挂尺寸过小");
            for(auto& param:c.params)if(param.second<0)return fail("车辆参数不能为负");
        }
        if(c.kind==Body&&(!option("rotate",1)||!option("ccd",1)||c.value("angularDrag")<0))
            return fail("请检查旋转与连续检测参数");
        if(c.kind==Label&&(c.value("color")<0||!option("align",2)))return fail("无效的文字颜色或对齐方式");
    }
    return true;
}

bool connectLogic(LogicGraph& graph,int source,bool alternate,int target,std::string& error){
    auto* node=graph.find(source);
    if(!node||logicTerminal(node->op)||(alternate&&!logicBranch(node->op))){
        error="该节点没有这个输出端口";return false;
    }
    auto& port=alternate?node->other:node->next;
    const int old=std::exchange(port,target);
    if(validateLogic(graph,error))return true;
    port=old;return false;
}
void eraseLogicNode(LogicGraph& graph,int id){
    std::erase_if(graph.nodes,[&](const auto& n){return n.id==id;});
    for(auto& n:graph.nodes){
        if(n.next==id)n.next=0;
        if(n.other==id)n.other=0;
    }
}

} // namespace fuya::studio
