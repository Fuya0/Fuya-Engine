#pragma once
#include "fuya/project.hpp"
namespace fuya::studio {
bool fireGraph(World&,const Scene&,GraphEvent);
void advanceSpace(World&,const Scene&,const Pad&,float);
}
