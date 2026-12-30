// Static model cost and distance controls. Same reducer as the GPU cache.
if(o->shape==Mesh3D::Model&&!o->mesh.empty()&&section("模型精度（LOD）")){
    struct ModelStats {
        std::string file;
        unsigned revision{},parts{},maps{},triangles[3]{};
        bool animated{},uv{};
        void inspect(const Asset& asset){
            std::string parseError;
            GltfModel imported;
            std::vector<GltfVertex> vertices;
            if(gltfName(asset.name)){
                if(asset.parsedGltf)imported=*asset.parsedGltf;
                else if(!parseGltf(asset.data,imported,parseError))return;
                animated=imported.joints||!imported.clips.empty();
                parts=unsigned(imported.parts.size());maps=unsigned(imported.images.size());
                triangles[0]=imported.triangles;
                if(animated||triangles[0]<600)return;
                sampleGltf(imported,{},0,vertices);
            }else{
                std::vector<Vertex3D> corners;
                if(!asset.parsedObj&&!parseObj(asset.data,corners,parseError))return;
                const auto& source=asset.parsedObj?*asset.parsedObj:corners;
                parts=1;triangles[0]=unsigned(source.size()/3);
                uv=std::any_of(source.begin(),source.end(),[](auto& corner){return corner.authoredUV;});
                if(triangles[0]<600)return;
                vertices=detailVertices(source);
            }
            for(int i=1;i<=2;++i){
                auto lod=makeDetailMesh(vertices,imported.parts,i);
                triangles[i]=unsigned(lod.vertices.size()/3);
            }
        }
    };
    static ModelStats info;
    if(info.file!=o->mesh||info.revision!=s.assetRevision){
        info={};info.file=o->mesh;info.revision=s.assetRevision;
        if(auto* asset=p.asset(o->mesh))info.inspect(*asset);
    }
    if(gltfName(o->mesh))ui::TextDisabled("%u 组网格    ·    %u 张内嵌贴图",info.parts,info.maps);
    else ui::TextDisabled("%s",info.uv?"OBJ   ·   原始 UV":"OBJ   ·   轴向投影");
    if(!info.triangles[1]&&!info.triangles[2]){
        ui::Text("%u 个三角面    ·    %s",info.triangles[0],info.animated?"保留动画拓扑":"保留原网格");
    }else{
        auto& policy=o->detail;
        toggle("启用 LOD",policy.enabled);
        ui::BeginDisabled(!policy.enabled);
        int choice=policy.preview+1;
        line("切换模式");
        if(ui::Combo("##detailMode",&choice,"自动切换\0固定原始模型\0固定中景\0固定远景\0")){
            s.mark();policy.preview=choice-1;
        }
        if(!choice){
            number("中景倍数",policy.nearRatio,.08f,.5f,std::min(100.f,policy.farRatio-.25f));
            ui::SetItemTooltip("切换距离 = 倍数 × 模型最大边长");
            number("远景倍数",policy.farRatio,.1f,policy.nearRatio+.25f,250);
            ui::SetItemTooltip("切换距离 = 倍数 × 模型最大边长");
        }
        ui::EndDisabled();
        unsigned fallback=info.triangles[0];
        for(int i=0;i<3;++i){
            if(info.triangles[i])fallback=info.triangles[i];
            float ratio=float(fallback)/std::max(1u,info.triangles[0]);
            auto label=std::format("L{}   {} 面   {:.0f}%{}",i,fallback,100*ratio,info.triangles[i]?"":"  沿用");
            ui::PushStyleColor(ImGuiCol_PlotHistogram,i?IM_COL32(19,119,107,240):IM_COL32(42,93,160,240));
            ui::ProgressBar(ratio,{-1,19*scale},label.c_str());
            ui::PopStyleColor();
        }
    }
}
