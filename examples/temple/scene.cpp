#include "scene.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>

namespace temple {
namespace {
Curve curveOf(const Level& level) {
    return {level.entry,level.launcher,level.speed,level.turns};
}

bool inside(const Curve& c) {
    const auto fits=[](Vec2 p){return p.x>=0 && p.y>=0 && p.x<=1000 && p.y<=660;};
    if (!fits(c.start) || !fits(c.marker) || c.speed<10 || c.speed>90 ||
        c.turns.empty() || c.turns.size()>48) return false;
    for (auto& turn:c.turns) for (auto p:turn) if (!fits(p)) return false;
    return true;
}

Game build(int index,const Curve& c,unsigned seed) {
    Level level=levels()[index];
    level.entry=c.start;
    level.launcher=c.marker;
    level.speed=c.speed;
    level.turns=c.turns;
    return Game(level,index,seed);
}

// The marker needs space to rotate. Reject unplayable routes before replacing a save.
bool safe(const Game& g) {
    const auto p=g.launcher;
    if (p.x<65 || p.x>935 || p.y<65 || p.y>595 ||
        g.length<g.level.initial*SPACING+175) return false;
    for (auto q:g.path) if (length(q-p)<79) return false;
    return true;
}
} // namespace

Temple::Temple(Opening config)
    : options_(std::move(config)),index_(options_.index),
      seed_(options_.smoke ? 7u : static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count())),
      game_(levels()[index_],index_,seed_) {}

std::wstring Temple::asset(std::wstring_view name) const {
    return (options_.assets/name).wstring();
}

fs::path Temple::slot(int i) const {
    return options_.data/("route-"+std::to_string(i+1)+".fcurve");
}

void Temple::settings(bool save) {
    if (options_.smoke) return;
    const auto path=options_.data/"player.txt";
    if (save) {
        std::ofstream file(path);
        if (!(file<<best_[0]<<' '<<best_[1]<<' '<<best_[2]<<' '<<sound_<<' '<<music_<<'\n'))
            flash(L"存档目录不可写，本次进度仅保留在内存");
    } else {
        int a,b,c;
        bool s,m;
        std::ifstream file(path);
        if ((file>>a>>b>>c>>s>>m) && a>=0 && b>=0 && c>=0) {
            best_[0]=a;best_[1]=b;best_[2]=c;
            sound_=s;music_=m;
        }
    }
}

void Temple::open() {
    if (options_.smoke) return;
    std::error_code ec;
    fs::create_directories(options_.data,ec);
    settings(false);
    for (std::string key:{"shoot","insert","match","chain","swap","blast","freeze","pull","courtyard"}) {
        std::wstring name(key.begin(),key.end());
        if (!sounds_.load(key,asset(name+L".wav"))) break;
    }
    sounds_.mute(!sound_);
}

void Temple::close() noexcept { sounds_.close(); }
void Temple::refreshMusic() {
    if (!music_ || !allowSound() || !startedMusic_) sounds_.stopLoop();
    else sounds_.loop("courtyard",dialog_==Dialog::None ? .23f : .10f);
}
void Temple::focus(bool active) {
    focus_=active;
    shift_=false;
    buffered_.reset();
    if (!active && game_.state==State::Playing && dialog_==Dialog::None && !preview_)
        changeDialog(Dialog::Pause);
    refreshMusic();
}

void Temple::start(Game&& staged,bool custom) {
    game_=std::move(staged);
    custom_=custom;
    preview_.reset();
    dialog_=Dialog::None;
    sparks_.clear();
    pops_.clear();
    previousBalls_.clear();
    buffered_.reset();
    maxChain_=count_=0;
    time_=kick_=flare_=comboTimer_=toastTime_=endTime_=0;
    aim_=index_==0 ? -.915f : -pi*.58f;
    lastPointer_={-1000,-1000};
    refreshMusic();
}

