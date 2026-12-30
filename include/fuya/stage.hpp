#pragma once

#include "fuya/canvas.hpp"
#include "fuya/project.hpp"
#include "fuya/stream.hpp"

#include <memory>
#include <string_view>

namespace fuya::studio {

// Shared by the editor, preview and standalone player. Call load when project
// assets change. The host owns the viewport and clip surrounding draw().
class Stage {
public:
    Stage();
    ~Stage();
    void load(const Project& project);
    // Optional first-view request after load. draw() also works without it.
    bool beginLoad(const Project& project,int sceneId);
    void draw(Canvas& canvas, const Project& project, const World* world, float time, bool debug=false, bool preview=false);
    void play(std::string_view asset);
    void stop();
    StreamProfile streaming() const;
    // Adopt an already prepared view at a frame boundary. Retire at most
    // one CPU batch per stage and leave the current view active if busy.
    bool tryAdopt(Stage& prepared);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::future<void> releasing_;
};

} // namespace fuya::studio
