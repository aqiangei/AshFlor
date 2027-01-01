#include "client/ui/menus.h"
#include <cmath>
#include <SDL.h>

#include "test.h"
#include "server_harness.h"
#include "fixture_content.h"
#include "shared/game/hyper_petal_techniques.h"
#include "shared/game/unique_petal_techniques.h"
#include "client/render/world_renderer.h"
#include "client/ui/craft_bulk_confirmation.h"
#include "client/ui/text.h"

using namespace flix;
using namespace flix::testsupport;

namespace {

std::uint32_t confirmedCraftBytes(NetClient& net) {
    std::uint32_t received = 0, sent = 0;
    std::vector<NetClient::WireEvent> messages;
    net.takeWireStats(received, sent, messages, 512);
    for (const auto& message : messages) {
        if (!message.incoming && std::string(message.name) == "bulkCraftMythicUltra") return message.bytes;
    }
    return 0;
}

} // namespace

TEST(mythic_ultra_confirm_panel_handles_cancel_refresh_and_stale_requests_over_loopback) {
    Harness h("4108-ui", [](const std::string& path) {
        seedUser(path, "craftui", "Fixture42!");
        seedStack(path, "craftui", "petal_basic", Rarity::Common, 100);
        seedStack(path, "craftui", "petal_rose", Rarity::Mythic, 20000);
        seedStack(path, "craftui", "petal_rose", Rarity::Legendary, 50000);
        seedStack(path, "craftui", "petal_rose", Rarity::Ultra, 6000);
        seedStack(path, "craftui", "petal_rock", Rarity::Mythic, 12000);
        seedStack(path, "craftui", "petal_rock", Rarity::Ultra, 4);
        seedStack(path, "craftui", "petal_leaf", Rarity::Mythic, 20);
        seedStack(path, "craftui", "petal_leaf", Rarity::Ultra, 30);
    }, dataDir(), 0);
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    const bool loggedIn = loginAs(h, client, "craftui", "Fixture42!");
    CHECK(loggedIn);
    if (!loggedIn) return;
    const auto rose = content().petalIndex("rose");
    const auto rock = content().petalIndex("rock");
    const auto leaf = content().petalIndex("leaf");
    const auto basic = content().petalIndex("basic");
    CHECK(awaitProfile(h, client, [&](const Profile& p) { return p.stackCount(rose, Rarity::Mythic) == 20000; }));

    Window window;
    std::string error;
    const bool opened = window.open(1000, 760, "Bulk Craft confirmation", error, false);
    CHECK(opened);
    if (!opened) return;
    CHECK(ui::Fonts::init(dataDir(), error));
    ui::setLanguage(ui::Language::En);
    SpriteCache sprites;
    WorldRenderer renderer;
    DragState drag;
    ClientSettings settings;
    settings.craftBlacklist = {"leaf"};
    CraftingPanel panel;
    const Rect bounds{28, 20, CraftingPanel::size(client.profile()).x, 560};
    double seconds = 1.0;
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag,
                    seconds, 0.016, bounds};
    const auto layout = drawSlotCard(ctx.canvas, bounds, ui::kCraftingSkin, "Craft", "Craft", {});
    const auto entry = ui::mythicUltraCraftEntry(bounds, layout.listView);
    const auto initial = ui::mythicUltraCraftMaterials(client.profile(), settings.craftBlacklist);
    const auto buttons = ui::drawMythicUltraConfirmation(ctx, layout, initial, false);
    CHECK_EQ(initial.size(), 3u);
    const auto startLabels = ui::mythicUltraCraftLabels(initial);
    CHECK(startLabels[0] == "Mythic materials  ×32000");
    CHECK(startLabels[1] == "Ultra materials  ×6000");
    ui::setLanguage(ui::Language::Zh);
    const auto zh = ui::mythicUltraCraftLabels(initial);
    CHECK(zh[0] == "神话材料  ×32000");
    CHECK(zh[1] == "究极材料  ×6000");
    ui::setLanguage(ui::Language::En);

    const auto click = [&](Rect rect) {
        const double scale = window.uiScaleMultiplier();
        const int x = static_cast<int>(std::lround((rect.x + rect.w * 0.5) * scale));
        const int y = static_cast<int>(std::lround((rect.y + rect.h * 0.5) * scale));
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION;
        move.motion.x = x;
        move.motion.y = y;
        CHECK_EQ(SDL_PushEvent(&move), 1);

        SDL_Event button{};
        button.button.button = SDL_BUTTON_LEFT;
        for (const auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            button.type = type;
            CHECK_EQ(SDL_PushEvent(&button), 1);
            CHECK(window.pump());
            ctx.timeSeconds += 0.016;
            CHECK(panel.render(ctx));
        }
    };

    // Opening and canceling never submit a packet or change stock.
    panel.update(client, seconds);
    confirmedCraftBytes(client);
    click(entry);
    CHECK_EQ(confirmedCraftBytes(client), 33u); // non-mutating ticket preparation
    h.step(4, {&client});
    click(buttons.cancel);
    CHECK_EQ(confirmedCraftBytes(client), 0u);
    CHECK_EQ(client.profile().stackCount(rose, Rarity::Mythic), 20000u);

    // A normal craft's update lands after preview opens and before Confirm.
    click(entry);
    h.step(4, {&client});
    confirmedCraftBytes(client);
    for (int i = 0; i < 4; ++i) {
        const auto before = client.profile().stackCount(rose, Rarity::Mythic);
        client.requestCraft(rose, Rarity::Mythic, 5);
        CHECK(awaitProfile(h, client, [&](const Profile& p) {
            return p.stackCount(rose, Rarity::Mythic) < before;
        }));
        CHECK(panel.render(ctx));
        CHECK_EQ(confirmedCraftBytes(client), 0u); // idle renders never requote
    }
    const auto afterLocalChange = client.profile().stackCount(rose, Rarity::Mythic);
    const auto fresh = ui::mythicUltraCraftMaterials(client.profile(), settings.craftBlacklist);
    CHECK(ui::mythicUltraCraftLabels(fresh)[0] ==
          "Mythic materials  ×" + std::to_string(afterLocalChange + 12000));
    click(buttons.confirm);
    CHECK_EQ(confirmedCraftBytes(client), 33u); // refreshed ticket only
    h.step(4, {&client});

    // The next Confirm sends the displayed list. Before the server reads it,
    // an earlier normal craft invalidates a stack without the UI knowing.
    client.requestCraft(rose, Rarity::Mythic, 5);
    click(buttons.confirm);
    CHECK_EQ(confirmedCraftBytes(client), 14u); // frame + opcode + action + ticket
    CHECK(h.stepUntil({&client}, [&] {
        const auto& lines = client.chat();
        return std::any_of(lines.begin(), lines.end(), [](const auto& line) {
            return line.text.find("重新确认") != std::string::npos;
        });
    }));
    const auto afterRace = client.profile().stackCount(rose, Rarity::Mythic);
    CHECK(afterRace < afterLocalChange && afterRace >= afterLocalChange - 5);
    CHECK_EQ(client.profile().stackCount(rock, Rarity::Mythic), 12000u);

    click(entry);
    h.step(4, {&client});
    CHECK_EQ(confirmedCraftBytes(client), 33u);
    const auto approved = client.profile().stackCount(rose, Rarity::Mythic);
    client.requestCraft(rose, Rarity::Legendary, 50000);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Mythic) > approved;
    }));
    const auto gained = client.profile().stackCount(rose, Rarity::Mythic) - approved;
    const auto superBefore = client.profile().stackCount(rose, Rarity::Super) +
                             client.profile().stackCount(rock, Rarity::Super);
    CHECK(panel.render(ctx));
    CHECK_EQ(confirmedCraftBytes(client), 0u);
    click(buttons.confirm);
    CHECK_EQ(confirmedCraftBytes(client), 14u);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Mythic) < gained + 5 && p.stackCount(rock, Rarity::Mythic) < 5;
    }));
    const auto superProduced = client.profile().stackCount(rose, Rarity::Super) +
                               client.profile().stackCount(rock, Rarity::Super) - superBefore;
    CHECK(h.stepUntil({&client}, [&] {
        const auto expected = "，超级 ×" + std::to_string(superProduced) + "。";
        const auto& lines = client.chat();
        return std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
            return line.text.find("神话、究极批量合成完成：究极 ×") != std::string::npos &&
                   line.text.find(expected) != std::string::npos;
        });
    }));
    CHECK(client.profile().stackCount(rose, Rarity::Mythic) >= gained);
    CHECK_EQ(client.profile().stackCount(basic, Rarity::Common), 100u);
    CHECK_EQ(client.profile().stackCount(leaf, Rarity::Mythic), 20u);
    CHECK_EQ(client.profile().stackCount(leaf, Rarity::Ultra), 30u);
    CHECK(client.profile().stackCount(rock, Rarity::Ultra) > 4u);
    CHECK_EQ(client.profile().stackCount(rock, Rarity::Super), 0u);
    std::printf("SDL preview showed %s / %s; cancel sent zero, stale commit sent 14 bytes and refreshed, "
                "new confirmation applied exactly three bag stacks\n", startLabels[0].c_str(), startLabels[1].c_str());
}

