#pragma once
// World <-> screen mapping.
//
// Two decisions here look wrong in isolation and are not.
//
//  * Zoom is flat. `Graphics.zoomLevel` (src/graphics/core.ts) is 1.0 -- the
//    player's zoom setting times whatever a petal asks for -- and the world
//    transform is nothing but ctx.scale(zoomLevel, zoomLevel)
//    (src/graphics/render.ts). This camera keeps that, and it is NOT what
//    stops the game zooming out when the window is resized: the viewport it
//    is handed is in DESIGN units, not pixels, so it spans at most the same
//    1920x1080 of world at every window size and on every display -- exactly
//    that at 16:9, and less on the short axis of any other shape. The scale
//    that absorbs the window's real size is a single base transform on the
//    whole frame (see kDesignWidth in client/app_internal.h), applied to the world
//    and the HUD together.
//
//    That togetherness is the point. This camera did once scale its own zoom
//    by viewportHeight/1080, and it shrank every world-unit metric in the
//    renderer to 0.667x at 720p while the HUD, which knew nothing about it,
//    stayed put. A camera cannot fix a window size on its own; only something
//    above both layers can.
//
//  * The camera follows the flower's drawn position as far as the viewport
//    fits on the map. Near an edge, the flower moves off screen centre.

#include "client/ease.h"
#include "shared/game/realm.h"

namespace flix {

class Camera {
public:
    void setWorldExtent(Vec2 extent, bool fitZoomRange = false, bool followEdges = false) {
        extent_ = extent;
        fitZoomRange_ = fitZoomRange;
        followEdges_ = followEdges;
    }

    // Move only the magic antennae's look-ahead. The flower, including a
    // teleport or a terrain correction, stays on its current drawn position.
    void advanceAimLookAhead(bool active, double angle, double dt) {
        if (!active && aimLookAhead_ == Vec2{}) return;
        const Vec2 target = active ? Vec2::fromAngle(angle, 80.0) : Vec2{};
        static const double tau = easeTimeConstant(0.25);
        easeToward(aimLookAhead_, target, tau, dt);
        if ((aimLookAhead_ - target).lengthSq() < 1e-8) aimLookAhead_ = target;
    }

    void clearAimLookAhead() { aimLookAhead_ = {}; }
    void followFlower(Vec2 drawn) { snapTo(drawn + aimLookAhead_); }

    void snapTo(Vec2 target) {
        target_ = target;
        const double z = zoom();
        const Vec2 viewport{viewportWidth_ / z, viewportHeight_ / z};
        centre_ = boundedViewportCentre(target, viewport, extent_);
        if (!followsMapEdges(viewport)) return;
        // Continue following at one eighth speed once the view reaches an edge.
        // This reveals at most one sixteenth of the viewport outside the map.
        // The in-map portion is inside the server's existing bounded view.
        const Vec2 inside{std::clamp(target.x, 0.0, extent_.x), std::clamp(target.y, 0.0, extent_.y)};
        centre_ += (inside - centre_) * 0.125;
    }

    bool followsMapEdges(Vec2 viewport) const {
        return followEdges_ && !fitZoomRange_ &&
            viewport.x < extent_.x - 1e-6 && viewport.y < extent_.y - 1e-6;
    }

    void offsetTarget(Vec2 offset) {
        const double z = zoom();
        const Vec2 viewport{viewportWidth_ / z, viewportHeight_ / z};
        snapTo((followsMapEdges(viewport) ? target_ : centre_) + offset);
    }

    /// The visible extent in DESIGN units -- Window::width()/height(), never
    /// a pixel count. Feeding it pixels is what makes a HiDPI display show
    /// twice as much world as everyone else.
    void setViewport(int width, int height, double uiScale = 1.0) {
        viewportWidth_ = width;
        viewportHeight_ = height;
        uiScale_ = uiScale;
    }

