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
        L"图片、声音和脚本\0*.png;*.wav;*.lua\0PNG 图片\0*.png\0WAV 声音\0*.wav\0Lua 脚本\0*.lua\0\0";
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
        L"1   底部选择场景，添加菜单、关卡和结算，设置入口。双击对象名可改名。\n"
        L"2   添加按钮，在右侧设置点击跳转。在左侧设置胜负条件、目标和对应场景。\n"
        L"3   在预制体页保存、放置或同步实例。在动画页选择动作、调节周期、拖动预览。\n"
        L"4   在摄像机页放大并选择跟随。屏幕 UI 固定显示。结算文字可用 {score} 和 {time}。\n"
        L"5   资源页支持 PNG、WAV、Lua。双击脚本修改，Ctrl+S 热更新。\n"
        L"6   F5 从入口试玩，F6 从当前场景试玩。导出后点击底部“打开产物”。\n\n"
        L"Ctrl+N / O / S     新建、打开、保存\n"
        L"Ctrl+Z / Y / D      撤销、重做、复制对象\n"
        L"方向键微调，Shift 加速。Delete 删除。Ctrl+B 导出。\n"
        L"试玩中 P 暂停，R 重新开始，Esc 返回编辑。",
        L"Fuya Engine   /   快速入门",MB_OK|MB_ICONINFORMATION);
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
        reference=control(L"STATIC",L"update(self, dt)   ·   on_collision(self, other)\r\nkey('action')   time   score   add_score(n)   play('hit.wav')",8,0);
        hint=control(L"STATIC",L"Ctrl + S 保存并应用。错误会显示在这里。",9,0);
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