TEST(craftable_filter_skips_understocked_rows_and_crafts_an_eligible_batch) {
    Harness server("craft-filter-ui", [](const std::string& path) {
        seedUser(path, "craftfilter", "Fixture42!");
        seedStack(path, "craftfilter", "petal_basic", Rarity::Common, 4);
        seedStack(path, "craftfilter", "petal_fragment", Rarity::PermanentHyper, 5);
    }, dataDir(), 0);
    CHECK(server.ready);
    if (!server.ready) return;
    NetClient client;
    const bool loggedIn = loginAs(server, client, "craftfilter", "Fixture42!");
    CHECK(loggedIn);
    if (!loggedIn) return;
    const auto fragment = content().petalIndex("fragment");
    CHECK_EQ(client.profile().stackCount(fragment, Rarity::PermanentHyper), 5u);

    Window window;
    std::string error;
    const bool opened = window.open(1000, 760, "Craft filter", error, false);
    CHECK(opened);
    if (!opened) return;
    CHECK(ui::Fonts::init(dataDir(), error));
    ui::setLanguage(ui::Language::En);
    SpriteCache sprites;
    WorldRenderer renderer;
    DragState drag;
    ClientSettings settings;
    CraftingPanel panel;
    const Rect bounds{28, 20, CraftingPanel::size(client.profile()).x, 680};
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag, 1.0, .016, bounds};
    const auto layout = drawSlotCard(ctx.canvas, bounds, ui::kCraftingSkin, "Crafting", "Craft", {});
    const auto render = [&] {
        CHECK(window.pump());
        ctx.timeSeconds += .016;
        CHECK(panel.render(ctx));
    };
    const auto click = [&](double x, double y) {
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION;
        const double scale = window.uiScaleMultiplier();
        move.motion.x = static_cast<int>(std::lround(x * scale));
        move.motion.y = static_cast<int>(std::lround(y * scale));
        CHECK(SDL_PushEvent(&move) == 1);
        SDL_Event button{};
        button.button.button = SDL_BUTTON_LEFT;
        button.button.x = move.motion.x;
        button.button.y = move.motion.y;
        for (const auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            button.type = type;
            CHECK(SDL_PushEvent(&button) == 1);
            render();
        }
    };
    const double gridY = layout.listView.y + 82 + 34 + 40;
    const double filterX = bounds.right() - 12 - 66;
    const double filterY = layout.listView.y + 82 + 14;
    const int column = rarityIndex(Rarity::Unique) + 1;
    const double gridWidth = (column + 2) * 70.0 + 16; // Apex follows the permanent-hyper cell.
    const double fragmentX = bounds.x + (bounds.w - gridWidth) * .5 + 35 + 70 * column;
    const double craftWidth = ui::measure("Craft", 16) + 26;
    const double actionWidth = craftWidth + ui::measure("Craft All", 16) + 26 +
                               ui::measure("Clear selection", 16) + 26 + 2 * 8;
    const double craftX = layout.button.x + layout.button.w * .5 - actionWidth * .5 + craftWidth * .5;
    const double craftY = layout.button.y + layout.button.h * .5;
    render();
    click(fragmentX, gridY);
    click(craftX, craftY);
    server.step(10, {&client});
    CHECK(!client.craftOutcome().pending);
    CHECK_EQ(client.profile().stackCount(fragment, Rarity::PermanentHyper), 5u);

    click(filterX, filterY);
    // The only eligible stack occupies the first cell in the filtered grid.
    const double firstCellX = bounds.x + (bounds.w - gridWidth) * .5 + 35;
    click(firstCellX, gridY);
    click(craftX, craftY);
    CHECK(server.stepUntil({&client}, [&]{ return client.craftOutcome().pending; }, 250));
    CHECK(client.profile().stackCount(fragment, Rarity::PermanentHyper) < 5u);
}

