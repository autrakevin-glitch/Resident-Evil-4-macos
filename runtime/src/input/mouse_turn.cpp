#include "input/mouse_turn.h"
#include "runtime/log.h"
#include "runtime/game_version.h"

#include "runtime/cpu_context.h"
#include "runtime/config.h"
#include "runtime/env.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace nj::runtime {
extern MMU* g_guest_mem;
}

// Compteurs du runtime, hors namespace (src/hle/gx.cpp).
extern uint64_t g_st_frames;
extern uint64_t g_stat_draws;

namespace nj::runtime::input {

namespace {

// Releves dans la decompilation, pas devines. Voir l'en-tete.
constexpr nj::runtime::GameAddr kPlayerPtr {0x803159F4};   // pPL, .sbss
// L'etat d'entree **du jeu**, pas le notre. Key = .bss:0x802E94D0
// (config/G4BE08/symbols.txt) ; KeyWork::on a +0x10, trg a +0x18
// (include/main.h). Lire ce que le jeu croit recevoir est le seul moyen de
// savoir pourquoi il annule une mise en joue.
constexpr nj::runtime::GameAddr kKey       {0x802E94D0};
constexpr uint32_t kKeyOn     = 0x10;
// cEm::flags_420 (include/em.h:201). Le bit 0x1000 **interdit de viser** :
// joyKamae() rend 0 tant qu'il est mis (src/game/pl_sub.cpp:796). Il bascule
// sur la touche logique 11, qui est la gachette L dans Key_type_tbl[0]
// (src/game/player.cpp:374).
constexpr uint32_t kFlags420  = 0x420;
constexpr uint32_t kRotOffset = 0xA0;         // cModel::rot
constexpr uint32_t kRotY      = kRotOffset + 4;

// La MEM1 du GameCube fait 24 Mo : 0x80000000 a 0x81800000. Un test du seul
// octet de poids fort contre 0x80 rejette donc tout le dernier tiers. C'est
// ce qui faisait echouer la visee verticale en silence : pWep valait
// 0x8118FC80, une adresse parfaitement valide, et le pointeur joueur ne
// passait que par chance.
inline bool in_mem1(uint32_t a) {
    return a >= 0x80000000u && a < 0x81800000u;
}

// Same speed as re4_tweaks (MouseTurning.cpp, type B): 450 points of mouse movement turn him by one radian at speed 100.
// A distance of the hand is an angle: the rate of the pictures has no say in it, and no movement is too small to count.
constexpr float kPointsPerRadian = 450.0f;
constexpr float kMaxTurn = 0.6f;   // in one reading of the pad (30 a second); the rest follows at the next ones

constexpr uint32_t kPos     = 0x94;   // cModel::pos
constexpr uint32_t kRoutine = 0xFC;   // cModel::xFC, xFD: index in Pl_func_tbl, in Pl_func_move_tbl
// CameraControl CamCtrl; its CameraQuasiFPS (camera behind the shoulder) is at 0x278 (include/cam_ctrl.h, cam_qfps.h).
constexpr nj::runtime::GameAddr kCamCtrl {0x80270604};
constexpr uint32_t kCamPlayerMat = 0x278 + 0x174;   // pl_mat, the player's matrix the camera goes by
constexpr uint32_t kCamView      = 0x278 + 0xA4;    // cam.param: pos, at

std::atomic<int> g_points{0};   // moved by the mouse and not yet seen by the game

float sensitivity() {
    static const float forced = [] {
        const char* e = NJ_ENV("NJ_MOUSE_SENS");
        return e ? (float) std::atof(e) : 0.0f;
    }();
    return forced > 0.0f ? forced : nj::runtime::Config::get().camera_sensitivity;   // F10
}

bool in_scene() {
    // Meme critere que l'autostart : la facade dessine quelques centaines de
    // primitives par image, le jeu plusieurs milliers. Ecrire dans la
    // structure du joueur pendant un menu n'aurait pas de sens.
    static uint64_t lf = 0, ld = 0;
    static bool yes = false;
    const uint64_t f = ::g_st_frames, d = ::g_stat_draws;
    if (f > lf + 15) {
        yes = ((d - ld) / (f - lf)) > 3000;
        lf = f;
        ld = d;
    }
    return yes;
}

} // namespace

// Le jeu dessine-t-il une vraie scene ? Expose pour que les sources
// d entree partagent cette detection au lieu d en recopier une chacune -
// la copie locale de NJ_FAKEAIM n a jamais arme, et son silence
// ressemblait a un resultat.
bool game_in_scene() { return in_scene(); }

// Signale tout changement de l'etat d'entree vu par le jeu, et surtout du
// drapeau qui interdit la visee. Sans ca, "Leon annule son tir" reste une
// impression ; avec, c'est un bit nomme a un instant precis.
// Tant que la visee est demandee, on efface le drapeau qui l'interdit.
//
// Le jeu ne l'efface que sur un **nouvel appui** (Key.trg bit 4,
// src/game/player.cpp:371). Quelqu'un qui maintient le clic droit n'en
// produit jamais : une fois le drapeau mis, la visee reste morte jusqu'au
// relachement. Sur manette le bouton L est deliberement une bascule ; au
// clavier c'est un piege invisible, et rien ne l'expose. On le neutralise
// donc pendant la visee plutot que d'esperer que personne n'y touche.
bool mouse_turn_enabled();   // definie plus bas

void unblock_aim(bool aiming) {
    if (!aiming || !mouse_turn_enabled() || !nj::runtime::g_guest_mem)
        return;
    MMU& mmu = *nj::runtime::g_guest_mem;
    const uint32_t pl = mmu.read32(kPlayerPtr);
    if (!in_mem1(pl))
        return;
    const uint32_t fl = mmu.read32(pl + kFlags420);
    if (fl & 0x1000)
        mmu.write32(pl + kFlags420, fl & ~0x1000u);
}

void game_state_watch() {
    static const bool dbg = NJ_ENV("NJ_INPUTDBG") != nullptr;
    if (!dbg || !nj::runtime::g_guest_mem)
        return;
    MMU& mmu = *nj::runtime::g_guest_mem;
    const uint32_t on_hi = mmu.read32(kKey + kKeyOn);
    const uint32_t on_lo = mmu.read32(kKey + kKeyOn + 4);
    uint32_t fl = 0;
    const uint32_t pl = mmu.read32(kPlayerPtr);
    if (in_mem1(pl))
        fl = mmu.read32(pl + kFlags420);

    static uint32_t l_hi = 0xFFFFFFFF, l_lo = 0xFFFFFFFF, l_fl = 0xFFFFFFFF;
    const bool blocked = (fl & 0x1000) != 0;
    if (on_hi != l_hi || on_lo != l_lo || (fl & 0x1000) != (l_fl & 0x1000)) {
        l_hi = on_hi; l_lo = on_lo; l_fl = fl;
        static int n = 0;
        if (n++ < 120)
            NJ_PRINTF("[Jeu] Key.on=%08X%08X  viser=%d  BLOQUE=%d (flags_420=%08X)\n",
                        on_hi, on_lo, (int) ((on_lo >> 4) & 1), (int) blocked, fl);
        std::fflush(stdout);
    }
}

bool mouse_turn_enabled() {
    // F10 "Mouse while not aiming" ; NJ_MOUSETURN le force pour les essais.
    static const bool forced = NJ_ENV("NJ_MOUSETURN") != nullptr, off = NJ_ENV("NJ_NOMOUSETURN") != nullptr;
    const bool on = forced || ((nj::runtime::Config::get().mouse_look == 2 || nj::runtime::Config::get().side_steps) && !off);
    return on;
}

void mouse_turn_apply(int dx, bool aiming, bool allowed) {
    // **Avant tout retour anticipe** : un instrument derriere une condition n'est pas un instrument.
    game_state_watch();
    unblock_aim(aiming);
    // While aiming the stick moves the sight: turning the body too would undo the aim.
    if (!mouse_turn_enabled() || aiming || !allowed || !in_scene())
        g_points.store(0, std::memory_order_relaxed);
    else if (dx)
        g_points.fetch_add(dx, std::memory_order_relaxed);
}

static float left = 0.0f;   // what is still to be turned
void mouse_turn_by(float angle) { left += angle; }

void mouse_turn_read(MMU& mmu) {
    left -= (float) g_points.exchange(0, std::memory_order_relaxed) * sensitivity() / kPointsPerRadian;
    const uint32_t pl = mmu.read32(kPlayerPtr);
    // Only the routines where the player walks around: standing, walking, stepping back, running, turning.
    if (!mouse_turn_enabled() || !in_mem1(pl) || mmu.read8(pl + kRoutine) != 0 || mmu.read8(pl + kRoutine + 1) > 4) {
        left = 0.0f;
        return;
    }
    if (left != 0.0f) {
        const float turn = std::clamp(left, -kMaxTurn, kMaxTurn);
        left -= turn;
        const float was = mmu.read_f32(pl + kRotY);
        if (!std::isfinite(was))
            return;
        mmu.write_f32(pl + kRotY, was + turn);

        // cPlayer::move only hands the player's matrix to the camera behind the shoulder when he has moved or is not standing
        // (setPlayerLocation). Turned by hand while he stands, he would spin in front of a camera that stays: turn its copy too.
        const uint32_t m = kCamCtrl + kCamPlayerMat;
        bool same = true;   // the copy is the one of this player, where he is
        for (int i = 0; i < 3; ++i)
            same = same && std::fabs(mmu.read_f32(m + 16 * i + 12) - mmu.read_f32(pl + kPos + 4 * i)) < 100.0f;
        if (same) {
            const float c = std::cos(turn), s = std::sin(turn);
            for (int i = 0; i < 3; ++i) {
                const float x = mmu.read_f32(m + 4 * i), z = mmu.read_f32(m + 32 + 4 * i);
                mmu.write_f32(m + 4 * i, c * x + s * z);
                mmu.write_f32(m + 32 + 4 * i, c * z - s * x);
            }
        }
    }

    // NJ_TURNDBG=1: where the player and the camera look, at every reading.
    static const bool dbg = NJ_ENV("NJ_TURNDBG") != nullptr;
    if (dbg) {
        const uint32_t v = kCamCtrl + kCamView;
        const float cam = std::atan2(mmu.read_f32(v + 12) - mmu.read_f32(v), mmu.read_f32(v + 20) - mmu.read_f32(v + 8));
        static float body0 = 9.0f, cam0 = 9.0f;
        const float body = mmu.read_f32(pl + kRotY);
        if (std::fabs(body - body0) > 0.0005f || std::fabs(cam - cam0) > 0.0005f)
            NJ_PRINTF("[Turn] t=%u routine=%d body=%.4f camera=%.4f x=%.1f z=%.1f\n", (unsigned) SDL_GetTicks(),
                      (int) mmu.read8(pl + kRoutine + 1), body, cam, mmu.read_f32(pl + kPos), mmu.read_f32(pl + kPos + 8));
        body0 = body; cam0 = cam;
    }
}

} // namespace nj::runtime::input
