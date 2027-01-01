// Images intermediaires : la logique du jeu reste a 30 i/s, le rendu en fabrique d'autres entre
// deux images du jeu.
//
// Pourquoi pas la logique a 60 ou plus : le moteur a bien un pas de temps (pG+0x70, pose a 1,0
// par gameInit, et les animations le suivent : mesure a 0,5 -> images de 0,5), mais une grande
// partie du jeu compte en images - coffres, tiroirs, chutes d'objets, QTE. L'UHD, qui tourne
// sur ce meme moteur, a du etre corrige un endroit apres l'autre par re4_tweaks, qui refuse
// encore tout ce qui n'est pas 30 ou 60. Ici le jeu ne voit jamais que 30 : rien ne casse.
//
// Comment (refait le 28/10, apres la comparaison avec l'etude de CubeEvil4) : chaque image du jeu arrive
// decodee (commandes GX, sommets, matrice de chaque dessin). On garde l'image precedente A, on apparie
// ses dessins a ceux de la nouvelle B, puis on dessine UNE image intermediaire a mi-chemin (t = 0,5) des
// l'arrivee de B, et B elle-meme une demi-periode plus tard. Dans l'image intermediaire :
//   - la scene 3D seulement : tout dessin en projection orthographique (interface, menus, textes) reste
//     exactement comme dans B ; the interface drawn in perspective moves only when its pairing is certain (pair_flat) ;
//   - un dessin est reconnu par sa forme ET l'etat du nuanceur et les textures qu'il utilise, puis apparie
//     par distance (le premier candidat libre assez proche, sinon le plus proche des huit premiers) ;
//   - la matrice modele-vue de chaque dessin (la camera y est comprise), ses normales, les sommets deja
//     transformes ou calcules par le CPU (peaux de Leon et des ennemis), la projection (zoom de la visee) ;
//   - les lumieres, deplacees comme la camera s'est deplacee (pas melangees en ligne droite : elles
//     nageaient) ;
//   - toute l'image est refusee quand elle n'est pas fiable : moins de la moitie des dessins retrouves (unless the camera movement is
//     certain and places the new ones), ou
//     plus de 30 % tournes de plus de 20 degres (coupure de camera), ou rien en 3D.
// Le rendu repart de l'etat d'avant l'image (g_gxregs sauvegarde puis restaure) : redessiner B depuis l'etat
// de sa propre fin donnait a ses premiers dessins les valeurs de ses derniers.
// Le prix : une image de retard, comme toute interpolation.
#include <ctime>
#include <fstream>
#include "input/crosshair.h"
#include "runtime/gx/frame_interp.h"
#include "runtime/dev_tour.h"
#include "runtime/obf.h"
using namespace nj::obf_litteraux;   // "texte"_g : chiffre dans le binaire
#include "runtime/gx/fifo_parser.h"
#include "runtime/gfx_settings.h"
#include "runtime/gx_state.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "../../core/perf_figures.h"
#include "input/re4_context.h"
#include "runtime/env.h"
#include "runtime/log.h"
#include "runtime/njprof.h"

