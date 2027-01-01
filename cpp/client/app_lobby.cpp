// The title screen: where a logged-in player stands before there is a world.
//
// The scrolling backdrop and its drifting petals, the flower's name, the
// spawn picker's two rows, the Ready button and the daily-login card. The
// panels over it are the menu system's (client/ui/menus.h) and the chat line
// under it is app_chat.cpp's -- what is left here is the screen those are
// drawn on, plus the one decision it exists to take: where the next game
// starts.
//
// The picker is the part worth knowing about. Every staged map contributes
// the player spawn rectangles somebody drew on it; the default and the two
// realms with no map file of their own are synthesised at the front; and
// pickerTabs() files the result under one tab per biome -- so a build with
// one map shows the row the browser build has, and a build with seven still
// fits the frame.

#include "shared/game/canopy_catalog.h"
#include "client/app.h"
#include "client/ui/touch_scroll.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include "client/app_internal.h"
#include "client/ease.h"
#include "client/render/art_cache.h"
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
#include "client/ui/draw.h"
#include "client/ui/text_input.h"
#include "shared/game/daily_streak.h"
#include "shared/game/prestige.h"
#include "shared/game/constants.h"

namespace flix {

using namespace flix::ui;

namespace {

std::vector<std::string> titleControlHints(const ClientSettings& settings, bool touch, int slots) {
    if (touch) {
        return {trEnZh("Controls:", "操作："),
                trEnZh("Move with the on-screen joystick", "使用屏幕摇杆移动"),
                trEnZh("Hold the attack button to extend petals", "按住攻击按钮伸出花瓣"),
                trEnZh("Tap a loadout item to select it", "点按配装栏物品以选择")};
    }
    std::string swapKeys;
    for (int i = 0; i < std::clamp(slots, 0, kLoadoutBarPrimary); ++i) {
        if (!swapKeys.empty()) swapKeys += " / ";
        swapKeys += keyName(kLoadoutKeys[i]);
    }
    auto keyHint = [&](ControlAction action, const char* en, const char* zh) {
        return std::string(trEnZh("Press ", "按 ")) + keyName(settings.controlKey(action)) + trEnZh(en, zh);
    };
    std::vector<std::string> hints = {trEnZh("Controls:", "操作："),
        settings.useMouseControls ? trEnZh("Move toward the pointer", "跟随鼠标移动")
                                  : trEnZh("Arrow keys to move", "方向键移动"),
    };
    if (settings.controlKey(ControlAction::ExtendPetals) != Key::Unknown) {
        hints.push_back(keyHint(ControlAction::ExtendPetals, " to extend petals", " 伸出花瓣"));
    }
    if (settings.controlKey(ControlAction::Inventory) != Key::Unknown) {
        hints.push_back(keyHint(ControlAction::Inventory, " to open the inventory", " 打开背包"));
    }
    hints.push_back(trEnZh("Click a loadout item to select it", "点击配装栏物品以选择"));
    if (!swapKeys.empty()) {
        hints.push_back(std::string(trEnZh("Swap with secondary loadout: ", "切换副配装花瓣：")) + swapKeys);
    }
    if (settings.controlKey(ControlAction::ToggleMouseControls) != Key::Unknown) {
        hints.push_back(keyHint(ControlAction::ToggleMouseControls,
                                " to switch movement controls in game", " 在局内切换移动操控"));
    }
    if (settings.classicLoadoutBar) {
        hints.push_back(trEnZh("Use Delete to unequip the selected petal", "用 Delete 卸下选中的花瓣"));
    }
    return hints;
}

/// florrclone biome button fills (`bg` in the client biome table). Doors
/// authored without a colour used to fall through as grey (#ccc); the tab
/// row wore that grey too.
std::uint32_t biomePickerColor(const std::string& biome) {
    if (biome == "cyberspace") return 0x246B48u;
    if (biome == "veil_void") return 0x342744u;
    if (biome == "veil_arctic") return 0x4C8A9Fu;
    if (biome == "veil_glacier") return 0x4F769Du;
    if (biome == "canopy") return 0x46835Fu;
    if (biome == "canopy_grove") return 0x478758u;
    if (biome == "canopy_fen") return 0x33888Eu;
    if (biome == "canopy_ridge") return 0xB95F38u;
    if (biome == "canopy_reef") return 0x2885ADu;
    if (biome == "canopy_hollow") return 0x695694u;
    if (biome == "canopy_crown") return 0x977635u;
    if (biome == "veil_polar") return 0x5D6996u;
    if (biome == "garden") return 0x1EA660u;
    if (biome == "desert") return 0xD4B86Bu;
    if (biome == "ocean") return 0x459DB4u;
    if (biome == "jungle") return 0x327E4Du;
    if (biome == "ant_hell") return 0x785744u;
    if (biome == "sewers") return 0x66765Au;
    if (biome == "computer" || biome == "factory") return 0x687D83u;   // florrclone Factory
    if (biome == "hel") return 0x945648u;
    if (biome == "bio") return 0x456653u;
    if (biome == "jurassic") return 0x344A38u;
    if (biome == "pyramid") return 0xAC925Eu;
    if (biome == "termite_mound") return 0x785744u;
    if (biome == "swarm") return 0x3B7057u;
    if (biome == "super") return 0x2A2D6Eu;
    if (biome == "dps_test") return 0x425465u;
    return 0xCCCCCCu;
}

/// Biomes offered on the title-screen picker. Dungeon / test maps
/// (termite, worm, swarm, dps_test) are reached through
/// pads, not as top-level buttons -- matching florrclone's lobby row.
bool biomeOnPicker(const std::string& biome) {
    return biome.rfind("canopy_", 0) == 0 || biome == "garden" || biome == "desert" || biome == "computer" ||
           biome == "factory" || biome == "ocean" || biome == "jungle" ||
           biome == "hel" || biome == "ant_hell" || biome == "sewers" || biome == "super" ||
           biome == "pyramid" || biome == "cyberspace" || biome == "bio" || biome == "jurassic" ||
           biome == "veil_void" || biome == "veil_arctic" || biome == "veil_glacier" || biome == "veil_polar";
}

/// The spawn picker's two rows. A row is sized so all of its buttons fit the
/// design width with a gap between them, shrinking from the natural width
/// when it has to and never growing past it.
constexpr double kPickerRowHeight = 32.0;
/// The picker's height when it is one row of tabs-as-buttons: the height
/// the original single biome row had.
constexpr double kPickerSingleRowHeight = 35.0;
constexpr double kPickerGap = 10.0;
constexpr double kPickerRowGap = 14.0;
constexpr double kPickerTwoRowTabsTop = -38.0;
/// A picker button's NATURAL width, and its widest: the browser build's biome
/// button, which is 90 by 35 however many biomes the row holds. The row only
/// ever shrinks from this. Letting a short row divide the frame between its
/// buttons instead made every one of them a 150-wide slab -- a picker that
/// looks like a different control depending on how many maps are staged, and
/// nothing like the row it replaced.
constexpr double kPickerNaturalWidth = 90.0;
/// The floor a crowded row shrinks to. Below it the labels stop fitting, so
/// the row is allowed to run off the frame instead -- which is what the
/// reference does, and better than an unreadable button.
constexpr double kPickerMinWidth = 70.0;
/// Breathing room the widest row keeps from the design frame's edges.
constexpr double kPickerMargin = 10.0;

/// The ink of the arrow inside it, and the wash laid over the title backdrop
/// while the arrow is up.
constexpr std::uint32_t kPrestigeArrowInk = 0x3A2F00u;
constexpr double kPrestigeBackdropWash = 0.14;

/// The backdrop's petals are drawn at 0.5x to 2x of this.
constexpr double kTitlePetalPixels = 32.0;

/// The XP gauge between the picker and the loadout bar: flooooio's title
/// Gauge, 200 by 25 (UITitle.ts). flooooio lays out in a 1300 by 650 frame
/// that fills the window by max() the way this client's design space does, so
/// at 1920 by 1080 its frame -- and the gauge -- stands 1080/650 times larger.
constexpr double kFlooooioScale = 1080.0 / 650.0;
constexpr double kTitleXpWidth = 200.0 * kFlooooioScale;
constexpr double kTitleXpHeight = 25.0 * kFlooooioScale;
/// The gap the gauge keeps from the picker above it and the loadout bar under
/// it. Where the two leave it too little room -- the classic bar hangs its key
/// caps above its first row -- it shrinks whole, down to this share of its
/// size, rather than sitting on either.
constexpr double kTitleXpClearance = 14.0;
constexpr double kTitleXpMinScale = 0.5;
/// The label does not shrink with it past the size the in-game XP bar's level
/// is written at, which already stands taller than the strip it labels.
constexpr double kTitleXpMinTextSize = 14.0;
/// GAUGE_XP_BACKGROUND_COLOR_CODE and xpGaugeSources' fill (Gauge.ts).
constexpr std::uint32_t kTitleXpTrack = 0x333333u;
constexpr std::uint32_t kTitleXpFill = 0xE4ED61u;
/// The fill's thickness and the label's size, as shares of the gauge's
/// height; the fraction under which the fill fades out instead of shrinking
/// to a bare dot of rounded cap; and how far the drawn fill closes on the real
/// one per 60th of a second -- all Gauge.ts's.
constexpr double kTitleXpFillThickness = 0.8;
constexpr double kTitleXpTextShare = 0.4;
constexpr double kTitleXpFadeBelow = 0.05;
const double kTitleXpEaseSeconds = easeTimeConstant(0.05);

/// How long the loading screen waits for the server to answer Ready before it
/// gives up and puts the lobby back. A join is answered within a tick; this
/// is for the one that went missing, so a player is never left looking at
/// "Loading..." with no way off it.
constexpr double kJoinTimeoutSeconds = 10.0;

/// The daily-login card's body; its border is the same colour at 0.7 value.
constexpr std::uint32_t kStreakPanel = 0x66FFFFu;
/// How long its star wobbles after a fresh claim.
constexpr double kStreakPulseSeconds = 3.0;

Rect streakCard(double width, bool expanded, const MenuSystem& menus) {
    const double y = menus.stripRight() + 8 > width - 236.0 ? menus.stripBottom() + 4 : 16.0;
    return {width - 236.0, y, 220.0, expanded ? 246.0 : 150.0};
}

Rect streakClaimButton(const Rect& card) {
    return {card.x + 12.0, card.y + 208.0, card.w - 24.0, 25.0};
}

/// "17h 34m" / "4m 12s" / "9s", as the streak widget formats a countdown.
std::string formatDuration(std::int64_t millis) {
    if (millis <= 0) return "0s";
    const std::int64_t total = millis / 1000;
    const std::int64_t h = total / 3600;
    const std::int64_t m = (total % 3600) / 60;
    const std::int64_t sec = total % 60;
    if (h > 0) return std::to_string(h) + "h " + std::to_string(m) + "m";
    if (m > 0) return std::to_string(m) + "m " + std::to_string(sec) + "s";
    return std::to_string(sec) + "s";
}

/// A picker row's button width: the natural width, shrunk only as far as a
/// crowded row needs to fit `rowSpace`, and never below the floor that keeps
/// its labels readable. A row with room to spare gets buttons the size the
/// reference draws them, not the size of its share of the frame.
double pickerButtonWidth(std::size_t count, double rowSpace) {
    if (count == 0) return kPickerNaturalWidth;
    const double fitted = (rowSpace - kPickerMargin * 2.0 - (count - 1) * kPickerGap) /
                          static_cast<double>(count);
    return clamp(fitted, kPickerMinWidth, kPickerNaturalWidth);
}

/// One row of `count` buttons of `width` by `height`, centred on centreX at
/// `y`.
void layPickerRow(std::vector<Rect>& out, std::size_t count, double width, double centreX,
                  double y, double height = kPickerRowHeight) {
    if (count == 0) return;
    const double rowWidth = count * (width + kPickerGap) - kPickerGap;
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back({centreX - rowWidth * 0.5 + i * (width + kPickerGap), y, width, height});
    }
}

/// How far through its level an XP total is, for the title gauge. Clamped,
/// unlike the in-game bar: here there is no plate for an over-full fill to
/// overhang.
double levelFraction(const LevelProgress& progress) {
    return progress.xpForNext > 0 ? clamp(progress.xpIntoLevel / progress.xpForNext, 0.0, 1.0)
                                  : 0.0;
}

/// "ant_hell" -> "Ant Hell": the tab label for a biome id, which is a file
/// stem rather than something anyone wrote to be read.
std::string titleCaseId(const std::string& id) {
    std::string out;
    out.reserve(id.size());
    bool wordStart = true;
    for (char c : id) {
        if (c == '_' || c == '-' || c == ' ') {
            out.push_back(' ');
            wordStart = true;
            continue;
        }
        out.push_back(wordStart ? static_cast<char>(std::toupper(static_cast<unsigned char>(c)))
                                : c);
        wordStart = false;
    }
    return out;
}

} // namespace

