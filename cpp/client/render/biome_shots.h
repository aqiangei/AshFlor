#pragma once

#include "client/ui/draw.h"
#include "shared/game/config.h"
#include "shared/game/components.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace flix::biome_art {

// All shapes face east in a 20-unit square. No persistent paths or sprite sheets are
// allocated per projectile. The caller owns flash, scale and colour tint.
inline void shape(Canvas& c, std::uint32_t fill, std::uint32_t edge,
                  std::initializer_list<Vec2> vertices, float width = 1.7f) {
    auto point = vertices.begin();
    c.beginPath();
    c.moveTo(point->x, point->y);
    while (++point != vertices.end()) c.lineTo(point->x, point->y);
    c.closePath();
    ui::setFill(c, fill);
    c.fill();
    ui::setStroke(c, edge);
    c.setLineWidth(width);
    c.stroke();
}

inline void stone(Canvas& c, bool hot) {
    shape(c, 0x92654c, 0x584337, {{-9,1},{-6,-7},{2,-9},{9,-4},{8,5},{1,9},{-7,7}});
    shape(c, hot ? 0xf29b47 : 0x694d41, 0x684537, {{-7,-2},{-2,0},{1,-5},{1,1},{6,4},{0,3},{-3,6},{-3,2}}, 1);
}

inline bool drawShot(Canvas& c, std::string_view id, Rarity rarity, Vec2 at,
                     double diameter, double angle) {
    if (diameter <= 0) return false;
    const bool electron = id == "electron_missile" || id == "arctic_electron_missile" ||
                          id == "magic_electron_missile";
    const bool star = id == "void_stardust" || id == "magic_void_stardust";
    const bool berry = id == "arctic_blueberries" || id == "magic_arctic_blueberries";
    if (!electron && !star && !berry && id != "arctic_icicle" && id != "arctic_snowball" &&
        id != "arctic_snowflake" && id != "void_thorn" && id != "void_plasma" &&
        id != "void_fire_bomb" && id != "void_gamma_ray" && id != "antibody" &&
        id != "diamond" && id != "meteor" && id != "spikeball" && id != "bomb" &&
        id != "laser" && id != "bubble" && id != "coral" && id != "glass") return false;
    c.save();
    c.translate(at.x, at.y);
    c.rotate(angle);
    c.scale(diameter / 20, diameter / 20);
    c.setLineJoin("round");
    constexpr auto ice = 0xa3ddeb, glacier = 0x567fa7, violet = 0x72568e, honey = 0xe9b450;
    if (id == "meteor") {
        stone(c, true);
    } else if (id == "arctic_icicle" || id == "glass") {
        shape(c, id == "glass" ? 0xc4ebdc : ice, glacier, {{-9,-6},{10,0},{-9,6},{-5,0}});
        shape(c, 0x78aac7, glacier, {{-6,0},{7,0},{-8,5}}, .8f);
    } else if (id == "arctic_snowball") {
        ui::disc(c, {}, 9, 0xe1f1ed, 0x8fb6cc, 2);
        shape(c, ice, 0x8fb6cc, {{-7,-2},{-3,3},{4,5},{1,7},{-5,6}}, 1);
    } else if (id == "arctic_snowflake") {
        shape(c, ice, glacier, {{-2,-9},{2,-9},{2,-3},{7,-6},{9,-3},{4,0},{9,3},{7,6},
                                 {2,3},{2,9},{-2,9},{-2,3},{-7,6},{-9,3},{-4,0},{-9,-3},{-7,-6},{-2,-3}});
    } else if (berry) {
        ui::disc(c, {}, 9, id == "arctic_blueberries" ? 0x747ed1 : 0xa785da, 0x4d548b, 2);
        shape(c, 0x484a79, 0x484a79, {{-5,0},{-1,-2},{0,-5},{2,-1},{5,0},{1,2},{0,5},{-2,2}}, 1);
    } else if (id == "spikeball" || id == "void_thorn") {
        const bool thorn = id == "void_thorn";
        shape(c, thorn ? 0xc99ad9 : 0x778aa2, thorn ? violet : 0x354357,
              {{-9,-5},{9,0},{-9,5},{-5,0}}, 2);
    } else if (id == "void_gamma_ray" || id == "laser") {
        // Gamma rays have an elongated collision envelope. Match the shared aspect ratio.
        const bool gamma = id == "void_gamma_ray";
        const double w = gamma ? 10 * referencePetalHalfWidth(id, rarity) /
                                     referencePetalLengthRadius(id, rarity) : 2.5;
        shape(c, gamma ? 0xaddc62 : 0x84dacc, gamma ? 0x608943 : 0x3a8e88,
              {{-9,-w},{7,-w},{10,0},{7,w},{-9,w},{-7,0}}, .8f);
    } else if (id == "void_plasma") {
        shape(c,0xdc8dce,violet,{{-10,0},{1,-8},{7,-6},{9,0},{7,6},{1,8}});
        shape(c,0xf1cb81,violet,{{-5,2},{1,-4},{1,-1},{6,-2},{0,4},{0,1}},1);
    } else if (star) {
        shape(c,id=="void_stardust" ? honey : 0xcca4de,0x91674d,
              {{-9,0},{-3,-3},{0,-9},{3,-3},{9,0},{3,3},{0,9},{-3,3}});
    } else if (id == "bomb" || id == "void_fire_bomb") {
        const bool fire = id == "void_fire_bomb";
        shape(c, honey, 0x974a38, {{-9,-6},{1,-2},{0,3},{-9,6},{-6,0}});
        ui::disc(c,{2,0},7,fire ? 0xd65e44 : 0x635673,fire ? 0x973931 : 0x433f52,2);
    } else if (id == "antibody") {
        shape(c,0x5ec9a9,0x337d78,{{-9,-3},{-2,-3},{5,-9},{9,-5},{4,0},{9,5},{5,9},{-2,3},{-9,3}});
    } else if (id == "bubble") {
        ui::disc(c,{},9,0xea9892,0xb96066,2);
        ui::disc(c,{},4,0xcd707c,0xb96066,1);
    } else if (id == "diamond") {
        shape(c,ice,glacier,{{-9,-4},{-4,-8},{9,0},{-4,8},{-9,4}});
        shape(c,0x76b7ca,glacier,{{-4,-7},{-4,7},{1,0}},1);
    } else if (id == "coral") {
        shape(c,0xe17a66,0xa55049,{{-9,0},{-5,-5},{-1,-3},{2,-7},{9,-4},{3,1},{5,6},{-3,5}});
    } else if (electron) {
        const auto body = id=="arctic_electron_missile" ? 0x66aed6 : id=="magic_electron_missile" ? 0xca98df : 0x67c5b5;
        shape(c,body,0x465c80,{{-9,-6},{4,-5},{10,0},{4,5},{-9,6},{-5,0}});
        shape(c,0xf3d28a,0x826950,{{-5,1},{0,-4},{0,-1},{5,-1},{0,4},{0,1}},1);
    }
    c.restore();
    return true;
}

