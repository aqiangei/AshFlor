#include "test.h"

#include "server_harness.h"
#include "client/ui/absorb_batch.h"
#include "shared/game/absorb.h"
#include "shared/game/components.h"
#include "shared/game/constants.h"

using namespace flix;
using flix::testsupport::awaitProfile;
using flix::testsupport::connectClient;
using flix::testsupport::dataDir;
using flix::testsupport::Harness;
using flix::testsupport::loginAs;
using flix::testsupport::onlyPlayer;
using flix::testsupport::seedStack;
using flix::testsupport::seedUser;

// Absorbing: the craft window's Absorb side, which destroys petals for XP.
// The price is shared/game/absorb.h's; the requests go over a real socket,
// because the Profile that comes back is what the window redraws from.

namespace {

/// Seeds an account's Absorption talent, for the cases about the multiplier.
void seedAbsorbing(const std::string& path, const std::string& username, Rarity tier) {
    Database db;
    std::string error;
    db.load(path, error);
    const Account* account = db.findUser(username);
    if (account == nullptr) return;
    db.progress(account->id).skills.set(SkillId::Absorbing, rarityIndex(tier));
    db.markDirty();
    db.save();
}

/// Sends one Absorb and hands its answer back with `pending` cleared, as the
/// panel reads it.
bool absorb(Harness& h, NetClient& client, const std::vector<NetClient::AbsorbStack>& stacks,
            AbsorbOutcome& out, const std::string& password = "password7") {
    client.requestAbsorb(stacks, password);
    if (!h.stepUntil({&client}, [&] { return client.absorbOutcome().pending; }, 200)) return false;
    out = client.absorbOutcome();
    client.absorbOutcome().pending = false;
    return true;
}

} // namespace

TEST(absorb_curve_rewards_new_and_veteran_stock_without_replacing_hunting) {
    CHECK_EQ(absorbXpPerPetal(Rarity::Common),1.0);
    CHECK_EQ(absorbXpPerPetal(Rarity::Super),140000.0);
    CHECK_EQ(absorbXpPerPetal(Rarity::Unique),1200000.0);
    CHECK_EQ(absorbXpPerPetal(Rarity::Apex),0.0);
    // Veteran stock remains much more valuable than low-tier duplicates.
    for(int tier=1;tier<=8;++tier)
        CHECK(absorbXpPerPetal(clampRarity(tier))>=4*absorbXpPerPetal(clampRarity(tier-1)));
    // Even with the highest existing talent, one high-tier petal pays less
    // than a same-tier standard kill through Super, so drops supplement hunting.
    SkillSet max;max.set(SkillId::Absorbing,9);
    const double killXp[]={32000,150000,1200000};
    for(int tier=5;tier<=7;++tier)
        CHECK(absorbXpTotal(absorbUnits(clampRarity(tier)),max)<killXp[tier-5]);
    CHECK_EQ(absorbXpTotal(absorbUnits(Rarity::Unique), max), 9600000.0);
    SkillSet levelEight; levelEight.set(SkillId::Absorbing, 7);
    CHECK_EQ(absorbXpTotal(absorbUnits(Rarity::Unique), levelEight), 6048000.0);
    // Buying and burning cannot turn one star into anything close to the XP
    // earned alongside that star (even a Mythic Rock grants 3,100 XP).
    std::string error;CHECK(loadContent(dataDir(),error));
    for(std::uint16_t i=0;i<content().petalCount();++i)if(shopSellsPetal(i))
        for(int tier=0;tier<=7;++tier) {
            const auto rarity=clampRarity(tier);
            CHECK(absorbXpTotal(absorbUnits(rarity),max)/shopOfferPrice(i,rarity,30)<1000);
        }
}

