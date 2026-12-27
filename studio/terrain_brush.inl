// Mouse rays and terrain brushes use the collision surface's triangle split.
namespace {
constexpr const char* tasks9[]{"警戒","巡逻","追击","近战","搜查","返回","包抄","撤退"};
constexpr const char* conditions9[]{"始终","可近战","看见玩家","警觉中","残血","丢失目标","远离驻地","近距离"};
constexpr const char* motions9[]{"待机","跑步","攻击","受击","倒下","疾跑","跳跃","闪避"};
bool hitTerrain(const Terrain& t,V3 eye,V3 ray,V3& hit){
    if(!t.valid())return false;
    float delta=std::clamp(t.step()*.35f,.05f,1.f);
    float last=0;
    for(float f=delta;f<std::max(1100.f,t.span*2.5f);f+=delta){
        V3 p=eye+ray*f;
        if(std::abs(p.x)>t.span*.5f||std::abs(p.z)>t.span*.5f)continue;
        if(p.y>t.height(p.x,p.z)){last=f;continue;}
        if(last==0)return false;
        float high=f;
        for(int i=0;i<11;++i){
            float mid=(last+high)*.5f;
            V3 test=eye+ray*mid;
            if(test.y>t.height(test.x,test.z))last=mid;else high=mid;
        }
        hit=eye+ray*high;
        return true;
    }
    return false;
}
}
bool App::brushTerrain(V3 point,float dt,bool reverse){
    auto& m=s.project.space;auto& t=m.terrain;
    if(!sculpt||s.running||!t.valid()||brushSize<=0)return false;
    brushSize=std::max(brushSize,t.step());
    bool changed=false;
    auto ensureUndo=[&](){if(!sculptStroke){s.mark();sculptStroke=true;}changed=true;};
    if(brush>=6&&!m.frontier.enabled)return false;
    auto before=brush<4?t.heights:std::vector<float>{};
    int extent=int(std::ceil(brushSize/t.step()));
    int cx=int(std::round((point.x+t.span*.5f)/t.step()));
    int cz=int(std::round((point.z+t.span*.5f)/t.step()));
    for(int z=std::max(0,cz-extent);z<=std::min(t.n-1,cz+extent);++z){
        for(int x=std::max(0,cx-extent);x<=std::min(t.n-1,cx+extent);++x){
            auto d=t.point(x,z)-point;
            float u=std::max(0.f,1-std::hypot(d.x,d.z)/brushSize);
            if(!u)continue;
            int idx=z*t.n+x;
            float k=u*u*(3-2*u)*brushRate*std::clamp(dt,.005f,.08f);
            if(brush>=6){
                int mode=reverse&&brush!=8?(brush==6?7:6):brush;
                unsigned char mask=mode==8?0:mode==7?1:static_cast<unsigned char>(16*(floraKind+1)+floraPressure-1);
                if(mask!=(t.foliage.empty()?0:t.foliage[idx])){
                    ensureUndo();
                    if(t.foliage.empty())t.foliage.resize(t.heights.size());
                    t.foliage[idx]=mask;
                }
            }else if(brush==4||brush==5){
                int sign=(brush==4)!=reverse?1:-1;
                int added=std::max(1,int(k*120));
                auto next=static_cast<unsigned char>(std::clamp(t.paint[idx]+sign*added,0,255));
                if(next!=t.paint[idx]){ensureUndo();t.paint[idx]=next;}
            }else{
                float v=before[idx];
                if(brush==0||brush==1)v+=((brush==0)!=reverse?1.f:-1.f)*k;
                else if(brush==2)v=std::lerp(v,plane,std::min(1.f,k*2));
                else{
                    float sum=0;
                    for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j)
                        sum+=before[std::clamp(z+i,0,t.n-1)*t.n+std::clamp(x+j,0,t.n-1)];
                    v=std::lerp(v,sum/9,std::min(1.f,k*3));
                }
                auto next=std::clamp(v,-120.f,120.f);
                if(next!=t.heights[idx]){ensureUndo();t.heights[idx]=next;}
            }
        }
    }
    if(changed&&snapSurface&&brush<4){
        Terrain previous=t;previous.heights=std::move(before);
        for(auto& o:m.objects)o.pos.y+=t.height(o.pos.x,o.pos.z)-previous.height(o.pos.x,o.pos.z);
    }
    return changed;
}