void App::updateLobby() {
    if(menus_.shardSelection().switching)return;
    // The XP gauge eases toward the profile rather than jumping to it: in from
    // empty the first time the screen shows, and on from where it stood when
    // a game comes back with more. Nothing moves until the profile is here --
    // every Profile carries the whole loadout, so an empty one is none yet.
    const Profile& profile = net_.profile();
    if (!profile.loadout.empty()) {
        const LevelProgress progress = levelFromTotalXp(profile.totalXp);
        if (progress.level != titleXpLevel_) {
            titleXpLevel_ = progress.level;
            titleXpShown_ = 0.0;
        }
        easeToward(titleXpShown_, levelFraction(progress), kTitleXpEaseSeconds);
    }

    // The join has been answered: into the world.
    if (net_.status() == NetClient::Status::Playing) {
        enterGame();
        return;
    }
    // Ready has gone out and the server has not answered it. The loading
    // screen stands in for the lobby until it does (see frame()), and nothing
    // on the lobby may be pressed through it: a second Ready would be a second
    // join, and a click on the picker would change where one already sent is
    // going.
    if (net_.returnPending()) return;
    if (net_.joinPending()) {
        if (timeSeconds_ - joinStartedSeconds_ > kJoinTimeoutSeconds) {
            net_.cancelJoin();
            net_.addSystemMessage(trEnZh("The server did not answer. Press Ready to try again.",
                                       "服务器暂未响应，请再点一次「准备」。"));
        }
        return;
    }

    // Once only: leaveToTitle lands back here, and joining again every frame
    // would trap the player in the world with no way to stay on the lobby.
    if (config_.autoJoin && (config_.autoJoinGuest || !config_.autoUsername.empty())) {
        config_.autoJoin = false;
        startGame();
    }

    const Vec2 mouse{window_.mouseX(), window_.mouseY()};
    LobbyLayout layout = lobbyLayout(window_.width(), window_.height());
    if (layout.pickerView.w > 0 && !menus_.capturesMouse(mouse)) {
        const double wheel = layout.pickerView.contains(mouse) ? window_.wheelDelta() : 0.0;
        pickerScroll_ = clamp(pickerScroll_ - wheel * 32.0 -
            ui::touchScroll(window_, layout.pickerView, layout.pickerMaxScroll > 0.0),
            0.0, layout.pickerMaxScroll);
        layout = lobbyLayout(window_.width(), window_.height());
    }

    // Exactly one thing owns the keyboard at a time. A panel's own search box
    // outranks the chat line, which outranks the name field, which outranks
    // the menu hotkeys -- otherwise typing a name opens half the menus.
    if (!menus_.wantsText() && pressedChatBox()) {
        nameField_.blur();
        chatOpen_ = true;
        chatField_.focusAtEnd(chatDraft_, timeSeconds_);
    }
    if (menus_.wantsText()) {
        // A panel is taking the keystrokes; nothing here may also read them.
    } else if (chatOpen_) {
        editChatLine();
    } else if (nameField_.focused) {
        const auto previousName=playerName_;
        editText(playerName_, 20, nameField_);
        if(playerName_!=previousName){playerNameChosen_=true;playerNameAccount_=net_.profile().username;saveSession();}
        ui::trackTextMouse(window_, nameField_, nameBox_,
                           ui::inputFieldRun(nameBox_, playerName_, nameField_), playerName_,
                           timeSeconds_);
        // Enter starts the game only from here, which is the one place the
        // reference accepts it: with nothing focused, Enter opens chat.
        if (window_.keyPressed(Key::Enter)) {
            nameField_.blur();
            startGame();
        } else if (window_.keyPressed(Key::Escape)) {
            nameField_.blur();
        }
    } else if (!menus_.handleKeys(window_, net_)) {
        if (window_.keyPressed(Key::Enter)) chatOpen_ = true;
    }
    if (!layout.pickerView.contains(mouse)) scrollChat();
    const auto pickerHit = [&](const Rect& r) {
        return (layout.pickerView.w == 0.0 || layout.pickerView.contains(mouse)) &&
               insideInclusive(r, mouse);
    };

    if (mobile_.consumePresetTap()) {
        nameField_.blur();
        chatOpen_ = false;
        menus_.noteMobileLoadoutGestures(false, false, true);
    }

    // Release an ordinary lobby button even when a panel swallowed the click.
    if (window_.mouseReleased(MouseButton::Left)) pressedControl_.clear();

    const auto& streak = net_.dailyStreak();
    if (!streak.known) streakDetailsOpen_ = false;
    if (menus_.open() == MenuId::None && !menus_.showingPlinko() && streak.known && window_.mousePressed(MouseButton::Left)) {
        const Rect card = streakCard(window_.width(), streakDetailsOpen_, menus_);
        if (card.contains(mouse)) {
            pressedControl_.clear();
            if (streakDetailsOpen_ && streakClaimButton(card).contains(mouse) &&
                wallClockMillis() >= streak.nextClaimAtMillis) {
                net_.requestDailyLoginClaim();
                streakSeenAt_ = -1;
            } else if (streakCard(window_.width(), false, menus_).contains(mouse)) {
                streakDetailsOpen_ = !streakDetailsOpen_;
            }
            return;
        }
        streakDetailsOpen_ = false;
    }

    // A click that landed on a panel or on the icon strip was for the menus,
    // and must not also start a game behind them.
    if (!menus_.capturesMouse(mouse)) {
        if (window_.mousePressed(MouseButton::Left)) {
            pressedControl_.clear();
            // Every title-screen control is hit inclusive on all four edges:
            // the browser wrote each test as `x >= left && x <= left + width`
            // (index.ts:877, 900, 915-916, 955-956), so its rightmost column
            // and bottom row are live where ui::hit -- half-open, because the
            // world's collision code needs it that way -- leaves them dead.
            if (insideInclusive(layout.ready, mouse)) pressedControl_ = "start";
            for (std::size_t i = 0; i < layout.tabs.size(); ++i) {
                if (pickerHit(layout.tabs[i])) {
                    pressedControl_ = "tab_" + std::to_string(i);
                }
            }
            for (std::size_t i = 0; i < layout.doors.size(); ++i) {
                if (pickerHit(layout.doors[i])) {
                    pressedControl_ = "door_" + std::to_string(i);
                }
            }
            if (insideInclusive(layout.prestige, mouse)) pressedControl_ = "prestige";
        }
        if (window_.mouseReleased(MouseButton::Left)) {
            // "default" is stored as no choice at all, so a player who never
            // touches the picker is not pinned to a door that may be edited
            // out of the map later.
            const auto choose = [&](std::size_t choice) {
                menus_.settings().spawnChoice =
                    spawnChoices_[choice].id == "default" ? std::string() : spawnChoices_[choice].id;
            };
            bool onPicker = false;
            const std::vector<PickerTab> tabs = pickerTabs();
            for (std::size_t i = 0; i < layout.tabs.size() && i < tabs.size(); ++i) {
                if (!pickerHit(layout.tabs[i])) continue;
                onPicker = true;
                pickerTab_ = tabs[i].id;
                // Opening a biome must select a door in that biome. Keep an
                // already selected submap when its tab is opened again.
                const auto& doors = tabs[i].choices;
                const auto& selected = menus_.settings().spawnChoice;
                const bool alreadySelected = std::any_of(doors.begin(), doors.end(),
                    [&](std::size_t choice) { return spawnChoices_[choice].id == selected; });
                if (!doors.empty() && !alreadySelected) choose(doors.front());
                if (doors.size() > 1 && layout.pickerView.w > 0.0) {
                    pickerScroll_ = lobbyLayout(window_.width(), window_.height()).pickerMaxScroll;
                }
                break;
            }
            const PickerTab* open = nullptr;
            for (const PickerTab& tab : tabs) {
                if (tab.id == pickerTab_) open = &tab;
            }
            for (std::size_t i = 0; i < layout.doors.size(); ++i) {
                if (onPicker || !pickerHit(layout.doors[i])) continue;
                onPicker = true;
                if (open != nullptr && i < open->choices.size()) choose(open->choices[i]);
            }
            if (insideInclusive(layout.prestige, mouse)) {
                onPicker = true;
                ClientSettings& settings = menus_.settings();
                settings.prestige = !settings.prestige;
                // The arena and the maze have no prestige version, and their
                // tabs go while the arrow is up -- so a choice of either falls
                // back to the default rather than staying selected behind a
                // tab that is not there.
                if (settings.prestige && (settings.spawnChoice == kArenaSpawnChoice ||
                                          settings.spawnChoice == kClassicArenaSpawnChoice ||
                                          settings.spawnChoice == kMazeSpawnChoice ||
                                          settings.spawnChoice.rfind("canopy_", 0) == 0)) {
                    settings.spawnChoice.clear();
                }
                pickerTab_ = pickerTabOf(settings.spawnChoice);
            }

            // Focus follows the click. Ready and the picker's two rows are the
            // things the reference lets you click WITHOUT losing the caret in
            // the name field; everything else blurs it.
            // Taking the name whole: a click into the box that was not already
            // focused selects it, so the first keystroke replaces the old name
            // rather than appending to it -- which is what a browser does and
            // what this box, capped at twenty characters, wants.
            if (insideInclusive(layout.name, mouse)) {
                if (!nameField_.focused) nameField_.focus(playerName_, timeSeconds_);
            } else if (!onPicker && !insideInclusive(layout.ready, mouse)) {
                nameField_.blur();
            }
            // A press on the slot opens the line and one elsewhere closes it
            // -- except on the transcript above it, where selecting a message
            // is done with the box open, as in the game.
            if (chatBox_.w > 0 && hit(chatBox_, mouse)) {
                chatOpen_ = true;
            } else if (!chatRegion_.contains(mouse)) {
                chatOpen_ = false;
            }

            if (insideInclusive(layout.ready, mouse)) startGame();
        }
    }
}