TEST(absorb_request_rounds_talent_once_and_single_common_never_pays_zero) {
    const SkillSet none;
    CHECK_EQ(absorbXpTotal(absorbUnits(Rarity::Common), none), 1.0);
    CHECK_EQ(absorbXpTotal(49.0 * absorbUnits(Rarity::Common), none), 49.0);
    CHECK_EQ(absorbXpTotal(7.0 * absorbUnits(Rarity::Uncommon), none), 28.0);
    CHECK_EQ(absorbXpTotal(3.0 * absorbUnits(Rarity::Epic) + absorbUnits(Rarity::Rare), none),
             256.0);

    // The talent multiplies before the floor, and a total that is whole on
    // paper stays whole: 50 rares at 2.52x is 2016, not 2015.
    SkillSet legendary;
    legendary.set(SkillId::Absorbing, rarityIndex(Rarity::Legendary));
    CHECK_EQ(absorbXpTotal(50.0 * absorbUnits(Rarity::Rare), legendary), 2016.0);
    SkillSet apex;
    apex.set(SkillId::Absorbing, rarityIndex(Rarity::Apex));
    CHECK_EQ(absorbXpTotal(absorbUnits(Rarity::Rare), apex), 128.0);
}

TEST(the_basic_hyper_and_universals_cannot_be_absorbed) {
    PetalConfig basic;
    basic.id = "basic";
    PetalConfig rose;
    rose.id = "rose";
    CHECK(!absorbable(basic, Rarity::Common));
    CHECK(!absorbable(basic, Rarity::Mythic));
    CHECK(absorbable(rose, Rarity::Common));
    CHECK(absorbable(rose, Rarity::Unique));
    CHECK(!absorbable(rose, Rarity::Apex));
    CHECK(!absorbable(rose, Rarity::Universal));
}

TEST(legacy_recycle_request_cannot_turn_petals_into_stars) {
    testsupport::HarnessFiles files("legacy-recycle");
    ServerConfig config;
    config.port = 0;
    config.botCount = 0;
    config.dataDir = dataDir();
    config.databasePath = files.dbPath;
    GameServer server;
    std::string error;
    CHECK(server.start(config, error));
    if (!error.empty()) return;

    net::Connection connection(-1, 86, "127.0.0.1");
    server.onConnect(connection);
    const auto send = [&](const ByteWriter& message) {
        ByteReader reader(message.data(), message.size());
        server.onMessage(connection, reader);
        CHECK(reader.ok());
    };
    ByteWriter hello;
    hello.u8(static_cast<std::uint8_t>(net::ClientMessage::Hello));
    hello.u16(net::kProtocolVersion);
    hello.u32(content().contentHash());
    send(hello);
    ByteWriter guest;
    guest.u8(static_cast<std::uint8_t>(net::ClientMessage::RegisterGuest));
    send(guest);
    ByteWriter join;
    join.u8(static_cast<std::uint8_t>(net::ClientMessage::JoinGame));
    join.u16(1280);
    join.u16(720);
    join.str("");
    join.str("Recycle QA");
    join.boolean(false);
    send(join);

    const Entity player = onlyPlayer(server.world());
    CHECK(player != NULL_ENTITY);
    if (player == NULL_ENTITY) return;
    const auto userId = server.world().get<PlayerAccount>(player).userId;
    auto& record = testsupport::GameServerPeer::authorityDb(server).progress(userId);
    const auto rose = content().petalIndex("rose");
    record.setItemCount(Rarity::Super, "petal_rose", 10);
    const auto stars = record.stars;
    const auto xp = record.totalXp;

    ByteWriter recycle;
    recycle.u8(static_cast<std::uint8_t>(net::ClientMessage::Absorb));
    recycle.u8(1);
    recycle.u16(1);
    recycle.u16(rose);
    recycle.u8(static_cast<std::uint8_t>(Rarity::Super));
    recycle.u32(10);
    recycle.str("");
    send(recycle);
    CHECK_EQ(record.itemCount(Rarity::Super, "petal_rose"), 10);
    CHECK_EQ(record.stars, stars);
    CHECK_EQ(record.totalXp, xp);
}