void Temple::select(int i) {
    index_=std::clamp(i,0,2);
    bool invalid=false;
    if (!options_.smoke) {
        std::error_code ec;
        invalid=fs::exists(slot(index_),ec);
        if (auto c=Curve::load(slot(index_)); c && inside(*c)) {
            try {
                auto staged=build(index_,*c,++seed_);
                if (safe(staged)) {start(std::move(staged),true); return;}
            } catch(const std::invalid_argument&) {}
        }
    }
    start(Game(levels()[index_],index_,++seed_),false);
    if (invalid) flash(L"自定义轨道不可用，已载入原始关卡");
}

void Temple::reset() {
    select(index_);
    if (options_.editor) {enterEditor();options_.editor=false;}
}

void Temple::enterEditor() {
    editor_.reset(curveOf(game_.level));
    preview_=game_;
    changeDialog(Dialog::None);
    refreshPreview();
}

void Temple::refreshPreview() {
    if (!inside(editor_.value())) {flash(L"请把控制点移回庭院内");return;}
    try { preview_=build(index_,editor_.value(),seed_); }
    catch(const std::invalid_argument&) { flash(L"轨道无效，请调整控制点"); }
}

void Temple::launchDraft() {
    if (!inside(editor_.value())) {flash(L"轨道有控制点超出庭院");return;}
    try {
        auto staged=build(index_,editor_.value(),++seed_);
        if (!safe(staged)) {flash(L"轨道过短或距石蛙太近，请调整后再试");return;}
        if (!editor_.value().save(slot(index_))) {flash(L"保存失败，请检查目录写入权限");return;}
        start(std::move(staged),true);
        flash(L"自定义轨道已保存，左键开始试玩");
    } catch(const std::invalid_argument&) {flash(L"这条轨道还不能使用");}
}

bool Temple::editorInput(Pointer event,Vec2 p) {
    if (event==Pointer::Up) {editor_.release();dragging_=false;return true;}
    if (event==Pointer::Drag) {
        if (dragging_ && editor_.drag({std::clamp(p.x-offset.x,0.f,1000.f),
                                        std::clamp(p.y-offset.y,0.f,660.f)})) refreshPreview();
        return true;
    }
    if (field.hit(p)) { dragging_=editor_.grab(p-offset); return true; }
    if (useRoute.hit(p)) {launchDraft();return true;}
    if (leave.hit(p) || tools.hit(p)) {preview_.reset();return true;}
    if (undoBox.hit(p)) editor_.undo();
    if (redoBox.hit(p)) editor_.redo();
    if (original.hit(p)) editor_.reset(curveOf(levels()[index_]));
    if (reloadBox.hit(p)) {
        if (auto c=Curve::load(slot(index_));c && inside(*c)) editor_.reset(*c);
        else flash(L"本关还没有可读取的轨道");
    }
    if (slower.hit(p) || faster.hit(p))
        editor_.setSpeed(std::clamp(editor_.value().speed+(slower.hit(p)?-3.f:3.f),10.f,90.f));
    refreshPreview();
    return true;
}

void Temple::flash(std::wstring text,float duration) {
    toast_=std::move(text);
    toastTime_=duration;
}

void Temple::changeDialog(Dialog next) {
    buffered_.reset();
    dialog_=next;
    refreshMusic();
}

void Temple::modalClick(Vec2 p) {
    if (dialog_==Dialog::Map) {
        for(int i=0;i<3;++i) if (choice(i).hit(p)) {select(i);return;}
        if (pickerClose.hit(p) || !Box{295,154,730,512}.hit(p)) changeDialog(Dialog::None);
    } else if (dialog_==Dialog::Guide) {
        if (closeBox.hit(p) || Box{495,508,329,45}.hit(p)) changeDialog(Dialog::None);
    } else if (again.hit(p)) select(index_);
    else if (proceed.hit(p)) {
        if(dialog_==Dialog::Won) select((index_+1)%3);
        else if(dialog_==Dialog::Lost) changeDialog(Dialog::Map);
        else changeDialog(Dialog::None);
    } else if (closeBox.hit(p)) {
        if (dialog_==Dialog::Pause) changeDialog(Dialog::None);
        else changeDialog(Dialog::Map);
    }
}