namespace nj::runtime::gx {
// NJ_FRAMELOG (gx.cpp) : images intermediaires rendues et leur t, et refus de la garde
// (jeu sous 28,5 i/s, ou budget : ecoule + rendu + analyse depasse 95 % de la periode) ; coupures refusees.
uint64_t g_fi_renders = 0, g_fi_tsum_milli = 0, g_fi_refuse_period = 0, g_fi_refuse_budget = 0, g_fi_cuts = 0;
namespace {

using Clock = std::chrono::steady_clock;

std::vector<GxOp> s_a, s_b;      // image precedente, image courante
Clock::time_point s_b_at{};           // arrivee de B
double s_period = 1.0 / 30.0;         // intervalle mesure entre deux images du jeu
bool s_have_a = false;
bool s_b_exact = true;                // B est-il en place tel quel (valeurs d'origine) ?
bool s_pending_final = false;         // l'image intermediaire est montree : B reste a dessiner
Clock::time_point s_final_at{};       // heure prevue de B
double s_render_s = 0.015;            // cout mesure d'un rendu d'image (moyenne glissante)
double s_parse_s = 0.010;             // cout mesure de l'analyse d'une image du jeu
double s_final_s = 0.010;             // the same for the second drawing of a picture, much cheaper than the first
double s_prepare_s = 0.003;           // measured cost of matching the objects of two pictures (moving average)
bool s_parse_beside = false;          // the game's commands are read by another thread
std::unique_ptr<GxRegs> s_snap;       // etat du rendu avant B (= fin de A)

// NJ_FI_TEST=1 (banc FifoReplay) : cadence et budget figes, pour que deux rejeux donnent les memes images.
bool test_mode() {
    static const bool on = NJ_ENV("NJ_FI_TEST") != nullptr;
    return on;
}

// Le jeu attend que l'hote ait lu son image pour continuer : une image intermediaire qui
// deborde sur l'arrivee de la suivante le ralentit. On n'en dessine une que si elle tient,
// avec l'analyse de la suivante, avant l'heure prevue de cette arrivee.
// Et seulement si le jeu tient deja ses 30 i/s : en dessous, c'est l'hote qui le freine, et
// chaque image de plus le freinerait davantage (mesure : 27 -> 15 i/s a 144 sans ce garde).
bool affordable(double elapsed) {
    if (test_mode())
        return true;
    // With its own reading thread (gx.cpp) the game no longer waits for this one: the reading runs beside the drawing and
    // takes nothing from it, and an extra picture does not slow the game down. What must fit is the matching of the
    // objects and the two drawings, even with the game at 24. NJ_FI_BUDGET=0: previous rule.
    static const bool old_rule = [] {
        const char* e = NJ_ENV("NJ_FI_BUDGET");
        return e && e[0] == '0';
    }();
    // The second drawing finds textures and vertices already sent. Counting it like the first refused pictures that fit,
    // and a refusal never measures the second again, so it went on until the scene got lighter. NJ_FI_BUDGET=1: as before.
    static const bool same_cost = [] {
        const char* e = NJ_ENV("NJ_FI_BUDGET");
        return e && e[0] == '1';
    }();
    if (s_parse_beside && !old_rule)
        return s_period < 1.0 / 24.0 &&
               elapsed + (same_cost ? s_render_s : std::min(s_final_s, s_render_s)) + s_prepare_s < s_period * 0.95;
    return s_period < 1.0 / 28.5 && elapsed + s_render_s + s_parse_s < s_period * 0.95;
}

// Average of the last 9 intervals without the 2 longest and the 2 shortest. One late picture, usually made up for by
// the next one, must not make the guard above believe that the game runs below 30 and drop the in-between pictures; a
// real slowdown shows within a few pictures. NJ_FI_PERIOD=0: moving average, as before.
void update_period(double dt) {
    static const bool old_rule = [] {
        const char* e = NJ_ENV("NJ_FI_PERIOD");
        return e && e[0] == '0';
    }();
    if (old_rule) {
        s_period = s_period * 0.8 + dt * 0.2;
        return;
    }
    static std::array<double, 9> last = [] {
        std::array<double, 9> a;
        a.fill(1.0 / 30.0);
        return a;
    }();
    static size_t at = 0;
    last[at] = dt;
    at = (at + 1) % last.size();
    std::array<double, 9> v = last;
    std::sort(v.begin(), v.end());
    s_period = (v[2] + v[3] + v[4] + v[5] + v[6]) / 5.0;
}

// What an in-between picture costs is only known by drawing one. After a refusal the last figure stayed, for ever: one slow moment (another
// program at work) and the game went on at 30 with two thirds of its time to spare. So one is tried again now and then, less and less often
// if it still does not fit. NJ_FI_RETRY=0: as before.
int s_refused = 0, s_retry_after = 6;
bool s_retrying = false;
bool retry() {
    static const bool off = [] {
        const char* e = NJ_ENV("NJ_FI_RETRY");
        return e && e[0] == '0';
    }();
    if (off || !s_parse_beside || !(s_period < 1.0 / 28.5) || ++s_refused < s_retry_after) return false;
    s_refused = 0;
    s_retry_after = std::min(s_retry_after * 2, 90);
    s_retrying = true;
    static const bool log = NJ_ENV("NJ_FRAMELOG") != nullptr;
    if (log) NJ_LOG << "[FI] in-between picture tried again: render=" << s_render_s * 1000 << " final=" << s_final_s * 1000 << " prepare=" << s_prepare_s * 1000 << " period=" << s_period * 1000 << std::endl;
    return true;
}
// The mean of the last ones; the one tried again counts in full.
void measured(double& mean, double d) { mean = s_retrying ? d : mean * 0.8 + d * 0.2; }

constexpr float kGameMs = 1000.0f / 30;
// hold: how long the picture should stay (core/perf_figures.h).
void timed_render(FrameRenderer* r, float hold) {
    nj::runtime::gfx::g_pictures.fetch_add(1, std::memory_order_relaxed);
    const double cpu = perf::thread_ms();
    const auto t0 = Clock::now();
    r->draw_frame(s_b);
    perf::picture_drawn(hold, perf::thread_ms() - cpu);
    const double d = std::chrono::duration<double>(Clock::now() - t0).count();
    s_render_s = s_render_s * 0.8 + d * 0.2;
}

// ---- Analyse d'une image : ce qui identifie chaque dessin --------------------------------------------------

struct DrawInfo {
    uint64_t mesh;    // full + content of the mesh, when the decoder knows it
    uint64_t full;    // forme + etat du nuanceur + textures
    uint64_t loose;   // the same without the texture addresses (see group_draws)
    float t[3];       // translation de la matrice (espace vue) ; 0 sans matrice deportee
    bool mtx;         // matrice deportee sur le nuanceur (xf_gpu)
    bool persp;       // en projection perspective (la scene 3D)
    bool flat;        // drawn over the scene by the interface (see flat_draw); then persp is false
    uint32_t idx;     // rang de la commande dans l'image
};
std::vector<DrawInfo> s_info_a, s_info_b;
std::vector<uint32_t> s_proj_a, s_proj_b;   // rangs des ecritures de projection en perspective
uint32_t s_bp[256];                  // registres BP tels que les laisse la derniere image analysee
bool s_ortho_carry = false;          // projection en vigueur a la fin de la derniere image analysee

// Registres qui font le programme du nuanceur et ses textures (meme ensemble que la cle des nuanceurs) :
// 0x00 (mode de generation), 0x10-0x1F et 0x27-0x2F (texgen, ordre TEV), 0x80-0xBF (reglages et images des
// textures), 0xC0-0xDF (etages TEV), 0xF1, 0xF3 (alpha), 0xF6-0xFD.
bool in_sig(uint32_t r) {
    return r == 0x00 || (r >= 0x10 && r <= 0x1F) || (r >= 0x27 && r <= 0x2F) || (r >= 0x80 && r <= 0xDF) ||
           r == 0xF1 || r == 0xF3 || (r >= 0xF6 && r <= 0xFD);
}

uint64_t mix64(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }

uint64_t whole_state_hash() {
    uint64_t h = 1469598103934665603ull;
    for (uint32_t r = 0; r < 256; ++r)
        if (in_sig(r))
            h = mix64(h, s_bp[r]);
    return h;
}

// Only what the draw really uses: active TEV and indirect stages, and the texture units they read. A register left
// behind by another effect (texture of an unused unit, fog parameter, place in texture memory) may change on every
// picture; with it in the signature, no draw of the scene finds its partner and the in-between picture is refused.
// Same choice as GetShaderHash (program) and renderer_gl.cpp (used_units).
uint64_t used_state_hash(bool addresses) {
    uint64_t h = 1469598103934665603ull;
    const uint32_t gen = s_bp[0x00];
    const uint32_t stages = ((gen >> 10) & 0xF) + 1, indirect = std::min((gen >> 16) & 7, 4u);
    h = mix64(h, gen & 0xFFFFFF);
    uint32_t units = 0;
    for (uint32_t s = 0; s < stages; ++s) {
        const uint32_t order = (s_bp[0x28 + s / 2] >> (12 * (s & 1))) & 0x3FF;
        h = mix64(h, order);
        h = mix64(h, s_bp[0xC0 + 2 * s]);
        h = mix64(h, s_bp[0xC1 + 2 * s]);
        if (indirect)
            h = mix64(h, s_bp[0x10 + s]);
        if (order & 0x40)
            units |= 1u << (order & 7);
    }
    for (uint32_t r = 0; r < 8; ++r)
        h = mix64(h, r < (stages + 1) / 2 ? s_bp[0xF6 + r] : (s_bp[0xF6 + r] & 0xF));
    if (indirect) {
        h = mix64(h, s_bp[0x27]);
        for (uint32_t k = 0; k < indirect; ++k)
            units |= 1u << ((s_bp[0x27] >> (6 * k)) & 7);
    }
    for (uint32_t u = 0; u < 8; ++u) {
        if (!(units & (1u << u)))
            continue;
        const uint32_t base = (u < 4 ? 0x80 : 0xA0) + (u & 3);
        h = mix64(h, u);
        h = mix64(h, s_bp[base]);          // filters
        h = mix64(h, s_bp[base + 0x04]);   // levels
        h = mix64(h, s_bp[base + 0x08]);   // size, format
        if (addresses)
            h = mix64(h, s_bp[base + 0x14]);
        h = mix64(h, s_bp[base + 0x18]);   // palette
    }
    h = mix64(h, s_bp[0xF1] & 0x00F00000);   // fog type
    return mix64(h, s_bp[0xF3] & 0x00FF0000);   // alpha test, without the references
}

// NJ_FI_SIG=0: every register, as before.
uint64_t state_hash() {
    static const bool whole = [] {
        const char* e = NJ_ENV("NJ_FI_SIG");
        return e && e[0] == '0';
    }();
    return whole ? whole_state_hash() : used_state_hash(true);
}

// The raw copy only survives in a draw found in the decode cache: a key made of its addresses changes for the same mesh
// the first time it is decoded again, and the whole room went without partners for one picture. NJ_FI_KEY=0: that key.
bool stable_keys() {
    static const bool on = [] {
        const char* e = NJ_ENV("NJ_FI_KEY");
        return !(e && e[0] == '0');
    }();
    return on;
}
uint64_t draw_shape_key(const GxOp& c) {
    if (stable_keys() && !c.pull)
        return mix64(mix64(1469598103934665603ull, c.prim_type), c.verts().size());
    uint64_t h = 1469598103934665603ull;
    h = mix64(h, c.prim_type);
    if (c.raw) {
        h = mix64(h, c.raw->count);
        h = mix64(h, c.raw->arr.base[0]);
        h = mix64(h, c.raw->arr.base[1]);
        h = mix64(h, c.raw->arr.base[2]);
        h = mix64(h, c.raw->mtx_idx_pos);
        h = mix64(h, c.raw->bytes ? c.raw->bytes->size() : 0);
        h = mix64(h, c.raw->mtx.pos_bank.empty() ? 0 : 1);
    } else {
        h = mix64(h, c.verts().size());
    }
    return h;
}

// The panels, letters and numbers of the interface (IDSystem: menus, load and save screen, inventory, HUD) are drawn with the
// projection of the scene, so the projection does not tell them apart. They are the quads that ignore the depth buffer
// (IdTexSet) and whose four normals are (0, 1, 0) (IdCommonTrans).
bool flat_draw(const GxOp& c) {
    static const bool off = [] {
        const char* e = NJ_ENV("NJ_FI_FLAT");   // 0: treated like the scene, as before
        return e && e[0] == '0';
    }();
    if (off || c.prim_type != 0x80 || (s_bp[0x40] & 1))
        return false;
    const auto& v = c.verts();
    if (v.size() != 4)
        return false;
    for (const GxVertex& x : v)
        if (!x.has_nrm || x.obj_norm[0] != 0.0f || !(x.obj_norm[1] > 0.0f) || x.obj_norm[2] != 0.0f)
            return false;
    return true;
}

bool covers_projection_type(const GxOp& c) {
    return c.type == GxOpKind::XFRegister && c.reg <= 0x1026 && (int) c.reg + (int) c.payload.size() > 0x1026;
}

// Parcourt une image dans l'ordre et note chaque dessin avec le contexte (projection, nuanceur, textures)
// dans lequel il a ete trace. Les registres BP et la projection persistent d'une image a l'autre.
void analyze(const std::vector<GxOp>& f, std::vector<DrawInfo>& out, std::vector<uint32_t>& projs) {
    out.clear();
    projs.clear();
    out.reserve(f.size() / 8 + 16);
    bool ortho = s_ortho_carry;
    uint64_t sh = state_hash(), sl = used_state_hash(false);
    bool dirty = false;
    for (uint32_t i = 0; i < (uint32_t) f.size(); ++i) {
        const GxOp& c = f[i];
        if (c.type == GxOpKind::BPRegister) {
            const uint32_t r = c.reg & 0xFF;
            s_bp[r] = c.val;
            if (in_sig(r))
                dirty = true;
        } else if (c.type == GxOpKind::XFRegister) {
            if (covers_projection_type(c)) {
                uint32_t ty;
                std::memcpy(&ty, &c.payload[0x1026 - c.reg], 4);
                ortho = ty != 0;
                if (!ortho && c.reg <= 0x1020)
                    projs.push_back(i);
            }
        } else if (c.type == GxOpKind::DrawPrimitive) {
            if (dirty) {
                sh = state_hash();
                sl = used_state_hash(false);
                dirty = false;
            }
            DrawInfo d{};
            const uint64_t shape = draw_shape_key(c);
            d.full = mix64(shape, sh);
            d.loose = mix64(shape, sl);
            d.mesh = stable_keys() ? mix64(d.full, c.geom_hash) : d.full;
            d.mtx = c.xf_gpu;
            d.flat = !ortho && flat_draw(c);
            d.persp = !ortho && !d.flat;
            if (c.xf_gpu) {
                d.t[0] = c.xf_pos[3];
                d.t[1] = c.xf_pos[7];
                d.t[2] = c.xf_pos[11];
            }
            d.idx = i;
            out.push_back(d);
        }
    }
    s_ortho_carry = ortho;
}

// ---- Ce qu'on melange -----------------------------------------------------------------------------------------

struct MtxSlot {
    GxOp* b;
    const float* a_pos;
    const float* a_nrm;
    float orig_pos[12];    // ceux de B
    float orig_nrm[9];
};
struct VtxSlot {
    GxOp* b;
    const GxOp* a;
    std::vector<float> orig;   // positions (et normales) de B, 3 ou 6 par sommet
    bool norm;
    std::vector<float> ends;   // in place of the vertices of A, in a fast turn
};
struct ProjSlot {
    GxOp* b;
    const GxOp* a;
    std::vector<float> orig;
    uint16_t lo, hi;           // mots de la projection a melanger
};
struct LightSlot {
    GxOp* b;
    std::vector<float> orig;
    float a_pos[12], b_pos[12];   // matrice du dessin de reference, avant et apres
};
std::vector<MtxSlot> s_mtx;
std::vector<VtxSlot> s_vtx;
std::vector<ProjSlot> s_proj;
std::vector<LightSlot> s_light;
std::deque<std::array<float, 21>> s_synth;   // A matrices (position, normal) rebuilt from the camera movement

// Au-dela, c'est un changement de plan ou un objet qui apparait : pas de melange.
// Unites du monde de RE4 : ~1 mm ; 2,5 m par image du jeu, c'est deja 270 km/h.
constexpr float kJump = 2500.0f;
// Un sommet qui bouge de plus de 1500 unites en une image du jeu n'est pas la meme figure.
constexpr float kFar = 1500.0f;

// Rotation entre deux matrices 3x4 : vrai si aucune des trois lignes n'a tourne de plus de ~20 degres
// (cosinus > 0,94). Au-dela, c'est une coupure de camera ou un objet qui change de plan : pas de melange.
bool rot_close(const float* a, const float* b, float least = 0.94f) {
    for (int r = 0; r < 3; ++r) {
        const float* pa = a + r * 4;
        const float* pb = b + r * 4;
        const float la = std::sqrt(pa[0] * pa[0] + pa[1] * pa[1] + pa[2] * pa[2]);
        const float lb = std::sqrt(pb[0] * pb[0] + pb[1] * pb[1] + pb[2] * pb[2]);
        if (la > 0.0f && lb > 0.0f && (pa[0] * pb[0] + pa[1] * pb[1] + pa[2] * pb[2]) / (la * lb) < least)
            return false;
    }
    return true;
}

float dist3(const float* a, const float* b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Inverse de la partie 3x3 d'une matrice 3x4 ; faux si elle est singuliere.
bool inverse3(const float* n, float inv[3][3]) {
    auto m = [&](int r, int c) { return n[r * 4 + c]; };
    const float det = m(0, 0) * (m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1)) - m(0, 1) * (m(1, 0) * m(2, 2) - m(1, 2) * m(2, 0)) +
                      m(0, 2) * (m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0));
    if (!(std::fabs(det) > 1e-12f))
        return false;
    inv[0][0] = (m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1)) / det;
    inv[0][1] = (m(0, 2) * m(2, 1) - m(0, 1) * m(2, 2)) / det;
    inv[0][2] = (m(0, 1) * m(1, 2) - m(0, 2) * m(1, 1)) / det;
    inv[1][0] = (m(1, 2) * m(2, 0) - m(1, 0) * m(2, 2)) / det;
    inv[1][1] = (m(0, 0) * m(2, 2) - m(0, 2) * m(2, 0)) / det;
    inv[1][2] = (m(0, 2) * m(1, 0) - m(0, 0) * m(1, 2)) / det;
    inv[2][0] = (m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0)) / det;
    inv[2][1] = (m(0, 1) * m(2, 0) - m(0, 0) * m(2, 1)) / det;
    inv[2][2] = (m(0, 0) * m(1, 1) - m(0, 1) * m(1, 0)) / det;
    return true;
}

