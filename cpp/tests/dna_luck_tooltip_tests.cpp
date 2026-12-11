#include "test.h"
#include "server_harness.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/i18n.h"
#include <cstdlib>

using namespace flix;
using namespace flix::testsupport;

namespace {
void checkDnaProbability(const NetClient& client, double expectedLuck) {
    for (auto language : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(language);
        const std::string luckLabel = language == ui::Language::Zh
            ? "当前总幸运：" : "Current total Luck: ";
        const std::string chanceLabel = language == ui::Language::Zh
            ? "单片按当前幸运的突变概率：" : "Mutation chance per eligible DNA at current Luck: ";
        for (const char* id : {"dna", "magic_dna"}) {
            const auto index = content().petalIndex(id);
            auto lines = ui::petalTooltipLines(index, Rarity::Common, client.profile().skills, 1.0);
            ui::appendDnaLuckTooltip(lines, index, client);
            bool luck = false, chance = false;
            for (const auto& line : lines) {
                if (line.text.find(luckLabel) == 0) {
                    CHECK_NEAR(std::strtod(line.text.c_str() + luckLabel.size(), nullptr), expectedLuck, .001);
                    luck = true;
                }
                if (line.text.find(chanceLabel) == 0) {
                    CHECK_NEAR(std::strtod(line.text.c_str() + chanceLabel.size(), nullptr),
                               dnaMutationChance(1, expectedLuck) * 100.0, .001);
                    chance = true;
                }
            }
            CHECK(luck); CHECK(chance);
        }
    }
}
}

TEST(feedback_8635_dna_tooltip_tracks_actual_luck_from_talents_and_equipment) {
    Harness h("dna-current-luck", [](const std::string& path) {
        seedUser(path, "luckhero", "password7");
        Database db; std::string error; CHECK(db.load(path, error));
        const auto* user = std::as_const(db).findUser("luckhero");
        CHECK(user); if (!user) return;
        auto& record = db.progress(user->id);
        for (int level = 1; level < 100; ++level) record.totalXp += xpForNextLevel(level);
        record.skills.set(SkillId::Luck, 3);
        record.loadout.resize(kLoadoutSlots);
        record.loadout[0] = StoredItem{"petal", Rarity::Rare, "clover"};
        record.loadout[1] = StoredItem{"petal", Rarity::Common, "dna"};
        db.markDirty(); CHECK(db.save());
    }, dataDir(), 0);
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "luckhero", "password7"));
    client.joinGame(900, 720, {}, "luckhero");
    const double talentLuck = client.profile().skills.luck();
    CHECK(talentLuck > 0.0);
    const double withClover = 1.0 + talentLuck +
        content().petalStats(content().petalIndex("clover"), Rarity::Rare).modifiers.luck;
    CHECK(h.stepUntil({&client}, [&] {
        return client.status() == NetClient::Status::Playing &&
               std::abs(client.view().self().luck - withClover) < 1e-10;
    }, 500));
    const Entity body = bodyNamed(h.server.world(), "luckhero");
    CHECK(body != NULL_ENTITY); if (body == NULL_ENTITY) return;
    CHECK_NEAR(client.view().self().luck, h.server.world().get<PlayerModifiers>(body).luck, 1e-10);
    checkDnaProbability(client, withClover);

    client.setLoadoutSlot(0, kNoPetal, Rarity::Common);
    CHECK(h.stepUntil({&client}, [&] {
        return client.profile().loadout[0].empty() &&
               std::abs(client.view().self().luck - (1.0 + talentLuck)) < 1e-10;
    }, 500));
    checkDnaProbability(client, 1.0 + talentLuck);
    client.leaveGame();
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::LoggedIn; }));
    auto lines = ui::petalTooltipLines(content().petalIndex("dna"), Rarity::Common, {}, 1.0);
    ui::appendDnaLuckTooltip(lines, content().petalIndex("dna"), client);
    bool stale = false;
    for (const auto& line : lines) stale |= line.text.find("Current total Luck:") == 0;
    CHECK(!stale);
    client.joinGame(900, 720, {}, "luckhero");
    CHECK(h.stepUntil({&client}, [&] {
        return client.status() == NetClient::Status::Playing &&
               std::abs(client.view().self().luck - (1.0 + talentLuck)) < 1e-10;
    }));
    checkDnaProbability(client, 1.0 + talentLuck);
    client.disconnect();
    h.step(5, {&client});
    CHECK(loginAs(h, client, "luckhero", "password7"));
    client.joinGame(900, 720, {}, "luckhero");
    CHECK(h.stepUntil({&client}, [&] {
        return client.status() == NetClient::Status::Playing &&
               std::abs(client.view().self().luck - (1.0 + talentLuck)) < 1e-10;
    }));
    checkDnaProbability(client, 1.0 + talentLuck);
}

TEST(feedback_8635_dna_chance_floors_luck_and_caps_combined_probability) {
    CHECK_NEAR(dnaMutationChance(0, 2.0), 0.0, 1e-12);
    CHECK_NEAR(dnaMutationChance(1, .5), .01, 1e-12);
    CHECK_NEAR(dnaMutationChance(3, 2.0), .06, 1e-12);
    CHECK_NEAR(dnaMutationChance(200, 2.0), 1.0, 1e-12);
}