TEST(apex_bulk_craft_confirmation_only_spends_eligible_permanent_hyper_inventory) {
    constexpr std::uint32_t batchSize = 5;
    Harness h("apex-bulk-ui", [](const std::string& path) {
        seedUser(path, "apexbulk", "Fixture42!");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        const auto* account = db.findUser("apexbulk");
        if (!account) return;
        auto& bag = db.progress(account->id);
        bag.loadout.resize(kLoadoutSlots);
        bag.loadout[0] = StoredItem{"petal", Rarity::PermanentHyper, "rose"};
        bag.addItem(Rarity::Common, "petal_rose", 20);
        bag.addItem(Rarity::Unique, "petal_rose", 100);
        bag.addItem(Rarity::PermanentHyper, "petal_rose", 5000);
        bag.addItem(Rarity::PermanentHyper, "petal_leaf", 200);
        bag.addItem(Rarity::PermanentHyper, "petal_mjolnir", 200);
        bag.addItem(Rarity::PermanentHyper, "petal_rock", 21);
        bag.addItem(Rarity::Ascendant, "petal_rock", kMaxStackCount - 1);
        bag.addItem(Rarity::PermanentHyper, "petal_basic", 50);
        bag.addItem(Rarity::Ascendant, "petal_basic", kMaxStackCount);
        db.markDirty();
        db.save();
    }, dataDir(), 0);
    CHECK(h.ready);
    if (!h.ready) return;

    NetClient client;
    const bool loggedIn = loginAs(h, client, "apexbulk", "Fixture42!");
    CHECK(loggedIn);
    if (!loggedIn) return;
    const auto rose = content().petalIndex("rose");
    const auto leaf = content().petalIndex("leaf");
    const auto hammer = content().petalIndex("mjolnir");
    const auto rock = content().petalIndex("rock");
    const auto basic = content().petalIndex("basic");
    CHECK(awaitProfile(h, client, [&](const Profile& profile) {
        return profile.stackCount(rose, Rarity::PermanentHyper) == 5000;
    }));

    Window window;
    std::string error;
    const bool opened = window.open(1000, 760, "Bulk Apex craft", error, false);
    CHECK(opened);
    if (!opened) return;
    CHECK(ui::Fonts::init(dataDir(), error));
    ui::setLanguage(ui::Language::En);
    SpriteCache sprites;
    WorldRenderer renderer;
    DragState drag;
    ClientSettings settings;
    settings.craftBlacklist = {"leaf"};
    CraftingPanel panel;
    const Rect bounds{28, 20, CraftingPanel::size(client.profile()).x, 560};
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag,
                    1.0, 0.016, bounds};
    const auto layout = drawSlotCard(ctx.canvas, bounds, ui::kCraftingSkin, "Craft", "Craft", {});
    const auto click = [&](double x, double y) {
        const double scale = window.uiScaleMultiplier();
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION;
        move.motion.x = static_cast<int>(std::lround(x * scale));
        move.motion.y = static_cast<int>(std::lround(y * scale));
        CHECK_EQ(SDL_PushEvent(&move), 1);
        SDL_Event button{};
        button.button.button = SDL_BUTTON_LEFT;
        for (const auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            button.type = type;
            CHECK_EQ(SDL_PushEvent(&button), 1);
            CHECK(window.pump());
            ctx.timeSeconds += 0.016;
            CHECK(panel.render(ctx));
        }
    };

    const double buttonY = layout.listView.y + 19;
    click(bounds.x + 28, buttonY); // Rare to Uncommon.
    click(bounds.x + 28, buttonY); // Uncommon wraps to Apex.
    click(bounds.right() - 55, buttonY); // Arm only.
    h.step(4, {&client});
    CHECK_EQ(client.profile().stackCount(rose, Rarity::PermanentHyper), 5000u);
    click(bounds.right() - 55, buttonY); // Confirm the actual request.
    CHECK(awaitProfile(h, client, [&](const Profile& profile) {
        return profile.stackCount(rose, Rarity::PermanentHyper) < batchSize;
    }));
    const auto& profile = client.profile();
    CHECK(profile.stackCount(rose, Rarity::Ascendant) > 0);
    // One public announcement per successful pool, including the actual totals.
    const auto announcements = [&](const std::string& petal, unsigned made, unsigned spent) {
        const auto details = "(crafted x" + std::to_string(made) + ", consumed x" +
                             std::to_string(spent) + ")";
        unsigned count = 0;
        for (const auto& line : client.chat()) {
            if (line.channel != net::ChatChannel::System ||
                line.text.find("data-petal='" + petal + "'") == std::string::npos) continue;
            CHECK(line.text.find(details) != std::string::npos);
            ++count;
        }
        return count;
    };
    CHECK_EQ(announcements("rose", profile.stackCount(rose, Rarity::Ascendant),
                           5000 - profile.stackCount(rose, Rarity::PermanentHyper)), 1u);
    const unsigned rocksMade = profile.stackCount(rock, Rarity::Ascendant) - (kMaxStackCount - 1);
    CHECK_EQ(announcements("rock", rocksMade, 21 - profile.stackCount(rock, Rarity::PermanentHyper)),
             rocksMade > 0 ? 1u : 0u);
    CHECK_EQ(announcements("leaf", 0, 0), 0u);

    client.requestNotifications(20, 0);
    CHECK(h.stepUntil({&client}, [&] { return !client.notifications().empty(); }, 200));
    CHECK_EQ(client.notifications().size(), rocksMade > 0 ? 2u : 1u);

    CHECK_EQ(profile.stackCount(rose, Rarity::Common), 20u);
    CHECK_EQ(profile.stackCount(rose, Rarity::Unique), 100u);
    CHECK_EQ(profile.loadout[0].petalIndex, rose);
    CHECK(profile.loadout[0].rarity == Rarity::PermanentHyper);
    CHECK_EQ(profile.stackCount(leaf, Rarity::PermanentHyper), 200u);
    CHECK_EQ(profile.stackCount(hammer, Rarity::PermanentHyper), 200u);
    CHECK_EQ(profile.stackCount(basic, Rarity::PermanentHyper), 50u);
    CHECK_EQ(profile.stackCount(basic, Rarity::Ascendant), static_cast<unsigned>(kMaxStackCount));
    CHECK(profile.stackCount(rock, Rarity::PermanentHyper) >= 16u);
    CHECK(profile.stackCount(rock, Rarity::PermanentHyper) < 21u);
    CHECK(profile.stackCount(rock, Rarity::Ascendant) >= static_cast<unsigned>(kMaxStackCount - 1));

    h.step(36, {&client});
    client.requestBulkCraft(Rarity::Uncommon, {});
    CHECK(awaitProfile(h, client, [&](const Profile& updated) {
        return updated.stackCount(rose, Rarity::Common) < batchSize;
    }));
}

