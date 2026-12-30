#pragma once

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuya::studio {

// Links are stable node IDs, never pointers into an editable vector.
// An output of zero ends the current action chain. Conditions have two outputs.
enum class GraphEvent { Enter, Jump, Pickup, Portal, Danger };
enum class GraphOp {
    Enter, Jump, Pickup, Portal, Danger,
    AddScore, SetScore, Goal, Compare, Sound, Impulse, Message, Win, Lose,
    AddCounter, CounterTest, Count
};
struct GraphNode {
    int id{};
    GraphOp op{};
    float x{},y{},value{};
    std::string text;
    int next{},other{};
    bool operator==(const GraphNode&) const=default;
};
struct Graph {
    std::vector<GraphNode> nodes;
    bool operator==(const Graph&) const=default;
    GraphNode* find(int id);
    const GraphNode* find(int id) const;
};
inline constexpr int maxGraphNodes=128;
inline constexpr bool graphSource(GraphOp op){return op>=GraphOp::Enter&&op<=GraphOp::Danger;}
inline constexpr bool graphBranch(GraphOp op){return op==GraphOp::Goal||op==GraphOp::Compare||op==GraphOp::CounterTest;}
inline constexpr bool graphTerminal(GraphOp op){return op==GraphOp::Win||op==GraphOp::Lose;}

// Runtime data belongs to a single scene instance, never to the saved graph.
enum class ComponentKind { Script, Body, Drive, Spin, Logic, Label, Joint, Collider, Vehicle, Count };
// Values in ComponentKind/LogicOp are persisted. Keys are stable across
// locale and UI ordering. Catalog views and lookup results live for the process.
enum class ComponentSpace { Planar=2, Spatial=3 };
struct ComponentDescriptor {
    ComponentKind kind;
    std::string_view key;
    const char* label;
    bool singleton,needsBody,spatialOnly;
    constexpr bool supports(ComponentSpace space)const noexcept{
        return space==ComponentSpace::Spatial||(!spatialOnly&&space==ComponentSpace::Planar);
    }
};
std::span<const ComponentDescriptor> componentCatalog() noexcept;
const ComponentDescriptor* describeComponent(ComponentKind) noexcept;
const ComponentDescriptor* findComponent(std::string_view key) noexcept;

enum class LogicOp {
    OnStart, OnTouch, OnLeave, OnKey, Every, After, OnSignal,
    AddScore, IfScore, AddValue, IfValue, Send, Hide, Show, Tint, MoveTo, Velocity,
    Impulse, Hint, Sound, Win, Lose, SwitchScene, IfTag, SetValue,
    Function, Call, Return, IfArg, IfResult, Torque, AngularVelocity, Motor, ReleaseJoint, Gravity, PointImpulse, Winch, Powertrain, Count
};
enum class LogicGroup { Event, Condition, Data, Object, Flow, Function, Joint, Count };
struct LogicDescriptor {
    LogicOp op;
    std::string_view key;
    const char* label;
    LogicGroup group;
    const char* help;
};
std::span<const LogicDescriptor> logicCatalog() noexcept;
const LogicDescriptor* describeLogic(LogicOp) noexcept;
const LogicDescriptor* findLogic(std::string_view key) noexcept;

struct LogicNode {
    int id{};
    LogicOp op{};
    float x{},y{},value{},a{},b{},c{};
    std::string text;
    int target{},next{},other{};
    std::string input;
    bool breakpoint{};
    float px{},py{},pz{};
    bool operator==(const LogicNode&) const=default;
};
struct LogicGraph {
    std::vector<LogicNode> nodes;
    bool operator==(const LogicGraph&) const=default;
    LogicNode* find(int id);
    const LogicNode* find(int id) const;
};
struct LogicFunction {
    std::string name;
    LogicGraph graph;
    bool operator==(const LogicFunction&) const=default;
};
struct HullPoint {
    float x{},y{},z{};
    bool operator==(const HullPoint&) const=default;
};
struct Component {
    std::string script;
    bool enabled{true};
    std::map<std::string,double> params;
    ComponentKind kind{ComponentKind::Script};
    std::string channel;
    LogicGraph logic;
    std::vector<LogicFunction> functions;
    std::vector<HullPoint> hull;
    double value(const char* key,double fallback=0) const{
        auto it=params.find(key);return it==params.end()?fallback:it->second;
    }
    bool operator==(const Component&) const=default;
};
using Behavior3D=Component;
inline constexpr bool logicSource(LogicOp op){return (op>=LogicOp::OnStart&&op<=LogicOp::OnSignal)||op==LogicOp::Function;}
inline constexpr bool logicBranch(LogicOp op){return op==LogicOp::IfScore||op==LogicOp::IfValue||op==LogicOp::IfTag||op==LogicOp::IfArg||op==LogicOp::IfResult;}
inline constexpr bool logicTerminal(LogicOp op){return op==LogicOp::Win||op==LogicOp::Lose||op==LogicOp::SwitchScene||op==LogicOp::Return;}
inline constexpr std::size_t maxComponents=16;
// Raw defaults are kept for legacy projects. Authoring should use attachComponent,
// which checks the full list and appends any missing body before the requested
// component. On failure the original list and references remain untouched.
Component makeComponent(ComponentKind kind,bool spatial);
void configureVehicleBody(Component& body);
bool attachComponent(std::vector<Component>&,ComponentKind,ComponentSpace,
                     std::string& error,std::string_view script={});
LogicNode makeLogicNode(LogicOp op,int id,float x,float y);
bool validateLogic(const LogicGraph&,std::string& error);
bool validateComponents(const std::vector<Component>&,std::string& error,int dimension=0);
bool connectLogic(LogicGraph&,int source,bool alternate,int target,std::string& error);
void eraseLogicNode(LogicGraph&,int id);

struct GraphState {
    GraphEvent last{};
    unsigned sequence{};
    int counter{};
    std::vector<int> path;
};
struct GraphResult {
    bool handled{},win{},lose{};
    int score{};
    float jump{};
    std::vector<std::string> sounds,messages;
};
GraphResult runGraph(const Graph&,GraphState&,GraphEvent,int score,int goal);
bool validateGraph(const Graph&,std::string& error);
bool connectGraph(Graph&,int source,bool alternate,int target,std::string& error);
void eraseGraphNode(Graph&,int id);
std::vector<std::string> graphSounds(const Graph&);
std::string encodeGraph(const Graph&);
bool decodeGraph(std::string_view,Graph&,std::string& error);
Graph gameGraph();

} // namespace fuya::studio
