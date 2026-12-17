// What an object offers in its pie menu: its TTAB interactions, named from
// its TTAs strings. Without the VM there is no check tree to run, so every
// interaction except the debug ones is listed (so "Repair" shows on things
// that aren't broken, until the VM can run the tests).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "files/content.h"

namespace ts {

struct Interaction {
    std::string name;      // may hold submenus, "Play/Chess"
    uint16_t action = 0, test = 0;   // BHAV ids
    uint32_t flags = 0;
    int number = -1;                 // the TTA number, when the menu came from the game's code
    int16_t param = -1;              // an entry its check tree named: what it is about (parameter 0)
};

struct ObjectMenu {
    std::string object_name;
    std::vector<Interaction> items;
};

// The menu of the object with this GUID. Parts of multi-tile objects use
// their lead object's table.
ObjectMenu object_menu(Content &content, uint32_t guid);

} // namespace ts
