#pragma once
// Reglages du joueur (config.toml a cote de l'exe, ecrit aussi par le menu F10 et le lanceur) et
// etat de lancement (disque choisi). Une seule instance, lue au demarrage.
#include <cstdint>
#include <string>

namespace nj::runtime {

// Le moteur ne fait tourner que la GameCube ; l'enumeration reste pour les quelques branches du
// code qui distinguent encore l'adressage Wii.
enum class Platform { GameCube, Wii };
// MetalNative: macOS, without OpenGL (core/metal_native.h). "metal" is read as well: it was Metal through ANGLE until 31/12/2026.
// Metal4: MetalNative sending its work with the commands of Metal 4 (core/metal4_queue.mm); MetalNative where there is no Metal 4.
enum class Backend { OpenGL, MetalNative, Metal4 };
const char *backend_name(Backend b);                  // as in config.toml and NJ_GRAPHICS
Backend backend_from_name(const std::string &name);   // unknown: OpenGL

// Names of Config::counter_parts in config.toml.
inline constexpr const char *kCounterPartKeys[] = {"graph", "picture_time", "engine", "on_time", "gpu", "cpu", "memory"};

// Particularites d'un jeu (toutes a zero pour RE4 : valeurs par defaut du runtime).
struct TitleProfile {
  uint32_t callback_stack_top = 0;
  uint32_t ext_interrupt_dispatch = 0;
  uint32_t sched_lock_offset = 0;
};

class Config {
 public:
  static Config &get();
  void load(const std::string &path);

  Platform platform = Platform::GameCube;
  Backend backend{Backend::OpenGL};
  TitleProfile game_profile;

  // affichage
  bool vsync_on = true;
  int window_width = 1280;   // 16:9 (touch::wide_rect)
  int window_height = 720;
  bool fullscreen = false;   // plein ecran a la taille du bureau ; la fenetre suit sinon

  // disque
  std::string game_dir;      // disque extrait (developpement)
  std::string disc_image;    // image choisie dans le lanceur, prioritaire
  std::string disc2_image;   // second disque ([disc] second, NJ_DISC2)
  std::string ui_language = "auto";   // langue de l'interface ([ui] language) : auto (appareil) ou un code (fr, pt, es...)
  std::string game_id = "G4BE08";

  // commandes
  int input_mode = 6;        // 2 manette, 3-4 manette + pointeur, 6 clavier-souris, 7 tactile
  int mouse_look = 1;               // mouse while not aiming: 0 nothing, 1 looks around (C stick), 2 turns Leon
  bool side_steps = false;          // left and right walk sideways, Leon faces where the camera looks (input/side_steps.h)
  bool remaster_animations = false; // with the side steps: our own standing and walking (input/remaster.h)
  bool mouse_invert_y = false;
  float camera_sensitivity = 1.0f;  // mouse while not aiming
  int field_of_view = 100;     // %, how much wider the picture shows than the game does (hle/shoulder_camera.cpp)
  int camera_distance = 100;   // %, of the camera behind Leon while he walks
  float mouse_sensitivity = 1.0f;
  bool aim_raise_fast = false;      // the weapon goes up in half the time (input/aim_raise.h)

  // crosshair in place of the laser of the weapons ([crosshair])
  bool crosshair = false;
  bool crosshair_aim_only = false;  // shown only with the weapon up; the laser is hidden all the same
  int crosshair_shape = 0;     // 0 cross, 1 circle (outline), 2 dot
  int crosshair_size = 100;    // %
  int crosshair_color = 0;     // 0 white, 1 green, 2 cyan, 3 yellow, 4 red
  int crosshair_opacity = 90;  // %
  int crosshair_sway = 2;      // the hand while aiming: 0 still, 1 low, 2 normal, 3 high
  bool crosshair_notice = false;   // the notice about its camera has been answered

  // laser of the weapons, without the crosshair ([laser])
  int laser_color = 0;         // 0 red, the game's own; 1 white, 2 green, 3 cyan, 4 yellow
  int laser_opacity = 100;     // %

  // performance counter ([performance_counter]; drawn by launcher/fps_counter.cpp; on or off: gfx::g_show_fps)
  enum CounterStyle { CounterNumber, CounterPill, CounterGraph, CounterPanel, CounterBar, CounterMenu, CounterGauge, CounterClassic, CounterStyles };
  enum CounterPart { PartGraph, PartMs, PartEngine, PartOnTime, PartGpu, PartCpu, PartMemory, CounterParts };
  int counter_style = CounterPill;
  int counter_place = 2;       // 0 top left, 1 top centre, 2 top right, 3 bottom left, 4 bottom right
  int counter_size = 100;      // %
  int counter_opacity = 90;    // %
  int counter_color = 0;       // 0 by how the game is doing, 1 white, 2 gold, 3 green
  int counter_when = 0;        // 0 always, 1 only when the game slows down
  int counter_hz = 0;          // the refresh rate of the display as well
  int counter_parts[CounterParts] = {1, 1, 1, 1, 1, 1, 1};   // what the full panel and the top bar show

  // visee Wii ([wii_aiming], reprise de wii_aiming.ini du mod UHD)
  float wii_sensitivity = 1.0f;    // vitesse du curseur
  bool wii_edge_turn = false;      // ce qui depasse le bord tourne Leon (coupe : sans les reglages
                                   // camera de re4_tweaks, cela donnait un tour sur soi-meme)
  int wii_turn_sensitivity = 100;  // % de cette rotation
  int wii_edge_zone = 0;           // % de l'ecran ou Leon tourne seul
  int wii_edge_zone_speed = 100;   // % de la vitesse de cette rotation
  int wii_friction = 35;           // % de ralentissement du curseur sur un ennemi
  bool wii_hit_marker = true;      // le curseur pulse et la touche s'affiche
  bool wii_keep_point = true;      // a la mise en joue, la visee glisse vers le point vise

 private:
  Config() = default;
};

}  // namespace nj::runtime
