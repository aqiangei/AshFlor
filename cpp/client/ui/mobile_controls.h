#pragma once
// The touch HUD: a virtual stick for movement and aim, and the buttons that
// stand in for the keys a phone does not have.
//
// A port of the browser build's src/graphics/mobile-controls.ts, control for
// control, with one thing done differently and a few things added.
//
// Differently: the sizes. The reference is written in CSS pixels on a canvas
// the size of the viewport, so its 55px stick radius is a thumb on a phone and
// a dot on a desktop monitor. This client draws into a FIXED 1920x1080 design
// space (see Window's header), where a size is a fraction of the screen rather
// than a length -- so every measurement below is the reference's, multiplied
// by the design units a CSS pixel is worth on a phone-sized viewport. The
// controls then land at the same fraction of the screen a phone player sees
// there, which is what the reference's numbers were chosen for.
//
// Added: aim (a deflected stick aims as well as moves), and an R button that
// stands in for Swap loadout rows -- tap swaps the two rows; a long press
// arms the L preset bank (MenuSystem keeps it sticky after release) so one
// finger can load a saved loadout (tap a tile) or save into one (hold a tile
// ~0.42 s). That is ashflor / florr's hold-X on mobile.

#include <array>
#include <cstdint>
#include <vector>

#include "canvas.h"
#include "window.h"

#include "shared/core/types.h"

namespace flix::ui {

/// Design units per CSS pixel on a phone-sized viewport.
///
/// A phone in landscape is about 800 CSS pixels wide, and the design space is
/// 1920 units across whatever the window's real width is -- so a control that
/// should cover a phone's thumb has to be this much larger here than the
/// number the reference writes for the same control.
inline constexpr double kTouchScale = 2.4;

/// How long the R button must be held before it opens the preset row instead
/// of swapping the two loadout rows on release.
inline constexpr double kSwapLongPressSeconds = 0.35;

class MobileControls {
public:
    /// Anchors the controls for a viewport of this size.
    ///
    /// `loadoutBarHeight` is what the loadout bar occupies from the bottom
    /// edge: the bar is centred and reaches nearly to the edge on its own, so
    /// everything here hangs ABOVE it rather than below.
    void layout(int viewWidth, int viewHeight, double loadoutBarHeight, bool rightSidebarVisible = true);
    void layoutForHud(int width, int height, double bar, bool rosterVisible, Rect minimap) {
        layout(width, height, bar, rosterVisible);
        // Hiding the roster leaves the compact map visible and touchable.
        if (rosterVisible || minimap.w <= 0 || width < 1200 || height >= 1000) return;
        const auto boxes = hitBounds();
        for (std::size_t i = 1; i < boxes.size(); ++i) {
            if (boxes[i].intersects(minimap)) {
                layout(width, height, bar, true);
                return;
            }
        }
    }
    void layoutLobbyPreset(Rect bounds);
    bool presetPressed() const { return preset_.held; }
    bool lobbyPresetMode() const { return presetOnly_; }

    /// Whether a finger landing here belongs to these controls.
    ///
    /// Pure, and deliberately so: it is the answer Window's claim handler
    /// needs the instant a contact arrives, and the state it would otherwise
    /// change is changed by update() on the same event a moment later.
    bool hits(double x, double y) const;

    /// One frame of the touch stream. Contacts that landed on a control are
    /// bound to it here and followed until they lift. `timeSeconds` times the
    /// R button's long-press threshold.
    void update(const std::vector<TouchEvent>& events, double timeSeconds);

    /// Drops every contact -- what a screen change, a panel opening over the
    /// controls or the setting being switched off has to do, or a stick that
    /// was deflected when it vanished goes on steering forever.
    void reset();

    /// The stick's direction and how far it is pushed, 0 to 1, or nothing at
    /// all when it is centred or untouched.
    struct Stick {
        Vec2 direction{0, 0};
        double magnitude = 0;
    };
    bool stick(Stick& out) const;

    /// Where each control ended up. Published for the sake of anything that
    /// has to reason about the space they occupy -- and for the tests, which
    /// need a point on a control to press without knowing its size.
    Vec2 stickCentre() const { return stickCentre_; }
    Vec2 attackCentre() const { return attackCentre_; }
    Vec2 retractCentre() const { return retractCentre_; }
    Vec2 swapCentre() const { return swapCentre_; }
    /// Answering radius of the stick (drawn radius × slack × layout scale).
    /// Chat layout sits beside this ring so a thumb sliding to move does not
    /// land on the closed chat slot.
    double stickHitRadius() const;
    double stickApproachBottom() const;
    std::array<Rect, 5> hitBounds() const;
    Vec2 presetCentre() const { return presetCentre_; }

    bool attackPressed() const { return attack_.held; }
    bool retractPressed() const { return retract_.held; }

    /// True after a short tap on R (released before the long-press threshold).
    /// Consumed: one call clears it so a held frame does not re-fire the swap.
    bool consumeSwapRowsTap();
    bool consumePresetTap();

    /// True once R has been held past the long-press threshold and is still
    /// down -- MenuSystem arms a sticky L bank from this edge (the bank stays
    /// after release so a single finger can pick a tile).
    bool presetsHeld() const { return swap_.held && swapLong_; }

    void draw(Canvas&) const;

private:
    /// The contact bound to one control, if any. An id and a flag rather than
    /// a sentinel id: nothing promises a platform's finger ids avoid any
    /// particular value, and "no finger" is not a finger number.
    struct Contact {
        std::int64_t id = 0;
        bool held = false;
        bool is(std::int64_t other) const { return held && id == other; }
    };

    /// False until layout() has run. A control that has never been placed sits
    /// at the origin, and would otherwise claim every touch in the top-left
    /// corner of the first frame it is asked about.
    bool placed_ = false;
    bool presetOnly_ = false;
    Rect lobbyPresetBounds_;
    /// Everything shrinks by this together, and it is 1 on any viewport wide
    /// enough to lay the controls out side by side -- which is every
    /// landscape one. See layout().
    double scale_ = 1.0;
    /// Where the finger holding the stick is, relative to the stick's centre,
    /// clamped to the base. The knob is drawn at it and the direction is read
    /// off it, exactly as the reference's `knobOffset` is.
    Vec2 knob_{0, 0};
    Vec2 stickCentre_{0, 0};
    Vec2 attackCentre_{0, 0};
    Vec2 retractCentre_{0, 0};
    Vec2 swapCentre_{0, 0};
    Vec2 presetCentre_{0, 0};

    // Fingers can be down at once, and only their ids tell the streams
    // apart -- a position cannot, once two of them are moving.
    Contact stick_;
    Contact attack_;
    Contact retract_;
    Contact swap_;
    Contact preset_;

    double swapDownAt_ = -1.0;
    bool swapLong_ = false;
    bool swapTapPending_ = false;
    bool presetTapPending_ = false;

    bool hitsPreset(double x, double y) const;
    void moveKnob(double x, double y);
};

} // namespace flix::ui