void App::enterGame() {
    camera_.clearAimLookAhead();
    net_.view().snapAll();
    // The join's spawn point: the first snapshot has not placed the body
    // yet, and the view's own self position is still zero.
    camera_.snapTo(net_.selfPlaced() ? net_.view().selfDrawnPosition() : net_.arrival());
    // What it photographs is the loading screen, the last frame drawn, and it
    // holds that up until the body arrives -- see wipeReadyToReveal().
    beginWorldReveal();
    // --dead is the only route a scripted run has to the death card: being
    // killed for real is not something `--frames` can arrange.
    screen_ = config_.autoDead ? Screen::Dead : Screen::Playing;
    deathCardVisible_ = true;
    // The browser starts the tutorial a second after the game's socket
    // authenticates, which is this moment: Game builds the Tutorial, and
    // reaching the world is what a Game exists for.
    //
    // A scripted login is not a player, and the card would cover a quarter
    // of every other capture -- which is precisely why the TypeScript
    // client's parity harness wrote `tutorial_completed` before those joins
    // and cleared it for the one shot that wanted the card. --tutorial is
    // that shot.
    if (config_.autoTutorial || config_.autoUsername.empty()) {
        if (net_.haveSession()) menus_.settings().tutorialCompleted = net_.profile().tutorialCompleted;
        tutorial_.beginGame(menus_.settings(), timeSeconds_, config_.autoTutorial);
    }
}

void App::startGame() {
    // One join in flight at a time. Ready cannot be pressed through the
    // loading screen, but Enter in the name field and the scripted join --
    // which asks again every frame until it is in -- both come through here.
    if (net_.lobbyBusy()) return;
    // Logged-in players who left the flower name blank (or on "Unnamed") join
    // under their account name so the nameplate matches the minimap.
    if ((playerName_.empty() || playerName_ == "Unnamed") &&
        !net_.profile().username.empty()) {
        playerName_ = net_.profile().username;
    }
    // A scripted --spawn overrides the picker for this join only. It is
    // deliberately NOT written back to the settings: the file is the player's,
    // and a screenshot run that left "maze" in it would send their next
    // ordinary game to the maze.
    const std::string& where =
        config_.autoSpawn.empty() ? menus_.settings().spawnChoice : config_.autoSpawn;
    const bool prestige = config_.autoPrestige || (config_.autoSpawn.empty() && prestigeOn());
    const double uiScale = window_.uiScaleMultiplier();
    net_.joinGame(static_cast<int>(std::round(window_.width() * uiScale)),
                  static_cast<int>(std::round(window_.height() * uiScale)),
                  where, playerName_, prestige);
    joinStartedSeconds_ = timeSeconds_;
    // The lobby is about to give way to the loading screen, which has no
    // field: a caret left in the name box would keep a phone's keyboard up
    // over it (publishKeyboardRegions).
    nameField_.blur();
}

void App::drawShardSwitch(Canvas& canvas) {
    drawTitleBackground(canvas, timeSeconds_);
    const double w=window_.width(), h=window_.height();
    setFill(canvas, 0x10271Fu, 0.78);
    canvas.fillRect(0,0,static_cast<float>(w),static_cast<float>(h));
    const double scale=std::min(1.0,std::min(w/620.0,h/390.0));
    canvas.save();canvas.translate(static_cast<float>(w/2),static_cast<float>(h/2));
    canvas.scale(static_cast<float>(scale),static_cast<float>(scale));
    plate(canvas,Rect{-280,-165,560,330},0x214C39u,22,0x9ACF9Bu,3);
    // An orbiting flower remains visibly alive throughout connection/retry.
    for(int i=0;i<8;++i) {
        const double angle=timeSeconds_*2.4+i*6.28318530718/8;
        setFill(canvas,0xD8EDB5u,0.35+0.65*i/7.0);
        canvas.beginPath();canvas.arc(static_cast<float>(std::cos(angle)*26),
            static_cast<float>(-93+std::sin(angle)*26),8,0,6.28318530718);canvas.fill();
    }
    setFill(canvas,0xFFE485u);canvas.beginPath();canvas.arc(0,-93,10,0,6.28318530718);canvas.fill();
    const bool zh=language()==Language::Zh;
    TextStyle style;style.align=Align::Centre;style.size=27;
    text(canvas,shardSwitchReturning_?(zh?"正在返回原服":"Returning to original server"):
        (zh?"正在切换服务器":"Switching server"),0,-32,style);
    const auto* target=shardDirectory_.find(shardSwitchTarget_);
    const auto* source=shardDirectory_.find(shardSwitchSource_);
    style.size=19;
    text(canvas,(source?source->label:shardSwitchSource_)+" → "+
        (target?target->label:shardSwitchTarget_),0,8,style);
    style.size=16;style.fill=0xD8EDB5u;
    text(canvas,shardSwitchReturning_?(zh?"目标服暂未就绪，正在安全重连":"Destination unavailable; reconnecting safely"):
        net_.status()==NetClient::Status::Ready?(zh?"正在等待存档交接和登录确认":"Waiting for saved progress and sign-in confirmation"):
        (zh?"正在连接目标服，原服进度保存后继续":"Connecting; waiting for original server to save"),0,48,style);
    style.size=15;
    text(canvas,zh?"请稍候，确认完成后将自动进入大厅":"Please wait. The lobby opens after confirmation.",0,85,style);
    text(canvas,(zh?"已等待 ":"Waiting ")+std::to_string(static_cast<int>(std::max(0.0,20.0-shardSwitchDeadline_+timeSeconds_)))+(zh?" 秒":" s"),0,118,style);
    canvas.restore();
    nameField_.blur();focusedField_=-1;
#ifdef __EMSCRIPTEN__
    EM_ASM({const links=document.getElementById('lobby-links');if(links && !links.hidden)links.hidden=true;});
#endif
}

