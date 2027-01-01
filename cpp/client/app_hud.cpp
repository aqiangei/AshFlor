#include "client/squad_portrait.h"
// The HUD: the flower's own corner, the squad's bars under it, the boss bars
// across the top, and an admin's announcement under those.
//
// While this client steers another player's flower (the admin dashboard's
// control), the snapshot's self block describes THAT flower, and so does the
// corner here: its name, its health, its level. That is the flower on the
// screen and under the controls, so it is the one to show. What describes
// this account instead is read from the profile -- the shop's balance, the
// talent card's numbers -- and the loadout bar, which would mix the two, is
// taken off the screen for the length of it (MenuSystem::drawLoadoutBar).
//
// The bar painters are the reason this file is worth reading. The XP bar is
// not a generic inset bar: it is drawn as non-overlapping rings punched out of
// one path, so that every pixel is blended with the world exactly once and the
// layer comes out flat rather than muddy (hudBar). The health bars -- the
// flower's own, a squadmate's, a boss's -- are rysteria_gardn's bar in the
// plates they always had, the one bar every health readout in the game shares
// (ui::healthBar), which keeps to the same rule under this layer's alpha.

#include "client/app.h"
#include "client/ui/menu_widgets.h"

#include <algorithm>
#include <limits>
#include <cmath>
#include <string>
#include <vector>

#include "client/ease.h"
#include "client/ui/content_i18n.h"
#include "client/ui/draw.h"
#include "client/ui/text.h"
#include "client/ui/text_input.h"
#include "shared/game/config.h"
#include "shared/game/drop_rates.h"