TEST(plinko_pipelines_drops_and_reveals_each_payout_at_its_own_landing) {
    Harness server("plinko-badge", [](const std::string& path) {
        seedUser(path, "plinko", "Fixture42!");
        seedStack(path, "plinko", "petal_poker_chip", Rarity::Common, 2);
        seedStack(path, "plinko", "petal_poker_chip", Rarity::Uncommon, 3);
    }, dataDir(), 0);
    CHECK(server.ready);
    if (!server.ready) return;
    NetClient client;
    if (!loginAs(server, client, "plinko", "Fixture42!")) { CHECK(false); return; }
    Window window;
    std::string error;
    if (!window.open(1000, 760, "Plinko", error, false)) { CHECK(false); return; }
    CHECK(ui::Fonts::init(dataDir(), error));
    SpriteCache sprites;
    WorldRenderer renderer;
    DragState drag;
    ClientSettings settings;
    HelPlinkoPanel panel;
    const auto bounds = panel.bounds(window);
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag,
                    1.0, .016, bounds};
    auto frame = [&] {
        CHECK(window.pump());
        ctx.timeSeconds += .016;
        CHECK(panel.render(ctx, true));
    };
    const auto scale = panel.pointScale(window);
    const auto click = [&](int column, bool automatic) {
        const double w = bounds.w * scale, h = bounds.h * scale;
        const double gap = w < 420 ? 2 : 4;
        const double card = (w - 20 - 10 * gap) / 11;
        const double height = std::clamp(card, 34.0, 51.0);
        const double x = bounds.x + (10 + card / 2 + column * (card + gap)) / scale;
        const double y = bounds.y + (h - 10 - (automatic ? 17 : 37 + height / 2)) / scale;
        SDL_Event motion{};
        motion.type = SDL_MOUSEMOTION;
        motion.motion.x = std::lround(x * window.uiScaleMultiplier());
        motion.motion.y = std::lround(y * window.uiScaleMultiplier());
        CHECK(SDL_PushEvent(&motion) == 1);
        for (auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            SDL_Event button{};
            button.type = type;
            button.button.button = SDL_BUTTON_LEFT;
            button.button.x = motion.motion.x;
            button.button.y = motion.motion.y;
            CHECK(SDL_PushEvent(&button) == 1);
            frame();
        }
    };
    const auto dropBytes = [&] {
        std::uint32_t received = 0, sent = 0;
        std::vector<NetClient::WireEvent> messages;
        client.takeWireStats(received, sent, messages, 512);
        std::uint32_t bytes = 0;
        for (const auto& event : messages)
            if (!event.incoming && std::string(event.name) == "helPlinko") bytes += event.bytes;
        return bytes;
    };
    const auto chip = content().petalIndex(kPlinkoChipPetal);
    const auto balance = [&](Rarity rarity) {
        return panel.displayedChips(client.profile(), rarity, ctx.timeSeconds);
    };
    const auto result = [&] {
        std::pair<std::uint64_t, std::uint64_t> totals{};
        for (std::size_t i = 0; i < kHelPlinkoPayout.size(); ++i) {
            totals.first += panel.landedChips(i);
            totals.second += panel.landedChips(i) * kHelPlinkoPayout[i];
        }
        return totals;
    };
    const auto at = [&](double time) {
        ctx.timeSeconds = time - .016;
        frame();
    };
    constexpr unsigned oneDropBytes = 4 + 1 + 4 + 1 + 1; // frame, opcode, request ID, action, tier
    frame();
    CHECK_EQ(balance(Rarity::Common), 2u);
    click(0, false);
    CHECK_EQ(balance(Rarity::Common), 1u);
    ctx.timeSeconds += .17;
    click(0, false);
    click(0, false);
    CHECK_EQ(dropBytes(), 2 * oneDropBytes);
    CHECK_EQ(balance(Rarity::Common), 0u);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 2u);
    CHECK_EQ(result().first, 0u);
    Profile early;
    early.inventory.push_back({chip, Rarity::Common, 200});
    CHECK_EQ(panel.displayedChips(early, Rarity::Common, ctx.timeSeconds), 0u);
    ctx.timeSeconds += 1.0;  // The pins must not be entered while the result is unknown.
    server.step(10, {&client});
    frame();
    const auto commonConfirmed = ctx.timeSeconds;
    CHECK_EQ(balance(Rarity::Common), 0u);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 2u);
    click(1, true);
    frame();
    CHECK_EQ(dropBytes(), oneDropBytes);
    CHECK_EQ(balance(Rarity::Uncommon), 2u);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 3u);
    click(1, true);
    server.step(10, {&client});
    frame();
    const auto uncommonConfirmed = ctx.timeSeconds;

    at(commonConfirmed + kHelPlinkoDropSeconds - .01);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 3u);
    CHECK_EQ(result().first, 0u);
    CHECK_EQ(balance(Rarity::Common), 0u);
    CHECK_EQ(balance(Rarity::Uncommon), 2u);

    at(commonConfirmed + kHelPlinkoDropSeconds + .02);
    const auto [commonLandings, commonPayout] = result();
    CHECK_EQ(commonLandings, 2u);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 1u);
    CHECK_EQ(balance(Rarity::Common), commonPayout);
    CHECK_EQ(balance(Rarity::Uncommon), 2u);

    at(uncommonConfirmed + kHelPlinkoDropSeconds + .03);
    CHECK_EQ(panel.chipsInPlay(ctx.timeSeconds), 0u);
    CHECK_EQ(result().first, 3u);
    CHECK_EQ(balance(Rarity::Uncommon), 2u + result().second - commonPayout);
    CHECK_EQ(balance(Rarity::Common), client.profile().stackCount(chip, Rarity::Common));
    CHECK_EQ(balance(Rarity::Uncommon), client.profile().stackCount(chip, Rarity::Uncommon));
    at(uncommonConfirmed + kHelPlinkoDropSeconds + 1.0);
    CHECK_EQ(result().first, 3u);
    CHECK_EQ(dropBytes(), 0u);
}

