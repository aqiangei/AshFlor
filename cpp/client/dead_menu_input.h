#pragma once
#include "client/ui/menus.h"

namespace flix {

// The regular menu handler also queues slot swaps and dungeon entry.
// While down, accept only panel shortcuts and keep preset chords separate.
template<class Pressed>
MenuId deadMenuShortcut(const ClientSettings& settings, bool blocked, Pressed pressed) {
    if (blocked) return MenuId::None;
    for (MenuId menu : {MenuId::Inventory, MenuId::Talents, MenuId::Crafting}) {
        const Key key = settings.hotkeys[static_cast<std::size_t>(menu)];
        if (key != Key::Unknown && pressed(key)) return menu;
    }
    return MenuId::None;
}

} // namespace flix
