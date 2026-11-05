// Command-line tasks (old scripts/import_legacy.py and scripts/warm_faces.py).
#pragma once
#include <string>

namespace cli {

int import_legacy(const std::string& folder);   // "" → ../HallGuard_3
int warm_faces();

}  // namespace cli