TEST(board_919_invites_preserve_open_panels) {
    std::string loadError;
    CHECK(loadContent(testsupport::dataDir(), loadError));
    CHECK(ui::Fonts::init(testsupport::dataDir(), loadError));
    NetClient client;
    Window window;
    std::string error;
    CHECK(window.open(1000, 760, "Invite test", error, false));
    MenuSystem menus;
    SpriteCache sprites;
    WorldRenderer renderer;
    Canvas& canvas = window.canvas();
    double now = 1;
    for (auto panel : {MenuId::Crafting, MenuId::Settings, MenuId::Inventory}) {
        menus.toggle(panel);
        for (bool guild : {false, true}) {
            auto& invite = client.squadInvite();
            invite = {true, "inviter", guild, true, false, 1e12};
            menus.render(canvas, window, client, sprites, renderer, now, 0.02);
            now += 0.02;
            CHECK(menus.open() == panel);
            CHECK(!invite.justArrived);
            CHECK(invite.waiting && !invite.dismissed);
        }
        menus.close();
        CHECK(client.squadInvite().waiting);
        client.clearSquadInvite();
    }
}

TEST(board_4630_lobby_number_key_swaps_only_the_selected_loadout_slot) {
    Harness h("lobby-number", [](const std::string& path) {
        seedUser(path, "lobbyplayer", "Fixture42!");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        const Account* account = db.findUser("lobbyplayer");
        if (!account) return;
        auto& record = db.progress(account->id);
        record.loadout.resize(kLoadoutSlots);
        for (const auto& [slot, id] : {std::pair{0, "rose"}, std::pair{kLoadoutActiveSlots, "leaf"}, std::pair{1, "rock"}}) {
            StoredItem item;
            item.petalType = id;
            item.rarity = Rarity::Common;
            record.loadout[slot] = item;
        }
        for (int col : {2, 4}) {
            auto& preset = record.loadoutPresets[loadoutPresetName(kLoadoutPresetsPerBank + col)];
            preset.resize(kLoadoutSlots);
            preset[0] = record.loadout[col == 2 ? 1 : 0];
        }
        db.markDirty();
        db.save();
    }, twoMapDataDir("lobby-number"), 0);
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "lobbyplayer", "Fixture42!"));
    CHECK(awaitProfile(h, client, [](const Profile& p) {
        return p.loadout.size() == kLoadoutSlots && p.loadout[0].petalIndex == content().petalIndex("rose") &&
               p.loadout[kLoadoutActiveSlots].petalIndex == content().petalIndex("leaf");
    }));

    Window window;
    std::string error;
    CHECK(window.open(1000, 760, "Lobby loadout number key", error, false));
    MenuSystem menus;
    SpriteCache sprites;
    WorldRenderer renderer;
    Canvas& canvas = window.canvas();
    for (int frame = 0; frame < 20; ++frame)
        menus.render(canvas, window, client, sprites, renderer, 1.0 + frame * 0.02, 0.02);
    SDL_Event key{};
    key.type = SDL_KEYDOWN;
    key.key.keysym.scancode = SDL_SCANCODE_1;
    CHECK_EQ(SDL_PushEvent(&key), 1);
    CHECK(window.pump());
    CHECK(menus.handleKeys(window, client));
    menus.render(canvas, window, client, sprites, renderer, 1.5, 0.02);
    CHECK(awaitProfile(h, client, [](const Profile& p) {
        return p.loadout[0].petalIndex == content().petalIndex("leaf") &&
               p.loadout[kLoadoutActiveSlots].petalIndex == content().petalIndex("rose") &&
               p.loadout[1].petalIndex == content().petalIndex("rock");
    }));
    const auto sendKey = [&](Uint32 type, SDL_Scancode code) {
        key.type = type;
        key.key.keysym.scancode = code;
        CHECK_EQ(SDL_PushEvent(&key), 1);
    };
    sendKey(SDL_KEYUP, SDL_SCANCODE_1);
    sendKey(SDL_KEYDOWN, SDL_SCANCODE_L);
    for (auto code : {SDL_SCANCODE_3, SDL_SCANCODE_5}) {
        sendKey(SDL_KEYDOWN, code);
        CHECK(window.pump());
        CHECK(menus.handleKeys(window, client));
        menus.render(canvas, window, client, sprites, renderer, code == SDL_SCANCODE_3 ? 1.6 : 1.7, 0.02);
        CHECK(awaitProfile(h, client, [&](const Profile& p) {
            return p.loadout[0].petalIndex == content().petalIndex(code == SDL_SCANCODE_3 ? "rock" : "rose");
        }));
        CHECK(client.status() == NetClient::Status::LoggedIn);
        sendKey(SDL_KEYUP, code);
    }
    sendKey(SDL_KEYUP, SDL_SCANCODE_L);
    menus.setInGame(true);
    const bool mouse = menus.settings().useMouseControls;
    sendKey(SDL_KEYDOWN, SDL_SCANCODE_T);
    CHECK(window.pump());
    CHECK(menus.handleKeys(window, client));
    CHECK(menus.settings().useMouseControls != mouse);
    sendKey(SDL_KEYUP, SDL_SCANCODE_T);
    CHECK(window.pump());
}

