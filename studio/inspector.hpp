#pragma once

namespace studio {
struct App;
// Draw inside a dockable host window. Session keeps ownership of project edits.
void drawInspector(App& app);
void drawLiveComponents(App& app,int owner,int& pendingScript);
} // namespace studio
