// DSP, ARAM et DMA audio (0xCC005000), d'apres YAGCD (§ DSP, § ARAM, § AI DMA).
//
// - Boites aux lettres : le CPU ecrit un courrier de 32 bits en deux moities (0x00 haute, 0x02
//   basse) ; le DSP repond par 0x04/0x06, bit 15 de la moitie haute = « courrier present ».
//   Le microcode audio (AX) n'est pas execute : ax.cpp mixe les voix et nous repondons ici ce que
//   le microcode repondrait, avec un petit delai.
// - Registre de controle 0x0A (CSR) : bit 0 reset, bit 11 arret ; trois sources d'interruption,
//   chacune en paire « autorisee / levee » : AI DMA (bits 2/3), ARAM DMA (4/5), DSP (6/7) ;
//   ecrire 1 sur un bit « levee » l'acquitte.
// - DMA ARAM : MEM1 <-> ARAM (0x20 adresse MEM1, 0x24 adresse ARAM, 0x28 compte, bit 31 = sens
//   ARAM -> MEM1).
// - DMA audio : bloc de sortie du mixeur (0x30/0x32 adresse, 0x36 longueur en blocs de 32 octets,
//   bit 15 = marche), lu toutes les 5 ms et envoye a l'hote.
#include <algorithm>
#include <chrono>
#include "runtime/log.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/env.h"
#include "runtime/game_version.h"
#include "runtime/hw/hw.h"
#include "runtime/perf_journal.h"
#include "runtime/timers.h"

namespace nj::runtime {
extern MMU *g_guest_mem;
extern GuestCpu *g_guest;
}  // namespace nj::runtime

namespace nj::runtime::hle {
void ax_hle_command_list(uint32_t list_addr, uint32_t size_words);   // ax.cpp
}