namespace flix {

using namespace flix::ui;

static const char* personalBossDamageCaption(Rarity rarity) {
    if (personalBossRewardRarity(rarity) == Rarity::Common) return nullptr;
    return trEnZh("0.5% max HP for personal roll", "最大生命的 0.5% · 个人高阶抽取");
}

namespace {

// Absolute pixel anchors, exactly as the reference's are. Nothing in this
// block is derived from the viewport or from the icon strip: the browser lays
// it out at fixed coordinates and never reflows it, so deriving it here would
// put it somewhere the reference never has it.
constexpr double kFlowerCentreX = 60.0;
/// The flower's ART radius, the space drawFlowerBody() is authored in. The
/// body's rim lands at 26.5/25 of it, so the drawn disc is 31.8 across the
/// middle -- which is what the reference's avatar measures.
constexpr double kHudFlowerRadius = 30.0;
/// The disc the layout has to clear, rim included.
constexpr double kHudFlowerBody = kHudFlowerRadius * (26.5 / 25.0);
constexpr double kHudBarWidth = 186.0;
constexpr double kHudBarHeight = 24.0;
constexpr double kHudBarX = kFlowerCentreX + 44.0;    // 104, clear of the flower's rim
constexpr double kHudHealthY = 98.0;
/// The avatar sits on the HEALTH bar's centre line, not between the two bars:
/// the XP bar is the narrower strip tucked under it.
constexpr double kFlowerCentreY = kHudHealthY + kHudBarHeight * 0.5;   // 110
constexpr double kHudXpWidth = 163.0;
constexpr double kHudXpHeight = 12.0;
/// Centred under the health bar rather than sharing its left edge.
constexpr double kHudXpX = kHudBarX + (kHudBarWidth - kHudXpWidth) * 0.5;
constexpr double kHudXpY = kHudHealthY + kHudBarHeight + 12.0;   // 134
/// The mana bar is NOT here. It stands in the slot the viewer's own health
/// bar used to occupy, under the flower itself -- WorldRenderer::drawSelfManaBar
/// -- which is why this block goes straight from the XP bar to the avatar.
/// How far the health bar's black plate stands out past its fill.
constexpr double kHudPlatePad = 6.0;
/// The plate runs back to the flower's CENTRE, so its rounded left cap is
/// hidden behind the disc and the bar meets the flower along a straight edge
/// with no crescent of background between them. Stopping it at the rim leaves
/// the cap's arc showing, which is a bar that floats beside the flower rather
/// than plugging into it.
constexpr double kHudPlateLeft = kHudBarX - kFlowerCentreX;
/// How far the XP bar's black plate stands out past its fill.
constexpr double kHudXpPad = 3.0;
/// The nameplate written across the health bar, and the level across the XP
/// bar under it.
constexpr double kHudNameSize = 22.0;
constexpr double kHudLevelSize = 14.0;

/// An admin's announcement (drawAdminAnnouncement), drawn as
/// rysteria_gardn's game messages ("Disconnected with code ...",
/// Client/Game.cc): one 16 px white line in an HContainer padded 5 on a
/// 0x40000000 plate rounded 5, centred with its top edge at y = 50. It
/// shows for gardn's 6 s round-end banner time, fading in over the first
/// 0.3 s and out over the last 0.6 s. The plate is as wide as its text.
constexpr double kAnnouncementSeconds = 6.0;
constexpr double kAnnouncementFadeInSeconds = 0.3;
constexpr double kAnnouncementFadeOutSeconds = 0.6;
/// The plate's top edge with nothing above it; under the boss bars when
/// there are some.
constexpr double kAnnouncementTop = 50.0;
constexpr double kAnnouncementGap = 12.0;
constexpr double kAnnouncementPad = 5.0;
constexpr double kAnnouncementTextSize = 16.0;
constexpr double kAnnouncementRadius = 5.0;
constexpr std::uint32_t kAnnouncementFill = 0x000000u;
constexpr double kAnnouncementFillAlpha = 64.0 / 255.0;

/// The reference's `formatNumber`: one decimal place and a suffix past a
/// thousand, and the exact integer while ALT is held.
std::string formatNumber(double value, bool raw) {
    return raw ? ui::formatWhole(value) : ui::formatCompact(value);
}

std::string formatPersonalBossDamage(double damage, double maxHealth) {
    const std::string amount = formatCompact(damage);
    if (!std::isfinite(maxHealth) || maxHealth <= 0.0) return amount;
    const double percent = damage / maxHealth * 100.0;
    if (!std::isfinite(percent)) return amount;
    if (percent > 0.0 && percent < 0.01) return amount + " (<0.01%)";
    // Truncate so damage just below the personal roll threshold reads below it.
    return amount + " (" + fixedDecimals(std::floor(percent * 100.0) / 100.0, 2) + "%)";
}

/// The XP bar: an oversized black pill with the fill sitting flush inside it.
///
/// Deliberately not a generic inset bar (the old ui::bar, since removed as
/// unused), which insets the fill by its own outline width and clamps the
/// fraction to the bar; the reference does neither, so a bar that is somehow
/// over-full overhangs its plate there and has to here, and a one-pixel
/// sliver of XP still shows as a rounded cap.
/// The plate is punched out where the fill covers it rather than drawn whole
/// and painted over. Under the HUD's layer alpha those are NOT the same
/// picture: a fill laid over a plate that is already blended with the world
/// blends with the PLATE as well and comes out muddy, which is what a bar
/// drawn the obvious way looks like once it is see-through. Nothing in this
/// painter overlaps anything else, so every pixel is blended with the world
/// exactly once -- the flattened layer the reference composites.
void hudBar(Canvas& canvas, double x, double y, double w, double h, double fillWidth,
            std::uint32_t colour, double pad = 2.0) {
    const float radius = static_cast<float>(h * 0.5);
    // The hole is clamped to the plate; an over-full bar still overhangs it,
    // and the overhang is simply outside the shape being punched.
    const double hole = clamp(fillWidth, 0.0, w);

    Path2D plate;
    plate.roundRect(static_cast<float>(x - pad), static_cast<float>(y - pad),
                    static_cast<float>(w + pad * 2.0), static_cast<float>(h + pad * 2.0),
                    static_cast<float>(radius + pad));
    if (hole > 0) {
        plate.roundRect(static_cast<float>(x), static_cast<float>(y),
                        static_cast<float>(hole), static_cast<float>(h), radius);
    }
    setFill(canvas, kInk);
    canvas.fill(plate, hole > 0 ? "evenodd" : "nonzero");

    if (fillWidth <= 0) return;
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(x), static_cast<float>(y),
                     static_cast<float>(fillWidth), static_cast<float>(h), radius);
    setFill(canvas, colour);
    canvas.fill();
}

/// A flower's health bar in this block: rysteria's bar (ui::healthBar) along
/// the fill box (x, y, w, h), in an oversized black plate that runs back to
/// the avatar's centre (kHudPlateLeft).
///
/// `fill` is the colour of the health, which is what invulnerability tints;
/// the shield line is always white.
void flowerBar(Canvas& canvas, double x, double y, double w, double h, const HealthBarEase& ease,
               std::uint32_t fill, double scale) {
    const double pad = kHudPlatePad * scale;
    const double left = kHudPlateLeft * scale;
    HealthBar bar;
    bar.x = x;
    bar.y = y;
    bar.width = w;
    bar.height = h;
    bar.plateX = x - left;
    bar.plateY = y - pad;
    bar.plateWidth = w + left + pad;
    bar.plateHeight = h + pad * 2.0;
    bar.plateRadius = h * 0.5 + pad;
    bar.plateColour = kInk;
    bar.health = ease.health;
    bar.lag = ease.lag;
    bar.shield = ease.shield;
    bar.fill = fill;
    healthBar(canvas, bar);
}

/// The white pointer that rides on a ring around a squadmate's avatar, aimed
/// at where that flower actually is. `angle` is the bearing from the viewer.
void squadArrow(Canvas& canvas, double centreX, double centreY, double angle, double scale) {
    const double ring = 42.0 * scale;
    const double length = 20.0 * scale;
    const double width = 16.0 * scale;

    canvas.save();
    canvas.translate(static_cast<float>(centreX + std::cos(angle) * ring),
                     static_cast<float>(centreY + std::sin(angle) * ring));
    canvas.rotate(static_cast<float>(angle));
    canvas.beginPath();
    canvas.moveTo(static_cast<float>(length * 0.5), 0);
    canvas.lineTo(static_cast<float>(-length * 0.5), static_cast<float>(-width * 0.5));
    canvas.lineTo(static_cast<float>(-length * 0.5), static_cast<float>(width * 0.5));
    canvas.closePath();
    setFill(canvas, kPaper);
    canvas.fill();
    setStroke(canvas, kInk);
    canvas.setLineWidth(static_cast<float>(3.0 * scale));
    canvas.setLineJoin("round");
    canvas.stroke();
    canvas.restore();
}

/// The reference's `drawFlower` with its default face, in a space whose origin
/// is the flower's centre.
///
/// Only the fallback: the plain yellow face drawHudFlower draws when the
/// flower's body is not in the stream -- a squadmate between a death and a
/// respawn, or the frames before the first snapshot. The avatar proper is the
/// body itself, drawn by the world's own painter
/// (WorldRenderer::drawFlowerBody). With no body there is no colour, face,
/// skin or equipment to show, which is why this takes nothing but a colour
/// and the face's numbers.
void drawFlowerFace(Canvas& canvas, std::uint32_t colour, double radius, double eyeX,
                    double eyeY, double mouth) {
    setFill(canvas, shade(colour, 0.8));
    canvas.fillCircle(0, 0, static_cast<float>(radius * (26.5 / 25.0)));
    setFill(canvas, colour);
    canvas.fillCircle(0, 0, static_cast<float>(radius * (23.5 / 25.0)));

    canvas.save();
    // The face is authored against a radius-25 flower; everything below is in
    // that space, which is why the eye and mouth numbers can be the
    // reference's own literals.
    const float scale = static_cast<float>(radius / 25.0);
    canvas.scale(scale, scale);

    // The eye whites are filled, then used as the clip for the pupils AND for
    // their own outline, so only the inner half of that outline survives --
    // which is what gives the eye its heavy upper lid.
    Path2D eyes;
    eyes.ellipse(-7.0f, -4.8f, 3.2f, 6.5f, 0, 0, static_cast<float>(kTau));
    eyes.moveTo(10.2f, -4.8f);
    eyes.ellipse(7.0f, -4.8f, 3.2f, 6.5f, 0, 0, static_cast<float>(kTau));
    canvas.save();
    setFill(canvas, kInk);
    canvas.fill(eyes);
    canvas.clip(eyes);
    setFill(canvas, kPaper);
    canvas.beginPath();
    canvas.arc(static_cast<float>(-7.0 + eyeX), static_cast<float>(-4.8 + eyeY), 3.0f, 0,
               static_cast<float>(kTau));
    canvas.fill();
    canvas.beginPath();
    canvas.arc(static_cast<float>(7.0 + eyeX), static_cast<float>(-4.8 + eyeY), 3.0f, 0,
               static_cast<float>(kTau));
    canvas.fill();
    canvas.setLineWidth(1.0f);
    setStroke(canvas, kInk);
    canvas.stroke(eyes);
    canvas.restore();

    canvas.save();
    setStroke(canvas, 0x222222u);
    canvas.setLineWidth(1.5f);
    canvas.setLineCap("round");
    canvas.beginPath();
    canvas.moveTo(-6.0f, 10.0f);
    canvas.quadraticCurveTo(0.0f, static_cast<float>(mouth), 6.0f, 10.0f);
    canvas.stroke();
    canvas.restore();

    canvas.restore();
}

} // namespace