// Resultat de l'appariement : l'image est-elle fiable ?
struct Verdict {
    unsigned draws = 0, matched = 0, turned = 0, filled = 0;   // filled: new draws moved with the camera
    bool flat_sure = false;   // the interface is paired
    bool cam_sure = false;    // the camera moved a little, and most fixed draws agree on how
    // Turning quickly near a corner, more than half of the draws can be new. They still have their place in A when the camera movement is known:
    // refusing the picture then showed the one before for twice as long, in every fast turn. NJ_FI_FILL=0: refused.
    bool ok() const {
        return draws > 0 && turned * 10 <= matched * 3 && (matched * 2 >= draws || (cam_sure && (matched + filled) * 4 >= draws * 3));
    }
};

// Signature -> number, in one flat table: a busy scene has 16 000 draws, and one heap node per draw (unordered_map of
// vectors) cost several milliseconds per picture.
class SigTable {
public:
    void reset(size_t n) {
        size_t cap = 64;
        while (cap < n * 2)
            cap *= 2;
        m_key.assign(cap, 0);
        m_val.assign(cap, 0);
        m_count = 0;
    }
    uint32_t add(uint64_t k) {
        const size_t p = slot(k);
        if (!m_val[p]) {
            m_key[p] = k;
            m_val[p] = ++m_count;
        }
        return m_val[p] - 1;
    }
    uint32_t count() const { return m_count; }
private:
    size_t slot(uint64_t k) const {
        const size_t mask = m_key.size() - 1;
        size_t p = (size_t) ((k * 0x9E3779B97F4A7C15ull) >> 32) & mask;
        while (m_val[p] && m_key[p] != k)
            p = (p + 1) & mask;
        return p;
    }
    std::vector<uint64_t> m_key;
    std::vector<uint32_t> m_val;   // number + 1; 0 = free
    uint32_t m_count = 0;
};

uint64_t s_tries = 0;   // partners looked at for this picture (the journal)

// Members of the groups that are still free. One that is taken is stepped over from then on: a field of grass has thousands of members, and
// as soon as one of them left the screen every other draw went through all the taken ones again (80 ms for one picture).
struct Free {
    std::vector<uint32_t> next;
    void reset(size_t n) {
        next.resize(n + 1);
        for (size_t i = 0; i <= n; ++i) next[i] = (uint32_t) i;
    }
    uint32_t from(uint32_t k) {   // the first free one at k or after it
        while (next[k] != k) k = next[k] = next[next[k]];
        return k;
    }
    void take(uint32_t k) { next[k] = k + 1; }
};

// Where the camera movement puts the members of the large groups, in cubes. A field of grass is thousands of draws of one mesh: when the game draws
// them in another order, looking at them one by one for each of them took 90 ms for one picture.
struct Places {
    static constexpr float kCube = 250.0f;   // no partner is looked for further than this
    struct Member { float at[3]; uint32_t k; uint64_t key; int32_t next; };
    std::vector<Member> all;
    std::vector<int32_t> heads;
    static uint64_t key(uint32_t g, uint64_t mesh, int x, int y, int z) {
        uint64_t h = mesh ^ (g * 0x9E3779B97F4A7C15ull);
        for (int v : {x, y, z}) {
            h = (h ^ (uint32_t) v) * 0xFF51AFD7ED558CCDull;
            h ^= h >> 32;
        }
        return h;
    }
    static int cube(float v) { return (int) std::floor(std::clamp(v, -1.0e8f, 1.0e8f) / kCube); }
    void reset(size_t n) {
        size_t size = 64;
        while (size < n * 2) size *= 2;
        heads.assign(size, -1);
        all.clear();
        all.reserve(n);
    }
    void add(uint32_t g, uint64_t mesh, uint32_t k, const float* p) {
        const uint64_t h = key(g, mesh, cube(p[0]), cube(p[1]), cube(p[2]));
        int32_t& head = heads[h & (heads.size() - 1)];
        all.push_back({{p[0], p[1], p[2]}, k, h, head});
        head = (int32_t) all.size() - 1;
    }
    template <class Fn> void near(uint32_t g, uint64_t mesh, const float* p, float reach, Fn&& fn) const {
        reach += 0.01f;
        for (int x = cube(p[0] - reach); x <= cube(p[0] + reach); ++x)
            for (int y = cube(p[1] - reach); y <= cube(p[1] + reach); ++y)
                for (int z = cube(p[2] - reach); z <= cube(p[2] + reach); ++z) {
                    const uint64_t h = key(g, mesh, x, y, z);
                    for (int32_t i = heads[h & (heads.size() - 1)]; i >= 0; i = all[i].next)
                        if (all[i].key == h) fn(all[i]);
                }
    }
};

// 3D draws of both pictures grouped by signature.
struct Groups {
    std::vector<uint32_t> of_b;       // group of each draw of B (2D draws: unused)
    std::vector<uint32_t> start;      // members of A of group g: list[start[g]] .. list[start[g + 1]], in draw order
    std::vector<uint32_t> list;
    std::vector<uint32_t> in_b;       // number of draws of B
    uint32_t in_a(uint32_t g) const { return start[g + 1] - start[g]; }
};
SigTable s_table;
Groups s_groups;