TEST(board_4629_only_a_failed_permanent_hyper_roll_adds_a_local_apex_notice) {
    Harness h("apex-failure-chat", [](const std::string& path) {
        seedUser(path, "maker", "Fixture42!");
        seedUser(path, "reader", "Fixture42!");
        seedStack(path, "maker", "petal_rose", Rarity::PermanentHyper, 75);
    }, twoMapDataDir("apex-failure-chat"), 0);
    CHECK(h.ready);
    if (!h.ready) return;
    ui::setLanguage(ui::Language::Zh);
    NetClient maker, observer;
    CHECK(loginAs(h, maker, "maker", "Fixture42!"));
    CHECK(loginAs(h, observer, "reader", "Fixture42!"));
    constexpr int kMaterials = 5;
    const auto rose = content().petalIndex("rose");
    bool failed = false;
    const auto before = maker.chat().size();
    for (int tries = 0; !failed && tries < 10; ++tries) {
        maker.requestCraft(rose, Rarity::PermanentHyper, kMaterials);
        CHECK(h.stepUntil({&maker, &observer}, [&] { return maker.craftOutcome().pending; }));
        failed = !maker.craftOutcome().success && maker.craftOutcome().attempts > 0;
        maker.craftOutcome().pending = false;
    }
    CHECK(failed);
    const auto hasNotice = [](const NetClient& client) {
        return std::count_if(client.chat().begin(), client.chat().end(), [](const ChatLine& line) {
            return line.channel == net::ChatChannel::System && line.text.find("升级 Apex 失败") != std::string::npos;
        });
    };
    CHECK(maker.chat().size() > before);
    CHECK_EQ(hasNotice(maker), 1);
    CHECK_EQ(hasNotice(observer), 0);
    maker.requestCraft(content().petalIndex("leaf"), Rarity::PermanentHyper, kMaterials);
    CHECK(h.stepUntil({&maker, &observer}, [&] { return maker.craftOutcome().pending; }));
    CHECK_EQ(maker.craftOutcome().attempts, 0u);
    CHECK_EQ(hasNotice(maker), 1);
}

