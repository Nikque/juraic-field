#pragma once
#include "../../ai/agent.h"
#include <algorithm>
#include <deque>
#include <optional>

namespace play::realgame {
// The frames left of what the seats the model does not play on are doing, `frames` frames on: the other seat while no
// pair is in its hands (a split, a landing, a chain, garbage falling, the wait for its pair), and both seats'
// Observation::busyLeft. No fewer than one frame of either, so that what ends there ends in the first frame shown
// (what follows it is not known before it is read); how much sooner a landing or a chain was over is kept
// (Observation::overdue), so that the pair after it comes in its frame.
inline void ageLeft(int& left, int& overdue, int frames) {
    const int now = left - frames;
    left = std::max(1, now), overdue += left - now;
}
// ... of the other seat `i` alone, in the phase it is shown in.
inline void ageOther(juraic::ai::Observation& o, int i, int frames) {
    juraic::Player& q = o.player[i];
    if (q.phase == juraic::Phase::Control || q.phase == juraic::Phase::Decide || q.phase == juraic::Phase::Dead) return;
    if (q.phase == juraic::Phase::Land || q.phase == juraic::Phase::Wave || q.phase == juraic::Phase::Garbage) ageLeft(q.wait, o.overdue[i], frames);
    else if (q.wait > 1) q.wait = std::max(1, q.wait - frames);
}
inline void ageUnplayed(juraic::ai::Observation& o, int frames) {
    if (frames <= 0) return;
    if (!o.ledgers.on && o.players == 2) {
        // Keep the previews at their original frame so checks within the delay run in order.
        o.ledgers = {};
        o.ledgers.on = true, o.ledgers.frame = o.frame - frames;
        for (int i = 0; i < 2; ++i) o.ledgers.incoming[i] = o.player[i].incoming;
    }
    for (int i = 0; i < o.players && i < 2; ++i) {
        if (o.busyLeft[i] > 0) ageLeft(o.busyLeft[i], o.overdue[i], frames);
        if (i != o.me) ageOther(o, i, frames);
    }
}

// Experimental input path. Caller supplies a current, independently validated
// Observation; this class does not read processes or authorize native samples.
// Only already sent buttons are replayed. Future pairs and opponent inputs are
// never supplied to prediction. PrimaryPlayer14 (primary_play14.h) plays by it.
class PredictiveInput {
    struct Command {int64_t at;uint8_t buttons;};
    std::deque<Command> sent_;
#if JURAIC_NET_SEAT
    juraic::ai::Agent* agent_;
#else
    juraic::ai::Agent& agent_;
#endif
    std::optional<juraic::Player> expected_;
    int64_t last_=-1;
    uint8_t held_=0,applied_=0;
    uint8_t given_=0;     // the buttons last given, whatever the frame they were for was reckoned to have gone by with since
    bool againThen_=false; // ... and whether the way of the pair was to be planned again as they were given
    // The own side the expected one was played on from, and the pairs known then (undelivered).
    juraic::Player expectedFrom_;
    juraic::Tsumo expectedKnown_{};
    uint8_t at(int64_t frame)const{
        uint8_t b=applied_;for(const auto& c:sent_){if(c.at>frame)break;b=c.buttons;}return b;
    }
public:
    static bool sameControl(const juraic::Player& a,const juraic::Player& b){
        return a.phase==b.phase && a.nextPair==b.nextPair && a.field==b.field &&
            (a.phase!=juraic::Phase::Control || (a.colors.axis==b.colors.axis && a.colors.child==b.colors.child && a.pair==b.pair));
    }
    // Frames spent in the physical input queue; zero means a direct local game.
    int delay() const { return delay_; }
    void setDelay(int frames) {
        delay_ = std::clamp(frames, 0, 30);
        reset();
    }
    long corrections=0,unknown=0;
    // The caller shows a side without a pair in its hands as waiting for its pair only (the landing, a chain and
    // falling garbage are not told apart): what was expected is then held against what is shown only while a pair
    // is in the hands.
    bool pairOnly=false;
    // A pair shown in the hands that the engine, played on by the buttons sent, has put already (the game locks it later
    // than the engine reckons): the down button stays held, so that it does not lie there until it locks by itself.
    bool downInHand=false;
    juraic::ai::Observation predicted;
    bool predictionComplete=false;
#if JURAIC_NET_SEAT
    explicit PredictiveInput(juraic::ai::Agent& agent,int inputDelay):agent_(&agent),delay_(std::clamp(inputDelay,0,30)){}
    void takeAgent(juraic::ai::Agent& agent) { agent_ = &agent; }
    // 打ち手のボタンを、送る前に直す口（空なら、そのまま送る）。
    std::function<uint8_t(const juraic::ai::Observation&,uint8_t)> refine;
#else
    explicit PredictiveInput(juraic::ai::Agent& agent,int inputDelay):agent_(agent),delay_(std::clamp(inputDelay,0,30)){}
#endif
    uint8_t plannedAt(int64_t gameFrame)const{return at(gameFrame);}
    // The own side as the model has it after the frame the buttons last given are for (nothing: not known). For records.
    const std::optional<juraic::Player>& expected()const{return expected_;}
    void reset(){sent_.clear();expected_.reset();last_=-1;held_=applied_=0;predictionComplete=false;again_=false;}
    uint8_t tick(const juraic::ai::Observation& current){return advance(current,false,{});}
    // A frame the sender was not called in, made up afterwards: the buttons stayed as they were for it. The AI is shown
    // the frame all the same (it misses no frame: not the one before its pair appears), what it answers is not sent, and
    // the way of its pair is planned again in the next frame unless `sent` from the clock matched what the AI answered.
    uint8_t stay(const juraic::ai::Observation& current, std::optional<uint8_t> sent = {}){
        return advance(current,true,sent);
    }
    // The buttons last given went out too late for the frame they were for: that frame went by with the buttons before
    // them. The buttons kept for it and the side expected after it are made so, and the way of the pair is planned again
    // in the next frame (as after stay).
    void undelivered(){
        if(!sent_.empty())instead(sent_.size()>1?sent_[sent_.size()-2].buttons:applied_);
    }
    // ... with nothing held: the buttons were let go before the game came to that frame.
    void released(){
        if(!sent_.empty())instead(0);
    }
    // The buttons last given (nothing: none, or buttons that take more than a frame to reach the game).
    std::optional<uint8_t> given()const{
        return delay_!=0 || sent_.empty()?std::nullopt:std::optional<uint8_t>(given_);
    }
    // They had reached the game all the same: the frame they were for went by with them, whatever it was reckoned to have
    // gone by with since (undelivered, released). Whether it was reckoned otherwise.
    bool delivered(){
        if(sent_.empty() || sent_.back().buttons==given_)return false;
        instead(given_);
        again_=againThen_;
        return true;
    }
    // The buttons before the last ones given, when the last ones are others (nothing: the same, none given, or buttons
    // that take more than a frame to reach the game).
    std::optional<uint8_t> earlier()const{
        if(delay_!=0 || sent_.empty() || !expected_)return {};
        const uint8_t before=sent_.size()>1?sent_[sent_.size()-2].buttons:applied_;
        return sent_.back().buttons==before?std::nullopt:std::optional<uint8_t>(before);
    }
    // The pair seen at (x, y, upper, dir) after the frame the last buttons were for: where they bring it (`given`), where
    // the buttons before them bring it (`stayed`) - both, when the two bring it to the same place.
    struct Brought {bool given=false,stayed=false;};
    Brought brought(int x,int y,bool upper,int dir)const{
        const auto before=earlier();
        if(!before)return {};
        const auto there=[&](const juraic::Player& q){
            return q.phase==juraic::Phase::Control && q.pair.x==x && q.pair.y==y && q.pair.upper==upper && int(q.pair.dir)==dir;
        };
        juraic::Player with=expectedFrom_;juraic::Incoming nobody;
        juraic::advancePlayer(with,nobody,*before,expectedKnown_,predicted.rules,predicted.timing,predicted.frame);
        return {there(*expected_),there(with)};
    }
private:
    void instead(uint8_t before){
        Command& last=sent_.back();
        if(last.buttons==before)return;
        last.buttons=before;
        if(expected_){
            expected_=expectedFrom_;juraic::Incoming nobody;
            juraic::advancePlayer(*expected_,nobody,before,expectedKnown_,predicted.rules,predicted.timing,predicted.frame);
        }
        again_=true;
    }
    int delay_;
    bool again_=false;
    uint8_t advance(const juraic::ai::Observation& current,bool keep,std::optional<uint8_t> sent){
        if(current.me<0 || current.me>=current.players || current.players>2 || current.frame<0 || current.state!=juraic::RoundState::Playing){reset();return 0;}
        if(current.frame==last_)return held_;
        if(current.frame<last_){reset();return 0;}
        while(!sent_.empty() && sent_.front().at<current.frame){applied_=sent_.front().buttons;sent_.pop_front();}
        predicted=current;
        juraic::Tsumo known{};
        // Populate only the pairs already visible to this observation.
        const auto& visible=current.mine();
        for(int i=std::max(0,visible.count()-juraic::TSUMO_PAIRS);i<visible.count();++i){
            const auto pair=visible.pair(i);known.piece[(i%juraic::TSUMO_PAIRS)*2]=pair.axis;known.piece[(i%juraic::TSUMO_PAIRS)*2+1]=pair.child;
        }
        auto& mine=predicted.player[current.me];
        predictionComplete=true;
        for(int k=0;k<delay_;++k){
            if(mine.phase==juraic::Phase::Decide || (mine.phase==juraic::Phase::Next && !visible.known(mine.nextPair))){predictionComplete=false;++unknown;break;}
            juraic::Incoming nobody;
            juraic::advancePlayer(mine,nobody,at(current.frame+k),known,current.rules,current.timing,current.frame+k);
        }
        predicted.frame=current.frame+delay_;
        ageUnplayed(predicted,delay_); // (the other seat and the busy frames as of that frame too)
        if(!predictionComplete){if(sent)held_=*sent;else if(!keep)held_=0;expected_.reset();}
        else {
            const bool off=expected_ && (current.frame!=last_+1 || (pairOnly?mine.phase==juraic::Phase::Control && !sameControl(*expected_,mine):!sameControl(*expected_,mine)));
            if(off || (again_ && mine.phase==juraic::Phase::Control)){
#if JURAIC_NET_SEAT
                ++corrections;if(auto* placing=dynamic_cast<juraic::ai::PlacementAgent*>(agent_))placing->steer(predicted);
#else
                ++corrections;if(auto* placing=dynamic_cast<juraic::ai::PlacementAgent*>(&agent_))placing->steer(predicted);
#endif
            }
#if JURAIC_NET_SEAT
            uint8_t answered=agent_->frame(predicted);
            if(refine && !keep)answered=refine(predicted,answered);
#else
            uint8_t answered=agent_.frame(predicted);
#endif
            if(downInHand && current.self().phase==juraic::Phase::Control && mine.phase!=juraic::Phase::Control && mine.phase!=juraic::Phase::Dead)answered|=juraic::BTN_DOWN;
            if(!keep){held_=answered;again_=false;}
            else if(sent){held_=*sent;again_=*sent!=answered;}
            else again_=true;
            expected_=mine;
            if(mine.phase==juraic::Phase::Decide || (mine.phase==juraic::Phase::Next && !visible.known(mine.nextPair)))expected_.reset();
            else {expectedFrom_=mine;expectedKnown_=known;juraic::Incoming nobody;juraic::advancePlayer(*expected_,nobody,held_,known,current.rules,current.timing,predicted.frame);}
        }
        sent_.push_back({predicted.frame,held_});given_=held_;againThen_=again_;last_=current.frame;return held_;
    }
};
} // namespace play::realgame