// A texture the game rewrites on every picture (shadow, reflection) often lives in two buffers used in turn: every draw
// that reads it changes signature each time. Draws left without a namesake in the other picture are compared again
// without the texture addresses; the others keep the strict signature. NJ_FI_SIG=0 or 1: strict only.
void group_draws() {
    static std::vector<uint32_t> ga, gb;
    static std::vector<uint8_t> seen;   // 1: in A, 2: in B
    static const bool strict = [] {
        const char* e = NJ_ENV("NJ_FI_SIG");
        return e && (e[0] == '0' || e[0] == '1');
    }();
    const size_t na = s_info_a.size(), nb = s_info_b.size();
    ga.assign(na, 0);
    gb.assign(nb, 0);
    s_table.reset(na + nb);
    seen.assign(na + nb + 1, 0);
    for (size_t i = 0; i < na; ++i)
        if (s_info_a[i].persp)
            seen[ga[i] = s_table.add(s_info_a[i].mesh)] |= 1;
    for (size_t j = 0; j < nb; ++j)
        if (s_info_b[j].persp)
            seen[gb[j] = s_table.add(s_info_b[j].mesh)] |= 2;
    uint32_t groups = s_table.count();
    // Draws left alone (seen in one picture only) are grouped again with a wider signature, numbered after the others.
    static SigTable wider;
    auto relax = [&](uint64_t DrawInfo::*sig) {
        bool orphan_b = false;
        for (size_t j = 0; j < nb && !orphan_b; ++j)
            orphan_b = s_info_b[j].persp && seen[gb[j]] == 2;
        if (!orphan_b)
            return;
        const uint32_t base = groups;
        wider.reset(na + nb);
        seen.resize(base + na + nb + 1, 0);
        auto regroup = [&](const std::vector<DrawInfo>& v, std::vector<uint32_t>& g, uint8_t mine) {
            for (size_t i = 0; i < v.size(); ++i)
                if (v[i].persp && seen[g[i]] == mine)
                    seen[g[i] = base + wider.add(v[i].*sig)] |= mine | 4;
        };
        regroup(s_info_b, gb, 2);
        regroup(s_info_a, ga, 1);
        for (size_t k = base; k < seen.size(); ++k)
            seen[k] &= 3;
        groups += wider.count();
    };
    if (stable_keys())
        relax(&DrawInfo::full);
    if (!strict)
        relax(&DrawInfo::loose);
    Groups& G = s_groups;
    G.start.assign(groups + 1, 0);
    G.in_b.assign(groups, 0);
    for (size_t i = 0; i < na; ++i)
        if (s_info_a[i].persp)
            ++G.start[ga[i] + 1];
    for (size_t g = 1; g < G.start.size(); ++g)
        G.start[g] += G.start[g - 1];
    G.list.resize(G.start.back());
    static std::vector<uint32_t> at;
    at.assign(G.start.begin(), G.start.end());
    for (size_t i = 0; i < na; ++i)
        if (s_info_a[i].persp)
            G.list[at[ga[i]]++] = (uint32_t) i;
    for (size_t j = 0; j < nb; ++j)
        if (s_info_b[j].persp)
            ++G.in_b[gb[j]];
    G.of_b.swap(gb);
}

// Pairing of identical meshes (posts, planks, gate halves). Matching "the first one close enough" crosses instances as
// soon as culling changes their order, and the in-between picture then draws them halfway between two places.
// Draws whose signature appears once in both frames tell how the camera moved; with that movement, each static
// instance has exactly one predicted place in B. NJ_FI_MATCH=0: previous behaviour.
// Only rigid geometry (same vertices in A and B) is paired here. Skinned or CPU-animated parts share signature and
// matrix, and apply() mixes their vertices: any change to their draw order tears the character apart.
constexpr int kNoMatch = -1, kOldRule = -2;
float s_cam_deg = -1.0f;   // how far the camera turned, in degrees
float s_cam_moved = 0.0f;  // and moved, with how many draws agree (NJ_FI_LOG)
size_t s_cam_score = 0, s_cam_uniq = 0, s_cam_check = 1;
// A flick of the mouse turns the view more than 20 degrees from one picture of the game to the next. That used to be taken for a change of
// camera: no in-between picture, 30 pictures per second as long as the flick lasted. Up to 60 degrees in play the draws that stay in the
// world now turn with the camera, by half its angle; mixing their matrices would shrink them. NJ_FI_TURN=<degrees>: 20 = as before.
float turn_limit() {
    static const float deg = [] {
        const char* e = NJ_ENV("NJ_FI_TURN");
        return e ? (float)std::atof(e) : 60.0f;
    }();
    if (test_mode()) return deg;
    const auto ctx = nj::runtime::input::re4_context_read();
    return ctx.valid && ctx.mode == nj::runtime::input::Re4Mode::Gameplay ? deg : 20.0f;   // films change of camera on purpose
}
float turn_from() {   // below this many degrees, mixed as always
    static const float deg = [] {
        const char* e = NJ_ENV("NJ_FI_TURN_FROM");
        return e ? (float)std::atof(e) : 15.0f;
    }();
    return deg;
}
// The movement of the camera and half of it, as matrices from the eye of A.
struct Turn {
    bool on = false;
    float cam[12], inv[3][3], half[12];
    void set(const float* m, const float (&i)[3][3], float deg) {
        std::memcpy(cam, m, sizeof cam);
        std::memcpy(inv, i, sizeof inv);
        const float s2 = 2.0f * std::sin(deg / 57.29578f);
        const float ax[3] = {(m[9] - m[6]) / s2, (m[2] - m[8]) / s2, (m[4] - m[1]) / s2};
        const float a = deg * 0.5f / 57.29578f, c = std::cos(a), s = std::sin(a), k = 1.0f - c;
        const float R[9] = {c + ax[0] * ax[0] * k, ax[0] * ax[1] * k - ax[2] * s, ax[0] * ax[2] * k + ax[1] * s,
                            ax[1] * ax[0] * k + ax[2] * s, c + ax[1] * ax[1] * k, ax[1] * ax[2] * k - ax[0] * s,
                            ax[2] * ax[0] * k - ax[1] * s, ax[2] * ax[1] * k + ax[0] * s, c + ax[2] * ax[2] * k};
        float eye[3];
        for (int r = 0; r < 3; ++r) eye[r] = -(inv[r][0] * m[3] + inv[r][1] * m[7] + inv[r][2] * m[11]) * 0.5f;
        for (int r = 0; r < 3; ++r) {
            for (int q = 0; q < 3; ++q) half[r * 4 + q] = R[r * 3 + q];
            half[r * 4 + 3] = -(R[r * 3] * eye[0] + R[r * 3 + 1] * eye[1] + R[r * 3 + 2] * eye[2]);
        }
        on = true;
    }
    void ahead(const float* p, float* o) const {   // a point of A seen by the camera of B
        for (int r = 0; r < 3; ++r) o[r] = cam[r * 4] * p[0] + cam[r * 4 + 1] * p[1] + cam[r * 4 + 2] * p[2] + cam[r * 4 + 3];
    }
    // apply() takes the mean of two ends: the end that gives the place halfway through the turn. w: 1 for points, 0 for directions.
    void end(const float* a, const float* b, float w, float* o) const {
        float d[3], m[3];
        for (int r = 0; r < 3; ++r) d[r] = b[r] - w * cam[r * 4 + 3];
        for (int r = 0; r < 3; ++r) m[r] = 0.5f * (a[r] + inv[r][0] * d[0] + inv[r][1] * d[1] + inv[r][2] * d[2]);
        for (int r = 0; r < 3; ++r) o[r] = 2.0f * (half[r * 4] * m[0] + half[r * 4 + 1] * m[1] + half[r * 4 + 2] * m[2] + w * half[r * 4 + 3]) - b[r];
    }
    void end_mtx(const float* apos, const float* anrm, const float* bpos, const float* bnrm, float* o) const {   // 12 + 9 numbers
        for (int c = 0; c < 4; ++c) {
            const float a[3] = {apos[c], apos[4 + c], apos[8 + c]}, b[3] = {bpos[c], bpos[4 + c], bpos[8 + c]};
            float e[3];
            end(a, b, c == 3 ? 1.0f : 0.0f, e);
            for (int r = 0; r < 3; ++r) o[r * 4 + c] = e[r];
        }
        for (int c = 0; c < 3; ++c) {
            const float a[3] = {anrm[c], anrm[3 + c], anrm[6 + c]}, b[3] = {bnrm[c], bnrm[3 + c], bnrm[6 + c]};
            float e[3];
            end(a, b, 0.0f, e);
            for (int r = 0; r < 3; ++r) o[12 + r * 3 + c] = e[r];
        }
    }
};