TEST(unique_forge_catalog_checks_every_petal_in_batches) {
    ContentRegistry registry;
    std::string error;
    CHECK(registry.load(dataDir(), error));
    CHECK(registry.petalCount() > 0);
    CHECK_EQ(rarityColor(Rarity::Zenith), 0x555555u);
    CHECK(parseRarity(rarityName(Rarity::Zenith)) == Rarity::Zenith);
    for (std::size_t start = 0; start < registry.petalCount(); start += 32) {
        const auto end = std::min<std::size_t>(start + 32, registry.petalCount());
        for (auto index = start; index < end; ++index) {
            const auto& apex = registry.petalStats(index, Rarity::Ascendant);
            const auto& unique = registry.petalStats(index, Rarity::Zenith);
            for (const auto field : {&PetalStats::damage, &PetalStats::health, &PetalStats::bodyDamage,
                                     &PetalStats::critDamage, &PetalStats::poisonPerSecond,
                                     &PetalStats::lightningDamagePerHit, &PetalStats::heal,
                                     &PetalStats::passiveHealPerSecond, &PetalStats::conditionalHealPerSecond,
                                     &PetalStats::totemHealPerSecond, &PetalStats::shield,
                                     &PetalStats::armorPerStack, &PetalStats::petalArmor}) {
                const auto base = apex.*field;
                CHECK(std::isfinite(unique.*field));
                CHECK_NEAR(unique.*field, base > 0 ? 3.0 * base : base, 1e-7);
            }
            CHECK_NEAR(unique.modifiers.poisonArmor, 3.0 * apex.modifiers.poisonArmor, 1e-7);
            for (const auto field : {&PetalStats::overhealShield, &PetalStats::flowerHealthBonus, &PetalStats::mana,
                                     &PetalStats::passiveManaPerSecond}) {
                const auto base = apex.*field;
                CHECK(std::isfinite(unique.*field));
                CHECK_NEAR(unique.*field, base > 0 ? 1.10 * base : base, 1e-7);
            }
            CHECK_EQ(unique.requiredMana, apex.requiredMana);
            CHECK_EQ(unique.petManaCost, apex.petManaCost);
            CHECK_EQ(unique.lightningBounces, apex.lightningBounces);
            const auto& id = registry.petal(index).id;
            CHECK_NEAR(unique.reloadMillis, apex.reloadMillis * (id == "splitter" ? 0.90 : 1.0), 1e-7);
            CHECK_NEAR(unique.summonRangeBonus, apex.summonRangeBonus * (id == "magic_poo" ? 1.10 : 1.0), 1e-7);
            const auto role = uniqueRole(registry.petal(index), unique);
            CHECK(role < UniqueRole::Count);
            CHECK((role == UniqueRole::Copy) == (id == "mimic" || id == "magic_mimic"));
            const auto* expected = hyperTechniqueInfo(id, Rarity::Ascendant);
            for (const auto& entry : kUniqueTechniqueOverrides) {
                if (entry.id == id) expected = &entry;
            }
            CHECK(hyperTechniqueInfo(id, Rarity::Zenith) == expected);
            if (id == "antennae" || id == "observer") CHECK(unique.cameraZoom < apex.cameraZoom);
            if (id == "bandage") CHECK_NEAR(unique.undeadMillis, apex.undeadMillis + 2000, 1e-6);
            if (id == "disc") CHECK(unique.collisionResist > apex.collisionResist && unique.collisionResist < 1);
            if (id == "magic_air") CHECK(unique.modifiers.playerRadius > apex.modifiers.playerRadius);
        }
        std::printf("Unique catalog entries %zu-%zu of %zu checked\n", start + 1, end, registry.petalCount());
    }
}