TEST(absorbing_on_the_title_screen_pays_the_account) {
    Harness h("absorb-title", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_rose", Rarity::Rare, 10);
        seedStack(path, "eater", "petal_light", Rarity::Epic, 3);
        seedStack(path, "eater", "petal_light", Rarity::Common, 100);
    });
    if (!h.ready) { CHECK(false); return; }
    const std::uint16_t rose = content().petalIndex("rose");
    const std::uint16_t light = content().petalIndex("light");
    if (rose == kInvalidIndex || light == kInvalidIndex) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "eater", "password7"));
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 10u &&
               p.stackCount(light, Rarity::Common) == 100u;
    }));
    const double before = client.profile().totalXp;

    // Every stack in one request, priced once: 10 x 16 + 2 x 80 + 60.
    AbsorbOutcome outcome;
    for (const char* password : {"", "wrong-editor-password"}) {
        CHECK(absorb(h, client, {{rose, Rarity::Rare, 1}}, outcome, password));
        CHECK(!outcome.success);
        CHECK_EQ(outcome.absorbed, 0u);
        CHECK_EQ(outcome.reward, 0.0);
        CHECK_EQ(client.profile().stackCount(rose, Rarity::Rare), 10u);
        CHECK_EQ(client.profile().totalXp, before);
    }
    CHECK(absorb(h, client, {{light,Rarity::Common,1}},outcome));
    CHECK(outcome.success);CHECK_EQ(outcome.reward,1.0);
    CHECK(awaitProfile(h,client,[&](const Profile& p){return p.totalXp==before+1.0;}));
    CHECK(absorb(h, client,
                 {{rose, Rarity::Rare, 10}, {light, Rarity::Epic, 2}, {light, Rarity::Common, 60}},
                 outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.reward, 380.0);
    CHECK_EQ(outcome.absorbed, 72u);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 0u && p.stackCount(light, Rarity::Epic) == 1u &&
               p.stackCount(light, Rarity::Common) == 39u && p.totalXp == before + 381.0;
    }));
}

TEST(an_absorb_short_of_one_stack_takes_nothing) {
    Harness h("absorb-short", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_rose", Rarity::Rare, 10);
        seedStack(path, "eater", "petal_light", Rarity::Epic, 3);
        seedStack(path, "eater", "petal_basic", Rarity::Rare, 5);
        seedStack(path, "eater", "petal_rose", Rarity::Universal, 1);
    });
    if (!h.ready) { CHECK(false); return; }
    const std::uint16_t rose = content().petalIndex("rose");
    const std::uint16_t light = content().petalIndex("light");
    const std::uint16_t basic = content().petalIndex("basic");
    if (rose == kInvalidIndex || light == kInvalidIndex || basic == kInvalidIndex) {
        CHECK(false);
        return;
    }

    NetClient client;
    CHECK(loginAs(h, client, "eater", "password7"));
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 10u;
    }));
    const double before = client.profile().totalXp;

    // One stack the bag cannot cover refuses the lot.
    AbsorbOutcome outcome;
    CHECK(absorb(h, client, {{rose, Rarity::Rare, 10}, {light, Rarity::Epic, 4}}, outcome));
    CHECK(!outcome.success);
    CHECK_EQ(outcome.reward, 0.0);
    CHECK(!outcome.reason.empty());
    // Naming a stack twice asks for the sum, and the sum is checked.
    CHECK(absorb(h, client, {{rose, Rarity::Rare, 6}, {rose, Rarity::Rare, 6}}, outcome));
    CHECK(!outcome.success);
    // A basic, at any tier, and a universal are never absorbed.
    CHECK(absorb(h, client, {{rose, Rarity::Rare, 1}, {basic, Rarity::Rare, 5}}, outcome));
    CHECK(!outcome.success);
    CHECK(absorb(h, client, {{rose, Rarity::Universal, 1}}, outcome));
    CHECK(!outcome.success);

    h.step(10, {&client});
    const Profile& p = client.profile();
    CHECK_EQ(p.stackCount(rose, Rarity::Rare), 10u);
    CHECK_EQ(p.stackCount(light, Rarity::Epic), 3u);
    CHECK_EQ(p.stackCount(basic, Rarity::Rare), 5u);
    CHECK_EQ(p.stackCount(rose, Rarity::Universal), 1u);
    CHECK_EQ(p.totalXp, before);
}

