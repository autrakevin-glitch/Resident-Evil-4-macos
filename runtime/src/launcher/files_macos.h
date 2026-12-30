#pragma once
// Choosing a file and moving one to the Trash, as every Mac application does.
#include <string>

namespace nj::launcher {
void choose_archive();                      // opens the panel; the game goes on behind it
bool archive_chosen(std::string &path);     // true once, when a file was chosen
bool to_trash(const std::string &path);
}