// pair[j] : index in s_info_a for s_info_b[j], kNoMatch, or kOldRule (leave it to the loop below).
// cam_out / have_cam: the camera movement from A to B, when it could be estimated.
std::vector<int> pair_instances(const Groups& G, float cam_out[12], bool& have_cam, bool& cam_sure) {
    have_cam = cam_sure = false;
    s_cam_deg = -1.0f;
    std::vector<int> pair(s_info_b.size(), kOldRule);
    static const bool off = [] {
        const char* e = NJ_ENV("NJ_FI_MATCH");
        return e && e[0] == '0';
    }();
    if (off)
        return pair;
    const float limit_deg = turn_limit(), least = limit_deg > 20.0f ? std::cos(limit_deg / 57.29578f) : 0.94f;
    struct Uniq { const float* a; const float* b; };
    std::vector<Uniq> uniq;
    for (size_t j = 0; j < s_info_b.size(); ++j) {
        const DrawInfo& db = s_info_b[j];
        const uint32_t g = G.of_b[j];
        if (!db.persp || !db.mtx || G.in_b[g] != 1 || G.in_a(g) != 1)
            continue;
        const DrawInfo& da = s_info_a[G.list[G.start[g]]];
        const uint64_t hb = s_b[db.idx].geom_hash;
        if (!da.mtx || !hb || s_a[da.idx].geom_hash != hb)
            continue;
        const float* ma = s_a[da.idx].xf_pos;
        const float* mb = s_b[db.idx].xf_pos;
        if (rot_close(ma, mb, least))
            uniq.push_back({ma, mb});
    }
    auto tol = [](const float* t) { return 8.0f + 0.002f * std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]); };
    float cam[12];
    auto residual = [](const float* m, const float* ta, const float* tb) {
        float p[3];
        for (int r = 0; r < 3; ++r)
            p[r] = m[r * 4] * ta[0] + m[r * 4 + 1] * ta[1] + m[r * 4 + 2] * ta[2] + m[r * 4 + 3];
        return dist3(p, tb);
    };
    // The camera movement most of those draws agree on (the others are objects that move by themselves).
    size_t best_score = 0;
    const size_t step = std::max<size_t>(1, uniq.size() / 40), check = std::max<size_t>(1, uniq.size() / 200);
    for (size_t h = 0; h < uniq.size(); h += step) {
        float inv[3][3], m[12];
        if (!inverse3(uniq[h].a, inv))
            continue;
        const float* a = uniq[h].a;
        const float* b = uniq[h].b;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                m[r * 4 + c] = b[r * 4] * inv[0][c] + b[r * 4 + 1] * inv[1][c] + b[r * 4 + 2] * inv[2][c];
        for (int r = 0; r < 3; ++r)
            m[r * 4 + 3] = b[r * 4 + 3] - (m[r * 4] * a[3] + m[r * 4 + 1] * a[7] + m[r * 4 + 2] * a[11]);
        size_t score = 0;
        for (size_t i = 0; i < uniq.size(); i += check) {
            const float ta[3] = {uniq[i].a[3], uniq[i].a[7], uniq[i].a[11]};
            const float tb[3] = {uniq[i].b[3], uniq[i].b[7], uniq[i].b[11]};
            score += residual(m, ta, tb) <= tol(tb);
        }
        if (score > best_score) {
            best_score = score;
            std::memcpy(cam, m, sizeof cam);
        }
    }
    if (best_score < 3)
        return pair;
    std::memcpy(cam_out, cam, sizeof cam);
    have_cam = true;
    s_cam_deg = std::acos(std::clamp((cam[0] + cam[5] + cam[10] - 1.0f) * 0.5f, -1.0f, 1.0f)) * 57.29578f;
    static const bool fill = [] {
        const char* e = NJ_ENV("NJ_FI_FILL");
        return !(e && e[0] == '0');
    }();
    const float still[3] = {0.0f, 0.0f, 0.0f}, moved[3] = {cam[3], cam[7], cam[11]};
    static const float same[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    s_cam_moved = dist3(moved, still); s_cam_score = best_score; s_cam_uniq = uniq.size(); s_cam_check = check;
    // A room made of repeated pieces has a dozen draws to ask: enough when every one of them says the same (r11c: 12 of 12, 13 of 13).
    static const size_t few = [] {
        const char* e = NJ_ENV("NJ_FI_FEW");   // 20: as before
        return e ? (size_t) std::atoi(e) : (size_t) 8;
    }();
    const size_t asked = (uniq.size() + check - 1) / check;
    cam_sure = fill && (uniq.size() >= 20 ? best_score * 2 >= asked : uniq.size() >= few && best_score == asked) && rot_close(cam, same, least) && dist3(moved, still) < kJump;
    static Free open;
    open.reset(G.list.size());
    constexpr uint32_t kLarge = 48;   // members; fewer are looked at one by one
    static Places places;
    places.reset(G.list.size());
    for (uint32_t g = 0; g + 1 < (uint32_t) G.start.size(); ++g) {
        if (G.in_a(g) <= kLarge || G.in_b[g] == 0)
            continue;
        for (uint32_t k = G.start[g]; k < G.start[g + 1]; ++k) {
            const DrawInfo& da = s_info_a[G.list[k]];
            const uint64_t mesh = s_a[da.idx].geom_hash;
            if (!da.mtx || !mesh)
                continue;
            float p[3];
            for (int r = 0; r < 3; ++r)
                p[r] = cam[r * 4] * da.t[0] + cam[r * 4 + 1] * da.t[1] + cam[r * 4 + 2] * da.t[2] + cam[r * 4 + 3];
            places.add(g, mesh, k, p);
        }
    }
    // Pass 0: instances exactly where the camera movement puts them. Pass 1: the rest (moving ones), nearest first.
    for (int pass = 0; pass < 2; ++pass)
        for (size_t j = 0; j < s_info_b.size(); ++j) {
            const DrawInfo& db = s_info_b[j];
            if (!db.persp || !db.mtx || pair[j] >= 0)
                continue;
            const uint32_t g = G.of_b[j], end = G.start[g + 1];
            if (G.in_a(g) == 0 || (G.in_a(g) == 1 && G.in_b[g] == 1))
                continue;   // only one possible partner: nothing to confuse
            int best = kNoMatch;
            float best_d = pass == 0 ? tol(db.t) : 250.0f;
            const uint64_t hb = s_b[db.idx].geom_hash;
            if (!hb)
                continue;
            uint32_t best_k = 0, looked = 0;
            const bool large = G.in_a(g) > kLarge && best_d <= Places::kCube;
            bool by_place = false;
            for (uint32_t k = open.from(G.start[g]); k < end; k = open.from(k + 1)) {
                if (large && ++looked > 8) {   // not in the usual order
                    by_place = true;
                    break;
                }
                ++s_tries;
                const uint32_t i = G.list[k];
                if (!s_info_a[i].mtx || s_a[s_info_a[i].idx].geom_hash != hb)
                    continue;
                const float d = residual(cam, s_info_a[i].t, db.t);
                if (d < best_d) {   // ties: the first in draw order
                    best = (int) i;
                    best_k = k;
                    best_d = d;
                    if (d < 0.5f)
                        break;
                }
            }
            if (by_place) {   // the same choice: the first closer than 0.5, otherwise the nearest one, the first of equals
                const float reach = pass == 0 ? tol(db.t) : 250.0f;
                best = kNoMatch;
                best_d = reach;
                places.near(g, hb, db.t, reach, [&](const Places::Member& m) {
                    ++s_tries;
                    if (open.next[m.k] != m.k)
                        return;
                    const float d = dist3(m.at, db.t);
                    if (!(d < reach))
                        return;
                    const bool on = d < 0.5f, had = best >= 0 && best_d < 0.5f;
                    if (best < 0 || (on && (!had || m.k < best_k)) || (!on && !had && (d < best_d || (d == best_d && m.k < best_k)))) {
                        best = (int) G.list[m.k];
                        best_k = m.k;
                        best_d = d;
                    }
                });
            }
            if (best >= 0) {
                pair[j] = best;
                open.take(best_k);
            } else if (pass == 1) {
                bool rigid = false;   // a used one says it too
                for (uint32_t k = G.start[g]; k < end && !rigid; ++k)
                    rigid = s_a[s_info_a[G.list[k]].idx].geom_hash == hb;
                if (rigid) pair[j] = kNoMatch;   // no believable partner: drawn where B has it
            }
        }
    return pair;
}

// apply() mixes vertex by vertex: with two different meshes (wall pieces of equal size) the picture shows shards. An
// animated mesh keeps its texture coordinates from one picture to the next; another mesh does not.
bool same_mesh(const GxOp& a, const GxOp& b) {
    if (a.geom_hash && a.geom_hash == b.geom_hash)
        return true;
    const auto& va = a.verts();
    const auto& vb = b.verts();
    if (va.size() != vb.size())
        return true;   // apply() never mixes those
    for (size_t i = 0; i < va.size(); ++i)
        if (va[i].has_tex[0] && vb[i].has_tex[0] && std::memcmp(va[i].tex[0], vb[i].tex[0], sizeof va[i].tex[0]) != 0)
            return false;
    return true;
}

