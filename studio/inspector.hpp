#pragma once

namespace studio {
struct App;
// Draw inside a dockable host window. Session keeps ownership of project edits.
void drawInspector(App& app);
} // namespace studio