namespace nj::runtime::hw {

namespace {
constexpr uint32_t kBase = 0xCC005000u, kDSPIrq = 0x40;   // cause PI du DSP
constexpr uint16_t kReset = 0x0001, kHalt = 0x0800, kMailIrqOn = 0x0100;
constexpr uint16_t kAiDone = 0x0008, kAramDone = 0x0020, kDspDone = 0x0080;
constexpr uint16_t kRaised = kAiDone | kAramDone | kDspDone;

uint16_t csr = kHalt;
uint16_t cpu_box_hi = 0;               // vue du courrier CPU -> DSP (toujours « lu »)
uint16_t dsp_box_hi = 0, dsp_box_lo = 0;
uint16_t aram_size = 0, aram_mode = 0, aram_refresh = 0;
uint32_t aram_mem = 0, aram_addr = 0, aram_count = 0;
uint32_t out_addr = 0;
uint16_t out_ctl = 0;
Timers::Id out_timer = 0;

std::mutex ring_lock;
std::vector<int16_t> ring;   // gauche, droite, ...

void sync_line() {
  if ((csr >> 1) & csr & kRaised) raise_irq(kDSPIrq);
  else lower_irq(kDSPIrq);
}

// Reponses du DSP : une seule visible a la fois, la suivante apparait quand le CPU a lu la
// moitie basse de la precedente (deux reponses arrivees ensemble ne doivent pas s'ecraser :
// c'etait le gel des voix de RE4 entre le menu et la partie).
struct Reply {
  uint32_t mail;
  bool irq;
};
std::deque<Reply> replies;

void show_next_reply() {
  if ((dsp_box_hi & 0x8000) || replies.empty()) return;
  const Reply r = replies.front();
  replies.pop_front();
  dsp_box_hi = (uint16_t)((r.mail >> 16) | 0x8000);
  dsp_box_lo = (uint16_t)r.mail;
  if (r.irq) {
    csr |= kDspDone;
    sync_line();
  }
}

void reply_later(uint32_t mail, bool irq) {
  Timers::get().after(g_guest->timebase_hz / 1000, [mail, irq](GuestCpu &, uint64_t) {
    replies.push_back({mail, irq});
    show_next_reply();
  });
}

// The game's sound library gives each 5 ms of sound a budget of DSP cycles (bus / 400) and takes from it how late the DSP was. Past the budget
// it drops the voices, all of them, music included. Effects are started again by the next shot or step; a streamed track never is: the music of a
// fight went silent for good after one hitch of ~33 ms at the wrong moment. Our mixer has no such limit and is never late, only the clock says so:
// the budget is lifted. It is found by the code that computes it (value x 0x51EC851F >> 39), so every edition of the game is covered.
uint32_t budget_at = 0;      // 0: not found; the cycles counted for the last 5 ms are in the next word
uint32_t budget_console = 0;
uint32_t late_sounds = 0;

void lift_dsp_budget() {
  static bool done = false;
  static uint32_t code = 0x80003100u;
  if (!g_guest_mem || !g_guest) return;
  MMU &m = *g_guest_mem;
  if (!done) {
    done = true;
    for (; code < 0x80300000u && !budget_at; code += 4) {
      if (m.read32(code) != 0x3C6051ECu) continue;                       // lis r3, 0x51EC
      bool shifted = false;
      for (uint32_t k = 1; k < 20 && !budget_at; ++k) {
        const uint32_t op = m.read32(code + k * 4);
        if (op == 0x5400C9FEu) shifted = true;                           // srwi r0, r0, 7
        else if (shifted && (op >> 16) == 0x900Du) {                     // stw r0, d(r13)
          const uint32_t at = g_guest->gpr[13] + (uint32_t)(int32_t)(int16_t)op;
          if (m.read32(at) == m.read32(0x800000F8u) / 400) budget_at = at;
        }
      }
    }
    if (!budget_at) {
      NJ_LOG << "[Sound] the voice budget was not found: voices may be dropped after a hitch" << std::endl;
      return;
    }
    budget_console = m.read32(budget_at);
    NJ_LOG << "[Sound] voice budget of the console: " << budget_console << " cycles, lifted" << std::endl;
  }
  if (!budget_at) return;
  const uint32_t used = m.read32(budget_at + 4);
  if (used > budget_console && ++late_sounds <= 200)
    NJ_LOG << "[Sound] " << used << " of " << budget_console << " cycles after a hitch (" << late_sounds << "): the voices are kept" << std::endl;
  static const bool console = NJ_ENV("NJ_AXBUDGET") != nullptr;          // tests: as the console
  m.write32(budget_at, console ? budget_console : 0xFFFFFFFFu);
}

// One line when a streamed track starts and ends, and how it ended (edition whose addresses are known).
void note_streams() {
  if (game_version() != GameVersion::Usa || !g_guest_mem) return;
  struct Track { uint16_t flags = 0; uint8_t state = 0; uint32_t from = 0, req = 0; uint16_t vol = 0; int16_t aim = 0; };
  static Track seen[4];
  static uint64_t tick = 0;
  ++tick;
  MMU &m = *g_guest_mem;
  for (int i = 0; i < 4; ++i) {
    const uint32_t w = 0x8025FA84u + (uint32_t)i * 0x14Cu;
    Track n;
    n.flags = m.read16(w);
    n.state = m.read8(w + 9);
    n.req = m.read32(w + 0x20);
    n.vol = m.read16(w + 0x46);
    n.aim = (int16_t)m.read16(w + 0x4E);
    n.from = m.read32(w + 0x54);
    Track &o = seen[i];
    const bool plays = n.flags & 0x10, played = o.flags & 0x10, lost = (n.flags & 0x7000) && !(o.flags & 0x7000);
    if ((plays != played || lost) && (plays || played || lost)) {
      const char *how = lost ? "VOICE LOST" : plays ? "plays" : (o.flags & 0x100) && o.aim == 0 ? "ends, faded out by the game" : o.req & 8 ? "ends, stopped by the game" : "ends";
      NJ_LOG << "[Music] " << (double)tick / 200 << " s, track " << i << " (disc 0x" << std::hex << (plays ? n.from : o.from) << ") " << how << ", flags " << o.flags << " -> " << n.flags
             << std::dec << ", state " << (int)o.state << " -> " << (int)n.state << ", volume " << (o.vol >> 8) << " -> " << (n.vol >> 8) << std::endl;
    }
    o = n;
  }
}

#ifdef NJ_DEVTOOLS
// NJ_STALLS=<ms>,<average gap ms>: the game's thread sleeps now and then, at any moment, as on a computer that is short of breath.
void maybe_stall() {
  static int ms = 0, gap = 0;
  static bool armed = false;
  if (armed) return;
  armed = true;
  if (const char *e = NJ_ENV("NJ_STALLS")) std::sscanf(e, "%d,%d", &ms, &gap);
  if (ms <= 0 || gap <= 0) return;
  static std::function<void(GuestCpu &, uint64_t)> nap = [](GuestCpu &, uint64_t) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    Timers::get().after((uint64_t)(g_guest->timebase_hz / 1000) * (1 + (uint64_t)std::rand() % (2 * gap)), nap);
  };
  Timers::get().after(g_guest->timebase_hz * 30ull, nap);
}
#endif

// Ce que le microcode AX repond au CPU (protocole des courriers 0xBABE / 0xCDD1).
void ax_mail(uint32_t mail) {
  static int state = 0;           // 0 attente, 1 adresse de liste attendue, 2 liste mixee
  static uint16_t list_words = 0;
  auto answer = [](uint16_t code) { reply_later(0xDCD10000u | code, true); };
  if (state == 1) {   // l'adresse de la liste de commandes : on mixe l'image, puis DSP_YIELD
    hle::ax_hle_command_list(mail, list_words);
    lift_dsp_budget();
    note_streams();
#ifdef NJ_DEVTOOLS
    maybe_stall();
#endif
    answer(0x0002);
    state = 2;
    return;
  }
  if ((mail >> 16) == 0xBABE) {
    list_words = (uint16_t)mail;
    state = 1;
    return;
  }
  if (state == 2 && mail == 0xCDD10003u) {   // continuer : rien a repondre
    state = 0;
    return;
  }
  if (mail == 0xCDD10002u) {
    // reset : le DSP retourne a sa ROM, qui s'annonce par 0x8071FEED sans interruption
    // (__DSP_boot_task l'attend par lecture directe avant d'envoyer la tache suivante)
    reply_later(0x8071FEEDu, false);
    state = 0;
    return;
  }
  if ((mail >> 16) == 0xCDD1) {
    // reprise (0000 apres une liste, ou 0001) : DSP_RESUME ; les autres : DSP_INIT
    const bool resume = (state == 2 && mail == 0xCDD10000u) || mail == 0xCDD10001u;
    state = 0;
    answer(resume ? 0x0001 : 0x0000);
    return;
  }
  answer(0x0000);
}

void aram_dma() {
  const bool to_mem1 = (aram_count & 0x80000000u) != 0;
  const uint32_t n = aram_count & 0x7FFFFFFFu;
  const uint32_t m = aram_mem & 0x01FFFFFFu, a = aram_addr & 0x00FFFFFFu;
  if (g_guest_mem && n) {
    const uint32_t m1 = (uint32_t)g_guest_mem->mem1.size(), m2 = (uint32_t)g_guest_mem->mem2.size();
    if (m < m1 && a < m2) {
      uint32_t len = n;
      if (len > m1 - m) len = m1 - m;
      if (len > m2 - a) len = m2 - a;
      if (to_mem1) std::memcpy(g_guest_mem->mem1.data() + m, g_guest_mem->mem2.data() + a, len);
      else std::memcpy(g_guest_mem->mem2.data() + a, g_guest_mem->mem1.data() + m, len);
    }
  }
  // The game stands still in a loop while a big piece comes from the audio memory (81 MB/s on the console: 60 ms for a voice or an effect
  // in the middle of a fight). The bytes are already there: the end is told eight times sooner. NJ_SLOWLOAD=1: as the console.
  static const bool slow = NJ_ENV("NJ_SLOWLOAD") != nullptr;
  Timers::get().after((uint64_t)n / (slow ? 2 : 16) + 64, [](GuestCpu &, uint64_t) {
    aram_count = 0;
    csr |= kAramDone;
    sync_line();
  });
}

// Toutes les 5 ms tant que le DMA audio tourne : le bloc mixe part vers l'hote.
// AX accelere pendant une attente du jeu (20/10/2026). A l'entree d'une salle, RE4 attend dans une boucle (SndRoomBgmLoad : « tant que la musique
// de la salle precedente n'a pas fini son fondu, appeler SndWatcher ») que le pilote sonore ait avance de 400 images AX (2 s a 200 images/s) ; sur la
// console, le chargement du disque est plus long que cela et on ne s'en apercoit pas ; ici le chargement est instantane, donc le jeu ne dessine plus
// pendant ~2 a 4 s (les « gels » des journaux : fil du jeu a 96-99 % d'un coeur, pc dans Snd*, aucune alarme rattrapee). Quand le jeu n'a rien dessine depuis
// 150 ms ET execute plus de 100 millions d'instructions par seconde (une boucle, pas une lecture de disque), les images AX sont servies 8 fois plus
// vite : le fondu finit en ~250 ms. Le son produit pendant ce temps est jete par l'anneau de sortie (plein) ; retour a 200/s des que le jeu dessine.
bool g_ax_boost = false;
void audio_dma_tick(GuestCpu &, uint64_t);
void rearm_audio_timer(bool boost) {
  if (out_timer) Timers::get().cancel(out_timer);
  out_timer = Timers::get().every(g_guest->timebase_hz / (boost ? 1600 : 200), audio_dma_tick);
  g_ax_boost = boost;
}

void audio_dma_tick(GuestCpu &cpu, uint64_t) {
  nj::perf::g_ax_ticks.fetch_add(1, std::memory_order_relaxed);
  {
    static uint64_t last_ret = 0;
    static int64_t last_us = 0;
    const int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (nj::perf::ms_since_frame() >= 150) {
      const int64_t dt = now_us - last_us;
      const bool busy = last_us && dt > 0 && dt < 100000 && (double)(cpu.retired - last_ret) * 1e6 / (double)dt > 100e6;
      if (busy && !g_ax_boost) rearm_audio_timer(true);
    } else if (g_ax_boost) {
      rearm_audio_timer(false);
    }
    last_ret = cpu.retired;
    last_us = now_us;
  }
  if (!(out_ctl & 0x8000)) return;
  const uint32_t bytes = (uint32_t)(out_ctl & 0x7FFF) * 32;
  if (g_guest_mem && bytes) {
    static FILE *dump = [] {   // NJ_AUDIO_DUMP=<fichier> : s16 stereo 32 kHz brut
      const char *p = NJ_ENV("NJ_AUDIO_DUMP");
      return p ? std::fopen(p, "wb") : nullptr;
    }();
    if (dump) {   // apart from the queue, which nobody empties without a window
      const uint32_t va = out_addr | 0x80000000u;
      for (uint32_t at = va; at + 4 <= va + bytes; at += 4) {
        const int16_t f[2] = {(int16_t)g_guest_mem->read16(at + 2), (int16_t)g_guest_mem->read16(at)};
        std::fwrite(f, sizeof f, 1, dump);
      }
    }
    std::lock_guard<std::mutex> g(ring_lock);
    if (ring.size() < 64000) {
      const uint32_t va = out_addr | 0x80000000u;
      for (uint32_t at = va; at + 4 <= va + bytes; at += 4) {
        // le mixeur ecrit droite puis gauche
        const int16_t r = (int16_t)g_guest_mem->read16(at), l = (int16_t)g_guest_mem->read16(at + 2);
        ring.push_back(l);
        ring.push_back(r);
      }
    }
  }
  csr |= kAiDone;
  sync_line();
}

uint32_t dsp_read(uint32_t addr) {
  switch (addr - kBase) {
    case 0x00: case 0x02: return cpu_box_hi;
    case 0x04: return dsp_box_hi;
    case 0x06: {   // lire la moitie basse vide la boite et fait paraitre la reponse suivante
      const uint16_t lo = dsp_box_lo;
      dsp_box_hi &= ~0x8000;
      csr &= ~kDspDone;
      sync_line();
      show_next_reply();
      return lo;
    }
    case 0x08: case 0x0A: return csr;
    case 0x12: return aram_size;
    case 0x16: return aram_mode | 1;   // ARAM toujours prete
    case 0x1A: return aram_refresh;
    case 0x20: return aram_mem;
    case 0x24: return aram_addr;
    case 0x28: return aram_count;
    case 0x30: return out_addr >> 16;
    case 0x32: return out_addr & 0xFFFF;
    case 0x36: return out_ctl;
  }
  return 0;
}

void dsp_write(uint32_t addr, uint32_t v) {
  static const bool trace = NJ_ENV("NJ_DSPTRACE") != nullptr;
  switch (addr - kBase) {
    case 0x00: case 0x02: {
      static uint16_t hi = 0;
      if (addr - kBase == 0x00) hi = (uint16_t)v;
      cpu_box_hi = (uint16_t)(v & 0x7FFF);
      // le courrier est complet quand la moitie basse est ecrite
      if (addr - kBase == 0x02 && (csr & kMailIrqOn)) ax_mail(((uint32_t)hi << 16) | (v & 0xFFFF));
      if (trace)
        NJ_LOG << "[DSP] courrier CPU +" << std::hex << (addr - kBase) << " = 0x" << v << std::dec << "\n";
      break;
    }
    case 0x04: case 0x06:
      if (v & 0x8000) dsp_box_hi &= ~0x8000;
      break;
    case 0x08: case 0x0A: {
      const uint16_t w = (uint16_t)v;
      const bool released = (csr & kHalt) && !(w & kHalt);
      csr = (uint16_t)((csr & kRaised & ~w) | (w & ~(kRaised | kReset)));
      if ((w & kReset) || released) {   // un reset perd les reponses non lues
        replies.clear();
        dsp_box_hi = 0xDCD1;
        dsp_box_lo = 0;
      }
      sync_line();
      break;
    }
    case 0x12: aram_size = (uint16_t)v; break;
    case 0x16: aram_mode = (uint16_t)v; break;
    case 0x1A: aram_refresh = (uint16_t)v; break;
    case 0x20: aram_mem = v; break;
    case 0x24: aram_addr = v; break;
    case 0x28: aram_count = v; aram_dma(); break;
    case 0x30: out_addr = (out_addr & 0xFFFF) | ((v & 0xFFFF) << 16); break;
    case 0x32: out_addr = (out_addr & 0xFFFF0000u) | (v & 0xFFFF); break;
    case 0x36: {
      const bool was = out_ctl & 0x8000;
      out_ctl = (uint16_t)v;
      const bool on = out_ctl & 0x8000;
      if (on && !was) {
        if (out_timer) Timers::get().cancel(out_timer);
        g_ax_boost = false;
        out_timer = Timers::get().every(g_guest->timebase_hz / 200, audio_dma_tick);
      } else if (!on && was && out_timer) {
        Timers::get().cancel(out_timer);
        out_timer = 0;
      }
      break;
    }
  }
}

// Registres DMA ARAM en moities de 16 bits (le SDK les ecrit ainsi) : haute a +0, basse a +2.
uint16_t dsp_read16(uint32_t addr) {
  switch (addr - kBase) {
    case 0x20: return (uint16_t)(aram_mem >> 16);
    case 0x22: return (uint16_t)aram_mem;
    case 0x24: return (uint16_t)(aram_addr >> 16);
    case 0x26: return (uint16_t)aram_addr;
    case 0x28: return (uint16_t)(aram_count >> 16);
    case 0x2A: return (uint16_t)aram_count;
  }
  return (uint16_t)dsp_read(addr);
}

void dsp_write16(uint32_t addr, uint16_t v) {
  auto hi = [v](uint32_t &r) { r = (r & 0x0000FFFFu) | ((uint32_t)v << 16); };
  auto lo = [v](uint32_t &r) { r = (r & 0xFFFF0000u) | v; };
  switch (addr - kBase) {
    case 0x20: hi(aram_mem); return;
    case 0x22: lo(aram_mem); return;
    case 0x24: hi(aram_addr); return;
    case 0x26: lo(aram_addr); return;
    case 0x28: hi(aram_count); return;
    case 0x2A: lo(aram_count); aram_dma(); return;
  }
  dsp_write(addr, v);
}
}  // namespace

