#pragma once
// Keyboard and mouse bindings: one entry per ACTION of the game, two keys (or mouse buttons, or wheel notches) per action.
//
// The game does not read buttons, it reads 38 "logical keys" (Key, game/pad.cpp: KAMAE = aim, FIRE, CK = interact, RUN...). On a
// GameCube pad several of them share a button (A = fire + interact + accept, B = run + reload + cancel). Here every action turns on
// its own logical keys, so each one can have its own key; hle/pad.cpp delivers them (PadState::keys).
//
// File: input.ini, in the format of RE4 UHD (###GAMEPLAY / ###MENUS, ###KEYBOARD, NAME = KEY, one line per key). The KEY_* names of
// the UHD are still read; the ones we write are the ids of the table in bindings.cpp.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nj::runtime::input {

// Logical keys of the game: bit i = entry i of Key_type_tbl.
enum LKey : int {
    LK_FORWARD, LK_BACK, LK_RIGHT, LK_LEFT, LK_KAMAE, LK_RELOCKON, LK_RUN, LK_FIRE, LK_180TURN, LK_ASHLEY, LK_CK, LK_KNIFE,
    LK_ST, LK_OPTION, LK_C_U, LK_C_D, LK_Y, LK_X, LK_B, LK_A, LK_SSCRN, LK_MAP, LK_LB, LK_RB, LK_U, LK_D, LK_R, LK_L, LK_Z,
    LK_EV_CANCEL, LK_CANCEL, LK_OK, LK_LL, LK_LR, LK_LD, LK_LU, LK_C_R, LK_C_L, LK_COUNT
};
constexpr uint64_t lk(int i) { return 1ull << i; }

// When an action listens. An action can listen in several.
// The last three are the moments when the game waits for a quick-time event (Ask): their keys may be used for anything else too.
enum Context : uint8_t { CtxScene = 1, CtxCutscene = 2, CtxMenu = 4, CtxAskTap = 8, CtxAskAB = 16, CtxAskLR = 32 };

// What the action the game is offering wants from the pad. It is the number of the button in the game's own list (cActionButton::set):
// 2 and 0xD: A or B again and again; 4: A and B together; 3: L and R together; 9 and 0xA: L or R alone.
enum Ask : uint8_t { AskNone, AskTapA, AskTapB, AskAB, AskLR, AskL, AskR, AskCount };

enum Act : int {
    ActForward, ActBack, ActLeft, ActRight, ActRun, ActQuickTurn, ActInteract,
    ActAim, ActFire, ActReload, ActKnife, ActZoomIn, ActZoomOut,
    ActAshley, ActInventory, ActMap, ActPause,
    ActCounter,   // not for the game: shows or hides the performance counter (launcher/settings_menu.cpp)
    ActLookUp, ActLookDown, ActLookLeft, ActLookRight,
    ActSkip,
    ActQteTap, ActQteAB, ActQteLR,   // the two keys of ActQteAB and ActQteLR are pressed together: not two ways of doing the same
    ActMenuUp, ActMenuDown, ActMenuLeft, ActMenuRight, ActMenuAccept, ActMenuBack, ActMenuMove, ActMenuExamine, ActMenuPrev, ActMenuNext,
    ActCount
};

struct Action {
    const char* id;      // name in input.ini
    const char* label;   // text of the menu (translation key)
    const char* group;   // heading of the menu (translation key)
    const char* hint;    // help line (translation key), may be null
    uint8_t ctx;         // Context bits
    bool hold;           // keeps working if it was already held when the context changes (moving, aiming)
    uint64_t keys;       // logical keys it turns on
    const char* def[2];  // default keys
};

struct Source {
    enum Kind : uint8_t { None, Key, MouseButton, WheelUp, WheelDown } kind = None;
    int code = 0;        // SDL_Scancode, or SDL_BUTTON_*
    bool operator==(const Source& o) const { return kind == o.kind && code == o.code; }
};

constexpr int kSlots = 2;
struct Keymap { Source slot[ActCount][kSlots]; };

const Action& action(int a);
Keymap default_keymap();

Source parse_source(std::string name);          // "LSHIFT", "MB_RIGHT", "MA_WU", "E"... None if unknown
std::string source_name(const Source& s);       // name for the file
bool source_index_ok(const Source& s);          // the port can listen to it
bool source_reserved(const Source& s);          // F10 (menu), F11, F12 (tests), Command: never assignable

// Reads a file into `m`. Anything it cannot understand is skipped; an action the file does not mention keeps its default. False if
// the file has no usable line (missing, damaged): `m` is then the default map.
bool read_keymap(const std::string& path, Keymap& m, int* lines = nullptr);
bool write_keymap(const std::string& path, const Keymap& m);   // through a temporary file: never half written

// Keys of the quick-time events. An empty box counts as the other one, two empty boxes as the default: an event can always be passed.
Source ask_source(const Keymap& m, int act, int slot);

// The other action that already answers to `s` in a context `a` shares, or -1.
int find_conflict(const Keymap& m, int a, const Source& s);

// The live map. It is changed by the menu and read by the keyboard source (both on the host thread).
void bindings_load(const std::string& path);
const Keymap& keymap();
void keymap_assign(int a, int slot, const Source& s);
void keymap_swap(int a, int slot, const Source& s, int other);   // `other` takes the key that `a` had in that slot
void keymap_reset(int a);                                        // -1: all

}
