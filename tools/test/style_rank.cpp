#include "../native/yamato_style.h"
#include <cassert>
#include <cstdio>
using namespace YamatoStyle;

int main() {
    Meter m;
    auto strike = [&](Move id) {
        Cast cast = m.begin(id);
        m.hit(cast, 1);
        return cast;
    };
    const auto miss = m.begin(Move::Rapid);
    m.sheath(miss);
    assert(m.score()==0);
    auto wave = m.begin(Move::End);
    assert(m.rewardRank(wave)==0);
    for (int pulse=0; pulse<20; ++pulse)
        for (int i=1; i<=200; ++i) m.hit(wave,i);
    assert(m.score()==325 && m.rank()==3 && m.rewardRank(wave)==0);
    assert(m.rewardRank(m.begin(Move::Shot))==3);
    m.reset();
    m.hit(miss,1);
    assert(!m.score());
    auto first = strike(Move::Iai);
    for (int i=0;i<9;++i) m.hit(first,1);
    assert(m.score()==40);
    for (int i=0;i<10;++i) strike(Move::Iai);
    assert(m.score()==68);
    m.reset();
    auto dash = strike(Move::Rapid);
    m.sheath(dash); m.sheath(dash);
    assert(m.score()==130);
    strike(Move::AirCut);
    assert(m.score()==265);
    m.hit(dash,2);
    assert(m.score()==273);
    m.tick(3);
    assert(m.score()==273);
    m.tick(.5);
    assert(m.score()==213);
    m.tick(6.5);
    assert(!m.score() && !m.view().alpha);
    for (int i=0;i<14;++i) strike(Move::Perfect);
    assert(m.rank()==7 && m.view().fill==1);
    m.hurt();
    assert(m.rank()==5);
    m.hurt();
    assert(m.rank()==3);
    m.hurt();
    assert(m.rank()==1);
    m.hurt();
    assert(!m.score());
    // Simulate a future 3-stage sword combo with a projectile between stages.
    MoveDef a{Move(100),Family::Blade,100,false,false,false,1,1};
    MoveDef b{Move(101),Family::Blade,100,false,false,false,1,2};
    MoveDef c{Move(102),Family::Blade,100,false,false,true,1,3};
    m.hit(m.begin(a),1);
    strike(Move::Shot);
    m.hit(m.begin(b),1);
    m.hit(m.begin(c),1);
    assert(m.score()==349);
    m.reset();
    m.hit(m.begin(b),1);
    m.hit(m.begin(c),1);
    assert(m.score()==200);
    m.reset();
    auto stale=m.begin(Move::Cut);
    for(int i=0;i<256;++i) m.begin(Move::Cut);
    m.hit(stale,1);
    assert(!m.score());
    const int expected[]={25,26,28,30,33,38,44,50};
    for (unsigned i=0; i<unsigned(Move::Count); ++i) {
        m.reset();
        auto move = m.begin(Move(i));
        m.hurt();
        for (int pulse=0; pulse<9; ++pulse) m.hit(move,7);
        assert(m.score()==moves[i].points);
        m.tick(10);
        m.hit(move,8);
        assert(!m.score());
    }
    assert(m.begin(Move::Count)==0);
    for (int fps : {30,60,144}) {
        m.reset();
        for (int i=0;i<14;++i) strike(Move::Perfect);
        for (int i=0;i<fps*5;++i) m.tick(1./fps);
        assert(m.score()>=1580 && m.score()<=1581);
    }
    for(int i=0;i<=7;++i) {
        assert(reward(25,i)==expected[i]);
        assert(reward(600,i)==6*percent[i]);
        assert(reward(0,i)==0);
    }
    assert(reward(INT64_MAX,7)==INT64_MAX);
    // Promotion notification tests (single step, multi-rank jump, consume-once, hurt/reset clear)
    {
        Meter p;
        assert(p.takePromotion() == 0);
        auto c1 = p.begin(Move::Cut);
        p.hit(c1, 1); // 0 -> D (or >= 1)
        const int r1 = p.rank();
        if (r1 >= 1) {
            assert(p.takePromotion() == r1);
            assert(p.takePromotion() == 0);
        }
        // Multi-rank jump in one cast returns highest rank reached
        p.reset();
        assert(p.takePromotion() == 0);
        auto jce = p.begin(Move::End);
        for (int i = 1; i <= 4; ++i) p.hit(jce, i);
        const int rJump = p.rank();
        assert(rJump >= 2);
        assert(p.takePromotion() == rJump);
        assert(p.takePromotion() == 0);
        // Taking damage clears pending promotion
        p.reset();
        auto c2 = p.begin(Move::Perfect);
        p.hit(c2, 1);
        assert(p.rank() >= 1);
        p.hurt();
        assert(p.takePromotion() == 0);
        // Re-promoting after reset triggers again
        auto c3 = p.begin(Move::Perfect);
        p.hit(c3, 1);
        assert(p.takePromotion() == p.rank());
    }
    puts("PASS style: unique casts, targets, chains, rank, decay, damage, payouts, promotions");
}
