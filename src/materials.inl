// HLSL is compiled in memory for every distinct expression. The shared
// texture stays on the device throughout shading and Direct2D composition.
constexpr std::string_view materialSource = R"FX(
cbuffer Settings : register(b0) {
    float4 pigment;
    float4 dim;
    float4 param;
}

float4 vs(uint i: SV_VertexID) : SV_Position {
    return float4(i == 1 ? 3. : -1., i == 2 ? -3. : 1., 0., 1.);
}
float random(float2 p) {
    float3 u=frac(float3(p.xyx)*float3(.1031,.11369,.13787));
    u+=dot(u,u.yzx+19.19);
    return frac((u.x+u.y)*u.z);
}
float noise(float2 p) {
    float2 cell=floor(p), f=frac(p);
    f=f*f*(3.-2.*f);
    return lerp(lerp(random(cell),random(cell+float2(1.,0.)),f.x),
                lerp(random(cell+float2(0.,1.)),random(cell+1.),f.x),f.y);
}
float cloud(float2 p) {
    float a=noise(p);
    p=mul(float2x2(1.6,-1.2,1.2,1.6),p);
    return a*.57+noise(p)*.29+noise(p*2.35)*.14;
}
float lineAt(float x,float center,float extent,float aa) {
    return 1.-smoothstep(extent,extent+aa,abs(x-center));
}
float3 light(float3 tint,float gain) {
    float3 energy=tint*gain;
    return energy + .22*gain*gain*gain;
}
float4 ps(float4 pos: SV_Position) : SV_Target {
    float2 uv=pos.xy*dim.zw;
    float2 p=uv*2.-1.;
    float2 metric=dim.xy;
    float small=min(metric.x,metric.y);
    float2 q=p*metric/small;
    float r=length(p);
    float2 h=metric*.5;
    float2 d=p*h;
    float2 sides=h-abs(d);
    float corner=min(5.,.12*small);
    float2 a=corner-sides;
    bool sphere=pigment.a>0.;
    float edge=sphere?(1.-r)*small*.5:corner-min(0.,max(a.x,a.y))-length(max(a,0.));
    float aa=max(.14, .52*max(dim.x*dim.z,dim.y*dim.w));
    float opacity=smoothstep(-aa,aa,edge);
    float ar=aa*2./small;
    float z=sqrt(saturate(1.-r*r));
    float3 normal=float3(p,z);
    float3 dir=normalize(float3(-.38,-.58,.74));
    float shade=saturate(dot(normal,dir));
    float3 tint=pigment.rgb;
    float time=param.x;
    float emission=param.y;
    float roughness=param.z;
    float kind=param.w;
    float shine=pow(shade,lerp(100.,9.,roughness));
    float n=2.*random(floor(d*1.6))-1.;
    float diagonal=p.x+.5*p.y;
    float3 color=0.;
    if(kind<1.5) {
        // Anodized metal panels. A dark lower return edge, specular top
        // bevel, inset milled groove and countersunk fasteners read at 30 px.
        float face=sphere?.18+.58*shade:.29+.18*(.5-p.y);
        float streak=noise(float2(d.x*.09,d.y*3.));
        float satin=.43*exp(-4.*abs(diagonal+.37))*(1.-roughness*.65);
        float brushing=(streak-.48)*.08+n*.017;
        color=tint*(face+satin+brushing)+float3(.029,.048,.07);
        if(sphere)color+=shine*.68 + .20*pow(1.-z,2.);
        float bevel=min(2.7,small*.1);
        float facing=saturate(.48-.55*p.y-.18*p.x);
        float3 trim=lerp(tint*.15,tint*.82+.43,facing);
        color=lerp(trim,color,smoothstep(bevel-.5*aa,bevel+aa,edge));
        color*=1.-lineAt(edge,bevel+.32,.38,aa)*.75;
        color+=lineAt(edge,bevel+1.4,.38,aa)*facing*.16;
        if(!sphere && small>19.) {
            float b=min(7.,small*.24);
            float bolt=min(2.35,.058*small);
            float2 delta=sides-b;
            float v=length(delta);
            float3 screw=lerp(tint*.12,tint*.63+.18,saturate(.5+delta.y/bolt));
            screw*=1.-.7*lineAt(delta.x+.4*delta.y,0.,.25,aa);
            color=lerp(color,screw,1.-smoothstep(bolt-.4,bolt+.15,v));
            color*=1.-.75*lineAt(v,bolt,.24,aa);
            // Inlaid status strip on the long face.
            float2 k=metric.x>metric.y?float2(d.x,sides.y):float2(d.y,sides.x);
            float slot=lineAt(k.x,0.,min(16.,max(metric.x,metric.y)*.13),aa);
            color*=1.-slot*.72*lineAt(k.y,b,1.55,aa);
            color+=slot*lineAt(k.y,b,.45,aa)*float3(.36,.82,1.)*emission;
        }
    } else if(kind<2.5) {
        // A roiling electric core projected onto the sphere's curved surface.
        float2 surface=q*(1.1-.33*z);
        float2 spin=float2(.33*time,-.47*time);
        float field=cloud(surface*3.+spin);
        float swirl=cloud(surface*4.+float2(field*2.,-.45*time));
        float arc=abs(r+swirl*.6-.9);
        float corona=.05/(arc+.042);
        float beam=.024/(.027+abs(surface.y+.08*sin(surface.x*7.-time*2.)+.19*(swirl-.5)));
        float depth=exp(-r*r*9.);
        float gas=.21+.8*field*field+.25*swirl;
        color=tint*float3(.21,.26,.48)+float3(.025,.032,.09);
        color+=light(tint,(gas+corona+beam+depth)*(.3+.56*emission));
        color+=shine*(.45-.2*roughness)+float3(.06,.08,.19)*(1.-z);
        color+=float3(.19,.30,1.)*lineAt(r,.85,.014,ar*1.9);
        color=lerp(color,tint*.16,lineAt(edge,small*.044,small*.013,aa)*.8);
        color+=(tint+.43)*lineAt(edge,.63,.31,aa)*(.51+emission*.18);
    } else if(kind<3.5) {
        // Sealed magnetic canister with a turbulent liquid core and shutters.
        float dist=length(q);
        float angle=atan2(q.y,q.x+.0001);
        float wheel=angle*6.+time*.36;
        float groove=1.-smoothstep(.80,.95,cos(wheel));
        float band=lineAt(dist,.74,.068,ar);
        float hot=cloud(q*4.1+float2(.4*time,-.72*time));
        float vein=1.-smoothstep(.014,.089,abs(hot-.49));
        float thermal=.81+.12*sin(time*3.1);
        float3 magma=light(tint,(.21+.80*hot+.6*vein+exp(-10.*dist*dist))*thermal*(.44+.66*emission));
        float3 casing=float3(.14,.18,.24)*(.93-.44*p.y+n*.13)+tint*.08;
        casing+=.31*lineAt(dist,.88,.017,ar)*saturate(.67-p.y);
        casing*=1.-.82*lineAt(dist,.745,.12,ar);
        casing+=(tint+.16)*band*groove*(.45+.64*emission);
        casing+=.23*lineAt(dist,.57,.014,ar);
        color=lerp(casing,magma,1.-smoothstep(.50-ar,.50+ar,dist));
        color+=light(tint,(.18+emission*.7)*lineAt(dist,.49,.016,ar));
        color+=tint*exp(-5.*edge)*.42;
        color+=lineAt(edge,.7,.33,aa)*(.15+.35*saturate(.5-p.y));
        color+=shine*.35;
    } else {
        // Dichroic glass. The edge is substantially more opaque than the
        // center, so beams show objects behind them without a scene readback.
        float fresnel=sphere?pow(1.-z,1.7):exp(-edge*.31);
        float ramp=.13+.28*exp(-3.*abs(diagonal+.28));
        float facet=1.-smoothstep(-.14,.12,diagonal+.3);
        float sheen=lineAt(diagonal,-.60,.105,.034)
                    +.9*lineAt(diagonal,-.35,.023,.017);
        float contour=lineAt(edge,1.1,.58,aa);
        float shell=lineAt(edge,min(4.,.145*small),.3,aa);
        float glint=shine*.25+.08*facet+.24*sheen*(1.-roughness);
        color=tint*(.35+ramp+.23*facet+.55*fresnel)+glint;
        color+=(tint+.24)*(.32*shell+contour*(.41+.37*emission));
        color+=float3(.40,.18,.62)*fresnel*saturate(p.y+.2);
        opacity*=saturate(.51+glint+fresnel*.76+contour+.21*shell);
    }
    color=saturate(color);
    color=saturate(
)FX";
constexpr std::string_view materialTail=R"FX(
    );
    return float4(color*opacity,opacity);
}
)FX";