void App::drawLoading(Canvas& canvas, double time) {
    // The connecting screen's layout -- the title and one static line under
    // it -- over the live backdrop. Drawn every frame the join is out, so the
    // page keeps moving while the server answers; the scene wipe then holds a
    // still of it while the world builds underneath.
    drawTitleStatus(canvas, trEnZh("Loading...", "正在进入地图"));
    (void)time;
}

// ---------------------------------------------------------------------------
// The backdrop
// ---------------------------------------------------------------------------

const SvgDocument* App::titleBackground(const std::string& backdrop) {
    // The ground artworks, by the name a spawn point's `backdrop` names them
    // with -- which defaults to the spawn point's own id, so a point called
    // `desert` gets the desert without saying anything. Anything unrecognised
    // tiles the garden's, which is what the browser build did too.
    static const std::unordered_map<std::string, std::string> kFiles = {
        {"default", "land.svg"},     {"garden", "land.svg"},
        {"desert", "desert.svg"},
        {"ocean", "ocean.svg"},   {"hel", "hel.svg"},       {"ant_hell", "ant_hell.svg"},
        {"sewers", "sewers.svg"}, {"jungle", "jungle.svg"}, {"computer", "factory_floor_c_0.svg"},
        {"factory", "factory_floor_c_0.svg"}, {"cyberspace", "cyber-microchip.svg"},
        {"unknown", "unknown.svg"},
        // The pyramid has no ground artwork of its own: its backdrop is its
        // floor tile, which is staged beside these. (A `pyramid.svg` here
        // would collide with the tile of that name -- everything stages flat.)
        {"pyramid", "pyramid_floor_c_0.svg"}, {"bio", "bio_ground_0_0.svg"},
        {"super", "super_ground_c_0.svg"}, {"jurassic", "jurassic_veil_ground_0_0.svg"},
        {"veil_void", "veil_void_ground_0_0.svg"},
        {"veil_arctic", "veil_arctic_ground_0.svg"},
        {"veil_glacier", "veil_arctic_ground_0.svg"},
        {"canopy_grove", "grove_0_1.svg"},
        {"canopy_fen", "realm2_0_0.svg"},
        {"canopy_ridge", "realm3_0_0.svg"},
        {"canopy_reef", "realm4_0_0.svg"},
        {"canopy_hollow", "realm5_0_0.svg"},
        {"canopy_crown", "realm6_0_0.svg"},
        {"veil_polar", "veil_arctic_ground_0.svg"},
    };
    const auto entry = kFiles.find(backdrop);
    if (entry == kFiles.end()) return nullptr;
    const std::string file = entry->second;

    // Compiled on first use and kept: a player flicking along the picker would
    // otherwise re-parse an SVG per frame.
    auto cached = titleBackgrounds_.find(file);
    if (cached == titleBackgrounds_.end()) {
        auto document = std::make_shared<SvgDocument>(
            SvgDocument::fromFile(config_.dataDir + "/" + file));
        cached = titleBackgrounds_.emplace(file, std::move(document)).first;
    }
    // A missing or unparseable backdrop is optional art, never a failure: the
    // painted fallback below still reads as ground.
    return cached->second->empty() ? nullptr : cached->second.get();
}

void App::drawTitleBackground(Canvas& canvas, double time) {
    // The chosen door's own artwork, so the title screen shows the ground the
    // player is about to be dropped onto. A door that names no backdrop
    // shows its biome's, which is what the tab it sits under is called.
    std::string backdrop = "default";
    std::string petalBiome;
    for (const SpawnChoice& choice : spawnChoices_) {
        if (choice.id != menus_.settings().spawnChoice) continue;
        if (choice.id == kArenaSpawnChoice || choice.id == kClassicArenaSpawnChoice) backdrop = "pvp";
        else if (!choice.backdrop.empty()) backdrop = choice.backdrop;
        else if (!choice.biome.empty()) backdrop = choice.biome;
        petalBiome = choice.biome;
        break;
    }
    if (petalBiome != "bio" && petalBiome != "veil_arctic" &&
        petalBiome != "veil_glacier" && petalBiome != "veil_polar") {
        petalBiome = backdrop == "factory" ? "computer" : backdrop;
    }
    if (petalBiome != titlePetalBiome_) {
        titlePetalBiome_ = petalBiome;
        titlePetals_.clear();
        titlePetalTypes_.clear();
        static const std::unordered_map<std::string, std::vector<const char*>> choices = {
            {"canopy_grove", {"bud_1_1", "bud_1_2", "bud_1_3", "bud_1_4"}},
            {"canopy_fen", {"bud_2_1", "bud_2_2", "bud_2_3", "bud_2_4"}},
            {"canopy_ridge", {"bud_3_1", "bud_3_2", "bud_3_3", "bud_3_4"}},
            {"canopy_reef", {"bud_4_1", "bud_4_2", "bud_4_3", "bud_4_4"}},
            {"canopy_hollow", {"bud_5_1", "bud_5_2", "bud_5_3", "bud_5_4"}},
            {"canopy_crown", {"bud_6_1", "bud_6_2", "bud_6_3", "bud_6_4"}},
            {"default", {"basic", "rose", "leaf", "clover", "pollen", "honey", "egg", "web"}},
            {"garden", {"basic", "rose", "leaf", "clover", "pollen", "honey", "egg", "web"}},
            {"desert", {"cactus", "sand", "rock", "yucca", "stinger", "pincer", "salt", "magic_cactus"}},
            {"ocean", {"bubble", "shell", "coral", "sponge", "pearl", "starfish", "salt", "magic_bubble"}},
            {"jungle", {"monstera", "leaf", "grapes", "blood_stinger", "basil", "dahlia", "web", "golden_leaf"}},
            {"hel", {"uranium", "dead_leaf", "blood_stinger", "rock", "blood_sacrifice", "third_eye", "bone", "lightning"}},
            {"ant_hell", {"egg", "stinger", "leaf", "blood_stinger", "beetle_egg", "rice", "pincer", "web"}},
            {"sewers", {"magnet", "uranium", "sponge", "rubber", "salt", "mysterious_powder", "bone", "cotton"}},
            {"computer", {"computer_chip", "battery", "cogwheel", "sawblade", "ram", "mecha_missile", "magnet", "lightning"}},
            {"cyberspace", {"computer_chip", "ram", "battery", "magnet", "lightning", "electric_web", "mecha_missile", "cogwheel"}},
            {"super", {"rock", "stinger", "rose", "egg", "cactus", "shell", "grapes", "uranium"}},
            {"pvp", {"claw", "stinger", "fang", "rock", "bone", "pincer", "sawblade", "lightning"}},
            {"veil_void", {"void_singularity", "void_attractor", "void_stardust", "void_soap", "void_angel_egg"}},
            {"bio", {"dna", "rna", "chloroplast", "hemoglobin", "antibody", "stem_cell"}},
            {"pyramid", {"ankh", "pharaoh_s_crown", "sand", "nazar_amulet", "bone", "third_eye", "mysterious_powder", "poker_chip"}},
        };
        // These maps share the same Arctic mob roster and authored drops.
        static const std::vector<const char*> arcticPetals = {
            "arctic_snowball", "arctic_snowflake", "arctic_blueberries", "arctic_frozen_mark",
            "arctic_icicle", "arctic_ice", "arctic_ice_rose", "arctic_snow_stick",
        };
        auto selected = choices.find(petalBiome);
        if (selected == choices.end()) selected = choices.find("default");
        const bool arctic = petalBiome == "veil_arctic" || petalBiome == "veil_glacier" ||
                            petalBiome == "veil_polar";
        for (const auto* id : arctic ? arcticPetals : selected->second) {
            const auto index = content().petalIndex(id);
            if (index != kNoPetal) titlePetalTypes_.push_back(index);
        }
    }
    // Cover the whole backing store before laying down tiles or petals.
    const std::uint32_t base = backdrop == "pvp" ? 0x777777u : biomePickerColor(backdrop);
    canvas.clear({static_cast<std::uint8_t>(base >> 16),
                  static_cast<std::uint8_t>(base >> 8),
                  static_cast<std::uint8_t>(base)});
    const SvgDocument* texture = titleBackground(backdrop);

    // A fixed step per rendered frame rather than elapsed seconds: this is the
    // reference's own clock, and matching it is what keeps the two scrolling
    // at the same rate for the same number of frames.
    titleBackgroundTime_ += 16.0;

    if (texture) {
        // The camera runs a 2000px circle about the screen centre, so the
        // drift sweeps a full turn every five and a half minutes instead of
        // sliding down one diagonal forever. Speed is constant at r*omega.
        const double a = titleBackgroundTime_ * 0.00002;
        const double cameraX = canvas.width() * 0.5 + std::cos(a) * 2000.0;
        const double cameraY = canvas.height() * 0.5 + std::sin(a) * 2000.0;

        const double tileW = texture->width() > 0 ? texture->width() : 400.0;
        const double tileH = texture->height() > 0 ? texture->height() : 400.0;
        const int firstColumn = static_cast<int>(std::floor(cameraX / tileW));
        const int firstRow = static_cast<int>(std::floor(cameraY / tileH));
        const double startX = firstColumn * tileW;
        const double startY = firstRow * tileH;
        // These individual map tiles are crops of a larger painting. Mirror
        // adjacent copies so that both sides of a seam use the same painted edge.
        const bool mirror = backdrop == "jurassic" || backdrop == "bio" ||
                            backdrop == "veil_void" || backdrop == "veil_arctic" ||
                            backdrop == "veil_glacier" || backdrop == "veil_polar";
        const double overlap = mirror ? 0.0 : 1.0;
        const double width = tileW + 2.0 * overlap;
        const double height = tileH + 2.0 * overlap;
        const int tilesX = static_cast<int>(std::ceil(canvas.width() / tileW)) + 2;
        const int tilesY = static_cast<int>(std::ceil(canvas.height() / tileH)) + 2;

        for (int i = 0; i <= tilesX; ++i) {
            for (int j = 0; j <= tilesY; ++j) {
                // Each tile is drawn two pixels oversized with the overlap
                // centred, and snapped to a whole pixel: a fractional origin
                // makes the seams crawl as the camera moves.
                const double x = std::floor(startX + i * tileW - cameraX - overlap);
                const double y = std::floor(startY + j * tileH - cameraY - overlap);
                // The counts above are the reference's, and they overshoot the
                // window by a tile in each direction; a tile that lands wholly
                // outside it is a whole SVG rasterized into nothing. On a
                // 1280x720 window that is twenty of the thirty-five.
                if (x + width <= 0 || y + height <= 0 ||
                    x >= canvas.width() || y >= canvas.height()) {
                    continue;
                }
                // Fifteen copies of one static picture a frame: on the web
                // that is a texture blit, everywhere else it is the artwork
                // (see art_cache.h for why those are not the same answer).
                if (mirror) {
                    const bool flipX = (firstColumn + i) % 2 != 0;
                    const bool flipY = (firstRow + j) % 2 != 0;
                    canvas.save();
                    canvas.translate(x + (flipX ? width : 0.0), y + (flipY ? height : 0.0));
                    canvas.scale(flipX ? -1.0f : 1.0f, flipY ? -1.0f : 1.0f);
                }
                const double drawX = mirror ? 0.0 : x;
                const double drawY = mirror ? 0.0 : y;
                if (!drawCachedArt(canvas, *texture, drawX, drawY, width, height)) {
                    texture->renderFitted(canvas, drawX, drawY, width, height, static_cast<float>(time));
                }
                if (mirror) canvas.restore();
            }
        }
    } else if (backdrop == "pvp") {
        ui::setStroke(canvas,0x000000u,0.18);canvas.setLineWidth(1);canvas.beginPath();
        const double offset=std::fmod(titleBackgroundTime_*.01,50.0);
        for(double x=offset;x<canvas.width();x+=50){canvas.moveTo(x,0);canvas.lineTo(x,canvas.height());}
        for(double y=offset;y<canvas.height();y+=50){canvas.moveTo(0,y);canvas.lineTo(canvas.width(),y);}
        canvas.stroke();
    }

    // A golden wash while the arrow is up, so the screen says which world
    // Ready leads to before anyone reads the label.
    if (prestigeOn()) {
        canvas.save();
        canvas.setGlobalAlpha(static_cast<float>(kPrestigeBackdropWash));
        setFill(canvas, kPrestigeYellow);
        canvas.fillRect(0, 0, static_cast<float>(canvas.width()),
                        static_cast<float>(canvas.height()));
        canvas.restore();
    }

    drawTitlePetals(canvas, time);
}

