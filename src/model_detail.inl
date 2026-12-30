// Static simplification on the original, normalized bind mesh. A shared
// position is collapsed only once even across UV and material boundaries.
// Per-corner UV and normal discontinuities stay separate at that position.
DetailMesh makeDetailMesh(const std::vector<GltfVertex>& source,const std::vector<GltfPart>& parts,int level){
    DetailMesh out;
    if((level<1||level>3)||source.size()<3*600||source.size()%3||source.size()>1500000)return out;
    V3 lo=source.front().pos,hi=lo;
    for(auto& v:source){
        auto p=v.pos;
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z))return {};
        lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
        hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
    }
    V3 span=hi-lo;
    float width=std::max({span.x,span.y,span.z});
    if(!(width>1.e-8f)||!std::isfinite(width))return out;
    int resolution=std::clamp(int(std::sqrt(float(source.size())/3)*.22f),12,96);
    if(level==2)resolution/=2;
    if(level==3)resolution=std::clamp(resolution/4,10,16); // static shadow / feedback proxy
    const int side=resolution+1;
    std::vector<int> indices(side*side*side,-1);
    struct Group {
        V3 pos{},normal{};
        float u{},v{},count{};
        bool represented{};
    };
    std::vector<Group> groups;
    groups.reserve(std::min(indices.size(),source.size()/2));
    std::vector<int> ids;ids.reserve(source.size());
    auto cell=[&](float x){return std::clamp(int(.5f+x/width*resolution),0,resolution);};
    for(auto& v:source){
        V3 p=v.pos-lo;
        int& id=indices[(cell(p.z)*side+cell(p.y))*side+cell(p.x)];
        if(id<0){id=int(groups.size());groups.emplace_back();}
        auto& g=groups[id];
        ids.push_back(id);
        g.pos=g.pos+v.pos;g.normal=g.normal+v.normal;
        g.u+=v.u;g.v+=v.v;++g.count;
    }
    for(auto& g:groups){
        g.pos=g.pos*(1/g.count);
        g.u/=g.count;g.v/=g.count;
        g.normal=g.normal*(1/std::max(1.e-9f,std::sqrt(dot3(g.normal,g.normal))));
    }
    // Measure the actual collapse of each original corner, including
    // triangles removed by the reduction. A grid-cell diagonal is a very
    // loose error estimate for sparse, flat or densely sampled meshes.
    float worstSquared=0;
    for(size_t i=0;i<source.size();++i){
        const auto diff=source[i].pos-groups[ids[i]].pos;
        const float squared=dot3(diff,diff);
        if(!std::isfinite(squared))return {};
        worstSquared=std::max(worstSquared,squared);
    }
    out.vertices.reserve(std::min(source.size(),groups.size()*6));
    auto reduce=[&](unsigned begin,unsigned count){
        auto first=unsigned(out.vertices.size());
        for(unsigned i=begin;i<begin+count;i+=3){
            int a=ids[i],b=ids[i+1],c=ids[i+2];
            if(a==b||b==c||c==a)continue;
            auto n=cross3(groups[b].pos-groups[a].pos,groups[c].pos-groups[a].pos);
            if(dot3(n,n)<1.e-22f)continue;
            for(unsigned j=i;j<i+3;++j){
                auto v=source[j];auto& g=groups[ids[j]];
                g.represented=true;
                v.pos=g.pos;
                if(dot3(v.normal,g.normal)>.94f)v.normal=g.normal;
                if(std::abs(v.u-g.u)<.08f&&std::abs(v.v-g.v)<.08f){v.u=g.u;v.v=g.v;}
                out.vertices.push_back(v);
            }
        }
        if(first==out.vertices.size()&&count){
            out.vertices.insert(out.vertices.end(),source.begin()+begin,source.begin()+begin+count);
            for(unsigned i=begin;i<begin+count;++i)groups[ids[i]].represented=true;
        }
        out.sections.emplace_back(first,unsigned(out.vertices.size())-first);
    };
    if(parts.empty())reduce(0,unsigned(source.size()));
    else{
        size_t cursor=0;
        for(auto& p:parts){
            if(p.first!=cursor||p.count%3||p.count>source.size()-cursor)return {};
            reduce(p.first,p.count);cursor+=p.count;
        }
        if(cursor!=source.size())return {};
    }
    if(out.vertices.size()*10>=source.size()*9)return {};
    // Keep such a proxy for explicit artist-selected levels and shadows,
    // but do not use it for automatic substitution if an island vanished.
    if(std::all_of(groups.begin(),groups.end(),[](const Group& g){return g.represented;}))
        out.maxDisplacement=std::sqrt(worstSquared)+width*1.e-6f;
    return out;
}
