// Included by dynamics.cpp. Navigation uses the very same diagonals and
// heights as the renderer and the RP3D collider. Geometry stays in world space.
V3 terrainNormal(V3 a,V3 b,V3 c){
    auto u=b-a,v=c-a;
    V3 normal{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
    return normal*(1.f/length(normal));
}
V3 terrainNormal(const Terrain& t,V3 p){
    double x=t.gridX(p.x),z=t.gridZ(p.z);
    int i=int(std::floor(x)),j=int(std::floor(z));
    if(!t.endless){i=std::clamp(i,0,t.n-2);j=std::clamp(j,0,t.n-2);}
    auto b=t.point(i,j+1),c=t.point(i+1,j);
    if(x-i+z-j<=1)return terrainNormal(t.point(i,j),b,c);
    return terrainNormal(c,b,t.point(i+1,j+1));
}

// A line can change its underlying height plane only at an integer X, Z,
// or X+Z in grid coordinates. Traverse those events in order, including
// the crossing of the diagonal inside a single cell.
template<class Visit>
void terrainSegments(const Terrain& t,V3 a,V3 b,Visit visit){
    float begin=0,end=1,half=t.span*.5f;
    auto clip=[&](float p,float v){
        if(std::abs(v)<1.e-7f)return std::abs(p)<=half;
        float l=(-half-p)/v,h=(half-p)/v;
        begin=std::max(begin,std::min(l,h));end=std::min(end,std::max(l,h));
        return begin<=end;
    };
    auto d=b-a;
    if(!t.endless&&(!clip(a.x,d.x)||!clip(a.z,d.z)))return;
    float step=t.step();
    struct Event {
        float next,delta;
        Event(float p,float v,float begin){
            if(std::abs(v)<1.e-7f){next=delta=2;return;}
            if(v<0){p=-p;v=-v;}
            delta=1.f/v;
            next=begin+(std::floor(p+v*begin)+1-(p+v*begin))*delta;
        }
    };
    auto x=float(std::fmod(t.gridX(a.x),2.)),z=float(std::fmod(t.gridZ(a.z),2.));
    Event events[]={{x,d.x/step,begin},{z,d.z/step,begin},{x+z,(d.x+d.z)/step,begin}};
    int eventsLimit=t.endless?int(std::min(65536.f,8+2*(std::abs(d.x)+std::abs(d.z))/step)):t.n*4+4;
    for(int i=0;i<eventsLimit;++i){
        float next=std::min({end,events[0].next,events[1].next,events[2].next});
        if(!visit(begin,next)||next>=end)return;
        begin=next;
        for(auto& e:events)if(e.next<=next)e.next+=e.delta;
    }
}
float terrainHit(const Terrain& t,V3 a,V3 b){
    if(!t.valid())return 1;
    auto delta=b-a;
    auto distance=[&](float f){
        auto p=a+delta*f;
        return p.y-t.height(p.x,p.z);
    };
    float result=1;
    terrainSegments(t,a,b,[&](float begin,float end){
        float da=distance(begin),db=distance(end);
        if(da<=0)result=begin;
        else if(db<=0)result=begin+(end-begin)*(da/(da-db));
        else return true;
        return false;
    });
    return result;
}

// Clockwise convex faces in the XZ plane. Cutting an oriented obstacle out
// of a triangle produces convex fragments. Segment provenance lets us
// stitch partial shared edges even at T-junctions created by different cuts.
struct NavSurface {
    static constexpr float epsilon=1.e-5f;
    static float area(V3 a,V3 b,V3 c){
        return (b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x);
    }
    static float flat2(V3 a,V3 b){
        auto d=b-a;return d.x*d.x+d.z*d.z;
    }
    static bool same(V3 a,V3 b){return flat2(a,b)<1.e-8f;}
    struct Vertex {V3 p;int incoming;};
    using Polygon=std::vector<Vertex>;
    struct Portal { V3 left,right;int to,next; };
    struct Face { V3 center;int first,count,head{-1}; };
    struct Cell { int begin{},end{}; };
    std::vector<V3> vertices;
    std::vector<Portal> links;
    std::vector<Face> faces;
    std::vector<Cell> cells;
    float radius{};

    // Conservative Minkowski expansion of the wall by a vertical capsule.
    // Keeps even a low wall blocking, but passes under floating scenery.
    struct Cutter {
        V3 centre{},bounds{};
        std::array<V3,3> axes{};
        std::array<float,3> half{};
        Cutter(const Box& box,float r){
            const float toe=ground(box.role)?maxStep:0.f;
            float top=std::max(1.7f,3.5f*r);
            float span=std::max(0.f,(top-toe)*.5f-r);
            centre=box.c-V3{0,(toe+top)*.5f,0};
            axes=box.axes;
            for(int i=0;i<3;++i){
                half[i]=box.half[i]+r+.085f+span*std::abs(axes[i].y);
                V3 axis=axes[i]*half[i];
                bounds=bounds+V3{std::abs(axis.x),std::abs(axis.y),std::abs(axis.z)};
            }
        }
        bool hit(V3 p,V3 q)const{
            float low=0,high=1;
            for(int i=0;i<3;++i){
                float x=dot(p-centre,axes[i]),v=dot(q-p,axes[i]),r=half[i]-.0005f;
                if(std::abs(v)<1.e-7f){if(std::abs(x)>r)return false;continue;}
                float a=(-r-x)/v,b=(r-x)/v;
                low=std::max(low,std::min(a,b));high=std::min(high,std::max(a,b));
                if(low>high)return false;
            }
            return true;
        }
    };
    std::vector<Cutter> cutters;
    // Shortcuts are checked against all planes crossed by the segment,
    // not just the height at its endpoints or sampled pixels.
    bool direct(const Terrain& t,V3 a,V3 b)const{
        if(same(a,b))return true;
        auto d=b-a;
        float xmin=std::min(a.x,b.x),xmax=std::max(a.x,b.x);
        float zmin=std::min(a.z,b.z),zmax=std::max(a.z,b.z);
        std::vector<const Cutter*> possible;
        for(auto& c:cutters)
            if(c.centre.x+c.bounds.x>=xmin&&c.centre.x-c.bounds.x<=xmax&&
               c.centre.z+c.bounds.z>=zmin&&c.centre.z-c.bounds.z<=zmax)possible.push_back(&c);
        bool good=true;
        terrainSegments(t,a,b,[&](float u,float v){
            V3 p=a+d*u,q=a+d*v;
            if(v-u>1.e-6f&&terrainNormal(t,(p+q)*.5f).y<walkable)return good=false;
            p.y=t.height(p.x,p.z);q.y=t.height(q.x,q.z);
            for(auto* wall:possible)if(wall->hit(p,q))return good=false;
            return true;
        });
        return good;
    }

    struct Baker {
        NavSurface& mesh;
        struct Edge {V3 a,b;int face,next;};
        std::vector<int> heads;
        std::vector<Edge> edges;
        explicit Baker(NavSurface& m):mesh(m){}
        void edge(Vertex a,Vertex b,int face){
            V3 d=b.p-a.p;
            float len=d.x*d.x+d.z*d.z;
            if(len<=epsilon*epsilon)return;
            auto param=[&](V3 p){
                return ((p.x-a.p.x)*d.x+(p.z-a.p.z)*d.z)/len;
            };
            for(int k=heads[b.incoming];k>=0;k=edges[k].next){
                const auto& other=edges[k];
                if(face==other.face)continue;
                float l=std::max(0.f,param(other.b)),h=std::min(1.f,param(other.a));
                if(h<=l||(h-l)*(h-l)*len<1.e-8f)continue;
                V3 left=a.p+d*l,right=a.p+d*h;
                auto link=[&](int from,int to,V3 p,V3 q){
                    auto& first=mesh.faces[from].head;
                    mesh.links.push_back({p,q,to,first});first=int(mesh.links.size())-1;
                };
                link(face,other.face,left,right);link(other.face,face,right,left);
            }
            edges.push_back({a.p,b.p,face,heads[b.incoming]});
            heads[b.incoming]=int(edges.size())-1;
        }
        void add(const Polygon& poly){
            if(poly.size()<3)return;
            V3 centre{};float measure=0;
            Vertex prev=poly.back();
            for(auto v:poly){
                centre=centre+v.p;
                measure+=area(poly[0].p,prev.p,v.p);
                prev=v;
            }
            if(measure>=-1.e-7f)return;
            centre=centre*(1.f/float(poly.size()));
            int id=int(mesh.faces.size());
            mesh.faces.push_back({centre,int(mesh.vertices.size()),int(poly.size())});
            for(auto v:poly){edge(prev,v,id);mesh.vertices.push_back(v.p);prev=v;}
        }
        // Keep outside pieces of a convex obstacle, successively clipping
        // the remainder against its other planes.
        void subtract(const Polygon& poly,const Cutter& c,std::vector<Polygon>& out){
            struct Plane {V3 n;float offset;};
            std::array<Plane,6> planes{};int count=0;
            for(int i=0;i<3;++i)for(float sign:{1.f,-1.f}){
                auto n=c.axes[i]*sign;
                float min=-missing,max=missing;
                for(auto& p:poly){
                    float s=dot(p.p-c.centre,n)-c.half[i];
                    min=std::min(min,s);max=std::max(max,s);
                }
                if(min>=-epsilon){out.push_back(poly);return;}
                if(max>epsilon)planes[count++]={n,c.half[i]};
            }
            Polygon inside=poly;
            for(int k=0;k<count&&!inside.empty();++k){
                int support=int(heads.size());heads.push_back(-1);
                Polygon next,outside;
                const auto& plane=planes[k];
                auto distance=[&](V3 p){return dot(p-c.centre,plane.n)-plane.offset;};
                Vertex a=inside.back();float da=distance(a.p);
                for(auto b:inside){
                    float db=distance(b.p);
                    if((da>0)!=(db>0)){
                        auto split=a.p+(b.p-a.p)*(da/(da-db));
                        outside.push_back({split,da>0?b.incoming:support});
                        next.push_back({split,da>0?support:b.incoming});
                    }
                    (db>0?outside:next).push_back(b);a=b;da=db;
                }
                if(outside.size()>=3)out.push_back(std::move(outside));
                inside=std::move(next);
            }
        }
        void outer(Polygon& poly,V3 axis,float limit){
            if(poly.empty())return;
            int support=int(heads.size());heads.push_back(-1);
            Polygon next;
            auto a=poly.back();float da=dot(axis,a.p)-limit;
            for(auto b:poly){
                float db=dot(axis,b.p)-limit;
                if((da<=0)!=(db<=0)){
                    auto x=a.p+(b.p-a.p)*(da/(da-db));
                    next.push_back({x,da>0?support:b.incoming});
                }
                if(db<=0)next.push_back(b);
                a=b;da=db;
            }
            poly=std::move(next);
        }
        void triangle(const Polygon& input,const std::vector<int>& candidates,float limit){
            if(terrainNormal(input[0].p,input[1].p,input[2].p).y<walkable)return;
            bool border=false;
            for(auto v:input)if(std::max(std::abs(v.p.x),std::abs(v.p.z))>limit)border=true;
            if(!border&&candidates.empty()){add(input);return;}
            std::vector<Polygon> current{input},next;
            if(border)for(V3 axis:{V3{1,0,0},V3{-1,0,0},V3{0,0,1},V3{0,0,-1}})
                outer(current.front(),axis,limit);
            if(current.front().size()<3)return;
            for(int id:candidates){
                next.clear();
                for(auto& poly:current)subtract(poly,mesh.cutters[id],next);
                if(next.empty())return;
                current.swap(next);
            }
            for(auto& poly:current)add(poly);
        }
        void build(const Terrain& t){
            int n=t.n;
            float half=t.span*.5f,step=t.step(),limit=half-mesh.radius-.02f;
            heads.assign(3*n*n,-1);edges.reserve(6*n*n);
            mesh.faces.reserve(2*n*n);mesh.vertices.reserve(6*n*n);
            mesh.links.reserve(6*n*n);mesh.cells.resize(n*n);
            // Bin by projected bounds. Large vertical or overhanging objects
            // are still tested against the triangle's actual Y coordinates.
            int bins=std::min(n-1,32);
            std::vector<std::vector<int>> binsAt(bins*bins);
            auto tile=[&](int id){return id*bins/(n-1);};
            auto at=[&](float s){return std::clamp(int((s+half)/step),0,n-2);};
            for(int i=0;i<int(mesh.cutters.size());++i){
                const auto& c=mesh.cutters[i];
                auto lo=c.centre-c.bounds,hi=c.centre+c.bounds;
                if(lo.x>limit||lo.z>limit||hi.x< -limit||hi.z< -limit)continue;
                for(int z=tile(at(lo.z));z<=tile(at(hi.z));++z)
                    for(int x=tile(at(lo.x));x<=tile(at(hi.x));++x)
                        binsAt[z*bins+x].push_back(i);
            }
            Polygon trianglePoints(3);
            std::vector<int> local;
            for(int z=0;z<n-1;++z)for(int x=0;x<n-1;++x){
                int k=z*n+x;
                auto a=t.point(x,z),b=t.point(x,z+1),c=t.point(x+1,z),d=t.point(x+1,z+1);
                local.clear();
                for(int i:binsAt[tile(z)*bins+tile(x)]){
                    const auto& item=mesh.cutters[i];
                    auto lo=item.centre-item.bounds,hi=item.centre+item.bounds;
                    if(d.x<lo.x||d.z<lo.z||a.x>hi.x||a.z>hi.z)continue;
                    if(std::max({a.y,b.y,c.y,d.y})<lo.y||std::min({a.y,b.y,c.y,d.y})>hi.y)continue;
                    local.push_back(i);
                }
                auto& range=mesh.cells[k];
                range.begin=int(mesh.faces.size());
                // Edges on X, Z and the local diagonal share stable keys.
                trianglePoints={{a,3*k},{b,3*k+1},{c,3*k+2}};
                triangle(trianglePoints,local,limit);
                trianglePoints={{c,3*(k+1)+1},{b,3*k+2},{d,3*(k+n)}};
                triangle(trianglePoints,local,limit);
                range.end=int(mesh.faces.size());
            }
        }
    };
    void bake(const Terrain& t,const std::vector<Box>& boxes,float r){
        radius=r;
        for(auto& b:boxes)if(b.active&&(b.role==Role::Wall||ground(b.role)))cutters.emplace_back(b,r);
        Baker(*this).build(t);
    }
    std::vector<V3> triangles()const{
        std::vector<V3> out;out.reserve(vertices.size());
        for(auto f:faces)for(int i=2;i<f.count;++i){
            V3 a=vertices[f.first],b=vertices[f.first+i-1],c=vertices[f.first+i];
            if(area(a,b,c)<-1.e-7f)out.insert(out.end(),{a,b,c});
        }
        return out;
    }
    // Projection is limited to a neighbourhood of the requested endpoint.
    // A wall or steep ridge in the middle of a route cannot be jumped.
    int locate(const Terrain& t,V3& p)const{
        const float half=t.span*.5f,window=radius+.39f;
        if(!finite(p)||std::max(std::abs(p.x),std::abs(p.z))>half+.005f)return -1;
        auto cell=[&](float s){return std::clamp(int((s+half)/t.step()),0,t.n-2);};
        int best=-1;float d2=window*window;
        V3 clipped=p;
        for(int z=cell(p.z-window);z<=cell(p.z+window);++z)
            for(int x=cell(p.x-window);x<=cell(p.x+window);++x){
                auto range=cells[z*t.n+x];
                for(int id=range.begin;id<range.end;++id){
                    auto& f=faces[id];bool inside=true;
                    V3 prev=vertices[f.first+f.count-1];
                    for(int i=0;i<f.count;++i){
                        auto v=vertices[f.first+i];
                        if(area(prev,v,p)>epsilon)inside=false;
                        float len=flat2(prev,v);
                        if(len>epsilon*epsilon){
                            V3 u=v-prev;
                            float k=std::clamp(((p.x-prev.x)*u.x+(p.z-prev.z)*u.z)/len,0.f,1.f);
                            auto q=prev+u*k;
                            if(float score=flat2(q,p);score<d2){d2=score;clipped=q;best=id;}
                        }
                        prev=v;
                    }
                    if(inside){p.y=t.height(p.x,p.z);return id;}
                }
            }
        p=clipped;return best;
    }

    // Ordered shared edges define a corridor. The funnel keeps only its
    // forced corners, independent of the number of crossed triangles.
    std::vector<V3> pull(V3 from,V3 to,const std::vector<int>& corridor)const{
        std::vector<V3> out;
        V3 apex=from,left=from,right=from;
        size_t li=0,ri=0;
        for(size_t i=0;i<=corridor.size();++i){
            V3 l=i==corridor.size()?to:links[corridor[i]].left;
            V3 r=i==corridor.size()?to:links[corridor[i]].right;
            if(area(apex,right,r)>=-epsilon){
                if(same(apex,right)||area(apex,left,r)<-epsilon){right=r;ri=i;}
                else{
                    if(!same(apex,left))out.push_back(left);
                    apex=left;right=left;ri=li;i=li;continue;
                }
            }
            if(area(apex,left,l)<=epsilon){
                if(same(apex,left)||area(apex,right,l)>epsilon){left=l;li=i;}
                else{
                    if(!same(apex,right))out.push_back(right);
                    apex=right;left=right;li=ri;i=ri;
                }
            }
        }
        if(out.empty()||!same(out.back(),to))out.push_back(to);
        return out;
    }
    std::vector<V3> path(const Terrain& t,V3 a,V3 b)const{
        int start=locate(t,a),end=locate(t,b);
        if(start<0||end<0)return {};
        if(start==end||direct(t,a,b))return {b};
        struct Visit {
            int id;
            float cost,estimate;
            bool operator<(const Visit& v)const{return estimate!=v.estimate?estimate>v.estimate:id>v.id;}
        };
        std::priority_queue<Visit> queue;
        std::vector<float> cost(faces.size(),-missing);
        std::vector<int> parent(faces.size(),-1),prev(faces.size(),-1);
        queue.push({start,0,0});cost[start]=0;
        while(!queue.empty()){
            auto here=queue.top();queue.pop();
            if(here.cost!=cost[here.id])continue;
            if(here.id==end)break;
            auto& face=faces[here.id];
            for(int k=face.head;k>=0;k=links[k].next){
                int next=links[k].to;
                auto p=faces[next].center;
                float g=here.cost+length(p-face.center);
                if(g>=cost[next])continue;
                prev[next]=k;parent[next]=here.id;cost[next]=g;
                queue.push({next,g,g+length(p-faces[end].center)});
            }
        }
        if(prev[end]<0)return {};
        std::vector<int> corridor;
        for(int id=end;id!=start;id=parent[id])corridor.push_back(prev[id]);
        std::reverse(corridor.begin(),corridor.end());
        auto corners=pull(a,b,corridor);
        // Straighten any remaining detour where a shorter valid segment
        // leaves the centre-weighted A* corridor.
        std::vector<V3> result;
        for(size_t i=0;i<corners.size();){
            size_t j=std::min(i+18,corners.size()-1);
            while(j>i&&!direct(t,a,corners[j]))--j;
            a=corners[j];result.push_back(a);i=j+1;
        }
        return result;
    }
};