    /// World units -> design units: the player's setting times what the worn
    /// loadout asks for, the same product as Graphics.zoomLevel. Independent
    /// of the window size and of the display's pixel density, both of which
    /// are absorbed by the frame's base transform. Undo the optional interface
    /// multiplier so a UI preference cannot change the world view.
    double zoom() const {
        const double z = userZoom * loadoutZoom / uiScale_;
        const double requested = std::isfinite(z) && z > 0.0 ? z : 1.0;
        if (!(extent_.x > 0.0 && extent_.y > 0.0)) return requested;
        const double cover = std::max(viewportWidth_ / extent_.x, viewportHeight_ / extent_.y);
        const double base = loadoutZoom / uiScale_;
        const double minimum = kMinimumUserCameraZoom * base;
        if (fitZoomRange_ && std::isfinite(base) && base > 0.0 && minimum < cover) {
            // In a small Wave room the old clamp can swallow the whole zoom range.
            // Fit the widest setting to the floor and keep room to zoom out from
            // the default, even when worn petals would already show the whole room.
            const double normal = std::max(base, cover * 1.25);
            if (userZoom >= 1.0) return normal * userZoom;
            const double t = (userZoom - kMinimumUserCameraZoom) / (1.0 - kMinimumUserCameraZoom);
            return lerp(cover, normal, std::clamp(t, 0.0, 1.0));
        }
        return std::max(requested, cover);
    }

    Vec2 worldToScreen(Vec2 world) const {
        const double z = zoom();
        return {
            (world.x - centre_.x) * z + viewportWidth_ * 0.5,
            (world.y - centre_.y) * z + viewportHeight_ * 0.5,
        };
    }

    Vec2 screenToWorld(Vec2 screen) const {
        const double z = zoom();
        return {
            (screen.x - viewportWidth_ * 0.5) / z + centre_.x,
            (screen.y - viewportHeight_ * 0.5) / z + centre_.y,
        };
    }

    /// The world rectangle currently on screen, grown by `margin` world units.
    /// Used to skip drawing anything outside it.
    Rect visibleWorld(double margin = 0) const {
        const double z = zoom();
        const double halfW = viewportWidth_ * 0.5 / z + margin;
        const double halfH = viewportHeight_ * 0.5 / z + margin;
        return {centre_.x - halfW, centre_.y - halfH, halfW * 2, halfH * 2};
    }

    Vec2 centre() const { return centre_; }
    int viewportWidth() const { return viewportWidth_; }
    int viewportHeight() const { return viewportHeight_; }

    /// Player-controlled zoom: the settings value the wheel and the zoom keys
    /// move, with the lower limit shared with the server's viewport check.
    double userZoom = 1.0;
    /// What the worn loadout asks for: the smallest cameraZoom on the active
    /// bar, or 1 -- see loadoutCameraZoom. Antennae and observer are the
    /// petals that set one, and they are the only way to see more of the
    /// world than the default view, which is what makes them worth wearing.
    /// The client's to apply: the server never sends it, and works the same
    /// figure out only to bound the viewport a client may claim
    /// (claimableViewport, server/game_server.cpp).
    double loadoutZoom = 1.0;

    bool loadoutZoomInMotion() const { return loadoutZoomInMotion_; }

    void approachLoadoutZoom(double target, double dt) {
        loadoutZoomInMotion_ = false;
        if (!(target > 0.0) || !std::isfinite(target)) return;
        const double gap = std::log(target / loadoutZoom);
        if (std::abs(gap) < 0.002) {
            loadoutZoom = target;
            return;
        }
        // Smooth in log space so high-tier zoom changes have the same feel
        // as small ones.
        loadoutZoomInMotion_ = dt > 0.0;
        loadoutZoom *= std::exp(gap * (1.0 - std::exp(-18.0 * std::clamp(dt, 0.0, 0.05))));
    }

private:
    bool loadoutZoomInMotion_ = false;
    bool fitZoomRange_ = false;
    bool followEdges_ = false;
    Vec2 aimLookAhead_{};
    Vec2 target_{};
    Vec2 centre_;
    Vec2 extent_;
    int viewportWidth_ = 1280;
    int viewportHeight_ = 720;
    double uiScale_ = 1.0;
};

} // namespace flix
