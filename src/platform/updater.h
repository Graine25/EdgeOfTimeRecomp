// platform/updater.h
// Copyright Rien Gupta <rgupta9@scu.edu>
// BSD 3-Clause

#pragma once

#include <filesystem>
#include <string_view>

namespace eot::platform {

// Asks the latest release what it holds, on its own thread. Once per run.
void StartUpdateCheck(const std::filesystem::path &install_root, const std::filesystem::path &game);

// Whether a downloaded package is on disk, by its path under the game folder.
bool ContentPresent(std::string_view relative);

}