void App::drawTitlePetals(Canvas& canvas, double time) {
    if (titlePetalTypes_.empty()) return;

    // Seed several immediately when the map changes, then keep a bounded
    // stream starting across the left third of the lobby.
    const auto spawn = [&](std::size_t type) {
        TitlePetal petal;
        petal.x = titleRng_.unit() * canvas.width() / 3.0;
        petal.y = titleRng_.unit() * canvas.height();
        petal.speedX = 0.5 + titleRng_.unit() * 2.0;
        petal.size = (0.5 + titleRng_.unit() * 1.5) * kTitlePetalPixels;
        petal.rotation = titleRng_.unit() * 360.0;
        petal.rotationSpeed = (titleRng_.unit() - 0.5) * 4.0;
        petal.petal = titlePetalTypes_[type];
        titlePetals_.push_back(petal);
    };
    if (titlePetals_.empty()) {
        for (std::size_t i = 0; i < 12; ++i) spawn(i % titlePetalTypes_.size());
    } else if (titlePetals_.size() < 36 && titleRng_.chance(0.075)) {
        spawn(titleRng_.below(static_cast<std::uint32_t>(titlePetalTypes_.size())));
    }

    // Purely horizontal: a petal's y is set once and never touched again, so
    // nothing bobs and nothing wraps. The only way off screen is the right.
    const double exit = canvas.width() + 50.0;
    for (TitlePetal& petal : titlePetals_) {
        petal.x += petal.speedX;
        petal.rotation += petal.rotationSpeed;
    }
    titlePetals_.erase(std::remove_if(titlePetals_.begin(), titlePetals_.end(),
                                      [exit](const TitlePetal& p) { return p.x > exit; }),
                       titlePetals_.end());

    // Animated petal art is baked at ~24fps in the reference, so quantise the
    // clock the SVG animations read rather than letting them run smooth.
    const double artTime = std::floor(time * 1000.0 / 42.0) * 0.042;
    // Oldest first: a new petal lands on top of the ones already flying.
    for (const TitlePetal& petal : titlePetals_) {
        sprites_.drawPetal(canvas, petal.petal, Rarity::Common, petal.x + petal.size * 0.5,
                           petal.y + petal.size * 0.5, petal.size,
                           petal.rotation * kPi / 180.0, artTime);
    }
}

// ---------------------------------------------------------------------------
// Layout and drawing
// ---------------------------------------------------------------------------

std::vector<App::PickerTab> App::pickerTabs() const {
    // Primary biomes in maps.json order, then PVP. No Maze tab (florrclone
    // lobby), no "Default" tab, and no dungeon/test maps -- those open
    // through pads in-world.
    std::vector<PickerTab> tabs;
    const std::string canopyGroup = "canopy";
    const std::string arcticGroup = "veil_arctic";
    PickerTab arena{kArenaSpawnChoice, tipPvpArena(), 0xDC3C3Cu, {}};
    PickerTab classicArena{kClassicArenaSpawnChoice,
                           trEnZh("Classic PvP", "经典对战"), 0xB44363u, {}};
    for (std::size_t i = 0; i < spawnChoices_.size(); ++i) {
        const SpawnChoice& choice = spawnChoices_[i];
        if (choice.id == "default") continue;
        if (choice.id == kArenaSpawnChoice) {
            arena.choices.push_back(i);
            continue;
        }
        if (choice.id == kClassicArenaSpawnChoice) {
            classicArena.choices.push_back(i);
            continue;
        }
        // Maze is a generated realm, not a florrclone lobby biome button.
        if (choice.id == kMazeSpawnChoice) continue;
        const std::string& biome = choice.biome.empty() ? choice.id : choice.biome;
        if (!biomeOnPicker(biome)) continue;
        if (biome.rfind("canopy_", 0) == 0 && prestigeOn()) continue;
        const std::string& group = (biome == "veil_glacier" || biome == "veil_polar")
            ? arcticGroup : biome.rfind("canopy_", 0) == 0 ? canopyGroup : biome;
        PickerTab* tab = nullptr;
        for (PickerTab& candidate : tabs) {
            if (candidate.id == group) tab = &candidate;
        }
        if (tab == nullptr) {
            // florrclone names this biome Factory; our map id is still computer.
            const std::string en = (group == "computer" || group == "factory")
                                       ? "Factory"
                                       : group == "cyberspace" ? "Computer"
                                       : group == "veil_void" ? "Mirrordeep"
                                       : group == "veil_arctic" ? "Frostridge"
                                       : group == "bio" ? "Sporeheart" : group == "jurassic" ? "Fern Age" : titleCaseId(group);
            tabs.push_back(PickerTab{group, biomeTr(group, en.c_str()),
                                     biomePickerColor(group), {}});
            tab = &tabs.back();
        }
        tab->choices.push_back(i);
    }
    // Neither PvP entry has a prestige variant.
    if (!prestigeOn()) {
        tabs.push_back(std::move(arena));
        tabs.push_back(std::move(classicArena));
    }
    return tabs;
}

