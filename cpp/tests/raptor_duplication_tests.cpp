#include "test.h"
#include "test_data.h"
#include "server/systems/petals.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"

using namespace flix;

namespace {
struct RaptorRig {
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    Entity player = world.create();
    double now = 1000;
    RaptorRig(int slot, int talent) {
        world.add<PlayerTag>(player);
        world.add<Transform>(player, Transform{{1000, 1000}, 0});
        world.add<Motion>(player);
        world.add<Knockback>(player);
        world.add<Body>(player, Body{kPlayerBaseRadius, 1});
        world.add<Health>(player, Health{1000, 1000, 0, 0});
        world.add<Faction>(player, Faction{Team::Players, false});
        world.add<PlayerProgress>(player);
        world.add<PlayerInput>(player);
        world.add<PlayerModifiers>(player);
        world.add<PlayerLocation>(player);
        world.add<Loadout>(player);
        world.add<PetalRing>(player);
        world.add<Afflictions>(player);
        world.add<HitCooldowns>(player);
        auto& skills = world.add<PlayerSkillTree>(player).skills;
        skills.set(SkillId::Loadout, 4);
        skills.set(SkillId::Duplicator, talent);
        equip(slot, "jurassic_raptor_egg");
    }
    void equip(int slot, const char* id) {
        auto& s = world.get<Loadout>(player).slots[slot];
        s.configIndex = content().petalIndex(id);
        s.rarity = Rarity::PermanentHyper;
    }
    void run() {
        for (int i = 0; i < 1800; ++i) {
            now += net::kTickMillis;
            petals.run(world, content(), now, net::kTickSeconds, commands);
            commands.flush();
        }
    }
    int count(bool raptorsOnly) {
        int n = 0;
        Query<Pet, MobType> pets{world};
        pets.each([&](Entity e, Pet& p, MobType& type) {
            if (p.owner == player && !world.has<Dead>(e) &&
                (!raptorsOnly || type.configIndex == content().mobIndex("jurassic_raptor"))) ++n;
        });
        return n;
    }
};
bool loadRaptorContent() {
    std::string error;
    return loadContent(testsupport::dataDir(), error);
}
}

TEST(feedback_8943_raptor_duplication_hatches_six_only_in_eligible_first_slot) {
    CHECK(loadRaptorContent());
    for (const auto [slot, talent, expected] :
         {std::array<int, 3>{0, -1, 3}, {0, 2, 3}, {0, 3, 6}, {1, 3, 3}}) {
        RaptorRig rig(slot, talent);
        rig.run();
        CHECK_EQ(rig.count(true), expected);
        std::printf("raptor slot=%d talent=%d actual=%d expected=%d\n",
                    slot, talent, rig.count(true), expected);
    }
}

TEST(feedback_8943_raptor_duplication_preserves_shared_pet_cap) {
    CHECK(loadRaptorContent());
    RaptorRig rig(0, 3);
    rig.equip(1, "egg");
    rig.equip(2, "beetle_egg");
    rig.equip(3, "egg");
    rig.run();
    CHECK_EQ(rig.count(true), 6);
    CHECK_EQ(rig.count(false), 30);
}

TEST(feedback_8943_raptor_tooltip_matches_actual_eligible_and_other_slots) {
    CHECK(loadRaptorContent());
    SkillSet skills;
    skills.set(SkillId::Loadout, 4);
    skills.set(SkillId::Duplicator, 3);
    for (auto language : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(language);
        for (int slot : {0, 1}) {
            const auto rows = ui::petalTooltipLines(content().petalIndex("jurassic_raptor_egg"),
                Rarity::PermanentHyper, skills, 1.0, slot);
            bool found = false;
            for (const auto& row : rows) {
                if (row.text.find(language == ui::Language::Zh ? "召唤：" : "Summons: ") == 0 &&
                    row.text.find(slot == 0 ? " x6" : " x3") != std::string::npos) found = true;
            }
            CHECK(found);
        }
    }
}