void App::drawHud(Canvas& canvas, double time) {
    const SelfState& self = net_.view().self();
    const auto& view = net_.view();
    if (view.simulationPace() < net::kTicksPerSecond && self.netId != 0) {
        const bool chinese = ui::language() == ui::Language::Zh;
        const auto flags = view.localCombatInput();
        std::string notice = chinese ? "慢速保护 " : "Slow protection ";
        notice += std::to_string(view.simulationPace() * 100 / net::kTicksPerSecond) + "%";
        if (flags & net::InputAttack) notice += chinese ? " · 攻击" : " · Attack";
        if (flags & net::InputDefend) notice += chinese ? " · 防御" : " · Defend";
        TextStyle protection;
        protection.size = 16;
        protection.align = Align::Centre;
        protection.fill = 0xFFF3B0;
        text(canvas, notice, canvas.width() * 0.5, 64.0, protection);
        const float centre = static_cast<float>(canvas.width() * 0.5);
        setFill(canvas, flags & net::InputAttack ? 0xFFCA58u : 0x253248u);
        canvas.fillRect(centre - 8.0f, 76.0f, 6.0f, 5.0f);
        setFill(canvas, flags & net::InputDefend ? 0x6BD8FFu : 0x253248u);
        canvas.fillRect(centre + 2.0f, 76.0f, 6.0f, 5.0f);
    }
    // altMode_ (ALT toggle) swaps abbreviated HUD numbers for exact values.
    const bool altHeld = altMode_ || menus_.settings().showExactValues;

    // Invulnerability rides in the replicated state bits of the player's own
    // body rather than in SelfState, so the flag is read back off the entity.
    bool invulnerable = false;
    const auto selfEntity = net_.view().entities().find(self.netId);
    if (selfEntity != net_.view().entities().end()) {
        invulnerable = (selfEntity->second.state & net::StateInvulnerable) != 0;
    }
    if (wasInvulnerable_ && !invulnerable) invulEndedAt_ = time;
    wasInvulnerable_ = invulnerable;

    std::uint32_t healthColour = kHealth;
    if (invulnerable) {
        healthColour = kInvulnerableHealth;
    } else if (invulEndedAt_ >= 0 && time - invulEndedAt_ < kInvulnerableFadeSeconds) {
        // Linear, per channel, and the in-world plate's own fade rather than a
        // copy of it. The reference eases this not at all, and a curve here
        // would be visible against an in-world bar that does not.
        healthColour = invulnerableFadeColor(time - invulEndedAt_);
    }

    // The whole block goes down as ONE see-through layer. Everything between
    // here and the restore -- plates, tracks, pills, names, avatars and every
    // squad row -- is drawn so that no two of its shapes overlap, which is
    // what lets a plain global alpha stand in for compositing the group.
    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(kHudLayerAlpha));

    // Both strings are written ACROSS their bar rather than beside it, which
    // is why they are centred on a middle baseline: the reference's HUD reads
    // the flower's name, not its hit points, and its level, not its XP.
    TextStyle label;
    label.size = kHudNameSize;
    label.align = Align::Centre;
    label.baseline = Baseline::Middle;

    const double health = std::max(0.0, self.health);
    // The view eases it from SelfState's exact health, with the shield off the
    // player's own body record -- the same field every other flower's bar reads.
    flowerBar(canvas, kHudBarX, kHudHealthY, kHudBarWidth, kHudBarHeight,
              net_.view().selfHealthBar(), healthColour, 1.0);
    // ALT is the only way to the exact figures now that the plate carries the
    // name: it is already what every other abbreviated number on this surface
    // answers to, so there is nowhere else a player would look for them.
    const std::string plate =
        altHeld
            ? formatNumber(std::round(health), true) + "/" + formatNumber(self.maxHealth, true)
            : (selfEntity != net_.view().entities().end() && !selfEntity->second.name.empty()
                   ? selfEntity->second.name
                   : std::string("Flower"));
    const auto nameStyle = !altHeld && selfEntity != net_.view().entities().end()
        ? playerLabelStyle(label, selfEntity->second.bestRarity) : label;
    text(canvas, plate, kHudBarX + kHudBarWidth * 0.5, kHudHealthY + kHudBarHeight * 0.5, nameStyle);

    const double manaOffset = self.maxMana > 0.0 ? 20.0 : 0.0;
    if (self.maxMana > 0.0) {
        const double y = kHudHealthY + kHudBarHeight + 10.0;
        hudBar(canvas, kHudXpX, y, kHudXpWidth, kHudXpHeight,
               clamp(self.mana / self.maxMana, 0.0, 1.0) * kHudXpWidth, kMana, kHudXpPad);
        auto manaLabel = label;manaLabel.size = kHudLevelSize;
        text(canvas, formatNumber(self.mana, true) + "/" + formatNumber(self.maxMana, true),
             kHudXpX + kHudXpWidth * 0.5, y + kHudXpHeight * 0.5, manaLabel);
    }
    const LevelProgress progress = levelFromTotalXp(self.totalXp);
    const Rect xpBar{kHudXpX, kHudXpY + manaOffset, kHudXpWidth, kHudXpHeight};
    const bool showExperience = altHeld ||
        (screen_ == Screen::Playing && !menus_.anyOpen() && !minimapExpanded_ &&
         window_.pointerInside() && !window_.pointerIsTouch() &&
         xpBar.contains({window_.mouseX(), window_.mouseY()}));
    hudBar(canvas, xpBar.x, xpBar.y, xpBar.w, xpBar.h,
           progress.xpForNext > 0 ? progress.xpIntoLevel / progress.xpForNext * kHudXpWidth : 0.0,
           kXpBar, kHudXpPad);
    TextStyle levelLabel = label;
    levelLabel.size = kHudLevelSize;
    const std::string levelText = std::string(trEnZh("Lvl ", "等级 ")) + std::to_string(progress.level);
    text(canvas,
         showExperience ? levelText + " - " +
                       formatNumber(progress.xpIntoLevel, true) + "/" +
                       formatNumber(progress.xpForNext, true)
                 : levelText,
         xpBar.x + xpBar.w * 0.5, xpBar.y + xpBar.h * 0.5, levelLabel);

    // The flower goes down LAST, so it covers the rounded left cap of the
    // health bar. Drawing it first would leave a black stub poking out of it.
    // No outline ring: the reference's avatar is the flower's own body, rim
    // and all, and a ring around it is not part of that picture.
    drawHudFlower(canvas, self.netId, kFlowerCentreX, kFlowerCentreY, kHudFlowerRadius, time);

    double hudBottom = std::max(kHudXpY + manaOffset + kHudXpHeight + kHudXpPad,
                                kFlowerCentreY + kHudFlowerBody);
    const bool chinese = ui::language() == ui::Language::Zh;
    const auto status = [&](double millis, const char* name, std::uint32_t color) {
        if (!(millis > 0.0)) return;
        const int tenths = static_cast<int>(std::ceil(millis / 100.0));
        const std::string caption = std::string(name) + "  " + std::to_string(tenths / 10) +
                                    "." + std::to_string(tenths % 10) + "s";
        TextStyle style = levelLabel;
        style.size = 13.0;
        style.align = Align::Left;
        style.fill = color;
        const double width = measure(caption, style.size) + 14.0;
        canvas.beginPath();
        canvas.roundRect(kHudXpX, hudBottom + 4.0, width, 18.0, 5.0);
        setFill(canvas, 0x25222B, 0.9);
        canvas.fill();
        text(canvas, caption, kHudXpX + 7.0, hudBottom + 13.0, style);
        hudBottom += 22.0;
    };
    status(self.secondChanceMillis, chinese ? "SC · 无敌" : "SC · Invulnerable", 0xFFE2A4);
    status(self.secondChanceCooldownMillis, chinese ? "SC · 冷却" : "SC · Cooldown", 0xD8DCED);
    status(self.bandageMillis, chinese ? "BDG · 不死" : "BDG · Undead", 0xB8EDAC);
    drawSquadHud(canvas, time, hudBottom);

    canvas.restore();

    if (!minimapExpanded_) drawMinimap(canvas);
    drawOnlineRoster(canvas);

    const double waveBarBottom = drawWaveBar(canvas);
    double topHudBottom = waveBarBottom;
    const auto* currentMap = worldMaps_.forRealm(view.realm());
    if (screen_ == Screen::Playing && net_.selfPlaced() && waveBarBottom == 0.0 &&
        currentMap && currentMap->prestige()) {
        constexpr const char* tiers[] = {"I", "II", "III"};
        const int tier = currentMap->prestigeLevel();
        if (tier >= 1 && tier <= 3) {
            const std::string caption = std::string(trEnZh("Prestige ", "声望 ")) + tiers[tier - 1];
            TextStyle style;
            style.size = 16.0;
            style.align = Align::Centre;
            style.baseline = Baseline::Middle;
            const double x = canvas.width() * 0.5;
            const double width = measure(caption, style.size) + 16.0;
            // The portrait toolbar uses the full width above the minimap.
            const bool portrait = canvas.height() > canvas.width();
            constexpr double height = 24.0;
            const double y = !portrait ? 12.0 :
                view.simulationPace() < net::kTicksPerSecond ? 88.0 : 56.0;
            canvas.beginPath();
            canvas.roundRect(x - width * 0.5, y, width, height, 6.0);
            setFill(canvas, 0x25222Bu, 0.8);
            canvas.fill();
            text(canvas, caption, x, y + height * 0.5, style);
            topHudBottom = y + height;
        }
    }
    const double bossBarsBottom = drawBossBars(canvas, altHeld, std::max(hudBottom, topHudBottom));
    // Under the boss bars, which share the top of the screen with it and are
    // what the player is fighting.
    drawAdminAnnouncement(canvas, std::max(topHudBottom, bossBarsBottom));

    // Over the HUD and under everything the menu system paints. A panel is the
    // one thing that takes the controls away, and it takes them away entirely
    // -- see touchControlsVisible -- so there is no case where a card lands on
    // a stick that is still answering for presses under it.
    if (touchControlsVisible()) mobile_.draw(canvas);

    // The loadout is NOT drawn here. The menu system's strip is the same set of
    // slots and is a live drop target; a second, inert copy of it a few pixels
    // away was two things that looked like one.
}