// Pairs the interface of both pictures: pair[j] is the draw of A that is draw j of B. Letters look all alike (one texture, one
// quad), so the nearest one says nothing: when the rows of a list move up by one, each letter found its partner in another row
// and was drawn halfway. The order in which they are drawn does tell them apart, as long as nothing came or went: the same
// draws in the same order, none of them jumping to the place of another. Otherwise the whole interface is shown as the game drew it.
bool pair_flat(std::vector<int>& pair) {
    static std::vector<uint32_t> fa, fb;
    fa.clear();
    fb.clear();
    for (uint32_t i = 0; i < (uint32_t) s_info_a.size(); ++i)
        if (s_info_a[i].flat)
            fa.push_back(i);
    for (uint32_t j = 0; j < (uint32_t) s_info_b.size(); ++j)
        if (s_info_b[j].flat)
            fb.push_back(j);
    if (fb.empty() || fa.size() != fb.size())
        return false;
    for (size_t k = 0; k < fb.size(); ++k) {
        const DrawInfo& da = s_info_a[fa[k]];
        const DrawInfo& db = s_info_b[fb[k]];
        const GxOp& a = s_a[da.idx];
        const GxOp& b = s_b[db.idx];
        if (da.loose != db.loose || da.mtx != db.mtx || !same_mesh(a, b))
            return false;
        // How far it moved, as a part of its distance to the eye: a twentieth is about a tenth of the height of the picture.
        float moved = 0.0f;
        if (db.mtx) {
            if (!rot_close(a.xf_pos, b.xf_pos))
                return false;
            moved = dist3(da.t, db.t) / std::max(1.0f, std::fabs(db.t[2]));
        } else {   // usual case: the corners come already placed in front of the eye
            const auto& va = a.verts();
            const auto& vb = b.verts();
            for (size_t i = 0; i < 4; ++i)
                moved = std::max(moved, dist3(va[i].pos, vb[i].pos) / std::max(1.0f, std::fabs(vb[i].pos[2])));
        }
        // Another picture on it (a texture in turns): only if it hardly moved. Far: only what nothing else looks like.
        if (da.full != db.full && moved > 0.02f)
            return false;
        if (moved > 0.05f)
            for (size_t o = 0; o < fb.size(); ++o)
                if (o != k && s_info_b[fb[o]].loose == db.loose)
                    return false;
    }
    for (size_t k = 0; k < fb.size(); ++k)
        pair[fb[k]] = (int) fa[k];
    return true;
}

Verdict build_slots() {
    s_mtx.clear();
    s_vtx.clear();
    s_proj.clear();
    s_light.clear();
    Verdict v;
    if (!s_have_a || s_info_a.empty() || s_info_b.empty())
        return v;
    group_draws();
    const Groups& G = s_groups;
    std::vector<uint8_t> used(s_info_a.size(), 0);
    struct Ref {
        uint32_t op;
        const float* a;
        const float* b;
    };
    std::vector<Ref> refs;   // dessins apparies avec matrice : repere du mouvement de la camera pour les lumieres
    float cam[12], cam_inv[3][3];
    bool have_cam = false;
    std::vector<int> paired = pair_instances(G, cam, have_cam, v.cam_sure);
    const bool flat_sure = v.flat_sure = pair_flat(paired);
    have_cam = have_cam && inverse3(cam, cam_inv);
    v.cam_sure = v.cam_sure && have_cam;
    Turn turn;
    if (v.cam_sure && s_cam_deg > turn_from() && turn_limit() > 20.0f)
        turn.set(cam, cam_inv, s_cam_deg);
    // A rigid draw without a usable partner (new on screen, state changed, crossed instance) must not stay at B while
    // the rest of the picture is halfway: that opens gaps in doors and walls for one picture. Its place in A is B seen
    // by the previous camera. NJ_FI_CAM=0: left at B.
    static const bool cam_fill = [] {
        const char* e = NJ_ENV("NJ_FI_CAM");
        return !(e && e[0] == '0');
    }();
    s_synth.clear();
    auto follow_camera = [&](GxOp& c) {
        if (!cam_fill || !have_cam || !c.xf_gpu || !c.geom_hash)
            return;
        std::array<float, 21>& a = s_synth.emplace_back();
        const float* b = c.xf_pos;
        for (int r = 0; r < 3; ++r) {
            for (int k = 0; k < 3; ++k) {
                a[r * 4 + k] = cam_inv[r][0] * b[k] + cam_inv[r][1] * b[4 + k] + cam_inv[r][2] * b[8 + k];
                a[12 + r * 3 + k] =
                    cam_inv[r][0] * c.xf_nrm[k] + cam_inv[r][1] * c.xf_nrm[3 + k] + cam_inv[r][2] * c.xf_nrm[6 + k];
            }
            a[r * 4 + 3] = cam_inv[r][0] * (b[3] - cam[3]) + cam_inv[r][1] * (b[7] - cam[7]) + cam_inv[r][2] * (b[11] - cam[11]);
        }
        if (turn.on) {
            const std::array<float, 21> seen = a;
            turn.end_mtx(seen.data(), seen.data() + 12, b, c.xf_nrm, a.data());
        } else if (!rot_close(a.data(), b)) {
            return;
        }
        MtxSlot s{&c, a.data(), a.data() + 12, {}, {}};
        std::memcpy(s.orig_pos, c.xf_pos, sizeof s.orig_pos);
        std::memcpy(s.orig_nrm, c.xf_nrm, sizeof s.orig_nrm);
        s_mtx.push_back(s);
        ++v.filled;
    };
    for (int i : paired)
        if (i >= 0)
            used[i] = 1;   // reserved: the loop below must not give them to another draw
    static Free open;
    open.reset(G.list.size());
    for (size_t j = 0; j < s_info_b.size(); ++j) {
        const DrawInfo& db = s_info_b[j];
        if (!db.persp && !(db.flat && flat_sure))
            continue;   // 2D (interface, menus, textes) : tel que dans B
        ++v.draws;
        const uint32_t g = db.flat ? 0 : G.of_b[j], end = db.flat ? 0 : G.start[g + 1];
        if (!db.flat && G.in_a(g) == 0) {
            follow_camera(s_b[db.idx]);
            continue;
        }
        const float reach = db.mtx ? std::sqrt(db.t[0] * db.t[0] + db.t[1] * db.t[1] + db.t[2] * db.t[2]) : 0.0f;
        const float limit = 0.25f * reach + 400.0f;
        int best = paired[j] >= 0 ? paired[j] : -1;
        float best_d = 0.0f;
        unsigned looked = 0;
        for (uint32_t k = db.flat || paired[j] != kOldRule ? end : open.from(G.start[g]); k < end; k = open.from(k + 1)) {
            const uint32_t i = G.list[k];
            ++s_tries;
            if (used[i]) {
                open.take(k);
                continue;
            }
            const DrawInfo& da = s_info_a[i];
            float d = (db.mtx && da.mtx) ? dist3(da.t, db.t) : 0.0f;
            if (turn.on && d > 0.0f) {
                float p[3];
                turn.ahead(da.t, p);
                d = std::min(d, dist3(p, db.t));
            }
            if (looked++ == 0 && d <= limit) {   // le jeu dessine dans le meme ordre d'une image a l'autre
                best = (int) i;
                break;
            }
            if (d <= limit && (best < 0 || d < best_d)) {
                best = (int) i;
                best_d = d;
            }
            if (looked >= 8)
                break;
        }
        if (best < 0) {
            follow_camera(s_b[db.idx]);
            continue;
        }
        used[best] = 1;
        ++v.matched;
        GxOp& c = s_b[db.idx];
        const GxOp& a = s_a[s_info_a[best].idx];
        if (!same_mesh(a, c)) {   // wrong partner
            follow_camera(c);
            continue;
        }
        // A rigid object that would have to travel far besides the camera movement is another copy of the same mesh (one
        // tree culled, another one appearing): halfway between the two it shows up where there is nothing.
        if (!db.flat && have_cam && c.xf_gpu && a.xf_gpu && c.geom_hash && c.geom_hash == a.geom_hash) {
            float d2 = 0.0f;
            for (int r = 0; r < 3; ++r) {
                const float e = cam[r * 4] * a.xf_pos[3] + cam[r * 4 + 1] * a.xf_pos[7] + cam[r * 4 + 2] * a.xf_pos[11] +
                                cam[r * 4 + 3] - c.xf_pos[r * 4 + 3];
                d2 += e * e;
            }
            const float allowed = 250.0f + 0.01f * reach;
            if (d2 > allowed * allowed) {
                follow_camera(c);
                continue;
            }
        }
        if (c.xf_gpu && a.xf_gpu) {
            bool world = false;   // it stays in the world while the camera turns (otherwise it goes with the camera, as Leon does)
            if (turn.on && !db.flat) {
                const float ta[3] = {a.xf_pos[3], a.xf_pos[7], a.xf_pos[11]}, tb[3] = {c.xf_pos[3], c.xf_pos[7], c.xf_pos[11]};
                float p[3];
                turn.ahead(ta, p);
                world = !rot_close(c.xf_pos, a.xf_pos) || dist3(p, tb) < dist3(ta, tb);
            }
            if (world) {
                std::array<float, 21>& e = s_synth.emplace_back();
                turn.end_mtx(a.xf_pos, a.xf_nrm, c.xf_pos, c.xf_nrm, e.data());
                refs.push_back({db.idx, e.data(), c.xf_pos});
                MtxSlot s{&c, e.data(), e.data() + 12, {}, {}};
                std::memcpy(s.orig_pos, c.xf_pos, sizeof s.orig_pos);
                std::memcpy(s.orig_nrm, c.xf_nrm, sizeof s.orig_nrm);
                s_mtx.push_back(s);
            } else if (!rot_close(c.xf_pos, a.xf_pos)) {
                ++v.turned;
                follow_camera(c);
                continue;
            } else if (!db.flat) {
                refs.push_back({db.idx, a.xf_pos, c.xf_pos});
            }
            if (!world && (std::memcmp(c.xf_pos, a.xf_pos, sizeof c.xf_pos) != 0 || std::memcmp(c.xf_nrm, a.xf_nrm, sizeof c.xf_nrm) != 0)) {
                MtxSlot s{&c, a.xf_pos, a.xf_nrm, {}, {}};
                std::memcpy(s.orig_pos, c.xf_pos, sizeof s.orig_pos);
                std::memcpy(s.orig_nrm, c.xf_nrm, sizeof s.orig_nrm);
                s_mtx.push_back(s);
            }
        }
        // Sommets qui changent d'une image a l'autre : deja en espace vue, ou recalcules par le CPU
        // (peaux). Les autres sont identiques, inutile de les toucher.
        const size_t nv = c.verts().size();
        if (nv && nv == a.verts().size() && (c.volatile_src || c.verts()[0].pretransformed) && c.verts()[0].has_pos &&
            a.verts()[0].has_pos) {
            const bool norm = c.verts()[0].has_nrm && a.verts()[0].has_nrm;
            bool differs = false;
            float far = 0.0f;
            const auto& vb = c.verts();
            const auto& va = a.verts();
            for (size_t i = 0; i < nv; ++i) {
                for (int k = 0; k < 3; ++k) {
                    const float dd = std::fabs(vb[i].pos[k] - va[i].pos[k]);
                    if (dd != 0.0f)
                        differs = true;
                    far = std::max(far, dd);
                }
            }
            // Already in front of the eye, and in the world: the turn of the camera is taken apart from its own movement.
            std::vector<float> ends;
            if (turn.on && differs && !c.xf_gpu && !db.flat) {
                float with_eye = 0.0f, in_world = 0.0f, p[3];
                for (size_t i = 0; i < nv; ++i) {
                    turn.ahead(va[i].pos, p);
                    with_eye = std::max(with_eye, dist3(va[i].pos, vb[i].pos));
                    in_world = std::max(in_world, dist3(p, vb[i].pos));
                }
                if (in_world < with_eye) {
                    far = in_world;
                    ends.resize(nv * 6);
                    for (size_t i = 0; i < nv; ++i) {
                        turn.end(va[i].pos, vb[i].pos, 1.0f, &ends[i * 6]);
                        if (norm) turn.end(va[i].norm, vb[i].norm, 0.0f, &ends[i * 6 + 3]);
                    }
                }
            }
            if (differs && far <= kFar) {
                c.own_vertices();   // modifies par apply() : copie privee
                VtxSlot s{&c, &a, {}, norm, std::move(ends)};
                const int w = norm ? 6 : 3;
                s.orig.resize(nv * w);
                for (size_t i = 0; i < nv; ++i) {
                    std::memcpy(&s.orig[i * w], c.vertices[i].pos, 12);
                    if (norm)
                        std::memcpy(&s.orig[i * w + 3], c.vertices[i].norm, 12);
                }
                s_vtx.push_back(std::move(s));
            }
        }
    }
    // Projection (zoom de la visee) : la i-eme ecriture en perspective de B avec la i-eme de A, si le type est le meme.
    for (size_t k = 0; k < s_proj_b.size() && k < s_proj_a.size(); ++k) {
        GxOp& c = s_b[s_proj_b[k]];
        const GxOp& a = s_a[s_proj_a[k]];
        if (c.payload.size() != a.payload.size() || c.reg != a.reg || c.reg > 0x1020)
            continue;
        const int lo = c.reg;
        uint32_t ta, tb;
        std::memcpy(&tb, &c.payload[0x1026 - lo], 4);
        std::memcpy(&ta, &a.payload[0x1026 - lo], 4);
        if (ta != tb)
            continue;
        if (std::memcmp(&c.payload[0x1020 - lo], &a.payload[0x1020 - lo], 6 * sizeof(float)) == 0)
            continue;
        ProjSlot s{&c, &a, {}, (uint16_t) (0x1020 - lo), (uint16_t) (0x1020 - lo + 6)};
        s.orig.assign(c.payload.begin(), c.payload.end());
        s_proj.push_back(std::move(s));
    }
    // Lumieres (position et direction, mots 10 a 15 de chaque bloc de 16, espace vue) : elles suivent le mouvement
    // de la camera tel que le montre le dessin apparie qui les suit.
    if (!refs.empty()) {
        for (uint32_t i = 0; i < (uint32_t) s_b.size(); ++i) {
            GxOp& c = s_b[i];
            if (c.type != GxOpKind::XFRegister || c.reg < 0x0600 || c.reg + c.payload.size() > 0x0680 || ((c.reg - 0x0600) % 16) != 0 ||
                c.payload.size() < 16)
                continue;
            const auto r = std::lower_bound(refs.begin(), refs.end(), i, [](const Ref& x, uint32_t op) { return x.op < op; });
            if (r == refs.end())
                continue;
            LightSlot s{&c, {}, {}, {}};
            std::memcpy(s.a_pos, r->a, sizeof s.a_pos);
            std::memcpy(s.b_pos, r->b, sizeof s.b_pos);
            s.orig.assign(c.payload.begin(), c.payload.end());
            s_light.push_back(std::move(s));
        }
    }
    return v;
}

