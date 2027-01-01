// A live game, minus its overlays: what this client sends, and what it does
// when the body it was sending for dies.
//
// Controls are sampled each rendered frame. The server sees a fixed heartbeat
// and early input changes, while slow protection gives the local flower a
// bounded visual lead until authoritative snapshots arrive.
//
// Death is the other half. The card is a screen of its own (Screen::Dead)
// rather than a dialog, because everything under it keeps running: the world
// dims but still draws, the HUD and the panels stay at full brightness.
// Continue requests an in-place respawn near the corpse; Close only hides the
// card (player stays dead) -- its dim and its Enter shortcut go with it.

#include "client/ui/mimic_art.h"
#include "client/ui/touch_scroll.h"
#include "client/app.h"
#include "client/gameplay_input.h"
#include "client/dead_menu_input.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

#include "client/ui/content_i18n.h"
#include "client/ui/draw.h"
#include "client/ui/item_tile.h"
#include "client/ui/menu_style.h"
#include "shared/game/constants.h"

namespace flix {

using namespace flix::ui;

namespace {

std::string localizeKillerLabel(const std::string& label) {
    if (label.empty()) return trEnZh("A mysterious entity", "未知生物");
    if (language() != Language::Zh) return label;
    const auto separator = label.find(' ');
    if (separator == std::string::npos) return label;
    const auto end = std::find_if(kRarityLabels.begin(), kRarityLabels.end(),
        [&](const char* rarity) { return label.compare(0, separator, rarity) == 0; });
    if (end == kRarityLabels.end()) return label;
    const Rarity rarity = clampRarity(static_cast<int>(end - kRarityLabels.begin()));
    const auto name = label.substr(separator + 1);
    if (name == "Player") return std::string(rarityTr(rarity)) + " 玩家";
    for (std::size_t i = 0; i < content().mobCount(); ++i) {
        const auto& mob = content().mob(i);
        if (name == mob.name)
            return std::string(rarityTr(rarity)) + " " + mobNameTr(mob.id, mob.name.c_str());
    }
    return label;
}

/// The death card's geometry, so the paint and the hit test cannot drift.
///
/// Laid out to death_ui_screenshot.png, which is 1:1 with design units (its
/// loadout slots are this build's 70 across). Everything hangs off the dead
/// flower's position on the death card, so each row is an offset from that
/// spot. Text rows are given by the middle of their glyphs,
/// which is where ui::text centres a line.
struct DeathCard {
    Vec2 destroyedBy;   ///< centre of "You were destroyed by:"
    Vec2 killer;        ///< centre of the killer's name
    Vec2 flower;        ///< centre of the dead flower
    Rect continueBox;
    Rect closeBox;
};

constexpr double kDeathDestroyedBySize = 18.0;
constexpr double kDeathDestroyedByY = -118.5;
constexpr double kDeathKillerSize = 24.0;
constexpr double kDeathKillerY = -89.0;

/// The dead flower, at this times its 25-unit art: its yellow is 35 across
/// the radius in the screenshot, and the art's is 23.5.
constexpr double kDeathFlowerScale = 1.49;
/// Turned a little anticlockwise, as the reference's DeadFlowerIcon turns it.
constexpr double kDeathFlowerTilt = -0.2;
/// A frown: the face's curve control, where the living flower's 15 smiles.
constexpr double kDeathFlowerMouth = 5.0;
/// The loadout round it, in the flower's art units. The reference's ellipse
/// shape -- wider than tall, the top half behind the body and the bottom half
/// in front -- at the size and phase the screenshot measures: 44 by 29 rather
/// than gardn's 40 by 25, with the first petal 0.96 radians round, low on the
/// right.
constexpr double kDeathRingX = 44.0;
constexpr double kDeathRingY = 29.0;
constexpr double kDeathRingPhase = 0.96;
constexpr double kDeathIconMaxDiameter = 32.0;

/// Continue is a gardn button: a 132x40 box under a 6-unit rim at 0.8 of its
/// fill, which button() derives. Close is the same button, smaller and grey.
constexpr double kDeathContinueY = 95.0;
constexpr double kDeathContinueWidth = 132.0;
constexpr double kDeathContinueHeight = 40.0;
constexpr double kDeathContinueRim = 6.0;
constexpr double kDeathContinueRadius = 4.0;
constexpr double kDeathContinueTextSize = 24.0;
constexpr std::uint32_t kDeathContinueFill = 0x62CE49u;
constexpr double kDeathCloseY = 140.0;
constexpr double kDeathCloseWidth = 68.0;
constexpr double kDeathCloseHeight = 24.0;
constexpr double kDeathCloseRim = 4.0;
constexpr double kDeathCloseRadius = 3.0;
constexpr double kDeathCloseTextSize = 16.0;
constexpr std::uint32_t kDeathCloseFill = 0x666666u;

/// How far the card reaches below the flower: Close's box and half its rim.
constexpr double kDeathCardBelow = kDeathCloseY + kDeathCloseHeight * 0.5 + kDeathCloseRim * 0.5;

/// How far past the top edge the parked card's last row sits. The card stops
/// being painted at a slide of 0.01, still 1% short of parked, and that 1%
/// must not bring Close's rim back onto the screen.
constexpr double kDeathParkClearance = 16.0;

/// `slide` is the container's animation: 1 is home and 0 parks the whole card
/// above the screen, which is the reference's animate hook --
/// `translate(0, (animation - 1) * height * 0.6)` -- with one change: 60% of a
/// screen is only a floor. At 1080 units tall it leaves Close hanging off the
/// top edge for the last frames of the slide out, so the card is lifted as far
/// as it takes to clear the edge whenever that is more.
DeathCard deathCardLayout(double width, double height, double slide) {
    const double park =
        std::max(height * 0.6, height * 0.5 + kDeathCardBelow + kDeathParkClearance);
    const Vec2 flower{width * 0.5, height * 0.5 + (slide - 1.0) * park};

    DeathCard card;
    card.flower = flower;
    card.destroyedBy = {flower.x, flower.y + kDeathDestroyedByY};
    card.killer = {flower.x, flower.y + kDeathKillerY};
    card.continueBox = {flower.x - kDeathContinueWidth * 0.5,
                        flower.y + kDeathContinueY - kDeathContinueHeight * 0.5,
                        kDeathContinueWidth, kDeathContinueHeight};
    card.closeBox = {flower.x - kDeathCloseWidth * 0.5,
                     flower.y + kDeathCloseY - kDeathCloseHeight * 0.5, kDeathCloseWidth,
                     kDeathCloseHeight};
    return card;
}

/// The reference's DeadFlowerIcon: the corpse's face with the active row of
/// the loadout laid round it. One icon per slot, whatever the petal's count,
/// at the size a tile draws it. Equipment -- a zero-count petal, the antennae
/// or a third eye -- is not a seat in the ring: it is worn, as on the corpse.
void drawDeathFlower(Canvas& canvas, const WorldRenderer& renderer, const SpriteCache& sprites,
                     const Profile& profile, bool linked, Vec2 centre, double time) {
    const auto& loadout = profile.loadout;
    struct Seat {
        std::uint16_t petal;
        Rarity rarity;
    };
    std::vector<Seat> ring;
    std::uint16_t equipFlags = EquipNone;
    const std::size_t active =
        std::min(loadout.size(), static_cast<std::size_t>(kLoadoutActiveSlots));
    for (std::size_t i = 0; i < active; ++i) {
        const Profile::Slot& slot = loadout[i];
        if (slot.empty() || slot.petalIndex >= content().petalCount()) continue;
        const PetalConfig& config = content().petal(slot.petalIndex);
        if (config.count > 0 && !config.hidden) ring.push_back({mimicArt(profile, static_cast<int>(i), slot.petalIndex, linked), slot.rarity});
        equipFlags |= config.equipFlags;
    }

    canvas.save();
    canvas.translate(static_cast<float>(centre.x), static_cast<float>(centre.y));
    canvas.scale(static_cast<float>(kDeathFlowerScale), static_cast<float>(kDeathFlowerScale));
    const auto paintSeats = [&](bool front) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const double angle =
                kTau * static_cast<double>(i) / static_cast<double>(ring.size()) +
                kDeathRingPhase;
            const double y = std::sin(angle) * kDeathRingY;
            if ((y > 0.0) != front) continue;
            const PetalStats stats = content().petalStats(ring[i].petal, ring[i].rarity);
            drawPetalCluster(canvas, sprites, ring[i].petal, ring[i].rarity, stats.size, 1,
                             std::cos(angle) * kDeathRingX, y, kDeathIconMaxDiameter, time);
        }
    };
    paintSeats(false);
    canvas.save();
    canvas.rotate(static_cast<float>(kDeathFlowerTilt));
    renderer.drawDeadFlower(canvas, equipFlags, kDeathFlowerMouth, time);
    canvas.restore();
    paintSeats(true);
    canvas.restore();
}

} // namespace

