#include "../native/yamato_style.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

    // One Judgement Cut End hitting 200 zombies yields 200 (Rank D=1),
    // and every victim of that cast shares rewardRank == 0 while the next cast gets 1.
    auto wave = m.begin(Move::End);
    assert(m.rewardRank(wave)==0);
    for (int pulse=0; pulse<20; ++pulse)
        for (int i=1; i<=200; ++i) m.hit(wave,i);
    assert(m.score()==200 && m.rank()==1 && m.rewardRank(wave)==0);
    assert(m.rewardRank(m.begin(Move::Shot))==1);

    m.reset();
    wave = strike(Move::End);
    for (int kills=1; kills<=200; ++kills) {
        m.confirmedKill(wave);
        assert(m.score()==200+50*kills);
        if (kills==13) assert(m.rank()==3);
        if (kills==14) assert(m.rank()==4 && m.takePromotion()==4);
        if (kills==24) assert(m.rank()==5);
        if (kills==38) assert(m.rank()==6);
        if (kills==56) assert(m.rank()==7);
    }
    assert(m.view().fill==1.f);
    m.confirmedKill(strike(Move::Rapid));
    assert(m.score()==10200);
    m.tick(14.5);
    assert(m.rank()==7 && std::abs(m.view().alpha-.5f)<.001f);
    m.tick(.5);
    assert(!m.score());
    m.confirmedKill(wave);
    m.hit(miss,1);
    assert(!m.score());

    // Normal move decay {100, 40, 15, 0}: 40 + 16 + 6 = 62 (first cast already counted in history!)
    auto first = strike(Move::Iai);
    for (int i=0;i<9;++i) m.hit(first,1);
    assert(m.score()==40);
    for (int i=0;i<10;++i) strike(Move::Iai);
    assert(m.score()==62);

    // Precision move decay {100, 65, 35, 10}: 105 + 68 + 37 + 11 + 11 = 232 (cannot spam to SSS!)
    m.reset();
    for (int i=0;i<5;++i) strike(Move::Perfect);
    assert(m.score()==232 && m.rank()==1);

    // Rapid (80) + capped sheath (+30) = 110; AirCut (+20% family +30% air = 135) -> 245;
    // Extra target on Rapid (+80/20 = +4) -> 249.
    m.reset();
    auto dash = strike(Move::Rapid);
    m.sheath(dash); m.sheath(dash);
    assert(m.score()==110);
    strike(Move::AirCut);
    assert(m.score()==245);
    m.hit(dash,2);
    assert(m.score()==249);
    // Grace at Rank D (idle <= 4s) does not drain; then loses 45/s.
    m.tick(4.);
    assert(m.score()==249);
    m.tick(.5);
    assert(m.score()>=226 && m.score()<=227);
    m.tick(10.5);
    assert(!m.score() && !m.view().alpha);

    // Diverse combo rotation climbs smoothly to SSS (3000+, capped at 3400).
    const Move rotation[] = {
        Move::Iai, Move::AirCut, Move::Rapid, Move::Perfect,
        Move::Spiral, Move::AirIai, Move::Cut, Move::AirFinal, Move::End
    };
    int safety = 0;
    while (m.rank() < 7 && safety < 100) {
        strike(rotation[safety % (sizeof(rotation)/sizeof(*rotation))]);
        ++safety;
    }
    assert(m.rank()==7 && m.view().fill==1.f && m.score()>=3000 && m.score()<=kMaxPoints);

    // SSS: 2 seconds of grace, then 200/s.
    while (m.score()<kMaxPoints) strike(rotation[safety++ % 9]);
    const int sssStart = m.score();
    m.tick(2.0);
    assert(m.score()==sssStart);
    m.tick(1.0);
    assert(std::abs(sssStart - m.score() - 200)<=1);

    // Flat damage penalty, including surplus SSS points and sub-D scores.
    m.reset();
    wave = strike(Move::End);
    for (int i=0; i<100; ++i) m.confirmedKill(wave);
    m.hurt();
    assert(m.score()==5150 && m.rank()==7);
    m.reset();
    strike(Move::Perfect);
    m.hurt();
    assert(m.score()==55 && m.rank()==0);
    m.hurt();
    assert(m.score()==5);
    m.hurt();
    assert(!m.score());

    // Simulate a future 3-stage sword combo with Shot (zero score, no history/chain break)
    // and with Spiral (scores + variety bonus, still does not break the sword combo).
    MoveDef a{Move(100),Family::Blade,100,false,false,false,1,1};
    MoveDef b{Move(101),Family::Blade,100,false,false,false,1,2};
    MoveDef c{Move(102),Family::Blade,100,false,false,true,1,3};
    m.hit(m.begin(a),1);
    strike(Move::Shot);
    m.hit(m.begin(b),1);
    m.hit(m.begin(c),1);
    assert(m.score()==325);
    m.reset();
    m.hit(m.begin(a),1);
    strike(Move::Spiral); // 90 * 1.2 = 108, does not interrupt Blade chain
    m.hit(m.begin(b),1);  // 100
    m.hit(m.begin(c),1);  // 125
    assert(m.score()==433);
    m.reset();
    m.hit(m.begin(b),1);
    m.hit(m.begin(c),1);
    assert(m.score()==200);

    // Normal Mirage Shot never adds score or resets idle timer, but still keeps rewardRank.
    m.reset();
    for (int i=1; i<=5; ++i) {
        auto sc = m.begin(Move::Shot);
        m.hit(sc, i);
    }
    assert(m.score()==0 && m.rank()==0);
    strike(Move::Perfect); // 105 (Rank D=1)
    assert(m.rank()==1);
    auto shotRankCast = m.begin(Move::Shot);
    assert(m.rewardRank(shotRankCast)==1); // keeps current rank for Red Orb payout
    m.tick(4.2); // past Rank D 4s grace -> draining (dropped below 100 into Rank 0)
    const int drainingScore = m.score();
    assert(drainingScore < 100);
    m.hit(shotRankCast, 1);
    assert(m.score()==drainingScore); // Shot did not add points or reset drain

    // The 4 Mirage Blade skills climb rapidly when chained (Spiral/Blister/Storm/Rain).
    m.reset();
    strike(Move::Spiral);  // 90
    strike(Move::Blister); // 95
    strike(Move::Storm);   // 95
    strike(Move::Rain);    // 100 -> 380 (Rank C=2)
    assert(m.score()==380 && m.rank()==2);
    // With 2 extra targets each across a horde: 90+8 + 95+8 + 95+8 + 100+10 = 414 (C).
    m.reset();
    for (Move mv : {Move::Spiral, Move::Blister, Move::Storm, Move::Rain}) {
        auto mc = m.begin(mv);
        for (int i=1; i<=3; ++i) m.hit(mc, i);
    }
    assert(m.score()==414 && m.rank()==2);

    // Expired ring buffer slots never evict newer casts.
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
        m.tick(15);
        m.hit(move,8);
        assert(!m.score());
    }
    assert(m.begin(Move::Count)==0);

    const int samples[] = {80,200,450,750,1100,1700,2400,3300};
    const double grace[] = {4,4,4,3.5,3.5,2.5,2.5,2};
    const int rates[] = {40,45,55,65,85,115,155,200};
    for (int i=0; i<8; ++i) {
        m.reset();
        auto cast = m.begin({Move::Cut, Family::Dimension, samples[i]});
        m.hit(cast,1);
        m.confirmedKill(cast);
        m.tick(grace[i]);
        assert(m.score()==samples[i]);
        m.tick(1.);
        assert(std::abs(samples[i]-m.score()-rates[i])<=1);
    }

    // Frame-rate independence across 30 / 60 / 144 FPS over 3.0s idle from SSS.
    int scoreAtFps[3] = {};
    int idx = 0;
    for (int fps : {30, 60, 144}) {
        m.reset();
        for (int i=0; m.rank() < 7 || m.score() < kMaxPoints; ++i)
            strike(rotation[i % (sizeof(rotation)/sizeof(*rotation))]);
        assert(m.score() == kMaxPoints);
        for (int i=0; i<fps*3; ++i) m.tick(1./fps);
        scoreAtFps[idx++] = m.score();
    }
    assert(std::abs(scoreAtFps[0] - scoreAtFps[1]) <= 10);
    assert(std::abs(scoreAtFps[1] - scoreAtFps[2]) <= 10);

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
        auto c1 = p.begin(Move::Perfect);
        p.hit(c1, 1); // 0 -> D (105 >= 100)
        assert(p.rank() == 1);
        assert(p.takePromotion() == 1);
        assert(p.takePromotion() == 0);

        // Multi-rank jump in one diverse burst returns highest rank reached
        p.reset();
        assert(p.takePromotion() == 0);
        auto j1 = p.begin(Move::End);
        for (int i = 1; i <= 3; ++i) p.hit(j1, i); // 200 (D)
        auto j2 = p.begin(Move::AirFinal);         // 150 * 1.5 = 225 -> 425 (C)
        p.hit(j2, 1);
        assert(p.rank() == 2);
        assert(p.takePromotion() == 2);
        assert(p.takePromotion() == 0);

        // Taking damage clears pending promotion
        p.reset();
        auto c2 = p.begin(Move::Perfect);
        p.hit(c2, 1);
        assert(p.rank() >= 1);
        p.hurt();
        assert(p.takePromotion() == 0);

        // Re-promoting after damage triggers again
        auto c3 = p.begin(Move::Perfect);
        p.hit(c3, 1);
        assert(p.takePromotion() == p.rank());
    }
    puts("PASS style: unique casts, targets, chains, rank, decay, damage, payouts, promotions");
}