void App::drawHudFlower(Canvas& canvas, std::uint32_t netId, double centreX, double centreY,
                        double radius, double time) {
    canvas.save();
    canvas.translate(static_cast<float>(centreX), static_cast<float>(centreY));
    // The avatar is that flower, so it flashes when the flower is hit -- the
    // body's own tint, killing blow included, as the world draws it.
    const Color savedTint = canvas.colorTint();
    canvas.setColorTint(renderer_.hitTint(netId));
    const auto found = net_.view().entities().find(netId);
    // Prefer the session death flag over a stale StateDead bit: Revived can
    // land a frame before the snapshot clears the corpse pose on the entity.
    if (found != net_.view().entities().end() && found->second.dead() && net_.dead()) {
        // A dead flower's avatar is its corpse: dead eyes and a frown, turned
        // the way the body lies, as the death screen this was measured from
        // shows it.
        canvas.rotate(static_cast<float>(found->second.angle));
        canvas.scale(static_cast<float>(radius / 25.0), static_cast<float>(radius / 25.0));
        renderer_.drawDeadFlower(canvas, found->second.equipFlags, 5.0, time);
    } else if (found != net_.view().entities().end()) {
        // The world's own painter, not a HUD-local copy of it: the avatar
        // wears the flower's colour, face, antennae and skin because it IS
        // that flower, drawn small. Its art space is radius 25.
        canvas.scale(static_cast<float>(radius / 25.0), static_cast<float>(radius / 25.0));
        renderer_.drawFlowerBody(canvas, found->second, time);
    } else {
        // No body in the stream -- a squadmate between a death and a respawn,
        // or the player's own frame before the first snapshot lands.
        drawFlowerFace(canvas, 0xFFE763u, radius, 2.0 * (radius / 25.0), 0.0,
                       14.5 * (radius / 25.0));
    }
    canvas.setColorTint(savedTint);
    canvas.restore();
}

void App::drawSquadHud(Canvas& canvas, double time, double hudBottom) {
    const SquadState& squad = net_.squad();
    if (squad.members.empty()) return;

    // Uniformly 80% of the main HUD and laid out the same way, which is what
    // the reference scales its own squad block to.
    constexpr double kScale = 0.8;
    /// Centre to centre between two rows, which is what the reference spaces
    /// them by: the avatars, not the bars, are what set the pitch, and a row
    /// whose member wears no guild tag still holds its place.
    constexpr double kRowPitch = 100.0 * kScale;
    const double barWidth = kHudBarWidth * kScale;
    const double barHeight = kHudBarHeight * kScale;
    const double barX = kFlowerCentreX + 40.0 * kScale;
    const double flowerRadius = kHudFlowerRadius * kScale;

    // The name written across the bar, in the main HUD's own nameplate style.
    TextStyle label;
    label.size = kHudNameSize * kScale;
    label.align = Align::Centre;
    label.baseline = Baseline::Middle;

    // The guild tag under the bar's left end, in the same cyan the plate under
    // a flower in the world uses -- it is the same tag, in the same brackets.
    TextStyle tag;
    tag.size = kHudNameSize * kScale;
    tag.fill = 0x27DADEu;
    tag.baseline = Baseline::Alphabetic;

    double centreY = hudBottom + 78.0 * kScale;
    TextStyle codeStyle=label;
    codeStyle.align=Align::Left;codeStyle.size=12;
    if (!squad.joinCode.empty()) {
        text(canvas, "组队码：" + squad.joinCode + "  /squad-code 代码加入",
             barX, hudBottom + 18, codeStyle);
    }

    const Vec2 eye = net_.view().self().position;
    bool wearsSplitter = false;
    for (int slot = 0; slot < net_.profile().loadoutSlotCount(); ++slot) {
        const auto worn = net_.profile().equipped(content(), slot);
        if (!worn.empty() && content().petal(worn.configIndex).id == "splitter") {
            wearsSplitter = true;
            break;
        }
    }
    for (const SquadState::Member& member : squad.members) {
        if (member.netId == 0) continue;
        // The locally controlled body is already represented by the main HUD.
        // Its streamed entity need not carry StateSelf during a respawn/switch.
        if (member.netId == net_.view().self().netId) continue;
        // A stale body row can survive a merge until the next squad update.
        // Only a genuinely equipped splitter warrants another own-account row.
        if (!wearsSplitter && member.account == net_.profile().username) continue;
        const auto found = net_.view().entities().find(member.netId);
        // A member whose body is not in this client's world has nothing to
        // draw a bar from. They are streamed however far away they are, so in
        // practice this is the moment between a death and a respawn.
        if (found == net_.view().entities().end()) {
            if(member.netId==net_.view().self().netId)continue;
            const NetClient::OnlineRosterEntry* presence=nullptr;
            const auto& owner = net_.view().self();
            const bool parked = member.netId == owner.splitNetId;
            for (const auto& row : net_.onlineRoster())
                if (row.sameShard && row.bodyNetId == member.netId) { presence = &row; break; }
            HealthBarEase presenceBar;presenceBar.snap(parked ? owner.splitHealthRatio : presence?presence->healthRatio:0,0);
            flowerBar(canvas,barX,centreY-barHeight*.5,barWidth,barHeight,presenceBar,kHealth,kScale);
            text(canvas,member.name.empty()?member.account:member.name,barX+barWidth*.5,centreY,label);
            std::string location=presence ? (presence->insideDungeon ? (ui::language()==ui::Language::Zh?"白蚁丘内":"Inside mound") : presence->location) : (ui::language()==ui::Language::Zh?"其他区域":"Other area");
            if (parked) {
                const auto realm = static_cast<Realm>(owner.splitRealm);
                if (const auto* map = worldMaps_.forRealm(realm))
                    location = ui::biomeTr(map->id(), map->displayName().c_str());
                else if (realm == Realm::Maze) location = ui::language()==ui::Language::Zh ? "迷宫" : "Maze";
                else if (realm == Realm::Arena) location = ui::language()==ui::Language::Zh ? "竞技场" : "Arena";
            }
            text(canvas,location,barX,centreY+40*kScale,tag);
            drawHudFlower(canvas, squadPortraitId(member, net_.view().self(), net_.profile().username, wearsSplitter, false),
                          kFlowerCentreX, centreY, flowerRadius, time);
            centreY+=kRowPitch;continue;
        }
        const RemoteEntity& body = found->second;
        if (body.isSelf()) continue;

        const double barY = centreY - barHeight * 0.5;
        const bool invulnerable = (body.state & net::StateInvulnerable) != 0;
        flowerBar(canvas, barX, barY, barWidth, barHeight, body.healthBar,
                  invulnerable ? kInvulnerableHealth : kHealth, kScale);
        text(canvas, member.name.empty() ? std::string("Squadmate") : member.name,
             barX + barWidth * 0.5, centreY, playerLabelStyle(label, body.bestRarity));

        const auto& self = net_.view().self();
        if (member.netId == self.splitNetId && self.splitMaxMana > 0.0) {
            HealthBarEase mana;
            mana.snap(clamp(self.splitMana / self.splitMaxMana, 0.0, 1.0), 0.0);
            flowerBar(canvas, barX, barY + barHeight + 3.0 * kScale, barWidth, barHeight * 0.5,
                      mana, kMana, kScale);
        }

        if (!body.guildName.empty()) {
            text(canvas, "[" + body.guildName + "]", barX - 7.5 * kScale,
                 centreY + 40.0 * kScale, tag);
        }

        drawHudFlower(canvas, member.netId, kFlowerCentreX, centreY, flowerRadius, time);

        // Large skins can cover the whole pointer, so keep it above the avatar.
        const Vec2 away = body.position - eye;
        if (away.x * away.x + away.y * away.y > 1.0) {
            squadArrow(canvas, kFlowerCentreX, centreY, std::atan2(away.y, away.x), kScale);
        }

        centreY += kRowPitch;
    }
}