void Temple::fire(Vec2 p) {
    if (length(p-game_.launcher)<52) {game_.swap();return;}
    const auto aim=p-game_.launcher;
    aim_=std::atan2(aim.y,aim.x);
    if (game_.shoot(p.x,p.y)) buffered_.reset();
    else if (game_.cooldown>0) {buffered_=p;bufferAge_=0;}
}

bool Temple::ui(Pointer event,Vec2 p,Controls& controls) {
    if (event==Pointer::Down) {
        if (!startedMusic_) {startedMusic_=true;refreshMusic();}
        if (dialog_!=Dialog::None) {modalClick(p);return true;}
        if (full.hit(p)) {controls.toggleFullscreen=true;return true;}
        if (speaker.hit(p) || music.hit(p)) {
            if (!sounds_.available()) {flash(L"音频设备不可用");return true;}
            if (speaker.hit(p)) {sound_=!sound_;sounds_.mute(!sound_);sounds_.play("swap",.3f);}
            if (music.hit(p)) {music_=!music_;refreshMusic();}
            settings(true);
            return true;
        }
    }
    if (preview_) return editorInput(event,p);
    if (event!=Pointer::Down) return false;
    if (field.hit(p)) return false;
    if (maps.hit(p)) changeDialog(Dialog::Map);
    if (guide.hit(p)) changeDialog(Dialog::Guide);
    if (pauseBox.hit(p)) changeDialog(Dialog::Pause);
    if (tools.hit(p)) enterEditor();
    if (swapBox.hit(p)) game_.swap();
    if (slowBox.hit(p) && !game_.slow()) flash(L"消除彩珠，为流沙咒蓄能");
    return true;
}

bool Temple::shortcut(Button key,bool down,Controls&) {
    if (key==Button::Shift) {shift_=down;return true;}
    if (!down) return false;
    if (!startedMusic_) {startedMusic_=true;refreshMusic();}
    if (dialog_!=Dialog::None) {
        if (key==Button::Enter) modalClick({746,530});
        else if (key==Button::P || key==Button::Escape || key==Button::Space) {
            if (dialog_==Dialog::Won || dialog_==Dialog::Lost) changeDialog(Dialog::Map);
            else changeDialog(Dialog::None);
        }
        return true;
    }
    if (preview_) {
        if (key==Button::E || key==Button::Escape) preview_.reset();
        else if (key==Button::Enter || key==Button::S) launchDraft();
        else if (key==Button::Z || key==Button::Y) {
            if (key==Button::Z) editor_.undo(); else editor_.redo();
            refreshPreview();
        }
        return true;
    }
    switch(key) {
        case Button::Space: game_.swap();break;
        case Button::F: if (!game_.slow()) flash(L"消除彩珠，为流沙咒蓄能");break;
        case Button::R: select(index_);break;
        case Button::Tab: changeDialog(Dialog::Map);break;
        case Button::P: case Button::Escape: changeDialog(Dialog::Pause);break;
        case Button::E: enterEditor();break;
        case Button::Enter: fire(game_.launcher+direction(aim_)*500);break;
        default: return false;
    }
    return true;
}

