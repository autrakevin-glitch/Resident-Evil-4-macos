#pragma once
// Assemble les sources d'entree en quatre manettes GameCube. Le fil principal sonde les sources
// (update) ; le jeu lit l'etat publie depuis son propre fil (pad.cpp, hw_si.cpp).
#include <memory>
#include <mutex>
#include <vector>

#include "input/input_source.h"

namespace nj::runtime::input {

class InputHub {
 public:
  static InputHub &get();

  void plug_source(std::unique_ptr<PadSource> source);
  void update();
  PadState pad(int port);
  // For the keyboard: number of the state about to be published, and of the last one the game has read. A key press is kept until
  // the game has seen it.
  uint32_t next_publication() const { return published_no_ + 1; }
  uint32_t last_read();

 private:
  InputHub() = default;
  // L'etat publie n'est jamais construit en place : update() remplit un brouillon et le copie
  // d'un bloc sous le verrou. Sinon le fil du jeu tombait parfois sur l'instant ou tout valait
  // zero (la visee qui se coupe toute seule).
  std::mutex lock_;
  PadState published_[4];
  uint32_t published_no_ = 0;   // written by update() only
  uint32_t read_no_ = 0;
  std::vector<std::unique_ptr<PadSource>> sources_;
};

}  // namespace nj::runtime::input
