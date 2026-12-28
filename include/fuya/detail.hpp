#pragma once
#include <cmath>
namespace fuya::studio {
// Distance thresholds in units of the model's largest world-space extent.
struct DetailPolicy {
    bool enabled{true};
    int preview{-1};
    float nearRatio{6},farRatio{18};
    bool operator==(const DetailPolicy&)const=default;
};
inline bool validDetail(const DetailPolicy& p){
    return p.preview>=-1&&p.preview<=2&&p.nearRatio>=.5f&&p.nearRatio<=100.f&&
           p.farRatio>=p.nearRatio+.25f&&p.farRatio<=250.f;
}
template<class Writer>void writeDetail(Writer& out,const DetailPolicy& p){
    out.word(p.enabled);out.word(p.preview+1);out.real(p.nearRatio);out.real(p.farRatio);
}
template<class Reader>void readDetail(Reader& in,DetailPolicy& p){
    p.enabled=in.flag();p.preview=int(in.count(3))-1;p.nearRatio=in.real();p.farRatio=in.real();
}
inline int detailIndex(const DetailPolicy& p,float distanceSquared,float diameter){
    if(!p.enabled)return 0;
    if(p.preview>=0)return p.preview;
    float mid=p.nearRatio*diameter,low=p.farRatio*diameter;
    return distanceSquared>low*low?2:distanceSquared>mid*mid?1:0;
}
}