void apply(float t) {
    const float u = 1.0f - t;
    for (auto& s : s_mtx) {
        for (int i = 0; i < 12; ++i)
            s.b->xf_pos[i] = s.a_pos[i] * u + s.orig_pos[i] * t;
        for (int i = 0; i < 9; ++i)
            s.b->xf_nrm[i] = s.a_nrm[i] * u + s.orig_nrm[i] * t;
    }
    for (auto& s : s_vtx) {
        const int w = s.norm ? 6 : 3;
        auto& vb = s.b->vertices;
        const auto& va = s.a->verts();
        for (size_t i = 0; i < vb.size(); ++i) {
            const float* o = &s.orig[i * w];
            for (int k = 0; k < 3; ++k)
                vb[i].pos[k] = (s.ends.empty() ? va[i].pos[k] : s.ends[i * 6 + k]) * u + o[k] * t;
            if (s.norm)
                for (int k = 0; k < 3; ++k)
                    vb[i].norm[k] = (s.ends.empty() ? va[i].norm[k] : s.ends[i * 6 + 3 + k]) * u + o[3 + k] * t;
        }
    }
    for (auto& s : s_proj)
        for (int i = s.lo; i < s.hi; ++i)
            s.b->payload[i] = s.a->payload[i] * u + s.orig[i] * t;
    // Lumieres : C = mid * inverse(B), ou mid est la matrice du dessin de reference melangee. Les positions prennent
    // toute la transformation, les directions sa rotation.
    for (auto& s : s_light) {
        float mid[12];
        for (int i = 0; i < 12; ++i)
            mid[i] = s.a_pos[i] * u + s.b_pos[i] * t;
        float inv[3][3];
        if (t >= 1.0f || !inverse3(s.b_pos, inv)) {
            for (size_t i = 0; i < s.orig.size(); ++i)
                s.b->payload[i] = s.orig[i];
            continue;
        }
        float rot[3][3], shift[3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                rot[r][c] = mid[r * 4 + 0] * inv[0][c] + mid[r * 4 + 1] * inv[1][c] + mid[r * 4 + 2] * inv[2][c];
        for (int r = 0; r < 3; ++r)
            shift[r] = mid[r * 4 + 3] - (rot[r][0] * s.b_pos[3] + rot[r][1] * s.b_pos[7] + rot[r][2] * s.b_pos[11]);
        for (size_t blk = 0; blk + 16 <= s.orig.size(); blk += 16) {
            const float* p = &s.orig[blk + 10];
            const float* d = &s.orig[blk + 13];
            for (int r = 0; r < 3; ++r) {
                s.b->payload[blk + 10 + r] = rot[r][0] * p[0] + rot[r][1] * p[1] + rot[r][2] * p[2] + shift[r];
                s.b->payload[blk + 13 + r] = rot[r][0] * d[0] + rot[r][1] * d[1] + rot[r][2] * d[2];
            }
        }
    }
    s_b_exact = (t >= 1.0f);
}

// Etat du rendu : B repart toujours de l'etat que la fin de A a laisse.
void snapshot_state() {
    if (!s_snap)
        s_snap = std::make_unique<GxRegs>();
    *s_snap = g_gxregs;
}

void restore_state() {
    if (!s_snap)
        return;
    const uint32_t gen = g_gxregs.xf_gen;
    g_gxregs = *s_snap;
    g_gxregs.xf_gen = gen + 1;   // les canaux et lumieres sont reexpedies au GPU
}

}  // namespace

