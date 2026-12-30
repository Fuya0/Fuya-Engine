#pragma once
#include "fuya/project.hpp"
#include "fuya/dynamics.hpp"
namespace fuya::studio {
bool prepareExpedition(World&,const Scene&,Dynamics&,const World* previous,std::string& error);
void advanceExpedition(World&,const Scene&,Dynamics&,const Pad&,float dt,RuntimeProfile&);
}