// Never paste general HLSL statements into a live shader. Accept a small
// vocabulary of read-only color math. D3DCompile subsequently checks types,
// swizzles and argument counts. No includes or macros are supplied.
bool checkColorMath(std::string_view expression,std::string& error) {
    auto reject=[&](const char* why){error=why;return false;};
    if(expression.size()>192)return reject("Expression exceeds 192 bytes");
    if(expression.empty())return true;
    constexpr std::string_view allowed[]={
        "float","float2","float3","uv","time","tint","color","roughness","emission",
        "saturate","clamp","lerp","min","max","abs","frac","floor","ceil","sqrt","exp","pow",
        "step","smoothstep","sin","cos","atan2","dot","length","distance","normalize"
    };
    auto alpha=[](char ch){return (ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z');};
    auto digit=[](char ch){return ch>='0'&&ch<='9';};
    int depth=0,tokens=0;
    for(size_t i=0;i<expression.size();) {
        const char c=expression[i++];
        if(c==' '||c=='\t')continue;
        if(++tokens>104)return reject("Expression exceeds 104 tokens");
        if(c=='(') {
            if(++depth>12)return reject("Too many nested parentheses");
        } else if(c==')') {
            if(--depth<0)return reject("Unexpected )");
        } else if(c=='.'&&i<expression.size()&&alpha(expression[i])) {
            const size_t start=i;
            while(i<expression.size()&&alpha(expression[i]))++i;
            auto part=expression.substr(start,i-start);
            if(part.size()>3||part.find_first_not_of("xyzrgb")!=part.npos)
                return reject("Supported swizzles are xyz and rgb");
        } else if(alpha(c)) {
            const size_t start=i-1;
            while(i<expression.size()&&(alpha(expression[i])||digit(expression[i])))++i;
            if(std::find(std::begin(allowed),std::end(allowed),expression.substr(start,i-start))==std::end(allowed))
                return reject("Use color, tint, uv, time, emission, roughness or an allowed math function");
        } else if(digit(c)||c=='.') {
            const size_t start=i-1;
            bool dot=c=='.';
            while(i<expression.size()) {
                if(expression[i]=='.'&&!dot)dot=true;
                else if(!digit(expression[i]))break;
                ++i;
            }
            if(i-start>16)return reject("Number is too long");
        } else if(c=='+'||c=='-'||c=='*'||c=='/') {
            if(i<expression.size()&&(expression[i]==c||
               (c=='/'&&expression[i]=='*')||(c=='*'&&expression[i]=='/')))
                return reject("Only arithmetic, no assignments or comments");
        } else if(c!=',')return reject("Only a single color expression is supported");
    }
    if(depth!=0)return reject("Expected )");
    return tokens>0||reject("Empty expression");
}

ComPtr<ID3DBlob> compileMaterial(std::string_view expression,bool vertex,std::string& error) {
    if(!checkColorMath(expression,error))return {};
    std::string src(materialSource);
    src.append(expression.empty()?"color":expression);
    src.append(materialTail);
    ComPtr<ID3DBlob> code,messages;
    auto status=D3DCompile(src.data(),src.size(),"Fuya",nullptr,nullptr,
        vertex?"vs":"ps",vertex?"vs_4_0":"ps_4_0",
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&messages);
    if(FAILED(status)) {
        error=messages?static_cast<const char*>(messages->GetBufferPointer()):"D3DCompile failed";
        if(auto at=error.find("error ");at!=error.npos)error.erase(0,at);
        if(auto end=error.find_first_of("\r\n");end!=error.npos)error.resize(end);
        return {};
    }
    return code;
}

class Materials {
    struct Program {
        ComPtr<ID3D11PixelShader> shader;
        std::uint64_t stamp{};
    };
    struct Key {
        float width{},height{},time{},emission{},roughness{};
        unsigned kind{},rgb{};
        bool circle{};
        const ID3D11PixelShader* program{};
        bool operator==(const Key&) const=default;
    };
    struct Tile {
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID2D1Bitmap1> bitmap;
        ComPtr<ID3D11PixelShader> shader; // retained while the cache key refers to this identity
        unsigned width{},height{};
        Key key{};
        std::uint64_t stamp{},frame{};
    };
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11DeviceContext> deferred_;
    ComPtr<ID3D11Buffer> buffer_;
    std::map<std::string,Program,std::less<>> programs_;
    std::array<Tile,48> tiles_{};
    std::uint64_t clock_{},frame_{};

    bool init(ID3D11Device* d) {
        if(vertex_)return true;
        if(d->GetFeatureLevel()<D3D_FEATURE_LEVEL_10_0)return false;
        std::string error;
        auto code=compileMaterial({},true,error);
        if(!code)return false;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=48;
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        desc.Usage=D3D11_USAGE_DEFAULT;
        check(d->CreateDeferredContext(0,deferred_.ReleaseAndGetAddressOf()),"CreateDeferredContext");
        check(d->CreateBuffer(&desc,nullptr,buffer_.ReleaseAndGetAddressOf()),"Create material constants");
        check(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,
                                     vertex_.ReleaseAndGetAddressOf()),"Create material vertex shader");
        return true;
    }

    ID3D11PixelShader* program(ID3D11Device* device,std::string_view expr) {
        if(expr.size()>192)return nullptr;
        if(auto hit=programs_.find(expr);hit!=programs_.end()) {
            hit->second.stamp=++clock_;return hit->second.shader.Get();
        }
        if(programs_.size()>=32) {
            programs_.erase(std::min_element(programs_.begin(),programs_.end(),[](auto& a,auto& b) {
                return a.second.stamp<b.second.stamp;
            }));
        }
        std::string error;
        auto code=compileMaterial(expr,false,error);
        auto& entry=programs_[std::string(expr)];
        entry.stamp=++clock_;
        if(!code)return nullptr; // Cache failed expressions as well.
        check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,
                                        &entry.shader),"Create material pixel shader");
        return entry.shader.Get();
    }

    void allocate(Tile& slot,UINT w,UINT h,ID3D11Device* d,ID2D1DeviceContext* dc) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;
        desc.MipLevels=1;desc.ArraySize=1;desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> texture;
        Tile fresh;
        check(d->CreateTexture2D(&desc,nullptr,&texture),"Create material texture");
        check(d->CreateRenderTargetView(texture.Get(),nullptr,&fresh.target),"Create material target");
        ComPtr<IDXGISurface> surface;
        check(texture.As(&surface),"Query material surface");
        const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(desc.Format,D2D1_ALPHA_MODE_PREMULTIPLIED),96.f,96.f);
        check(dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&fresh.bitmap),"Share material with Direct2D");
        fresh.width=w;fresh.height=h;
        slot=std::move(fresh);
    }