TEST(absorb_requires_a_chosen_password_for_permanent_high_tiers) {
    Harness h("absorb-permanent-password");
    CHECK(h.ready);
    if (!h.ready) return;
    auto& db = testsupport::GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);

    NetClient client;
    CHECK(connectClient(h, client));
    client.requestGuest();
    CHECK(h.stepUntil({&client}, [&] {
        return client.status() == NetClient::Status::LoggedIn && !client.profile().username.empty();
    }));
    CHECK(!client.profile().hasPassword);
    const Account* account = std::as_const(db).findUser(client.profile().username);
    CHECK(account && !account->passwordChosen);
    if (!account) return;
    const std::string accountId = account->id;
    auto& record = db.progress(accountId);
    const auto rose = content().petalIndex("rose");
    const auto light = content().petalIndex("light");
    record.setItemCount(Rarity::PermanentHyper, "petal_rose", 3);
    record.setItemCount(Rarity::Ascendant, "petal_light", 3);
    record.setItemCount(Rarity::Common, "petal_rose", 4);
    const double before = record.totalXp;

    AbsorbOutcome outcome;
    const std::vector<NetClient::AbsorbStack> mixed{
        {rose, Rarity::Common, 2}, {rose, Rarity::PermanentHyper, 1}, {light, Rarity::Ascendant, 1}};
    const auto unchanged = [&] {
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::Common, "petal_rose"), 4);
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::PermanentHyper, "petal_rose"), 3);
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::Ascendant, "petal_light"), 3);
        CHECK_EQ(db.progress(accountId).totalXp, before);
    };
    for (const auto& stacks : {mixed,
         std::vector<NetClient::AbsorbStack>{{rose, Rarity::PermanentHyper, 1}},
         std::vector<NetClient::AbsorbStack>{{light, Rarity::Ascendant, 1}}}) {
        CHECK(absorb(h, client, stacks, outcome, ""));
        CHECK(!outcome.success);
        CHECK_EQ(outcome.absorbed, 0u);
        CHECK_EQ(outcome.reward, 0.0);
        unchanged();
    }

    CHECK(absorb(h, client, {{rose, Rarity::Common, 1}}, outcome, ""));
    CHECK(outcome.success);
    CHECK_EQ(outcome.reward, 1.0);
    CHECK_EQ(db.progress(accountId).itemCount(Rarity::Common, "petal_rose"), 3);

    client.requestChangePassword("", "chosen-qa-password");
    CHECK(h.stepUntil({&client}, [&] { return client.passwordOutcome().pending; }));
    CHECK(client.passwordOutcome().ok);
    CHECK(awaitProfile(h, client, [](const Profile& p) { return p.hasPassword; }));
    for (const char* password : {"", "wrong-qa-password"}) {
        CHECK(absorb(h, client, mixed, outcome, password));
        CHECK(!outcome.success);
        CHECK_EQ(outcome.absorbed, 0u);
        CHECK_EQ(outcome.reward, 0.0);
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::Common, "petal_rose"), 3);
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::PermanentHyper, "petal_rose"), 3);
        CHECK_EQ(db.progress(accountId).itemCount(Rarity::Ascendant, "petal_light"), 3);
        CHECK_EQ(db.progress(accountId).totalXp, before + 1.0);
    }
    CHECK(absorb(h, client, mixed, outcome, "chosen-qa-password"));
    CHECK(outcome.success);
    CHECK_EQ(outcome.absorbed, 4u);
    CHECK_EQ(outcome.reward, 856400002.0);
    CHECK_EQ(db.progress(accountId).itemCount(Rarity::Common, "petal_rose"), 1);
    CHECK_EQ(db.progress(accountId).itemCount(Rarity::PermanentHyper, "petal_rose"), 2);
    CHECK_EQ(db.progress(accountId).itemCount(Rarity::Ascendant, "petal_light"), 2);
    CHECK_EQ(db.progress(accountId).totalXp, before + 856400003.0);
}

TEST(the_absorption_talent_multiplies_what_absorbing_pays) {
    Harness h("absorb-talent", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_rose", Rarity::Rare, 50);
        seedAbsorbing(path, "eater", Rarity::Legendary);
    });
    if (!h.ready) { CHECK(false); return; }
    const std::uint16_t rose = content().petalIndex("rose");
    if (rose == kInvalidIndex) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "eater", "password7"));
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 50u;
    }));
    AbsorbOutcome outcome;
    CHECK(absorb(h, client, {{rose, Rarity::Rare, 50}}, outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.reward, 2016.0);
}