bool App::prestigeOn() const {
    return menus_.settings().prestige && net_.profile().skills.prestigeUnlocked();
}

std::string App::pickerTabOf(const std::string& choiceId) const {
    if (choiceId.empty() || choiceId == "default") return "garden";
    for (const PickerTab& tab : pickerTabs()) {
        for (std::size_t i : tab.choices) {
            if (spawnChoices_[i].id == choiceId) return tab.id;
        }
    }
    return "garden";
}

Rect App::lobbyPresetBounds(int viewWidth, int viewHeight) const {
    const bool touch = config_.forceTouchControls || menus_.settings().touchControlsWanted(
        coarsePointer_ || window_.touchSeen());
    if (!touch || !net_.haveSession() || net_.profile().loadout.empty()) return {};
    constexpr double presetWidth = 86.0;
    const double rowWidth = std::min(440.0, viewWidth - 24.0);
    if (rowWidth < 260.0) return {};
    return {(viewWidth + rowWidth) * 0.5 - presetWidth, viewHeight * 0.5 - 119.0,
            presetWidth, 42.0};
}

App::LobbyLayout App::lobbyLayout(int viewWidth, int viewHeight) const {
    // Measure the picker from the centre so its rows keep the same gaps on
    // every viewport. Reserve room below the second row for the XP gauge.
    const double centreX = viewWidth * 0.5;
    const double centreY = viewHeight * 0.5;

    LobbyLayout layout;
    layout.name = {centreX - 200.0, centreY - 119.0, 280.0, 42.0};
    layout.ready = {centreX + 120.0, centreY - 119.0, 120.0, 42.0};
    layout.presets = lobbyPresetBounds(viewWidth, viewHeight);
    if (layout.presets.w > 0.0) {
        constexpr double gap = 8.0;
        constexpr double readyWidth = 96.0;
        layout.ready = {layout.presets.x - gap - readyWidth, layout.name.y, readyWidth, layout.name.h};
        layout.name.x = viewWidth - layout.presets.right();
        layout.name.w = layout.ready.x - gap - layout.name.x;
    }

    // Each row is sized to fit the frame on its own, so neither wraps:
    // wrapping would put the picker on top of the loadout bar. The frame is
    // the design width, or less of it when the window's aspect shows less --
    // a 16:9 window scaled to the design HEIGHT shows about 1650 units.
    const double rowSpace = std::min(static_cast<double>(viewWidth),
                                     static_cast<double>(kDesignWidth));
    const std::vector<PickerTab> tabs = pickerTabs();
    // One row when every tab has at most one door -- the shipped case, where
    // a biome is entered from its main area alone and the sublevels hang off
    // pads. The tabs are then the buttons themselves, in the slot the
    // picker's original single row had (twenty above centre, thirty-five
    // tall), and there is no doors row to open. Two rows only when some tab
    // really has several doors to choose between.
    bool singleRow = true;
    for (const PickerTab& tab : tabs) singleRow &= tab.choices.size() <= 1;
    // Centre the arrow and tabs together within the scaled viewport.
    const bool showPrestige = !tabs.empty() && net_.profile().skills.prestigeUnlocked();
    const double arrowSpace = showPrestige
        ? kPickerGap + (singleRow ? kPickerSingleRowHeight : kPickerRowHeight) : 0.0;
    const double tabSpace = rowSpace - arrowSpace;
    const double tabCentre = centreX + arrowSpace * 0.5;
    const bool compact = tabs.size() * (kPickerMinWidth + kPickerGap) +
                         kPickerMargin * 2.0 > tabSpace ||
                         std::any_of(tabs.begin(), tabs.end(), [&](const PickerTab& tab) {
                             return tab.choices.size() * (kPickerMinWidth + kPickerGap) +
                                    kPickerMargin * 2.0 > rowSpace;
                         });
    if (compact) {
        layout.pickerView = {centreX - rowSpace * 0.5 + 12.0, centreY - 20.0,
                             rowSpace - 24.0, 86.0};
        constexpr double pitch = 38.0;
        const double contentWidth = layout.pickerView.w - 18.0;
        const auto columns = static_cast<std::size_t>(
            std::max(1.0, std::floor(contentWidth / (kPickerMinWidth + kPickerGap))));
        const auto* open = [&]() -> const PickerTab* {
            for (const auto& tab : tabs) if (tab.id == pickerTab_) return &tab;
            return nullptr;
        }();
        const std::size_t doorCount = open && open->choices.size() > 1 ? open->choices.size() : 0;
        const auto rowCount = [&](std::size_t count) { return (count + columns - 1) / columns; };
        layout.pickerMaxScroll = std::max(0.0, 8.0 + pitch * (rowCount(tabs.size()) + rowCount(doorCount)) -
                                              layout.pickerView.h);
        double y = layout.pickerView.y + 4.0 - clamp(pickerScroll_, 0.0, layout.pickerMaxScroll);
        const double width = (contentWidth - (columns - 1) * kPickerGap) / columns;
        const auto append = [&](std::vector<Rect>& boxes, std::size_t count) {
            for (std::size_t i = 0; i < count; i += columns) {
                layPickerRow(boxes, std::min(columns, count - i), width, centreX - 4.0, y, 32.0);
                y += pitch;
            }
        };
        append(layout.tabs, tabs.size());
        append(layout.doors, doorCount);
    } else if (singleRow) {
        layPickerRow(layout.tabs, tabs.size(), pickerButtonWidth(tabs.size(), tabSpace), tabCentre,
                     centreY - 20.0, kPickerSingleRowHeight);
    } else {
        layPickerRow(layout.tabs, tabs.size(), pickerButtonWidth(tabs.size(), tabSpace), tabCentre,
                     centreY + kPickerTwoRowTabsTop);
        for (const PickerTab& tab : tabs) {
            if (tab.id != pickerTab_ || tab.choices.size() < 2) continue;
            layPickerRow(layout.doors, tab.choices.size(),
                         pickerButtonWidth(tab.choices.size(), rowSpace), centreX,
                         centreY + kPickerTwoRowTabsTop + kPickerRowHeight + kPickerRowGap);
        }
    }

    // The Prestige arrow: square, the tab row's height, a gap left of its
    // first tab, so it reads as a switch on the whole row rather than as one
    // more biome. Only there once the talent is bought: left empty, it is
    // neither drawn nor hit.
    if (showPrestige) {
        const Rect& first = layout.tabs.front();
        layout.prestige = compact
            ? Rect{layout.pickerView.x, layout.pickerView.y - 32.0, 28.0, 28.0}
            : Rect{first.x - kPickerGap - first.h, first.y, first.h, first.h};
    }

    // The XP gauge takes the middle of whatever the picker leaves above the
    // loadout bar -- flooooio's own slot for it, over its inventory -- at its
    // full size wherever that fits, which is every shape but the classic bar.
    double pickerBottom = centreY;
    if (compact) pickerBottom = layout.pickerView.bottom();
    else {
        for (const Rect& r : layout.tabs) pickerBottom = std::max(pickerBottom, r.bottom());
        for (const Rect& r : layout.doors) pickerBottom = std::max(pickerBottom, r.bottom());
    }
    const double loadoutTop = centreY + titleLoadoutTopY(menus_.settings().classicLoadoutBar);
    const double room = loadoutTop - pickerBottom - kTitleXpClearance * 2.0;
    const double scale = clamp(room / kTitleXpHeight, kTitleXpMinScale, 1.0);
    const double xpW = kTitleXpWidth * scale;
    const double xpH = kTitleXpHeight * scale;
    layout.xp = {centreX - xpW * 0.5, (pickerBottom + loadoutTop - xpH) * 0.5, xpW, xpH};
    return layout;
}

