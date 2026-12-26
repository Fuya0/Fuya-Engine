#pragma once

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
