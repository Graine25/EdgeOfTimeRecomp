// gamelogic/ui/update_prompt.h
// Copyright Rien Gupta <rgupta9@scu.edu>
// BSD 3-Clause

#pragma once

#include <cstdint>

#include <rex/hook.h>

namespace eot::ui::update {

// The corner notice, every HUD frame.
void Tick(const PPCContext &ctx, uint8_t *base);

// True while one of the update pop-ups is up.
bool Asking();

// A closed window component; returns true when it was one of ours.
bool PopupClosed(uint32_t config, uint32_t choice);

}