size_t audio_pull(int16_t *out, size_t frames) {
  std::lock_guard<std::mutex> g(ring_lock);
  const size_t n = std::min(frames, ring.size() / 2);
  std::memcpy(out, ring.data(), n * 2 * sizeof(int16_t));
  ring.erase(ring.begin(), ring.begin() + (ptrdiff_t)(n * 2));
  if (n < frames) std::memset(out + n * 2, 0, (frames - n) * 2 * sizeof(int16_t));
  return n;
}

size_t audio_buffered() {
  std::lock_guard<std::mutex> g(ring_lock);
  return ring.size() / 2;
}

void audio_trim(size_t keep_frames) {
  std::lock_guard<std::mutex> g(ring_lock);
  if (ring.size() / 2 > keep_frames)
    ring.erase(ring.begin(), ring.end() - (ptrdiff_t)(keep_frames * 2));
}

// Vecteur OS de l'interruption la plus prioritaire : DSP 7, ARAM 6, AI 5.
int dsp_os_irq() {
  const uint16_t up = (csr >> 1) & csr & kRaised;
  if (up & kDspDone) return 7;
  if (up & kAramDone) return 6;
  if (up & kAiDone) return 5;
  return 7;
}

void dsp_raise() {
  if (csr & kMailIrqOn) {
    csr |= kDspDone;
    raise_irq(kDSPIrq);
  }
}

void attach_dsp(IoBus &bus) { bus.map(kBase, kBase + 0xFF, dsp_read, dsp_write, dsp_read16, dsp_write16); }

}  // namespace nj::runtime::hw