void Temple::processEvents() {
    for(const auto& e:game_.events) {
        const Vec2 p{e.x,e.y};
        const Color col=tint(colors[std::clamp(e.color,0,4)]);
        switch(e.type) {
            case EventType::Swap: sounds_.play("swap",.35f);break;
            case EventType::Slow: sounds_.play("freeze",.44f,.76f);break;
            case EventType::Shoot:
                recoilDir_={e.ux,e.uy};lastMuzzle_=p;
                kick_=1;flare_=1;++count_;
                sparks_.burst(p+recoilDir_*9,col,6,.55f);
                sounds_.play("shoot",.51f);
                break;
            case EventType::Insert:
                sounds_.play("insert",.41f);
                sparks_.burst(p,col,6,.56f);
                break;
            case EventType::Blast:
                sparks_.burst(p,tint(0xffbe46),47,1.35f);
                sounds_.play("blast",.53f);
                break;
            case EventType::Freeze:
                sparks_.burst(p,tint(0xa8ffff),35);
                sounds_.play("freeze",.52f);
                break;
            case EventType::Pull: sounds_.play("pull",.26f);break;
            case EventType::Join: sounds_.play("insert",.26f,.86f);break;
            case EventType::Match: {
                for (auto m:e.marbles) sparks_.burst({m.x,m.y},tint(colors[m.color]),14,1+.08f*e.combo);
                // A chain resolves in a fraction of a second. Merge nearby numerals
                // while retaining a single cumulative award for the current cascade.
                Pop popup{p,0,e.points,e.combo,e.gapBonus};
                for (auto it=pops_.begin();it!=pops_.end();) {
                    if (length(it->p-p)>154) {++it;continue;}
                    if (e.combo>1 && it->combo==e.combo-1) {
                        popup.points+=it->points;
                        popup.bonus+=it->bonus;
                    }
                    it=pops_.erase(it);
                }
                pops_.push_back(popup);
                comboTimer_=1.55f;
                maxChain_=std::max(maxChain_,e.combo);
                sounds_.play("match",.54f,1+std::min(4,e.combo-1)*.065f);
                if (e.combo>=2 || e.gapBonus)
                    sounds_.play("chain",.38f,1+std::min(4,e.combo-1)*.09f);
                break;
            }
            case EventType::Win: sounds_.play("chain",.65f,.78f);endTime_=.61f;break;
            case EventType::Lose: sounds_.play("blast",.49f,.67f);endTime_=.52f;break;
        }
    }
    if (game_.score>best_[index_]) {
        best_[index_]=game_.score;
        settings(true);
    }
    game_.events.clear();
}

void Temple::update(float dt,Input& input) {
    const auto edges=input.consume();
    toastTime_=std::max(0.f,toastTime_-dt);
    if (preview_ || dialog_!=Dialog::None) return;
    time_+=dt;
    kick_=std::max(0.f,kick_-dt*7.8f);
    flare_=std::max(0.f,flare_-dt*15);
    comboTimer_=std::max(0.f,comboTimer_-dt);
    for(auto& pop:pops_) pop.age+=dt;
    std::erase_if(pops_,[](const Pop& p){return p.age>1.f;});
    sparks_.update(dt);
    if (endTime_>0) {
        endTime_-=dt;
        if(endTime_<=0) changeDialog(game_.state==State::Won?Dialog::Won:Dialog::Lost);
        return;
    }
    aim_+=(float(input.held(Key::Right))-float(input.held(Key::Left)))*dt*(shift_?.65f:2.9f);
    if (buffered_) {
        bufferAge_+=dt;
        if(bufferAge_>.14) buffered_.reset();
        else if(game_.cooldown<=0) fire(*buffered_);
    }
    for(auto edge:edges) {
        if(!edge.down || !field.hit(edge.pos)) continue;
        if(edge.key==Key::Primary) fire(edge.pos-offset);
        if(edge.key==Key::Secondary) game_.swap();
    }
    // Use the same exact 1/120 s interval as the original timing contract.
    previousBalls_.clear();
    for (const auto& b:game_.balls) previousBalls_.emplace_back(b.id,game_.positionOf(b));
    game_.step(STEP_TIME);
    processEvents();
}

bool Temple::verified() const {
    if (preview_) return !preview_->path.empty() && count_==0;
    if (index_!=0) return game_.state==State::Ready && count_==0;
    return count_==1 && maxChain_==3 && game_.score==1800;
}

} // namespace temple