void App::sendInputFrame(double dt) {
    net::InputFrame input;

    // What the camera actually draws, in world units rather than pixels: the
    // render scales by userZoom, so zooming out shows more world through the
    // same window and the server has to widen what it streams to match. It
    // rides every frame, including the menu-open one below, so a resize or a
    // wheel zoom takes effect on the next tick rather than at the next join.
    // A saturated axis asks the server for the largest authorized viewport
    // when the camera can show more than fits in the wire's uint16.
    const double zoom = camera_.zoom() > 1e-6 ? camera_.zoom() : 1.0;
    input.viewportWidth = static_cast<std::uint16_t>(
        std::min(65535.0, std::round(window_.width() / zoom)));
    input.viewportHeight = static_cast<std::uint16_t>(
        std::min(65535.0, std::round(window_.height() / zoom)));

    // An open menu owns the POINTER, and only the pointer. Steering toward a
    // cursor that is over a panel to drag an item around would send the flower
    // running at whatever slot the hand happened to stop on, so the cursor half
    // -- and the mouse buttons with it -- goes quiet while a panel is up. The
    // movement keys are not the menu's to take: they aim at nothing, cost the
    // open panel nothing, and being frozen in place with the inventory up is
    // how a player gets eaten. They still stop for the one thing that really is
    // typing -- a focused field, which keyboardCaptured() answers for below.
    const bool menuOpen = menus_.anyOpen() || minimapExpanded_ || minimapControlUsed_ || hudPanelControlUsed_;

    // Movement follows the cursor, which is the control scheme this game is
    // built around: the flower runs toward the pointer, at a speed set by how
    // far away it is. The movement keys are offered as an alternative rather
    // than a supplement, and win when held so the two cannot fight -- and
    // "Use Mouse Controls", which the movement toggle hotkey changes, is what says
    // whether the cursor half is there at all. The arrows are not a binding:
    // the reference reads them beside whatever the four keys are bound to.
    const ClientSettings& settings = menus_.settings();
    input.rotationStep = static_cast<std::uint8_t>(settings.rotationStep);
    if (settings.render.hideOtherPetals) input.flags |= net::InputHideForeignPetals;
    if (settings.render.hideOtherPets) input.flags |= net::InputHideForeignPets;
    if (settings.hideOutsideSquad) input.flags |= net::InputHideOutsideSquad;
    Vec2 keyboard{0, 0};
    // A typed key is a character, not a direction. The reference's key handler
    // returns before it records anything once an <input> has focus, so while
    // the chat line -- or a panel's own field -- is taking keystrokes, none of
    // them reach the movement set. The cursor half keeps working: only the
    // keyboard half goes quiet.
    if (!keyboardCaptured()) {
        if (boundKeyDown(window_, settings.controlKey(ControlAction::MoveUp)) ||
            window_.keyDown(Key::Up)) {
            keyboard.y -= 1;
        }
        if (boundKeyDown(window_, settings.controlKey(ControlAction::MoveDown)) ||
            window_.keyDown(Key::Down)) {
            keyboard.y += 1;
        }
        if (boundKeyDown(window_, settings.controlKey(ControlAction::MoveLeft)) ||
            window_.keyDown(Key::Left)) {
            keyboard.x -= 1;
        }
        if (boundKeyDown(window_, settings.controlKey(ControlAction::MoveRight)) ||
            window_.keyDown(Key::Right)) {
            keyboard.x += 1;
        }
    }

    const Vec2 cursorWorld = camera_.screenToWorld({window_.mouseX(), window_.mouseY()});
    const Vec2 toCursor = cursorWorld - net_.view().selfDrawnPosition();

    // The on-screen stick, when there is one. It REPLACES the cursor half
    // rather than joining it: with touch controls up the pointer is wherever
    // the last tap landed, and letting that steer would send the flower
    // running at whatever was last pressed for as long as nobody tapped
    // anywhere else.
    const bool touchControls = touchControlsVisible();
    ui::MobileControls::Stick stick;
    const bool stickPushed = touchControls && mobile_.stick(stick);
    if (!stickPushed && (touchControls || menuOpen || !window_.pointerInside())) {
        input.flags |= net::InputNoPetPointer;
    }

    if (keyboard.lengthSq() > 0) {
        const Vec2 direction = keyboard.normalized();
        input.moveAngle = direction.angle();
        input.moveStrength = 1.0;
        input.flags |= net::InputPetMoveDirection;
    } else if (stickPushed) {
        // The stick already filters its centre before exposing a magnitude.
        input.moveAngle = stick.direction.angle();
        input.moveStrength = stick.magnitude;
        input.flags |= net::InputPetMoveDirection;
    } else if (settings.useMouseControls && window_.pointerInside() && !touchControls && !menuOpen) {
        const double distance = toCursor.length();
        input.moveAngle = distance > 1e-6 ? toCursor.angle() : 0.0;
        input.moveStrength = cursorMoveStrength(distance);
    } else {
        // Standing still is a decision, not a gap: with the cursor half off,
        // a frame with no key held has to say "no movement" rather than leave
        // the last angle to be read as one.
        input.moveAngle = 0.0;
        input.moveStrength = 0.0;
    }

    input.moveStrength *= settings.movementPercent / 100.0;

    // Aim follows the cursor, even under keyboard movement: where the petals
    // point and where you walk are separate decisions. A thumb cannot make
    // that second decision -- there is no second pointer to make it with --
    // so a pushed stick aims as well as moves, and a centred one leaves the
    // aim where it last was rather than snapping it to a stale tap.
    //
    // The distance rides with the angle, for a worn cursor's pets. A stick has
    // no distance of its own, so it reaches as far as the cursor law it moves
    // by: full deflection is kFullSpeedCursorDistance ahead of the flower.
    const auto aimDistance = [](double distance) {
        return static_cast<std::uint16_t>(std::clamp(std::round(distance), 0.0, 65535.0));
    };
    if (stickPushed) {
        input.aimAngle = stick.direction.angle();
        input.aimDistance = aimDistance(stick.magnitude * kFullSpeedCursorDistance);
    }
    // A pointer parked on an open panel is not an aim, for the same reason it
    // is not a heading: hold the last one rather than pointing the petals at
    // whichever slot the hand stopped over.
    else if (menuOpen) {
        input.aimAngle = lastAimAngle_;
        input.aimDistance = lastAimDistance_;
    } else if (!touchControls) {
        input.aimAngle = toCursor.lengthSq() > 1e-12 ? toCursor.angle() : 0.0;
        input.aimDistance = aimDistance(toCursor.length());
    } else {
        input.aimAngle = lastAimAngle_;
        input.aimDistance = lastAimDistance_;
    }
    lastAimAngle_ = input.aimAngle;
    lastAimDistance_ = input.aimDistance;

    const Vec2 pointer{window_.mouseX(), window_.mouseY()};
    // A press that landed on a line of chat is a text selection, not a swing.
    // Checked against the PREVIOUS frame's runs because this pass runs before
    // anything has been painted, and only on the press itself -- a hover that
    // blocked the attack would make the whole lower-left corner unshootable.
    ui::TextSelect& selectable = ui::TextSelect::instance();
    const bool textDrag = selectable.dragging() ||
                          (window_.mousePressed(MouseButton::Left) &&
                           selectable.overTextLastFrame(pointer));
    bool attackHeld = false;
    bool defendHeld = false;
    // Panels consume presses, but persistent inverted combat remains active.
    const bool desktopCombat = !chatOpen_ && !menuOpen && !textDrag &&
                               !menus_.capturesMouse(pointer) &&
                               !onlineRosterScroll_.thumbGrab &&
                               !(onlineRosterScroll_.maxOffset() > 0.0 &&
                                 onlineRosterBox_.contains(pointer) &&
                                 pointer.x >= onlineRosterBox_.right() - ui::kListScrollbarGutter - 1.0) &&
                               !tutorial_.capturesMouse(pointer);
    if (desktopCombat) {
        if (window_.mouseDown(MouseButton::Left) ||
            boundKeyDown(window_, settings.controlKey(ControlAction::ExtendPetals))) {
            attackHeld = true;
        }
        if (window_.mouseDown(MouseButton::Right) ||
            boundKeyDown(window_, settings.controlKey(ControlAction::RetractPetals))) {
            defendHeld = true;
        }
    }
    if (touchControls) {
        if (mobile_.attackPressed()) attackHeld = true;
        if (mobile_.retractPressed()) defendHeld = true;
    }
    {
        // AshFlor invert: hold = idle/cancel, release = always attack/defend.
        if (settings.invertAttack ? !attackHeld : attackHeld) {
            input.flags |= net::InputAttack;
        }
        if (settings.invertDefend ? !defendHeld : defendHeld) {
            input.flags |= net::InputDefend;
        }
    }

    const double now = renderClockMillis();
    net_.view().previewLocalControl(input, net_.terrain(), now, dt);
    inputAccumulator_ += dt;
    if (!shouldSendGameplayInput(input, lastSentInput_, inputAccumulator_, now - lastInputSentMillis_)) return;
    input.sequence = ++inputSequence_;
    if (!net_.sendInput(input)) return;
    inputAccumulator_ = gameplayHeartbeatAfterSend(inputAccumulator_);
    lastSentInput_ = input;
    lastInputSentMillis_ = now;
}

