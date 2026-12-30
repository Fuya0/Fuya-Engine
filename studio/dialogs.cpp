#include "editor.hpp"
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>

namespace studio {
namespace {
std::wstring content(HWND field) {
    int length=GetWindowTextLengthW(field);
    std::wstring value(length+1,0);
    value.resize(GetWindowTextW(field,value.data(),length+1));
    return value;
}
struct Ask {std::wstring label,value;};
INT_PTR CALLBACK askProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_INITDIALOG) {
        auto* a=reinterpret_cast<Ask*>(lp);
        SetWindowLongPtrW(hwnd,DWLP_USER,LONG_PTR(a));
        SetWindowTextW(hwnd,a->label.c_str());
        auto font=GetStockObject(DEFAULT_GUI_FONT);
        auto make=[&](const wchar_t* type,const wchar_t* s,DWORD flags,int id,int x,int y,int w,int h){
            HWND control=CreateWindowExW(id==7?WS_EX_CLIENTEDGE:0,type,s,
                WS_CHILD|WS_VISIBLE|WS_TABSTOP|flags,x,y,w,h,hwnd,HMENU(INT_PTR(id)),nullptr,nullptr);
            SendMessageW(control,WM_SETFONT,WPARAM(font),TRUE);
            return control;
        };
        HWND edit=make(L"EDIT",a->value.c_str(),ES_AUTOHSCROLL,7,16,18,362,31);
        make(L"BUTTON",L"取消",BS_PUSHBUTTON,IDCANCEL,190,66,88,32);
        make(L"BUTTON",L"确定",BS_DEFPUSHBUTTON,IDOK,291,66,87,32);
        RECT rc{},area{0,0,395,115};GetWindowRect(GetParent(hwnd),&rc);
        AdjustWindowRectEx(&area,DWORD(GetWindowLongPtrW(hwnd,GWL_STYLE)),FALSE,0);
        SetWindowPos(hwnd,HWND_TOP,(rc.left+rc.right-395)/2,(rc.top+rc.bottom-156)/2,
                     area.right-area.left,area.bottom-area.top,SWP_SHOWWINDOW);
        SendMessageW(edit,EM_SETSEL,0,-1);SetFocus(edit);
        return FALSE;
    }
    if(msg==WM_COMMAND && (LOWORD(wp)==IDOK||LOWORD(wp)==IDCANCEL)) {
        if(LOWORD(wp)==IDOK) {
            auto* a=reinterpret_cast<Ask*>(GetWindowLongPtrW(hwnd,DWLP_USER));
            a->value=content(GetDlgItem(hwnd,7));
        }
        EndDialog(hwnd,LOWORD(wp));return TRUE;
    }
    if(msg==WM_CLOSE){EndDialog(hwnd,IDCANCEL);return TRUE;}
    return FALSE;
}
}
std::optional<std::wstring> prompt(HWND owner,std::wstring_view label,std::wstring value) {
    struct alignas(4) EmptyDialog {DLGTEMPLATE d;WORD menu,cls,title;} t{};
    t.d.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;
    t.d.cx=245;t.d.cy=78;
    Ask args{std::wstring(label),std::move(value)};
    if(DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&t.d,owner,askProc,LPARAM(&args))==IDOK)
        return args.value;
    return {};
}