namespace {
// Where the preparation of a picture spent its time (the drawing itself is timed by the renderer).
struct Phases {
    Clock::time_point at;
    double ms[5], cpu;
    // Time this thread really ran: what is missing from it was spent waiting, or set aside by the system.
    static double ran() {
#if defined(__APPLE__) || defined(__linux__)
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return t.tv_sec * 1000.0 + t.tv_nsec / 1.0e6;
#else
        return 0.0;
#endif
    }
    void start() { s_tries = 0; at = Clock::now(); std::fill_n(ms, 5, 0.0); cpu = ran(); }
    void end(int k) {
        const Clock::time_point t = Clock::now();
        ms[k] += std::chrono::duration<double, std::milli>(t - at).count();
        at = t;
    }
} s_phase;
void phases_report() {
    static const int least = [] { const char* e = std::getenv("NJ_SLOW_PREP"); return e ? std::atoi(e) : 9; }();
    static uint64_t n = 0, last = 0;
    ++n;
    const double prep = s_phase.ms[0] + s_phase.ms[1] + s_phase.ms[2] + s_phase.ms[3];
    if ((prep < least && prep + s_phase.ms[4] < least + 6) || (least >= 9 && last && n < last + 15)) return;
    last = n;
    NJ_LOG << "[SLOWPREP] ms=" << prep << " restore=" << s_phase.ms[0] << " read=" << s_phase.ms[1] << " match=" << s_phase.ms[2] << " place=" << s_phase.ms[3]
           << " draw=" << s_phase.ms[4] << " ran=" << Phases::ran() - s_phase.cpu << " matrices=" << s_mtx.size() << " shapes=" << s_vtx.size() << " tries=" << s_tries << " deg=" << s_cam_deg << std::endl;
}
}  // namespace

bool interp_enabled() {
    const int f = nj::runtime::gfx::g_fps_target;
    return f == 0 || f > 30;
}

namespace {

// Recyclage des images rendues. Detruire les ~20 000 commandes d'une image (sommets partages,
// RawDraw, charges XF : liberations et compteurs atomiques) coutait ~25 % du fil hote au Galaxy S5
// (profil NJ_APROF du 29/09). Le vecteur plein part a un fil de nettoyage, qui le vide et le rend
// avec sa capacite ; le rendu repart d'un vecteur vide deja dimensionne. NJ_NORECYCLE=1 : vider
// sur place, comme avant.
std::mutex s_rc_m;
std::condition_variable s_rc_cv;
std::vector<std::vector<GxOp>> s_rc_dirty, s_rc_clean;

void recycle(std::vector<GxOp>& v) {
    const bool off = NJ_ENV("NJ_NORECYCLE") != nullptr || nj::dev::knob("norecycle", 0) != 0;
    if (off || v.empty()) {
        v.clear();
        return;
    }
    static const bool started = [] {
        std::thread([] {
            nj::runtime::njprof::register_thread("nettoyage"_g);
            for (;;) {
                std::vector<GxOp> d;
                {
                    std::unique_lock<std::mutex> lk(s_rc_m);
                    s_rc_cv.wait(lk, [] { return !s_rc_dirty.empty(); });
                    d.swap(s_rc_dirty.back());
                    s_rc_dirty.pop_back();
                }
                d.clear();   // les destructions, hors du fil hote
                std::lock_guard<std::mutex> lk(s_rc_m);
                if (s_rc_clean.size() < 3)
                    s_rc_clean.push_back(std::move(d));
            }
        }).detach();
        return true;
    }();
    (void) started;
    std::vector<GxOp> fresh;
    {
        std::lock_guard<std::mutex> lk(s_rc_m);
        if (!s_rc_clean.empty()) {
            fresh.swap(s_rc_clean.back());
            s_rc_clean.pop_back();
        }
        s_rc_dirty.push_back(std::move(v));
    }
    s_rc_cv.notify_one();
    v.swap(fresh);
}

// B exacte : l'etat d'avant l'image est remis, puis B est redessinee avec ses valeurs d'origine.
void render_final(FrameRenderer* r) {
    restore_state();
    apply(1.0f);
    crosshair::picture_shown(1.0f);
    s_pending_final = false;
    nj::runtime::gfx::g_pictures.fetch_add(1, std::memory_order_relaxed);
    const double cpu = perf::thread_ms();
    const auto t0 = Clock::now();
    r->draw_frame(s_b);
    perf::picture_drawn(kGameMs / 2, perf::thread_ms() - cpu);
    const double d = std::chrono::duration<double>(Clock::now() - t0).count();
    measured(s_final_s, d);
    s_retrying = false;
    static const char* budget = NJ_ENV("NJ_FI_BUDGET");
    if (budget && (*budget == '0' || *budget == '1')) s_render_s = s_render_s * 0.8 + d * 0.2;
}

}  // namespace

void interp_new_frame(std::vector<GxOp>& frame, FrameRenderer* r, double parse_s) {
    const Clock::time_point now = Clock::now();
    // NJ_FI_SKIP=<n> (FifoReplay): only one picture in n takes part, the others are drawn as they are: a recorded turn becomes n times faster,
    // and the picture in the middle, really recorded, tells what the in-between one should look like.
    if (static const int skip = [] { const char* e = NJ_ENV("NJ_FI_SKIP"); return e ? std::atoi(e) : 0; }(); skip > 1) {
        static int at = 0;
        if (at++ % skip) {
            if (!s_b_exact) apply(1.0f);
            s_pending_final = false;
            if (r) r->draw_frame(frame);
            frame.clear();
            return;
        }
    }
    s_phase.start();
    s_parse_beside = parse_s < 0.0;
    if (parse_s > 0.0 && parse_s < 0.2)
        s_parse_s = s_parse_s * 0.8 + parse_s * 0.2;
    if (!s_b_exact)
        apply(1.0f);   // B retrouve ses valeurs avant de devenir A
    s_pending_final = false;
    if (s_have_a || !s_b.empty()) {
        const double dt = std::chrono::duration<double>(now - s_b_at).count();
        // Moyenne glissante, bornee : une pause (chargement) ne doit pas etirer la suivante.
        if (!test_mode() && dt > 0.005 && dt < 0.2)
            update_period(dt);
    }
    s_a.swap(s_b);
    s_b.swap(frame);
    recycle(frame);
    s_phase.end(0);
    s_have_a = !s_a.empty();
    s_b_at = now;
    s_info_a.swap(s_info_b);
    s_proj_a.swap(s_proj_b);
    const bool on = interp_enabled();
    if (on)
        analyze(s_b, s_info_b, s_proj_b);   // les registres BP suivis ne doivent pas rater d'image
    s_phase.end(1);
    bool shown = false, too_slow = false;   // too_slow: an in-between picture was due and there was no time for it
    // Une image intermediaire au moins doit tenir, sinon on montre B tel quel, sans retard.
    static const int spike = [] { const char* e = NJ_ENV("NJ_FI_SPIKE"); return e ? std::atoi(e) : 0; }();   // tests: a slow moment every so many pictures, while the file spike.go exists
    if (static int n = 0; spike && ++n % spike == 0 && std::ifstream("spike.go").good()) s_prepare_s = 0.06;
    const bool fits = on && r && affordable(s_render_s);
    if (fits && !s_retrying && s_refused) s_refused = 0;
    if (fits) s_retry_after = 6;
    if (on && r && s_have_a && (fits || retry())) {
        const Verdict v = build_slots();
        s_phase.end(2);
        static const bool log = NJ_ENV("NJ_FI_LOG") != nullptr;
        if (log)
            NJ_LOG << "[FI] draws=" << v.draws << " matched=" << v.matched << " turned=" << v.turned << " filled=" << v.filled << (v.cam_sure ? " camera" : " ?") << " deg=" << s_cam_deg << " moved=" << s_cam_moved << " agree=" << s_cam_score * s_cam_check << '/' << s_cam_uniq << (v.ok() ? "" : " REFUSED") << " mixed=" << s_mtx.size() << '+'
                   << s_vtx.size() << " interface="
                   << std::count_if(s_info_b.begin(), s_info_b.end(), [](const DrawInfo& d) { return d.flat; })
                   << (v.flat_sure ? " moves" : " as drawn") << std::endl;
        if (v.ok() && (!s_mtx.empty() || !s_vtx.empty() || !s_proj.empty() || !s_light.empty())) {
            snapshot_state();   // B repartira de la fin de A
            apply(0.5f);
            crosshair::picture_shown(0.5f);
            measured(s_prepare_s, std::chrono::duration<double>(Clock::now() - now).count());
            s_phase.end(3);
            timed_render(r, kGameMs / 2);
            s_phase.end(4);
            s_pending_final = true;
            s_final_at = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s_period * 0.5));
            ++g_fi_renders;
            g_fi_tsum_milli += 500;
            shown = true;
        } else if (v.draws > 0 && !v.ok()) {
            ++g_fi_cuts;   // coupure de camera, objets nouveaux : image refusee
        }
    } else if (on) {
        too_slow = s_have_a && r;
        if (!(s_period < 1.0 / 28.5))
            ++g_fi_refuse_period;
        else
            ++g_fi_refuse_budget;
    }
    if (!shown) {
        crosshair::picture_shown(1.0f);
        s_mtx.clear();
        s_vtx.clear();
        s_proj.clear();
        s_light.clear();
        s_b_exact = true;
        s_phase.end(3);
        if (r)
            timed_render(r, too_slow ? kGameMs / 2 : kGameMs);
        s_phase.end(4);
    }
    phases_report();
}

bool interp_tick(FrameRenderer* r) {
    if (!s_pending_final || !r || s_b.empty())
        return false;
    if (Clock::now() < s_final_at && interp_enabled())
        return false;
    render_final(r);
    return true;
}

bool interp_test_final(FrameRenderer* r) {
    if (!s_pending_final || !r)
        return false;
    render_final(r);
    return true;
}

}  // namespace nj::runtime::gx