NearbyNpc App::nearbyNpc(Vec2 self) const {
    // Measured from the flower the player SEES against the NPC's skin, which
    // is what they walked up to. The server measures the body it simulates
    // and allows kNpcServiceSlack on top, so a panel opened here is never
    // refused for the frame of easing between the two.
    NearbyNpc nearest;
    if (!net_.view().hasNpcs()) return nearest;
    double nearestGap = std::numeric_limits<double>::infinity();
    for (const auto* member : net_.view().displayLists().npcs) {
        const RemoteEntity& entity = *member;
        const NpcService service = content().mob(entity.typeIndex).npc.service;
        if (service == NpcService::None) continue;
        const double serviceRadius = service == NpcService::Assembler
            ? content().mobStats(entity.typeIndex, entity.rarity).radius : entity.radius;
        const double gap = distance(self, entity.position) - serviceRadius;
        const double reach = service == NpcService::Trader ? kTraderServiceReach : kNpcServiceReach;
        if (gap > reach || gap > nearestGap) continue;
        nearest = {service, entity.typeIndex, entity.rarity, entity.npcRecipe,
                   entity.npcNextRecipe,
                   std::max(0.0, entity.npcRecipeRefreshAtMillis - renderClockMillis())};
        nearestGap = gap;
    }
    return nearest;
}

double App::drawWaveBar(Canvas& canvas) {
    const auto& self = net_.view().self();
    if (self.wave.durationMillis == 0 && self.wave.round == 0) return 0.0;

    const bool chinese = ui::language() == ui::Language::Zh;
    std::string caption = self.wave.round == 0 ? (chinese ? "试炼准备" : "Wave Ready") :
        (chinese ? "第 " + std::to_string(self.wave.round) + " 波" :
                   "Wave " + std::to_string(self.wave.round));
    std::uint32_t colour = 0x5D97D6;
    switch (self.wave.theme) {
        case net::WaveTheme::Bubble:
            caption += chinese ? " · 泡泡奖励波" : " · Bubble Bonus";
            colour = 0x438EB0;
            break;
        case net::WaveTheme::Sandstorm:
            caption += chinese ? " · 沙暴奖励波" : " · Sandstorm Bonus";
            colour = 0xAF7B3A;
            break;
        case net::WaveTheme::Golden:
            caption += chinese ? " · 黄金奖励波" : " · Golden Bonus";
            colour = 0xC39332;
            break;
        case net::WaveTheme::EternalBoss:
        case net::WaveTheme::HyperBoss:
            caption += chinese ? " · 首领" : " · Boss";
            colour = self.wave.theme == net::WaveTheme::HyperBoss ? 0xA54265 : 0x7456A5;
            break;
        case net::WaveTheme::Normal:
            break;
    }
    // The server keeps the current round at zero while its survivors rush.
    const bool unlimited = self.wave.round != 0 && self.wave.durationMillis == 0;
    const bool cleanup = !unlimited && self.wave.round != 0 && self.wave.remainingMillis == 0;
    if (unlimited) {
        caption += chinese ? " · 无时间限制" : " · No time limit";
    } else if (cleanup) {
        caption += chinese ? " · 清剿残敌" : " · Clear remaining mobs";
        colour = 0xC44949;
    } else {
        caption += " · " + std::to_string(static_cast<int>(std::ceil(self.waveRemainingMillis / 1000.0))) + (chinese ? " 秒" : "s");
    }

    const double centre = window_.width() * 0.5;
    const double width = std::max(1.0, std::min(340.0, window_.width() - 24.0));
    constexpr double y = 18.0, height = 28.0;
    const double ratio = (unlimited || cleanup) ? 1.0 :
        std::clamp(self.waveRemainingMillis / self.wave.durationMillis, 0.0, 1.0);
    hudBar(canvas, centre - width * 0.5, y, width, height, width * ratio, colour, 3.0);
    TextStyle style;
    style.size = 17.0;
    style.align = Align::Centre;
    style.baseline = Baseline::Middle;
    text(canvas, caption, centre, y + height * 0.5, style);
    return y + height + 3.0;
}

