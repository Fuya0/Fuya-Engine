#pragma once

#include "game.hpp"
#include "fuya/runtime.hpp"
#include "fuya/effects.hpp"
#include "fuya/curve.hpp"
#include <filesystem>
#include <optional>
#include <string>

namespace temple {
using namespace fuya;
namespace fs=std::filesystem;
constexpr Vec2 offset{160,98};
constexpr float width=1320,height=820;
constexpr float pi=3.14159265f;
constexpr float degrees=180.f/pi;
inline constexpr Color tint(unsigned n,float a=1.f) {
    return {float((n>>16)&255)/255,float((n>>8)&255)/255,float(n&255)/255,a};
}
inline constexpr unsigned colors[]={0xff4635,0x39b9ff,0xffd342,0x62ed5f,0xd473ff};
inline Vec2 direction(float angle) {return {std::cos(angle),std::sin(angle)};}
struct Box {
    float x,y,w,h;
    bool hit(Vec2 p) const {return p.x>=x && p.y>=y && p.x<x+w && p.y<y+h;}
};
inline constexpr Box field{160,98,1000,660}, maps{607,7,99,36},tools{714,7,108,36},
    guide{830,7,94,36}, music{932,7,69,36}, speaker{1009,7,69,36}, full{1086,7,74,36},
    pauseBox{1104,57,44,33}, slowBox{989,765,158,37}, swapBox{172,765,192,37},
    again{495,508,150,45}, proceed{674,508,150,45}, closeBox{891,224,38,38},
    pickerClose{974,175,40,38}, useRoute{986,765,158,37}, leave{850,765,122,37},
    undoBox{174,765,76,37}, redoBox{258,765,76,37}, original{346,765,98,37},
    reloadBox{453,765,98,37}, slower{572,765,38,37}, faster{760,765,38,37};
inline constexpr Box choice(int i){return {328,243.f+i*114,664,98};}
enum class Dialog { None, Pause, Map, Guide, Won, Lost };
struct Pop {
    Vec2 p;
    float age;
    int points,combo,bonus;
};
struct Opening {
    int index{};
    bool smoke{},editor{};
    fs::path assets, data;
};
class Temple final: public Scene {
public:
    explicit Temple(Opening);
    void open() override;
    void close() noexcept override;
    void focus(bool value) override;
    void reset() override;
    bool ui(Pointer,Vec2,Controls&) override;
    bool shortcut(Button,bool,Controls&) override;
    void update(float,Input&) override;
    void draw(Canvas&,float,const Controls&,const Display&) override;
    bool verified() const;
    const Game& game() const { return game_; }
    const Game* preview() const { return preview_ ? &*preview_ : nullptr; }
private:
    Opening options_;
    int index_{};
    unsigned seed_{};
    Game game_;
    std::optional<Game> preview_;
    CurveEditor editor_;
    Dialog dialog_{};
    Particles sparks_;
    SoundBank sounds_;
    bool sound_{true},music_{true},focus_{true},startedMusic_{},shift_{},dragging_{},custom_{};
    int best_[3]{},maxChain_{},count_{};
    float time_{},aim_{-.92f},kick_{},flare_{},comboTimer_{},toastTime_{},endTime_{};
    Vec2 lastPointer_{-1000,-1000},recoilDir_{},lastMuzzle_{};
    std::vector<Pop> pops_;
    std::vector<std::pair<int,Vec2>> previousBalls_;
    std::wstring toast_;
    std::optional<Vec2> buffered_;
    double bufferAge_{};
    bool allowSound() const {return focus_ && !options_.smoke;}
    std::wstring asset(std::wstring_view name) const;
    fs::path slot(int i) const;
    void select(int index);
    void start(Game&& staged,bool custom);
    void flash(std::wstring text,float duration=1.6f);
    void processEvents();
    void refreshMusic();
    void settings(bool save);
    void fire(Vec2 p);
    void enterEditor();
    void refreshPreview();
    void launchDraft();
    bool editorInput(Pointer,Vec2);
    void modalClick(Vec2);
    void changeDialog(Dialog);
    void drawBoard(Canvas&,const Game&,Vec2,float);
    void jewel(Canvas&,Vec2,int,float,Power=Power::None,float roll=0) const;
    void frame(Canvas&,const Display&);
    void modal(Canvas&,Vec2);
    void handles(Canvas&);
};
} // namespace temple