public:
    void begin() {++frame_;}
    ID2D1Bitmap1* render(ID3D11Device* device,ID3D11DeviceContext* ctx,ID2D1DeviceContext* painter,
                        float w,float h,unsigned kind,unsigned rgb,bool circle,float time,
                        float emission,float roughness,std::string_view expression) {
        if(!init(device))return nullptr;
        auto* shader=program(device,expression);
        if(!shader)return nullptr;
        if((kind==1||kind==4)&&expression.empty())time=0;
        D2D1::Matrix3x2F xform;
        painter->GetTransform(&xform);
        auto extent=[](float length,float x,float y){
            float desired=std::clamp(length*std::hypot(x,y)*1.5f,32.f,512.f);
            return (unsigned(desired)+15u)&~15u;
        };
        const UINT width=extent(w,xform._11,xform._12),height=extent(h,xform._21,xform._22);
        const Key key{w,h,time,emission,roughness,kind,rgb,circle,shader};
        auto* oldest=&tiles_.front();
        Tile* reusable{};
        for(auto& t:tiles_) {
            if(t.stamp<oldest->stamp)oldest=&t;
            if(t.width!=width||t.height!=height)continue;
            if(t.key==key) {
                t.stamp=++clock_;t.frame=frame_;return t.bitmap.Get();
            }
            if(t.frame!=frame_&&(!reusable||t.stamp<reusable->stamp))reusable=&t;
        }
        auto& tile=reusable?*reusable:*oldest;
        // Never overwrite an image still referenced by this frame's queued
        // D2D commands. Previous frames are ordered on the same D3D device.
        if(tile.frame==frame_)check(painter->Flush(),"Flush material tile");
        if(tile.width!=width||tile.height!=height)
            allocate(tile,width,height,device,painter);
        const float data[12]{
            ((rgb>>16)&255)/255.f,((rgb>>8)&255)/255.f,(rgb&255)/255.f,circle?1.f:0.f,
            w,h,1.f/width,1.f/height,time,emission,roughness,float(kind)
        };
        // Execute the pass on the immediate queue with state restoration.
        // No GPU readback or state changes to the surrounding D2D drawing.
        auto* dc=deferred_.Get();
        dc->UpdateSubresource(buffer_.Get(),0,nullptr,data,0,0);
        dc->OMSetRenderTargets(1,tile.target.GetAddressOf(),nullptr);
        const D3D11_VIEWPORT vp{0,0,float(width),float(height),0.f,1.f};
        dc->RSSetViewports(1,&vp);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->VSSetShader(vertex_.Get(),nullptr,0);
        dc->PSSetShader(shader,nullptr,0);
        dc->PSSetConstantBuffers(0,1,buffer_.GetAddressOf());
        dc->Draw(3,0);
        ComPtr<ID3D11CommandList> commands;
        check(dc->FinishCommandList(FALSE,&commands),"Finish material pass");
        ctx->ExecuteCommandList(commands.Get(),TRUE);
        tile.key=key;tile.shader=shader;tile.stamp=++clock_;tile.frame=frame_;
        return tile.bitmap.Get();
    }
};