double App::drawBossBars(Canvas& canvas, bool altHeld, double hudBottom) {
    bossBarToggle_ = {};
    if (menus_.settings().render.hideMobHealthBars) return 0.0;
    const auto* map = worldMaps_.forRealm(net_.view().realm());
    if (map && map->prestigeLevel() == 3) return 0.0;
    // Hyper, Apex and wild Unique only. Eternal and Super farming mobs keep the ordinary
    // bar under their body, which is also where their name is.
    // A pet is somebody's summon and a target dummy is a permanent DPS-test
    // fixture, so neither earns the screen-top bar whatever tier it wears.
    // A centipede or a leech is one boss however many bodies it drags: the
    // head wears the bar and the segments behind it none.
    struct BossBarTarget {
        const RemoteEntity* entity;
        double distanceSquared;
    };
    std::vector<BossBarTarget> bosses;
    const Vec2 playerPosition = net_.view().selfDrawnPosition();
    const Rect view = camera_.visibleWorld();
    for (const auto* member : net_.view().displayLists().bosses) {
        const RemoteEntity& entity = *member;
        if ((entity.spawnFlags & net::SpawnIsPet) != 0) continue;
        const MobConfig& config = content().mob(entity.typeIndex);
        if (config.id == "target_dummy" || config.chainBody) continue;

        // The same generous test the browser build makes: the drawn size plus
        // a buffer of at least 100 units, so a boss keeps its bar until it is
        // well clear of the edge rather than losing it mid-fight.
        const double visualScale = config.visualScale > 0 ? config.visualScale : 1.0;
        const double size = entity.radius * 2.0 * visualScale;
        const double margin = size * 0.5 + std::max(size, 100.0);
        if (entity.position.x + margin < view.left() || entity.position.x - margin > view.right() ||
            entity.position.y + margin < view.top() || entity.position.y - margin > view.bottom()) {
            continue;
        }
        const double distanceSquared = distanceSq(playerPosition, entity.position);
        if (std::isfinite(distanceSquared)) bosses.push_back({&entity, distanceSquared});
    }
    if (bosses.empty()) return 0.0;
    constexpr std::size_t kMaxBossBars = 3;
    const std::size_t shown = std::min(bosses.size(), kMaxBossBars);
    // Distance is from the flower, since the camera may be pinned to a map
    // edge. The stable tie-break keeps the unordered entity table out of it.
    std::partial_sort(bosses.begin(), bosses.begin() + shown, bosses.end(),
        [](const BossBarTarget& a, const BossBarTarget& b) {
            if (a.distanceSquared != b.distanceSquared) return a.distanceSquared < b.distanceSquared;
            return a.entity->netId < b.entity->netId;
        });

    const double kPreferredBarWidth = compactBossBars_ ? 240.0 : 400.0;
    const double kBarHeight = compactBossBars_ ? 16.0 : 34.0;
    /// The plate the bar rides in: a charcoal pill standing this far out past
    /// it on every side, which is what the name and the tier overlap.
    const double kBarPad = compactBossBars_ ? 4.0 : 8.0;
    const double kNameSize = compactBossBars_ ? 18.0 : 33.0;
    const double kTierSize = compactBossBars_ ? 14.0 : 20.0;
    /// The name's baseline sits just INSIDE the plate's top edge and the tier
    /// just below its bottom one, so both bite into the bar rather than
    /// floating clear of it.
    constexpr double kNameDrop = 4.0;
    const double kTierDrop = compactBossBars_ ? 11.0 : 12.0;
    const double kRowSpacing = compactBossBars_ ? 50.0 : 88.0;
    /// Where the fill's top edge lands on the first row. The block above it is
    /// the name, which is why this is not a plain margin.
    constexpr double kTopMargin = 108.0;
    const double centreX = window_.width() * 0.5;
    const bool portrait = window_.height() > window_.width();
    const double barWidth = std::clamp(window_.width() - kBarPad * 2.0 - 104.0,
                                       1.0, kPreferredBarWidth);

    // One see-through layer, like the block in the corner. ui::healthBar
    // clips the fill apart from its plate so the two never blend into each
    // other.
    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(kHudLayerAlpha));

    double barY = portrait ? std::max(kTopMargin, hudBottom + kNameSize + 8.0) : kTopMargin;
    bossBarToggle_ = {centreX + barWidth * .5 + kBarPad + 6, barY + kBarHeight * .5 - 19, 38, 38};
    const bool hovered = bossBarToggle_.contains({window_.mouseX(), window_.mouseY()});
    ui::ButtonStyle style;
    style.textSize = 22;
    ui::button(canvas, bossBarToggle_, compactBossBars_ ? "+" : "-", hovered,
               hovered && window_.mouseDown(MouseButton::Left), style);
    if (hovered) window_.setCursorShape(CursorShape::Hand);
    double bottom = 0.0;
    for (std::size_t i = 0; i < shown; ++i) {
        const RemoteEntity& boss = *bosses[i].entity;

        // Max health is not on the wire -- only the fraction is -- so it is
        // recomputed from the same config the server sized the mob from. The
        // two cannot disagree: nothing scales a mob's pool after it spawns.
        const Rarity rewardTier = boss.rarity == Rarity::Zenith ? Rarity::Ascendant : boss.rarity;
        const double maxHealth = content().mobStats(boss.typeIndex, rewardTier).health *
            (boss.rarity == Rarity::Zenith ? kUniqueMobHealthScale : 1.0);
        const double health = std::max(0.0, clamp(boss.healthFraction, 0.0, 1.0) * maxHealth);
        HealthBar bar;
        bar.x = centreX - barWidth * 0.5;
        bar.y = barY;
        bar.width = barWidth;
        bar.height = kBarHeight;
        bar.plateX = bar.x - kBarPad;
        bar.plateY = barY - kBarPad;
        bar.plateWidth = barWidth + kBarPad * 2.0;
        bar.plateHeight = kBarHeight + kBarPad * 2.0;
        bar.plateRadius = kBarHeight * 0.5 + kBarPad;
        bar.plateColour = kBossTrack;
        bar.health = boss.healthBar.health;
        bar.lag = boss.healthBar.lag;
        healthBar(canvas, bar);

        // Over the bar, not above it: the name goes down after the plate so
        // its outline reads against the fill.
        TextStyle name;
        name.size = kNameSize;
        name.align = Align::Centre;
        name.baseline = Baseline::Alphabetic;
        const auto& mob = content().mob(boss.typeIndex);
        text(canvas, mobNameTr(mob.id, mob.name.c_str()), centreX, barY + kNameDrop, name);

        // The tier under it, in the tier's own colour -- the same label and
        // the same colour the plate under the body carries. ALT swaps it for
        // the figures; both modes retain a readable health percentage.
        TextStyle tier;
        tier.size = kTierSize;
        tier.align = Align::Centre;
        tier.baseline = Baseline::Alphabetic;
        tier.fill = boss.rarity == Rarity::Zenith ? 0xe4dbffu : rarityColor(boss.rarity);
        const double fraction = std::isfinite(boss.healthFraction)
            ? clamp(boss.healthFraction, 0.0, 1.0) : 0.0;
        const std::string percentage = fixedDecimals(fraction * 100.0, 1) + "%";
        text(canvas,
             altHeld ? formatCompact(std::round(health)) + "/" + formatCompact(maxHealth) +
                           " (" + percentage + ")"
                     : std::string(rarityTr(boss.rarity)) + " " + percentage,
             centreX, barY + kBarHeight + kTierDrop, tier);

        bottom = barY + kBarHeight + kTierDrop - descent(kTierSize);
        barY += kRowSpacing;
        if (compactBossBars_) continue;
        const auto* ranking = net_.view().bossDamage(boss.netId);
        if (!ranking || ranking->rows.empty()) continue;
        const auto& ranks = ranking->rows;
        const bool showOwnLine = ranking->ownRank != net::kBossDamageOwnUnavailable &&
            (ranking->ownRank == 0 || ranking->ownRank > ranks.size());

        // Keep this readout legible in a small landscape window.
        const double pointsPerUnit = std::max(
            0.1, window_.uiScale() / (window_.devicePixelRatio() * window_.renderScale()));
        const double rankSize = clamp(10.0 / pointsPerUnit, 16.0, 30.0);
        const double rankWidth = clamp(205.0 / pointsPerUnit, barWidth,
                                       std::max(barWidth, window_.width() * .55));
        const char* floor = boss.rarity == Rarity::Zenith
            ? trEnZh("0.5% personal damage for bonus loot and XP", "个人伤害达 0.5% 获额外掉落和经验")
            : personalBossDamageCaption(rewardTier);
        const double rankHeight = ((showOwnLine ? 5.0 : 3.8) + (floor ? 1.2 : 0.0)) * rankSize;
        const double y = bottom + 4.0;
        const double x = centreX - rankWidth * .5;
        setFill(canvas, kBossTrack);
        canvas.beginPath();
        canvas.roundRect(x, y, rankWidth, rankHeight, 9.0);
        canvas.fill();
        TextStyle label;
        label.size = rankSize;
        label.align = Align::Centre;
        const auto drawFigure = [&](const std::string& figure, double atX, double atY, double width) {
            TextStyle fitted = label;
            fitted.size *= std::min(1.0, width / std::max(1.0, measure(figure, label.size)));
            text(canvas, figure, atX, atY, fitted);
        };
        text(canvas, trEnZh("Current damage", "当前伤害"), centreX, y + .8 * rankSize, label);
        const double cellWidth = rankWidth / ranks.size();
        for (std::size_t rank = 0; rank < ranks.size(); ++rank) {
            const auto& row = ranks[rank];
            const double middle = x + (static_cast<double>(rank) + .5) * cellWidth;
            const bool own = rank + 1 == ranking->ownRank;
            const std::string who = own ? trEnZh("You", "我")
                : row.name.empty() ? trEnZh("Left", "已离场") : row.name;
            label.fill = own ? 0xa9e4bbU : rank == 0 ? 0xffda72U : kPaper;
            text(canvas, ellipsize(std::to_string(rank + 1) + ". " + who,
                                  label.size, cellWidth - 10.0), middle, y + 2.0 * rankSize, label);
            const std::string damage = own ? formatPersonalBossDamage(row.damage, maxHealth)
                                           : formatCompact(row.damage);
            drawFigure(damage, middle, y + 3.2 * rankSize, cellWidth - 10.0);
        }
        if (showOwnLine) {
            label.fill = ranking->ownRank == 0 ? kPaper : 0xa9e4bbU;
            const std::string own = ranking->ownRank == 0
                ? std::string(trEnZh("You · Unranked · ", "我 · 未上榜 · ")) +
                    formatPersonalBossDamage(0.0, maxHealth)
                : std::string(trEnZh("You · #", "我 · 第 ")) + std::to_string(ranking->ownRank) +
                    trEnZh(" · ", " 名 · ") + formatPersonalBossDamage(ranking->ownDamage, maxHealth);
            drawFigure(own, centreX, y + 4.4 * rankSize, rankWidth - 10.0);
        }
        if (floor) {
            label.fill = kPaper;
            text(canvas, ellipsize(floor, label.size, rankWidth - 10.0),
                 centreX, y + (showOwnLine ? 5.6 : 4.4) * rankSize, label);
        }
        bottom = y + rankHeight;
        barY += rankHeight;
    }

    canvas.restore();
    return bottom;
}

