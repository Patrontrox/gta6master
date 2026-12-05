#pragma once

// Playing as another character, clothes and the wardrobe.
//
// Ported from Z-ROX (github.com/Shaun-Fong/Z-ROX, GPL-3.0-or-later): the player switch (a new ped
// of the chosen model takes the player's place through CHANGE_PLAYER_PED, the player's own ped is
// kept aside), the outfit commands, and the engine addresses for Scarlett 1.0.2.1. Every engine
// function is checked against the bytes Z-ROX expects before it is called.

#include <cstdint>
#include <string>
#include <vector>

namespace character_features {

enum class Character { Jason, Lucia, Mandy, Count };

struct Clothing {
    std::uint32_t hash{};
    std::uint32_t variant{};
    std::string name;      // Game text, or a hex label when the game has none.
    bool clothing{};       // An item definition that is not hair (head and body are not).
};

struct CatalogItem {
    std::uint32_t hash{};
    std::string name;
};

struct State {
    bool swapped{};                 // Playing as another character.
    bool mandy_as_lucia{};          // The Mandy look with Lucia's clothes.
    bool busy{};                    // A switch or dressing is in progress.
    std::vector<Clothing> worn;     // Last read of what the player wears.
    std::vector<CatalogItem> catalog;
    std::vector<bool> saved_slots;  // Which outfit slots hold an outfit.
};

inline constexpr int kOutfitSlots = 5;

bool available() noexcept;
bool play_as(Character character);
bool mandy_with_lucia_clothes();   // Plays as Mandy dressed in what Lucia wears (or last wore).
bool back_to_yourself();
bool clone_player();               // A copy of the player beside them, dressed alike.

bool refresh_clothes();
bool take_off(std::uint32_t hash);
bool take_off_all_clothes();
bool put_clothes_back();
bool restore_first_outfit();       // What the character wore before the trainer first changed it.
bool save_outfit(int slot);
bool wear_outfit(int slot);

bool load_catalog();               // Every item of the kinds of clothing the player wears now.
bool wear_item(std::uint32_t hash);

// Saved outfits from Save Garage: Jason's list (as Jason) or Lucia's (as Lucia or the Mandy look).
std::vector<std::string> outfit_names(bool jason);
bool wear_preset_outfit(bool jason, int index);

// The game's own text for an item (clothing, vehicle part...), or empty. Game script thread only.
std::string game_item_name(std::uint32_t hash);

State state();

// The player's own ped, kept hidden while playing as another character (low, high words; 0 when none).
void kept_original(std::uint64_t& low, std::uint64_t& high) noexcept;   // Game script thread only.
void tick();      // Game script thread only.
void restore();   // Game script thread only: back to the player's own ped.

} // namespace character_features