fs::path choose(HWND owner,bool project,const fs::path& start) {
    std::wstring name(32768,0);
    OPENFILENAMEW dlg{sizeof(OPENFILENAMEW)};
    dlg.hwndOwner=owner;
    dlg.lpstrFilter=project ? L"Fuya 项目 (*.fuya)\0*.fuya\0\0":
        L"全部支持的资源\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.wav;*.mp3;*.lua;*.obj;*.fbx;*.gltf;*.glb\0图片\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0声音\0*.wav;*.mp3\0Lua 脚本\0*.lua\0三维模型\0*.obj;*.fbx;*.gltf;*.glb\0\0";
    dlg.lpstrInitialDir=start.c_str();dlg.lpstrFile=name.data();dlg.nMaxFile=DWORD(name.size());
    dlg.lpstrTitle=project?L"打开 Fuya 项目":L"导入到当前项目";
    dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
    return GetOpenFileNameW(&dlg)?fs::path(name.c_str()):fs::path{};
}
void reveal(HWND owner,const fs::path& dir) {
    ShellExecuteW(owner,L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
void help(HWND owner) {
    MessageBoxW(owner,
        L"项目\n"
        L"Ctrl+N 新建空白 2D 项目    Ctrl+O 打开    Ctrl+S 保存    Ctrl+B 导出 EXE\n"
        L"「项目」支持拖入文件和多选导入。「资源库」查看引用。\n"
        L"选中文件按空格预览，左右键切换。按住 Ctrl 或 Shift 多选，点击「批量」整理或替换。\n\n"
        L"场景编辑\n"
        L"W 移动    E 旋转    R 缩放    Q 平移视图    F 聚焦    Ctrl+D 复制    Ctrl+Z 撤销\n"
        L"滚轮缩放，中键平移。3D 视图右键环绕。选择层级树顶部的场景名可编辑环境与相机。\n"
        L"在 2D 层级树中拖动对象设置父级，拖到场景名解除父级。Ctrl+单击多选。\n\n"
        L"运行与调试\n"
        L"F5 从入口运行或停止    F6 运行当前场景    P 暂停或继续    F10 单步    R 重新运行    Esc 停止\n"
        L"F8 切换调试显示。「控制台」查看日志，「性能」记录帧耗时并导出 CSV。\n"
        L"冒险示例用 WASD 移动，右键转向，空格跳跃，Shift 疾跑，J 攻击，K 闪避，F 交互。\n"
        L"弹射示例向左下拖动蓝球，松手发射。空格回收。\n\n"
        L"工作区\n"
        L"Ctrl+K 搜索命令或面板。拖动标签调整停靠位置，在「窗口」找回面板。\n"
        L"「工作区」可切换或保存布局。Ctrl+Shift+L 恢复默认布局。",
        L"Fuya Engine · 操作指南",MB_OK|MB_ICONINFORMATION);
}

struct ScriptWindow {
    App* app{};
    HWND wnd{},area{},hint{},saveButton{},closeButton{},reference{};
    HFONT font{};
    HBRUSH dark{CreateSolidBrush(RGB(14,22,34))};
    std::string key,initial;
    bool editDirty{};
    ~ScriptWindow() {
        if(wnd) DestroyWindow(wnd);
        if(font) DeleteObject(font);
        DeleteObject(dark);
    }
    bool save() {
        // Multiline edit controls may omit EN_CHANGE for a full text replacement.
        // Only successful validation AND writing can clear unsaved changes.
        editDirty=true;
        auto path=app->s.document.parent_path()/L"assets"/wide(key);
        try {
            if(fs::exists(path) && readScript(path)!=initial &&
              MessageBoxW(wnd,L"磁盘上的脚本已经改变。用编辑器的内容覆盖它吗？",
                          L"脚本冲突",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) return false;
            auto text=utf8(content(area));
            std::erase(text,'\r');
            bool ok=app->s.editScript(key,text);
            if(ok) {editDirty=false;initial=std::move(text);}
            SetWindowTextW(hint,app->s.message.c_str());
            app->stale=true;
            return ok;
        } catch(const std::exception& e){SetWindowTextW(hint,wide(e.what()).c_str());return false;}
    }
    bool confirm() {
        if(!editDirty) return true;
        int a=MessageBoxW(wnd,L"要保存这次脚本修改吗？",L"脚本编辑器",MB_YESNOCANCEL|MB_ICONQUESTION);
        return a==IDNO || (a==IDYES && save());
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) {
        if(m==WM_NCCREATE) {
            auto p=reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams;
            SetWindowLongPtrW(h,GWLP_USERDATA,LONG_PTR(p));
        }
        auto* self=reinterpret_cast<ScriptWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(!self) return DefWindowProcW(h,m,w,l);
        auto& q=*self;
        switch(m) {
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:
            SetTextColor(HDC(w),l==LPARAM(q.hint)?RGB(96,237,202):RGB(223,235,247));
            SetBkColor(HDC(w),RGB(14,22,34));return LRESULT(q.dark);
        case WM_ERASEBKGND: {
            RECT rc;GetClientRect(h,&rc);FillRect(HDC(w),&rc,q.dark);return 1;
        }
        case WM_SIZE:if(q.area) {
            int x=LOWORD(l),y=HIWORD(l);
            MoveWindow(q.reference,15,12,x-30,53,TRUE);
            MoveWindow(q.area,15,67,x-30,y-177,TRUE);
            MoveWindow(q.hint,16,y-97,x-32,40,TRUE);
            MoveWindow(q.saveButton,x-312,y-46,188,32,TRUE);
            MoveWindow(q.closeButton,x-112,y-46,96,32,TRUE);
        }return 0;
        case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={515,365};return 0;
        case WM_COMMAND:
            if(LOWORD(w)==10 && HIWORD(w)==EN_CHANGE) q.editDirty=true;
            if(LOWORD(w)==11) q.save();
            if(LOWORD(w)==12) SendMessageW(h,WM_CLOSE,0,0);
            return 0;
        case WM_CLOSE:if(q.confirm()) DestroyWindow(h);return 0;
        case WM_DESTROY:q.wnd=nullptr;return 0;
        }
        return DefWindowProcW(h,m,w,l);
    }
    void show(App& a,const Asset& asset) {
        app=&a;key=asset.name;initial=asset.data;
        auto path=app->s.document.parent_path()/L"assets"/wide(key);
        try {if(fs::exists(path)) initial=readScript(path);} catch(...) {}
        WNDCLASSW wc{};
        wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"FuyaLuaEditor";
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);RegisterClassW(&wc);
        RECT pos{};GetWindowRect(a.window,&pos);
        auto title=L"Lua 脚本   /   "+wide(key)+L"   ·   Fuya Engine";
        wnd=CreateWindowExW(0,wc.lpszClassName,title.c_str(),WS_OVERLAPPEDWINDOW,
            std::max(0,int(pos.right)-716),std::max(0,int(pos.top)+55),690,536,a.window,nullptr,wc.hInstance,this);
        if(!wnd) return;
        font=CreateFontW(-17,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Consolas");
        auto control=[&](const wchar_t* type,const wchar_t* label,int id,DWORD style) {
            HWND elem=CreateWindowExW(0,type,label,WS_CHILD|WS_VISIBLE|style,0,0,0,0,wnd,HMENU(INT_PTR(id)),nullptr,nullptr);
            SendMessageW(elem,WM_SETFONT,WPARAM(font),1);
            return elem;
        };
        bool spatial=false,flat=false;
        auto linked=[&](const auto& objects){
            return std::any_of(objects.begin(),objects.end(),[&](const auto& obj){
                return usesComponentAsset(obj.behaviors,key);
            });
        };
        flat=linked(app->s.project.prefabs);
        for(auto* scene:app->s.orderedScenes()){
            spatial|=linked(scene->space.objects)||linked(scene->space.prototypes);
            flat|=linked(scene->entities);
        }
        reference=control(L"STATIC",spatial&&!flat?
            L"update(self, dt)   ·   param('speed', 50)   ·   key('left')\r\nlocal obj = get3d(self.id)    ·    set3d(self.id, obj)":
            flat?L"update(self, dt)   ·   param('speed', 50)   ·   key('left')\r\ntime   score   add_score(n)   play('hit.wav')":
            L"update(self, dt)   ·   on_collision(self, other)\r\nkey('action')   time   score   add_score(n)   play('hit.wav')",8,0);
        hint=control(L"STATIC",L"就绪",9,0);
        saveButton=control(L"BUTTON",L"保存并应用  Ctrl+S",11,BS_DEFPUSHBUTTON);
        closeButton=control(L"BUTTON",L"关闭",12,BS_PUSHBUTTON);
        area=control(L"EDIT",L"",10,ES_MULTILINE|ES_AUTOHSCROLL|ES_AUTOVSCROLL|ES_WANTRETURN|WS_VSCROLL|WS_HSCROLL|WS_BORDER);
        SendMessageW(area,EM_SETLIMITTEXT,1048576,0);
        std::wstring crlf;
        for(wchar_t ch:wide(initial)) { if(ch=='\n') crlf+=L'\r'; if(ch!='\r') crlf+=ch; }
        SetWindowTextW(area,crlf.c_str());editDirty=false;
        RECT client{};GetClientRect(wnd,&client);
        SendMessageW(wnd,WM_SIZE,0,MAKELPARAM(client.right,client.bottom));
        if(!app->automated){ShowWindow(wnd,SW_SHOW);SetFocus(area);}
    }
};

bool App::testEdit(std::wstring_view code) {
    if(!automated||!script||!script->wnd)return false;
    SendMessageW(script->area,EM_SETSEL,0,-1);
    SendMessageW(script->area,EM_REPLACESEL,TRUE,LPARAM(std::wstring(code).c_str()));
    SendMessageW(script->saveButton,BM_CLICK,0,0);
    return !script->editDirty && !s.failed;
}
App::App()=default;
App::~App()=default;
bool App::closeScript() {
    if(script && script->wnd && !script->confirm()) return false;
    script.reset();return true;
}
void App::openScript(int i) {
    if(i<0||i>=int(s.project.assets.size()) || s.project.assets[i].kind!=Kind::Lua) return;
    if(!closeScript()) return;
    script=std::make_unique<ScriptWindow>();script->show(*this,s.project.assets[i]);
}
bool App::scriptKeys(MSG& msg) {
    if(!script||!script->wnd || GetAncestor(msg.hwnd,GA_ROOT)!=script->wnd || msg.message!=WM_KEYDOWN) return false;
    if(msg.wParam==VK_ESCAPE){SendMessageW(script->wnd,WM_CLOSE,0,0);return true;}
    if(GetKeyState(VK_CONTROL)<0) {
        if(msg.wParam=='S'){script->save();return true;}
        if(msg.wParam=='A'){SendMessageW(script->area,EM_SETSEL,0,-1);return true;}
    }
    return false;
}
} // namespace studio