void App::drawLobby(Canvas& canvas, double time) {
    const double centreX = canvas.width() * 0.5;
    const double centreY = canvas.height() * 0.5;
    const Vec2 mouse{window_.mouseX(), window_.mouseY()};
    // A panel under the pointer owns it: the reference stops updating the
    // title screen's hover as soon as one of its menus is open, so a button
    // does not light up through the card standing on it. A pointer that has
    // left the window owns nothing at all -- `mouseleave` drops the hovered
    // biome, the hovered Ready button and the latched press together.
    const bool freeMouse = pointerInWindow(window_) && !menus_.capturesMouse(mouse);

    TextStyle title;
    title.size = 48.0;
    title.align = Align::Centre;
    text(canvas, kGameTitle, centreX, centreY - 200.0, title);

    const LobbyLayout layout = lobbyLayout(canvas.width(), canvas.height());

    nameBox_ = layout.name;
    // The raw value while it is being edited, so the caret and the highlight
    // land on the glyphs actually drawn; the ellipsised form once the caret
    // has gone, which is what keeps a long name inside its box. Measured at
    // the size the field draws in, because a narrower measure would cut too
    // much.
    const double nameSpan = inputFieldBand(layout.name).w - kInputPadding * 2;
    inputField(canvas, layout.name,
               nameField_.focused
                   ? playerName_
                   : ellipsize(playerName_, inputTextSize(layout.name), nameSpan),
               "This flower is called...", nameField_.focused, time, &nameField_);

    ButtonStyle readyStyle;
    readyStyle.fill = 0x1DD129u;
    readyStyle.textSize = 18.0;
    button(canvas, layout.ready, tr(Msg::Ready), freeMouse && insideInclusive(layout.ready, mouse),
           freeMouse && pressedControl_ == "start", readyStyle);
    if (layout.presets.w > 0.0) {
        ButtonStyle presetStyle = readyStyle;
        const int bank = menus_.mobilePresetBank();
        presetStyle.fill = bank >= 0 ? 0xA9692Cu : 0xCB8A3Eu;
        const char* label = bank == 0 ? trEnZh("Presets K", "配装 K")
                            : bank == 1 ? trEnZh("Presets L", "配装 L")
                                        : trEnZh("Presets", "配装");
        button(canvas, layout.presets, label,
               freeMouse && layout.presets.contains(mouse),
               mobile_.presetPressed(), presetStyle);
    }

    TextStyle label;
    label.size = 18.0;
    label.align = Align::Centre;
    const auto& skills = net_.profile().skills;
    const char* spawnLabel = tr(Msg::SpawnAt);
    if (prestigeOn()) {
        label.fill = kPrestigeYellow;
        const int rank = skills.level(SkillId::Prestige) + 1;
        bool available = true;
        if (const auto* door = worldMaps_.choice(menus_.settings().spawnChoice)) {
            worldMaps_.prestigeRealm(door->realm, available, rank);
        }
        if (!available) {
            spawnLabel = trEnZh("No Prestige map for this entrance", "这个入口没有声望地图");
        } else {
            spawnLabel = rank == 3 ? trEnZh("Spawn At (Prestige III):", "出生点（声望 III）：") : rank == 2 ? trEnZh("Spawn At (Prestige II):", "出生点（声望 II）：")
                                   : trEnZh("Spawn At (Prestige I):", "出生点（声望 I）：");
        }
    } else if (skills.prestigeUnlocked()) {
        spawnLabel = trEnZh("Spawn At (Ordinary):", "出生点（普通）：");
    }
    if (!prestigeOn() && pickerTab_ == "canopy") {
        label.size = canvas.width() < 520 ? 12.0 : 15.0;
        const auto* region = canopy::region(menus_.settings().spawnChoice);
        spawnLabel = trEnZh("Local petals restore speed on hazardous paths",
                            region ? region->hint : "选择树海入口 · 地形与对应花瓣");
    }
    text(canvas, spawnLabel, centreX, centreY - 64.0, label);

    // The picker: a row of biome tabs, and under it the doors of the open
    // tab. The chosen one in each row is drawn darker with a heavier
    // outline, rather than brighter: hover already means brighter, and two
    // states that both brighten are two states nobody can tell apart.
    const auto pickerButton = [&](const Rect& box, const std::string& text_,
                                  std::uint32_t colour, bool chosen, const std::string& id) {
        ButtonStyle style;
        style.fill = chosen ? hsvScale(colour, 0.85) : colour;
        style.outlineWidth = chosen ? 5.0 : 4.0;
        // A crowded row shrinks its type with its buttons, so "Ant Hell"
        // still fits inside one. A row at its natural width keeps the
        // reference's 14.
        style.textSize = box.w < kPickerNaturalWidth ? 12.0 : 14.0;
        const bool visibleMouse = layout.pickerView.w == 0.0 || layout.pickerView.contains(mouse);
        button(canvas, box, text_, freeMouse && visibleMouse && !chosen && insideInclusive(box, mouse),
               freeMouse && pressedControl_ == id, style);
    };
    const std::vector<PickerTab> tabs = pickerTabs();
    const PickerTab* open = nullptr;
    const Rect& picker = layout.pickerView;
    if (picker.w > 0.0) {
        fillRound(canvas, picker, 6.0, 0x166036u);
        canvas.save();
        canvas.beginPath();
        canvas.rect(picker.x, picker.y, picker.w, picker.h);
        canvas.clip();
    }
    for (std::size_t i = 0; i < layout.tabs.size() && i < tabs.size(); ++i) {
        const bool chosen = tabs[i].id == pickerTab_;
        if (chosen) open = &tabs[i];
        pickerButton(layout.tabs[i], tabs[i].label, tabs[i].color, chosen,
                     "tab_" + std::to_string(i));
    }
    for (std::size_t i = 0; open != nullptr && i < layout.doors.size() &&
                            i < open->choices.size(); ++i) {
        const SpawnChoice& choice = spawnChoices_[open->choices[i]];
        const bool chosen = choice.id == menus_.settings().spawnChoice ||
                            (choice.id == "default" && menus_.settings().spawnChoice.empty());
        const std::string doorLabel = biomeTr(choice.id, choice.label.c_str());
        const std::string& biome = choice.biome.empty() ? choice.id : choice.biome;
        const std::uint32_t doorColor =
            choice.color != 0xCCCCCCu ? choice.color : biomePickerColor(biome);
        pickerButton(layout.doors[i], doorLabel, doorColor, chosen,
                     "door_" + std::to_string(i));
    }

    if (picker.w > 0.0) {
        canvas.restore();
        if (layout.pickerMaxScroll > 0.0) {
            const double h = picker.h * picker.h / (picker.h + layout.pickerMaxScroll);
            const double fraction = clamp(pickerScroll_ / layout.pickerMaxScroll, 0.0, 1.0);
            fillRound(canvas, {picker.right() - 6.0, picker.y + fraction * (picker.h - h), 4.0, h},
                      2.0, kPaper);
        }
    }
    drawPrestigeButton(canvas, layout.prestige,
                       freeMouse && insideInclusive(layout.prestige, mouse),
                       freeMouse && pressedControl_ == "prestige");

    // Not until the profile is here, or a returning player's first frame reads
    // "Lvl 1".
    if (!net_.profile().loadout.empty()) drawTitleXpBar(canvas, layout.xp);

    TextStyle hint;
    hint.size = 14.0;
    hint.align = Align::Centre;
    hint.baseline = Baseline::Top;
    const auto& settings = menus_.settings();
    const bool touch = config_.forceTouchControls ||
        settings.touchControlsWanted(coarsePointer_ || window_.touchSeen());
    const auto lines = titleControlHints(settings, touch, net_.profile().loadoutSlotCount());
    // Below the loadout bar, which occupies centreY+50 to centreY+260 and
    // paints a different amount of that box depending on which shape it is in
    // -- the modern metrics hang the number captions under the second row,
    // where the classic ones keep them above the first.
    double y = centreY + titleHintsOffsetY(menus_.settings().classicLoadoutBar);
    for (const auto& line : lines) {
        text(canvas, line, centreX, y, hint);
        y += 20.0;
    }

    drawTitleChat(canvas, time);
    if (statsVisible()) drawStatsCounters(canvas, true);
}

void App::drawPrestigeButton(Canvas& canvas, const Rect& box, bool hovered, bool pressed) {
    if (box.w <= 0.0) return;
    const bool up = prestigeOn();
    ButtonStyle style;
    style.fill = kPrestigeYellow;
    // Drawn as the picker draws a chosen tab: darker with a heavier outline
    // while it is up, so the two states differ by more than the arrow.
    if (up) style.fill = hsvScale(style.fill, 0.85);
    style.outlineWidth = up ? 5.0 : 4.0;
    button(canvas, box, "", hovered, pressed, style);

    // Up to prestige, down to come back: the arrow points where a click goes.
    const double cx = box.x + box.w * 0.5;
    const double cy = box.y + box.h * 0.5;
    const double half = box.h * 0.26;
    const double dir = up ? 1.0 : -1.0;
    const double shaftW = half * 0.55;
    setFill(canvas, kPrestigeArrowInk);
    canvas.beginPath();
    canvas.moveTo(static_cast<float>(cx), static_cast<float>(cy + dir * half));
    canvas.lineTo(static_cast<float>(cx + half), static_cast<float>(cy));
    canvas.lineTo(static_cast<float>(cx + shaftW * 0.5), static_cast<float>(cy));
    canvas.lineTo(static_cast<float>(cx + shaftW * 0.5), static_cast<float>(cy - dir * half));
    canvas.lineTo(static_cast<float>(cx - shaftW * 0.5), static_cast<float>(cy - dir * half));
    canvas.lineTo(static_cast<float>(cx - shaftW * 0.5), static_cast<float>(cy));
    canvas.lineTo(static_cast<float>(cx - half), static_cast<float>(cy));
    canvas.fill();
}