TEST(unique_forge_titan_catalogue_quotes_missing_material_without_forging) {
    const double cell = kTileSize;
    const auto map = fixtureMap(24,24,fixtureDoor("spawn","Spawn",cell*12,cell*12,cell,cell,true,0.0),
        std::string(),std::string(),{},{},{},fixtureNpc(cell*12,cell*12,"titan","unique"));
    const auto dir = stageDataDir("empty-catalogue",{{"garden",map}});
    Harness h("empty-catalogue", [](const std::string& path) {
        seedUser(path, "cataloguesmith", "Fixture42!");

    }, dir, 0);
    NetClient client;
    CHECK(h.ready && loginAs(h, client, "cataloguesmith", "Fixture42!"));

    h.step(5,{&client});
    client.joinGame(1280,720,"garden:spawn","cataloguesmith");
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing;},200));
    if (!h.ready) return;
    Window window;
    std::string error;
    CHECK(window.open(800, 640, "Titan catalogue", error));
    window.setDesignSize(800, 640);
    SpriteCache sprites;
    WorldRenderer renderer;
    ClientSettings settings;
    DragState drag;
    TitanPanel panel;
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag};
    ctx.bounds = {95, 50, 610, 510};
    const auto click = [&](int x, int y) {
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION; move.motion.x = x; move.motion.y = y;
        SDL_PushEvent(&move);
        for (auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            SDL_Event button{};
            button.type = type; button.button.button = SDL_BUTTON_LEFT;
            button.button.x = x; button.button.y = y;
            SDL_PushEvent(&button);
            window.pump();
            ctx.timeSeconds += .016;
            CHECK(panel.render(ctx));
        }
    };
    const auto ward = content().petalIndex("pure_ward");
    CHECK(panel.render(ctx));
    click(220, 501); // Unique petals in the fourth group
    click(400, 444);
    SDL_Event input{};
    input.type = SDL_TEXTINPUT;
    SDL_strlcpy(input.text.text, "pure_ward", sizeof(input.text.text));
    SDL_PushEvent(&input);
    window.pump();
    ctx.timeSeconds += .016;
    CHECK(panel.render(ctx));
    click(400, 505);
    const auto key = ward | kZenithQuery;
    CHECK(h.stepUntil({&client},[&]{return client.titanHolder(key)!=nullptr;},120));
    CHECK_EQ(client.hyperInputCost(key), 5u);
    click(400, 374);
    click(400, 374);
    h.step(15, {&client});
    CHECK_EQ(client.profile().stackCount(ward, Rarity::Ascendant), 0u);
    CHECK_EQ(client.profile().stackCount(ward, Rarity::Zenith), 0u);
}

TEST(unique_forge_titan_catalogue_selects_recipe_and_confirms_the_displayed_price) {
    const double cell = kTileSize;
    const auto map = fixtureMap(24,24,fixtureDoor("spawn","Spawn",cell*12,cell*12,cell,cell,true,0.0),
        std::string(),std::string(),{},{},{},fixtureNpc(cell*12,cell*12,"titan","unique"));
    const auto dir = stageDataDir("unique-catalogue",{{"garden",map}});
    Harness h("unique-catalogue", [](const std::string& path) {
        seedUser(path, "cataloguesmith", "Fixture42!");
        seedStack(path, "cataloguesmith", "petal_rose", Rarity::Ascendant, 11);
    }, dir, 0);
    NetClient client;
    CHECK(h.ready && loginAs(h, client, "cataloguesmith", "Fixture42!"));
    client.sendChat("/forge rose 5");
    h.step(5,{&client});
    client.joinGame(1280,720,"garden:spawn","cataloguesmith");
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing;},200));
    if (!h.ready) return;
    Window window;
    std::string error;
    CHECK(window.open(800, 640, "Titan catalogue", error));
    window.setDesignSize(800, 640);
    SpriteCache sprites;
    WorldRenderer renderer;
    ClientSettings settings;
    DragState drag;
    TitanPanel panel;
    MenuContext ctx{window.canvas(), window, client, sprites, renderer, settings, drag};
    ctx.bounds = {95, 50, 610, 510};
    const auto click = [&](int x, int y) {
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION; move.motion.x = x; move.motion.y = y;
        SDL_PushEvent(&move);
        for (auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
            SDL_Event button{};
            button.type = type; button.button.button = SDL_BUTTON_LEFT;
            button.button.x = x; button.button.y = y;
            SDL_PushEvent(&button);
            window.pump();
            ctx.timeSeconds += .016;
            CHECK(panel.render(ctx));
        }
    };
    const auto rose = content().petalIndex("rose");
    CHECK(panel.render(ctx));
    click(220, 501); // Unique petals in the fourth group
    click(400, 505); // the one centred bag stack
    const auto key = rose | kZenithQuery;
    CHECK(h.stepUntil({&client},[&]{return client.titanHolder(key)!=nullptr;},120));
    CHECK(client.zenithGarden(key));
    click(400, 374); // review the five-petal price
    h.step(3, {&client});
    CHECK_EQ(client.profile().stackCount(rose, Rarity::Ascendant), 11u);
    click(400, 374);
    CHECK(awaitProfile(h, client, [&](const Profile& p) {
        return p.stackCount(rose, Rarity::Zenith) == 1u;
    }));
    CHECK_EQ(client.profile().stackCount(rose, Rarity::Ascendant), 6u);
    click(400, 374);
    click(166, 124); // leaving the recipe discards its confirmation
    click(220, 501);
    click(400, 505);
    click(400, 374);
    h.step(3, {&client});
    CHECK_EQ(client.profile().stackCount(rose, Rarity::Ascendant), 6u);
    click(400, 374);
    h.step(15,{&client});
    CHECK_EQ(client.profile().stackCount(rose,Rarity::Zenith),1u);
    CHECK_EQ(client.profile().stackCount(rose,Rarity::Ascendant),6u);
}

TEST(board270200_absorb_settings) {
    ClientSettings a,b;
    const std::string path="board270200.settings";
    a.craftBlacklist={"egg"};
    a.absorbWhitelist={"leaf"};
    a.absorbWhitelistEnabled=true;
    a.absorbBlacklist={"root","magic_stick"};
    CHECK(a.save(path)); CHECK(b.load(path)); CHECK(b.load(path));
    CHECK(a.absorbBlacklist==b.absorbBlacklist);
    CHECK(a.craftBlacklist==b.craftBlacklist);
    CHECK(a.absorbWhitelist==b.absorbWhitelist);
    a.absorbBlacklist.clear();
    CHECK(a.save(path)); CHECK(b.load(path));
    CHECK(b.absorbBlacklist.empty());
    std::remove(path.c_str());
}