inline void drawSpill(Canvas& c, GroundEffectKind kind, Vec2 at, double radius, double zoom,
                      bool simplified, double seconds = 0.0, std::uint32_t seed = 0, bool animate = true) {
    using K = GroundEffectKind;
    std::uint32_t fill, edge;
    switch (kind) {
        case K::AcidSpill: fill=0x93cf54; edge=0x507c3a; break;
        case K::LavaSpill: fill=0xed803e; edge=0xac4732; break;
        case K::OilSpill: fill=0x604b51; edge=0x392f3b; break;
        case K::NitrogenSpill: fill=0xa0daec; edge=0x5389a6; break;
        case K::LatrineSpill: fill=0x906544; edge=0x60422f; break;
        case K::ElixirSpill: fill=0xd3d96d; edge=0x8d9d47; break;
        default: fill=0xd65962; edge=0x8e3846; break;
    }
    // Only the interior pattern changes. The outer line remains the server radius.
    ui::setFill(c,fill,.46);
    c.fillCircle(at.x,at.y,radius);
    ui::setStroke(c,edge,.85);
    c.setLineWidth(static_cast<float>(std::clamp(2.0*zoom,1.0,3.0)));
    c.strokeCircle(at.x,at.y,radius);
    if (simplified || radius < 10) return;
    c.save();
    c.translate(at.x,at.y);
    c.scale(radius/10,radius/10);
    ui::setStroke(c,edge,.55);
    c.setLineWidth(.65f);
    if (kind==K::LavaSpill || kind==K::NitrogenSpill) {
        c.beginPath();
        c.moveTo(-7,-3); c.lineTo(-2,-1); c.lineTo(1,5); c.lineTo(4,6);
        c.moveTo(-2,-1); c.lineTo(1,-4); c.lineTo(6,-5);
        c.stroke();
    } else if (kind==K::ElixirSpill) {
        c.beginPath(); c.moveTo(-4,0); c.lineTo(4,0); c.moveTo(0,-4); c.lineTo(0,4); c.stroke();
    } else {
        c.strokeCircle(-4,-2,2); c.strokeCircle(3,3,1.6f); c.strokeCircle(5,-2,1);
    }
    // Keep the gameplay edge and the symbol fixed. Two offset ripples
    // fade out before reaching the rim, so the loop has no visible seam.
    if (animate && radius >= 18.0 && kind != K::Blood) {
        const double cycle = seconds * 0.72 + (seed % 37) / 37.0;
        for (int i = 0; i < 2; ++i) {
            const double phase = cycle + i * 0.5;
            const double t = phase - std::floor(phase);
            const double start = (seed % 11) * 0.57 + i * 3.14 + t * 0.42;
            ui::setStroke(c, 0xfffbe6, 1.52 * t * (1.0 - t));
            c.setLineWidth(0.42f);
            c.beginPath();
            c.arc(0, 0, static_cast<float>(2.1 + 6.8 * t),
                  static_cast<float>(start), static_cast<float>(start + 1.45));
            c.stroke();
        }
    }
    c.restore();
}

} // namespace flix::biome_art