void App::drawTitleXpBar(Canvas& canvas, const Rect& track) {
    // Gauge.ts strokes a line along the track's middle with round caps: the
    // track as thick as the gauge, the fill at eight tenths of it. Here they
    // are the pills those strokes paint, a cap reaching half a stroke's width
    // past each end -- so the fill's own ends sit inside the track's.
    const double h = track.h;
    const double middle = track.y + h * 0.5;
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(track.x - h * 0.5), static_cast<float>(track.y),
                     static_cast<float>(track.w + h), static_cast<float>(h),
                     static_cast<float>(h * 0.5));
    setFill(canvas, kTitleXpTrack);
    canvas.fill();

    if (titleXpShown_ > 0) {
        const double thick = h * kTitleXpFillThickness;
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(track.x - thick * 0.5),
                         static_cast<float>(middle - thick * 0.5),
                         static_cast<float>(track.w * titleXpShown_ + thick),
                         static_cast<float>(thick), static_cast<float>(thick * 0.5));
        setFill(canvas, kTitleXpFill, std::min(1.0, titleXpShown_ / kTitleXpFadeBelow));
        canvas.fill();
    }

    // ALT for the exact figures, as on the in-game bar.
    const LevelProgress progress = levelFromTotalXp(net_.profile().totalXp);
    const bool altHeld = altMode_ || menus_.settings().showExactValues;
    TextStyle label;
    label.size = std::max(h * kTitleXpTextShare, kTitleXpMinTextSize);
    label.align = Align::Centre;
    label.baseline = Baseline::Middle;
    text(canvas,
         altHeld ? "Lvl " + std::to_string(progress.level) + " - " +
                       formatWhole(progress.xpIntoLevel) + "/" + formatWhole(progress.xpForNext)
                 : "Lvl " + std::to_string(progress.level) + " Flower",
         track.x + track.w * 0.5, middle, label);
}

// ---------------------------------------------------------------------------
// The daily-login card
// ---------------------------------------------------------------------------

const SvgDocument* App::streakStar(std::uint32_t fill) {
    auto cached = streakStars_.find(fill);
    if (cached != streakStars_.end()) return cached->second->empty() ? nullptr : cached->second.get();

    // The game-icons.net 'stars' glyph, the same one the menu strip uses, but
    // stroked and tinted: the card's star has a thick black outline and a fill
    // that says whether today has been claimed, and renderFitted cannot
    // recolour a document after the fact.
    //
    // TWO paths, stroke-only then fill-only, because SVG paints fill under
    // stroke and the reference paints stroke under fill. One path would show
    // the whole 36-unit stroke instead of the outer half of it, and the star
    // would read as an outline with a small yellow centre.
    static const char* kStarPath =
        "M256 38.013c-22.458 0-66.472 110.3-84.64 123.502-18.17 13.2-136.674 20.975-143.614 "
        "42.334-6.94 21.358 84.362 97.303 91.302 118.662 6.94 21.36-22.286 136.465-4.116 149.665 "
        "18.17 13.2 118.61-50.164 141.068-50.164 22.458 0 122.9 63.365 141.068 50.164 18.17-13.2"
        "-11.056-128.306-4.116-149.665 6.94-21.36 98.242-97.304 91.302-118.663-6.94-21.36-125.444"
        "-29.134-143.613-42.335-18.168-13.2-62.182-123.502-84.64-123.502z";
    char colour[8];
    std::snprintf(colour, sizeof colour, "#%06x", fill & 0xFFFFFFu);
    const std::string svg =
        std::string("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 512 512\">"
                    "<path fill=\"none\" stroke=\"#000000\" stroke-width=\"36\" "
                    "stroke-linejoin=\"round\" d=\"") + kStarPath +
        "\"/><path stroke=\"none\" fill=\"" + colour + "\" d=\"" + kStarPath + "\"/></svg>";
    auto document = std::make_shared<SvgDocument>(SvgDocument::fromString(svg));
    cached = streakStars_.emplace(fill, std::move(document)).first;
    return cached->second->empty() ? nullptr : cached->second.get();
}

void App::drawDailyStreak(Canvas& canvas, double time) {
    const DailyStreak& streak = net_.dailyStreak();
    if (!streak.known || menus_.open() != MenuId::None) return;

    constexpr double kBorder = 4.0;
    const Rect card = streakCard(canvas.width(), streakDetailsOpen_, menus_);

    // Border and body as two filled rounded rects rather than a stroke: that is
    // how the reference draws it, and a centred stroke would round differently.
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(card.x), static_cast<float>(card.y),
                     static_cast<float>(card.w), static_cast<float>(card.h), 3.0f);
    setFill(canvas, shade(kStreakPanel, 0.7));
    canvas.fill();
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(card.x + kBorder), static_cast<float>(card.y + kBorder),
                     static_cast<float>(card.w - kBorder * 2),
                     static_cast<float>(card.h - kBorder * 2), 1.0f);
    setFill(canvas, kStreakPanel);
    canvas.fill();

    // The streak runs 1..5 and then starts the cycle again; the star shows
    // where in that cycle today's reward sits, not the streak's raw length.
    const std::int64_t now = wallClockMillis();
    const bool zh = language() == Language::Zh;
    const bool claimed = now < streak.nextClaimAtMillis;
    const bool continues = now < streak.streakExpiresAtMillis;
    const int day = claimed ? streak.streak : continues ? streak.streak + 1 : 1;
    const int cycleDay = day > 0 ? dailyStreakCycleDay(day) : 0;
    const double starX = card.x + card.w * 0.5;
    const double starY = card.y + 40.0;
    const std::uint32_t fill =
        cycleDay > 0 ? (streak.newDay ? 0xFFF28Au : 0xFFE65Du) : 0x8A4858u;

    // A short wobble to celebrate a fresh claim, easing out as it runs down.
    // Keyed on when the card first had something to say rather than on
    // `newDay`, which stays true for the whole session and would otherwise
    // wobble forever.
    if (streakSeenAt_ < 0) streakSeenAt_ = time;
    const double pulseLeft = streak.newDay ? kStreakPulseSeconds - (time - streakSeenAt_) : 0.0;
    const double radius =
        pulseLeft > 0
            ? 22.0 * (1.0 + std::sin(time * 1000.0 / 140.0) * 0.08 *
                                (pulseLeft / kStreakPulseSeconds))
            : 22.0;
    if (const SvgDocument* star = streakStar(fill)) {
        star->renderFitted(canvas, static_cast<float>(starX - radius),
                           static_cast<float>(starY - radius),
                           static_cast<float>(radius * 2.0), static_cast<float>(radius * 2.0),
                           0.0f);
    }
    if (cycleDay > 0) {
        TextStyle number;
        number.size = 16.0;
        number.align = Align::Centre;
        text(canvas, std::to_string(cycleDay), starX, starY + 1.0, number);
    }

    TextStyle status;
    status.size = 13.0;
    status.align = Align::Centre;
    status.baseline = Baseline::Top;
    status.fill = claimed ? kPaper : kWarning;
    text(canvas,
         claimed ? ((language() == Language::Zh ? "已领取 · 第" : "Claimed · Day ") + std::to_string(streak.streak) + (language() == Language::Zh ? "天" : "")) : (language() == Language::Zh ? "可以领取！" : "Ready to claim!"),
         card.x + card.w * 0.5, card.y + 74.0, status);

    TextStyle countdown;
    countdown.size = 11.0;
    countdown.align = Align::Left;
    countdown.baseline = Baseline::Top;
    text(canvas,
         claimed ? ((language() == Language::Zh ? "下次领取：" : "Next: ") + formatDuration(streak.nextClaimAtMillis - now)) : (language() == Language::Zh ? "现在可领取" : "Next: now"),
         card.x + 12.0, card.y + 100.0, countdown);
    const auto rewardLabel = [zh](int stars) {
        if (stars >= 1000000 && stars % 1000000 == 0)
            return zh ? std::to_string(stars / 10000) + "万" : std::to_string(stars / 1000000) + "M";
        return std::to_string(stars);
    };
    const int todayReward = claimed && streak.todayReward > 0 ? streak.todayReward : dailyStreakReward(day);
    text(canvas, (zh ? "今日 " : "Today ") + rewardLabel(todayReward) +
         (zh ? (streakDetailsOpen_ ? " 星 · 收起签到" : " 星 · 查看签到") :
               (streakDetailsOpen_ ? " stars · close" : " stars · view streak")),
         card.x + 12.0, card.y + 120.0, countdown);
    if (!streakDetailsOpen_) return;

    const double center = card.x + card.w * 0.5;
    TextStyle detail = countdown;
    detail.align = Align::Centre;
    text(canvas, zh ? "连续签到奖励（星）" : "Consecutive rewards (stars)", center, card.y + 146.0, detail);
    for (int i = 1; i <= static_cast<int>(kDailyStreakRewards.size()); ++i) {
        detail.fill = i == cycleDay ? 0xFFF28Au : kPaper;
        detail.size = i == cycleDay ? 14.0 : 12.0;
        text(canvas, rewardLabel(dailyStreakReward(i)), card.x + 30.0 + (i - 1) * 40.0, card.y + 165.0, detail);
    }
    detail = countdown;
    detail.align = Align::Centre;
    text(canvas, zh ? "第 5 天后循环，漏签从第 1 天开始" : "Repeats after day 5. Miss a day to reset.",
         center, card.y + 190.0, detail);
    if (claimed) {
        const int next = dailyStreakReward(cycleDay + 1);
        text(canvas, (zh ? "下次奖励 " : "Next reward: ") + rewardLabel(next) +
             (zh ? " 星 · 北京时间 08:00 刷新" : " stars · resets 00:00 UTC"),
             center, card.y + 215.0, detail);
    } else {
        const Rect button = streakClaimButton(card);
        setFill(canvas, shade(kStreakPanel, 0.66));
        canvas.fillRect(button.x, button.y, button.w, button.h);
        text(canvas, zh ? "领取今日奖励" : "Claim today's reward", center, button.y + 6.0, detail);
    }
}

} // namespace flix