void App::updatePlaying(double dt) {
    updateMinimapControls();
    const auto endPinch = [&] {
        if (pinchDistance_ > 0.0) menus_.settings().settingsDirty = true;
        pinchDistance_ = 0.0;
    };
    if (menus_.anyOpen() || minimapExpanded_ || minimapControlUsed_ || hudPanelControlUsed_ || chatOpen_) {
        zoomTouches_.clear();
        endPinch();
    } else {
        for (const TouchEvent& event : window_.touchEvents()) {
            const auto& point = event.point;
            const auto touch = std::find_if(zoomTouches_.begin(), zoomTouches_.end(),
                [&](const TouchPoint& live) { return live.id == point.id; });
            switch (event.phase) {
            case TouchPhase::Began:
                if (!menus_.capturesMouse({point.x, point.y}) &&
                    !tutorial_.capturesMouse({point.x, point.y}) &&
                    (!touchControlsVisible() || !mobile_.hits(point.x, point.y))) {
                    zoomTouches_.push_back(point);
                }
                endPinch();
                break;
            case TouchPhase::Moved:
                if (touch != zoomTouches_.end()) *touch = point;
                break;
            case TouchPhase::Ended:
                if (touch != zoomTouches_.end()) zoomTouches_.erase(touch);
                endPinch();
                break;
            }
        }
        if (window_.touches().size() == 2 && zoomTouches_.size() == 2) {
            const auto& a = zoomTouches_[0];
            const auto& b = zoomTouches_[1];
            const double span = std::max(8.0f, std::hypot(a.x - b.x, a.y - b.y));
            auto& zoom = menus_.settings().zoom;
            if (pinchDistance_ > 0.0) zoom = clamp(zoom * span / pinchDistance_, kMinZoom, kMaxZoom);
            pinchDistance_ = span;
        } else {
            endPinch();
        }
    }
    // Mobile R: tap swaps rows; long-press arms a sticky L preset bank (stays
    // after release for one-finger load/save). Applied before handleKeys so a
    // same-frame drawLoadoutBar sees the pending swap / bank the way a real
    // R / L key would.
    if (touchControlsVisible()) {
        menus_.noteMobileLoadoutGestures(mobile_.consumeSwapRowsTap(),
                                         mobile_.presetsHeld(), mobile_.consumePresetTap());
    }

    // Chat swallows the keyboard while open, or typing would also drive the
    // flower and trip every hotkey.
    if (!minimapExpanded_ && !minimapControlUsed_) {
        if (chatOpen_ && !menus_.wantsText()) {
            editChatLine();
        } else {
            // The menus get first refusal on the keyboard: a hotkey they claim is
            // not also a chat key. Escape is one of theirs now -- it opens the
            // settings panel and no longer leaves the game, which is the red exit
            // button in the top strip's job alone.
            const bool consumed = menus_.handleKeys(window_, net_);
            // A focused menu field owns Enter as well as printable input.
            // handleKeys() declines those keys for its field; that is not a
            // second chance for chat to open and consume the same input.
            if (!consumed && !menus_.wantsText()) {
                if (window_.keyPressed(Key::Slash) && !window_.ctrlHeld() && !window_.shiftHeld()) {
                    chatOpen_ = true;
                    chatDraft_ = "/";
                    chatField_.focusAtEnd(chatDraft_, timeSeconds_);
                } else if (boundKeyPressed(window_, menus_.settings().controlKey(ControlAction::Chat)) ||
                           pressedChatBox()) {
                    chatOpen_ = true;
                }
            }
        }
    }

    // Sample controls every rendered frame. Send button and direction changes
    // promptly, with the normal 20 Hz heartbeat and no catch-up burst.
    sendInputFrame(dt);

    // The wheel zooms the camera unless a panel -- or the tutorial box, which
    // is a DOM element and eats the event before the canvas -- is over it, and
    // unless the transcript took it to read back through itself.
    if (!minimapExpanded_ && !minimapControlUsed_ && !scrollChat() && !scrollOnlineRoster() &&
        !menus_.capturesMouse({window_.mouseX(), window_.mouseY()}) &&
        !tutorial_.capturesMouse({window_.mouseX(), window_.mouseY()})) {
        menus_.settings().zoom =
            clamp(menus_.settings().zoom + window_.wheelDelta() * 0.05, kMinZoom, kMaxZoom);
    }
}

