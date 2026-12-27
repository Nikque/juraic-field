#pragma once
// 打ち方の札 z。1つのネットに「普段」（0）と「大きく組む」（1）の2つの打ち方を学ばせ、
// どちらで行くかを、根の局面のネットの値で決める。
//   - 札の欄は Feat の glob::gap。木は、この欄を必ず札で上書きする（makeFeat は対局の規則の印を入れる）。
//   - 札を付けるのは、根の席の節だけ。相手の節はいつも0（相手がどちらで打つかは知らない）。
//   - 1つの根の木の中では替えない（札の違う値どうしを、同じ木で比べない）。前の札で読んだ節は、両席とも鍵が違うので使われない
//     （相手の節の統計にも、自分の打ち方の結果が入っている）。
#include "net/search.h"

namespace juraic::net::tree {

// 攻防の局面：自分へ向かう物があるか、相手が連鎖中。
inline bool loud(const Feat& f) { return f.side[0][side::total] != 0 || f.glob[glob::opChain] != 0; }
// 同じ事の見込み（自分の組がまだ出ていない、考え続ける根のため）。
inline bool loud(const ai::Duel& d, int seat) {
    const ai::DuelPlayer& rival = d.player[1 - seat];
    return d.player[seat].incoming.total() > 0 || (rival.phase == ai::DuelPhase::Check && rival.chain.chains > 0);
}
inline void setStyle(Feat& f, int z) { f.glob[glob::gap] = int8_t(z ? RAW_ONE : 0); }

struct Style {
    bool on = false; // 札の機能を使う（SearchParams::styled、または style が 0 でない）
    int will = 0;    // 決めている札（意思）
    int now = 0;     // この根で実際に読む札（styleHold=2 の攻防の根だけ、will と違って 0）

    void clear() { will = now = 0; }
    // 大きく組むための部品（静かな時のビームの候補・火力の目・道筋）を、この根で使うか。札の機能を使う時は、組む札で読む根だけ（普段の札は、部品の無い土台のまま）。
    // 相手の連鎖への返しのビーム（ans）は、札によらずいつも使う（tree::Guide::quietOk）。
    bool builds() const { return !on || now; }
    void mark(Feat& f, bool own) const { setStyle(f, own && now); }
    Key key(Key k) const {
        if (now) k.b ^= 0x5354594C452D7A31ull;
        return k;
    }
    // 根を受けた時。
    void begin(const SearchParams& p, const ai::Duel& d, int seat) {
        on = p.styled || p.style != 0;
        if (p.style != 2) will = p.style != 0;
        now = will && !(p.styleHold == 2 && loud(d, seat));
    }
    // 根の席の組が出ている時。v：その席の局面。自動（style=2）なら、z＝0・1 の値を比べて替えるかを決める。
    void choose(const SearchParams& p, const View& v, Evaluator& evaluator, Decision& d) {
        if (p.style) {
            Feat f[2];
            makeFeat(v, f[0]);
            d.styleHeld = p.styleHold != 0 && loud(f[0]);
            if (p.style == 2 && !d.styleHeld) {
                f[1] = f[0];
                setStyle(f[0], 0), setStyle(f[1], 1);
                Eval e[2];
                evaluator.eval(f, 2, e);
                d.evals += 2, ++d.batches;
                d.styleGain = e[1].value - e[0].value;
                if ((will ? -d.styleGain : d.styleGain) > p.styleGap) will = 1 - will, d.styleTurned = true;
            }
            now = will && !(p.styleHold == 2 && d.styleHeld);
        }
        d.style = now, d.styleWill = will;
    }
};

} // namespace juraic::net::tree
