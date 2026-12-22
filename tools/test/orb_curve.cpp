// Standalone MinGW test. No game process, worker thread or game files.
#include "../native/yamato_progression.cpp"
#include <cassert>

YamatoConfig g_cfg{};
YamatoRuntimeState g_state{};
char g_gameDir[MAX_PATH]{}, g_modDir[MAX_PATH]{}, g_iniPath[MAX_PATH]{};
void LogMsg(const char*, ...) {}

using namespace YamatoProgression;

static void checkpoint(int budget, int body, int sword, int remaining) {
    g_prog.redOrbs = budget;
    assert(TryUnlockMirageSkill(0) && TryUnlockMirageSkill(1));
    for (int i = 1; i < body; ++i) assert(TryUpgradeBodyDamage());
    for (int i = 1; i < sword; ++i) assert(TryUpgradeMirageDamage());
    assert(g_prog.redOrbs == remaining);
    assert(TryResetAllUpgrades() == UpgradeResult::Ok && g_prog.redOrbs == budget);
}

int main() {
    g_progDetaching = true; // disable asynchronous disk writes
    g_activeSaveBound = true;
    checkpoint(20680, 4, 2, 380);
    checkpoint(25529, 4, 3, 2229);
    checkpoint(46669, 5, 5, 4369);
    checkpoint(73867, 6, 6, 7567);
    for (int p = 0; p < 3; ++p) {
        g_cfg.redOrbPreset = p;
        g_prog.purpleOrbPreset = p;
        g_prog.purpleOrbs = kDtPresetTotalCost[p];
        for (int i = 0; i < 7; ++i) assert(TryExpandDtGauge());
        assert(g_prog.purpleOrbs == 0);
        g_prog.redOrbs = 5000000;
        for (int i = 1; i < 12; ++i) {
            assert(TryUpgradeBodyDamage() && TryUpgradeMirageDamage());
        }
        for (int i = 0; i < 4; ++i) assert(TryUnlockMirageSkill(i));
        g_cfg.redOrbPreset = (p + 1) % 3;
        assert(TryRefundMirageSkill(3) && TryRefundBodyDamage() && TryRefundMirageDamage());
        assert(TryResetAllUpgrades() == UpgradeResult::Ok);
        assert(g_prog.redOrbs == 5000000 && g_prog.purpleOrbs == kDtPresetTotalCost[p]);
    }
    g_cfg.redOrbPreset = 2;
    assert(TryUnlockMirageSkill(3));
    g_cfg.redOrbPreset = 0;
    assert(TryUnlockMirageSkill(2));
    auto snapshot = GetProgressionSnapshot();
    char ini[2048]{};
    int len = FormatProgressionIniContent(snapshot, ini, sizeof(ini));
    assert(len > 0 && len < sizeof(ini));
    const char* value = std::strstr(ini, "RedPaidPresets=");
    assert(value && std::strtoll(value + std::strlen("RedPaidPresets="), nullptr, 10)
                    == snapshot.redPaid.bits);
    g_cfg.redOrbPreset = 1;
    assert(snapshot.totalSpentRedOrbs == 32000 + 6400);
    assert(TryResetAllUpgrades() == UpgradeResult::Ok && g_prog.redOrbs == 5000000);
    g_prog.redOrbs = 2499;
    int64_t deficit = 0;
    assert(!TryUpgradeBodyDamage(nullptr, &deficit) && deficit == 1);
    assert(g_prog.redOrbs == 2499);
    puts("PASS: 4 story budgets, 3 presets, refunds, DT totals, deficit");
}