void App::drawWaveResult(Canvas& canvas) {
    const auto& result = net_.waveResultNotice();
    if (result.lines.front().empty()) return;
    if (result.sequence != waveResultSeen_) {
        waveResultSeen_ = result.sequence;
        waveResultShownAt_ = timeSeconds_;
    }
    const double age = timeSeconds_ - waveResultShownAt_;
    if (age >= 8.0) return;
    const double width = std::min(360.0, canvas.width() - 24.0);
    if (width <= 0.0) return;
    const double x = canvas.width() * 0.5;
    const double top = std::min(80.0, canvas.height() * 0.14);
    const bool hasRewardDetail = !result.lines[3].empty();

    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(clamp(std::min(age / 0.18, (8.0 - age) / 0.45), 0.0, 1.0)));
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(x - width * 0.5), static_cast<float>(top),
                     static_cast<float>(width), hasRewardDetail ? 130.0f : 106.0f, 10.0f);
    setFill(canvas, 0x242019, 0.97);
    canvas.fill();
    setStroke(canvas, 0xD6AF54, 0.95);
    canvas.setLineWidth(2.0f);
    canvas.stroke();

    TextStyle style;
    style.align = Align::Centre;
    style.baseline = Baseline::Middle;
    style.size = 17.0;
    style.fill = 0xF4D486;
    text(canvas, result.lines[0], x, top + 22.0, style);
    style.size = std::min(22.0, 22.0 * (width - 20.0) /
                                      std::max(1.0, measure(result.lines[1], 22.0)));
    style.fill = 0xFFFFFF;
    text(canvas, result.lines[1], x, top + 53.0, style);
    style.size = 14.0;
    style.fill = 0xD9C7A6;
    text(canvas, result.lines[2], x, top + 82.0, style);
    if (hasRewardDetail) {
        style.size = std::min(14.0, 14.0 * (width - 20.0) /
                                     std::max(1.0, measure(result.lines[3], 14.0)));
        style.fill = 0xF4D486;
        text(canvas, result.lines[3], x, top + 107.0, style);
    }
    canvas.restore();
}

void App::drawAdminAnnouncement(Canvas& canvas, double clearOf) {
    const AdminAnnouncement& announcement = net_.adminAnnouncement();
    // Timed on this clock, from the frame a new one is first seen: the
    // sequence says WHICH one, and nothing about the network's clock has to
    // be compared with the app's.
    if (announcement.sequence != announcementSeen_) {
        announcementSeen_ = announcement.sequence;
        announcementShownAt_ = timeSeconds_;
    }
    if (announcement.text.empty()) return;
    const double age = timeSeconds_ - announcementShownAt_;
    if (age >= kAnnouncementSeconds) return;
    const double alpha =
        clamp(std::min(age / kAnnouncementFadeInSeconds,
                       (kAnnouncementSeconds - age) / kAnnouncementFadeOutSeconds),
              0.0, 1.0);

    // Credited to the account that made it, which the server signs the line
    // with -- not to a name written into the client.
    const std::string line =
        (announcement.author.empty() ? std::string("Announcement")
                                     : "Announcement from " + announcement.author) +
        ": " + announcement.text;
    const double width = measure(line, kAnnouncementTextSize) + kAnnouncementPad * 2.0;
    const double height = kAnnouncementTextSize + kAnnouncementPad * 2.0;
    const double top = std::max(kAnnouncementTop, clearOf > 0.0 ? clearOf + kAnnouncementGap : 0.0);
    const double centreX = canvas.width() * 0.5;

    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(alpha));
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(centreX - width * 0.5), static_cast<float>(top),
                     static_cast<float>(width), static_cast<float>(height),
                     static_cast<float>(kAnnouncementRadius));
    setFill(canvas, kAnnouncementFill, kAnnouncementFillAlpha);
    canvas.fill();

    TextStyle style;
    style.size = kAnnouncementTextSize;
    style.align = Align::Centre;
    style.baseline = Baseline::Middle;
    text(canvas, line, centreX, top + height * 0.5, style);
    canvas.restore();
}

