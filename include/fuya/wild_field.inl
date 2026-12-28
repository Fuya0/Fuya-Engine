// Extended integer lattice. The boundary samples belong to the authored
// field. Render pages, collision, the chart and animation all query this field.
namespace wild {
inline unsigned mix(unsigned x,unsigned z,unsigned seed){
    unsigned h=(x*0x8da6b343u)^(z*0xd8163841u)^(seed*0xcb1ab31fu);
    h=(h^(h>>16))*0x7feb352du;h=(h^(h>>15))*0x846ca68bu;
    return h^(h>>16);
}
inline float blend(float u){u=std::clamp(u,0.f,1.f);return u*u*(3-2*u);}
// Nearest segment in XZ. Control point Y defines the grade at that pin.
inline float road(const Terrain& field,float x,float z,float& grade){
    float best=1.e20f;
    for(size_t i=1;i<field.trailPins.size();++i){
        V3 a=field.trailPins[i-1],d=field.trailPins[i]-a;
        float u=std::clamp(((x-a.x)*d.x+(z-a.z)*d.z)/std::max(.001f,d.x*d.x+d.z*d.z),0.f,1.f);
        float dx=x-a.x-u*d.x,dz=z-a.z-u*d.z,r=dx*dx+dz*dz;
        if(r<best){best=r;grade=a.y+u*d.y;}
    }
    return std::sqrt(best);
}
inline float noise(double x,double z,unsigned seed){
    int u=int(std::floor(x)),v=int(std::floor(z));
    float fx=blend(float(x-u)),fz=blend(float(z-v));
    auto value=[&](int i,int j){return (mix(unsigned(i),unsigned(j),seed)>>8)*(2.f/16777215.f)-1;};
    return std::lerp(std::lerp(value(u,v),value(u+1,v),fx),std::lerp(value(u,v+1),value(u+1,v+1),fx),fz);
}
}
inline float Terrain::sample(int x,int z) const{
    int u=std::clamp(x,0,n-1),v=std::clamp(z,0,n-1);
    float start=heights[v*n+u];
    if(!endless||(u==x&&v==z))return start;
    if(auto* patch=patches.find(x,z);patch&&patch->raised)return patch->height;
    float px=x*step()-span*.5f,pz=z*step()-span*.5f;
    auto band=[&](float period,unsigned offset){
        if(std::abs(x)>65536||std::abs(z)>65536)
            return wild::noise((double(x)*step()-span*.5)/period,(double(z)*step()-span*.5)/period,wildSeed+offset);
        return wild::noise(px/period,pz/period,wildSeed+offset);
    };
    float shelf=band(310,1),crest=1-std::abs(band(135,2)),detail=band(51,3);
    float h=7+relief*(18*shelf+19*crest*crest+5*detail+1.35f*band(21,4));
    float dist=std::max(std::abs(x-u),std::abs(z-v))*step();
    // A broad easement avoids a hard ledge along the handcrafted border.
    h=std::lerp(start,std::max(-2.4f,h),wild::blend(dist/148.f));
    if(trailPins.size()<2)return h;
    float grade=0,r=wild::road(*this,px,pz,grade);
    float weight=1-wild::blend((r-trailWidth-1)/std::max(24.f,6*trailWidth));
    return std::lerp(h,grade,weight*wild::blend(dist/16));
}
inline unsigned char Terrain::trail(int x,int z) const{
    if(x>=0&&z>=0&&x<n&&z<n)return paint[z*n+x];
    if(endless)if(auto* patch=patches.find(x,z);patch&&patch->road>=0)
        return static_cast<unsigned char>(patch->road);
    if(endless&&trailPins.size()>1){
        float y=0,d=wild::road(*this,x*step()-span*.5f,z*step()-span*.5f,y);
        return static_cast<unsigned char>(255*wild::blend((trailWidth+1.2f-d)*.5f));
    }
    return 0;
}