TEST(absorbing_in_the_world_levels_the_flower_up_on_the_spot) {
    Harness h(
        "absorb-live",
        [](const std::string& path) {
            seedUser(path, "eater", "password7");
            seedStack(path, "eater", "petal_rose", Rarity::Legendary, 2);
        },
        dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }
    const std::uint16_t rose = content().petalIndex("rose");
    if (rose == kInvalidIndex) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "eater", "password7"));
    client.joinGame(1920, 1080, {}, "Eater");
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; },
                      200));
    World& world = h.server.world();
    const Entity body = onlyPlayer(world);
    CHECK(body != NULL_ENTITY);
    if (body == NULL_ENTITY) return;
    const double before = world.get<PlayerProgress>(body).totalXp;
    const int levelBefore = world.get<PlayerProgress>(body).level;

    // Two legendaries grant several levels to a fresh flower immediately.
    const double plannedXp = absorbXpTotal(2.0 * absorbUnits(Rarity::Legendary), client.profile().skills);
    const int projectedLevel = levelFromTotalXp(before + plannedXp).level;
    constexpr double earnedXp = 1000.0;
    CHECK_EQ(plannedXp, earnedXp);
    CHECK(projectedLevel > levelBefore + 1);
    AbsorbOutcome outcome;
    CHECK(absorb(h, client, {{rose, Rarity::Legendary, 2}}, outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.reward, earnedXp);
    const PlayerProgress& progress = world.get<PlayerProgress>(body);
    CHECK_EQ(progress.totalXp, before + earnedXp);
    CHECK(progress.level > levelBefore);
    CHECK_EQ(progress.level, projectedLevel);
    std::printf("Absorb experience %.0f, level %d -> %d, projected %d\n",
                outcome.reward, levelBefore, progress.level, projectedLevel);
    // The level-up landed with the XP: the new level's health, full.
    const Health& health = world.get<Health>(body);
    CHECK(health.max > maxHealthForLevel(levelBefore));
    CHECK_EQ(health.current, health.max);
    // And the record was brought level with the body straight away, so the
    // Profile that followed already counts it.
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.totalXp == before + earnedXp && p.level == projectedLevel &&
               p.stackCount(rose, Rarity::Legendary) == 0u;
    }));
}

TEST(absorb_lower_then_super_keeps_both_xp_credits_in_world) {
    Harness h("absorb-two-rounds", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_rose", Rarity::Rare, 12);
        seedStack(path, "eater", "petal_light", Rarity::Super, 7);
        seedStack(path, "eater", "petal_rose", Rarity::Super, 3);
    }, dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }
    NetClient client;
    CHECK(loginAs(h, client, "eater", "password7"));
    client.joinGame(1920, 1080, {}, "Eater");
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; }, 200));
    auto& world = h.server.world();
    const auto body = onlyPlayer(world);
    if (body == NULL_ENTITY) { CHECK(false); return; }
    const auto rose = content().petalIndex("rose"), light = content().petalIndex("light");
    const double start = world.get<PlayerProgress>(body).totalXp;
    AbsorbOutcome low, high;
    CHECK(absorb(h, client, {{rose, Rarity::Rare, 11}}, low));
    CHECK(low.success && low.reward > 0);
    CHECK(awaitProfile(h, client, [&](const Profile& p) { return p.totalXp == start + low.reward; }));
    CHECK(absorb(h, client, {{light, Rarity::Super, 6}, {rose, Rarity::Super, 2}}, high));
    CHECK(high.success && high.reward > 0);
    CHECK_EQ(high.absorbed, 8u);
    const double total = start + low.reward + high.reward;
    CHECK_EQ(world.get<PlayerProgress>(body).totalXp, total);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 1 && p.stackCount(light, Rarity::Super) == 1 &&
               p.stackCount(rose, Rarity::Super) == 1 && p.totalXp == total;
    }));
    std::printf("Two rounds XP %.0f + %.0f\n", low.reward, high.reward);
}