namespace {

/// The low-health vignette's shape, measured off death_ui_screenshot.png --
/// which was taken at zero health, so this is the vignette at full strength.
///
/// It is elliptical, fitted to the screen: `r` is 1 at the middle of every
/// edge and sqrt 2 in the corners, so a wide window darkens its sides no
/// further in than a tall one does. Nothing inside r = 0.8; from there black
/// rises 1.45 per unit of r, which is 0.29 at the edges' middles and 0.87 in
/// the corners -- what the screenshot's grass and walls both read.
constexpr double kVignetteInner = 0.8;
constexpr double kVignetteSlope = 1.45;
/// Health, as a fraction, below which the edges start to darken; the
/// vignette is at full strength at zero.
constexpr double kLowHealthStart = 0.5;
#ifdef __EMSCRIPTEN__
/// The browser's bitmap is baked at this fraction of the design size and
/// stretched: a falloff this gentle has nothing a bilinear stretch can lose.
constexpr int kVignetteBitmapDivisor = 4;
#endif

/// The falloff as one alpha byte per pixel of a `width` x `height` surface.
///
/// Per pixel rather than in rings: cpp_canvas has no gradient, and rings of
/// flat black leave a light hairline wherever two of them meet -- each one's
/// anti-aliased edge covers the shared pixel only partly, and two partial
/// coverages darken it less than either ring does. In the dark corners that
/// read as a set of contour lines.
void bakeVignette(std::vector<std::uint8_t>& mask, int width, int height) {
    mask.assign(static_cast<std::size_t>(width) * height, 0);
    const double cx = width * 0.5;
    const double cy = height * 0.5;
    for (int y = 0; y < height; ++y) {
        const double ny = (y + 0.5 - cy) / cy;
        for (int x = 0; x < width; ++x) {
            const double nx = (x + 0.5 - cx) / cx;
            const double r = std::sqrt(nx * nx + ny * ny);
            const double a = clamp(kVignetteSlope * (r - kVignetteInner), 0.0, 1.0);
            mask[static_cast<std::size_t>(y) * width + x] =
                static_cast<std::uint8_t>(std::lround(a * 255.0));
        }
    }
}

} // namespace

void App::prepareDarkness(Vec2 selfDrawn) {
    const Realm realm = net_.view().realm();
    if (realm != darkRealm_) {
        darkMap_.clear();
        darkRealm_ = realm;
    }
    const MapData* map = worldMaps_.forRealm(realm);
    darkFrame_ = map != nullptr && map->isDark();
    if (!darkFrame_) {
        if (!darkMap_.lights().empty()) darkMap_.clear();
        renderer_.setLightClip(nullptr);
        return;
    }
    darkFloor_ = darknessFloor(map->darkColor());
    // A scripted capture wants the lights where they come to rest, not
    // wherever the requested frame catches them easing in.
    const bool settle = config_.screenshotAfterFrames > 0;
    gatherLights(net_.view(), selfDrawn, &content(), lightSources_);
    darkMap_.step(lightSources_, easeStepSeconds(), settle);
    darkMap_.discs(timeSeconds_, lightDiscs_);
    renderer_.setLightClip(&lightDiscs_);
}

void App::drawDarkness(Canvas& canvas) {
    if (!darkFrame_) return;
    darkMap_.shade(canvas, renderer_.shakenCamera(camera_), lightDiscs_, darkFloor_);
}

double App::lowHealthTarget() const {
    // Dead is zero health, which is the screenshot's own full-strength state.
    // It is not the death card's: Close leaves it, since the flower is still
    // at zero.
    if (screen_ == Screen::Dead) return 1.0;
    if (screen_ != Screen::Playing || !net_.selfPlaced()) return 0.0;
    const SelfState& self = net_.view().self();
    // No max yet is no snapshot yet, not an empty bar.
    if (self.maxHealth <= 0) return 0.0;
    const double fraction = clamp(self.health / self.maxHealth, 0.0, 1.0);
    return clamp(1.0 - fraction / kLowHealthStart, 0.0, 1.0);
}

void App::drawLowHealthVignette(Canvas& canvas) {
    if (lowHealthVignette_ <= 0.01) return;
#ifdef __EMSCRIPTEN__
    // One bitmap, stretched over the frame by the browser -- a single GPU draw
    // a frame, and baked again only when the viewport changes shape.
    const int width = std::max(1, canvas.width() / kVignetteBitmapDivisor);
    const int height = std::max(1, canvas.height() / kVignetteBitmapDivisor);
    if (!vignetteBitmap_ || !vignetteBitmap_->canDraw() || width != vignetteWidth_ || height != vignetteHeight_) {
        bakeVignette(vignetteMask_, width, height);
        std::vector<std::uint8_t> rgba(vignetteMask_.size() * 4, 0);
        for (std::size_t i = 0; i < vignetteMask_.size(); ++i) rgba[i * 4 + 3] = vignetteMask_[i];
        vignetteBitmap_ = std::make_unique<Canvas>(Canvas::createVirtual(width, height));
        if (!vignetteBitmap_->canDraw()) return;
        vignetteBitmap_->putImageData(rgba, width, height, 0, 0);
        vignetteWidth_ = width;
        vignetteHeight_ = height;
    }
    canvas.setGlobalAlpha(static_cast<float>(lowHealthVignette_));
    canvas.drawCanvas(*vignetteBitmap_, 0, 0, static_cast<float>(canvas.width()),
                      static_cast<float>(canvas.height()));
    canvas.setGlobalAlpha(1.0f);
#else
    // Straight onto the device pixels, at their own resolution: a stretched
    // bitmap costs a filtered sample per pixel here, and darkenDevice is the
    // one-to-one integer path built for exactly this -- about what the death
    // wash's flat fillRect costs.
    const int width = canvas.pixelWidth();
    const int height = canvas.pixelHeight();
    if (width != vignetteWidth_ || height != vignetteHeight_) {
        bakeVignette(vignetteMask_, width, height);
        vignetteWidth_ = width;
        vignetteHeight_ = height;
    }
    canvas.setGlobalAlpha(static_cast<float>(lowHealthVignette_));
    canvas.darkenDevice(vignetteMask_.data(), width, height, 0, 0);
    canvas.setGlobalAlpha(1.0f);
#endif
}

} // namespace flix