namespace {

Rect closedDeathRespawnBox(double width, double height) {
    const double buttonWidth = std::min(184.0, width);
    return {(width - buttonWidth) * 0.5, height * 0.5 - 24.0, buttonWidth, 48.0};
}

} // namespace

void App::updateDead(double dt) {
    (void)dt;
    // The transcript keeps drawing over the dimmed world, so it keeps
    // scrolling. There is no camera zoom to lose the wheel to here, so nothing
    // hangs on the answer.
    scrollChat();
    // Keep focus for the entire frame, even when Enter closes chat.
    const bool keyboardTaken = chatOpen_ || menus_.wantsText() || window_.ctrlHeld() ||
                               minimapExpanded_ || minimapControlUsed_;
    if (chatOpen_ && !menus_.wantsText()) {
        editChatLine();
    } else if (!menus_.wantsText() && (pressedChatBox() || window_.keyPressed(Key::Enter))) {
        chatOpen_ = true;
    }
    const bool k = window_.keyDown(Key::K), l = window_.keyDown(Key::L);
    const bool blocked = keyboardTaken || chatOpen_;
    const auto panel = deadMenuShortcut(menus_.settings(), blocked || k || l,
        [&](Key key) { return boundKeyPressed(window_, key); });
    if (panel != MenuId::None) menus_.toggle(panel);
    const int preset = deadPresetShortcut(blocked || menus_.anyOpen() || !net_.haveSession() || !net_.dead(), k, l,
        [&](int i) { return window_.keyPressed(kLoadoutKeys[i]); });
    if (preset >= 0) {
        const auto& slots = net_.profile().presets[preset];
        // Loading an unsaved preset normally clears the bar. Avoid doing so
        // under the death overlay, where the player cannot see the slots.
        if (std::any_of(slots.begin(), slots.end(), [](const auto& slot) { return !slot.empty(); }))
            net_.loadLoadoutPreset(preset, menus_.settings().rotationStep);
    }
    const bool pressed=window_.mousePressed(MouseButton::Left);
    const bool down=window_.mouseDown(MouseButton::Left);
    const Vec2 mouse{window_.mouseX(), window_.mouseY()};
    const bool covered=menus_.capturesMouse(mouse) || tutorial_.capturesMouse(mouse);
    const DeathCard card = deathCardLayout(window_.width(), window_.height(), deathCardSlide_);
    const bool inside=deathCardVisible_ ? hit(card.continueBox, mouse) :
        deathCardSlide_ <= 0.01 && !menus_.anyOpen() && !minimapExpanded_ &&
        !minimapControlUsed_ && hit(closedDeathRespawnBox(window_.width(), window_.height()), mouse);
    if (respawnPress_.accept(timeSeconds_,pressed,down,inside && !covered)) {
        net_.requestRespawn();
        return;
    }
    if (!pressed || covered || !deathCardVisible_ || inside) return;
    // Close takes the card away -- it slides back up the way it came -- and
    // the world's dim fades out with it. The player stays dead, and the HUD
    // and the minimap keep drawing behind where it was.
    if (hit(card.closeBox, mouse)) deathCardVisible_ = false;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void App::drawDeathCard(Canvas& canvas, double time) {
    // No scrim of its own. The death dim is a wash over the WORLD alone,
    // painted long before this -- see the call in frame() -- and the card is
    // one of the things that stays at full brightness over it.
    const DeathCard card = deathCardLayout(canvas.width(), canvas.height(), deathCardSlide_);
    const Vec2 mouse{window_.mouseX(), window_.mouseY()};

    // Bold white with the ordinary 0.12-of-size outline. No hint line under
    // the buttons: Continue is a click, with no key behind it.
    TextStyle line;
    line.align = Align::Centre;
    line.size = kDeathDestroyedBySize;
    text(canvas, tr(Msg::YouWereDestroyedBy), card.destroyedBy.x, card.destroyedBy.y, line);

    line.size = kDeathKillerSize;
    const std::string killer = localizeKillerLabel(net_.killerName());
    text(canvas, killer, card.killer.x, card.killer.y, line);

    drawDeathFlower(canvas, renderer_, sprites_, net_.profile(), menus_.settings().showLinkedLoadoutArt, card.flower, time);

    const bool pressing = window_.mouseDown(MouseButton::Left);
    const bool overContinue = hit(card.continueBox, mouse);
    ButtonStyle continueStyle;
    continueStyle.fill = kDeathContinueFill;
    continueStyle.outlineWidth = kDeathContinueRim;
    continueStyle.radius = kDeathContinueRadius;
    continueStyle.textSize = kDeathContinueTextSize;
    button(canvas, card.continueBox, respawnPress_.confirm ? trEnZh("Hold 0.5s", "按住0.5秒") : tipContinue(), overContinue, overContinue && pressing,
           continueStyle);

    const bool overClose = hit(card.closeBox, mouse);
    ButtonStyle closeStyle;
    closeStyle.fill = kDeathCloseFill;
    closeStyle.outlineWidth = kDeathCloseRim;
    closeStyle.radius = kDeathCloseRadius;
    closeStyle.textSize = kDeathCloseTextSize;
    button(canvas, card.closeBox, tr(Msg::Close), overClose, overClose && pressing, closeStyle);
}

void App::drawClosedDeathRespawn(Canvas& canvas) {
    const Rect box = closedDeathRespawnBox(canvas.width(), canvas.height());
    const bool hover = hit(box, {window_.mouseX(), window_.mouseY()});
    ButtonStyle style;
    style.fill = kDeathContinueFill;
    style.outlineWidth = kDeathContinueRim;
    style.radius = kDeathContinueRadius;
    style.textSize = 14.0;
    button(canvas, box, respawnPress_.confirm ? trEnZh("Hold 0.5s", "按住0.5秒") : trEnZh("Respawn here", "原地复活"), hover,
           hover && window_.mouseDown(MouseButton::Left), style);
}

namespace {

/// The "Collected this run" panel, measured off the same screenshot as the
/// card: a 4-wide grid of 50-unit tiles on a 60 pitch, 30 in from either side
/// of a panel black at 0.55, its corner where the minimap's is. A short last
/// row is centred, as the screenshot centres its two.
constexpr int kRunLootColumns = 4;
constexpr double kRunLootTile = 50.0;
constexpr double kRunLootPitch = 60.0;
constexpr double kRunLootSide = 30.0;
constexpr double kRunLootMargin = 10.0;
constexpr double kRunLootTitleY = 33.0;   ///< middle of the title, from the panel top
constexpr double kRunLootTitleSize = 24.0;
constexpr double kRunLootGridY = 65.0;    ///< top of the first row, from the panel top
constexpr double kRunLootBottom = 20.0;
constexpr double kRunLootRadius = 6.0;
constexpr double kRunLootShade = 0.55;
/// Keep the collection panel above the loadout bar.
constexpr double kRunLootFloor = 260.0;

} // namespace

void App::drawRunLoot(Canvas& canvas, double time) {
    if (net_.runLoot().empty()) return;

    // Rarest first, then by name -- the screenshot's order.
    auto shown = net_.runLoot();
    std::sort(shown.begin(), shown.end(), [](const Profile::Stack& a, const Profile::Stack& b) {
        if (a.rarity != b.rarity) return rarityIndex(a.rarity) > rarityIndex(b.rarity);
        if (a.count != b.count) return a.count > b.count;
        const std::string& an = content().petal(a.petalIndex).name;
        const std::string& bn = content().petal(b.petalIndex).name;
        if (an != bn) return an < bn;
        return a.petalIndex < b.petalIndex;
    });

    const double width = kRunLootSide * 2.0 + kRunLootTile * kRunLootColumns +
                         (kRunLootPitch - kRunLootTile) * (kRunLootColumns - 1);
    const double left = canvas.width() - kRunLootMargin - width;
    const double top = kRunLootMargin;
    const int fitRows = std::max(
        1, static_cast<int>((canvas.height() - kRunLootFloor - top - kRunLootGridY +
                             (kRunLootPitch - kRunLootTile)) / kRunLootPitch));
    const int wantRows = (static_cast<int>(shown.size()) + kRunLootColumns - 1) / kRunLootColumns;
    const int rows = std::min(wantRows, fitRows);
    const double height = kRunLootGridY + rows * kRunLootPitch -
                          (kRunLootPitch - kRunLootTile) + kRunLootBottom;

    const Rect panel{left, top, width, height};
    const Vec2 pointer{window_.mouseX(), window_.mouseY()};
    if (net_.dead() && deathCardVisible_ && !menus_.anyOpen() && wantRows > rows) {
        if (panel.contains(pointer)) deathLootFirstRow_ -= window_.wheelDelta();
        deathLootFirstRow_ -= touchScroll(window_, panel, true) / kRunLootPitch;
    }
    deathLootFirstRow_ = std::clamp(deathLootFirstRow_, 0.0, static_cast<double>(wantRows - rows));
    const int firstVisibleRow = static_cast<int>(deathLootFirstRow_);

    // Fades with the card's slide, so it leaves with it on Close.
    canvas.setGlobalAlpha(static_cast<float>(std::clamp(deathCardSlide_, 0.0, 1.0)));
    setFill(canvas, 0x000000u, kRunLootShade);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(left), static_cast<float>(top),
                     static_cast<float>(width), static_cast<float>(height),
                     static_cast<float>(kRunLootRadius));
    canvas.fill();

    TextStyle title;
    title.size = kRunLootTitleSize;
    title.align = Align::Centre;
    text(canvas, tr(Msg::CollectedThisRun), left + width * 0.5, top + kRunLootTitleY, title);

    if (wantRows > rows) {
        title.size = 13;
        text(canvas, std::to_string(firstVisibleRow + 1) + "-" +
             std::to_string(firstVisibleRow + rows) + " / " + std::to_string(wantRows),
             left + width * 0.5, top + kRunLootGridY - 11, title);
    }
    std::vector<Rect> cells;
    cells.reserve(rows * kRunLootColumns);
    for (int row = 0; row < rows; ++row) {
        const int first = (firstVisibleRow + row) * kRunLootColumns;
        const int inRow = std::min(kRunLootColumns, static_cast<int>(shown.size()) - first);
        const double rowWidth = kRunLootTile * inRow + (kRunLootPitch - kRunLootTile) * (inRow - 1);
        const double rowLeft = left + (width - rowWidth) * 0.5;
        const double rowTop = top + kRunLootGridY + row * kRunLootPitch;
        for (int i = 0; i < inRow; ++i) {
            const auto& loot = shown[static_cast<std::size_t>(first + i)];
            ItemTile tile;
            tile.petalIndex = loot.petalIndex;
            tile.rarity = loot.rarity;
            if (loot.count > 1) tile.badge = "x" + stackCountText(loot.count);
            tile.timeSeconds = time;
            cells.push_back({rowLeft + i * kRunLootPitch, rowTop, kRunLootTile, kRunLootTile});
            drawItemTile(canvas, sprites_, cells.back(), tile);
        }
    }
    canvas.setGlobalAlpha(1.0f);
    if (!net_.dead()) return;
    const int offset = firstVisibleRow * kRunLootColumns;
    const auto hit = [&](Vec2 pos) { return deathLootHit(cells, pos, offset); };
    const auto& pan = window_.touchPan();
    const bool held = deathLootInspect_.touch(window_, time, hit,
        pan.active && panel.contains({pan.originX, pan.originY}));
    const int index = held ? deathLootInspect_.target : window_.pointerIsTouch() ? -1 : hit(pointer);
    if (index < offset || index >= offset + static_cast<int>(cells.size())) return;
    const auto& loot = shown[index];
    const auto& profile = net_.profile();
    const double reload = profile.skills.reloadScale() *
        (1.0 - barReloadCut(content(), [&](int i) { return profile.equipped(content(), i); }, &profile.skills));
    auto lines = petalTooltipLines(loot.petalIndex, loot.rarity, profile.skills, reload);
    appendDnaLuckTooltip(lines, loot.petalIndex, net_);
    const Vec2 at = tooltipAnchor(cells[index - offset], measureTooltip(lines), canvas.width(), canvas.height());
    paintTooltip(canvas, at.x, at.y, lines);
}

