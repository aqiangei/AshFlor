#include "test.h"
#include "server_harness.h"
#include "server/db.h"
#include "test_data.h"

using namespace flix;
using namespace flix::testsupport;

TEST(canopy_save_equipped_guardian_petal_and_spare_survive_shutdown) {
    Harness h("canopy-save", [](const std::string& path) {
        seedUser(path, "canopykeeper", "password7");
        seedStack(path, "canopykeeper", "petal_bud_6_4", Rarity::Rare, 2);
    }, dataDir(), 0);
    NetClient client;
    if (!h.ready || !loginAs(h, client, "canopykeeper", "password7")) {
        CHECK(false);
        return;
    }
    const auto index = content().petalIndex("bud_6_4");
    CHECK(index != kNoPetal);
    if (index == kNoPetal) return;
    client.setLoadoutSlot(0, index, Rarity::Rare);
    CHECK(awaitProfile(h, client, [&](const auto& profile) {
        return !profile.loadout.empty() && profile.loadout[0].petalIndex == index &&
               profile.loadout[0].rarity == Rarity::Rare;
    }));
    h.server.shutdown();

    // A fresh database must recover the stable ID in both storage formats.
    Database saved;
    std::string error;
    CHECK(saved.load(h.dbPath, error));
    const Account* account = saved.findUser("canopykeeper");
    CHECK(account != nullptr);
    if (!account) return;
    const auto& record = saved.progress(account->id);
    CHECK_EQ(record.itemCount(Rarity::Rare, "petal_bud_6_4"), 1);
    CHECK(!record.loadout.empty() && record.loadout[0].has_value());
    if (record.loadout.empty() || !record.loadout[0]) return;
    CHECK_EQ(record.loadout[0]->petalType, std::string("bud_6_4"));
    CHECK_EQ(record.loadout[0]->rarity, Rarity::Rare);
}
