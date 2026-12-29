// The TEV programs in Metal's language. The text comes from the same generator as for OpenGL (tev_shader_gen.cpp): only its
// declarations are replaced, and a short preamble gives the GLSL words it uses their meaning. One description of the TEV, not two.
#pragma once
#include "runtime/gx/tev_shader_gen.h"
#include <string>

namespace nj::runtime::gx {
std::string tev_vertex_msl(const std::string &glsl);     // function "vmain"; empty: text not recognised
std::string tev_fragment_msl(const std::string &glsl);   // function "fmain"
}