TEST(bulk_absorb_preserves_singletons_and_loadouts_on_the_server) {
    Harness h("bulk-absorb", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_rose", Rarity::Rare, 12);
        seedStack(path, "eater", "petal_light", Rarity::Uncommon, 7);
        seedStack(path, "eater", "petal_light", Rarity::Common, 9);
        seedStack(path, "eater", "petal_rose", Rarity::Common, 1);
        seedStack(path, "eater", "petal_basic", Rarity::Common, 50);
        seedStack(path, "eater", "petal_rose", Rarity::Unique, 3);
        seedAbsorbing(path, "eater", Rarity::Super);
    });
    if (!h.ready) { CHECK(false); return; }
    NetClient client;
    const auto rose = content().petalIndex("rose");
    const auto light = content().petalIndex("light");
    CHECK(loginAs(h, client, "eater", "password7"));
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 12u &&
               p.skills.florrLevel(SkillId::Absorbing) == 8;
    }));

    Profile preview = client.profile();
    preview.loadout.push_back({light, Rarity::Common});
    preview.presets[0].push_back({light, Rarity::Uncommon});
    const auto plan = ui::bulkAbsorbCounts(preview, content());
    const auto at = plan.find(ui::absorbStackKey(rose, Rarity::Rare));
    CHECK_EQ(plan.size(), 1u);
    CHECK(at != plan.end());
    if (at == plan.end()) return;
    CHECK_EQ(at->second, 11u);

    std::unordered_set<std::uint16_t> whitelist;
    CHECK(ui::bulkAbsorbCounts(preview, content(), Rarity::Unique, &whitelist).empty());
    whitelist.insert(light);
    CHECK(ui::bulkAbsorbCounts(preview, content(), Rarity::Unique, &whitelist).empty());
    whitelist.insert(rose);
    std::unordered_set<std::uint16_t> excluded{rose};
    CHECK(ui::bulkAbsorbCounts(preview, content(), Rarity::Unique, &whitelist,
                               Rarity::Common, &excluded).empty());
    excluded.clear();
    CHECK_EQ(ui::bulkAbsorbCounts(preview, content(), Rarity::Unique, &whitelist,
                                  Rarity::Common, &excluded).size(), 2u);
    const auto filtered = ui::bulkAbsorbCounts(preview, content(), Rarity::Unique, &whitelist);
    CHECK_EQ(filtered.size(), 2u);
    CHECK_EQ(filtered.at(ui::absorbStackKey(rose, Rarity::Rare)), 11u);
    CHECK_EQ(filtered.at(ui::absorbStackKey(rose, Rarity::Unique)), 2u);
    CHECK_EQ(filtered.count(ui::absorbStackKey(rose, Rarity::Common)), 0u);

    AbsorbOutcome outcome;
    CHECK(absorb(h, client, {{rose, Rarity::Rare, at->second}}, outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.absorbed, 11u);
    CHECK_EQ(outcome.reward, 887.0);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Rare) == 1u &&
               p.stackCount(light, Rarity::Common) == 9u &&
               p.stackCount(light, Rarity::Uncommon) == 7u &&
               p.stackCount(rose, Rarity::Unique) == 3u;
    }));

    CHECK(absorb(h, client, {{rose, Rarity::Unique, 1}}, outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.reward, 6048000.0);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Unique) == 2u && p.totalXp == 6048887.0;
    }));
}

TEST(absorb_full_catalog_batch_does_not_truncate_or_partially_debit) {
    Harness h("large-absorb", [](const std::string& path) {
        seedUser(path, "eater", "password7");
        seedStack(path, "eater", "petal_light", Rarity::Common, 8192);
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    const auto light = content().petalIndex("light");
    CHECK(loginAs(h, client, "eater", "password7"));
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(light, Rarity::Common) == 8192u;
    }));
    std::vector<NetClient::AbsorbStack> rows(8192, {light, Rarity::Common, 1});
    AbsorbOutcome outcome;
    rows.back().count = 2;
    CHECK(absorb(h, client, rows, outcome));
    CHECK(!outcome.success);
    rows.back().count = 1;
    CHECK(absorb(h, client, rows, outcome));
    CHECK(outcome.success);
    CHECK_EQ(outcome.absorbed, 8192u);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(light, Rarity::Common) == 0u;
    }));
}