void App::drawDisconnectBanner(Canvas& canvas) {
    // A strip across the very top, with the world and the HUD still drawing
    // underneath it. A dropped socket does not take the game off the screen.
    setFill(canvas, 0xC81E1Eu, 0.85);
    canvas.fillRect(0, 0, static_cast<float>(canvas.width()), 38.0f);

    TextStyle style;
    style.size = 16;
    style.align = Align::Centre;
    style.strokeWidth = 0;
    // Only promises the redial when there is one: a socket that was hung up
    // on deliberately is not coming back by itself.
    text(canvas,
         net_.reconnecting()
             ? trEnZh("Disconnected from server. Reconnecting...", "已与服务器断开，正在重新连接…")
             : trEnZh("Disconnected from server.", "已与服务器断开连接。"),
         canvas.width() * 0.5, 19.0, style);
}

bool App::connectionLost() const {
    // Both halves of a redial: the wait between attempts reports Failed, an
    // attempt in flight reports Connecting. Testing only the first blinked
    // the banner out for the length of every try.
    return net_.status() == NetClient::Status::Failed || net_.reconnecting();
}

void App::drawMovementHelper(Canvas& canvas, Vec2 selfDrawn) {
    // AshFlor Rendering.cc antenna: thin ray from the flower toward the
    // cursor. Default on; skipped for touch HUD (no meaningful second pointer).
    const auto& settings = menus_.settings();
    if (!settings.movementHelper || !settings.useMouseControls) return;
    if (touchControlsVisible()) return;
    if (!net_.selfPlaced()) return;
    if (screen_ != Screen::Playing && screen_ != Screen::Dead) return;

    const Vec2 tip{window_.mouseX(), window_.mouseY()};
    const Vec2 centre = renderer_.shakenCamera(camera_).worldToScreen(selfDrawn);
    const Vec2 delta = tip - centre;
    const double dist = delta.length();

    double radius = 25.0;
    const auto& entities = net_.view().entities();
    const auto it = entities.find(net_.view().self().netId);
    if (it != entities.end() && it->second.radius > 0.0) {
        radius = it->second.radius;
    }
    const double startR = (radius + 8.0) * camera_.zoom();
    if (dist <= startR + 4.0) return;

    const Vec2 dir = delta * (1.0 / dist);
    const Vec2 start = centre + dir * startR;
    const double ang = std::atan2(dir.y, dir.x);
    const double c = std::cos(ang);
    const double s = std::sin(ang);

    auto drawAntenna = [&](std::uint32_t rgb, double alpha, double lw, double head) {
        setStroke(canvas, rgb, alpha);
        canvas.setLineWidth(static_cast<float>(lw));
        canvas.setLineCap("round");
        canvas.setLineJoin("round");
        canvas.beginPath();
        canvas.moveTo(static_cast<float>(start.x), static_cast<float>(start.y));
        canvas.lineTo(static_cast<float>(tip.x), static_cast<float>(tip.y));
        const double bx = tip.x - c * head;
        const double by = tip.y - s * head;
        const double px = -s * head * 0.55;
        const double py = c * head * 0.55;
        canvas.moveTo(static_cast<float>(tip.x), static_cast<float>(tip.y));
        canvas.lineTo(static_cast<float>(bx + px), static_cast<float>(by + py));
        canvas.moveTo(static_cast<float>(tip.x), static_cast<float>(tip.y));
        canvas.lineTo(static_cast<float>(bx - px), static_cast<float>(by - py));
        canvas.stroke();
    };
    drawAntenna(0x000000u, 0.6, 3.5, 16.0);
    drawAntenna(0xCCCCCCu, 0.73, 2.2, 14.0);
}

} // namespace flix
