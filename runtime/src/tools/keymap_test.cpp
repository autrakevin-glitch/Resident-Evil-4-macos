// KeymapTest: the keyboard and mouse bindings without a window or a game. Prints what fails; exit code 1 if anything does.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "input/button_prompts.h"
#include "input/keymap_state.h"

using namespace nj::runtime::input;

static int g_bad = 0, g_all = 0;
#define CHECK(x) do { ++g_all; if (!(x)) { ++g_bad; std::printf("FAILS line %d: %s\n", __LINE__, #x); } } while (0)

namespace {
// The host publishes 60 times a second, the game reads every second state (or never, while loading).
struct Rig {
    std::unique_ptr<KeyStates> ks = std::make_unique<KeyStates>();
    std::unique_ptr<Resolver> rs = std::make_unique<Resolver>();
    Keymap m = default_keymap();
    Situation s;
    uint32_t pub = 100, read = 100, ms = 10000;
    int every = 2;
    Resolved r;
    uint64_t game = 0;      // keys the game has now
    int presses[LK_COUNT] = {};   // new presses the game has seen
    Rig(uint8_t ctx = CtxScene) { s.ctx = ctx; tick(4); }
    void tick(int n = 1) {
        while (n-- > 0) {
            ms += 16;
            ks->step(pub + 1, read, ms);
            r = rs->step(m, *ks, s, pub + 1, read);
            ++pub;
            if (every && pub % every == 0) {
                read = pub;
                for (int i = 0; i < LK_COUNT; ++i)
                    if ((r.keys & ~game) >> i & 1) ++presses[i];
                game = r.keys;
            }
        }
    }
    int idx(const char* k) { return source_index(parse_source(k)); }
    void down(const char* k) { ks->press(idx(k)); }
    void up(const char* k) { ks->release(idx(k)); }
    bool has(int key) const { return r.keys >> key & 1; }
};
std::string read_all(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
bool same(const Keymap& a, const Keymap& b) {
    for (int i = 0; i < ActCount; ++i)
        for (int k = 0; k < kSlots; ++k)
            if (!(a.slot[i][k] == b.slot[i][k])) return false;
    return true;
}
}  // namespace

// The key shown for a button must be one that the game takes as that button: it is pressed here and the game's side is looked at.
static void prompts_tell_the_truth(const Keymap& m) {
    struct Ask { int button; uint64_t want; bool menu, scene, cut, bino; };
    const Ask asks[] = {{PbA, lk(LK_A), true, true, true, false}, {PbB, lk(LK_B), true, true, true, true}, {PbX, lk(LK_X), true, true, false, false},
                        {PbY, lk(LK_Y), true, true, false, false}, {PbL, lk(LK_LB), true, true, true, false}, {PbR, lk(LK_RB), true, true, true, false}};
    for (const Ask& a : asks)
        for (int sit = 0; sit < 4; ++sit) {
            if (!(sit == 0 ? a.menu : sit == 1 ? a.scene : sit == 2 ? a.cut : a.bino)) continue;
            Rig g(sit == 0 ? CtxMenu : sit == 2 ? CtxCutscene : CtxScene);
            g.m = m;
            g.s.qte = sit == 1 || sit == 2;
            g.s.binoculars = sit == 3;
            g.tick(60);
            const PromptKeys k = prompt_keys(a.button, m, g.s);
            CHECK(k.n == 1);
            if (k.n != 1) continue;
            CHECK(!(g.game & a.want));
            if (k.src[0] >= 512 + 17) g.ks->notch(k.src[0]); else g.ks->press(k.src[0]);
            bool got = false;
            for (int i = 0; i < 12; ++i) { g.tick(); got = got || (g.game & a.want) == a.want; }
            CHECK(got);
            if (!got) std::printf("   button %d, moment %d\n", a.button, sit);
        }
}

int main() {
    const std::string dir = (std::filesystem::temp_directory_path() / ("nj_keymap_" + std::to_string(std::rand()))).string();
    std::filesystem::create_directories(dir);
    const std::string file = dir + "/input.ini";
    const Keymap def = default_keymap();

    // defaults: every name is understood, nothing is used twice at the same moment
    for (int a = 0; a < ActCount; ++a)
        for (int k = 0; k < kSlots; ++k) {
            CHECK(!action(a).def[k] || def.slot[a][k].kind != Source::None);
            CHECK(find_conflict(def, a, def.slot[a][k]) < 0);
            CHECK(!source_reserved(def.slot[a][k]));
        }
    // every key survives name -> key -> name
    for (int c = 1; c < SDL_NUM_SCANCODES; ++c) {
        const Source s{Source::Key, c};
        if (!(parse_source(source_name(s)) == s)) std::printf("key %d = '%s'\n", c, source_name(s).c_str());
        CHECK(parse_source(source_name(s)) == s);
    }
    for (int b = 1; b <= 16; ++b) CHECK((parse_source(source_name({Source::MouseButton, b})) == Source{Source::MouseButton, b}));

    {   // fire, interact and accept are separate; so are run, reload and cancel
        Rig t;
        t.down("MB_LEFT"); t.tick(4);
        CHECK(t.has(LK_FIRE) && !t.has(LK_CK) && !t.has(LK_OK));
        t.up("MB_LEFT"); t.down("E"); t.tick(6);
        CHECK(!t.has(LK_FIRE) && t.has(LK_CK));
        t.up("E"); t.down("R"); t.tick(6);
        CHECK(t.has(LK_B) && !t.has(LK_CANCEL));
        t.up("R"); t.down("LSHIFT"); t.tick(6);
        CHECK(!t.has(LK_B) && t.has(LK_CANCEL));
        t.up("LSHIFT"); t.down("SPACE"); t.tick(6);   // the knife must not send L: it blocks aiming
        CHECK(t.has(LK_KNIFE) && !t.has(LK_RELOCKON) && !t.has(LK_LB) && t.r.knife);
    }
    {   // a press shorter than a reading still arrives, once
        Rig t;
        t.down("E"); t.up("E"); t.tick(12);
        CHECK(t.presses[LK_CK] == 1 && !t.has(LK_CK));
        t.down("E"); t.up("E"); t.down("E"); t.up("E"); t.tick(20);
        CHECK(t.presses[LK_CK] == 3);
    }
    {   // wheel: one press per notch, in menus and as zoom
        Rig t(CtxMenu);
        for (int i = 0; i < 3; ++i) t.ks->notch(t.idx("MA_WD"));
        t.tick(60);
        CHECK(t.presses[LK_D] == 3 && !t.has(LK_D));
        Rig z;
        z.ks->notch(z.idx("MA_WU")); z.tick(1);
        CHECK(z.r.cy == 1.0f);
        z.tick(20);
        CHECK(z.r.cy == 0.0f);
    }
    {   // while the game is loading nothing is kept for later
        Rig t;
        t.every = 0; t.tick(60);
        for (int i = 0; i < 9; ++i) { t.down("E"); t.up("E"); t.ks->notch(t.idx("MA_WU")); }
        t.tick(60); t.every = 2; t.tick(20);
        CHECK(t.presses[LK_CK] == 0);
        t.down("W"); t.tick(4);
        CHECK(t.r.y == 1.0f);
    }
    {   // Esc opens the options and must not close them at once: a held key needs a new press after a change of context
        Rig t;
        t.down("ESCAPE"); t.tick(4);
        CHECK(t.has(LK_OPTION) && !t.has(LK_CANCEL));
        t.s.ctx = CtxMenu; t.tick(10);
        CHECK(!t.has(LK_CANCEL));
        t.up("ESCAPE"); t.tick(4); t.down("ESCAPE"); t.tick(4);
        CHECK(t.has(LK_CANCEL) && t.presses[LK_CANCEL] == 1);
        t.up("ESCAPE"); t.down("W"); t.tick(6);
        t.s.ctx = CtxScene; t.tick(4);          // walking goes on
        CHECK(t.r.y == 1.0f);
        t.s.ctx = CtxCutscene; t.down("ESCAPE"); t.tick(4);
        CHECK(t.has(LK_EV_CANCEL) && !t.has(LK_OPTION));
    }
    {   // an offered action (TAKE) shows a text, but the player goes on running; pressing it with Run held must not answer "cancel"
        Rig t;
        t.down("W"); t.down("LSHIFT"); t.tick(10);
        t.s.text = true; t.tick(6); t.s.text = false; t.tick(20);           // the label outlives the offer for a moment
        CHECK(t.r.y == 1.0f && t.has(LK_CANCEL) && t.presses[LK_CANCEL] == 1);
        t.down("E"); t.up("E"); t.tick(20);
        CHECK(t.presses[LK_CK] == 1 && t.presses[LK_CANCEL] == 1);
        for (int i = 0; i < 4; ++i) {                                       // the question opens, between scene, event and menu
            t.s.ctx = CtxCutscene; t.tick(6);
            t.s.ctx = CtxMenu; t.tick(6);
            t.s.ctx = CtxScene; t.tick(6);
        }
        CHECK(t.presses[LK_CANCEL] == 1);
        t.s.text = true; t.tick(20);                                        // a real message: a menu
        CHECK(!t.r.any && t.r.ctx == CtxMenu);
        t.down("E"); t.up("E"); t.tick(10);
        CHECK(t.presses[LK_OK] == 2);
        t.s.text = false; t.tick(30);                                       // answered: running again without letting go
        CHECK(t.r.y == 1.0f && t.has(LK_CANCEL));
    }
    {   // quick turn, standing and running: BACK held and a new press of CANCEL in the same reading
        for (int run = 0; run < 2; ++run) {
            Rig t;
            if (run) { t.down("W"); t.down("LSHIFT"); t.tick(8); }
            const int before = t.presses[LK_CANCEL];
            bool ok = false;
            uint64_t old = t.game;
            t.down("Q");
            for (int i = 0; i < 16; ++i) {
                t.tick();
                if (t.game != old) {
                    if ((t.game >> LK_BACK & 1) && (t.game & ~old) >> LK_CANCEL & 1) ok = true;
                    old = t.game;
                }
            }
            CHECK(ok);
            CHECK(t.presses[LK_CANCEL] <= before + 2 && !(t.game >> LK_BACK & 1));
        }
        Rig a;
        a.s.aiming = true; a.down("Q"); a.tick(6);
        CHECK(!a.has(LK_BACK));
    }
    {   // quick events ask for buttons
        Rig t(CtxCutscene);
        t.s.qte = true;
        t.down("MB_RIGHT"); t.down("SPACE"); t.tick(4);
        CHECK(t.has(LK_LB) && t.has(LK_RB));
        t.up("MB_RIGHT"); t.up("SPACE"); t.down("E"); t.down("LSHIFT"); t.tick(6);
        CHECK(t.has(LK_A) && t.has(LK_B) && !t.has(LK_LB));
    }
    {   // the menus work with an empty map, and their fixed keys give way
        Rig t(CtxMenu);
        t.m = Keymap{};
        t.down("RETURN"); t.down("DOWN"); t.tick(4);
        CHECK(t.has(LK_OK) && t.has(LK_D));
        t.up("RETURN"); t.up("DOWN"); t.down("ESCAPE"); t.tick(6);
        CHECK(t.has(LK_CANCEL));
        t.up("ESCAPE"); t.tick(4);
        t.m.slot[ActMenuExamine][0] = parse_source("RETURN");
        t.down("RETURN"); t.tick(4);
        CHECK(t.has(LK_Y) && !t.has(LK_OK));
    }
    {   // focus lost, menu closed: nothing stays held
        Rig t;
        t.down("W"); t.down("MB_RIGHT"); t.tick(4);
        t.ks->release_all(); t.tick(2);
        CHECK(!t.r.any);
        t.up("W"); t.tick(4);                    // a late release changes nothing
        CHECK(!t.r.any);
    }

    // conflicts: only within the same moment
    CHECK(find_conflict(def, ActReload, parse_source("E")) == ActInteract);
    CHECK(find_conflict(def, ActReload, parse_source("RETURN")) < 0);          // skip and accept, never while playing
    CHECK(find_conflict(def, ActInventory, parse_source("MB_RIGHT")) >= 0);    // the inventory key works in menus too

    // file: save, load, swap, clear, reserved keys
    bindings_load(file);
    CHECK(same(keymap(), def));
    keymap_assign(ActFire, 1, parse_source("MB_X2"));
    keymap_assign(ActAim, 0, Source{});
    keymap_assign(ActRun, 0, parse_source("F10"));
    CHECK(keymap().slot[ActRun][0] == def.slot[ActRun][0]);
    keymap_swap(ActReload, 0, parse_source("E"), ActInteract);
    CHECK(keymap().slot[ActReload][0] == parse_source("E") && keymap().slot[ActInteract][0] == parse_source("R"));
    const Keymap saved = keymap();
    bindings_load(file);
    CHECK(same(keymap(), saved));                 // the emptied one stays empty too
    CHECK(keymap().slot[ActAim][0].kind == Source::None);
    CHECK(!std::filesystem::exists(file + ".tmp"));
    keymap_reset(ActReload);
    CHECK(keymap().slot[ActReload][0] == def.slot[ActReload][0] && keymap().slot[ActFire][1].kind == Source::MouseButton);
    keymap_reset(-1);
    bindings_load(file);
    CHECK(same(keymap(), def));

    // damaged files
    const std::string good = read_all(file);
    CHECK(good.size() > 500);
    Keymap m;
    for (size_t cut = 0; cut < good.size(); cut += 37) {   // cut in the middle: what is there is read, the rest keeps its default
        std::ofstream(file, std::ios::trunc | std::ios::binary) << good.substr(0, cut);
        read_keymap(file, m);
        CHECK(find_conflict(m, ActFire, m.slot[ActFire][0]) < 0 && m.slot[ActForward][0].kind != Source::None);
    }
    { std::ofstream f(file, std::ios::trunc | std::ios::binary); std::srand(7); for (int i = 0; i < 200000; ++i) f.put((char)(std::rand() >> 5)); }
    CHECK(!read_keymap(file, m) && same(m, def));
    std::ofstream(file, std::ios::trunc) << "###GAMEPLAY\n###KEYBOARD\nFIRE = NOSUCHKEY\nRUN = F10\nNOTHING = E\nAIM = K\nMAP = 00000\n= =\n";
    CHECK(read_keymap(file, m) && m.slot[ActFire][0] == def.slot[ActFire][0] && m.slot[ActRun][0] == def.slot[ActRun][0]);
    CHECK(m.slot[ActAim][0] == parse_source("K") && m.slot[ActMap][0].kind == Source::None);

    // the format of RE4 UHD
    std::ofstream(file, std::ios::trunc) << "###MENUS\r\n###KEYBOARD\r\nKEY_OK = J\r\n###XINPUT_CONTROLLER_A\r\nKEY_FIRE = B\r\n###GAMEPLAY\r\n###KEYBOARD\r\n"
                                            "KEY_FORWARD = I\r\nKEY_KAMAE = LCONTROL\r\nKEY_LB = X\r\nKEY_A = G\r\nKEY_FIRE = MB_MIDDLE\r\nMA = MA_UP\r\n";
    CHECK(read_keymap(file, m));
    CHECK(m.slot[ActForward][0] == parse_source("I") && m.slot[ActForward][1].kind == Source::None);
    CHECK(m.slot[ActAim][0] == parse_source("LCONTROL") && m.slot[ActFire][0] == parse_source("MB_MIDDLE"));
    CHECK(m.slot[ActMenuAccept][0] == parse_source("J") && m.slot[ActInteract][0] == parse_source("G"));

    // plain buttons, for a disc without the table
    CHECK(gc_buttons(lk(LK_FIRE)) == 0x0100 && gc_buttons(lk(LK_KAMAE)) == 0x0020 && gc_buttons(0) == 0);

    std::filesystem::remove_all(dir);
    prompts_tell_the_truth(default_keymap());
    {   // and with the player's own keys: it follows them
        Keymap m = default_keymap();
        m.slot[ActInteract][0] = parse_source("G"); m.slot[ActRun][0] = parse_source("MB_X1"); m.slot[ActKnife][0] = Source{};
        m.slot[ActMenuAccept][0] = parse_source("SPACE"); m.slot[ActMenuMove][0] = parse_source("H");
        prompts_tell_the_truth(m);
        Situation s; s.ctx = CtxScene;
        CHECK(prompt_keys(PbA, m, s).src[0] == source_index(parse_source("G")));
        CHECK(prompt_keys(PbL, m, s).src[0] == source_index(parse_source("MB_MIDDLE")));   // the second key when the first is empty
        m.slot[ActKnife][1] = Source{};
        CHECK(prompt_keys(PbL, m, s).n == 0);   // nothing assigned: the button of the pad stays
    }
    std::printf("%d checks, %d failed\n", g_all, g_bad);
    return g_bad ? 1 : 0;
}
